#include "stdafx.h"
#include "subtitles.hpp"
/// 모듈
#include "subtitleAss.hpp"
#include "subtitleBitmap.hpp"
#include "subtitlePaint.hpp"
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
extern "C"
{
#include <libavcodec/avcodec.h>
}
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtEndian>
#ifdef DECLARE_CMNLIBSV2_NAMESPACE
DECLARE_CMNLIBSV2_NAMESPACE
#endif

namespace hc::video
{
    namespace
    {
        using namespace subtitle;

        QString indexPath(QString Path)
        {
            return Path.endsWith(".sub", Qt::CaseInsensitive) ? Path.chopped(3) + "idx" : Path;
        }

        QString suffixLanguage(const QString &Stem)
        {
            for (auto Word : Stem.toLower().split(QRegularExpression("[._ -]"), Qt::SkipEmptyParts))
            {
                if (Word == "forced" || Word == "default" || Word == "sdh")
                    continue;
                const auto Code = Language(Word);
                if (QLocale::codeToLanguage(Code) != QLocale::AnyLanguage && Code.size() >= 2)
                    return Code;
            }
            return {};
        }

        QList<SubtitleTrack> inspect(const QString &Path, int Id, const QString &Encoding, QString Tag, Source Origin)
        {
            const auto Name = indexPath(Path);
            auto Bytes = Read(Name);
            if (Bytes.isEmpty())
                return {};
            SubtitleTrack Track;
            Track.path_ = Name;
            Track.title_ = QFileInfo(Name).fileName();
            Track.source_ = Origin;
            Track.forced_ = Tag.contains("forced", Qt::CaseInsensitive);
            Track.default_ = Tag.contains("default", Qt::CaseInsensitive);
            QStringList Codes;
            if (Bytes.left(256).contains("VobSub index file") ||
                (Name.endsWith(".idx", Qt::CaseInsensitive) && Bytes.contains("filepos:")))
            {
                auto Index = VobSub(Name, Bytes, {}, true);
                if (Index.languages_.isEmpty())
                    return {};
                Codes = Index.languages_;
                Track.bitmap_ = true;
                Track.format_ = "VobSub";
            }
            else
            {
                auto Script = Parse(Bytes, Encoding, {}, true);
                if (Script.format_.isEmpty())
                    return {};
                Track.format_ = Script.format_;
                Codes = Script.classes_;
            }
            if (Codes.isEmpty())
                Codes.append(QString{});
            QList<SubtitleTrack> Tracks;
            for (auto Code : Codes)
            {
                if (Id < 0 || Id > 65535)
                    break;
                Track.id_ = Id++;
                Track.language_ = Code.isEmpty() ? suffixLanguage(Tag) : Code;
                Tracks.append(Track);
            }
            return Tracks;
        }

        QString embeddedText(const SubtitlePacket &Packet, int Codec)
        {
            QByteArrayView Data(Packet.data_);
            if (Codec == AV_CODEC_ID_MOV_TEXT)
            {
                if (Data.size() < 2)
                    return {};
                const auto Len = qFromBigEndian<quint16>(Data.constData());
                if (Len > Data.size() - 2)
                    return {};
                Data = Data.sliced(2, Len);
            }
            if (Data.startsWith(QByteArrayView("\xfe\xff", 2)) || Data.startsWith(QByteArrayView("\xff\xfe", 2)))
                return QStringDecoder(QStringConverter::Utf16, QStringConverter::Flag::Stateless).decode(Data);
            return QString::fromUtf8(Data);
        }

        class Renderer final : public ISubtitleRenderer
        {
          public:
            explicit Renderer(qint64 Budget = 192 * 1024 * 1024) : budget_(Budget) {}
            AssStats Stats() const
            {
                auto Result = ass_ ? ass_->Stats() : AssStats{};
                Result.fallbacks_ = fallbacks_;
                return Result;
            }
            QList<SubtitleTrack> Discover(const QString &Path, int First) override
            {
                // Directory enumeration may block on a remote share. Only SidecarFile
                // owns a file handle that ReleaseFile must wait for.
                const auto Stop = SubtitleReads::Guard{}.Token();
                if (Stop.stop_requested() || !IsMediaPath(Path))
                    return {};
                const QFileInfo Media(Path);
                const auto Base = Media.completeBaseName();
                static const QStringList Ext = {"srt", "smi", "sami", "ass", "ssa", "vtt", "idx"};
                QList<SubtitleTrack> Result;
                const QDir Dir = Media.dir();
                if (testing::beforeEnumerate)
                    testing::beforeEnumerate();
                if (Stop.stop_requested())
                    return {};
                for (const auto &Item : Dir.entryInfoList(QDir::Files, QDir::Name | QDir::IgnoreCase))
                {
                    if (Stop.stop_requested())
                        return {};
                    if (!Ext.contains(Item.suffix().toLower()) ||
                        Item.absoluteFilePath().compare(Media.absoluteFilePath(), Qt::CaseInsensitive) == 0)
                        continue;
                    const auto Stem = Item.completeBaseName();
                    if (!Stem.startsWith(Base, Qt::CaseInsensitive))
                        continue;
                    const auto Tag = Stem.mid(Base.size());
                    if (!Tag.isEmpty() &&
                        (!QString("._- ").contains(Tag.front()) ||
                         (suffixLanguage(Tag).isEmpty() && Tag.compare(".forced", Qt::CaseInsensitive) != 0 &&
                          Tag.compare(".default", Qt::CaseInsensitive) != 0)))
                        continue;
                    Result += inspect(Item.absoluteFilePath(), First + int(Result.size()), style_.encoding_, Tag,
                                      Source::Sidecar);
                    if (Result.size() >= 256)
                    {
                        Result.resize(256);
                        break;
                    }
                }
                return Result;
            }

            bool Open(const QString &, const SubtitleTrack &Track, QString &Error) override
            {
                Close();
                Error.clear();
                track_ = Track;
                const auto Path = indexPath(Track.path_);
                bytes_ = Read(Path);
                if (bytes_.left(256).contains("VobSub index file") ||
                    (Path.endsWith(".idx", Qt::CaseInsensitive) && bytes_.contains("filepos:")))
                {
                    auto Index = VobSub(Path, bytes_, Track.language_, false);
                    bytes_.clear();
                    SubtitleStream S;
                    S.codecId_ = AV_CODEC_ID_DVD_SUBTITLE;
                    S.canvas_ = Index.size_;
                    S.extradata_ = Index.header_;
                    if (!Index.packets_.isEmpty() && OpenEmbedded({}, Track, S, Error))
                    {
                        for (const auto &P : std::as_const(Index.packets_))
                            Feed(P);
                        if (!cues_.isEmpty())
                            return true;
                    }
                }
                else if (!bytes_.isEmpty() && parseFile())
                    return true;
                Close();
                Error = QCoreApplication::translate("VideoSubtitles", "자막을 읽을 수 없습니다.");
                return false;
            }

            bool OpenEmbedded(const QString &, const SubtitleTrack &Track, const SubtitleStream &Stream,
                              QString &Error) override
            {
                Close();
                Error.clear();
                track_ = Track;
                stream_ = Stream;
                switch (Stream.codecId_)
                {
                case AV_CODEC_ID_ASS:
                case AV_CODEC_ID_SSA:
                    header_ = QString::fromUtf8(Stream.extradata_);
                    if (!header_.contains("[Events]", Qt::CaseInsensitive))
                        header_ += "\n[Events]\n";
                    if (style_.assNative_ && !secondary_)
                        ass_ = std::make_unique<AssPainter>(stream_);
                    return true;
                case AV_CODEC_ID_SUBRIP:
                case AV_CODEC_ID_TEXT:
                case AV_CODEC_ID_WEBVTT:
                case AV_CODEC_ID_MOV_TEXT:
                    return true;
                case AV_CODEC_ID_HDMV_PGS_SUBTITLE:
                case AV_CODEC_ID_DVD_SUBTITLE:
                case AV_CODEC_ID_DVB_SUBTITLE:
                    decoder_ = std::make_unique<Decoder>();
                    if (decoder_->Open(Stream))
                        return true;
                    break;
                }
                Close();
                Error = QCoreApplication::translate("VideoSubtitles", "지원하지 않는 자막 형식입니다.");
                return false;
            }

            void Feed(const SubtitlePacket &Packet) override
            {
                if (!stream_.codecId_ || Packet.data_.size() > MaxBytes || Packet.startMs_ < -MaxTimeMs ||
                    Packet.startMs_ >= MaxTimeMs || Packet.durationMs_ < 0 || Packet.durationMs_ > MaxTimeMs)
                    return;
                Cue C;
                if (decoder_)
                {
                    auto Decoded = decoder_->Decode(Packet);
                    if (!Decoded)
                        return;
                    C = std::move(*Decoded);
                    // DVD packets are self-contained. Keep them compressed so an entire external
                    // .sub file remains seekable even if its expanded bitmaps exceed the cache.
                    if (stream_.codecId_ == AV_CODEC_ID_DVD_SUBTITLE && !C.images_.isEmpty())
                    {
                        C.images_.clear();
                        C.dvd_ = Packet.data_;
                    }
                }
                else
                {
                    auto Text = embeddedText(Packet, stream_.codecId_);
                    if (Text.size() > MaxLine)
                        return;
                    if (!header_.isEmpty())
                    {
                        if (Text.startsWith("Dialogue:", Qt::CaseInsensitive))
                            Text =
                                "0," + Text.section(':', 1).section(',', 0, 0).trimmed() + "," + Text.section(',', 3);
                        if (Text.count(',') < 8)
                            return;
                        C = Plain(Text.section(',', 8), true);
                        C.ass_ = Text;
                        C.animated_ = Animated(Text);
                        C.order_ = Text.section(',', 0, 0).toLongLong();
                    }
                    else
                        C = Plain(Text);
                    C.start_ = Packet.startMs_;
                    C.untilNext_ = Packet.durationMs_ == 0;
                    C.end_ = C.untilNext_ ? MaxTimeMs : C.start_ + Packet.durationMs_;
                }
                if (C.start_ >= C.end_)
                    return;
                auto It = std::lower_bound(cues_.cbegin(), cues_.cend(), C.start_,
                                           [](const Cue &A, qint64 B) { return A.start_ < B; });
                while (It != cues_.cend() && It->start_ == C.start_)
                {
                    if (It->text_ == C.text_ && It->ass_ == C.ass_ &&
                        (decoder_ || It->end_ == C.end_ || It->untilNext_))
                        return;
                    ++It;
                }
                const qsizetype Index = It - cues_.cbegin();
                const auto Cost = [](const Cue &Value) {
                    qint64 Total = (Value.text_.size() + Value.ass_.size()) * 2 + Value.dvd_.size();
                    for (const auto &L : Value.images_)
                        Total += L.pixels_.sizeInBytes() + 1024;
                    return Total;
                };
                C.id_ = ++revision_;
                if (!C.ass_.isEmpty())
                    dirtyAt_ = qMin(dirtyAt_, C.start_);
                used_ += Cost(C);
                cues_.insert(Index, std::move(C));
                qsizetype Start = qMax<qsizetype>(0, Index - 1);
                while (cues_.size() > MaxCues || used_ > budget_)
                {
                    // An insert after a backwards seek may precede every cached picture. Protect
                    // that insert and the playback head even if Render has not caught up to the seek.
                    const auto Distance = [&](const Cue &Value) {
                        if (Value.id_ == revision_)
                            return qint64(-1);
                        const auto FromPacket = qAbs(Value.start_ - Packet.startMs_);
                        const auto FromPlay =
                            qMax<qint64>(0, qMax(Value.start_ - lastTime_, lastTime_ - Value.end_ + 1));
                        return qMin(FromPlay, FromPacket);
                    };
                    auto Farthest = std::max_element(cues_.cbegin(), cues_.cend(), [&](const Cue &A, const Cue &B) {
                        return Distance(A) < Distance(B);
                    });
                    used_ -= Cost(*Farthest);
                    cues_.erase(Farthest);
                    Start = 0;
                    invalidate();
                }
                updateEnds(Start);
                if (Index <= lastIndex_)
                    invalidate();
                next_ = -1;
            }

            void Flush() override
            {
                if (decoder_)
                    decoder_->Flush();
                ++seek_;
                nativeSeen_ = false;
                grace_.invalidate();
                invalidate();
            }

            void Close() override
            {
                ass_.reset();
                preparedSize_ = {};
                revision_ = 0;
                dirtyAt_ = MaxTimeMs;
                grace_.invalidate();
                nativeSeen_ = false;
                fallbacks_ = 0;
                lastTime_ = 0;
                decoder_.reset();
                cues_.clear();
                used_ = 0;
                stream_ = {};
                bytes_.clear();
                source_.clear();
                header_.clear();
                encoding_.clear();
                track_ = {};
                invalidate();
            }

            void SetStyle(const SubtitleStyle &Style, bool Secondary) override
            {
                if (Secondary == secondary_ && ToJson(Style) == ToJson(style_))
                    return;
                const bool DecodeAgain = style_.encoding_ != Style.encoding_ && !bytes_.isEmpty();
                style_ = Style;
                secondary_ = Secondary;
                if (DecodeAgain)
                    parseFile();
                invalidate();
            }

            void SetViewport(QSize Size, bool Pip, double Dpr) override
            {
                if (Size == size_ && Pip == pip_ && dpr_ == Dpr)
                    return;
                size_ = Size;
                pip_ = Pip;
                dpr_ = Dpr;
                invalidate();
            }
            qint64 Next() const
            {
                return next_;
            }
            QString Encoding() const
            {
                return encoding_;
            }

            QList<SubtitleLayer> Render(qint64 Position) override
            {
                next_ = -1;
                if (size_.isEmpty() || qint64(size_.width()) * size_.height() > 33554432 || size_.width() > 16384 ||
                    size_.height() > 16384)
                    return {};
                lastTime_ = qBound(-MaxTimeMs, Position, MaxTimeMs);
                qint64 Boundary;
                auto Active = at(lastTime_, Boundary);
                next_ = Boundary == MaxTimeMs ? -1 : Boundary;
                if (!cues_.isEmpty() && (!source_.isEmpty() || !header_.isEmpty()) && style_.assNative_ && !secondary_)
                    return native(lastTime_, Active, Boundary);
                if (Active != active_)
                {
                    invalidatePixels();
                    active_ = Active;
                    QList<const Cue *> Text;
                    for (const auto Index : std::as_const(active_))
                    {
                        const auto &C = cues_.at(Index);
                        lastIndex_ = Index;
                        if (!C.dvd_.isEmpty())
                        {
                            const auto Picture = decoder_->Decode({C.start_, 0, C.dvd_});
                            if (Picture)
                                layers_ += ScaleImages(*Picture, size_, style_, secondary_);
                        }
                        if (!C.images_.isEmpty())
                            layers_ += ScaleImages(C, size_, style_, secondary_);
                        if (!C.text_.isEmpty() && (C.y_ >= 0 || C.x_ != 50))
                        {
                            auto Layer = Paint({&C}, size_, style_, secondary_, pip_, dpr_);
                            if (!Layer.pixels_.isNull())
                                layers_.append(Layer);
                        }
                        else if (!C.text_.isEmpty())
                            Text.append(&C);
                    }
                    auto Layer = Paint(Text, size_, style_, secondary_, pip_, dpr_);
                    if (!Layer.pixels_.isNull())
                        layers_.append(Layer);
                }
                return layers_;
            }

          private:
            // Query a time without advancing the displayed interval. This also drives lookahead across empty gaps.
            QList<qsizetype> at(qint64 Position, qint64 &Next) const
            {
                const auto End = std::upper_bound(cues_.cbegin(), cues_.cend(), Position,
                                                  [](qint64 T, const Cue &C) { return T < C.start_; });
                Next = End == cues_.cend() ? MaxTimeMs : End->start_;
                QList<qsizetype> Active;
                auto It = End;
                while (It != cues_.cbegin() && Active.size() < 32)
                {
                    --It;
                    if (It->prefixEnd_ <= Position)
                        break;
                    if (It->end_ <= Position)
                        continue;
                    Next = qMin(Next, It->end_);
                    Active.prepend(It - cues_.cbegin());
                }
                return Active;
            }

            QList<SubtitleLayer> native(qint64 Position, const QList<qsizetype> &Active, qint64 Boundary)
            {
                if (!ass_)
                    ass_ = std::make_unique<AssPainter>(stream_);
                // Coalesce packets read ahead by the demuxer. The current graph can service older IDs
                // while the replacement graph loads the script and attached fonts.
                // The demuxer supplies about 2.1 s of cues. Leave room for both a slow
                // filter rebuild and rendering the first frame, while still batching packets.
                constexpr int LeadMs = 1800;
                const bool Outside = !header_.isEmpty() && qAbs(Position - preparedAt_) >= 110000;
                if (preparedSize_ != size_ || Outside || (dirtyAt_ != MaxTimeMs && dirtyAt_ <= Position + LeadMs))
                {
                    AssScript Script;
                    Script.size_ = size_;
                    Script.revision_ = revision_;
                    if (header_.isEmpty())
                        Script.source_ = source_;
                    else
                    {
                        // Bound graph construction on long-running streams, leaving ten seconds for replacement.
                        Script.from_ = Position - 120000;
                        Script.until_ = Position + 120000;
                        Script.source_ = header_;
                        Script.embedded_ = cues_;
                    }
                    ass_->Prepare(std::move(Script));
                    preparedAt_ = Position;
                    preparedSize_ = size_;
                    dirtyAt_ = MaxTimeMs;
                }

                if (dirtyAt_ != MaxTimeMs && (next_ < 0 || dirtyAt_ - LeadMs < next_))
                    next_ = dirtyAt_ - LeadMs;
                QList<AssFrame> Plan;
                auto Indices = Active;
                auto At = Position;
                bool AnimatedNow = false;
                // Fill the bounded cache far enough ahead to cover worker scheduling gaps.
                constexpr int Lookahead = 16;
                for (int Interval = 0; Interval < Lookahead && Plan.size() < Lookahead; ++Interval)
                {
                    if (!Indices.isEmpty())
                    {
                        AssFrame Key;
                        Key.size_ = size_;
                        Key.end_ = Boundary;
                        Key.seek_ = seek_;
                        for (auto Index : std::as_const(Indices))
                        {
                            const auto &C = cues_.at(Index);
                            Key.active_.append(C.id_);
                            Key.animated_ |= C.animated_;
                        }
                        std::sort(Key.active_.begin(), Key.active_.end());
                        if (!Interval)
                            AnimatedNow = Key.animated_;
                        for (int I = 0; I < (Key.animated_ ? 12 : 1) && Plan.size() < Lookahead; ++I)
                        {
                            Key.time_ = At + (I * 1000 + 30) / 60;
                            if (Key.time_ >= Boundary)
                                break;
                            Plan.append(Key);
                        }
                    }
                    if (Boundary >= MaxTimeMs)
                        break;
                    At = Boundary;
                    Indices = at(At, Boundary);
                }

                bool Pending = false;
                auto Image = ass_->Request(std::move(Plan), !Active.isEmpty(), Pending);
                if (Pending)
                    next_ = Position;
                else if (Image && AnimatedNow && (next_ < 0 || next_ > Position + 16))
                    next_ = Position + 16;
                if (Image)
                {
                    nativeSeen_ = true;
                    return *Image;
                }
                if (Active.isEmpty())
                    return {};
                // Only transient misses need the grace period. A rejected script has no
                // future native frame, even if the preceding script rendered successfully.
                if (Pending)
                {
                    if (nativeSeen_)
                        return {};
                    if (!grace_.isValid())
                        grace_.start();
                    if (grace_.elapsed() < 150)
                        return {};
                }
                ++fallbacks_;
                if (active_ != Active)
                {
                    active_ = Active;
                    lastIndex_ = Active.last();
                    QList<const Cue *> Text;
                    for (auto Index : Active)
                        Text.append(&cues_.at(Index));
                    auto Layer = Paint(Text, size_, style_, false, pip_, dpr_);
                    layers_.clear();
                    if (!Layer.pixels_.isNull())
                        layers_.append(std::move(Layer));
                }
                return layers_;
            }

            bool parseFile()
            {
                auto Data = Parse(bytes_, style_.encoding_, track_.language_);
                cues_ = std::move(Data.cues_);
                source_ = std::move(Data.source_);
                encoding_ = std::move(Data.encoding_);
                std::stable_sort(cues_.begin(), cues_.end(),
                                 [](const Cue &A, const Cue &B) { return A.start_ < B.start_; });
                preparedSize_ = {};
                if (!source_.isEmpty())
                {
                    if (!ass_ && style_.assNative_ && !secondary_)
                        ass_ = std::make_unique<AssPainter>(stream_);
                    for (auto &C : cues_)
                    {
                        C.id_ = ++revision_;
                        C.animated_ = Animated(C.ass_);
                    }
                }
                updateEnds(0);
                return !cues_.isEmpty();
            }
            void updateEnds(qsizetype Start)
            {
                auto Max = Start ? cues_.at(Start - 1).prefixEnd_ : 0;
                for (auto I = Start; I < cues_.size(); ++I)
                {
                    auto &C = cues_[I];
                    if (C.untilNext_)
                        C.end_ = I + 1 < cues_.size() ? cues_.at(I + 1).start_ : MaxTimeMs;
                    C.prefixEnd_ = Max = qMax(Max, C.end_);
                }
            }
            void invalidatePixels()
            {
                layers_.clear();
                active_.clear();
                lastIndex_ = -1;
            }
            void invalidate()
            {
                invalidatePixels();
                next_ = -1;
            }

            QList<Cue> cues_;
            QList<qsizetype> active_;
            QList<SubtitleLayer> layers_;
            SubtitleStream stream_;
            SubtitleTrack track_;
            SubtitleStyle style_;
            QSize size_;
            std::unique_ptr<Decoder> decoder_;
            std::unique_ptr<AssPainter> ass_;
            QByteArray bytes_;
            QString encoding_, source_, header_;
            const qint64 budget_;
            qint64 lastTime_ = 0, dirtyAt_ = MaxTimeMs, preparedAt_ = 0;
            QSize preparedSize_;
            QElapsedTimer grace_;
            int fallbacks_ = 0;
            qint64 next_ = -1, used_ = 0;
            qsizetype lastIndex_ = -1;
            quint64 revision_ = 0, seek_ = 0;
            double dpr_ = 1.;
            bool secondary_ = false, pip_ = false, nativeSeen_ = false;
        };
    } // namespace

    std::unique_ptr<ISubtitleRenderer> CreateSubtitleRenderer()
    {
        return std::make_unique<Renderer>();
    }
    subtitle::AssStats subtitle::PainterStats(const ISubtitleRenderer &R)
    {
        const auto *Impl = dynamic_cast<const Renderer *>(&R);
        return Impl ? Impl->Stats() : AssStats{};
    }

    std::unique_ptr<ISubtitleRenderer> subtitle::WithCacheBudget(qint64 Bytes)
    {
        return std::make_unique<Renderer>(qMax<qint64>(1, Bytes));
    }

    qint64 NextSubtitleChange(const ISubtitleRenderer &R)
    {
        const auto *Impl = dynamic_cast<const Renderer *>(&R);
        return Impl ? Impl->Next() : -1;
    }
    QString SubtitleEncoding(const ISubtitleRenderer &R)
    {
        const auto *Impl = dynamic_cast<const Renderer *>(&R);
        return Impl ? Impl->Encoding() : QString{};
    }
    QList<SubtitleTrack> DiscoverSubtitleFile(const QString &Path, int Id, const QString &Encoding)
    {
        return inspect(Path, Id, Encoding, QFileInfo(Path).completeBaseName().section('.', -1), Source::Manual);
    }

    QString SubtitleLanguageName(const QString &Language)
    {
        const auto Code = subtitle::Language(Language);
        auto Translate = [](const char *S) { return QCoreApplication::translate("VideoSubtitles", S); };
        if (Code == "ko")
            return Translate("한국어");
        if (Code == "en")
            return Translate("영어");
        if (Code == "ja")
            return Translate("일본어");
        if (Code == "zh")
            return Translate("중국어");
        if (Code.isEmpty() || QLocale::codeToLanguage(Code) == QLocale::AnyLanguage)
            return Language;
        return QLocale(Code).nativeLanguageName();
    }

    int SelectInitialSubtitle(const QList<SubtitleTrack> &Tracks, const QString &Languages)
    {
        int Best = -1;
        int Score = -1;
        QStringList Codes;
        for (const auto &Code : Languages.split(',', Qt::SkipEmptyParts))
        {
            auto Normal = subtitle::Language(Code);
            if (!Normal.isEmpty())
                Codes.append(Normal);
        }
        for (const auto &T : Tracks)
        {
            auto Code = subtitle::Language(T.language_);
            int Rank = int(Codes.indexOf(Code));
            if (Rank < 0 && (!Code.isEmpty() || (!T.forced_ && !T.default_)))
                continue;
            int Value = (Rank < 0 ? 0 : (int(Codes.size()) - Rank) * 4) + (T.forced_ ? 2 : 0) + (T.default_ ? 1 : 0);
            if (Value > Score)
            {
                Best = T.id_;
                Score = Value;
            }
        }
        return Best;
    }
} // namespace hc::video
