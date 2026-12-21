#include "HyperIndexer/stdafx.h"
#include "UniqueLibs/indexStartup.hpp"
#include "HyperIndexer/segment/segmentFile.hpp"
#include "HyperIndexer/segment/nameIndex.hpp"
#include "volumeView.hpp"
#include "HyperIndexer/query/nameOrder.hpp"
#include "HyperIndexer/collect/mftCollector.hpp"
#include "HyperIndexer/collect/mftRecord.hpp"
#include "HyperIndexer/journal/changeJournal.hpp"
#include "HyperIndexer/indexConfig.hpp"
#include "HyperIndexer/indexDataStorage.hpp"
#include "commonLibs/index/compatibilityNames.hpp"
#include "HyperIndexer/service/serviceAccess.hpp"
#include "HyperIndexer/service/connectionQuota.hpp"
#include "HyperIndexer/service/bridgeRegistry.hpp"
#include "HyperIndexer/service/queryAccess.hpp"
#include "HyperIndexer/indexCatalog.hpp"
#include "commonLibs/index/serviceProtection.hpp"
#include "HyperIndexer/query/searchExpression.hpp"
#include "HyperIndexer/content/contentIndex.hpp"
#include "HyperIndexer/content/contentSegmentMerge.hpp"
#include "HyperIndexer/content/contentSegmentReader.hpp"
#include "HyperIndexer/content/contentSegmentWriter.hpp"
#include "HyperIndexer/content/postingCodec.hpp"
#include "HyperIndexer/content/textNormalize.hpp"
#include "HyperIndexer/content/volumeStore.hpp"
#include "HyperIndexer/content/propsStore.hpp"
#include "commonLibs/meta/metaJson.hpp"
#include "commonLibs/storage/crc32c.hpp"
#include "commonLibs/win/cngSha256.hpp"
#include "contentBench/contentMemoryIndex.hpp"
#include "contentBench/contentOracle.hpp"
#include "tstContentExtract.hpp"
#include "tstContentIndex.hpp"
#include "tstFolderDelta.hpp"
#include "commonLibs/document/epub/epubArchive.hpp"
#include <QBuffer>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QRandomGenerator>
#include <QCryptographicHash>
#include "UniqueLibs/indexSearchWire.hpp"
#include "UniqueLibs/indexSnippetClient.hpp"
#include <QProcess>
#include <QTest>
#include <QTemporaryDir>
#include <QUuid>
#include <barrier>
#include <future>
#include <AclAPI.h>
#include <sddl.h>

namespace
{
    hc::index::content::ContentKey syntheticContentKey(QStringView Text, uint32_t Version = 1)
    {
        hc::index::content::ContentKey Key;
        const auto Bytes = Text.toUtf8();
        Key.originalBytes_ = Bytes.size();
        Key.extractor_ = 1;
        Key.version_ = Version;
        hc::crypto::CngSha256::Hash(Bytes.data(), size_t(Bytes.size()), Key.sha256_);
        return Key;
    }

    std::optional<std::vector<hc::index::FileKey>> volumeRows(const hc::index::content::VolumeStore& Store, QStringView Query)
    {
        const auto Search = Store.Search(Query);
        const auto Page = Search ? Search->Page(0, UINT32_MAX) : std::nullopt;
        return Page && !Page->approximate_ ? std::optional(Page->rows_) : std::nullopt;
    }

    // 서비스 파이프에 일반 클라이언트로 한 프레임을 보내고 응답 머리글과 본문을 받는다.
    std::optional<std::pair<hc::index::FrameHeader, QByteArray>> ServiceExchange(const QByteArray& Request, int TimeoutMs)
    {
        const auto Pipe = CreateFileW(LR"(\\.\pipe\HyperCommander.Index)", GENERIC_READ | FILE_WRITE_DATA, 0, nullptr, OPEN_EXISTING,
            SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
        if (Pipe == INVALID_HANDLE_VALUE) return std::nullopt;
        const auto Close = qScopeGuard([&] { CloseHandle(Pipe); });
        DWORD Done = 0;
        if (!WriteFile(Pipe, Request.constData(), DWORD(Request.size()), &Done, nullptr) || Done != DWORD(Request.size())) return std::nullopt;
        QByteArray Reply;
        QDeadlineTimer Until(TimeoutMs);
        for (;;) {
            DWORD Available = 0;
            if (!PeekNamedPipe(Pipe, nullptr, 0, nullptr, &Available, nullptr)) return std::nullopt;
            if (Available) {
                QByteArray Chunk(Available, Qt::Uninitialized);
                if (!ReadFile(Pipe, Chunk.data(), Available, &Done, nullptr)) return std::nullopt;
                Reply += Chunk.first(Done);
            }
            hc::index::FrameHeader Header{};
            if (Reply.size() >= qsizetype(sizeof(Header))) {
                std::memcpy(&Header, Reply.constData(), sizeof(Header));
                if (Reply.size() >= qsizetype(sizeof(Header) + Header.length_)) return std::pair{Header, Reply.sliced(sizeof(Header), Header.length_)};
            }
            if (Until.hasExpired()) return std::nullopt;
            Sleep(20);
        }
    }
}

class IndexTest final : public QObject
{
    Q_OBJECT
private slots:
    void contentOracle()
    {
        using namespace hc::index::content::bench;
        const auto Fixture = LoadCorpus();
        QVERIFY(Fixture);
        QVERIFY(!Fixture->documents_.isEmpty());
        QVERIFY(!Fixture->queries_.isEmpty());
        const auto Actual = Oracle(Fixture->queries_, Fixture->documents_);
        QCOMPARE(Actual.size(), Fixture->expected_.size());
        for (size_t I = 0; I < Actual.size(); ++I) {
            QVERIFY2(Actual[I] == Fixture->expected_[I], qPrintable(Fixture->queries_[I]));
        }
    }

    void contentTokenizer()
    {
        using namespace hc::index::content;
        QCOMPARE(NormalizeText(u"A\t\x00a0\nCafe\u0301  🐰"), QStringLiteral("a café 🐰"));
        QCOMPARE(NormalizeText(u"A  B", {.collapseWhitespace_ = false}), QStringLiteral("a  b"));
        QCOMPARE(NormalizeText(u"<p>Caf&eacute;&nbsp; &amp; 🐰</p><style>x {color:red}</style><script>abc</script>",
            {.stripHtml_ = true}).trimmed(), QStringLiteral("café & 🐰"));
        QCOMPARE(NormalizeText(u"<pre data-x='>'>one <code>&#x1f430;</code></pre><!-- hidden --><p>two &unknown;</p>",
            {.stripHtml_ = true}).trimmed(), QStringLiteral("one 🐰 two &unknown;"));
        QCOMPARE(NormalizeText(u"<b>A</b>"), QStringLiteral("<b>a</b>"));

        std::vector<Occurrence> Output;
        Tokenize(u"return:null", Output);
        QCOMPARE(Output.size(), size_t(11));
        QVERIFY(std::none_of(Output.begin(), Output.end(), [](auto Hit) { return Hit.gram_ & InitialGram; }));
        Tokenize(u"x🐰검색", Output);
        const std::array<CodePoint, 3> Literal{U'x', U'🐰', U'검'};
        const std::array<CodePoint, 2> Initial{U'ㄱ', U'ㅅ'};
        QCOMPARE(Output.front().gram_, MakeGram(Literal));
        QVERIFY(std::any_of(Output.begin(), Output.end(), [&](auto Hit) {
            return Hit.gram_ == MakeGram(Initial, true) && Hit.position_ == 2;
        }));
        Tokenize(u"abc", Output);
        QCOMPARE(Output.front().mask_, quint16(1));
        Tokenize(u"abcd", Output);
        QCOMPARE(Output.front().mask_, quint16(1 | NextCharacterBit(U'd')));
    }

    void contentHtmlEntities()
    {
        using namespace hc::index::content;
        const NormalizeOptions PreserveSpaces{.stripHtml_ = true, .collapseWhitespace_ = false};
        QCOMPARE(NormalizeText(u"&AElig; &OElig; &Omega; &there4; &mdash; &nbsp; &zwnj; &amp; &lt; &quot;", PreserveSpaces),
            QStringLiteral("æ œ ω ∴ — \u00a0 \u200c & < \""));
        QCOMPARE(NormalizeText(u"&#65; &#X41; &#128032; &#x1F420; &#x80;", PreserveSpaces),
            QStringLiteral("a a 🐠 🐠 \u0080"));
        QCOMPARE(NormalizeText(u"&amp &#65 &#x41 &unknown; &apos; &AMP; &#; &#x; &#xg; &#-1; &", PreserveSpaces),
            QStringLiteral("&amp &#65 &#x41 &unknown; &apos; &amp; &#; &#x; &#xg; &#-1; &"));
        QCOMPARE(NormalizeText(u"&#0; &#55296; &#xDFFF; &#1114112; &#x110000; &#999999999999999999999999999999999999;", PreserveSpaces),
            QStringLiteral("� � � � � �"));
        QCOMPARE(NormalizeText(u"&#00000000000000000000000000000000000065;", PreserveSpaces), QStringLiteral("a"));
        QCOMPARE(NormalizeText(u"<b>&AElig; &#65;</b>"), QStringLiteral("<b>&aelig; &#65;</b>"));
    }

    void contentQueryOracle()
    {
        using namespace hc::index::content;
        using namespace bench;
        const auto Fixture = LoadCorpus();
        QVERIFY(Fixture);
        MemoryIndex Index;
        for (const auto& Text : Fixture->documents_) Index.Add(NormalizeText(Text));
        Index.Seal();
        for (qsizetype I = 0; I < Fixture->queries_.size(); ++I) {
            const auto Plan = PlanQuery(Fixture->queries_[I]);
            const auto Hits = FindCandidates(Index, Plan);
            QVERIFY(Hits);
            const auto Page = VerifyPage(Index, Plan, *Hits, 0, Index.DocumentCount() + 1);
            QVERIFY(Page);
            QVERIFY(!Page->approximate_);
            auto Rows = Page->rows_;
            for (auto& Id : Rows) ++Id;
            QVERIFY2(Rows == Fixture->expected_[I], qPrintable(Fixture->queries_[I]));
            const auto Count = CountExact(Index, Plan, *Hits);
            QVERIFY(Count);
            QCOMPARE(*Count, Fixture->expected_[I].size());
        }
        const auto Initial = PlanQuery(u"ㄱㅅㅌㅇ");
        const auto Reads = Index.BodyReads();
        const auto Exact = FindCandidates(Index, Initial);
        QVERIFY(Exact && Exact->exact_);
        QCOMPARE(Exact->documents_.size(), size_t(1));
        QCOMPARE(Index.BodyReads(), Reads);

        const auto Common = PlanQuery(u"include");
        const auto Hits = FindCandidates(Index, Common);
        QVERIFY(Hits && !Hits->exact_);
        const auto First = VerifyPage(Index, Common, *Hits, 1, 1);
        QVERIFY(First && First->approximate_);
        QCOMPARE(First->rows_, DocumentIds{3});
        QCOMPARE(First->count_, uint64_t(3));
        const std::atomic_bool Cancel = true;
        QVERIFY(!FindCandidates(Index, Common, &Cancel));
        QVERIFY(!VerifyPage(Index, Common, *Hits, 0, 1, &Cancel));
        QVERIFY(!CountExact(Index, Common, *Hits, &Cancel));
    }

    void contentSegmentRoundTrip()
    {
        using namespace hc::index::content;
        using namespace bench;
        QTemporaryDir Folder;
        QVERIFY(Folder.isValid());
        const auto Fixture = LoadCorpus();
        QVERIFY(Fixture);
        ContentSegmentWriter Writer(Folder.path(), 64);
        ContentSegmentWriter Compact(4096);
        const auto AppendCompact = [&](ContentId Id, QStringView Text) {
            const auto Prepared = PrepareContent(Text);
            return Prepared && Compact.AddPrepared(Id, *Prepared);
        };
        qsizetype BodyBytes = 0;
        for (qsizetype I = 0; I < Fixture->documents_.size(); ++I) {
            const auto Text = NormalizeText(Fixture->documents_[I]);
            BodyBytes += Text.toUtf8().size();
            QVERIFY(Writer.Add(ContentId(I + 100), Text));
            QVERIFY(AppendCompact(ContentId(I + 100), Text));
        }
        const auto Pad = format::BodyBlockBytes - (1 + BodyBytes) % format::BodyBlockBytes;
        const auto Long = QString(Pad, u'z') + QStringLiteral("🚲") + QString(format::BodyBlockBytes, u'z');
        QVERIFY(Writer.Add(99, Long));
        QVERIFY(AppendCompact(99, Long));
        const auto Path = Folder.filePath("index.hcci");
        QVERIFY(Writer.Finish(Path));
        ContentSegmentReader Index;
        QVERIFY(Index.Open(Path, true));
        QBuffer CompactImage;
        QVERIFY(CompactImage.open(QIODevice::ReadWrite));
        QVERIFY(Compact.WriteImage(CompactImage, format::RecordAlignment));
        ContentSegmentReader DecodedCompact;
        QVERIFY(DecodedCompact.OpenView(CompactImage.data(), format::RecordAlignment, true));
        for (const auto* Section : {"dict", "pm", "cpos", "docs", "blocks", "body", "meta"})
            QVERIFY2(Index.Section(Section) == DecodedCompact.Section(Section), Section);
        QCOMPARE(Index.DocumentCount(), Fixture->documents_.size() + 1);
        QCOMPARE(Index.ReadBody(Index.DocumentCount() - 1).value_or(QString{}), Long);
        ContentSegmentReader::Stream Stream(Index);
        BodyStore::Cache StreamCache;
        QCOMPARE(Stream.ReadBody(Index.DocumentCount() - 1, StreamCache).value_or(QString{}), Long);
        QCOMPARE(Index.ContentOf(Index.DocumentCount() - 1).value_or(0), ContentId(99));
        for (qsizetype I = 0; I < Fixture->queries_.size(); ++I) {
            const auto Plan = PlanQuery(Fixture->queries_[I]);
            const auto Hits = FindCandidates(Index, Plan);
            QVERIFY(Hits);
            const auto Page = VerifyPage(Index, Plan, *Hits, 0, Index.DocumentCount() + 1);
            QVERIFY(Page && !Page->approximate_);
            auto Rows = Page->rows_;
            for (auto& Id : Rows) ++Id;
            QVERIFY2(Rows == Fixture->expected_[I], qPrintable(Fixture->queries_[I]));
        }

        Postings Rows;
        PositionWriter PositionCodec;
        for (uint32_t I = 0; I < 513; ++I) {
            Rows.push_back({2 * I, 1});
            PositionCodec.Append(std::array<uint32_t, 2>{I, I + 9});
        }
        const auto EncodedPositions = PositionCodec.Finish();
        for (const uint32_t Documents : {1200u, 5000u}) {
            const auto Encoded = EncodePostings(Rows, Documents);
            QVERIFY(Encoded);
            QCOMPARE(Encoded->bitmap_, Documents == 1200);
            Postings Decoded;
            QVERIFY(DecodePostings(Encoded->bytes_, uint32_t(Rows.size()), Documents, Encoded->bitmap_, Decoded));
            QCOMPARE(Decoded.size(), Rows.size());
            for (size_t I = 0; I < Rows.size(); ++I) {
                QCOMPARE(Decoded[I].document_, Rows[I].document_);
                QCOMPARE(Decoded[I].mask_, Rows[I].mask_);
            }
            for (const uint32_t I : {0u, 127u, 128u, 129u, 256u, 512u}) {
                const auto Ordinal = PostingOrdinal(Encoded->bytes_, uint32_t(Rows.size()), Documents, Encoded->bitmap_, 2 * I);
                QVERIFY(Ordinal);
                QCOMPARE(*Ordinal, I);
                std::vector<uint32_t> Positions;
                QVERIFY(DecodePositions(EncodedPositions, uint32_t(Rows.size()), *Ordinal, Positions));
                QCOMPARE(Positions.size(), size_t(2));
                QCOMPARE(Positions[0], I);
                QCOMPARE(Positions[1], I + 9);
            }
            QVERIFY(!PostingOrdinal(Encoded->bytes_, uint32_t(Rows.size()), Documents, Encoded->bitmap_, 1));
        }
    }

    void contentSegmentCorrupt()
    {
        using namespace hc::index;
        using namespace content;
        QCOMPARE(hc::storage::Crc32c("123456789", 9), 0xe3069283u);
        const auto Seed = hc::storage::Crc32c("1234", 4);
        QCOMPARE(hc::storage::Crc32c("56789", 5, Seed), 0xe3069283u);
        QCOMPARE(~hc::storage::crc32c_detail::software(reinterpret_cast<const uint8_t*>("123456789"), 9, UINT32_MAX), 0xe3069283u);
        QTemporaryDir Folder;
        QVERIFY(Folder.isValid());
        ContentSegmentWriter Writer(Folder.path(), 32);
        QVERIFY(Writer.Add(1, u"synthetic red bird"));
        const auto Path = Folder.filePath("index.hcci");
        QVERIFY(Writer.Finish(Path));
        QFile File(Path);
        QVERIFY(File.open(QIODevice::ReadOnly));
        const auto Original = File.readAll();
        File.close();
        SegmentImage Image;
        QVERIFY(Image.Open(Original, format::SectionAlignment));
        QVERIFY(Image.VerifySections());
        auto Corrupt = Original;
        const auto Offset = Image.Section("body").data() - Original.constData();
        Corrupt[Offset] = char(Corrupt.at(Offset) ^ 1);
        ContentSegmentReader Reader;
        QVERIFY(Reader.OpenView(Corrupt, format::SectionAlignment));
        QVERIFY(!Reader.VerifySections());
        QVERIFY(!Reader.OpenView(Corrupt, format::SectionAlignment, true));
        Corrupt = Original;
        Corrupt[100] = char(Corrupt.at(100) ^ 1);
        QVERIFY(!Reader.OpenView(Corrupt, format::SectionAlignment));

        QBuffer Embedded;
        QVERIFY(Embedded.open(QIODevice::ReadWrite));
        QVERIFY(Writer.WriteImage(Embedded, format::RecordAlignment));
        QVERIFY(Reader.OpenView(Embedded.data(), format::RecordAlignment, true));
        QCOMPARE(Reader.ReadBody(0).value_or(QString{}), QStringLiteral("synthetic red bird"));
    }

    void contentBuildMemory()
    {
        using namespace hc::index::content;
        QTemporaryDir Folder;
        QVERIFY(Folder.isValid());
        const QDir Root(Folder.path());
        QVERIFY(Root.mkdir(".hc-content-run-orphan"));
        QVERIFY(Root.mkdir(".hc-content-run-custom"));
        QFile Marker(Folder.filePath(".hc-content-run-orphan/owner"));
        QVERIFY(Marker.open(QIODevice::WriteOnly));
        QCOMPARE(Marker.write("HCCIRUN1"), 8);
        Marker.close();
        constexpr uint32_t Limit = 31;
        ContentSegmentWriter Writer(Folder.path(), Limit);
        QVERIFY(!Root.exists(".hc-content-run-orphan"));
        QVERIFY(Root.exists(".hc-content-run-custom"));
        // 많은 작은 run을 만들어 병합 팬인 제한도 통과하게 한다.
        for (uint32_t I = 0; I < 200; ++I) {
            const auto Text = QStringLiteral("token %1 바다새 가나다라마 가나다라마").arg(I);
            QVERIFY(Writer.Add(I, Text));
        }
        ContentSegmentWriter::CleanupAbandoned(Folder.path());
        const auto Path = Folder.filePath("bounded.hcci");
        QVERIFY(Writer.Finish(Path));
        QCOMPARE(Writer.PeakBufferedRows(), Limit);
        auto Index = std::make_shared<ContentSegmentReader>();
        QVERIFY(Index->Open(Path, true));
        const auto Plan = PlanQuery(u"ㄱㄴㄷㄹㅁ");
        const auto Hits = FindCandidates(*Index, Plan);
        QVERIFY(Hits && Hits->exact_);
        QCOMPARE(Hits->documents_.size(), size_t(200));
        QVERIFY(Index->PostingRows() > 32 * Limit);
        const auto MergedPath = Folder.filePath("merged.hcci");
        QFile Merged(MergedPath);
        QVERIFY(Merged.open(QIODevice::WriteOnly));
        QVERIFY(MergeContentSegments(Merged, format::SectionAlignment, Folder.filePath("fold"),
            std::array{Index}, [](ContentId Id) { return Id % 2 == 0; }, {}));
        Merged.close();
        ContentSegmentReader Result;
        QVERIFY(Result.Open(MergedPath, true));
        const auto After = FindCandidates(Result, Plan);
        QVERIFY(After && After->exact_);
        QCOMPARE(After->documents_.size(), size_t(100));
        for (auto Id : After->documents_)
            QCOMPARE(Result.ContentOf(Id).value_or(UINT32_MAX), Id * 2);
    }

    void contentPendingReplay()
    {
        using namespace hc::index;
        using namespace content;
        QTemporaryDir Folder;
        QVERIFY(Folder.isValid());
        const FileKey Original{1, 0}, Copy{2, 0};
        const auto Text = QString(260000, QChar(0xac00)) + " keepword";
        const auto Key = syntheticContentKey(Text);
        const ContentCursor Cursor{22, 410};
        std::shared_ptr<VolumeSearch> Held;
        {
            VolumeStore Store(Folder.path(), "vol-slices");
            QVERIFY(Store.Open());
            QVERIFY(Store.Upsert(Original, {42, 1}, Key, Text));
            const std::atomic_bool Stop{false};
            QCOMPARE(Store.ReadBody(Original, 42, 1, Stop).value_or(QString{}), Text);
            QVERIFY(!Store.ReadBody(Original, 42, 2, Stop));
            QVERIFY(!Store.ReadBody(Original, 41, 1, Stop));
            Held = Store.Search(u"keepword");
            QVERIFY(Held);
            QVERIFY(Store.Remove(Original));
            QVERIFY(Store.Upsert(Copy, {42, 2}, Key, std::nullopt));
            const auto New = QString("changedword");
            QVERIFY(Store.Upsert(Original, {11, 3}, syntheticContentKey(New), New));
            const auto Page = volumeRows(Store, u"keepword");
            QVERIFY(Page && Page->size() == 1 && Page->front() == Copy);
            QVERIFY(Store.Commit(Cursor));
            QCOMPARE(Store.ReadBody(Copy, 42, 2, Stop).value_or(QString{}), Text);
            QCOMPARE(Store.ReadBody(Original, 11, 3, Stop).value_or(QString{}), New);
            QVERIFY(!Store.ReadBody(Original, 42, 1, Stop));
            QVERIFY(Store.Stats().deltaRecords_ >= 2);
        }
        const auto Old = Held->Page(0, 10);
        QVERIFY(Old && Old->rows_.size() == 1 && Old->rows_.front() == Original);
        // 마지막 묶음만 유실된 저널은 앞 묶음을 볼 수 있으나 USN을 건너뛰면 안 된다.
        {
            const auto Path = Folder.filePath("vol-interrupted.hccj");
            QVERIFY(QFile::copy(Folder.filePath("vol-slices.hccj"), Path));
            qint64 Length = 0;
            {
                ContentJournal Journal(Path);
                const auto Records = Journal.Open();
                QVERIFY(Records && Records->size() >= 3);
                Length = qint64(Records->back().start_);
            }
            QVERIFY(QFile::resize(Path, Length));
            VolumeStore Prefix(Folder.path(), "vol-interrupted");
            QVERIFY(Prefix.Open());
            QCOMPARE(Prefix.Cursor().usn_, quint64(0));
            const auto First = volumeRows(Prefix, u"keepword");
            QVERIFY(First && First->size() == 1 && First->front() == Original);
        }
        VolumeStore Reopened(Folder.path(), "vol-slices");
        QVERIFY(Reopened.Open());
        QVERIFY(Reopened.Cursor() == Cursor);
        const auto Kept = volumeRows(Reopened, u"keepword");
        const auto Changed = volumeRows(Reopened, u"changedword");
        QVERIFY(Kept && Kept->size() == 1 && Kept->front() == Copy);
        QVERIFY(Changed && Changed->size() == 1 && Changed->front() == Original);
    }

    void contentPendingSearchMeasure()
    {
        if (!qEnvironmentVariableIsSet("HC_INDEX_PERF")) QSKIP("HC_INDEX_PERF=1");
        using namespace hc::index;
        using namespace content;
        QTemporaryDir Folder;
        QVERIFY(Folder.isValid());
        VolumeStore Store(Folder.path(), "vol-latency");
        QVERIFY(Store.Open());
        QRandomGenerator Random(44);
        QElapsedTimer Total, Timer;
        Total.start();
        std::shared_ptr<VolumeSearch> Held;
        for (quint64 I = 1; I <= 364; ++I) {
            QString Body = "testmarker ";
            for (int J = 0; J < 4096; ++J) Body += QChar(ushort('a' + Random.bounded(26)));
            QVERIFY(Store.Upsert({I, 0}, {4107, 1}, syntheticContentKey(Body), Body));
            if (I % 40 && I <= 360) continue;
            Timer.start();
            const auto Miss = Store.Search(u"missingxyz");
            QVERIFY(Miss && Miss->ExactCount() == 0);
            qInfo() << "pending docs" << I << "search-us" << Timer.nsecsElapsed() / 1000;
            const auto Hit = Store.Search(u"testmarker");
            QVERIFY(Hit && Hit->ExactCount() == I);
            if (I == 360) Held = Hit;
        }
        QVERIFY(Store.Remove({1, 0}));
        QVERIFY(Held && Held->ExactCount() == 360);
        const auto Before = Store.Search(u"testmarker");
        QVERIFY(Before && Before->ExactCount() == 363);
        Timer.start();
        QVERIFY(Store.Commit());
        qInfo() << "commit-us" << Timer.nsecsElapsed() / 1000 << "total-ms" << Total.elapsed()
                << "journal" << Store.Stats().journalBytes_;
        const auto After = Store.Search(u"testmarker");
        QVERIFY(After && After->ExactCount() == 363);
    }

    void directoryCollectBatches()
    {
        using namespace hc::index;
        QTemporaryDir Root, Data;
        QVERIFY(Root.isValid() && Data.isValid());
        const bool Measure = qEnvironmentVariableIsSet("HC_INDEX_PERF");
        const int Groups = Measure ? 500 : 6;
        const int PerGroup = Measure ? 100 : 4;
        // NTFS가 새 파일의 마지막 쓰기 시각을 닫은 뒤에 반영해도 두 번의 열거가 같은 입력을 보도록 한다.
        const auto Epoch = QDateTime::fromSecsSinceEpoch(1700000000, QTimeZone::UTC);
        const std::atomic_bool Stop = false;
        for (int I = 0; I < Groups; ++I) {
            const auto Dir = Root.filePath(QStringLiteral("폴더-%1").arg(I));
            QVERIFY(QDir().mkpath(Dir));
            for (int J = 0; J < PerGroup; ++J) {
                QFile File(Dir + QStringLiteral("/item-%1.txt").arg(J));
                QVERIFY(File.open(QIODevice::WriteOnly));
                QVERIFY(File.setFileTime(Epoch.addSecs(J), QFileDevice::FileModificationTime));
            }
            const auto Handle = CreateFileW(QDir::toNativeSeparators(Dir).toStdWString().c_str(), FILE_WRITE_ATTRIBUTES,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
            QVERIFY(Handle != INVALID_HANDLE_VALUE);
            ULARGE_INTEGER Ticks{};
            Ticks.QuadPart = (Epoch.toSecsSinceEpoch() + I + 11644473600LL) * 10000000;
            const FILETIME Modified{Ticks.LowPart, Ticks.HighPart};
            const auto Ok = SetFileTime(Handle, nullptr, nullptr, &Modified);
            CloseHandle(Handle);
            QVERIFY(Ok);
        }
        for (int I = 0; I < 520; ++I) {
            QFile File(Root.filePath(QStringLiteral("ignore-%1.tmp").arg(I)));
            QVERIFY(File.open(QIODevice::WriteOnly));
        }
        NameIndex Serial;
        for (int I = 0; I < (Measure ? 6 : 2); ++I) {
            const auto Path = Data.filePath(QString::number(I) + ".hcix");
            QElapsedTimer Timer;
            Timer.start();
            QVERIFY(NameIndex::Build(Root.path(), Path, ScopeRules({"*.tmp"}, true, I ? 4 : 1), Stop));
            if (Measure) qInfo() << "directory-build" << I << "us" << Timer.nsecsElapsed() / 1000;
            NameIndex Parallel;
            auto& Index = I ? Parallel : Serial;
            QVERIFY(Index.Open(Path, Root.path()));
            QCOMPARE(Index.Count(), Groups * (PerGroup + 1));
            QVERIFY(Index.IncompleteFolders().empty());
            if (!I) continue;
            for (quint32 Row = 0; Row < Index.Count(); ++Row) {
                const auto Old = Serial.Find(Index.FileId(Row));
                QCOMPARE(Old.size(), size_t(1));
                QCOMPARE(Index.PathOf(Row), Serial.PathOf(Old.front()));
                QCOMPARE(Index.Size(Row), Serial.Size(Old.front()));
                QCOMPARE(Index.Modified(Row), Serial.Modified(Old.front()));
                QCOMPARE(Index.Attributes(Row), Serial.Attributes(Old.front()));
                QVERIFY(Index.Parent(Row) == VolumeRoot || Index.Parent(Row) < Row);
            }
        }
    }

    void folderLeafInsertion()
    {
        using namespace hc::index;
        QTemporaryDir Root, Data;
        QVERIFY(Root.isValid() && Data.isValid());
        std::atomic_bool Stop = false;
        const auto Path = Data.filePath("base.hcix");
        QVERIFY(NameIndex::Build(Root.path(), Path, ScopeRules({}, true, 1), Stop));
        auto Base = std::make_shared<NameIndex>();
        QVERIFY(Base->Open(Path, Root.path()));
        VolumeView View;
        View.base_ = Base;
        QList<DeltaRecord> Rows;
        const int N = qEnvironmentVariableIsSet("HC_INDEX_PERF") ? 90000 : 20;
        for (int I = 0; I < N; ++I)
            Rows.append(DeltaRecord{{quint64(I + 1), 44}, {{}, QByteArray::number(100000 + I), 1, 1, FILE_ATTRIBUTE_NORMAL}});
        View.ApplyTree(Rows);
        const FileKey New{999999, 44};
        const DeltaRecord Folder{New, {{}, "folder", 0, 1, FILE_ATTRIBUTE_DIRECTORY}};
        QElapsedTimer Timer;
        Timer.start();
        VolumeView Next = View;
        Next.ApplyTree({Folder});
        if (N > 20) qInfo() << "folder-add-us" << Timer.nsecsElapsed() / 1000;
        QCOMPARE(Next.EntryCount(), View.EntryCount() + 1);
        QCOMPARE(Next.ActualPath(New), Root.filePath("folder"));
        QVERIFY(View.ActualPath(New).isEmpty());
        QCOMPARE(Next.Folder(Root.path()), View.Folder(Root.path()));
        // 뒤늦게 나타난 부모는 숨은 자식의 경로와 합계까지 복원해야 한다.
        const FileKey Child{999998, 44};
        View.ApplyTree({{Child, {New, "child", 9, 1, FILE_ATTRIBUTE_NORMAL}}});
        QVERIFY(View.ActualPath(Child).isEmpty());
        View.ApplyTree({Folder});
        QCOMPARE(View.ActualPath(Child), Root.filePath("folder/child"));
        QCOMPARE(View.Folder(Root.path()).value_or(0), quint64(N + 9));
    }

    void contentIncremental()
    {
        using namespace hc::index;
        using namespace content;
        QTemporaryDir Folder;
        QVERIFY(Folder.isValid());
        VolumeOptions Options;
        Options.commitSeconds_ = 0;
        Options.buildRows_ = 1024;
        VolumeStore Updated(Folder.path(), "vol-updated", Options);
        VolumeStore Fresh(Folder.path(), "vol-fresh", Options);
        QVERIFY(Updated.Open());
        QVERIFY(Fresh.Open());
        const QStringList Texts{"amber rabbit", "scarlet chair", "purple rabbit", "black table", "red fox"};
        std::vector<ContentKey> Keys;
        for (const auto& Text : Texts) Keys.push_back(syntheticContentKey(Text));
        constexpr uint64_t Count = 10'000;
        for (uint64_t I = 0; I < Count; ++I) {
            const auto K = I % 2;
            QVERIFY(Updated.Upsert({I + 1, 5}, {24, 53}, Keys[K], Texts[K]));
        }
        QVERIFY(Updated.Commit(ContentCursor{7, 120}));
        QVERIFY(Updated.RebuildBase());
        const auto Before = Updated.Search(u"amber rabbit");
        QVERIFY(Before);
        QCOMPARE(Before->ExactCount().value_or(0), Count / 2);
        for (uint64_t I = 0; I < Count; ++I) {
            // 크기와 수정 시각이 같아도 다른 원본 해시를 전달하면 문서가 바뀐다.
            const auto K = (I % 3) + 2;
            QVERIFY(Updated.Upsert({I + 1, 5}, {24, 53}, Keys[K], Texts[K]));
            QVERIFY(Fresh.Upsert({I + 1, 5}, {24, 53}, Keys[K], Texts[K]));
        }
        QVERIFY(Updated.Commit(ContentCursor{7, 121}));
        QVERIFY(!Updated.Commit(ContentCursor{7, 119}));
        QVERIFY(Fresh.RebuildBase());
        for (const auto& Query : QStringList{"rabbit", "table", "amber", "red fox", "absent"}) {
            const auto A = volumeRows(Updated, Query);
            const auto B = volumeRows(Fresh, Query);
            QVERIFY(A && B);
            QCOMPARE(*A, *B);
        }
        QCOMPARE(Before->ExactCount().value_or(0), Count / 2);
        QCOMPARE(Updated.Stats().catalog_.contents_, uint64_t(3));
    }

    void contentRelocate()
    {
        using namespace hc::index;
        using namespace content;
        QTemporaryDir Folder;
        QVERIFY(Folder.isValid());
        VolumeStore Source(Folder.path(), "vol-source");
        VolumeStore Target(Folder.path(), "vol-target");
        QVERIFY(Source.Open());
        QVERIFY(Target.Open());
        const QString Text = "sample envelope";
        const auto Hash = syntheticContentKey(Text);
        QVERIFY(Source.Upsert({1, 7}, {20, 30}, Hash, Text));
        QVERIFY(Source.Upsert({2, 7}, {20, 30}, Hash, std::nullopt));
        QVERIFY(Source.Upsert({4, 7}, {20, 30}, Hash, std::nullopt));
        QVERIFY(Source.Relocate({1, 7}, {20, 30, 3, 4}));
        QVERIFY(Source.RebuildBase());
        const auto Changes = Source.Reconcile([](const NameVisitor& Visit) {
            // 속성만 바뀌면 다시 읽지 않는다. 추출 형식 변경은 별도로 확인한다.
            return Visit({1, 7}, {20, 30, 3, 0}) && Visit({3, 7}, {30, 40}) && Visit({4, 7}, {20, 31});
        });
        QVERIFY(Changes);
        QCOMPARE(Changes->size(), size_t(3));
        QCOMPARE((*Changes)[0].key_.low_, quint64(2));
        QVERIFY((*Changes)[0].removed_);
        QCOMPARE((*Changes)[1].key_.low_, quint64(3));
        QVERIFY(!(*Changes)[1].removed_);
        QCOMPARE((*Changes)[2].key_.low_, quint64(4));
        QVERIFY(!(*Changes)[2].removed_);

        const auto Reformatted = Source.Reconcile([](const NameVisitor& Visit) {
            return Visit({1, 7}, {20, 30, 0, 4}) && Visit({2, 7}, {20, 30}) && Visit({4, 7}, {20, 30});
        });
        QVERIFY(Reformatted && Reformatted->size() == 1 && !Reformatted->front().removed_);
        QCOMPARE(Reformatted->front().key_.low_, quint64(1));

        QVERIFY(Source.Remove({1, 7}));
        QVERIFY(!Target.HasContent(Hash));
        QVERIFY(Target.Upsert({71, 9}, {20, 30}, Hash, Text));
        const auto SourceRows = volumeRows(Source, u"envelope"), TargetRows = volumeRows(Target, u"envelope");
        QVERIFY(SourceRows && TargetRows);
        QCOMPARE(SourceRows->size(), size_t(2));
        QCOMPARE(TargetRows->size(), size_t(1));
        QCOMPARE(TargetRows->front().low_, quint64(71));
    }

    void contentDedupe()
    {
        using namespace hc::index;
        using namespace content;
        QTemporaryDir Folder;
        QVERIFY(Folder.isValid());
        VolumeStore Store(Folder.path(), "vol-dedupe");
        QVERIFY(Store.Open());
        const QString Text = "example violet";
        const auto Hash = syntheticContentKey(Text);
        QVERIFY(Store.Upsert({1, 0}, {10, 12}, Hash, Text, {DocState::Truncated}));
        QVERIFY(Store.HasContent(Hash));
        QVERIFY(Store.Upsert({2, 0}, {10, 13}, Hash, std::nullopt));
        QCOMPARE(Store.Stats().catalog_.truncated_, uint64_t(2));
        QCOMPARE(Store.Stats().catalog_.contents_, uint64_t(1));
        const auto Before = Store.Search(u"violet");
        QVERIFY(Before);
        auto Ordered = Store.Search(u"example violet", {}, [](FileKey A, FileKey B) { return A > B; });
        QVERIFY(Ordered);
        const auto Page = Ordered->Page(0, 1);
        QVERIFY(Page && Page->approximate_);
        QCOMPARE(Page->rows_.front().low_, quint64(2));
        std::optional<uint64_t> Exact;
        auto Verify = Ordered->CountAsync({}, [&](auto Count) { Exact = Count; });
        Verify.get();
        QCOMPARE(Exact.value_or(0), uint64_t(2));
        QVERIFY(Store.Remove({1, 0}));
        const auto Current = volumeRows(Store, u"violet");
        QVERIFY(Current);
        QCOMPARE(Current->size(), size_t(1));
        QCOMPARE(Current->front().low_, quint64(2));
        QCOMPARE(Before->ExactCount().value_or(0), uint64_t(2));
        QVERIFY(Store.Upsert({3, 0}, {10, 12}, syntheticContentKey(Text, 2), std::nullopt, {DocState::Failed, 9}));
        QVERIFY(Store.Upsert({4, 0}, {10, 13}, syntheticContentKey(Text, 2), std::nullopt));
        QCOMPARE(Store.Stats().catalog_.failed_, uint64_t(2));
        QVERIFY(Store.RebuildBase());
        const auto Base = Folder.filePath("vol-dedupe-c1.hcci");
        auto Hold = Store.Search(u"violet");
        QVERIFY(Hold);
        QVERIFY(Store.RebuildBase());
        QVERIFY(QFileInfo::exists(Base));
        Hold.reset();
        QTRY_VERIFY_WITH_TIMEOUT(!QFileInfo::exists(Base), 500);

        // 기본 콘텐츠의 참조가 모두 사라져도 같은 본문을 다시 참조하면 검색에 복귀한다.
        QVERIFY(Store.Remove({2, 0}));
        const auto Removed = volumeRows(Store, u"violet");
        QVERIFY(Removed && Removed->empty());
        QVERIFY(Store.Upsert({5, 0}, {10, 14}, Hash, std::nullopt));
        const auto Restored = volumeRows(Store, u"violet");
        QVERIFY(Restored);
        QCOMPARE(*Restored, (std::vector<FileKey>{{5, 0}}));
        const auto Filtered = Store.Search(u"violet", [](const CatalogFile& File) { return File.key_.low_ == 5; });
        QVERIFY(Filtered);
        QCOMPARE(Filtered->ExactCount().value_or(0), uint64_t(1));
    }

    void contentWordBoundary()
    {
        using namespace hc::index;
        using namespace content;
        QTemporaryDir Folder;
        QVERIFY(Folder.isValid());
        VolumeOptions Options;
        Options.commitSeconds_ = 0;
        VolumeStore Store(Folder.path(), "vol-boundary", Options);
        QVERIFY(Store.Open());
        const QStringList Documents{"봉구메모", "메모봉구", "x봉구y", "x、보광！y", "x🙂봉구🙂y", "x (봉구) y",
            "x  봉구y", "x봉구 y", "봉구", "x검은말y", "x𐄀봉구𐄀y", "abacus", "crab"};
        for (qsizetype I = 0; I < Documents.size(); ++I) {
            const auto Text = NormalizeText(Documents[I]);
            QVERIFY(Store.Upsert({quint64(I + 1), 1}, {quint64(Text.size()), 1}, syntheticContentKey(Text), Text));
            if (I == 4) QVERIFY(Store.RebuildBase());
        }
        const auto Check = [&](QStringView Query, ContentBoundary Boundary, std::initializer_list<uint64_t> Expected) {
            const auto Search = Store.Search(Query, {}, {}, nullptr, Boundary);
            QVERIFY(Search);
            const auto Estimate = Search->Page(0, 0);
            QVERIFY(Estimate && Estimate->approximate_);
            const auto First = Search->Page(0, 1);
            QVERIFY(First);
            if (Expected.size()) {
                QCOMPARE(First->rows_.size(), size_t(1));
                QCOMPARE(First->rows_.front().low_, *Expected.begin());
            } else QVERIFY(First->rows_.empty());
            QCOMPARE(Search->ExactCount().value_or(UINT64_MAX), uint64_t(Expected.size()));
            const auto All = Search->Page(0, UINT32_MAX);
            QVERIFY(All && !All->approximate_);
            std::vector<uint64_t> Keys;
            for (const auto Key : All->rows_) Keys.push_back(Key.low_);
            QCOMPARE(Keys, std::vector<uint64_t>(Expected));
        };
        Check(u"봉구", ContentBoundary::WordStart, {1, 6, 7, 9, 11});
        Check(u"봉구", ContentBoundary::WordEnd, {2, 6, 8, 9, 11});
        Check(u"ㅂㄱ", ContentBoundary::WordStart, {1, 4, 6, 7, 9, 11});
        Check(u"ㅂ구", ContentBoundary::WordEnd, {2, 6, 8, 9, 11});
        Check(u"검은말", ContentBoundary::WordStart, {});
        Check(u"ab", ContentBoundary::WordStart, {12});
        QVERIFY(Store.Commit());
        Check(u"ㅂㄱ", ContentBoundary::WordEnd, {2, 4, 6, 8, 9, 11});
        Check(u"ab", ContentBoundary::WordEnd, {13});
        QCOMPARE(Store.Search(u"봉구")->ExactCount().value_or(0), uint64_t(9));

        using namespace content::bench;
        const auto Start = Oracle({"ㅂㄱ", "ab"}, Documents, ContentBoundary::WordStart);
        const auto End = Oracle({"ㅂㄱ", "ab"}, Documents, ContentBoundary::WordEnd);
        QCOMPARE(Start, (Answers{{1, 4, 6, 7, 9, 11}, {12}}));
        QCOMPARE(End, (Answers{{2, 4, 6, 8, 9, 11}, {13}}));
    }

    void contentBatchRanks()
    {
        using namespace hc::index;
        using namespace content;
        QTemporaryDir Folder;
        QVERIFY(Folder.isValid());
        VolumeOptions Options;
        Options.commitSeconds_ = 0;
        VolumeStore Store(Folder.path(), "vol-ranks", Options);
        QVERIFY(Store.Open());
        const auto Rank = [](FileKey Key) -> quint64 { return Key.low_ == 1 ? UINT64_MAX : 2 - Key.low_ % 3; };
        const ContentOrder Order = [&](FileKey A, FileKey B) { return std::pair(Rank(A), A) < std::pair(Rank(B), B); };
        const auto Check = [&] {
            unsigned Calls = 0;
            const ContentRanks Ranks = [&](std::span<const FileKey> Files, std::span<quint64> Output) {
                ++Calls;
                if (Files.size() != Output.size()) return false;
                std::transform(Files.begin(), Files.end(), Output.begin(), Rank);
                return true;
            };
            constexpr auto Boundary = ContentBoundary::WordStart;
            const auto A = Store.Search(u"amber rabbit", {}, Order, nullptr, Boundary);
            const auto B = Store.Search(u"amber rabbit", {}, [](FileKey, FileKey) { return false; }, nullptr, Boundary, Ranks);
            QVERIFY(A && B);
            QCOMPARE(Calls, 1u);
            const auto Estimate = B->Page(0, 0);
            QVERIFY(Estimate && Estimate->approximate_);
            for (const auto Offset : {0u, 1u}) {
                const auto Before = A->Page(Offset, 2), After = B->Page(Offset, 2);
                QVERIFY(Before && After);
                QCOMPARE(After->rows_, Before->rows_);
                QCOMPARE(After->approximate_, Before->approximate_);
            }
            const auto Before = A->Page(0, UINT32_MAX), After = B->Page(0, UINT32_MAX);
            QVERIFY(Before && After);
            QCOMPARE(After->rows_, Before->rows_);
            QCOMPARE(B->ExactCount(), A->ExactCount());
        };
        const auto Add = [&](FileKey Key, const QString& Text) {
            return Store.Upsert(Key, {quint64(Text.size()), 1}, syntheticContentKey(Text), Text);
        };
        QVERIFY(Add({8, 4}, "amber rabbit trail"));
        QVERIFY(Add({1, 9}, "amber rabbit trail"));
        QVERIFY(Add({4, 1}, "midamber rabbit trail"));
        QVERIFY(Store.RebuildBase());
        Check();
        QVERIFY(Add({2, 3}, "amber rabbit fresh"));
        QVERIFY(Add({5, 4}, "amber rabbit trail"));
        Check();
        QVERIFY(Store.Commit());
        Check();
        QVERIFY(Store.RebuildBase());
        Check();

        unsigned Calls = 0;
        std::atomic_bool Cancel = false;
        const ContentRanks Reject = [&](auto, auto) { ++Calls; return false; };
        QVERIFY(!Store.Search(u"amber rabbit", {}, {}, &Cancel, ContentBoundary::None, Reject));
        QCOMPARE(Calls, 1u);
        const ContentRanks Stop = [&](auto, auto) { ++Calls; Cancel.store(true); return true; };
        QVERIFY(!Store.Search(u"amber rabbit", {}, {}, &Cancel, ContentBoundary::None, Stop));
        QCOMPARE(Calls, 2u);
        QVERIFY(!Store.Search(u"amber rabbit", {}, {}, &Cancel, ContentBoundary::None, Reject));
        QCOMPARE(Calls, 2u);
    }

    void contentCatalogBuildBudget()
    {
        using namespace hc::index;
        using namespace content;
        QTemporaryDir Folder;
        QVERIFY(Folder.isValid());
        VolumeOptions Options;
        Options.commitSeconds_ = 0;
        Options.updateBytes_ = 8192;
        const auto Removed = syntheticContentKey(QStringLiteral("budget marker 2"));
        uint64_t Generation = 0, Postings = 0, CatalogBytes = 0;
        {
            VolumeStore Store(Folder.path(), "vol-budget", Options);
            QVERIFY(Store.Open());
            for (uint64_t I = 1; I <= 60; ++I) {
                const auto Text = QStringLiteral("budget marker %1").arg(I);
                QVERIFY(Store.Upsert({I, 1}, {20, 1}, syntheticContentKey(Text), Text));
            }
            QVERIFY(Store.Stats().generation_ >= 2);
            QCOMPARE(Store.Stats().basePostings_, uint64_t(0));
            QVERIFY(Store.Remove({2, 1}));
            QVERIFY(Store.Relocate({3, 1}, {20, 2}));
            QVERIFY(Store.Commit(ContentCursor{9, 60}));
            const auto BeforeCheckpoint = Store.Stats().generation_;
            for (uint64_t I = 61; Store.Stats().generation_ == BeforeCheckpoint && I < 200; ++I)
                QVERIFY(Store.Upsert({I, 1}, {0, 0}, {}, {}, {DocState::Excluded}));
            const auto Stats = Store.Stats();
            QCOMPARE(Stats.generation_, BeforeCheckpoint + 1);
            Generation = Stats.generation_;
            Postings = Stats.deltaPostings_;
            CatalogBytes = Stats.baseBytes_;
            QVERIFY(Postings);
            QVERIFY(CatalogBytes);
            QCOMPARE(Stats.catalog_.contents_, uint64_t(59));
            const auto Rows = volumeRows(Store, u"budget marker");
            QVERIFY(Rows);
            QCOMPARE(Rows->size(), size_t(59));
            QVERIFY(std::find(Rows->begin(), Rows->end(), FileKey{2, 1}) == Rows->end());
        }
        {
            VolumeStore Resumed(Folder.path(), "vol-budget", Options);
            QVERIFY(Resumed.Open());
            QCOMPARE(Resumed.Cursor().usn_, uint64_t(60));
            QCOMPARE(Resumed.Stats().generation_, Generation);
            QCOMPARE(Resumed.Stats().baseBytes_, CatalogBytes);
            QCOMPARE(Resumed.Stats().deltaPostings_, Postings);
            QCOMPARE(Resumed.Stats().catalog_.contents_, uint64_t(59));
            QVERIFY(Resumed.HasContent(syntheticContentKey(QStringLiteral("budget marker 30"))));
            QVERIFY(Resumed.Upsert({500, 1}, {20, 3}, Removed, std::nullopt));
            const auto Rows = volumeRows(Resumed, u"budget marker");
            QVERIFY(Rows);
            QCOMPARE(Rows->size(), size_t(60));
            QVERIFY(std::find(Rows->begin(), Rows->end(), FileKey{500, 1}) != Rows->end());
            QVERIFY(Resumed.Remove({500, 1}));
            QVERIFY(Resumed.RebuildBase());
            QCOMPARE(Resumed.Stats().generation_, Generation + 1);
            QVERIFY(Resumed.Stats().basePostings_);
            QVERIFY(!Resumed.Stats().deltaPostings_);
        }
        VolumeStore Published(Folder.path(), "vol-budget", Options);
        QVERIFY(Published.Open());
        QCOMPARE(Published.Cursor().usn_, uint64_t(60));
        QVERIFY(!Published.HasContent(Removed));
        const auto Rows = volumeRows(Published, u"budget marker");
        QVERIFY(Rows);
        QCOMPARE(Rows->size(), size_t(59));
    }

    void contentPagedVerification()
    {
        using namespace hc::index;
        using namespace content;
        QTemporaryDir Folder;
        QVERIFY(Folder.isValid());
        VolumeOptions Options;
        Options.commitSeconds_ = 0;
        VolumeStore Store(Folder.path(), "vol-paged", Options);
        QVERIFY(Store.Open());
        std::vector<FileKey> Expected;
        for (uint64_t I = 1; I <= 96; ++I) {
            const QString Text = I % 3 ? QStringLiteral("include modular example") : QStringLiteral("preinclude modular example");
            QVERIFY(Store.Upsert({I, 1}, {24, 1}, syntheticContentKey(Text), Text));
            if (I % 3) Expected.push_back({I, 1});
            if (I == 32) QVERIFY(Store.RebuildBase());
        }
        const auto Search = Store.Search(u"include", {}, {}, nullptr, ContentBoundary::WordStart);
        QVERIFY(Search);
        const auto Estimate = Search->Page(0, 0);
        QVERIFY(Estimate && Estimate->approximate_ && Estimate->count_ == 96);
        const auto Check = [&](size_t Offset, uint32_t Limit) {
            const auto Page = Search->Page(Offset, Limit);
            QVERIFY(Page);
            const auto Start = std::min(Offset, Expected.size());
            const auto End = Start + std::min<size_t>(Limit, Expected.size() - Start);
            QCOMPARE(Page->rows_, (std::vector<FileKey>(Expected.begin() + Start, Expected.begin() + End)));
        };
        Check(0, 7);
        // 확정 전 건수는 대조한 후보의 일치 비율로 추정한다(후보 96, 실제 64). 예전에는 후보 수 96을 그대로 냈다.
        const auto Estimated = Search->Page(0, 7);
        QVERIFY(Estimated && Estimated->approximate_);
        QVERIFY2(Estimated->count_ >= 56 && Estimated->count_ <= 72, qPrintable(QString::number(Estimated->count_)));
        Check(12, 9);
        Check(3, 4);
        std::optional<uint64_t> Count;
        auto Exact = Search->CountAsync({}, [&](auto Total) { Count = Total; });
        Check(40, 18);
        Check(100, 9);
        Exact.get();
        QCOMPARE(Count, std::optional<uint64_t>(Expected.size()));
        const auto Final = Search->Page(0, 0);
        QVERIFY(Final && !Final->approximate_ && Final->count_ == Expected.size());
        std::atomic_bool Cancel = true;
        QVERIFY(!Search->Page(0, 4, &Cancel));
        QVERIFY(!Search->ExactCount(&Cancel));
        Cancel = false;
        QCOMPARE(Search->ExactCount(&Cancel), Count);
    }

    void contentCountBodyOrder()
    {
        using namespace hc::index;
        using namespace content;
        QTemporaryDir Folder;
        QVERIFY(Folder.isValid());
        VolumeOptions Options;
        Options.commitSeconds_ = 0;
        VolumeStore Store(Folder.path(), "vol-count", Options);
        QVERIFY(Store.Open());
        const auto Add = [&](uint64_t Id, QStringView Text) {
            const auto Normalized = NormalizeText(Text);
            return Store.Upsert({Id, 1}, {uint64_t(Text.size()), 1}, syntheticContentKey(Normalized), Normalized);
        };
        // 검색어의 UTF-8 문자가 블록 사이에 걸치고, 본문은 그 뒤에도 여러 블록을 차지한다.
        const auto Large = QString(format::BodyBlockBytes - 1, u'~')
            + QStringLiteral("🚲InClUdE return\t value 설정 함수") + QString(3 * format::BodyBlockBytes, u'~');
        QVERIFY(Add(4000, Large));
        QVERIFY(Add(4001, Large));
        QVERIFY(Add(4002, u"\ufeffinclude include하기 return value"));
        QVERIFY(Add(4003, u"index \ufeffinclude settings"));
        QVERIFY(Add(4004, u"include cafe\u0301 설정 함수 I/O"));
        for (uint64_t Id = 1; Id <= 1400; ++Id) {
            const auto Text = (Id % 3 ? QStringLiteral("InClUdE") : QStringLiteral("preinclude"))
                + QStringLiteral(" return value 설정 query 함수 io %1 ").arg(Id) + QString(210, u'x');
            QVERIFY(Add(1401 - Id, Text));
            if (Id == 700) QVERIFY(Store.RebuildBase());
        }

        const auto NameOrder = [](FileKey A, FileKey B) { return B < A; };
        const std::pair<QStringView, ContentBoundary> Queries[]{
            {u"include", ContentBoundary::None}, {u"IO", ContentBoundary::None}, {u"설정", ContentBoundary::None},
            {u"return   value", ContentBoundary::None}, {u"함ㅅ", ContentBoundary::None}, {u"함수 io", ContentBoundary::None},
            {u"🚲include", ContentBoundary::None}, {u"\ufeffinclude", ContentBoundary::None}, {u"café 설정", ContentBoundary::None},
            {u"include", ContentBoundary::WordStart}, {u"include", ContentBoundary::WordEnd}
        };
        for (const auto& [Query, Boundary] : Queries) {
            const auto Serial = Store.Search(Query, {}, NameOrder, nullptr, Boundary);
            const auto Parallel = Store.Search(Query, {}, NameOrder, nullptr, Boundary);
            QVERIFY(Serial && Parallel);
            const auto Expected = Serial->Page(0, UINT32_MAX);
            QVERIFY(Expected && !Expected->approximate_ && !Expected->rows_.empty());
            std::optional<uint64_t> Count;
            auto Job = Parallel->CountAsync({}, [&](auto Result) { Count = Result; });
            const auto First = Parallel->Page(0, 4);
            QVERIFY(First);
            const auto End = std::min<size_t>(4, Expected->rows_.size());
            QCOMPARE(First->rows_, (std::vector<FileKey>(Expected->rows_.begin(), Expected->rows_.begin() + End)));
            Job.get();
            QCOMPARE(Count, std::optional<uint64_t>(Expected->count_));
            const auto Cached = Parallel->Page(0, 0);
            QVERIFY(Cached && !Cached->approximate_);
            QCOMPARE(Cached->count_, Expected->count_);
            const auto All = Parallel->Page(0, UINT32_MAX);
            QVERIFY(All && !All->approximate_);
            QCOMPARE(All->rows_, Expected->rows_);
        }
    }

    void contentCountInvalidUtf8()
    {
        using namespace hc::index;
        using namespace content;
        QTemporaryDir Folder;
        QVERIFY(Folder.isValid());
        QString Path;
        {
            VolumeStore Store(Folder.path(), "vol-invalid");
            QVERIFY(Store.Open());
            QVERIFY(Store.Upsert({1, 1}, {7, 1}, syntheticContentKey(u"include"), QStringLiteral("include")));
            QVERIFY(Store.RebuildBase());
            Path = Folder.filePath(QStringLiteral("vol-invalid-c%1.hcci").arg(Store.Stats().generation_));
        }
        {
            QFile File(Path);
            QVERIFY(File.open(QIODevice::ReadWrite));
            const auto Header = File.read(format::SectionAlignment);
            const auto Ranges = ReadSegmentRanges(Header, File.size(), format::SectionAlignment);
            const auto Body = std::ranges::find(Ranges, QByteArray("body"), &SegmentSectionRange::name_);
            QVERIFY(Body != Ranges.end());
            QCOMPARE(Body->bytes_, quint64(7));
            QVERIFY(File.seek(Body->offset_));
            QCOMPARE(File.read(7), QByteArray("include"));
            QVERIFY(File.seek(Body->offset_));
            QCOMPARE(File.write("\xff", 1), qint64(1));
        }
        VolumeStore Reopened(Folder.path(), "vol-invalid");
        QVERIFY(Reopened.Open());
        const auto Serial = Reopened.Search(u"include");
        const auto Parallel = Reopened.Search(u"include");
        QVERIFY(Serial && Parallel);
        QVERIFY(!Serial->Page(0, 1));
        QVERIFY(!Parallel->ExactCount());
    }

    void contentCountCancelWhileReadingBody()
    {
        using namespace hc::index::content;
        QBuffer Documents, Blocks, Body;
        QVERIFY(Documents.open(QIODevice::ReadWrite));
        QVERIFY(Blocks.open(QIODevice::ReadWrite));
        QVERIFY(Body.open(QIODevice::ReadWrite));
        BodyWriter Writer(Documents, Blocks, Body);
        const QByteArray Text(3 * format::BodyBlockBytes, 'x');
        QVERIFY(Writer.Add(1, Text));
        QVERIFY(Writer.Finish());
        BodyStore Store;
        QVERIFY(Store.Open(Documents.data(), Blocks.data(), Body.size()));
        int Loads = 0;
        std::atomic_bool Cancel = false;
        BodyStore::Cache Cache;
        QByteArray Scratch;
        QVERIFY(!Store.ReadUtf8(0, Cache, Scratch, [&](uint64_t At, uint32_t Size) {
            ++Loads;
            Cancel = true;
            return QByteArrayView(Body.data()).sliced(At, Size);
        }, &Cancel));
        QCOMPARE(Loads, 1);
    }

    void contentFileLookup()
    {
        using namespace hc::index;
        using namespace content;
        QTemporaryDir Folder;
        QVERIFY(Folder.isValid());
        VolumeOptions Options;
        Options.commitSeconds_ = 0;
        const QString Old = "lookup original", New = "lookup changed";
        const auto OldKey = syntheticContentKey(Old), NewKey = syntheticContentKey(New);
        constexpr FileKey File{7, 1}, Removed{9, 1}, Excluded{11, 1};
        constexpr FileMeta Initial{14, 4, 1, 2}, Updated{14, 5, 1, 3};
        constexpr DocStatus Truncated{DocState::Truncated, 2};
        const auto Check = [&](const VolumeStore& Store, FileKey Ref, const FileMeta& Meta, const ContentKey& Key, DocStatus Status) {
            const auto Found = Store.File(Ref);
            QVERIFY(Found);
            QCOMPARE(Found->meta_, Meta);
            QCOMPARE(Found->content_, std::optional(Key));
            QCOMPARE(Found->status_, Status);
        };
        {
            VolumeStore Store(Folder.path(), "vol-lookup", Options);
            QVERIFY(!Store.File(File));
            QVERIFY(Store.Open());
            QVERIFY(Store.Upsert(File, Initial, OldKey, Old));
            QVERIFY(Store.Upsert(Removed, Initial, OldKey, std::nullopt));
            QVERIFY(Store.RebuildBase());
            Check(Store, File, Initial, OldKey, {});
            Check(Store, Removed, Initial, OldKey, {});
            QVERIFY(Store.Upsert(File, Updated, NewKey, New, Truncated));
            QVERIFY(Store.Remove(Removed));
            QVERIFY(Store.Upsert(Excluded, Updated, NewKey, std::nullopt, {DocState::Excluded}));
            Check(Store, File, Updated, NewKey, Truncated);
            QVERIFY(!Store.File(Removed));
            const auto NoBody = Store.File(Excluded);
            QVERIFY(NoBody && !NoBody->content_ && NoBody->status_.state_ == DocState::Excluded);
            QVERIFY(Store.Commit());
            Check(Store, File, Updated, NewKey, Truncated);
            QVERIFY(!Store.File(Removed));
            QVERIFY(Store.RebuildBase());
            Check(Store, File, Updated, NewKey, Truncated);
        }
        VolumeStore Reopened(Folder.path(), "vol-lookup", Options);
        QVERIFY(Reopened.Open());
        Check(Reopened, File, Updated, NewKey, Truncated);
        QVERIFY(!Reopened.File(Removed));
    }

    void contentParallelUpsert()
    {
        using namespace hc::index;
        using namespace content;
        QTemporaryDir Folder;
        QVERIFY(Folder.isValid());
        VolumeOptions Options;
        Options.commitSeconds_ = 0;
        Options.updateBytes_ = 16 * 1024;
        VolumeStore Store(Folder.path(), "vol-parallel", Options);
        QVERIFY(Store.Open());
        const QString Text = "shared cooperative sample";
        const auto Hash = syntheticContentKey(Text);
        std::barrier<> Start(4);
        std::array<std::future<bool>, 4> Workers;
        for (size_t Worker = 0; Worker < Workers.size(); ++Worker) {
            Workers[Worker] = std::async(std::launch::async, [&, Worker] {
                Start.arrive_and_wait();
                for (uint64_t I = 1; I <= 32; ++I)
                    if (!Store.Upsert({Worker * 32 + I, 1}, {24, I}, Hash, Text)) return false;
                return true;
            });
        }
        for (auto& Worker : Workers) QVERIFY(Worker.get());
        QVERIFY(Store.RebuildBase());
        const auto Rows = volumeRows(Store, u"cooperative");
        QVERIFY(Rows);
        QCOMPARE(Rows->size(), size_t(128));
        for (size_t I = 0; I < Rows->size(); ++I) QCOMPARE((*Rows)[I], (FileKey{I + 1, 1}));
        QCOMPARE(Store.Stats().catalog_.contents_, uint64_t(1));
    }

    void contentCrashRecovery()
    {
        using namespace hc::index;
        using namespace content;
        const auto Stage = qEnvironmentVariable("HC_CONTENT_TEST_CRASH_STAGE");
        const auto ChildFolder = qEnvironmentVariable("HC_CONTENT_TEST_FOLDER");
        VolumeOptions Options;
        Options.commitSeconds_ = 0;
        Options.buildRows_ = 256;
        const QString Original = "durable violet", Updated = "uncommitted orange";
        const auto A = syntheticContentKey(Original), B = syntheticContentKey(Updated);
        if (!Stage.isEmpty()) {
            VolumeStore Child(ChildFolder, "vol-crash", Options);
            QVERIFY(Child.Open());
            Child.SetCommitObserver([&](CommitStage At) {
                const bool Hit = (Stage == "header" && At == CommitStage::HeaderWritten)
                    || (Stage == "base" && At == CommitStage::BaseWritten)
                    || (Stage == "run" && At == CommitStage::RunWritten);
                if (!Hit) return;
                QFile Marker(QDir(ChildFolder).filePath("ready"));
                if (!Marker.open(QIODevice::WriteOnly) || Marker.write("1") != 1 || !Marker.flush()) return;
                Marker.close();
                Sleep(INFINITE);
            });
            if (Stage == "header") {
                QVERIFY(Child.Upsert({1, 1}, {35, 46}, B, Updated));
                Child.Commit(ContentCursor{5, 101});
            } else if (Stage == "base") {
                Child.RebuildBase();
            } else {
                Child.FoldIfNeeded({UINT64_MAX, 0, false});
            }
            QFAIL("The configured writer injection did not run");
        }

        QTemporaryDir Folder;
        QVERIFY(Folder.isValid());
        const auto Journal = Folder.filePath("vol-crash.hccj");
        qint64 CommittedSize = 0;
        {
            VolumeStore Store(Folder.path(), "vol-crash", Options);
            QVERIFY(Store.Open());
            QVERIFY(Store.Upsert({1, 1}, {34, 45}, A, Original));
            for (uint64_t I = 10; I < 310; ++I) {
                const auto Text = QStringLiteral("stable canopy marker %1").arg(I);
                QVERIFY(Store.Upsert({I, 1}, {23, 42}, syntheticContentKey(Text), Text));
            }
            QVERIFY(Store.Commit(ContentCursor{5, 100}));
            QVERIFY(Store.RebuildBase());
            CommittedSize = QFileInfo(Journal).size();
            QCOMPARE(CommittedSize, qint64(format::RecordAlignment));
        }
        QFile Torn(Journal);
        QVERIFY(Torn.open(QIODevice::Append));
        QCOMPARE(Torn.write("partial-tail"), 12);
        Torn.close();
        {
            VolumeStore Store(Folder.path(), "vol-crash", Options);
            QVERIFY(Store.Open());
            QCOMPARE(QFileInfo(Journal).size(), CommittedSize);
        }
        for (const auto& Injection : {"header", "base", "run"}) {
            const bool Run = QByteArrayView(Injection) == "run";
            if (Run) {
                VolumeStore Store(Folder.path(), "vol-crash", Options);
                QVERIFY(Store.Open());
                for (uint64_t I = 1; I <= 3; ++I) {
                    const auto Text = QStringLiteral("journal sparrow %1").arg(I);
                    QVERIFY(Store.Upsert({I + 500, 1}, {23, 42}, syntheticContentKey(Text), Text));
                    QVERIFY(Store.Commit(ContentCursor{5, 100 + I}));
                }
            }
            const auto Marker = Folder.filePath("ready");
            if (QFileInfo::exists(Marker)) QVERIFY(QFile::remove(Marker));
            QProcess Process;
            auto Env = QProcessEnvironment::systemEnvironment();
            Env.insert("HC_CONTENT_TEST_CRASH_STAGE", Injection);
            Env.insert("HC_CONTENT_TEST_FOLDER", Folder.path());
            Process.setProcessEnvironment(Env);
            Process.start(QCoreApplication::applicationFilePath(), {"contentCrashRecovery"});
            QVERIFY(Process.waitForStarted(1000));
            QTRY_VERIFY_WITH_TIMEOUT(QFileInfo(Marker).size() == 1, 1500);
            Process.kill();
            QVERIFY(Process.waitForFinished(1000));
            QCOMPARE(Process.exitStatus(), QProcess::CrashExit);
            if (Run) QCOMPARE(QDir(Folder.path()).entryList({"vol-crash-c*.hcci"}, QDir::Files).size(), 2);
            VolumeStore Recovered(Folder.path(), "vol-crash", Options);
            QVERIFY(Recovered.Open());
            QCOMPARE(Recovered.Stats().generation_, uint64_t(1));
            QCOMPARE(Recovered.Cursor().usn_, uint64_t(Run ? 103 : 100));
            const auto Old = volumeRows(Recovered, u"violet"), New = volumeRows(Recovered, u"orange");
            QVERIFY(Old && New);
            QCOMPARE(Old->size(), size_t(1));
            QCOMPARE(New->size(), size_t(0));
            QVERIFY(!QFileInfo::exists(Folder.filePath("vol-crash-c2.hcci")));
            QCOMPARE(QDir(Folder.path()).entryList({"vol-crash-c*.hcci"}, QDir::Files).size(), 1);
            if (Run) {
                const auto Saved = volumeRows(Recovered, u"journal sparrow");
                QVERIFY(Saved);
                QCOMPARE(Saved->size(), size_t(3));
                QCOMPARE(Recovered.Stats().runBytes_, uint64_t(0));
            }
        }
    }

    void contentFoldPolicy()
    {
        using namespace hc::index;
        using namespace content;
        VolumeStats Sample;
        Sample.baseBytes_ = 1000;
        Sample.basePostings_ = 1000;
        Sample.deltaPostings_ = 19;
        Sample.activeRecordBytes_ = 100;
        Sample.journalBytes_ = 164;
        Sample.deltaRecords_ = 1;
        Sample.lastBaseFoldSeconds_ = 1000;
        Sample.compactBytesWritten_ = 1000;
        const auto At11 = Sample.lastBaseFoldSeconds_ + 11 * 3600;
        const auto At12 = Sample.lastBaseFoldSeconds_ + 12 * 3600;
        const auto At13 = Sample.lastBaseFoldSeconds_ + 13 * 3600;
        QCOMPARE(ChooseContentFold(Sample, {2000, 600, true, At13}), FoldAction::None);
        Sample.deltaPostings_ = 20;
        Sample.compactBytesWritten_ = 999;
        QCOMPARE(ChooseContentFold(Sample, {2000, 600, true, At13}), FoldAction::None);
        Sample.compactBytesWritten_ = 1000;
        QCOMPARE(ChooseContentFold(Sample, {2000, 600, false, At13}), FoldAction::None);
        QCOMPARE(ChooseContentFold(Sample, {2000, 599, true, At13}), FoldAction::None);
        QCOMPARE(ChooseContentFold(Sample, {2000, 600, true, At11}), FoldAction::None);
        QCOMPARE(ChooseContentFold(Sample, {2000, 600, true, At12 - 1}), FoldAction::None);
        QCOMPARE(ChooseContentFold(Sample, {1209, 600, true, At12}), FoldAction::DeferredSpace);
        QCOMPARE(ChooseContentFold(Sample, {1210, 600, true, At12}), FoldAction::MergeBase);
        Sample.deltaPostings_ = 21;
        QCOMPARE(ChooseContentFold(Sample, {1210, 600, true, At13}), FoldAction::MergeBase);
        Sample.deltaPostings_ = 99;
        QCOMPARE(ChooseContentFold(Sample, {1210, 600, true, At11}), FoldAction::None);
        Sample.deltaPostings_ = 100;
        QCOMPARE(ChooseContentFold(Sample, {1210, 0, false, At11}), FoldAction::MergeBase);
        Sample.basePostings_ = 1'250'000'000;
        for (const auto Files : {1, 2008}) {
            Sample.deltaPostings_ = uint64_t(Files) * 2000;
            QCOMPARE(ChooseContentFold(Sample, {2000, 600, true, At13}), FoldAction::None);
        }
        Sample.deltaRecords_ = 10;
        Sample.nextCompactBytes_ = 100;
        QCOMPARE(ChooseContentFold(Sample, {2000, 600, true, At13}), FoldAction::CompactJournal);
        Sample.deltaRecords_ = 1;
        Sample.nextCompactBytes_ = 0;
        Sample.liveJournalBytes_ = 164;
        Sample.journalBytes_ = JournalReclaimMinimum + 164;
        QCOMPARE(ChooseContentFold(Sample, {2000, 600, true, At13}), FoldAction::RewriteJournal);
        Sample.journalBytes_ = 164;
        QCOMPARE(ChooseContentFold(Sample, {2000, 600, true, At13}), FoldAction::None);

        QTemporaryDir Folder;
        QVERIFY(Folder.isValid());
        VolumeOptions Options;
        Options.commitSeconds_ = 0;
        VolumeStore Store(Folder.path(), "vol-fold", Options);
        QVERIFY(Store.Open());
        for (uint64_t I = 1; I <= 40; ++I) {
            const auto Text = QStringLiteral("river sample wave %1").arg(I);
            QVERIFY(Store.Upsert({I, 1}, {20, 1}, syntheticContentKey(Text), Text));
        }
        QVERIFY(Store.RebuildBase());
        for (uint64_t I = 1; I <= 10; ++I) {
            const auto Text = QStringLiteral("river changed shore %1").arg(I);
            QVERIFY(Store.Upsert({I, 1}, {20, 2}, syntheticContentKey(Text), Text));
        }
        QVERIFY(Store.Commit());
        QCOMPARE(Store.FoldIfNeeded({0, 0, true}), FoldAction::DeferredSpace);
        QVERIFY(Store.Stats().foldDeferredForSpace_);
        QCOMPARE(Store.Stats().generation_, uint64_t(1));
        std::atomic_bool Cancel = false;
        Store.SetCommitObserver([&](CommitStage Stage) {
            if (Stage == CommitStage::BaseWritten) Cancel.store(true);
        });
        QCOMPARE(Store.FoldIfNeeded({UINT64_MAX, 0, true}, &Cancel), FoldAction::None);
        QVERIFY(Cancel.load());
        QCOMPARE(Store.Stats().generation_, uint64_t(1));
        QVERIFY(!QFileInfo::exists(Folder.filePath("vol-fold-c2.hcci")));

        const auto Held = Store.Search(u"river");
        QVERIFY(Held);
        std::promise<void> Reached, Release;
        const auto Gate = Release.get_future().share();
        auto Ready = Reached.get_future();
        Store.SetCommitObserver([&](CommitStage Stage) {
            if (Stage == CommitStage::BaseWritten) {
                Reached.set_value();
                Gate.wait();
            }
        });
        auto Job = std::async(std::launch::async, [&] { return Store.FoldIfNeeded({UINT64_MAX, 0, true}); });
        auto OpenGate = qScopeGuard([&] { Release.set_value(); });
        QCOMPARE(Ready.wait_for(std::chrono::seconds(3)), std::future_status::ready);
        QCOMPARE(Held->ExactCount().value_or(0), uint64_t(40));
        Release.set_value();
        OpenGate.dismiss();
        QCOMPARE(Job.get(), FoldAction::MergeBase);
        QCOMPARE(Store.Stats().generation_, uint64_t(2));
        QCOMPARE(Store.Stats().journalBytes_, uint64_t(format::RecordAlignment));
        QVERIFY(!Store.Stats().foldDeferredForSpace_);
        const auto After = volumeRows(Store, u"changed shore");
        QVERIFY(After);
        QCOMPARE(After->size(), size_t(10));
    }

    void contentFoldTimeSurvivesRestart()
    {
        using namespace hc::index::content;
        QTemporaryDir Folder;
        QVERIFY(Folder.isValid());
        VolumeOptions Options;
        Options.commitSeconds_ = 0;
        uint64_t Published = 0;
        {
            VolumeStore Store(Folder.path(), "vol-fold-time", Options);
            QVERIFY(Store.Open());
            for (uint64_t I = 1; I <= 25; ++I) {
                const auto Text = QStringLiteral("checkpoint sample %1").arg(I);
                QVERIFY(Store.Upsert({I, 1}, {20, 1}, syntheticContentKey(Text), Text));
            }
            QVERIFY(Store.RebuildBase());
            Published = Store.Stats().lastBaseFoldSeconds_;
            QVERIFY(Published > 0);
            const QString Changed = "checkpoint changed";
            QVERIFY(Store.Upsert({1, 1}, {20, 2}, syntheticContentKey(Changed), Changed));
            QVERIFY(Store.Commit());
        }
        VolumeStore Reopened(Folder.path(), "vol-fold-time", Options);
        QVERIFY(Reopened.Open());
        QCOMPARE(Reopened.Stats().lastBaseFoldSeconds_, Published);
        QCOMPARE(Reopened.FoldIfNeeded({UINT64_MAX, 600, true, Published + 11 * 3600}), FoldAction::None);
        QCOMPARE(Reopened.FoldIfNeeded({UINT64_MAX, 600, true, Published + 13 * 3600}), FoldAction::None);
    }

    void contentJournalRunSelection()
    {
        using namespace hc::index::content;
        constexpr uint64_t KiB = 1024, MiB = 1024 * KiB;
        const std::array Mixed{
            JournalRunCost{40 * MiB, 38 * MiB}, JournalRunCost{12 * KiB, 12 * KiB},
            JournalRunCost{16 * KiB, 16 * KiB}, JournalRunCost{24 * KiB, 24 * KiB}
        };
        const auto Selected = ChooseJournalCompaction(Mixed);
        QVERIFY(Selected);
        QCOMPARE(Selected->first_, 1u);
        QCOMPARE(Selected->count_, 3u);
        QCOMPARE(Selected->weight_, 52 * KiB);
        QCOMPARE(Selected->bytes_, 52 * KiB);
        const std::array Sealed{Mixed[0], Mixed[0], Mixed[0]};
        QVERIFY(!ChooseJournalCompaction(Sealed));
        std::vector<JournalRunCost> Full;
        for (uint32_t I = 0; I < JournalRunLimit - 1; ++I)
            Full.push_back(I % 2 ? Mixed.front() : Mixed.back());
        QVERIFY(!ChooseJournalCompaction(Full));
        Full[Full.size() - 2] = Mixed.front();
        Full.back() = Mixed.back();
        Full.push_back(Mixed[1]);
        const auto ForRoom = ChooseJournalCompaction(Full);
        QVERIFY(ForRoom);
        QCOMPARE(ForRoom->first_, JournalRunLimit - 2);
        QCOMPARE(ForRoom->count_, 2u);
    }

    void contentJournalCompact()
    {
        using namespace hc::index;
        using namespace content;
        QTemporaryDir Folder;
        QVERIFY(Folder.isValid());
        VolumeOptions Options;
        Options.commitSeconds_ = 0;
        uint64_t Active = 0, RunBytes = 0;
        {
            VolumeStore Store(Folder.path(), "vol-journal", Options);
            QVERIFY(Store.Open());
            for (uint64_t I = 1; I <= 300; ++I) {
                const auto Text = QStringLiteral("marigold painted horizon lantern %1").arg(I);
                QVERIFY(Store.Upsert({I, 1}, {24, 1}, syntheticContentKey(Text), Text));
            }
            QVERIFY(Store.RebuildBase());
            for (uint64_t I = 1; I <= 10; ++I) {
                const auto Text = QStringLiteral("purple twig %1").arg(I);
                QVERIFY(Store.Upsert({I, 1}, {12, 2}, syntheticContentKey(Text), Text));
                QVERIFY(Store.Commit(ContentCursor{11, I}));
            }
            const auto Before = Store.Stats();
            QCOMPARE(Before.deltaRecords_, 10u);
            const auto Old = Store.Search(u"purple twig");
            QVERIFY(Old);
            QVERIFY(Store.Remove({1, 1}));
            QCOMPARE(Store.FoldIfNeeded({UINT64_MAX, 0, false}), FoldAction::CompactJournal);
            const auto After = Store.Stats();
            QCOMPARE(After.deltaRecords_, 8u);
            QCOMPARE(After.generation_, uint64_t(1));
            QVERIFY(After.runBytes_ > 0);
            QCOMPARE(After.compactBytesWritten_, After.runBytes_);
            QCOMPARE(After.journalBytes_, uint64_t(QFileInfo(Folder.filePath("vol-journal.hccj")).size()) + After.runBytes_);
            QCOMPARE(Old->ExactCount().value_or(0), uint64_t(10));
            QCOMPARE(Store.Search(u"purple twig")->ExactCount().value_or(0), uint64_t(9));
            for (unsigned I = 0; I < 10 && Store.Stats().nextCompactBytes_; ++I)
                QCOMPARE(Store.FoldIfNeeded({UINT64_MAX, 0, false}), FoldAction::CompactJournal);
            QVERIFY(Store.Stats().deltaRecords_ < After.deltaRecords_);
            QVERIFY(Store.Commit(ContentCursor{11, 11}));
            const auto Key = syntheticContentKey(QStringLiteral("purple twig 1"));
            QVERIFY(Store.Upsert({501, 1}, {12, 2}, Key, std::nullopt));
            QVERIFY(Store.Commit(ContentCursor{11, 12}));
            Active = Store.Stats().deltaRecords_;
            RunBytes = Store.Stats().runBytes_;
        }
        VolumeStore Restored(Folder.path(), "vol-journal", Options);
        QVERIFY(Restored.Open());
        QCOMPARE(Restored.Cursor().usn_, uint64_t(12));
        const auto Rows = volumeRows(Restored, u"purple twig");
        QVERIFY(Rows);
        QCOMPARE(Rows->size(), size_t(10));
        QVERIFY(std::find(Rows->begin(), Rows->end(), FileKey{501, 1}) != Rows->end());
        QVERIFY(std::find(Rows->begin(), Rows->end(), FileKey{1, 1}) == Rows->end());
        QCOMPARE(uint64_t(Restored.Stats().deltaRecords_), Active);
        QCOMPARE(Restored.Stats().runBytes_, RunBytes);
        auto Snapshot = Restored.Search(u"purple twig");
        QVERIFY(Snapshot);
        QVERIFY(Restored.RebuildBase());
        QVERIFY(QDir(Folder.path()).entryList({"vol-journal-c*.hcci"}, QDir::Files).size() > 1);
        QCOMPARE(Snapshot->ExactCount().value_or(0), uint64_t(10));
        Snapshot.reset();
        QCOMPARE(QDir(Folder.path()).entryList({"vol-journal-c*.hcci"}, QDir::Files).size(), 1);
    }

    void contentJournalRunLimit()
    {
        using namespace hc::index;
        using namespace content;
        QTemporaryDir Folder;
        QVERIFY(Folder.isValid());
        VolumeOptions Options;
        Options.commitSeconds_ = 0;
        VolumeStore Store(Folder.path(), "vol-limit", Options);
        QVERIFY(Store.Open());
        QVERIFY(Store.RebuildBase());
        constexpr uint32_t Count = JournalRunLimit + 15;
        for (uint32_t I = 1; I <= Count; ++I) {
            const auto Body = QStringLiteral("bounded journal write %1").arg(I);
            QVERIFY(Store.Upsert({I, 1}, {20, 1}, syntheticContentKey(Body), Body));
            QVERIFY(Store.Commit(ContentCursor{11, I}));
            QVERIFY(Store.Stats().deltaRecords_ <= JournalRunLimit);
        }
        const auto Stats = Store.Stats();
        QVERIFY(Stats.runBytes_);
        QVERIFY(QDir(Folder.path()).entryList({"vol-limit-c*.hcci"}, QDir::Files).size() <= JournalRunLimit + 1);
        const auto Rows = volumeRows(Store, u"bounded journal write");
        QVERIFY(Rows);
        QCOMPARE(Rows->size(), size_t(Count));
    }

    void contentJournalRunRecovery()
    {
        using namespace hc::index;
        using namespace content;
        for (const bool Rewritten : {false, true}) {
            QTemporaryDir Folder;
            QVERIFY(Folder.isValid());
            VolumeOptions Options;
            Options.commitSeconds_ = 0;
            {
                VolumeStore Store(Folder.path(), "vol-recover", Options);
                QVERIFY(Store.Open());
                for (uint64_t I = 1; I <= 80; ++I) {
                    const auto Text = QStringLiteral("cedar branch fixture %1").arg(I);
                    QVERIFY(Store.Upsert({I, 1}, {24, 1}, syntheticContentKey(Text), Text));
                }
                QVERIFY(Store.Commit(ContentCursor{10, 90}));
                QVERIFY(Store.RebuildBase());
                for (uint64_t I = 1; I <= 3; ++I) {
                    const auto Text = QStringLiteral("yellow strand %1").arg(I);
                    QVERIFY(Store.Upsert({80 + I, 1}, {18, 2}, syntheticContentKey(Text), Text));
                    QVERIFY(Store.Commit(ContentCursor{10, 90 + I}));
                }
                QCOMPARE(Store.FoldIfNeeded({UINT64_MAX, 0, false}), FoldAction::CompactJournal);
            }
            QString RunPath;
            {
                ContentJournal Journal(Folder.filePath("vol-recover.hccj"));
                const auto Records = Journal.Open();
                QVERIFY(Records);
                const auto Active = ActiveContentRecords(*Records);
                QCOMPARE(Active.size(), size_t(1));
                auto Record = (*Records)[Active[0]];
                QVERIFY(Record.run_);
                RunPath = Journal.RunPath(Record.run_->file_);
                if (Rewritten) QVERIFY(Journal.Rewrite(std::span(&Record, 1)));
            }
            if (Rewritten) {
                {
                    VolumeStore Healthy(Folder.path(), "vol-recover", Options);
                    QVERIFY(Healthy.Open());
                    QCOMPARE(Healthy.Cursor().usn_, uint64_t(93));
                    QCOMPARE(Healthy.Stats().deltaRecords_, 1u);
                    QCOMPARE(Healthy.Stats().compactBytesWritten_, uint64_t(QFileInfo(RunPath).size()));
                    const auto Hits = volumeRows(Healthy, u"yellow strand");
                    QVERIFY(Hits);
                    QCOMPARE(Hits->size(), size_t(3));
                }
                QFile Wrong(RunPath);
                QVERIFY(Wrong.open(QIODevice::ReadWrite));
                const auto Size = Wrong.size();
                QCOMPARE(Wrong.write("X"), 1);
                QCOMPARE(Wrong.size(), Size);
            } else {
                QVERIFY(QFile::remove(RunPath));
            }
            VolumeStore Recovered(Folder.path(), "vol-recover", Options);
            QVERIFY(Recovered.Open());
            QCOMPARE(Recovered.Cursor().usn_, uint64_t(Rewritten ? 0 : 93));
            QCOMPARE(Recovered.Stats().runBytes_, uint64_t(0));
            const auto Hits = volumeRows(Recovered, u"yellow strand");
            QVERIFY(Hits);
            QCOMPARE(Hits->size(), size_t(Rewritten ? 0 : 3));
            QVERIFY(!QFileInfo::exists(RunPath));
        }
    }

    void contentLegacyCompactReplay()
    {
        using namespace hc::index;
        using namespace content;
        QTemporaryDir Folder;
        QVERIFY(Folder.isValid());
        VolumeOptions Options;
        Options.commitSeconds_ = 0;
        {
            VolumeStore Store(Folder.path(), "vol-legacy", Options);
            QVERIFY(Store.Open());
            QVERIFY(Store.RebuildBase());
            const QString Text = "legacy yellow strand";
            QVERIFY(Store.Upsert({1, 1}, {20, 1}, syntheticContentKey(Text), Text));
            QVERIFY(Store.Commit(ContentCursor{9, 1}));
        }
        {
            ContentJournal Journal(Folder.filePath("vol-legacy.hccj"));
            const auto Records = Journal.Open();
            QVERIFY(Records && Records->size() == 2);
            const auto& Delta = Records->back();
            const auto Payload = Delta.mapping_->Map(Delta.start_ + sizeof(Delta.header_), Delta.header_.payloadBytes_);
            QVERIFY(Payload.owner_);
            QVERIFY(Journal.Append(format::RecordKind::Compact, 1, {9, 1}, Payload.bytes_));
        }
        VolumeStore Restored(Folder.path(), "vol-legacy", Options);
        QVERIFY(Restored.Open());
        QCOMPARE(Restored.Stats().deltaRecords_, 1u);
        QCOMPARE(Restored.Cursor().usn_, uint64_t(1));
        const auto Hits = volumeRows(Restored, u"yellow strand");
        QVERIFY(Hits);
        QCOMPARE(*Hits, (std::vector<FileKey>{{1, 1}}));
    }

    // 본문 추출 파이프라인(P4): tstContentExtract.cpp
    void contentSniff() { hc::index::tests::ContentSniff(); }
    void contentExtractLegacy() { hc::index::tests::ContentExtractLegacy(); }
    void contentExtractMalformed() { hc::index::tests::ContentExtractMalformed(); }
    void contentWorkerCrash() { hc::index::tests::ContentWorkerCrash(); }
    void contentTruncate() { hc::index::tests::ContentTruncate(); }
    void contentWorkerToken() { hc::index::tests::ContentWorkerToken(); }
    void contentTagRanges() { hc::index::tests::ContentTagRanges(); }
    void contentPropsIndex() { hc::index::tests::ContentPropsIndex(); }
    void contentPropsMeasure() { hc::index::tests::ContentPropsMeasure(); }
    void contentPropsFormat()
    {
        using namespace hc::index;
        using namespace hc::index::content;
        namespace meta = hc::meta;
        const FileKey Id{7, 9};
        const meta::FileKey File{{}, 987, QByteArray(reinterpret_cast<const char*>(&Id), sizeof(Id)), meta::IdSource::Refs128,
            "private-path", {15, 23, 42}};
        const auto Text = [](const QString& S) { return meta::ValueJson(meta::TagValue{S}); };
        const QJsonArray Secret{Text("private-value")};
        const QJsonObject Fields{{"tag.artist", QJsonArray{Text("A"), Text("B")}}, {"tag.track", QJsonArray{meta::ValueJson({qint64(3)})}},
            {"tag.photo.gps", Secret}, {"tag.raw.mp4.token", Secret}, {"tag.raw.asf.PlayCount", Secret}, {"unknown", Secret}};
        const auto Item = props::Project(File, {{"protocol", 1}, {"fields", Fields}, {"next", -1},
            {"truncated", false}, {"providers", QJsonArray{"audioTagLib"}}});
        QVERIFY(Item);
        const auto Bytes = props::Encode(*Item);
        QVERIFY(!Bytes.isEmpty() && !Bytes.contains("private-"));
        const auto Decoded = props::Decode(Bytes);
        QVERIFY(Decoded && Decoded->fields_ == Item->fields_ && Decoded->file_.rev_ == File.rev_);
        QCOMPARE(Decoded->fields_.size(), 2);
        QCOMPARE(Decoded->fields_["tag.artist"].size(), 2);
        QBuffer Old;
        QVERIFY(Old.open(QIODevice::ReadWrite));
        QVERIFY(ContentSegmentWriter(1).WriteImage(Old, format::RecordAlignment));
        ContentSegmentReader Legacy;
        QVERIFY(Legacy.OpenView(Old.data(), format::RecordAlignment, true));
        QVERIFY(Legacy.Section("props").isEmpty());
        QTemporaryDir Temp;
        const VolumeOptions Config{.commitSeconds_ = 0, .props_ = true};
        {
            VolumeStore Store(Temp.path(), "vol-props", Config);
            QVERIFY(Store.Open());
            QVERIFY(Store.UpsertProps(Id, {15, 23}, Bytes));
            QVERIFY(Store.Commit());
            QVERIFY(Store.RebuildBase());
            QVERIFY(Store.CommittedProps(Id) == Bytes);
            ContentSegmentReader Segment;
            QVERIFY(Segment.Open(Temp.filePath("vol-props-c1.hcci"), true));
            format::SegmentMeta Header{};
            std::memcpy(&Header, Segment.Section("meta").data(), sizeof(Header));
            QCOMPARE(Header.version_, props::SegmentVersion);
            QVERIFY(Header.version_ != 1u); // 기존 판독기의 meta.version_ == 1 검사에서 거부
            auto Corrupt = Segment.Section("props").toByteArray();
            Corrupt[4] = 99;
            QVERIFY(!props::Validate(Corrupt));
            Corrupt = Segment.Section("props").toByteArray();
            Corrupt.chop(1);
            QVERIFY(!props::Validate(Corrupt));
            QVERIFY(Store.Remove(Id) && Store.Commit());
        }
        {
            VolumeStore Store(Temp.path(), "vol-props", Config);
            QVERIFY(Store.Open());
            QVERIFY(!Store.CommittedProps(Id));
            QVERIFY(Store.UpsertProps(Id, {15, 23}, Bytes) && Store.Commit());
            QVERIFY(Store.Remove(Id) && Store.Commit());
        }
        // 마지막 삭제 레코드가 쓰이던 중 중단. 완전한 레코드까지만 재생한다.
        QFile Journal(Temp.filePath("vol-props.hccj"));
        QVERIFY(Journal.resize(Journal.size() - 1));
        VolumeStore Resumed(Temp.path(), "vol-props", Config);
        QVERIFY(Resumed.Open());
        QVERIFY(Resumed.CommittedProps(Id) == Bytes);
        QVERIFY(Resumed.Remove(Id) && Resumed.Commit() && Resumed.RebuildBase());
        QVERIFY(!Resumed.CommittedProps(Id));
        ContentSegmentReader Empty;
        QVERIFY(Empty.Open(Temp.filePath("vol-props-c2.hcci"), true));
        QCOMPARE(Empty.Section("props").size(), qsizetype(sizeof(props::Header)));
        for (int I = 0; I < 10; ++I) {
            if (I % 2) QVERIFY(Resumed.Remove(Id));
            else QVERIFY(Resumed.UpsertProps(Id, {15, 23}, Bytes));
            QVERIFY(Resumed.Commit());
        }
        QCOMPARE(Resumed.FoldIfNeeded({UINT64_MAX, 0, false}), FoldAction::CompactJournal);
        QVERIFY(Resumed.Stats().runBytes_ && !Resumed.CommittedProps(Id));
        QVERIFY(Resumed.UpsertProps(Id, {15, 23}, Bytes) && Resumed.Commit() && Resumed.RebuildBase());
        QVERIFY(Resumed.CommittedProps(Id) == Bytes);
    }
    void contentExtractMeasure() { hc::index::tests::ContentExtractMeasure(); }
    void delayedSearchPage()
    {
        using namespace hc::index;
        QLocalServer Server;
        const auto Pipe = "hc-delayed-page-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        QVERIFY(Server.listen(Pipe));
        std::stop_source Stop;
        auto Reply = std::async(std::launch::async, [&] {
            IndexClient::Connection Connection;
            return IndexClient(Pipe).Request(Connection, Message::Query,
                wire::Encode(SearchRequest{"ㅂㄱㅅ", "korean:contains", {}, 0, 1000}), 3000, Stop.get_token());
        });
        QVERIFY(Server.waitForNewConnection(2000));
        auto* Peer = Server.nextPendingConnection();
        QVERIFY(Peer);
        QVERIFY(Peer->bytesAvailable() || Peer->waitForReadyRead(2000));
        Peer->readAll();
        const auto Body = wire::Encode(SearchPage{1, {SearchRow{"C:/보고서.txt", 123, 0, 0}}, 1});
        const auto Bytes = Frame(Message::Query, 1, Final, Body);
        // A cold index can take several cancellation polls both before and during a page.
        QTest::qSleep(150);
        constexpr qsizetype Split = sizeof(FrameHeader) + 1;
        QCOMPARE(Peer->write(Bytes.first(Split)), Split);
        Peer->flush();
        QTest::qSleep(150);
        QCOMPARE(Peer->write(Bytes.sliced(Split)), Bytes.size() - Split);
        Peer->flush();
        const auto Result = Reply.get();
        QVERIFY(Result);
        QCOMPARE(*Result, Body);
    }

    void ntfsRecordBounds()
    {
        using namespace hc::index::ntfs;
        QByteArray Record(1024, char(0));
        std::memcpy(Record.data(), "FILE", 4);
        const auto Put = [&](qsizetype At, auto Value) { std::memcpy(Record.data() + At, &Value, sizeof(Value)); };
        Put(4, quint16(48)); Put(6, quint16(3)); Put(20, quint16(56)); Put(24, quint32(92));
        Put(48, quint16(0xabcd)); Put(50, quint16(1)); Put(52, quint16(2));
        Put(510, quint16(0xabcd)); Put(1022, quint16(0xabcd));
        Put(56, quint32(0x80)); Put(60, quint32(32)); Put(72, quint32(3)); Put(76, quint16(24));
        std::memcpy(Record.data() + 80, "abc", 3); Put(88, UINT32_MAX);
        auto Torn = Record; Torn[1022] = 0;
        QVERIFY(!Fixup(Torn));
        QVERIFY(Fixup(Record));
        QCOMPARE(Field<quint16>(Record, 510), quint16(1));
        QCOMPARE(Field<quint16>(Record, 1022), quint16(2));
        int Seen = 0;
        QVERIFY(Attributes(Record, [&](const Attribute& A) {
            ++Seen;
            return A.type_ == 0x80 && A.resident_ && A.value_ == "abc";
        }));
        QCOMPARE(Seen, 1);
        Put(72, UINT32_MAX);
        QVERIFY(!Attributes(Record, [](const Attribute&) { return true; }));
    }

    void ntfsVolumeFixture()
    {
        using namespace hc::index;
        const auto Root = qEnvironmentVariable("HC_INDEX_NTFS_FIXTURE");
        if (Root.isEmpty()) QSKIP("Requires the managed NTFS test volume");
        QVERIFY(QFileInfo::exists(QDir(Root).filePath("HCIndexFixture/primary.txt")));
        CollectedTree Tree;
        const std::atomic_bool Stop = false;
        QVERIFY(CollectNtfs(Root, ScopeRules({}, false, 1), Tree, Stop));
        QSet<QByteArray> Names;
        QSet<FileKey> Ids;
        for (size_t I = 0; I < Tree.Count(); ++I) {
            const auto Row = Tree.Row(I);
            if (Row.parent_ == VolumeRoot) continue;
            QVERIFY(Row.parent_ < Tree.Count());
            if (Tree.Name(Row.parent_) != "HCIndexFixture") continue;
            Names.insert(Tree.Name(I).toByteArray());
            Ids.insert(Row.id_);
            QCOMPARE(Row.size_, quint64(137));
        }
        QVERIFY(Names.contains("primary.txt"));
        QVERIFY(Names.contains("last-link-31.txt"));
        QCOMPARE(Names.size(), 33);
        QCOMPARE(Ids.size(), 1);
    }

    void serviceQueryFixture()
    {
        using namespace hc::index;
        if (qEnvironmentVariable("HC_INDEX_SERVICE_FIXTURE") != "1") QSKIP("Requires the managed index service");
        IndexClient Client("HyperCommander.Index");
        const auto Query = [&] {
            SearchRequest Request{"hc-access-fixture", "starts", {}};
            const auto Bytes = Client.Request(Message::Query, wire::Encode(Request), 10000);
            return Bytes ? wire::DecodePage(*Bytes) : std::nullopt;
        };
        const auto Expected = qEnvironmentVariable("HC_INDEX_SERVICE_FIXTURE_ADMIN") == "1" ? 2 : 1;
        std::optional<SearchPage> Page;
        QTRY_VERIFY_WITH_TIMEOUT((Page = Query()) && Page->total_ == Expected, 10000);
        QCOMPARE(Page->rows_.size(), Expected);
        IndexClient::Connection Session;
        SearchRequest Request{"hc-access-fixture", "starts", {}, 0, 1};
        const auto Initial = Client.Request(Session, Message::Query, wire::Encode(Request), 5000);
        QVERIFY(Initial);
        const auto Snapshot = wire::DecodePage(*Initial);
        QVERIFY(Snapshot);
        Request.offset_ = 1;
        Request.revision_ = Snapshot->revision_;
        const auto Following = Client.Request(Session, Message::Page, wire::Encode(Request), 5000);
        QVERIFY(Following);
        const auto Tail = wire::DecodePage(*Following);
        QVERIFY(Tail);
        QCOMPARE(Tail->rows_.size(), Expected - 1);
        QStringList Names;
        for (const auto& Row : Page->rows_) Names.append(QFileInfo(Row.path_).fileName());
        QVERIFY(Names.contains("hc-access-fixture-visible.txt"));
        QCOMPARE(Names.contains("hc-access-fixture-hidden.txt"), Expected == 2);
        const auto Root = Page->rows_.front().path_.left(3);
        const auto Private = Client.Request(Message::Folder, (Root + "hc-private").toUtf8(), 5000);
        QCOMPARE(Private.has_value(), Expected == 2);
        if (Private) {
            QByteArrayView Data(*Private);
            quint64 Size;
            QVERIFY(wire::Take(Data, Size) && Data.empty());
            QCOMPARE(Size, quint64(6));
        }
        IndexConfig Config(QDir(QCoreApplication::applicationDirPath()).filePath("HyperIndexer.json"));
        QVERIFY(Config.Load());
        const auto Submit = [&](const QJsonObject& Before) {
            return Client.Request(Message::SetConfig, QJsonDocument(QJsonObject{{"expected", Before}, {"config", Config.Value()}})
                .toJson(QJsonDocument::Compact), 3000).has_value();
        };
        QVERIFY(!Submit({}));
        QCOMPARE(Submit(Config.Value()), Expected == 2);
        if (Expected == 1) QVERIFY(!Client.Request(Message::RebuildVolume, Root.toUtf8(), 1000));
    }

    void accountConnectionQuota()
    {
        hc::index::service::ConnectionQuota Quota;
        const auto Name = (QStringLiteral("\\\\.\\pipe\\hc-quota-") + QUuid::createUuid().toString(QUuid::WithoutBraces)).toStdWString();
        const auto Pipe = CreateNamedPipeW(Name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
            PIPE_TYPE_BYTE | PIPE_REJECT_REMOTE_CLIENTS, 1, 512, 512, 0, nullptr);
        QVERIFY(Pipe != INVALID_HANDLE_VALUE);
        const auto Close = qScopeGuard([&] { CloseHandle(Pipe); });
        const auto Peer = CreateFileW(Name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        QVERIFY(Peer != INVALID_HANDLE_VALUE);
        const auto ClosePeer = qScopeGuard([&] { CloseHandle(Peer); });
        QVERIFY(ConnectNamedPipe(Pipe, nullptr) || GetLastError() == ERROR_PIPE_CONNECTED);
        const auto Account = Quota.Acquire(Pipe, 1);
        QVERIFY(!Account.isEmpty());
        QVERIFY(Quota.Acquire(Pipe, 1).isEmpty());
        Quota.Release(Account);
        QCOMPARE(Quota.Acquire(Pipe, 1), Account);
        Quota.Release(Account);
    }

    void serviceInstallationBoundary()
    {
        QString Path;
        QCOMPARE(hc::index::service::InstallationFailure("relative", &Path), QStringLiteral("index-service-path"));
        QTemporaryDir Folder;
        QVERIFY(Folder.isValid());
        const auto Reason = hc::index::service::InstallationFailure(Folder.path(), &Path);
        QVERIFY(!Reason.isEmpty());
        QVERIFY(!Path.isEmpty());
    }

    // 위험 동의로 넘길 수 있는 것은 권한·소유자 사유뿐이다. 경로 이름으로 사유를 정하는 대역 검사기를 쓴다.
    void serviceWritableOverride()
    {
        using namespace hc::index::service;
        const Inspector Fake = [](const std::filesystem::path& Path, Check) -> const char* {
            const auto Name = Path.filename().wstring();
            if (Name.find(L"writable") != std::wstring::npos) return "index-service-permissions";
            if (Name.find(L"linked") != std::wstring::npos) return "index-service-reparse";
            if (Name.find(L"foreign") != std::wstring::npos) return "index-service-owner";
            if (Name.find(L"opaque") != std::wstring::npos) return "index-service-dacl";
            return nullptr;
        };
        QTemporaryDir Temp;
        QVERIFY(Temp.isValid());
        const auto Install = [&](const QString& Relative, const QStringList& Files, const QStringList& Folders = {}) {
            const auto Root = Temp.filePath(Relative);
            if (!QDir().mkpath(Root)) return std::filesystem::path{};
            auto Names = Files;
            Names.append("hc-indexd.exe");
            for (const auto& Name : std::as_const(Names))
                if (QFile File(QDir(Root).filePath(Name)); !File.open(QIODevice::WriteOnly)) return std::filesystem::path{};
            for (const auto& Name : Folders) QDir().mkpath(QDir(Root).filePath(Name));
            return NativeInstallRoot(Root);
        };
        QVERIFY(Overridable("index-service-permissions") && Overridable("index-service-owner"));
        QVERIFY(!Overridable("index-service-reparse") && !Overridable("index-service-dacl") && !Overridable("index-service-image")
            && !Overridable(nullptr));

        const auto Clean = Install("clean/install", {"Qt6Core.dll"});
        QVERIFY(!ReportInstallation(Clean, Fake).reason_);

        // A writable DLL: the strict check refuses, the report allows the override and names the file.
        const auto Writable = Install("a/install", {"writable.dll"});
        std::filesystem::path Failed;
        QCOMPARE(QByteArray(InspectInstallation(Writable, Failed, nullptr, Fake)), QByteArray("index-service-permissions"));
        QVERIFY(Failed.filename().wstring() == L"writable.dll");
        auto Report = ReportInstallation(Writable, Fake);
        QVERIFY(Report.reason_ && Report.overridable_);
        QVERIFY(Report.failed_.filename().wstring() == L"writable.dll");

        // A writable ancestor is the same risk and the same override.
        const auto Ancestor = Install("writable-parent/install", {});
        Report = ReportInstallation(Ancestor, Fake);
        QVERIFY(Report.reason_ && Report.overridable_);
        QVERIFY(Report.failed_.filename().wstring() == L"writable-parent");

        // A file a standard user owns (for example one HC or a non-elevated update wrote) is the same risk.
        Report = ReportInstallation(Install("f/install", {"foreign.dll"}), Fake);
        QCOMPARE(QByteArray(Report.reason_), QByteArray("index-service-owner"));
        QVERIFY(Report.overridable_);
        QVERIFY(Report.failed_.filename().wstring() == L"foreign.dll");
        Report = ReportInstallation(Install("c/install", {"1-writable.dll", "2-foreign.dll"}), Fake);
        QCOMPARE(QByteArray(Report.reason_), QByteArray("index-service-permissions"));
        QVERIFY(Report.overridable_);

        // A hard reason after an overridable one still refuses: reparse and DACL are never overridable.
        const auto Linked = Install("b/install", {"1-writable.dll"}, {"2-linked"});
        OverridableFinding Found;
        QCOMPARE(QByteArray(InspectInstallation(Linked, Failed, &Found, Fake)), QByteArray("index-service-reparse"));
        QVERIFY(Found.path_.filename().wstring() == L"1-writable.dll");
        QCOMPARE(QByteArray(Found.reason_), QByteArray("index-service-permissions"));
        Report = ReportInstallation(Linked, Fake);
        QCOMPARE(QByteArray(Report.reason_), QByteArray("index-service-reparse"));
        QVERIFY(!Report.overridable_);
        Report = ReportInstallation(Install("g/install", {"1-foreign.dll"}, {"2-linked"}), Fake);
        QCOMPARE(QByteArray(Report.reason_), QByteArray("index-service-reparse"));
        QVERIFY(!Report.overridable_);
        Report = ReportInstallation(Install("h/install", {"1-foreign.dll", "2-opaque.dll"}), Fake);
        QCOMPARE(QByteArray(Report.reason_), QByteArray("index-service-dacl"));
        QVERIFY(!Report.overridable_);
        Report = ReportInstallation(Install("d/install", {"opaque.dll"}), Fake);
        QCOMPARE(QByteArray(Report.reason_), QByteArray("index-service-dacl"));
        QVERIFY(!Report.overridable_);
        // Without the image there is nothing to register.
        const auto Missing = NativeInstallRoot(Temp.filePath("e"));
        QVERIFY(QDir().mkpath(Temp.filePath("e")));
        QCOMPARE(QByteArray(ReportInstallation(Missing, Fake).reason_), QByteArray("index-service-image"));
    }

    // 실제 파일: 해석할 수 없는 DACL 항목은 관리자가 아닌 소유자보다 먼저 알려 위험 동의로 숨지 않는다.
    void serviceOwnerDaclPrecedence()
    {
        using namespace hc::index::service;
        QTemporaryDir Temp;
        QVERIFY(Temp.isValid());
        // A file this account created: owned by it (or by Administrators when elevated) and writable by it.
        const auto Plain = Temp.filePath("plain.dll");
        { QFile File(Plain); QVERIFY(File.open(QIODevice::WriteOnly)); }
        const auto PlainReason = FailureAt(NativeInstallRoot(Plain), Check::Product);
        QVERIFY2(Overridable(PlainReason), PlainReason ? PlainReason : "protected");
        // A conditional (callback) entry cannot be evaluated here: index-service-dacl even for a foreign owner.
        const auto Opaque = Temp.filePath("opaque.dll");
        { QFile File(Opaque); QVERIFY(File.open(QIODevice::WriteOnly)); }
        PSECURITY_DESCRIPTOR Descriptor = nullptr;
        QVERIFY(ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;FA;;;OW)(XA;;FA;;;WD;(Member_of {SID(BA)}))",
            SDDL_REVISION_1, &Descriptor, nullptr));
        const auto Free = qScopeGuard([&] { LocalFree(Descriptor); });
        BOOL Present = FALSE, Defaulted = FALSE;
        PACL Dacl = nullptr;
        QVERIFY(GetSecurityDescriptorDacl(Descriptor, &Present, &Dacl, &Defaulted) && Present);
        auto Native = NativeInstallRoot(Opaque).wstring();
        QCOMPARE(SetNamedSecurityInfoW(Native.data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
            nullptr, nullptr, Dacl, nullptr), DWORD(ERROR_SUCCESS));
        QCOMPARE(QByteArray(FailureAt(Native, Check::Product)), QByteArray("index-service-dacl"));
    }

    // 동의는 관리자 전용 키의 이 설치 경로 값일 때만 인정한다.
    void serviceAcceptanceRecord()
    {
        using namespace hc::index::service;
        const auto Descriptor = [](const wchar_t* Sddl) {
            PSECURITY_DESCRIPTOR Value = nullptr;
            ConvertStringSecurityDescriptorToSecurityDescriptorW(Sddl, SDDL_REVISION_1, &Value, nullptr);
            return std::unique_ptr<void, decltype(&LocalFree)>(Value, LocalFree);
        };
        QVERIFY(AdminOnlyDescriptor(Descriptor(L"O:BAG:SYD:P(A;;KA;;;SY)(A;;KA;;;BA)(A;;KR;;;BU)").get()));
        QVERIFY(AdminOnlyDescriptor(Descriptor(L"O:SYG:SYD:P(A;;KA;;;SY)(A;CIIO;KA;;;CO)(A;;KR;;;AC)").get()));
        QVERIFY(!AdminOnlyDescriptor(Descriptor(L"O:BUG:SYD:P(A;;KA;;;SY)(A;;KA;;;BA)").get()));
        QVERIFY(!AdminOnlyDescriptor(Descriptor(L"O:BAG:SYD:P(A;;KA;;;SY)(A;;0x2;;;BU)").get()));
        QVERIFY(!AdminOnlyDescriptor(Descriptor(L"O:BAG:SYD:P(A;;KA;;;SY)(A;;WD;;;AU)").get()));
        QVERIFY(!AdminOnlyDescriptor(Descriptor(L"O:BAG:SY").get()));

        const std::filesystem::path Root = L"C:\\Program Files\\HC Acceptance Test";
        QVERIFY(InstallRootText(L"C:\\Program Files\\HC Acceptance Test\\") == Root.wstring());
        QVERIFY(SameInstallRoot(Root.wstring(), InstallRootText(L"c:\\program files\\hc acceptance test")));
        QVERIFY(!SameInstallRoot(Root.wstring(), InstallRootText(L"C:\\Program Files\\HC Acceptance Test2")));

        // A key the user controls holds the value but never counts as an acceptance.
        const auto Leaf = QUuid::createUuid().toString(QUuid::WithoutBraces).toStdWString();
        const auto User = L"Software\\HyperCommanderTest\\" + Leaf;
        const auto RemoveUser = qScopeGuard([&] {
            RegDeleteTreeW(HKEY_CURRENT_USER, User.c_str());
            RegDeleteKeyW(HKEY_CURRENT_USER, User.c_str());
            RegDeleteKeyW(HKEY_CURRENT_USER, L"Software\\HyperCommanderTest");
        });
        QCOMPARE(RecordWritableInstall(Root, HKEY_CURRENT_USER, User.c_str()), DWORD(ERROR_SUCCESS));
        HKEY Key = nullptr;
        QCOMPARE(RegOpenKeyExW(HKEY_CURRENT_USER, User.c_str(), 0, KEY_QUERY_VALUE | KEY_SET_VALUE | READ_CONTROL, &Key), LSTATUS(ERROR_SUCCESS));
        const auto CloseKey = qScopeGuard([&] { RegCloseKey(Key); });
        QVERIFY(ReadAcceptedRoot(Key).value_or(std::wstring{}) == Root.wstring());
        QVERIFY(!AdminOnlyKey(Key));
        QVERIFY(!WritableInstallAccepted(Root, HKEY_CURRENT_USER, User.c_str()));
        const DWORD Number = 1;
        QCOMPARE(RegSetValueExW(Key, AcceptedWritableValue, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&Number), sizeof(Number)), LSTATUS(ERROR_SUCCESS));
        QVERIFY(!ReadAcceptedRoot(Key));
        QCOMPARE(ClearWritableInstall(HKEY_CURRENT_USER, User.c_str()), DWORD(ERROR_SUCCESS));
        QCOMPARE(ClearWritableInstall(HKEY_CURRENT_USER, User.c_str()), DWORD(ERROR_SUCCESS));
        QVERIFY(!ReadAcceptedRoot(Key));

        if (qEnvironmentVariable("HC_INDEX_ADMIN_FIXTURE") != "1") return;
        // Administrators: an HKLM key created by an administrator is admin-only, like the service key.
        const auto Machine = L"SOFTWARE\\HyperCommanderTest-" + Leaf;
        const auto RemoveMachine = qScopeGuard([&] { RegDeleteTreeW(HKEY_LOCAL_MACHINE, Machine.c_str()); RegDeleteKeyW(HKEY_LOCAL_MACHINE, Machine.c_str()); });
        QCOMPARE(RecordWritableInstall(Root, HKEY_LOCAL_MACHINE, Machine.c_str()), DWORD(ERROR_SUCCESS));
        QVERIFY(WritableInstallAccepted(Root, HKEY_LOCAL_MACHINE, Machine.c_str()));
        QVERIFY(WritableInstallAccepted(L"c:\\PROGRAM FILES\\hc acceptance test\\", HKEY_LOCAL_MACHINE, Machine.c_str()));
        QVERIFY(!WritableInstallAccepted(L"C:\\Program Files\\Other", HKEY_LOCAL_MACHINE, Machine.c_str()));
        QCOMPARE(ClearWritableInstall(HKEY_LOCAL_MACHINE, Machine.c_str()), DWORD(ERROR_SUCCESS));
        QVERIFY(!WritableInstallAccepted(Root, HKEY_LOCAL_MACHINE, Machine.c_str()));
    }

    // RelaySdk2는 서비스가 띄운 브리지(PID·세션·이미지)만 받는다.
    void bridgeRelayGate()
    {
        using namespace hc::index;
        const auto Exe = QCoreApplication::applicationDirPath() + "/hc-indexd.exe";
        const QString Pipe = "hc-bridge-gate-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        QTemporaryDir Data;
        QVERIFY(Data.isValid());
        QProcess Child;
        Child.start(Exe, {"user", "--pipe", Pipe, "--data", Data.filePath("index"), "--root", Data.path()});
        QVERIFY(Child.waitForStarted(5000));
        QTRY_VERIFY_WITH_TIMEOUT(IndexClient(Pipe).Request(Message::Ping).has_value(), 5000);
        const auto Pid = DWORD(Child.processId());
        DWORD Session = 0, Own = 0;
        QVERIFY(ProcessIdToSessionId(Pid, &Session) && ProcessIdToSessionId(GetCurrentProcessId(), &Own));

        service::BridgeRegistry Registry(Exe);
        QVERIFY(!Registry.Allows(Pid, Session));
        const auto Process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, Pid);
        QVERIFY(Process);
        Registry.Track(Session, Process);
        QVERIFY(Registry.Allows(Pid, Session));
        // A client that is not the tracked bridge, or claims another session, is refused.
        QVERIFY(!Registry.Allows(GetCurrentProcessId(), Own));
        QVERIFY(!Registry.Allows(Pid, Session + 1));
        QVERIFY(!Registry.Allows(0, Session));
        // A tracked process with another image (this test program) is refused as well.
        service::BridgeRegistry Foreign(Exe);
        Foreign.Track(Own, OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, GetCurrentProcessId()));
        QVERIFY(!Foreign.Allows(GetCurrentProcessId(), Own));
        // After the bridge exits its PID is no longer accepted.
        QVERIFY(IndexClient(Pipe).Request(Message::Shutdown).has_value());
        QVERIFY(Child.state() == QProcess::NotRunning || Child.waitForFinished(5000));
        QVERIFY(!Registry.Allows(Pid, Session));
        Registry.Forget(Session);
        QVERIFY(!Registry.Process(Session));
    }

    // 관리되는 서비스에서: 브리지가 아닌 네이티브 클라이언트의 RelaySdk2는 거절되고 연결 상태는 그대로다.
    void serviceRelayRefused()
    {
        using namespace hc::index;
        if (qEnvironmentVariable("HC_INDEX_SERVICE_FIXTURE") != "1") QSKIP("Requires the managed index service");
        QVERIFY(IndexClient("HyperCommander.Index").Request(Message::Ping, {}, 5000).has_value());
        // The bytes an SDK2 client sends for EVERYTHING_IPC_QUERY2W "hc-access-fixture".
        QByteArray Payload;
        wire::Append(Payload, quint32(18));
        const DWORD Query[7]{0, 0, 0, 0, 100, 3, 1};
        Payload.append(reinterpret_cast<const char*>(Query), sizeof(Query));
        const auto Text = QStringLiteral("hc-access-fixture");
        Payload.append(reinterpret_cast<const char*>(Text.utf16()), (Text.size() + 1) * 2);
        const auto Reply = ServiceExchange(Frame(Message::RelaySdk2, 7, 0, Payload), 10000);
        QVERIFY(Reply.has_value());
        QVERIFY(Reply->first.type_ == Message::RelaySdk2);
        QCOMPARE(Reply->first.flags_, std::uint16_t(Final | Error));
        QCOMPARE(Reply->second, QByteArray("access"));
        QVERIFY(!IndexClient("HyperCommander.Index").RequestStream(Message::RelaySdk2, Payload, 5000, 32 << 20).has_value());
        QVERIFY(IndexClient("HyperCommander.Index").Request(Message::Ping, {}, 5000).has_value());
    }

    void nativeQueryKeys()
    {
        using namespace hc::index;
        for (const auto& Key : QueryKeys) {
            QVERIFY(!Key.label_.empty());
            for (const auto Name : {Key.name_, Key.alias_}) {
                if (Name.isEmpty()) continue;
                auto Word = QString(Name).toUpper();
                if (Word.endsWith('.')) Word += "title";
                QCOMPARE(FindQueryKey(Word), &Key);
                Word += ':';
                switch (Key.argument_) {
                case QueryArgument::None: break;
                case QueryArgument::Date: Word += "today"; break;
                case QueryArgument::Size: Word += ">1kb"; break;
                case QueryArgument::Attributes: Word += "h"; break;
                case QueryArgument::Path: Word += "C:/test"; break;
                case QueryArgument::Tag:
                    Word += "4";
                    QVERIFY(!SearchExpression(Word, true).Valid());
                    QVERIFY(TagExpression::Parse(Word).terms_.size() == 1);
                    continue;
                default: Word += "txt"; break;
                }
                QVERIFY2(SearchExpression(Word, true).Valid(), qPrintable(Word));
                QVERIFY2(SearchExpression(Word).Valid(), qPrintable(Word));
            }
        }
        for (const auto& Key : QStringList{"dc", "da", "dupe", "type", "len", "depth", "tag", "tag.", "bad"}) {
            QVERIFY(!FindQueryKey(Key));
            QVERIFY(!SearchExpression("ext:txt " + Key + ":x", true).Valid());
        }
        QVERIFY(SearchExpression("C:/foo", true).Valid());
        QVERIFY(SearchExpression(QString(4096, 'a'), true).Valid());
        QVERIFY(!SearchExpression(QString(4097, 'a'), true).Valid());
        QVERIFY(SearchExpression(QString("a ").repeated(512), true).Valid());
        QVERIFY(!SearchExpression(QString("a ").repeated(513), true).Valid());
        QVERIFY(SearchExpression(QString("a|").repeated(63) + "a", true).Valid());
        QVERIFY(!SearchExpression(QString("a|").repeated(64) + "a", true).Valid());
        QVERIFY(SearchExpression(QString(32, '!') + "a", true).Valid());
        QVERIFY(!SearchExpression(QString(33, '!') + "a", true).Valid());
    }

    void nativeQueryOptions()
    {
        using namespace hc::index;
        // 기준 13967503의 byte layout. 선택 정렬 필드 없는 경우와 있는 경우를 모두 고정한다.
        SearchRequest Q{"A", "everything", "C:/", 0, 2};
        const auto Legacy = QByteArray::fromHex("01000000410a00000065766572797468696e6703000000433a2f00000000020000000000000000000000");
        QCOMPARE(wire::Encode(Q), Legacy);
        Q.sort_ = SortColumn::Size;
        Q.descending_ = true;
        QCOMPARE(wire::Encode(Q), Legacy + QByteArray::fromHex("0201"));
        for (quint32 Flags = 0; Flags <= QueryOptions; ++Flags) {
            Q.sdkFlags_ = Flags;
            const auto Bytes = wire::Encode(Q);
            const auto Read = wire::DecodeRequest(Bytes);
            QVERIFY(Read);
            QCOMPARE(Read->sdkFlags_, Flags);
            QVERIFY(!wire::DecodeRequest(Bytes + 'x'));
            if (Flags) QVERIFY(!wire::DecodeRequest(Bytes.chopped(1)));
        }
        Q.sdkFlags_ = QueryOptions + 1;
        QVERIFY(!wire::DecodeRequest(wire::Encode(Q)));
        Q.sdkFlags_ = MatchCase;
        Q.match_ = "content";
        QVERIFY(!wire::DecodeRequest(wire::Encode(Q)));
        const auto Old = SearchCapabilities::FromHello({{"version", 1}, {"mode", "user"}});
        QVERIFY(!Old.options_ && !Old.snippet_);
        const auto Service = SearchCapabilities::FromHello({{"version", 1}, {"mode", "service"}, {"searchVersion", 1}, {"snippet", true}});
        QVERIFY(Service.service_ && !Service.snippet_);
    }

    void refineEquivalence()
    {
        using namespace hc::index;
        const QStringList Paths{"C:/Archive/Alpha report.txt", "C:/work/alpha.txt", "C:/work/Alpha2.txt",
            "C:/Alpha/other.txt", "D:/work/Alpha.doc", "C:/Alpha/report.doc", "C:/docs/보고서.txt", "C:/docs/ㅂㄱ.txt"};
        const auto Check = [&](const QString& Base, quint32 Flags, const QString& Step) {
            const auto Refined = RefineQuery(Base, Flags, Step);
            QVERIFY(Refined);
            SearchExpression A(Base, true, {}, Flags), B(Step, true), Both(*Refined, true);
            QVERIFY2(A.Valid() && B.Valid() && Both.Valid(), qPrintable(*Refined));
            for (const auto& Path : Paths) {
                const auto Name = QFileInfo(Path).fileName();
                const SearchRow Row{Path, 512, 1, FILE_ATTRIBUTE_ARCHIVE};
                QVERIFY2(Both.Matches(Name, Row) == (A.Matches(Name, Row) && B.Matches(Name, Row)), qPrintable(*Refined + " @ " + Path));
            }
        };
        for (quint32 Flags = 0; Flags <= QueryOptions; ++Flags) {
            if (Flags & MatchRegex) {
                Check("Alpha( report)?[.]txt$|other", Flags, "ext:txt !Archive");
            } else {
                Check("Alpha|other", Flags, "ext:txt !Archive");
                Check("<Alpha|nocase:report> !ext:doc", Flags, "work|ext:txt");
                Check("\"Alpha report\" size:>10", Flags, "ext:txt");
                Check("file: !folder: C:/", Flags, "보고서");
            }
        }
        Check("ㅂㄱ", MatchWord, "ext:txt");
        Check("ㅂㄱ", DisableInitials, "ext:txt");
        Check("literal:ㅂㄱ", DisableInitials | MatchCase, "ext:txt");
        QVERIFY(!RefineQuery(u"ㅂ고", DisableInitials, u"foo"));
        QVERIFY(!RefineQuery(u"a\"b", MatchRegex, u"foo"));
        QVERIFY(!RefineQuery(QString(4096, 'x'), MatchCase, u"foo"));
    }

    void sizeRanges()
    {
        using namespace hc::index;
        const SearchExpression Range("size:1.5kB..2MB", true);
        QVERIFY(Range.Valid());
        QVERIFY(Range.SizeRange());
        QCOMPARE(Range.SizeRange()->first, 1536ull);
        QCOMPARE(Range.SizeRange()->second, 2ull << 20);
        for (auto Size : {1535ull, 1536ull, 2048ull, 2097152ull, 2097153ull})
            QCOMPARE(Range.Matches("a", {"C:/a", Size, 0, 0}), Size >= 1536 && Size <= 2097152);
        QVERIFY(SearchExpression("size:1gb..1tb size:<=2gb", true).SizeRange()->second == (2ull << 30));
        QVERIFY(SearchExpression("size:0..0b", true).Matches("a", {"C:/a", 0, 0, 0}));
        for (const auto Bad : {"1..", "..2", "5..3", "1..2..3", "1..2xb", ">2..4", "=1..2", "1..999999999tb"})
            QVERIFY2(!SearchExpression(QString("size:") + Bad, true).Valid(), Bad);
    }

    void structuredQuery()
    {
        using namespace hc::index;
        const SearchRow File{"C:/sample/보고서.txt", 2000, 0, FILE_ATTRIBUTE_ARCHIVE};
        const auto Name = QFileInfo(File.path_).fileName();
        QVERIFY(SearchExpression("ext:txt size:>1KB !folder:").Matches(Name, File));
        QVERIFY(SearchExpression("case:NOT | parent:C:/sample startwith:ㅂㄱ").Matches(Name, File));
        QVERIFY(!SearchExpression("ext:txt !path:sample").Matches(Name, File));
        QVERIFY(SearchExpression("ww:ㅂㄱㅅ").Matches(Name, File));
        QVERIFY(!SearchExpression("ext:txt |").Valid());
        const auto SdkRegex = hc::quickfind::KoreanSearchPattern("ㅂㄱ", "starts");
        QVERIFY(SearchExpression(SdkRegex, true, "C:/", 8).Matches(Name, File));
        QVERIFY(SearchExpression(R"(<"D:\"|"C:\"> <보고서|readme> !ext:md)", true, "C:/").Matches(Name, File));
        QVERIFY(!SearchExpression("<보고서|readme> !<file:|ext:md>", true).Matches(Name, File));

        // 경로 구분자(\ 또는 /)가 든 단어는 전체 경로에서 찾는다. 두 표기는 같다.
        for (const bool Everything : {false, true}) {
            QVERIFY(SearchExpression("sample\\보고", Everything).Matches(Name, File));
            QVERIFY(SearchExpression("sample/보고서", Everything).Matches(Name, File));
            QVERIFY(SearchExpression("SAMPLE\\", Everything).Matches(Name, File));
            QVERIFY(!SearchExpression("other\\보고", Everything).Matches(Name, File));
            QVERIFY(!SearchExpression("ext:txt !sample/", Everything).Matches(Name, File));
        }
        QVERIFY(SearchExpression("<other\\|sample/> ext:txt", true).Matches(Name, File));
        // 단순 문법도 식 트리를 만든다: 색인 가속(후보 블록·이름 그룹)을 쓰고, AND 묶음의 OR 의미는 그대로다.
        const SearchExpression Simple("abcdefgh | 보고서 ext:txt");
        QVERIFY(Simple.Matches(Name, File));
        QVERIFY(Simple.NameGroups());
        QVERIFY(Simple.CandidateSet([](const QString&, bool) { return std::optional(std::vector<quint32>{1}); }).has_value());
        QVERIFY(!SearchExpression("abcdefgh 보고서").Matches(Name, File));
        QVERIFY(SearchExpression("").Matches(Name, File));
        // 경로를 모를 때(병합 전 변경 항목) 경로 항은 판정하지 않고 나머지 항으로만 거른다.
        const SearchRow NoPath{{}, 2000, 0, FILE_ATTRIBUTE_ARCHIVE};
        QVERIFY(SearchExpression("ext:md sample\\").RejectsWithoutPath(Name, NoPath));
        QVERIFY(!SearchExpression("ext:txt sample\\").RejectsWithoutPath(Name, NoPath));
        QVERIFY(!SearchExpression("ext:md | !sample\\").RejectsWithoutPath(Name, NoPath));
        QVERIFY(SearchExpression("<ext:md|ext:doc> !other/", true).RejectsWithoutPath(Name, NoPath));
        // 날짜: 현지 시각 하루·주·달·해 구간, 거슬러 올라간 기간, 범위.
        const auto Now = quint64(QDateTime::currentMSecsSinceEpoch()) * 10000ULL + 116444736000000000ULL;
        const SearchRow Recent{File.path_, 2000, Now, FILE_ATTRIBUTE_ARCHIVE};
        for (const auto* Word : {"dm:today", "dm:thisweek", "dm:thismonth", "dm:thisyear", "dm:last3days", "dm:past1week", "dm:>=yesterday",
                 "dm:<=today", "datemodified:2000..2999", "dm:>2001-02-03"})
            QVERIFY2(SearchExpression(Word).Matches(Name, Recent), Word);
        for (const auto* Word : {"dm:yesterday", "dm:lastweek", "dm:lastmonth", "dm:lastyear", "dm:<today", "dm:>today", "dm:2001", "dm:2001-02..2001-03"})
            QVERIFY2(!SearchExpression(Word).Matches(Name, Recent), Word);
        const auto At = [](int Year, int Month, int Day) {
            return quint64(QDateTime(QDate(Year, Month, Day), QTime(12, 0)).toMSecsSinceEpoch()) * 10000ULL + 116444736000000000ULL;
        };
        const SearchRow Dated{File.path_, 2000, At(2020, 5, 5), FILE_ATTRIBUTE_ARCHIVE};
        for (const auto* Word : {"dm:2020", "dm:2020-05", "dm:2020-05-05", "dm:2020/5/5", "dm:2020.05.05", "dm:2020-05-01..2020-05-31", "dm:<2020-05-06", "dm:>2020-05-04"})
            QVERIFY2(SearchExpression(Word).Matches(Name, Dated), Word);
        for (const auto* Word : {"dm:2020-05-06", "dm:<2020-05-05", "dm:>2020-05-05", "dm:2019..2019-12-31"})
            QVERIFY2(!SearchExpression(Word).Matches(Name, Dated), Word);
        for (const auto* Word : {"dm:someday", "dm:2020-13", "dm:>2020..2021", "dm:2021..2020", "dm:1500"})
            QVERIFY2(!SearchExpression(Word).Valid(), Word);
    }

    void queryPathsDatesAndDelta()
    {
        // 색인(기본 세그먼트 + 병합 전 변경 항목)을 거치는 질의: 경로 \ / 표기, 날짜, 변경 항목의 사전 거르기가 결과를 바꾸지 않는다.
        using namespace hc::index;
        QTemporaryDir Source, Data;
        QVERIFY(Source.isValid() && Data.isValid());
        QDir Root(Source.path());
        QVERIFY(Root.mkpath("docs") && Root.mkpath("other") && Root.mkpath("old"));
        for (const auto* Path : {"docs/readme.txt", "docs/report.md", "other/readme.txt", "old/archive.txt"}) {
            QFile File(Root.filePath(Path));
            QVERIFY(File.open(QIODevice::WriteOnly));
            QCOMPARE(File.write("abcd"), 4);
        }
        {
            QFile Old(Root.filePath("old/archive.txt"));
            QVERIFY(Old.open(QIODevice::ReadWrite));
            QVERIFY(Old.setFileTime(QDateTime(QDate(2020, 5, 5), QTime(12, 0)), QFileDevice::FileModificationTime));
        }
        const std::atomic_bool Stop{false};
        const auto Segment = Data.filePath("base.hcix");
        QVERIFY(NameIndex::Build(Root.path(), Segment, ScopeRules({}, true, 1), Stop));
        auto Base = std::make_shared<NameIndex>();
        QVERIFY(Base->Open(Segment, Root.path()));
        auto View = std::make_shared<VolumeView>();
        View->base_ = Base;
        const auto Now = quint64(QDateTime::currentMSecsSinceEpoch()) * 10000ULL + 116444736000000000ULL;
        QList<DeltaRecord> Rows;
        for (int I = 0; I < 3000; ++I)
            Rows.append(DeltaRecord{{quint64(500000 + I), 7}, {{}, "delta_" + QByteArray::number(I) + ".dat", 3, Now, FILE_ATTRIBUTE_ARCHIVE}});
        View->ApplyTree(Rows);
        const std::vector<std::shared_ptr<const VolumeView>> Views{View};
        const auto Count = [&](const QString& Text, const QString& Match) {
            return qint64(SearchVolumes(Views, SearchRequest{Text, Match, {}, 0, 100}, Stop).total_);
        };
        for (const QString Match : {QStringLiteral("syntax"), QStringLiteral("everything")}) {
            QCOMPARE(Count("docs\\re", Match), 2);
            QCOMPARE(Count("docs/re", Match), 2);
            QCOMPARE(Count("DOCS\\readme", Match), 1);
            QCOMPARE(Count("readme.txt !docs/", Match), 1);
            QCOMPARE(Count("ext:dat docs\\", Match), 0);
            QCOMPARE(Count("dm:2020", Match), 1);
            QCOMPARE(Count("dm:2020-05-01..2020-05-31", Match), 1);
            QCOMPARE(Count("dm:<2021-01-01 ext:txt", Match), 1);
            QCOMPARE(Count("ext:dat dm:today", Match), 3000);
            QCOMPARE(Count("ext:dat dm:yesterday", Match), 0);
            QCOMPARE(Count("ext:dat dm:last2days", Match), 3000);
            QCOMPARE(Count("delta_2999", Match), 1);
            QCOMPARE(Count("ext:dat", Match), 3000);
            QCOMPARE(Count("delta_29 size:3", Match), 111);     // 29, 290–299, 2900–2999
            QCOMPARE(Count("delta_29 size:4", Match), 0);
            // 드라이브부터 쓴 경로(시작 비교)와 parent:도 부모 폴더 단위 판정을 쓴다. \와 / 모두.
            const auto Docs = QDir::cleanPath(Root.path()) + "/docs";
            QCOMPARE(Count(Docs + "/", Match), 2);
            QCOMPARE(Count(QDir::toNativeSeparators(Docs) + "\\", Match), 2);
            QCOMPARE(Count(QDir::toNativeSeparators(Docs) + "\\read", Match), 1);
            QCOMPARE(Count("parent:" + QDir::toNativeSeparators(Docs), Match), 2);
            QCOMPARE(Count("ocs/rea", Match), 1);
            QCOMPARE(Count("s/readme.txt", Match), 1);
            QCOMPARE(Count("docs/ !ext:md", Match), 1);
        }
        // 부모 폴더 단위 판정(경계에 걸친 글자 포함)이 전체 경로 포함 검사와 같은지 전수로 대조한다.
        QStringList All;
        for (QDirIterator It(Root.path(), QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System, QDirIterator::Subdirectories); It.hasNext();)
            All.append(QDir::cleanPath(It.next()));
        for (int I = 0; I < 3000; ++I) All.append(QDir::cleanPath(Root.path()) + "/delta_" + QString::number(I) + ".dat");
        const auto Tail = QDir::cleanPath(Root.path()).right(6);
        for (const QString Literal : {QStringLiteral("s/re"), QStringLiteral("/re"), QStringLiteral("docs/"), QStringLiteral("/docs/r"),
                 QStringLiteral("r/readme"), QStringLiteral("old/arch"), QStringLiteral("/d"), Tail + "/delta_1", Tail + "/o", QStringLiteral("x/y")}) {
            const auto Expected = std::count_if(All.cbegin(), All.cend(), [&](const QString& P) { return P.contains(Literal, Qt::CaseInsensitive); });
            QCOMPARE(Count(Literal, QStringLiteral("everything")), qint64(Expected));
            QCOMPARE(Count(QString(Literal).replace('/', '\\'), QStringLiteral("syntax")), qint64(Expected));
        }
        QCOMPARE(Count("delta_2999", "contains"), 1);
        QCOMPARE(Count("DELTA_", "contains"), 3000);
        QCOMPARE(Count("readme", "contains"), 2);
        // 서비스 모드 권한 판정(Visible)은 경로 순서로 미뤄 하지만 건수·행은 보이는 것만이다.
        std::atomic_int Checked = 0;
        const auto Visible = [&](const SearchRow& Row) { ++Checked; return !Row.path_.contains("/old", Qt::CaseInsensitive); };
        for (const QString Match : {QStringLiteral("syntax"), QStringLiteral("everything")}) {
            const auto Page = SearchVolumes(Views, SearchRequest{"ext:txt", Match, {}, 0, 100}, Stop, Visible);
            QCOMPARE(qint64(Page.total_), 2);
            QCOMPARE(Page.rows_.size(), 2);
            QVERIFY(std::none_of(Page.rows_.cbegin(), Page.rows_.cend(), [](const SearchRow& Row) { return Row.path_.contains("/old/"); }));
            QCOMPARE(qint64(SearchVolumes(Views, SearchRequest{"delta_29", Match, {}, 0, 100}, Stop, Visible).total_), 111);
        }
        QVERIFY(Checked > 0);
    }

    void serviceQueryResourceAttribute()
    {
        // 서비스 질의 권한 판정: 리소스 특성 ACE(Windows 11 Downloads의 "IMAGELOAD")는 접근을 막지 않고, 목록 권한이 없는 폴더는 막는다.
        using namespace hc::index;
        QTemporaryDir Temp;
        QVERIFY(Temp.isValid());
        const auto Folder = QDir::cleanPath(Temp.filePath("ra"));
        QVERIFY(QDir().mkpath(Folder));
        PSECURITY_DESCRIPTOR Descriptor = nullptr;
        QVERIFY(ConvertStringSecurityDescriptorToSecurityDescriptorW(LR"(S:(RA;OICI;;;;WD;("IMAGELOAD",TU,0x0,1)))", SDDL_REVISION_1, &Descriptor, nullptr));
        const auto FreeDescriptor = qScopeGuard([&] { LocalFree(Descriptor); });
        BOOL Present = FALSE, Defaulted = FALSE;
        PACL Sacl = nullptr;
        QVERIFY(GetSecurityDescriptorSacl(Descriptor, &Present, &Sacl, &Defaulted) && Present && Sacl);
        auto Native = QDir::toNativeSeparators(Folder).toStdWString();
        const auto Set = SetNamedSecurityInfoW(Native.data(), SE_FILE_OBJECT, ATTRIBUTE_SECURITY_INFORMATION, nullptr, nullptr, nullptr, Sacl);
        if (Set != ERROR_SUCCESS) QSKIP(qPrintable(QStringLiteral("resource attribute not settable here (%1)").arg(Set)));
        QVERIFY(QDir().mkpath(Folder + "/child"));
        {
            QFile Child(Folder + "/child/file.txt");
            QVERIFY(Child.open(QIODevice::WriteOnly));
            QCOMPARE(Child.write("abc"), 3);
        }
        // 하위 폴더가 특성 ACE를 상속받았는지(Downloads와 같은 조건인지) 확인한다.
        {
            PACL Inherited = nullptr;
            PSECURITY_DESCRIPTOR ChildDescriptor = nullptr;
            auto ChildPath = QDir::toNativeSeparators(Folder + "/child").toStdWString();
            QCOMPARE(GetNamedSecurityInfoW(ChildPath.data(), SE_FILE_OBJECT, ATTRIBUTE_SECURITY_INFORMATION, nullptr, nullptr, nullptr, &Inherited, &ChildDescriptor), DWORD(ERROR_SUCCESS));
            const auto FreeChild = qScopeGuard([&] { LocalFree(ChildDescriptor); });
            bool Found = false;
            for (DWORD I = 0; Inherited && I < Inherited->AceCount; ++I) {
                void* Raw = nullptr;
                if (GetAce(Inherited, I, &Raw) && static_cast<ACE_HEADER*>(Raw)->AceType == 0x12) Found = true;
            }
            QVERIFY(Found);
        }
        // 목록 권한을 거부한 폴더(비어 있음).
        const auto Denied = QDir::cleanPath(Temp.filePath("denied"));
        QVERIFY(QDir().mkpath(Denied));
        PSECURITY_DESCRIPTOR DenyDescriptor = nullptr;
        QVERIFY(ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(D;;0x1;;;WD)(A;OICI;FA;;;WD)", SDDL_REVISION_1, &DenyDescriptor, nullptr));
        const auto FreeDeny = qScopeGuard([&] { LocalFree(DenyDescriptor); });
        PACL Dacl = nullptr;
        QVERIFY(GetSecurityDescriptorDacl(DenyDescriptor, &Present, &Dacl, &Defaulted) && Present && Dacl);
        auto DeniedNative = QDir::toNativeSeparators(Denied).toStdWString();
        QCOMPARE(SetNamedSecurityInfoW(DeniedNative.data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
            nullptr, nullptr, Dacl, nullptr), DWORD(ERROR_SUCCESS));
        const auto Restore = qScopeGuard([&] {
            PSECURITY_DESCRIPTOR Open = nullptr;
            PACL OpenDacl = nullptr;
            BOOL P = FALSE, D = FALSE;
            if (ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;OICI;FA;;;WD)", SDDL_REVISION_1, &Open, nullptr)
                && GetSecurityDescriptorDacl(Open, &P, &OpenDacl, &D))
                SetNamedSecurityInfoW(DeniedNative.data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, nullptr, nullptr, OpenDacl, nullptr);
            LocalFree(Open);
        });
        // 이 프로세스 자신의 토큰을 파이프로 잡는다(서비스가 클라이언트를 가장하는 경로와 같다).
        const auto Name = (QStringLiteral("\\\\.\\pipe\\hc-access-") + QUuid::createUuid().toString(QUuid::WithoutBraces)).toStdWString();
        const auto Pipe = CreateNamedPipeW(Name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
            PIPE_TYPE_BYTE | PIPE_REJECT_REMOTE_CLIENTS, 1, 512, 512, 0, nullptr);
        QVERIFY(Pipe != INVALID_HANDLE_VALUE);
        const auto ClosePipe = qScopeGuard([&] { CloseHandle(Pipe); });
        const auto Peer = CreateFileW(Name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        QVERIFY(Peer != INVALID_HANDLE_VALUE);
        const auto ClosePeer = qScopeGuard([&] { CloseHandle(Peer); });
        QVERIFY(ConnectNamedPipe(Pipe, nullptr) || GetLastError() == ERROR_PIPE_CONNECTED);
        char Byte = 'x';
        DWORD Moved = 0;
        QVERIFY(WriteFile(Peer, &Byte, 1, &Moved, nullptr) && Moved == 1);
        QVERIFY(ReadFile(Pipe, &Byte, 1, &Moved, nullptr) && Moved == 1);
        const auto Access = service::QueryAccess::Capture(Pipe);
        QVERIFY(Access);
        QVERIFY(Access->Allows({Folder + "/child/file.txt", 3, 0, FILE_ATTRIBUTE_ARCHIVE}));
        QVERIFY(Access->Allows({Folder + "/child", 0, 0, FILE_ATTRIBUTE_DIRECTORY}));
        QVERIFY(Access->CanList(Folder + "/child"));
        QVERIFY(!Access->Allows({Denied + "/hidden.txt", 1, 0, FILE_ATTRIBUTE_ARCHIVE}));
        QVERIFY(!Access->CanList(Denied));
        QVERIFY(!Access->Allows({Folder + "/missing/x.txt", 1, 0, FILE_ATTRIBUTE_ARCHIVE}));
        // 같은 폴더의 다른 행은 기억한 판정을 쓴다(파일을 열지 않는다).
        for (int I = 0; I < 1000; ++I) QVERIFY(Access->Allows({Folder + QStringLiteral("/child/n%1.txt").arg(I), 1, 0, FILE_ATTRIBUTE_ARCHIVE}));
    }

    void segmentRoundTrip()
    {
        using namespace hc::index;
        QTemporaryDir Temp;
        const auto Path = Temp.filePath("vol-test-g1.hcix");
        const QByteArray Names("one\0two\0", 8);
        const QByteArray Ids(9001, 'x');
        QVERIFY(SegmentFile::Write(Path, {{"names.u8", Names}, {"ids.bin", Ids}, {"empty", {}}}));
        {
            SegmentFile Segment;
            QVERIFY(Segment.Open(Path));
            QCOMPARE(Segment.Section("names.u8"), QByteArrayView(Names));
            QCOMPARE(Segment.Section("ids.bin"), QByteArrayView(Ids));
            QVERIFY(Segment.Contains("empty"));
            QVERIFY(!Segment.Contains("absent"));
        }
        QFile Damaged(Path);
        QVERIFY(Damaged.open(QIODevice::ReadWrite));
        QVERIFY(Damaged.seek(64 + 24));
        QCOMPARE(Damaged.write(QByteArray(8, char(0xff))), 8);
        Damaged.close();
        SegmentFile Segment;
        QVERIFY(!Segment.Open(Path));
        QVERIFY(!Segment.Contains("names.u8"));
    }

    void subtreeAndCompaction()
    {
        using namespace hc::index;
        QTemporaryDir Source, Data;
        QVERIFY(Source.isValid() && Data.isValid());
        const QDir Root(Source.path());
        QVERIFY(Root.mkpath("folder1/nested"));
        QVERIFY(Root.mkpath("folder01"));
        QVERIFY(Root.mkpath("folder10"));
        for (const auto* Path : {"folder1/keep.txt", "folder1/nested/old.txt", "folder01/peer.txt", "folder10/peer.txt"}) {
            QFile File(Root.filePath(Path));
            QVERIFY(File.open(QIODevice::WriteOnly));
            QCOMPARE(File.write("x"), 1);
        }
        std::atomic_bool Stop{false};
        const auto BaseFile = Data.filePath("base.hcix");
        QVERIFY(NameIndex::Build(Source.path(), BaseFile, ScopeRules({}, true, 1), Stop));
        auto Shared = std::make_shared<NameIndex>();
        QVERIFY(Shared->Open(BaseFile, Source.path()));
        const auto& Base = *Shared;
        const auto Folder = Base.Locate(Root.filePath("folder1"));
        QVERIFY(Folder);
        const auto Rows = Base.Subtree(*Folder, 4, Stop);
        QVERIFY(Rows);
        QCOMPARE(Rows->size(), size_t(4));
        QSet<QString> Paths;
        for (const auto I : *Rows) Paths.insert(Root.relativeFilePath(Base.PathOf(I)));
        QCOMPARE(Paths, (QSet<QString>{"folder1", "folder1/keep.txt", "folder1/nested", "folder1/nested/old.txt"}));
        QVERIFY(!Base.Subtree(*Folder, 3, Stop));

        const auto Removed = Base.Locate(Root.filePath("folder1/nested/old.txt"));
        QVERIFY(Removed);
        const auto NewFolder = Root.filePath("folder1/nested/new");
        const auto NewFile = NewFolder + "/new.txt";
        VolumeView View;
        View.base_ = Shared;
        View.ApplyTree({
            {Base.FileId(*Removed), {{}, {}, 0, 0, 0, EntryKind::Deleted}},
            {{1, 1}, {Base.Parent(*Removed) == VolumeRoot ? ScopeRootKey : Base.FileId(Base.Parent(*Removed)),
                "new", 0, 0, FILE_ATTRIBUTE_DIRECTORY}},
            {{2, 1}, {{1, 1}, "new.txt", 7, 0, FILE_ATTRIBUTE_ARCHIVE}}
        });
        const auto CompactFile = Data.filePath("compact.hcix");
        QVERIFY(View.Compact(CompactFile, Stop));
        NameIndex Compacted;
        QVERIFY(Compacted.Open(CompactFile, Source.path()));
        QVERIFY(!Compacted.Locate(Root.filePath("folder1/nested/old.txt")));
        QVERIFY(Compacted.Locate(NewFile));
        QCOMPARE(Compacted.FolderSize(Root.filePath("folder1")), std::optional<quint64>(8));
        QCOMPARE(Compacted.FolderSize(Root.filePath("folder01")), std::optional<quint64>(1));
    }

    void parentPointerSnapshots()
    {
        using namespace hc::index;
        QTemporaryDir Source, Data;
        QVERIFY(Source.isValid() && Data.isValid());
        QDir Root(Source.path());
        QVERIFY(Root.mkpath("alpha/nested"));
        QVERIFY(Root.mkpath("target"));
        for (const auto* Path : {"alpha/a.txt", "alpha/nested/b.txt", "target/c.txt"}) {
            QFile File(Root.filePath(Path));
            QVERIFY(File.open(QIODevice::WriteOnly));
            QCOMPARE(File.write("xxx"), 3);
        }
        const std::atomic_bool Stop{false};
        const auto Segment = Data.filePath("base.hcix");
        QVERIFY(NameIndex::Build(Root.path(), Segment, ScopeRules({}, true, 1), Stop));
        auto Base = std::make_shared<NameIndex>();
        QVERIFY(Base->Open(Segment, Root.path()));
        VolumeView View;
        View.base_ = Base;
        QHash<FileKey, TreeEntry> Oracle;
        QList<FileKey> Folders{ScopeRootKey};
        QList<FileKey> Keys;
        for (quint32 I = 0; I < Base->Count(); ++I) {
            const auto Key = Base->FileId(I);
            Oracle.insert(Key, {View.BaseParent(I), Base->FileName(I).toByteArray(), Base->Size(I), Base->Modified(I), Base->Attributes(I)});
            if (Base->Attributes(I) & FILE_ATTRIBUTE_DIRECTORY) Folders.append(Key);
            Keys.append(Key);
        }
        for (quint64 I = 1; I <= 12; ++I) {
            const FileKey Key{I, UINT64_MAX};
            const bool Directory = I <= 4;
            Oracle.insert(Key, {ScopeRootKey, "generated-" + QByteArray::number(I), I, 0,
                Directory ? quint32(FILE_ATTRIBUTE_DIRECTORY) : quint32(FILE_ATTRIBUTE_ARCHIVE), EntryKind::Deleted});
            if (Directory) Folders.append(Key);
            Keys.append(Key);
        }
        const auto PathOf = [&](FileKey Key) {
            QSet<FileKey> Seen;
            QStringList Parts;
            while (Key != ScopeRootKey) {
                if (Seen.contains(Key)) return QString{};
                Seen.insert(Key);
                const auto& Entry = Oracle.constFind(Key).value();
                if (Entry.kind_ != EntryKind::Present) return QString{};
                Parts.prepend(QString::fromUtf8(Entry.name_));
                Key = Entry.parent_;
            }
            return Root.filePath(Parts.join('/'));
        };
        quint32 Random = 0xAD832152;
        const auto Next = [&](qsizetype Count) {
            Random = Random * 1664525u + 1013904223u;
            return qsizetype((Random >> 8) % Count);
        };
        for (int Batch = 0; Batch < 1200; ++Batch) {
            QList<DeltaRecord> Changes;
            QSet<FileKey> Used;
            for (int I = 0; I < 3; ++I) {
                const auto Key = Keys[Next(Keys.size())];
                if (Used.contains(Key)) continue;
                Used.insert(Key);
                auto& Entry = Oracle[Key];
                Entry.kind_ = static_cast<EntryKind>(Next(3));
                Entry.parent_ = Folders[Next(Folders.size())];
                Entry.name_ = "row-" + QByteArray::number(Keys.indexOf(Key)) + '-' + QByteArray::number(Next(8));
                Changes.prepend({Key, Entry});
            }
            View.ApplyTree(Changes);
            QSet<QString> ExpectedPaths, SeenPaths;
            QHash<QString, quint64> Sizes;
            for (auto It = Oracle.cbegin(); It != Oracle.cend(); ++It) {
                const auto Expected = PathOf(It.key());
                QCOMPARE(View.ActualPath(It.key()), Expected);
                if (Expected.isEmpty()) continue;
                ExpectedPaths.insert(Expected);
                const auto Located = View.Locate(Expected);
                QVERIFY(Located);
                QCOMPARE(Located->key_, It.key());
                if (It->attributes_ & FILE_ATTRIBUTE_DIRECTORY) continue;
                auto Parent = It->parent_;
                while (Parent != ScopeRootKey) {
                    Sizes[PathOf(Parent)] += It->size_;
                    Parent = Oracle.constFind(Parent)->parent_;
                }
                Sizes[Root.path()] += It->size_;
            }
            QVERIFY(View.VisitTree(ScopeRootKey, [&](VolumeView::Node Item) {
                SeenPaths.insert(View.ActualPath(Item.key_));
                return true;
            }, Stop));
            QCOMPARE(SeenPaths, ExpectedPaths);
            QCOMPARE(View.Folder(Root.path()), std::optional<quint64>(Sizes.value(Root.path())));
            for (const auto Key : Folders) if (Key != ScopeRootKey) {
                const auto Path = PathOf(Key);
                if (!Path.isEmpty()) QCOMPARE(View.Folder(Path), std::optional<quint64>(Sizes.value(Path)));
            }
        }
    }

    void parentPointerDepthLimit()
    {
        using namespace hc::index;
        QTemporaryDir Source, Data;
        QVERIFY(Source.isValid() && Data.isValid());
        const std::atomic_bool Stop{false};
        const auto Segment = Data.filePath("base.hcix");
        QVERIFY(NameIndex::Build(Source.path(), Segment, ScopeRules({}, true, 1), Stop));
        auto Base = std::make_shared<NameIndex>();
        QVERIFY(Base->Open(Segment, Source.path()));
        VolumeView View;
        View.base_ = Base;
        QList<DeltaRecord> Entries;
        FileKey Parent = ScopeRootKey;
        for (quint64 I = 1; I <= 600; ++I) {
            const FileKey Key{I, UINT64_MAX};
            Entries.append({Key, {Parent, "sub", 0, 0, FILE_ATTRIBUTE_DIRECTORY}});
            Parent = Key;
        }
        View.ApplyTree(Entries);
        QVERIFY(!View.ActualPath(FileKey{2, UINT64_MAX}).isEmpty());
        QVERIFY(View.ActualPath(Parent).isEmpty());
        QVERIFY(!View.ActualRow(Parent));
    }

    void movedFolderQueriesAndCompaction()
    {
        using namespace hc::index;
        QTemporaryDir Source, Data;
        QVERIFY(Source.isValid() && Data.isValid());
        QDir Root(Source.path());
        QVERIFY(Root.mkpath("alpha/nested"));
        QVERIFY(Root.mkpath("middle/keep"));
        QVERIFY(Root.mkpath("zulu"));
        for (const auto* Path : {"alpha/one.txt", "alpha/nested/two.txt", "middle/keep/three.txt", "zulu/four.txt"}) {
            QFile File(Root.filePath(Path));
            QVERIFY(File.open(QIODevice::WriteOnly));
            QCOMPARE(File.write("abcd"), 4);
        }
        const auto BasePath = Data.filePath("before.hcix"), CompactPath = Data.filePath("compact.hcix"),
            RebuiltPath = Data.filePath("rebuilt.hcix");
        const ScopeRules Filter({}, true, 1);
        const std::atomic_bool Stop{false};
        QVERIFY(NameIndex::Build(Root.path(), BasePath, Filter, Stop));
        auto Base = std::make_shared<NameIndex>();
        QVERIFY(Base->Open(BasePath, Root.path()));
        VolumeView Changed;
        Changed.base_ = Base;
        const auto Alpha = Base->Locate(Root.filePath("alpha")), Nested = Base->Locate(Root.filePath("alpha/nested")),
            Zulu = Base->Locate(Root.filePath("zulu"));
        QVERIFY(Alpha && Nested && Zulu);
        QVERIFY(Root.rename("alpha/nested", "new-nested"));
        QVERIFY(Root.rename("alpha", "zulu/renamed"));
        Changed.ApplyTree({
            {Base->FileId(*Nested), {ScopeRootKey, "new-nested", 0, Base->Modified(*Nested), FILE_ATTRIBUTE_DIRECTORY}},
            {Base->FileId(*Alpha), {Base->FileId(*Zulu), "renamed", 0, Base->Modified(*Alpha), FILE_ATTRIBUTE_DIRECTORY}}
        });
        QVERIFY(Changed.PathParts().size() >= 2);
        const auto One = Base->Locate(Root.filePath("alpha/one.txt"));
        QVERIFY(One);
        const auto OneKey = Base->FileId(*One);
        const auto MovedFolder = Root.filePath("zulu/renamed");
        auto Later = Changed;
        Later.ApplyTree({{OneKey, {Base->FileId(*Alpha), "resized.txt", 9, 0, FILE_ATTRIBUTE_ARCHIVE}}});
        QCOMPARE(Later.Folder(MovedFolder), std::optional<quint64>(9));
        QCOMPARE(Later.ActualPath(OneKey), MovedFolder + "/resized.txt");
        Later.ApplyTree({{OneKey, {Base->FileId(*Alpha), "resized.txt", 2, 0, FILE_ATTRIBUTE_ARCHIVE}}});
        QCOMPARE(Later.Folder(MovedFolder), std::optional<quint64>(2));
        QCOMPARE(Changed.Folder(MovedFolder), std::optional<quint64>(4));
        QCOMPARE(Changed.ActualPath(OneKey), MovedFolder + "/one.txt");
        QVERIFY(Changed.Compact(CompactPath, Stop));
        QVERIFY(NameIndex::Build(Root.path(), RebuiltPath, Filter, Stop));
        auto Compact = std::make_shared<NameIndex>(), Rebuilt = std::make_shared<NameIndex>();
        QVERIFY(Compact->Open(CompactPath, Root.path()) && Rebuilt->Open(RebuiltPath, Root.path()));
        VolumeView Merged, Fresh;
        Merged.base_ = Compact;
        Fresh.base_ = Rebuilt;
        const auto Rows = [&](const VolumeView& View, SearchRequest Request) {
            Request.sort_ = SortColumn::Path;
            const auto Result = View.Select(Request, Stop);
            QList<SearchRow> Selected;
            for (qsizetype I = 0; I < View.base_->Count(); ++I) {
                const auto Row = View.PathRowAt(I);
                if (Row < Result.base_.size() && Result.base_.testBit(Row)) Selected.append(View.ActualRow(Row));
            }
            const auto BaseCount = Selected.size();
            Selected.append(Result.delta_);
            std::inplace_merge(Selected.begin(), Selected.begin() + BaseCount, Selected.end(),
                [](const SearchRow& A, const SearchRow& B) { return order::Less(A, B, SortColumn::Path); });
            QStringList Paths;
            for (const auto& Row : Selected) Paths.append(Row.path_);
            return Paths;
        };
        const auto New = Root.filePath("zulu/renamed");
        for (const auto& Request : {SearchRequest{"", "contains", {}}, SearchRequest{"txt", "contains", {}},
            SearchRequest{"", "contains", New}, SearchRequest{"txt", "contains", New},
            SearchRequest{QStringLiteral("parent:\"%1\"").arg(New), "everything", {}},
            SearchRequest{QStringLiteral("path:\"%1\"").arg(New), "syntax", {}}}) {
            QCOMPARE(Rows(Changed, Request), Rows(Fresh, Request));
            QCOMPARE(Rows(Merged, Request), Rows(Fresh, Request));
        }
        for (const auto& Path : {Root.path(), New, Root.filePath("zulu"), Root.filePath("new-nested"), Root.filePath("alpha")}) {
            QCOMPARE(Changed.Folder(Path), Fresh.Folder(Path));
            QCOMPARE(Merged.Folder(Path), Fresh.Folder(Path));
        }
    }

    void dataFolderMove()
    {
        using namespace hc::index;
        QTemporaryDir Fixture, Target(QDir::current().filePath("hc-index-move-XXXXXX"));
        QVERIFY(Fixture.isValid() && Target.isValid());
        const QDir Root(Fixture.path());
        QVERIFY(Root.mkdir("old index"));
        const QDir Source(Root.filePath("old index"));
        const auto Destination = Target.path();
        const QStringList Moved{
            "vol-{00000000-0000-0000-0000-000000000000}-0123456789abcdef-g1.hcix",
            "vol-{00000000-0000-0000-0000-000000000000}-0123456789abcdef.hcj",
            "content.db", "content.db-wal", "hc-indexd.log.1"
        };
        for (const auto& Name : Moved + QStringList{"user.txt"}) {
            QFile File(Source.filePath(Name));
            QVERIFY(File.open(QIODevice::WriteOnly));
            QCOMPARE(File.write(Name.toUtf8()), Name.toUtf8().size());
        }
        const auto Rejected = MoveIndexData(Source.path(), Destination, [](const QString&) { return ERROR_WRITE_FAULT; });
        QCOMPARE(Rejected.error_, quint32(ERROR_WRITE_FAULT));
        QVERIFY(QDir(Destination).isEmpty());
        for (const auto& Name : Moved) QVERIFY(QFileInfo::exists(Source.filePath(Name)));

        QString Recorded;
        const auto Result = MoveIndexData(Source.path(), Destination, [&](const QString& Path) {
            Recorded = Path;
            return ERROR_SUCCESS;
        });
        QCOMPARE(Result.error_, 0u);
        QCOMPARE(Result.path_, Recorded);
        QCOMPARE(Result.remainingFiles_, 0);
        QCOMPARE(QFileInfo(Result.path_).path(), Destination);
        for (const auto& Name : Moved) {
            QFile File(QDir(Result.path_).filePath(Name));
            QVERIFY(File.open(QIODevice::ReadOnly));
            QCOMPARE(File.readAll(), Name.toUtf8());
            QVERIFY(!QFileInfo::exists(Source.filePath(Name)));
        }
        QVERIFY(QFileInfo::exists(Source.filePath("user.txt")));
        QVERIFY(!QFileInfo::exists(QDir(Result.path_).filePath("user.txt")));
    }

    void configRoundTrip()
    {
        using namespace hc::index;
        QTemporaryDir Temp;
        const auto Path = Temp.filePath("HyperIndexer.json");
        IndexConfig Config(Path);
        QVERIFY(Config.Load());
        auto Values = Config.Value();
        Values["threads"] = 3;
        QVERIFY(Config.Save(QJsonDocument(Values).toJson()));
        IndexConfig Restored(Path);
        QVERIFY(Restored.Load());
        QCOMPARE(Restored.Value(), Values);
        Values["threads"] = -1;
        QVERIFY(!Restored.Save(QJsonDocument(Values).toJson()));
        QVERIFY(Restored.Load());
        QCOMPARE(Restored.Value()["threads"].toInt(), 3);
    }

    void concurrentConfigEdits()
    {
        using namespace hc::index;
        QTemporaryDir Temp;
        IndexConfig Config(Temp.filePath("HyperIndexer.json"));
        const auto Base = Config.Value();
        QCOMPARE(Base["compatibility"].toObject()["instance"].toString(), QString("1.5a"));
        auto First = Base, Second = Base;
        First["threads"] = 3;
        Second["tracking"] = QJsonObject{{"ntfsWait", false}, {"refsActiveMs", 350}, {"refsIdleMs", 2000}};
        QVERIFY(Config.ApplyEdits(Base, First).isEmpty());
        QVERIFY(Config.ApplyEdits(Base, Second).isEmpty());
        QCOMPARE(Config.Value()["threads"].toInt(), 3);
        QCOMPARE(Config.Value()["tracking"].toObject()["refsActiveMs"].toInt(), 350);
        Second["threads"] = 4;
        QCOMPARE(Config.ApplyEdits(Base, Second), QString("conflict:threads"));
        QCOMPARE(Config.Value()["threads"].toInt(), 3);
    }

    void offlineAndRunningConfig()
    {
        using namespace hc::index;
        QTemporaryDir Temp;
        const auto Install = Temp.filePath("app"), Tree = Temp.filePath("tree");
        QVERIFY(QDir().mkpath(Install) && QDir().mkpath(Tree));
        const auto Exe = QDir(Install).filePath("hc-indexd.exe");
        const auto Runtime = QCoreApplication::applicationDirPath();
        QVERIFY(QFile::copy(QDir(Runtime).filePath("hc-indexd.exe"), Exe));
        IndexConfig Disk(QDir(Install).filePath("HyperIndexer.json"));
        const auto Before = Disk.Value();
        auto Offline = Before;
        Offline["threads"] = 2;
        QVERIFY(Disk.ApplyEdits(Before, Offline).isEmpty());
        for (int I = 0; I < 1200; ++I) {
            const auto Folder = QDir(Tree).filePath(QString::number(I));
            QVERIFY(QDir().mkpath(Folder));
            QFile File(QDir(Folder).filePath("document.txt"));
            QVERIFY(File.open(QIODevice::WriteOnly));
        }
        const auto Pipe = "hc-reload-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        QProcess Child;
        auto Env = QProcessEnvironment::systemEnvironment();
        Env.insert("PATH", QDir::toNativeSeparators(Runtime) + ';' + Env.value("PATH"));
        Child.setProcessEnvironment(Env);
        Child.start(Exe, {"user", "--pipe", Pipe, "--data", Temp.filePath("data"), "--root", Tree});
        QVERIFY(Child.waitForStarted(5000));
        IndexClient Client(Pipe);
        const auto Current = [&] {
            const auto Reply = Client.Request(Message::GetConfig, {}, 200);
            return Reply ? QJsonDocument::fromJson(*Reply).object() : QJsonObject{};
        };
        QJsonArray Volumes;
        QElapsedTimer Timer;
        Timer.start();
        while (Volumes.isEmpty() && Timer.elapsed() < 10000) {
            const auto Reply = Client.Request(Message::Stats, {}, 200);
            if (Reply) Volumes = QJsonDocument::fromJson(*Reply).object()["volumes"].toArray();
            if (Volumes.isEmpty()) QTest::qWait(1);
        }
        QVERIFY(!Volumes.isEmpty());
        QCOMPARE(Volumes.first().toObject()["state"].toString(), QString("building"));
        auto Draft = Before;
        Draft["log"] = QJsonObject{{"level", "off"}};
        QVERIFY(Disk.ApplyEdits(Before, Draft).isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(Current()["log"].toObject()["level"].toString(), QString("off"), 10000);
        QCOMPARE(Current()["threads"].toInt(), 2);
        // The shutdown client verifies that its own installation owns the pipe.
        QProcess Stopper;
        Stopper.setProcessEnvironment(Env);
        Stopper.start(Exe, {"stop", "--pipe", Pipe});
        QVERIFY(Stopper.waitForFinished(10000));
        QCOMPARE(Stopper.exitCode(), 0);
        QVERIFY(Child.state() == QProcess::NotRunning || Child.waitForFinished(5000));
    }

    void compatibilityOwners()
    {
        using namespace hc::index;
        const auto Instance = "hc-test-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        const auto Native = UserPipeName();
        QVERIFY(!compat::WindowOwner(Instance).present_);
        QVERIFY(!compat::PipeOwner(Instance).present_);
        const auto Class = compat::WindowClass(Instance);
        WNDCLASSW Wc{};
        Wc.lpszClassName = Class.c_str(); Wc.hInstance = GetModuleHandleW(nullptr); Wc.lpfnWndProc = DefWindowProcW;
        QVERIFY(RegisterClassW(&Wc));
        const auto Release = qScopeGuard([&] { UnregisterClassW(Class.c_str(), Wc.hInstance); });
        const auto Window = CreateWindowExW(0, Class.c_str(), L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, Wc.hInstance, nullptr);
        QVERIFY(Window);
        const auto CloseWindow = qScopeGuard([&] { DestroyWindow(Window); });
        const auto Path = compat::PipePath(Instance).toStdWString();
        const auto Pipe = CreateNamedPipeW(Path.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
            PIPE_TYPE_BYTE | PIPE_REJECT_REMOTE_CLIENTS, 1, 512, 512, 0, nullptr);
        QVERIFY(Pipe != INVALID_HANDLE_VALUE);
        const auto ClosePipe = qScopeGuard([&] { CloseHandle(Pipe); });
        QCOMPARE(compat::WindowOwner(Instance).pid_, GetCurrentProcessId());
        QCOMPARE(compat::PipeOwner(Instance).pid_, GetCurrentProcessId());
        QVERIFY(SameExecutable(compat::OwnerImage(GetCurrentProcessId()), QCoreApplication::applicationFilePath()));
        QCOMPARE(UserPipeName(), Native);
    }

    void contentSearch()
    {
        using namespace hc::index;
        QTemporaryDir Source(QDir::current().filePath("hc-content-XXXXXX")), Data;
        QVERIFY(Source.isValid() && Data.isValid());
        QFile Text(Source.filePath("report.txt"));
        QVERIFY(Text.open(QIODevice::WriteOnly));
        Text.write(QStringLiteral("일일 보고서 작성").toUtf8());
        Text.close();
        auto Options = DefaultIndexerConfig()["content"].toObject();
        Options["roots"] = QJsonArray{Source.path()};
        Options["exclude"] = QJsonArray{};
        Options["office"] = true;
        // A ZIP containing word/document.xml with one paragraph of text.
        QFile Office(Source.filePath("valid.docx"));
        QVERIFY(Office.open(QIODevice::WriteOnly));
        Office.write(QByteArray::fromBase64("UEsDBBQAAAAIAG1IiF2NZuB5TQAAAFoAAAARAAAAd29yZC9kb2N1bWVudC54bWyyKbdKyU8uzU3NK1GoyM3JK7Yqt1UqLcqzKkktLlGysym3KgARRSCixO5tT8/reQ0Kb6ZveDu1xUYfJAQii8BkAZiEmWYHAAAA//8DAFBLAQIUABQAAAAIAG1IiF2NZuB5TQAAAFoAAAARAAAAAAAAAAAAAAAAAAAAAAB3b3JkL2RvY3VtZW50LnhtbFBLBQYAAAAAAQABAD8AAAB8AAAAAAA=")); Office.close();
        QFile BadZip(Source.filePath("damaged.docx"));
        QVERIFY(BadZip.open(QIODevice::WriteOnly)); BadZip.write("PK truncated"); BadZip.close();
        QByteArray Pdf("%PDF-1.4\n");
        QList<int> Offsets;
        const auto Object = [&](QByteArray Data) {
            Offsets.append(int(Pdf.size()));
            Pdf += QByteArray::number(Offsets.size()) + " 0 obj\n" + Data + "\nendobj\n";
        };
        Object("<< /Type /Catalog /Pages 2 0 R >>");
        Object("<< /Type /Pages /Kids [3 0 R] /Count 1 >>");
        Object("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Resources << /Font << /F1 4 0 R >> >> /Contents 5 0 R >>");
        Object("<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>");
        const QByteArray Stream("BT /F1 12 Tf 10 50 Td (pencilcase) Tj ET");
        Object("<< /Length " + QByteArray::number(Stream.size()) + " >>\nstream\n" + Stream + "\nendstream");
        const auto Xref = Pdf.size();
        Pdf += "xref\n0 6\n0000000000 65535 f \n";
        for (const auto Offset : Offsets) Pdf += QByteArray::number(Offset).rightJustified(10, '0') + " 00000 n \n";
        Pdf += "trailer\n<< /Size 6 /Root 1 0 R >>\nstartxref\n" + QByteArray::number(Xref) + "\n%%EOF\n";
        QFile GoodPdf(Source.filePath("valid.pdf"));
        QVERIFY(GoodPdf.open(QIODevice::WriteOnly)); QCOMPARE(GoodPdf.write(Pdf), Pdf.size()); GoodPdf.close();
        QFile Broken(Source.filePath("damaged.pdf"));
        QVERIFY(Broken.open(QIODevice::WriteOnly)); Broken.write("%PDF-1.4 invalid"); Broken.close();
        hc::document::epub::detail::StoredZipWriter Book({});
        Book.Add("mimetype", "application/epub+zip");
        Book.Add("META-INF/container.xml", "<container xmlns='urn:oasis:names:tc:opendocument:xmlns:container' version='1.0'>"
            "<rootfiles><rootfile full-path='book.opf' media-type='application/oebps-package+xml'/></rootfiles></container>");
        Book.Add("book.opf", "<package xmlns='http://www.idpf.org/2007/opf' version='3.0' unique-identifier='id'>"
            "<metadata xmlns:dc='http://purl.org/dc/elements/1.1/'><dc:identifier id='id'>urn:uuid:fixture</dc:identifier>"
            "<dc:title>Book fixture</dc:title><dc:language>ko</dc:language><meta property='dcterms:modified'>2026-12-10T00:00:00Z</meta></metadata>"
            "<manifest><item id='nav' href='nav.xhtml' media-type='application/xhtml+xml' properties='nav'/>"
            "<item id='chapter' href='chapter.xhtml' media-type='application/xhtml+xml'/></manifest>"
            "<spine><itemref idref='chapter'/></spine></package>");
        Book.Add("nav.xhtml", "<html xmlns='http://www.w3.org/1999/xhtml' xmlns:epub='http://www.idpf.org/2007/ops'>"
            "<head><title>Contents</title></head><body><nav epub:type='toc'><ol><li><a href='chapter.xhtml'>tocmarker</a></li></ol></nav></body></html>");
        Book.Add("chapter.xhtml", QStringLiteral("<html xmlns='http://www.w3.org/1999/xhtml'><head><title>headmarker</title></head>"
            "<body><h1>푸른별 <em>여행기</em></h1><p>첫 장</p></body></html>").toUtf8());
        const auto BookBytes = Book.Finish();
        QFile Epub(Source.filePath("valid.epub"));
        QVERIFY(Epub.open(QIODevice::WriteOnly)); QCOMPARE(Epub.write(BookBytes), BookBytes.size()); Epub.close();
        QFile Fb2(Source.filePath("valid.fb2"));
        QVERIFY(Fb2.open(QIODevice::WriteOnly));
        Fb2.write(QStringLiteral("<?xml version='1.0' encoding='utf-8'?><FictionBook xmlns='http://www.gribuser.ru/xml/fictionbook/2.0'>"
            "<description><title-info><book-title>descriptiveonly</book-title></title-info></description>"
            "<body><section><p>달빛 <emphasis>이야기</emphasis></p><p>stellar 🌓 orbit</p></section></body>"
            "<binary id='payload'>attachmentonly</binary></FictionBook>").toUtf8());
        Fb2.close();
        QFile BrokenBook(Source.filePath("broken.fb2"));
        QVERIFY(BrokenBook.open(QIODevice::WriteOnly));
        BrokenBook.write("<!DOCTYPE FictionBook [<!ENTITY bad 'forbiddenmarker'>]><FictionBook><body><p>&bad;</p></body></FictionBook>");
        BrokenBook.close();
        ContentIndex Index(Data.path(), Options);
        Index.Refresh();
        QTRY_COMPARE_WITH_TIMEOUT(Index.Status()["state"].toString(), QString("ready"), 10000);
        const std::atomic_bool Cancel{false};
        const auto Count = [&](const QString& Term) {
            auto Page = Index.Search({Term, "content", Source.path(), 0, 10}, Cancel);
            return Page ? qint64(Page->total_) : -1;
        };
        QCOMPARE(Count("연필"), 1);
        QCOMPARE(Count("pencilcase"), 1);
        QCOMPARE(Count("푸른별 여행기"), 1);
        QCOMPARE(Count("tocmarker"), 0);
        QCOMPARE(Count("headmarker"), 0);
        QCOMPARE(Count("달빛 이야기"), 1);
        QCOMPARE(Count("🌓 orbit"), 1);
        QCOMPARE(Count("attachmentonly"), 0);
        QCOMPARE(Count("descriptiveonly"), 0);
        QCOMPARE(Count("forbiddenmarker"), 0);
        QCOMPARE(Count("startwith:ㅂㄱ"), 1);
        QCOMPARE(Count("endwith:ㄱㅅ"), 1);
        QCOMPARE(Count("endwith:ㅂㄱ"), 0);
        QCOMPARE(Count("보고"), 1);
        QCOMPARE(Count("ㅂㄱㅅ"), 1);
        QCOMPARE(Count("보ㄱ서"), 1);
        QCOMPARE(Count("비ㄱ서"), 0);
        const auto SourceName = Text.fileName();
        const auto DestinationName = Source.filePath("renamed.txt");
        const auto FileTime = [](const QString& Path) {
            return quint64(QFileInfo(Path).lastModified().toMSecsSinceEpoch() + 11644473600000LL) * 10000;
        };
        const auto SourceTime = FileTime(SourceName);
        QVERIFY(Text.rename(DestinationName));
        Index.Changed({}, {{SourceName, DestinationName, quint64(Text.size()), SourceTime, FileTime(DestinationName)}});
        const SearchRequest Renamed{"보고", "content", Source.path(), 0, 10};
        QTRY_VERIFY_WITH_TIMEOUT([&] {
            const auto Page = Index.Search(Renamed, Cancel);
            return Page && Page->rows_.size() == 1 && Page->rows_.front().path_ == DestinationName;
        }(), 10000);
        const QFileInfo BeforeEdit(Text.fileName());
        const auto OriginalSize = BeforeEdit.size();
        const auto OriginalModified = BeforeEdit.lastModified();
        QVERIFY(Text.open(QIODevice::WriteOnly | QIODevice::Truncate));
        QCOMPARE(Text.write(QStringLiteral("신규 문서를 작성").toUtf8()), OriginalSize);
        QVERIFY(Text.flush());
        QVERIFY(Text.setFileTime(OriginalModified, QFileDevice::FileModificationTime));
        Text.close();
        QCOMPARE(FileTime(Text.fileName()), quint64(OriginalModified.toMSecsSinceEpoch() + 11644473600000LL) * 10000);
        QCOMPARE(Text.size(), OriginalSize);
        Index.Changed({Text.fileName()});
        QTRY_COMPARE_WITH_TIMEOUT(Count("문서"), 1, 10000);
        QCOMPARE(Count("보고"), 0);
        QVERIFY(Text.remove());
        Index.Changed({Text.fileName()});
        QTRY_COMPARE_WITH_TIMEOUT(Count("문서"), 0, 10000);
    }

    // v1(FTS5) 스키마 승격 시험을 hcko1 → v2 전환 시험으로 바꿨다(tstContentIndex.cpp).
    void contentRebuildAndSchemaUpgrade() { hc::index::tests::ContentMigration(); }

    void contentScope()
    {
        using namespace hc::index;
        // The CTest build directory itself may be named _build, one of the defaults under test.
        auto FixtureParent = QDir::currentPath();
        const auto Build = (FixtureParent + '/').indexOf("/_build/", Qt::CaseInsensitive);
        if (Build >= 0) FixtureParent.truncate(Build);
        QTemporaryDir Source(QDir(FixtureParent).filePath("hc-content-scope-XXXXXX")), Data;
        QVERIFY(Source.isValid() && Data.isValid());
        auto Options = DefaultIndexerConfig()["content"].toObject();
        auto Exclusions = Options["exclude"].toArray();
        Exclusions.append("LocalIgnore");
        Options["exclude"] = Exclusions;
        const QDir Root(Source.path());
        for (const auto* Folder : {"Selected/Inside", "Sibling", "Selected/tEmP", "Sibling/$RECYCLE.BIN",
            "System Volume Information", "Selected/LocalIgnore", "Selected/.git", "Sibling/_build", "node_modules"}) {
            QVERIFY(Root.mkpath(Folder));
            QFile File(Root.filePath(QString(Folder) + "/report.txt"));
            QVERIFY(File.open(QIODevice::WriteOnly));
            QCOMPARE(File.write("scope marker"), 12);
        }
        const QStringList IndexedRoots{Source.path()};
        const std::atomic_bool Cancel{false};
        const SearchRequest Search{"marker", "content", {}, 0, 10};
        {
            ContentIndex Index(Data.path(), Options, IndexedRoots);
            Index.Refresh();
            QTRY_COMPARE_WITH_TIMEOUT(Index.Status()["state"].toString(), QString("ready"), 10000);
            const auto Page = Index.Search(Search, Cancel);
            QVERIFY(Page);
            QCOMPARE(Page->total_, 2ull);
        }
        Options["roots"] = QJsonArray{Root.filePath("Selected")};
        ContentIndex Index(Data.path(), Options, IndexedRoots);
        Index.Refresh();
        QTRY_COMPARE_WITH_TIMEOUT(Index.Status()["state"].toString(), QString("ready"), 10000);
        const auto Page = Index.Search(Search, Cancel);
        QVERIFY(Page);
        QCOMPARE(Page->total_, 1ull);
        QCOMPARE(Page->rows_.front().path_, Root.filePath("Selected/Inside/report.txt"));
    }

    // v1의 SQLite 잠금 방식 비교 시험을 커밋·병합 중 동시 검색 시험으로 바꿨다(SQLite가 본문 경로에서 빠졌다).
    void contentLockingModes() { hc::index::tests::ContentConcurrentSearch(); }

    void deltaRecovery()
    {
        using namespace hc::index;
        QTemporaryDir Temp;
        const auto Path = Temp.filePath("changes.hcj");
        DeltaFile Log(Path);
        Checkpoint Cursor{};
        QList<DeltaRecord> Changes;
        QVERIFY(!Log.Load(Cursor, Changes));
        QVERIFY(!QFileInfo::exists(Path));
        QVERIFY(Log.Reset({3, {77, 0, 10}}));
        QVERIFY(Log.Append(23, {{{4, 2}, {{5, 2}, "sample.txt", 7, 1, 0}}, {{9, 0}, {{}, {}, 0, 0, 0, EntryKind::Deleted}}}));
        QFile File(Path);
        const auto GoodSize = File.size();
        QVERIFY(File.open(QIODevice::Append));
        QCOMPARE(File.write("xx"), 2);
        File.close();
        QVERIFY(Log.Load(Cursor, Changes));
        QCOMPARE(File.size(), GoodSize);
        QCOMPARE(Cursor.generation_, quint64(3));
        QCOMPARE(Cursor.cursor_.next_, qint64(23));
        QCOMPARE(Changes.size(), 2);
        QCOMPARE(Changes[0].entry_.name_, "sample.txt");
        QCOMPARE(Changes[0].entry_.parent_, (FileKey{5, 2}));
        QCOMPARE(Changes[1].entry_.kind_, EntryKind::Deleted);
        QVERIFY(File.open(QIODevice::ReadWrite));
        QVERIFY(File.seek(GoodSize - 1));
        const auto Tail = File.read(1);
        QVERIFY(File.seek(GoodSize - 1));
        QVERIFY(File.putChar(char(Tail.front() ^ 1)));
        File.close();
        Changes.clear();
        QVERIFY(!Log.Load(Cursor, Changes));
    }

    void deltaBlocksAndLegacyHeader()
    {
        using namespace hc::index;
        QTemporaryDir Temp;
        QVERIFY(Temp.isValid());
        const auto Path = Temp.filePath("changes.hcj");
        DeltaFile Log(Path);
        const Checkpoint Beginning{3, {77, 0, 10}};
        QVERIFY(Log.Reset(Beginning));
        QVERIFY(Log.Append(20, {{{5, 8}, {ScopeRootKey, "before.txt"}}}));
        QFile File(Path);
        const auto PreviousSize = File.size();
        const QByteArray Leaf(255, 'x');
        QList<DeltaRecord> Large;
        for (quint64 I = 1; I <= 110000; ++I)
            Large.append({{I, 15}, {{91, 15}, Leaf, I, 0, FILE_ATTRIBUTE_ARCHIVE}});
        QVERIFY(Log.Append(30, Large));
        QVERIFY(File.size() > PreviousSize + (32 << 20));
        Checkpoint Point{};
        QList<DeltaRecord> Records;
        QVERIFY(Log.Load(Point, Records));
        QCOMPARE(Point.cursor_.next_, qint64(30));
        QCOMPARE(Records.size(), Large.size() + 1);
        QCOMPARE(Records.back().id_, Large.back().id_);
        QVERIFY(File.resize(File.size() - 1));
        Records.clear();
        QVERIFY(Log.Load(Point, Records));
        QCOMPARE(Point.cursor_.next_, qint64(20));
        QCOMPARE(Records.size(), 1);
        QCOMPARE(File.size(), PreviousSize);
        QVERIFY(Log.Append(30, Large));
        Records.clear();
        QVERIFY(Log.Load(Point, Records));
        QCOMPARE(Records.size(), Large.size() + 1);

        QVERIFY(File.open(QIODevice::ReadWrite));
        auto Header = File.read(32);
        QCOMPARE(Header.size(), 32);
        Header.replace(0, 8, "HCIJ0001");
        QVERIFY(File.seek(0));
        QCOMPARE(File.write(Header), 32);
        QCOMPARE(File.write(QCryptographicHash::hash(Header, QCryptographicHash::Sha256)), 32);
        File.close();
        Records.clear();
        QVERIFY(!Log.Load(Point, Records));
        QVERIFY(Records.empty());
    }

    void frameLimits()
    {
        using namespace hc::index;
        FrameHeader Header{MaxPayload, Message::Hello, 0, 1};
        QVERIFY(ValidRequest(Header));
        ++Header.length_;
        QVERIFY(!ValidRequest(Header));
        Header = {0, Message::Ping, 0, 0};
        QVERIFY(!ValidRequest(Header));
        Header = {0, Message::Ping, Final, 1};
        QVERIFY(!ValidRequest(Header));
        Header = {0, static_cast<Message>(UINT16_MAX), 0, 1};
        QVERIFY(!ValidRequest(Header));
    }

    void logonEntryTracksInstallLocation()
    {
        using namespace hc::index;
        QTemporaryDir Temp;
        QSettings Run(Temp.filePath("run.ini"), QSettings::IniFormat);
        Run.setValue("anotherApp", "other");
        QVERIFY(UpdateRunEntry(Run, StartupMode::Logon, "C:/first folder/hc-indexd.exe"));
        QCOMPARE(Run.value("HyperCommanderIndex").toString(), QStringLiteral("\"C:\\first folder\\hc-indexd.exe\" user"));
        QVERIFY(UpdateRunEntry(Run, StartupMode::Logon, "D:/new/hc-indexd.exe"));
        QCOMPARE(Run.value("HyperCommanderIndex").toString(), QStringLiteral("\"D:\\new\\hc-indexd.exe\" user"));
        QVERIFY(UpdateRunEntry(Run, StartupMode::Service, {}));
        QVERIFY(!Run.contains("HyperCommanderIndex"));
        QVERIFY(UpdateRunEntry(Run, StartupMode::Logon, "D:/new/hc-indexd.exe"));
        QVERIFY(UpdateRunEntry(Run, StartupMode::OnDemand, {}));
        QVERIFY(!Run.contains("HyperCommanderIndex"));
        QCOMPARE(Run.value("anotherApp").toString(), "other");
    }

    void logonEntryKeepsLiveInstallation()
    {
        using namespace hc::index;
        QTemporaryDir Temp;
        QVERIFY(QDir(Temp.path()).mkpath("installed") && QDir(Temp.path()).mkpath("unpacked"));
        const auto Installed = Temp.filePath("installed/hc-indexd.exe");
        const auto Unpacked = Temp.filePath("unpacked/hc-indexd.exe");
        for (const auto& Path : {Installed, Unpacked}) { QFile File(Path); QVERIFY(File.open(QIODevice::WriteOnly)); }
        QSettings Run(Temp.filePath("run.ini"), QSettings::IniFormat);
        QVERIFY(UpdateRunEntry(Run, StartupMode::Logon, Installed, RunEntryPolicy::KeepLiveOther));
        QVERIFY(OwnsRunEntry(Run, Installed));

        // An unpacked copy started once neither captures nor removes the entry of a live installation.
        QVERIFY(UpdateRunEntry(Run, StartupMode::Logon, Unpacked, RunEntryPolicy::KeepLiveOther));
        QVERIFY(OwnsRunEntry(Run, Installed) && !OwnsRunEntry(Run, Unpacked));
        QVERIFY(UpdateRunEntry(Run, StartupMode::OnDemand, Unpacked, RunEntryPolicy::KeepLiveOther));
        QVERIFY(OwnsRunEntry(Run, Installed));

        // Choosing logon start in the copy's settings moves the entry there.
        QVERIFY(UpdateRunEntry(Run, StartupMode::Logon, Unpacked, RunEntryPolicy::TakeOver));
        QVERIFY(OwnsRunEntry(Run, Unpacked));

        // When the recorded installation is gone, the next automatic sync takes the entry over.
        QVERIFY(QFile::remove(Unpacked));
        QVERIFY(UpdateRunEntry(Run, StartupMode::Logon, Installed, RunEntryPolicy::KeepLiveOther));
        QVERIFY(OwnsRunEntry(Run, Installed));
        QCOMPARE(RunEntryExecutable("not quoted user"), QString());

        // Only another configuration folder isolates the start. The updater relaunches HC with --config-dir and the
        // default folder (restart.json), and that start must sync the entry and launch the indexer again.
        const QString Default = "C:/Program Files/HC Test";
        QVERIFY(IsolatedConfiguration({"HyperCommander.exe", "--config-dir", "C:/profile"}, Default));
        QVERIFY(IsolatedConfiguration({"HyperCommander.exe", "--config-dir=C:/profile"}, Default));
        QVERIFY(IsolatedConfiguration({"HyperCommander.exe", "--config-dir", "C:/Program Files/HC Test2"}, Default));
        QVERIFY(IsolatedConfiguration({"HyperCommander.exe", "--config-dir"}, Default));
        QVERIFY(IsolatedConfiguration({"HyperCommander.exe", "--config-dir", "--left"}, Default));
        QVERIFY(!IsolatedConfiguration({"HyperCommander.exe", "--config-dir", "C:/Program Files/HC Test"}, Default));
        QVERIFY(!IsolatedConfiguration({"HyperCommander.exe", "--config-dir", "c:\\PROGRAM FILES\\hc test\\"}, Default));
        QVERIFY(!IsolatedConfiguration({"HyperCommander.exe", "--config-dir=C:/Program Files/HC Test/."}, Default));
        QVERIFY(!IsolatedConfiguration({"HyperCommander.exe", "--", "--config-dir"}, Default));
        QVERIFY(!IsolatedConfiguration({"HyperCommander.exe", "--left", "D:/"}, Default));
        QVERIFY(!IsolatedConfiguration({"HyperCommander.exe"}, Default));
    }

    void onDemandFollowsLastClient()
    {
        using namespace hc::index;
        const QString Pipe = "hc-idle-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        QTemporaryDir Data;
        QProcess Server;
        {
            ClientLifetime First(Pipe);
            {
                ClientLifetime Second(Pipe);
                Server.start(QCoreApplication::applicationDirPath() + "/hc-indexd.exe",
                    {"user", "--on-demand", "--idle-ms", "150", "--pipe", Pipe, "--data", Data.path(), "--root", Data.path()});
                QVERIFY(Server.waitForStarted(3000));
                QTRY_VERIFY_WITH_TIMEOUT(IndexClient(Pipe).Request(Message::Ping).has_value(), 3000);
            }
            QTest::qWait(350);
            QVERIFY(IndexClient(Pipe).Request(Message::Ping).has_value());
        }
        QVERIFY(Server.state() == QProcess::NotRunning || Server.waitForFinished(3000));
        QCOMPARE(Server.exitCode(), 0);
    }

    void directoryDeltaAndRestart()
    {
        using namespace hc::index;
        QTemporaryDir Source, Data;
        QVERIFY(Source.isValid() && Data.isValid());
        QVERIFY(QDir(Source.path()).mkdir("old"));
        QVERIFY(QDir(Source.path()).mkdir("destination"));
        QFile Item(Source.filePath("old/fixture.txt"));
        QVERIFY(Item.open(QIODevice::WriteOnly));
        QCOMPARE(Item.write("abcd"), 4);
        Item.close();

        const auto Pipe = "hc-index-delta-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        IndexClient Client(Pipe);
        QProcess Server;
        const auto Exe = QCoreApplication::applicationDirPath() + "/hc-indexd.exe";
        const auto ConfigPath = Data.filePath("fixture-config.json");
        IndexConfig Config(ConfigPath);
        auto Settings = DefaultIndexerConfig();
        Settings["merge"] = QJsonObject{{"deltaEntries", 100000}, {"displacedPercent", 100}};
        Settings["hiddenAndSystem"] = false;
        Settings["exclude"] = QJsonArray{"excluded-name", Source.filePath("absolute-block/fixture.txt"),
            Source.filePath("wild-block/*")};
        QVERIFY(Config.Save(QJsonDocument(Settings).toJson()));
        const QStringList Args{"user", "--pipe", Pipe, "--data", Data.path(), "--root", Source.path(), "--config", ConfigPath};
        const auto Volume = [&] {
            const auto Reply = Client.Request(Message::Stats, {}, 2000);
            return Reply ? QJsonDocument::fromJson(*Reply).object()["volumes"].toArray().at(0).toObject() : QJsonObject{};
        };
        const auto Bytes = [&](const QString& Path) -> std::optional<quint64> {
            const auto Reply = Client.Request(Message::Folder, Path.toUtf8(), 2000);
            if (!Reply) return {};
            QByteArrayView Input(*Reply);
            quint64 Size = 0;
            if (!wire::Take(Input, Size) || !Input.empty()) return {};
            return Size;
        };
        const auto Find = [&] {
            const auto Reply = Client.Request(Message::Query, wire::Encode(SearchRequest{"fixture.txt", "contains", Source.path()}), 2000);
            return Reply ? wire::DecodePage(*Reply).value_or(SearchPage{}) : SearchPage{};
        };

        Server.start(Exe, Args);
        QVERIFY(Server.waitForStarted());
        QTRY_COMPARE_WITH_TIMEOUT(Volume()["state"].toString(), QString("ready"), 10000);
        const auto Initial = Volume();
        const auto Original = Source.filePath("old");
        const auto Renamed = Source.filePath("destination/new");
        QVERIFY(Bytes(Original) == 4);
        if (Initial["tracking"] == "usn" && Initial["filesystem"].toString().compare("NTFS", Qt::CaseInsensitive) == 0
            && VolumeId(Data.path()) == VolumeId(Source.path())) {
            QFile Outside(Data.filePath("out-of-scope.txt"));
            QVERIFY(Outside.open(QIODevice::WriteOnly));
            Outside.close();
            const auto Alias = QDir::toNativeSeparators(Data.filePath("alias.txt")).toStdWString();
            const auto OriginalPath = QDir::toNativeSeparators(Outside.fileName()).toStdWString();
            QVERIFY(CreateHardLinkW(Alias.c_str(), OriginalPath.c_str(), nullptr));
        }
        QVERIFY(QDir(Source.path()).rename("old", "destination/new"));
        QTRY_VERIFY_WITH_TIMEOUT(Bytes(Renamed) == 4, 10000);
        QVERIFY(!Bytes(Original));
        QCOMPARE(Find().total_, 1ull);
        QCOMPARE(Find().rows_.front().path_, Renamed + "/fixture.txt");
        QCOMPARE(Bytes(Source.filePath("destination")), std::optional<quint64>(4));
        if (Initial["tracking"] == "usn") QCOMPARE(Volume()["generation"], Initial["generation"]);

        for (int I = 0; I < 100; ++I) QVERIFY(QDir(Source.path()).mkdir(QStringLiteral("batch-%1").arg(I)));
        QTRY_VERIFY_WITH_TIMEOUT(Bytes(Source.filePath("batch-99")) == 0, 10000);
        if (Initial["tracking"] == "usn") QCOMPARE(Volume()["generation"], Initial["generation"]);

        const auto Native = [&](const QString& Path) { return QDir::toNativeSeparators(Path).toStdWString(); };
        const auto FolderAttributes = GetFileAttributesW(Native(Renamed).c_str());
        QVERIFY(FolderAttributes != INVALID_FILE_ATTRIBUTES);
        QVERIFY(SetFileAttributesW(Native(Renamed).c_str(), FolderAttributes | FILE_ATTRIBUTE_HIDDEN));
        QTRY_COMPARE_WITH_TIMEOUT(Find().total_, 0ull, 10000);
        QVERIFY(!Bytes(Renamed));
        QDir Scope(Source.path());
        QVERIFY(Scope.mkpath(Renamed + "/hidden-new"));
        QVERIFY(Scope.mkpath("visible-move"));
        const auto Write = [](const QString& Path, QByteArrayView Body) {
            QFile File(Path);
            return File.open(QIODevice::WriteOnly) && File.write(Body.data(), Body.size()) == Body.size();
        };
        QVERIFY(Write(Renamed + "/hidden-new/child.txt", "ab"));
        QVERIFY(Write(Source.filePath("visible-move/child.txt"), "abc"));
        QVERIFY(Scope.rename("visible-move", Renamed + "/hidden-moved"));
        const auto Barrier = Source.filePath("scope-barrier.dat");
        QVERIFY(Write(Barrier, "barrier"));
        QTRY_VERIFY_WITH_TIMEOUT(Bytes(Source.path()) == 7, 10000);
        QVERIFY(!Bytes(Renamed + "/hidden-new"));
        QVERIFY(!Bytes(Renamed + "/hidden-moved"));

        QVERIFY(SetFileAttributesW(Native(Renamed).c_str(), FolderAttributes));
        QTRY_VERIFY_WITH_TIMEOUT(Bytes(Renamed) == 9, 10000);
        QVERIFY(QDir(Renamed + "/hidden-new").removeRecursively());
        QVERIFY(QDir(Renamed + "/hidden-moved").removeRecursively());
        QVERIFY(QFile::remove(Barrier));
        QTRY_VERIFY_WITH_TIMEOUT(Bytes(Renamed) == 4, 10000);

        QVERIFY(Scope.rename(Renamed, Source.filePath("excluded-name")));
        QTRY_COMPARE_WITH_TIMEOUT(Find().total_, 0ull, 10000);
        QVERIFY(!Bytes(Source.filePath("excluded-name")));
        QVERIFY(Scope.rename("excluded-name", Renamed));
        QTRY_VERIFY_WITH_TIMEOUT(Bytes(Renamed) == 4, 10000);

        for (const auto* Block : {"absolute-block", "wild-block"}) {
            QVERIFY(Scope.rename(Renamed, Source.filePath(Block)));
            QTRY_VERIFY_WITH_TIMEOUT(Bytes(Source.filePath(Block)) == 0, 10000);
            QCOMPARE(Find().total_, 0ull);
            QVERIFY(Scope.rename(Block, Renamed));
            QTRY_VERIFY_WITH_TIMEOUT(Bytes(Renamed) == 4, 10000);
        }
        if (Initial["tracking"] == "usn") QCOMPARE(Volume()["generation"], Initial["generation"]);

        auto AclPath = Native(Renamed);
        PSECURITY_DESCRIPTOR Descriptor = nullptr;
        PACL OriginalDacl = nullptr;
        QCOMPARE(GetNamedSecurityInfoW(AclPath.data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
            nullptr, nullptr, &OriginalDacl, nullptr, &Descriptor), DWORD(ERROR_SUCCESS));
        const auto FreeDescriptor = qScopeGuard([&] { LocalFree(Descriptor); });
        QVERIFY(OriginalDacl);
        SECURITY_DESCRIPTOR_CONTROL Control{};
        DWORD Revision = 0;
        QVERIFY(GetSecurityDescriptorControl(Descriptor, &Control, &Revision));
        const DWORD RestoreFlags = DACL_SECURITY_INFORMATION |
            (Control & SE_DACL_PROTECTED ? PROTECTED_DACL_SECURITY_INFORMATION : UNPROTECTED_DACL_SECURITY_INFORMATION);
        auto Restore = qScopeGuard([&] {
            SetNamedSecurityInfoW(AclPath.data(), SE_FILE_OBJECT, RestoreFlags, nullptr, nullptr, OriginalDacl, nullptr);
        });
        alignas(DWORD) std::byte Everyone[SECURITY_MAX_SID_SIZE];
        DWORD SidSize = sizeof(Everyone);
        QVERIFY(CreateWellKnownSid(WinWorldSid, nullptr, Everyone, &SidSize));
        QByteArray Acl(OriginalDacl->AclSize + sizeof(ACCESS_DENIED_ACE) + SidSize, Qt::Uninitialized);
        auto* Limited = reinterpret_cast<PACL>(Acl.data());
        QVERIFY(InitializeAcl(Limited, DWORD(Acl.size()), ACL_REVISION_DS));
        QVERIFY(AddAccessDeniedAceEx(Limited, ACL_REVISION_DS, 0, FILE_LIST_DIRECTORY, Everyone));
        for (DWORD I = 0; I < OriginalDacl->AceCount; ++I) {
            void* Ace = nullptr;
            QVERIFY(GetAce(OriginalDacl, I, &Ace));
            QVERIFY(AddAce(Limited, ACL_REVISION_DS, MAXDWORD, Ace, static_cast<ACE_HEADER*>(Ace)->AceSize));
        }
        QCOMPARE(SetNamedSecurityInfoW(AclPath.data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
            nullptr, nullptr, Limited, nullptr), DWORD(ERROR_SUCCESS));
        QTRY_COMPARE_WITH_TIMEOUT(Find().total_, 0ull, 10000);
        QVERIFY(!Bytes(Renamed));
        QCOMPARE(SetNamedSecurityInfoW(AclPath.data(), SE_FILE_OBJECT, RestoreFlags, nullptr, nullptr, OriginalDacl, nullptr), DWORD(ERROR_SUCCESS));
        QTRY_VERIFY_WITH_TIMEOUT(Bytes(Renamed) == 4, 10000);
        Restore.dismiss();
        if (Initial["tracking"] == "usn") QCOMPARE(Volume()["generation"], Initial["generation"]);

        Item.setFileName(Renamed + "/fixture.txt");
        QVERIFY(Item.open(QIODevice::WriteOnly | QIODevice::Truncate));
        QCOMPARE(Item.write("abcdef"), 6);
        Item.close();
        QTRY_VERIFY_WITH_TIMEOUT(Bytes(Renamed) == 6, 10000);
        QVERIFY(Bytes(Source.path()) == 6);
        QVERIFY(Client.Request(Message::Shutdown));
        QVERIFY(Server.waitForFinished());
        Server.start(Exe, Args);
        QVERIFY(Server.waitForStarted());
        QTRY_VERIFY_WITH_TIMEOUT(Bytes(Renamed) == 6, 10000);
        QCOMPARE(Find().rows_.front().path_, Renamed + "/fixture.txt");
        if (Initial["tracking"] == "usn") QCOMPARE(Volume()["generation"], Initial["generation"]);
        QVERIFY(Client.Request(Message::Shutdown));
        QVERIFY(Server.waitForFinished());

        if (Initial["tracking"] == "usn") {
            const QDir Output(Data.path());
            const auto Journals = Output.entryList({"*.hcj"}, QDir::Files);
            QCOMPARE(Journals.size(), 1);
            QFile Journal(Output.filePath(Journals.front()));
            QVERIFY(Journal.open(QIODevice::ReadWrite));
            auto Header = Journal.read(32);
            QCOMPARE(Header.size(), 32);
            Header.replace(0, 8, "HCIJ0001");
            QVERIFY(Journal.seek(0));
            QCOMPARE(Journal.write(Header), 32);
            QCOMPARE(Journal.write(QCryptographicHash::hash(Header, QCryptographicHash::Sha256)), 32);
            Journal.close();

            Server.start(Exe, Args);
            QVERIFY(Server.waitForStarted());
            QTRY_COMPARE_WITH_TIMEOUT(Volume()["state"].toString(), QString("ready"), 10000);
            QCOMPARE(Volume()["generation"].toInteger(), Initial["generation"].toInteger() + 1);
            QVERIFY(Bytes(Renamed) == 6);
            QVERIFY(Client.Request(Message::Shutdown));
            QVERIFY(Server.waitForFinished());
            Server.start(Exe, Args);
            QVERIFY(Server.waitForStarted());
            QTRY_COMPARE_WITH_TIMEOUT(Volume()["state"].toString(), QString("ready"), 10000);
            QCOMPARE(Volume()["generation"].toInteger(), Initial["generation"].toInteger() + 1);
            QVERIFY(Client.Request(Message::Shutdown));
            QVERIFY(Server.waitForFinished());
        }
    }

    void journalNotifyWake()
    {
        // 일반 권한(비대기 변경 기록 읽기)은 루트 변경 알림으로 깨어 바로 읽는다. 주기 읽기를 20 s로 늘려 알림만으로 반영되는지 본다.
        // 데이터 폴더를 루트 안에 두어, 그 안의 쓰기(색인기 자신의 쓰기와 같은 경로)로는 깨어나지 않는지도 본다.
        using namespace hc::index;
        QTemporaryDir Source, Settings;
        QVERIFY(Source.isValid() && Settings.isValid());
        const auto Root = QDir::cleanPath(Source.path());
        const auto Data = Root + "/index-data";
        const auto ConfigFile = QDir::cleanPath(Settings.filePath("HyperIndexer.json"));
        const auto WriteConfig = [&](bool Notify) {
            QFile File(ConfigFile);
            const auto Json = QJsonDocument(QJsonObject{{"schema", 1},
                {"tracking", QJsonObject{{"refsActiveMs", 20000}, {"refsIdleMs", 20000}, {"notifyWake", Notify}}}}).toJson();
            return File.open(QIODevice::WriteOnly | QIODevice::Truncate) && File.write(Json) == Json.size();
        };
        const auto Pipe = "hc-index-wake-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        IndexClient Client(Pipe);
        const auto Volume = [&] {
            const auto Reply = Client.Request(Message::Stats, {}, 2000);
            return Reply ? QJsonDocument::fromJson(*Reply).object()["volumes"].toArray().at(0).toObject() : QJsonObject{};
        };
        const auto Found = [&](const QString& Leaf) -> qint64 {
            const auto Reply = Client.Request(Message::Query, wire::Encode(SearchRequest{Leaf, "contains", Root}), 2000);
            const auto Page = Reply ? wire::DecodePage(*Reply) : std::nullopt;
            return Page ? qint64(Page->total_) : -1;
        };
        const auto Touch = [](const QString& Path) {
            QFile File(Path);
            return File.open(QIODevice::WriteOnly) && File.write("wake probe") == 10;
        };
        const auto Exe = QCoreApplication::applicationDirPath() + "/hc-indexd.exe";
        const QStringList Args{"user", "--pipe", Pipe, "--data", Data, "--config", ConfigFile, "--root", Root};
        QProcess Server;
        const auto Stop = [&] {
            QVERIFY(Client.Request(Message::Shutdown));
            QVERIFY(Server.waitForFinished());
        };

        QVERIFY(WriteConfig(true));
        Server.start(Exe, Args);
        QVERIFY(Server.waitForStarted());
        QTRY_COMPARE_WITH_TIMEOUT(Volume()["state"].toString(), QString("ready"), 10000);
        if (Volume()["tracking"] != "usn" || Volume()["waitJournal"].toBool()) {
            Stop();
            QSKIP("이 볼륨은 변경 기록을 비대기로 읽지 않는다");
        }
        QTRY_VERIFY_WITH_TIMEOUT(Volume()["notify"].toBool(), 5000);
        // 감시를 건 직후의 한 번 더 읽기가 끝나기를 기다린다.
        QTest::qWait(300);
        const auto Wakes = Volume()["wakes"].toInteger();

        // 1) 제외 경로(데이터 폴더) 안의 쓰기로는 깨지 않는다.
        for (int I = 0; I < 10; ++I) QVERIFY(Touch(Data + QStringLiteral("/probe-%1.tmp").arg(I)));
        QTRY_VERIFY_WITH_TIMEOUT(Volume()["ignoredWakes"].toInteger() > 0, 5000);
        QCOMPARE(Volume()["wakes"].toInteger(), Wakes);

        // 2) 루트의 만들기·이름 바꾸기·지우기는 주기 읽기(20 s)를 기다리지 않고 반영된다.
        QVERIFY(Touch(Root + "/wake-probe.txt"));
        QTRY_COMPARE_WITH_TIMEOUT(Found("wake-probe"), 1, 3000);
        QVERIFY(Volume()["wakes"].toInteger() > Wakes);
        QVERIFY(QFile::rename(Root + "/wake-probe.txt", Root + "/wake-renamed.txt"));
        QTRY_VERIFY_WITH_TIMEOUT(Found("wake-renamed") == 1 && Found("wake-probe") == 0, 3000);
        QVERIFY(QFile::remove(Root + "/wake-renamed.txt"));
        QTRY_COMPARE_WITH_TIMEOUT(Found("wake-renamed"), 0, 3000);

        // 3) 연 채 쓰다 닫은 파일: 쓰기·닫기에는 알림이 오지 않지만, 쓰는 중으로 본 파일이 있는 동안 당긴 읽기가 닫힌 뒤 크기를 읽는다.
        const auto SizeOf = [&](const QString& Leaf) -> qint64 {
            const auto Reply = Client.Request(Message::Query, wire::Encode(SearchRequest{Leaf, "contains", Root}), 2000);
            const auto Page = Reply ? wire::DecodePage(*Reply) : std::nullopt;
            return Page && Page->rows_.size() == 1 ? qint64(Page->rows_.front().size_) : -1;
        };
        {
            QFile Open(Root + "/open-probe.txt");
            QVERIFY(Open.open(QIODevice::WriteOnly | QIODevice::Unbuffered));
            QCOMPARE(Open.write("first"), 5);
            QTRY_COMPARE_WITH_TIMEOUT(Found("open-probe"), 1, 3000);
            QTest::qWait(300);
            QCOMPARE(Open.write(" second line"), 12);
        }
        QTRY_COMPARE_WITH_TIMEOUT(SizeOf("open-probe"), 17, 1500);
        Stop();

        // 4) notifyWake를 끄면 주기 읽기만 한다: 같은 만들기가 1.5 s 안에 보이지 않는다.
        QVERIFY(WriteConfig(false));
        Server.start(Exe, Args);
        QVERIFY(Server.waitForStarted());
        QTRY_COMPARE_WITH_TIMEOUT(Volume()["state"].toString(), QString("ready"), 10000);
        QVERIFY(!Volume()["notify"].toBool());
        QVERIFY(Touch(Root + "/poll-probe.txt"));
        QTest::qWait(1500);
        QCOMPARE(Found("poll-probe"), 0);
        Stop();
    }

    void contentSnapshotPages()
    {
        using namespace hc::index;
        QTemporaryDir Source(QDir::current().filePath("hc-content-pages-XXXXXX")), Data;
        QVERIFY(Source.isValid() && Data.isValid());
        for (const auto& Leaf : {QStringLiteral("보고서.txt"), QStringLiteral("z.txt")}) {
            QFile Text(Source.filePath(Leaf));
            QVERIFY(Text.open(QIODevice::WriteOnly));
            QCOMPARE(Text.write("shared needle text"), 18);
        }
        auto Options = DefaultIndexerConfig()["content"].toObject();
        Options["roots"] = QJsonArray{Source.path()};
        Options["exclude"] = QJsonArray{};
        ContentIndex Index(Data.path(), Options);
        Index.Refresh();
        QTRY_COMPARE_WITH_TIMEOUT(Index.Status()["state"].toString(), QString("ready"), 10000);
        const std::atomic_bool Cancel{false};
        SearchRequest Request{"needle", "content", Source.path(), 0, 1};
        const auto Snapshot = Index.Snapshot(Request, Cancel);
        QVERIFY(Snapshot);
        const auto First = Snapshot->Page(0, 1);
        const auto Second = Snapshot->Page(1, 1);
        QCOMPARE(First.total_, 2ull);
        QCOMPARE(Second.total_, First.total_);
        QCOMPARE(First.rows_.size(), 1);
        QCOMPARE(Second.rows_.size(), 1);
        QCOMPARE(First.rows_.front().path_, Source.filePath("z.txt"));
        QCOMPARE(Second.rows_.front().path_, Source.filePath(QStringLiteral("보고서.txt")));
        QCOMPARE(Second.rows_.front().size_, 18ull);
        QVERIFY(Snapshot->Page(2, 1).rows_.empty());
        QVERIFY(QFile::remove(First.rows_.front().path_));
        Index.Changed({First.rows_.front().path_});
        QTRY_COMPARE_WITH_TIMEOUT(Index.Search(Request, Cancel).value_or(SearchPage{}).total_, 1ull, 10000);
        QCOMPARE(Snapshot->Page(0, 1).rows_.front().path_, First.rows_.front().path_);
        // v2: 근사 건수와 페이지 이어 받기(20만 행 초과)
        hc::index::tests::ContentLargeSnapshot();
    }

    // 본문 색인 v2 제품 전환(P6): tstContentIndex.cpp
    void contentBuildResumeAfterMerge() { hc::index::tests::ContentBuildResumeAfterMerge(); }
    void contentRelocateKeys() { hc::index::tests::ContentRelocateKeys(); }
    void contentPreparationBudget() { hc::index::tests::ContentPreparationBudget(); }
    void contentFormatChange() { hc::index::tests::ContentFormatChange(); }
    void contentRtfText() { hc::index::tests::ContentRtfText(); }
    void contentWorkerReuse() { hc::index::tests::ContentWorkerReuse(); }
    void contentKeyDebounce() { hc::index::tests::ContentKeyDebounce(); }
    void contentSharedBodies() { hc::index::tests::ContentSharedBodies(); }
    void contentStatusCounts() { hc::index::tests::ContentStatusCounts(); }
    void contentNameRebuildNoReads() { hc::index::tests::ContentNameRebuildNoReads(); }
    void contentFolderSubtreeChanges() { hc::index::tests::ContentFolderSubtreeChanges(); }
    void contentRestartReconcile() { hc::index::tests::ContentRestartReconcile(); }
    void contentCrashRestart() { hc::index::tests::ContentCrashRestart(); }
    void contentCrashChild() { hc::index::tests::ContentCrashChild(); }
    void snippetWireAndText() { hc::index::tests::SnippetWireAndText(); }
    void snippetServer() { hc::index::tests::SnippetServer(); }
    void contentPageWire() { hc::index::tests::ContentPageWire(); }
    void contentNameRanks() { hc::index::tests::ContentNameRanks(); }
    void contentNameCandidates() { hc::index::tests::ContentNameCandidates(); }
    void contentDataFiles() { hc::index::tests::ContentDataFiles(); }
    void contentDefenderStatus() { hc::index::tests::ContentDefenderStatus(); }
    void contentShadowMeasure() { hc::index::tests::ContentShadowMeasure(); }
    void contentUpdateMeasure() { hc::index::tests::ContentUpdateMeasure(); }
    void contentMemoryMeasure() { hc::index::tests::ContentMemoryMeasure(); }
    void contentRankMeasure() { hc::index::tests::ContentRankMeasure(); }
    void indexLatencyMeasure() { hc::index::tests::IndexLatencyMeasure(); }

    // 폴더 변경 증분 반영(부모 포인터 변경분) 검증: tstFolderDelta.cpp
    void folderDeltaRebuildKeepsContent() { hc::index::tests::FolderDeltaRebuildKeepsContent(); }
    void folderDeltaRandom() { hc::index::tests::FolderDeltaRandom(); }
    void folderDeltaScenario() { hc::index::tests::FolderDeltaScenario(); }

    void sortedPagesAcrossRoots()
    {
        using namespace hc::index;
        QTemporaryDir Temp;
        QVERIFY(Temp.isValid());
        const auto A = Temp.filePath("root1"), B = Temp.filePath("root2");
        QVERIFY(QDir().mkdir(A) && QDir().mkdir(B));
        const QStringList Paths{A + "/item3", A + "/item4", B + "/item1", B + "/item2"};
        const int Sizes[] = {4, 1, 3, 2};
        for (qsizetype I = 0; I < Paths.size(); ++I) {
            QFile File(Paths[I]);
            QVERIFY(File.open(QIODevice::WriteOnly));
            QCOMPARE(File.write(QByteArray(Sizes[I], 'x')), Sizes[I]);
            QVERIFY(File.setFileTime(QDateTime::fromSecsSinceEpoch(1700000000 + I), QFileDevice::FileModificationTime));
        }
        const auto Pipe = "hc-index-sort-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        QProcess Server;
        Server.start(QCoreApplication::applicationDirPath() + "/hc-indexd.exe",
            {"user", "--pipe", Pipe, "--data", Temp.filePath("index"), "--root", A, "--root", B});
        QVERIFY(Server.waitForStarted());
        IndexClient Client(Pipe);
        const auto Middle = [&](SortColumn Column, bool Reverse) {
            SearchRequest Request{"item", "starts", {}, 1, 2};
            Request.sort_ = Column;
            Request.descending_ = Reverse;
            const auto Reply = Client.Request(Message::Query, wire::Encode(Request));
            const auto Page = Reply ? wire::DecodePage(*Reply) : std::nullopt;
            QStringList Result;
            if (Page && Page->total_ == 4)
                for (const auto& Row : Page->rows_) Result.append(QFileInfo(Row.path_).fileName());
            return Result;
        };
        QTRY_COMPARE_WITH_TIMEOUT(Middle(SortColumn::Name, false), (QStringList{"item2","item3"}), 10000);
        QCOMPARE(Middle(SortColumn::Path, false), (QStringList{"item4","item1"}));
        QCOMPARE(Middle(SortColumn::Size, true), (QStringList{"item1","item2"}));
        QCOMPARE(Middle(SortColumn::Modified, true), (QStringList{"item1","item4"}));
        IndexClient::Connection Connection;
        SearchRequest Request{"item", "starts", A, 0, 1};
        const auto Initial = Client.Request(Connection, Message::Query, wire::Encode(Request), 2000);
        QVERIFY(Initial);
        auto Page = wire::DecodePage(*Initial);
        QVERIFY(Page);
        QCOMPARE(Page->total_, 2ull);
        Request.revision_ = Page->revision_;
        Request.offset_ = 1;
        QFile Added(B + "/item0");
        QVERIFY(Added.open(QIODevice::WriteOnly));
        Added.close();
        const auto Published = [&] {
            const auto Reply = Client.Request(Message::Query, wire::Encode(SearchRequest{"item0", "starts", B}), 2000);
            return Reply && wire::DecodePage(*Reply).value_or(SearchPage{}).total_ == 1;
        };
        QTRY_VERIFY_WITH_TIMEOUT(Published(), 10000);
        const auto Next = Client.Request(Connection, Message::Page, wire::Encode(Request), 2000);
        QVERIFY(Next);
        Page = wire::DecodePage(*Next);
        QVERIFY(Page);
        QCOMPARE(Page->total_, 2ull);
        QCOMPARE(Page->rows_.size(), 1);
        QCOMPARE(Page->rows_.front().path_, A + "/item4");
        Connection.Reset();
        QVERIFY(Client.Request(Message::Shutdown));
        QVERIFY(Server.waitForFinished());
    }

    void userServer()
    {
        using namespace hc::index;
        const QString Pipe = "hc-index-test-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        const auto Exe = QCoreApplication::applicationDirPath() + "/hc-indexd.exe";
        QTemporaryDir Data;
        QVERIFY(Data.isValid());
        QTemporaryDir Source;
        QVERIFY(Source.isValid());
        const QStringList Arguments{"user", "--pipe", Pipe, "--data", Data.path(), "--root", Source.path()};
        const QStringList SortedPaths{"part2/item2", "part2/sub/item2", "part10/item2", "part2/item10"};
        QVERIFY(QDir().mkpath(Source.filePath("part5")));
        for (const auto& Relative : SortedPaths) {
            const auto Path = Source.filePath(Relative);
            QVERIFY(QDir().mkpath(QFileInfo(Path).path()));
            QFile Item(Path);
            QVERIFY(Item.open(QIODevice::WriteOnly));
        }
        for (int I = 0; I < 140; ++I) {
            const auto Dir = Source.filePath("group" + QString::number(I));
            QVERIFY(QDir().mkdir(Dir));
            QFile Duplicate(QDir(Dir).filePath("shared.zzz"));
            QVERIFY(Duplicate.open(QIODevice::WriteOnly));
        }
        for (const auto& Leaf : {QStringLiteral("a\u0301.zzz"), QStringLiteral("한a.zzz"),
                QStringLiteral("HOST.zzz"), QStringLiteral("ho\u017ft.zzz")}) {
            QFile NonAscii(Source.filePath("part2/sub/" + Leaf));
            QVERIFY(NonAscii.open(QIODevice::WriteOnly));
        }
        QFile Sample(Source.filePath(QStringLiteral("보고서.txt")));
        QVERIFY(Sample.open(QIODevice::WriteOnly));
        QCOMPARE(Sample.write("index fixture"), 13);
        Sample.close();
        QProcess Server;
        Server.start(Exe, Arguments);
        QVERIFY(Server.waitForStarted(5000));
        IndexClient Client(Pipe);
        QTRY_VERIFY_WITH_TIMEOUT(Client.Request(Message::Ping).has_value(), 5000);
        const auto Results = [&] {
            const auto Reply = Client.Request(Message::Query, wire::Encode(SearchRequest{"ㅂㄱㅅ", "korean:starts", Source.path(), 0, 10}), 2000);
            return Reply ? wire::DecodePage(*Reply) : std::optional<SearchPage>{};
        };
        QTRY_VERIFY_WITH_TIMEOUT(Results().value_or(SearchPage{}).total_ == 1, 5000);
        {
            IndexClient::Connection Session;
            const auto Hello = Client.Request(Session, Message::Hello, propsWire::Hello(), 2000);
            QVERIFY(Hello);
            const auto Caps = SearchCapabilities::FromHello(QJsonDocument::fromJson(*Hello).object());
            QVERIFY(Caps.snippet_ && Caps.options_ == QueryOptions);
            const auto Count = [&](const QString& Text, quint32 Flags) {
                SearchRequest Q{Text, "everything", Source.path()};
                Q.sdkFlags_ = Flags;
                const auto Bytes = Client.Request(Session, Message::Query, wire::Encode(Q), 2000);
                const auto Page = Bytes ? wire::DecodePage(*Bytes) : std::nullopt;
                return Page ? qint64(Page->total_) : -1;
            };
            QCOMPARE(Count("ㅂㄱㅅ", 0), 1);
            QCOMPARE(Count("ㅂㄱㅅ", DisableInitials), 0);
            QCOMPARE(Count("host", MatchCase), 0);
            QCOMPARE(Count("HOST", MatchCase | MatchWord), 1);
            QCOMPARE(Count("ite", MatchWord), 0);
            QCOMPARE(Count("^item[0-9]+$", MatchRegex), 4);
            QCOMPARE(Count("part2/sub/item2", MatchCase | MatchPath), 1);
            SearchRequest Q{"item", "everything", Source.path(), 0, 1};
            Q.sdkFlags_ = MatchCase;
            const auto First = Client.Request(Session, Message::Query, wire::Encode(Q), 2000);
            QVERIFY(First);
            const auto Page = wire::DecodePage(*First);
            QVERIFY(Page && Page->total_ == 4 && Page->rows_.size() == 1);
            Q.offset_ = 1;
            Q.revision_ = Page->revision_;
            Q.sdkFlags_ = 0;
            QVERIFY(!Client.Request(Session, Message::Page, wire::Encode(Q), 2000));
        }
        for (const auto& Match : QStringList{"contains", "korean:contains", "korean:starts", "korean:endstem", "korean:contains:0"}) {
            for (const auto& Text : QStringList{"ost", "ㅂㄱㅅ", "보", "shared", "á"}) {
                for (const auto Column : {SortColumn::Name, SortColumn::Path, SortColumn::Size, SortColumn::Modified}) {
                    SearchRequest Request{Text, Match, {}, 0, 1000};
                    Request.sort_ = Column;
                    const auto Grouped = Client.Request(Message::Query, wire::Encode(Request), 2000);
                    Request.scope_ = Source.path(); // Scoped queries match individual rows.
                    const auto Scoped = Client.Request(Message::Query, wire::Encode(Request), 2000);
                    QVERIFY(Grouped && Scoped);
                    QCOMPARE(*Grouped, *Scoped);
                    if (Text == "ost" && Match.contains("contains")) {
                        const auto Page = wire::DecodePage(*Grouped);
                        QVERIFY(Page);
                        QCOMPARE(Page->total_, 2ull); // HOST and hoſt must both survive the posting filter.
                    }
                }
            }
        }
        const auto RegexCount = [&](const QString& Pattern) -> qint64 {
            const SearchRequest Request{QStringLiteral("\"regex:%1\"").arg(Pattern), "everything", Source.path(), 0, 10};
            const auto Reply = Client.Request(Message::Query, wire::Encode(Request), 2000);
            const auto Page = Reply ? wire::DecodePage(*Reply) : std::nullopt;
            return Page ? qint64(Page->total_) : -1;
        };
        QCOMPARE(RegexCount(hc::quickfind::KoreanSearchPattern("ㅂㄱ", "starts")), 1);
        QCOMPARE(RegexCount(hc::quickfind::KoreanSearchPattern("ㅂㄱㅅ", "contains")), 1);
        QCOMPARE(RegexCount(QStringLiteral(R"(^보고서\.txt$)")), 1);
        QCOMPARE(RegexCount(QStringLiteral(R"((never|보고서)\.txt$)")), 1);
        // An explicit scope uses the row matcher. Both plans must produce the same ordered page.
        for (const auto& Text : QStringList{"file:", "folder:", "a", "ITEM", "folder:part", "ext:txt", "wfn:item2",
                "file: !ext:txt", "<item2|ext:txt>", "startwith:part", "endwith:item2", "sh*zzz", "wfn:shared.zzz",
                QStringLiteral("\"%1/part2/\" ext:zzz").arg(Source.path()), QStringLiteral("보고서")}) {
            for (const bool Reverse : {false, true}) {
                SearchRequest Request{Text, "everything", {}, 0, 50};
                Request.descending_ = Reverse;
                const auto Fast = Client.Request(Message::Query, wire::Encode(Request));
                Request.scope_ = Source.path();
                const auto Reference = Client.Request(Message::Query, wire::Encode(Request));
                QVERIFY2(Fast && Reference, qPrintable(Text));
                QCOMPARE(*Fast, *Reference);
            }
        }
        const auto OrderedPaths = [&](quint32 Offset, quint32 Limit) {
            const auto Reply = Client.Request(Message::Query, wire::Encode(SearchRequest{"item", "starts", Source.path(), Offset, Limit}), 2000);
            QStringList Paths;
            if (Reply) {
                if (const auto Page = wire::DecodePage(*Reply))
                    for (const auto& Hit : Page->rows_) Paths.append(QDir(Source.path()).relativeFilePath(Hit.path_));
            }
            return Paths;
        };
        QCOMPARE(OrderedPaths(0, 10), SortedPaths);
        IndexClient::Connection Connection;
        SearchRequest Cursor{"item", "starts", Source.path(), 0, 2};
        const auto FirstReply = Client.Request(Connection, Message::Query, wire::Encode(Cursor), 2000);
        QVERIFY(FirstReply);
        const auto FirstPage = wire::DecodePage(*FirstReply);
        QVERIFY(FirstPage);
        QCOMPARE(FirstPage->total_, quint64(SortedPaths.size()));
        Cursor.offset_ = quint32(FirstPage->rows_.size());
        Cursor.revision_ = FirstPage->revision_;
        QCOMPARE(Cursor.offset_, 2u);
        // This name sorts between two base rows with the same leaf.
        QFile Added(Source.filePath("part5/item2"));
        QVERIFY(Added.open(QIODevice::WriteOnly));
        Added.close();
        auto NewOrder = SortedPaths;
        NewOrder.insert(2, "part5/item2");
        QTRY_COMPARE_WITH_TIMEOUT(OrderedPaths(0, 10), NewOrder, 10000);
        QVERIFY(!Client.Request(Message::Page, wire::Encode(Cursor), 2000));
        const auto NextReply = Client.Request(Connection, Message::Page, wire::Encode(Cursor), 2000);
        QVERIFY(NextReply);
        const auto SecondPage = wire::DecodePage(*NextReply);
        QVERIFY(SecondPage);
        QCOMPARE(SecondPage->total_, FirstPage->total_);
        QStringList Remaining;
        for (const auto& Hit : SecondPage->rows_) Remaining.append(QDir(Source.path()).relativeFilePath(Hit.path_));
        QCOMPARE(Remaining, SortedPaths.mid(2));
        QByteArray Close;
        wire::Append(Close, quint32(Cursor.revision_));
        QVERIFY(Client.Request(Connection, Message::Close, Close, 2000));
        QVERIFY(!Client.Request(Connection, Message::Page, wire::Encode(Cursor), 2000));
        QCOMPARE(OrderedPaths(1, 3), NewOrder.mid(1, 3));
        const auto Row = Results()->rows_.front();
        QCOMPARE(Row.path_, Sample.fileName());
        QCOMPARE(Row.size_, quint64(13));
        const auto Total = [&] {
            const auto Page = Results();
            return Page ? qint64(Page->total_) : qint64(-1);
        };
        const auto NewPath = Source.filePath(QStringLiteral("보고서-변경.txt"));
        QVERIFY(Sample.rename(NewPath));
        const auto Renamed = [&] {
            const auto Page = Results();
            return Page && Page->rows_.size() == 1 && Page->rows_.front().path_ == NewPath;
        };
        QTRY_VERIFY_WITH_TIMEOUT(Renamed(), 10000);
        QVERIFY(Client.Request(Message::Shutdown).has_value());
        QVERIFY(Server.state() == QProcess::NotRunning || Server.waitForFinished(5000));
        Server.start(Exe, Arguments);
        QVERIFY(Server.waitForStarted(5000));
        QTRY_COMPARE_WITH_TIMEOUT(Total(), qint64(1), 10000);
        QVERIFY(Sample.remove());
        QTRY_COMPARE_WITH_TIMEOUT(Total(), qint64(0), 10000);
        QVERIFY(Sample.open(QIODevice::WriteOnly));
        QCOMPARE(Sample.write("again"), 5);
        Sample.close();
        QTRY_COMPARE_WITH_TIMEOUT(Total(), qint64(1), 10000);
        const auto Hello = Client.Request(Message::Hello, R"({"version":1})");
        QVERIFY(Hello.has_value());
        QCOMPARE(QJsonDocument::fromJson(*Hello).object().value("mode").toString(), "user");
        QVERIFY(!Client.Request(Message::Hello, R"({"version":0})").has_value());
        const auto Stats = Client.Request(Message::Stats);
        QVERIFY(Stats.has_value());
        QVERIFY(QJsonDocument::fromJson(*Stats).object().value("connections").toInt() >= 1);
        // Split a header across writes, then pipeline the next request on this connection.
        QLocalSocket Stream;
        Stream.connectToServer(Pipe);
        QVERIFY(Stream.state() == QLocalSocket::ConnectedState || Stream.waitForConnected(2000));
        const auto First = Frame(Message::Ping, 23, 0, {});
        const auto Second = Frame(Message::Ping, 24, 0, {});
        QCOMPARE(Stream.write(First.first(5)), 5);
        Stream.flush();
        QCOMPARE(Stream.write(First.sliced(5) + Second), First.size() - 5 + Second.size());
        Stream.flush();
        QDeadlineTimer Until(2000);
        while (Stream.bytesAvailable() < 2 * qint64(sizeof(FrameHeader))) {
            QVERIFY(!Until.hasExpired() && Stream.waitForReadyRead(int(Until.remainingTime())));
        }
        QCOMPARE(Stream.readAll(), Frame(Message::Ping, 23, Final, {}) + Frame(Message::Ping, 24, Final, {}));
        // A bad length closes only its connection, before allocating the advertised payload.
        const FrameHeader Bad{MaxPayload + 1, Message::Ping, 0, 25};
        QCOMPARE(Stream.write(reinterpret_cast<const char*>(&Bad), sizeof(Bad)), qint64(sizeof(Bad)));
        Stream.flush();
        QTRY_COMPARE_WITH_TIMEOUT(Stream.state(), QLocalSocket::UnconnectedState, 2000);
        QVERIFY(!Client.Request(Message::Shutdown, "unexpected").has_value());
        QCOMPARE(QProcess::execute(Exe, Arguments), 3);
        QVERIFY(Client.Request(Message::Shutdown).has_value());
        QVERIFY(Server.state() == QProcess::NotRunning || Server.waitForFinished(5000));
        QCOMPARE(Server.exitCode(), 0);
    }
};

QTEST_GUILESS_MAIN(IndexTest)
#include "tstIndex.moc"
