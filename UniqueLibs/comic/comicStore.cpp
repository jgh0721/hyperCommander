#include "stdafx.h"
#include "comicStore.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "HyperCommanderBuiltInPlugin/SevenZip/builtinSevenZip.hpp"
#include "UniqueLibs/storageProviders.hpp"
#include "UniqueLibs/wcxMutation.hpp"
#include "UniqueLibs/wcxStorage.hpp"
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
#include "commonLibs/document/documentFormatSupport.hpp"
#include "commonLibs/document/imageVolume.hpp"
#include "commonLibs/plugins/archiveVolumeNames.hpp"
#include "commonLibs/storage/materializedContent.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QStorageInfo>
#include <QTemporaryDir>
#include <QUuid>
#include <algorithm>
#include <array>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcComicStore, "hc.comic.store")

namespace hc::comic
{
    using namespace storage;
    namespace
    {
        constexpr qint64 MaxInfoBytes = 32 * 1024 * 1024;
        Error Fail(ErrorCategory Category, const char* Code, std::string Action = {})
        {
            return {Category, Code, {"comic"}, {}, false, std::move(Action)};
        }
        std::string Native(const QString& Path) { return QDir::toNativeSeparators(Path).toStdString(); }
        bool Ignored(const QString& Name)
        {
            return std::ranges::any_of(Name.split('/'), [](const QString& Part) {
                return Part.startsWith('.') || Part.compare("__MACOSX", Qt::CaseInsensitive) == 0;
            });
        }
        bool IsImage(const QString& Name)
        {
            const auto Suffix = Name.section('/', -1).section('.', 1).section('.', -1).toLower().toStdString();
            return std::ranges::find(document::ImageDocumentExtensions, std::string_view(Suffix)) != document::ImageDocumentExtensions.end() && !Ignored(Name);
        }
        bool IsInfo(const QString& Name) { return Name.section('/', -1).compare(QLatin1StringView(InfoFileName), Qt::CaseInsensitive) == 0; }
        void Sort(QList<BookImage>& Images)
        {
            document::PageOrder Order;
            for (const auto& Image : std::as_const(Images)) Order.Add(Image.name_);
            std::ranges::stable_sort(Images, [&](const BookImage& A, const BookImage& B) { return Order.Compare(A.name_, B.name_) < 0; });
        }
        void Interpret(Book& Out)
        {
            if (Out.infoEntry_.isEmpty()) return;
            Out.info_ = ComicInfo::Parse(Out.infoBytes_, &Out.failure_);
        }
        Result<QByteArray> ReadFile(const QString& Path, qint64 Limit)
        {
            QFile File(Path);
            if (!File.open(QIODevice::ReadOnly)) return Fail(ErrorCategory::Unavailable, "comic-info-read");
            if (File.size() > Limit) return Fail(ErrorCategory::BudgetExceeded, "comic-info-size");
            const auto Bytes = File.readAll();
            if (File.error() != QFileDevice::NoError) return Fail(ErrorCategory::Unavailable, "comic-info-read");
            return Bytes;
        }
        struct Listed { plugins::ArchiveHeader header_; std::uint32_t ordinal_ = 0; };
        Result<Unit> List(plugins::IArchiveBackend& Backend, const QString& Path, const OperationContext& Context, const std::function<void(Listed)>& Consume)
        {
            auto Listing = Backend.Enumerate(Native(Path), false, Context);
            if (!Listing.HasValue()) return Listing.Failure();
            for (std::uint32_t Ordinal = 0;;)
            {
                auto Page = Listing.Value()->Next(256, Context);
                if (!Page.HasValue()) return Page.Failure();
                if (Page.Value().entries_.empty() && !Page.Value().end_) return Fail(ErrorCategory::Internal, "comic-list-no-progress");
                for (auto& Entry : Page.Value().entries_) Consume({std::move(Entry), Ordinal++});
                if (Page.Value().end_) return Unit{};
            }
        }
        QString EntryName(const plugins::ArchiveHeader& Entry) { return QString::fromStdString(Entry.name_).replace('\\', '/'); }
        Result<QByteArray> Extract(plugins::IArchiveBackend& Backend, const QString& Path, const Listed& Entry, qint64 Limit, const OperationContext& Context)
        {
            if (Entry.header_.size_ > std::uint64_t(Limit)) return Fail(ErrorCategory::BudgetExceeded, "comic-info-size");
            auto Session = Backend.OpenReadSession(Native(Path), {Entry.ordinal_}, Context);
            if (!Session.HasValue()) return Session.Failure();
            QByteArray Out;
            for (;;)
            {
                auto Chunk = Session.Value()->Read(Entry.ordinal_, 256 * 1024, Context);
                if (!Chunk.HasValue()) return Chunk.Failure();
                const auto& Bytes = Chunk.Value().bytes_;
                if (Out.size() + qint64(Bytes.size()) > Limit) return Fail(ErrorCategory::BudgetExceeded, "comic-info-size");
                Out.append(reinterpret_cast<const char*>(Bytes.data()), qsizetype(Bytes.size()));
                if (Chunk.Value().eof_) return Out;
                if (Bytes.empty()) return Fail(ErrorCategory::Internal, "comic-read-no-progress");
            }
        }
        bool WriteAll(const QString& Path, const QByteArray& Bytes)
        {
            QSaveFile File(Path);
            return File.open(QIODevice::WriteOnly) && File.write(Bytes) == Bytes.size() && File.commit();
        }
        // The checksum a ZIP archive keeps of each file, before its last inversion.
        quint32 Crc(quint32 State, QByteArrayView Bytes)
        {
            static const auto Table = [] {
                std::array<quint32, 256> Out;
                for (quint32 I = 0; I < 256; ++I) { auto Value = I; for (int Bit = 0; Bit < 8; ++Bit) Value = Value & 1 ? 0xedb88320u ^ (Value >> 1) : Value >> 1; Out[I] = Value; }
                return Out;
            }();
            for (const auto Byte : Bytes) State = Table[(State ^ quint8(Byte)) & 0xff] ^ (State >> 8);
            return State;
        }
        // Stays inside the folder another program unpacks to.
        bool IsPlainName(const QString& Name)
        {
            return !Name.contains(':') && std::ranges::none_of(Name.split('/'), [](const QString& Part) { return Part.isEmpty() || Part == u"." || Part == u".."; });
        }
        void RestoreTime(const QString& Path, qint64 Modified)
        {
            QFile File(Path);
            if (File.open(QIODevice::ReadWrite | QIODevice::ExistingOnly))
                File.setFileTime(QDateTime::fromMSecsSinceEpoch(Modified), QFileDevice::FileModificationTime);
        }
    }

    bool MayHoldBook(const QString& Path)
    {
        static const QStringList Suffixes{"cbz", "cb7", "cbr", "zip", "zipx", "7z", "rar"};
        const QFileInfo Info(Path);
        return Suffixes.contains(Info.suffix().toLower()) && !plugins::IsArchiveVolumeName(Info.fileName());
    }
    BookKind KindOf(const QString& Path)
    {
        if (QFileInfo(Path).isDir()) return BookKind::Folder;
        QFile File(Path);
        if (!MayHoldBook(Path) || !File.open(QIODevice::ReadOnly)) return BookKind::None;
        const auto Head = File.read(8);
        if (Head.startsWith("PK\x03\x04") || Head.startsWith("PK\x05\x06")) return BookKind::Zip;
        if (Head.startsWith(QByteArray::fromHex("377abcaf271c"))) return BookKind::SevenZip;
        if (Head.startsWith(QByteArray::fromHex("526172211a07"))) return BookKind::Rar;
        return BookKind::None;
    }
    BookRevision RevisionOf(const QString& Path)
    {
        const QFileInfo Info(Path);
        if (!Info.exists()) return {};
        return {Info.isDir() ? 0 : Info.size(), Info.isDir() ? 0 : Info.lastModified().toMSecsSinceEpoch()};
    }
    std::shared_ptr<plugins::IArchiveBackend> MakeBookBackend() { return plugins::MakeApprovedWcxBackend(plugins::BuiltinSevenZipOptions()); }
    QString SidecarPath(const QString& Path)
    {
        const QFileInfo Info(Path);
        return QDir(Info.absolutePath()).filePath(Info.completeBaseName() + ".xml");
    }

    QString ConvertedPath(const QString& Path)
    {
        const QFileInfo Info(Path);
        return QDir(Info.absolutePath()).filePath(Info.completeBaseName() + ".cbz");
    }

    Result<Book> ReadBook(const QString& Path, OperationContext Context, std::shared_ptr<plugins::IArchiveBackend> Backend)
    {
        if (const auto Stop = Context.Check({"comic"})) return *Stop;
        Book Out; Out.path_ = QFileInfo(Path).absoluteFilePath(); Out.revision_ = RevisionOf(Out.path_);
        if (Out.revision_.size_ < 0) return Fail(ErrorCategory::NotFound, "comic-book-not-found");
        Out.kind_ = KindOf(Out.path_);
        if (Out.kind_ == BookKind::None) return Fail(ErrorCategory::Unsupported, "comic-book-format");
        if (Out.kind_ == BookKind::Folder)
        {
            const QDir Folder(Out.path_);
            for (const auto& Entry : Folder.entryInfoList(QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot))
            {
                if (const auto Stop = Context.Check({"comic"})) return *Stop;
                if (IsImage(Entry.fileName())) Out.images_.append({Entry.fileName(), Entry.size()});
                else if (IsInfo(Entry.fileName())) Out.infoEntry_ = Entry.fileName();
                else if (!Entry.isHidden()) ++Out.others_;
            }
            Sort(Out.images_);
            if (Out.HasInfo())
            {
                auto Bytes = ReadFile(Folder.filePath(Out.infoEntry_), MaxInfoBytes);
                if (!Bytes.HasValue()) return Bytes.Failure();
                Out.infoBytes_ = std::move(Bytes.Value()); Interpret(Out);
            }
            return Out;
        }
        if (!Backend) Backend = MakeBookBackend();
        std::optional<Listed> Info;
        const auto Read = List(*Backend, Out.path_, Context, [&](Listed Entry) {
            if (Entry.header_.directory_) return;
            const auto Name = EntryName(Entry.header_);
            Out.encrypted_ |= Entry.header_.encrypted_;
            if (IsImage(Name)) Out.images_.append({Name, qint64(Entry.header_.size_)});
            else if (IsInfo(Name) && !Name.contains('/'))
            {
                // Two spellings can exist side by side; the usual one is read.
                if (Info && Name != QLatin1StringView(InfoFileName)) return;
                Out.infoEntry_ = Name; Info = std::move(Entry);
            }
            else if (IsInfo(Name)) { if (!Ignored(Name)) Out.nested_ << Name; }
            else if (!Ignored(Name)) ++Out.others_;
        });
        if (!Read.HasValue()) return Read.Failure();
        Sort(Out.images_);
        if (Info)
        {
            auto Bytes = Extract(*Backend, Out.path_, *Info, MaxInfoBytes, Context);
            if (!Bytes.HasValue()) return Bytes.Failure();
            Out.infoBytes_ = std::move(Bytes.Value());
        }
        else if (Out.kind_ == BookKind::Rar && QFileInfo::exists(SidecarPath(Out.path_)))
        {
            // Another program can own an XML file of that name.
            auto Bytes = ReadFile(SidecarPath(Out.path_), MaxInfoBytes);
            if (Bytes.HasValue())
                if (auto Found = ComicInfo::Parse(Bytes.Value()))
                {
                    Out.sidecar_ = SidecarPath(Out.path_); Out.infoBytes_ = std::move(Bytes.Value()); Out.info_ = std::move(Found);
                }
        }
        if (RevisionOf(Out.path_) != Out.revision_) return Fail(ErrorCategory::StaleRevision, "comic-book-changed");
        Interpret(Out);
        return Out;
    }
    Result<QByteArray> ReadBookEntry(const QString& Path, const QString& Entry, qint64 Limit, OperationContext Context, std::shared_ptr<plugins::IArchiveBackend> Backend)
    {
        if (QFileInfo(Path).isDir()) return ReadFile(QDir(Path).filePath(Entry), Limit);
        if (!Backend) Backend = MakeBookBackend();
        std::optional<Listed> Found;
        const auto Read = List(*Backend, Path, Context, [&](Listed Value) { if (!Found && EntryName(Value.header_) == Entry) Found = std::move(Value); });
        if (!Read.HasValue()) return Read.Failure();
        if (!Found) return Fail(ErrorCategory::NotFound, "comic-entry-not-found");
        return Extract(*Backend, Path, *Found, Limit, Context);
    }

    Result<Unit> StreamBookEntries(const QString& Path, const QStringList& Entries, const EntryPart& Part, OperationContext Context, std::shared_ptr<plugins::IArchiveBackend> Backend)
    {
        constexpr std::size_t PartSize = 256 * 1024;
        if (Entries.isEmpty()) return Unit{};
        if (QFileInfo(Path).isDir())
        {
            const QDir Folder(Path);
            for (qsizetype At = 0; At < Entries.size(); ++At)
            {
                QFile File(Folder.filePath(Entries[At]));
                if (!File.open(QIODevice::ReadOnly)) return Fail(ErrorCategory::Unavailable, "comic-page-read");
                do {
                    if (const auto Stop = Context.Check({"comic"})) return *Stop;
                    const auto Bytes = File.read(PartSize);
                    if (File.error() != QFileDevice::NoError) return Fail(ErrorCategory::Unavailable, "comic-page-read");
                    Part(At, Bytes, File.atEnd());
                } while (!File.atEnd());
            }
            return Unit{};
        }
        if (!Backend) Backend = MakeBookBackend();
        QHash<QString, qsizetype> Wanted; for (qsizetype At = 0; At < Entries.size(); ++At) Wanted.insert(Entries[At], At);
        std::vector<std::uint32_t> Ordinals; std::vector<qsizetype> Places;
        const auto Read = List(*Backend, Path, Context, [&](Listed Value) {
            // The first of two entries with the same name, as in ReadBookEntry.
            if (const auto Found = Wanted.constFind(EntryName(Value.header_)); Found != Wanted.cend()) { Ordinals.push_back(Value.ordinal_); Places.push_back(*Found); Wanted.erase(Found); }
        });
        if (!Read.HasValue()) return Read.Failure();
        if (!Wanted.isEmpty()) return Fail(ErrorCategory::NotFound, "comic-entry-not-found");
        auto Session = Backend->OpenReadSession(Native(Path), Ordinals, Context);
        if (!Session.HasValue()) return Session.Failure();
        for (std::size_t I = 0; I < Ordinals.size(); ++I)
            for (;;)
            {
                auto Chunk = Session.Value()->Read(Ordinals[I], PartSize, Context);
                if (!Chunk.HasValue()) return Chunk.Failure();
                const auto& Bytes = Chunk.Value().bytes_;
                Part(Places[I], QByteArrayView(reinterpret_cast<const char*>(Bytes.data()), qsizetype(Bytes.size())), Chunk.Value().eof_);
                if (Chunk.Value().eof_) break;
                if (Bytes.empty()) return Fail(ErrorCategory::Internal, "comic-read-no-progress");
            }
        return Unit{};
    }
    Result<Unit> VisitBookEntries(const QString& Path, const QStringList& Entries, qint64 Limit, const std::function<void(qsizetype, const QByteArray&)>& Visit,
        OperationContext Context, std::shared_ptr<plugins::IArchiveBackend> Backend)
    {
        QByteArray Whole; bool Skipped = false;
        return StreamBookEntries(Path, Entries, [&](qsizetype At, QByteArrayView Bytes, bool End) {
            Skipped = Skipped || Whole.size() + Bytes.size() > Limit;
            if (Skipped) Whole.clear(); else Whole.append(Bytes);
            if (!End) return;
            if (!Skipped) Visit(At, Whole);
            Whole = {}; Skipped = false;
        }, std::move(Context), std::move(Backend));
    }

    QString CoverEntryName(const QList<BookImage>& Images, const QString& Suffix)
    {
        document::PageOrder Order; QStringList Names;
        for (const auto& Image : Images) { Order.Add(Image.name_); Names << Image.name_.toCaseFolded(); }
        const auto Taken = [&](const QString& Stem) {
            // The same stem with another extension would look like the same page.
            return std::ranges::any_of(Names, [&](const QString& Name) { return Name.section('/', -1).section('.', 0, -2) == Stem.section('/', -1); });
        };
        for (const auto* Prefix : {"000_cover", "!000_cover", "!!000_cover"})
            for (int Number = 1; Number < 100; ++Number)
            {
                const auto Stem = QString::fromLatin1(Prefix) + (Number > 1 ? QString::number(Number) : QString{});
                const auto Name = Stem + '.' + Suffix;
                if (Taken(Stem)) continue;
                if (Images.isEmpty() || Order.Compare(Name, Images.front().name_) < 0) return Name;
                break;
            }
        return {};
    }
    void InsertCover(ComicInfo& Info, const BookCover& Cover)
    {
        auto Pages = Info.Pages();
        if (!Pages.isEmpty())
        {
            for (auto& Value : Pages)
            {
                ++Value.image_;
                if (Value.type_ == "FrontCover") Value.type_ = "InnerCover";
            }
            Page First; First.type_ = "FrontCover"; First.imageSize_ = Cover.bytes_.size(); First.width_ = Cover.width_; First.height_ = Cover.height_;
            Pages.prepend(First); Info.SetPages(Pages);
        }
        if (const auto Count = Info.Integer(Field::PageCount)) Info.SetInteger(Field::PageCount, *Count + 1);
    }
    QList<Page> WithoutCover(QList<Page> Pages)
    {
        Pages.removeIf([](const Page& Value) { return Value.image_ == 0; });
        for (auto& Value : Pages) if (--Value.image_ == 0 && Value.type_ == "InnerCover") Value.type_ = "FrontCover";
        return Pages;
    }

    BookWriter::BookWriter(BookEdit Edit, std::shared_ptr<plugins::IArchiveBackend> Backend) : edit_(std::move(Edit)), backend_(std::move(Backend)) {}
    BookWriter::~BookWriter() { Abort(); }
    void BookWriter::Abort()
    {
        if (session_) for (const auto& Error : session_->Abort()) qCWarning(lcComicStore) << "abort" << Error.code_.c_str();
        session_.reset(); scratch_.reset(); prepared_ = false;
        if (!made_.isEmpty() && QFileInfo::exists(made_) && !QFile::remove(made_)) qCWarning(lcComicStore) << "left over" << made_;
        made_.clear();
    }
    Result<Unit> BookWriter::Prepare(OperationContext Context)
    {
        if (const auto Stop = Context.Check({"comic"})) return *Stop;
        const auto Now = RevisionOf(edit_.path_);
        if (Now.size_ < 0) return Fail(ErrorCategory::NotFound, "comic-book-not-found");
        if (Now != edit_.revision_) return Fail(ErrorCategory::StaleRevision, "comic-book-changed");
        kind_ = KindOf(edit_.path_);
        if (edit_.discard_) { prepared_ = true; return Unit{}; }
        const bool Files = kind_ == BookKind::Folder || edit_.sidecar_, Convert = !edit_.convertTo_.isEmpty();
        if (!Files && !Convert && kind_ == BookKind::Rar) return Fail(ErrorCategory::Unsupported, "comic-book-read-only-format");
        if (kind_ == BookKind::None) return Fail(ErrorCategory::Unsupported, "comic-book-format");
        if (edit_.sidecar_ && (edit_.cover_ || !edit_.remove_.isEmpty())) return Fail(ErrorCategory::InvalidRequest, "comic-sidecar-cover");
        const auto Done = Convert ? prepareConversion(Context) : Files ? prepareFiles() : prepareArchive(Context);
        if (!Done.HasValue()) { Abort(); return Done.Failure(); }
        prepared_ = true;
        return Unit{};
    }
    Result<Unit> BookWriter::prepareFiles()
    {
        // The current file is compared again: a folder has no revision of its own.
        const auto Path = edit_.sidecar_ ? SidecarPath(edit_.path_) : QDir(edit_.path_).filePath(edit_.infoEntry_.isEmpty() ? QString::fromLatin1(InfoFileName) : edit_.infoEntry_);
        if (QFileInfo::exists(Path))
        {
            // Another program can use a file of that name for something else.
            if (edit_.sidecar_ && edit_.before_.isEmpty()) return Fail(ErrorCategory::InvalidRequest, "comic-sidecar-occupied");
            const auto Current = ReadFile(Path, MaxInfoBytes);
            if (!Current.HasValue()) return Current.Failure();
            if (Current.Value() != edit_.before_) return Fail(ErrorCategory::StaleRevision, "comic-info-changed");
        }
        else if (!edit_.before_.isEmpty()) return Fail(ErrorCategory::StaleRevision, "comic-info-changed");
        if (edit_.cover_)
        {
            const auto Fresh = ReadBook(edit_.path_); if (!Fresh.HasValue()) return Fresh.Failure();
            cover_ = CoverEntryName(Fresh.Value().images_, edit_.cover_->suffix_);
            if (cover_.isEmpty()) return Fail(ErrorCategory::InvalidRequest, "comic-cover-name");
        }
        return Unit{};
    }
    Result<Unit> BookWriter::prepareConversion(OperationContext Context)
    {
        if (kind_ != BookKind::Rar || edit_.sidecar_ || !edit_.after_ || !edit_.remove_.isEmpty()) return Fail(ErrorCategory::InvalidRequest, "comic-convert-request");
        if (QFileInfo::exists(edit_.convertTo_)) return Fail(ErrorCategory::InvalidRequest, "comic-convert-occupied");
        if (!backend_) backend_ = MakeBookBackend();
        struct Member { QString name_; qint64 size_ = 0; quint32 crc_ = ~0u; qint64 time_ = 0; };
        QList<Member> Members; QList<BookImage> Images; QStringList Entries; QSet<QString> Names; qint64 Total = 0; bool Plain = true, Raw = false;
        const auto Read = List(*backend_, edit_.path_, Context, [&](Listed Entry) {
            const auto Name = EntryName(Entry.header_);
            // The new document takes the place of the one in the root.
            if (Entry.header_.directory_ || (IsInfo(Name) && !Name.contains('/'))) return;
            // Of two names which differ in their case a reader would show one page.
            if (!IsPlainName(Name) || Names.contains(Name.toCaseFolded())) { Plain = false; return; }
            Names.insert(Name.toCaseFolded()); Entries << Name; Total += qint64(Entry.header_.size_);
            Members.append({Name, qint64(Entry.header_.size_), ~0u, Entry.header_.hasModified_ ? Entry.header_.modifiedUtcMs_ : 0});
            if (IsImage(Name)) { Images.append({Name, qint64(Entry.header_.size_)}); Raw = Raw || Name.endsWith(".bmp", Qt::CaseInsensitive); }
        });
        if (!Read.HasValue()) return Read.Failure();
        if (!Plain) return Fail(ErrorCategory::Unsupported, "comic-convert-name");
        if (Images.isEmpty()) return Fail(ErrorCategory::Unsupported, "comic-book-format");
        if (edit_.cover_)
        {
            Sort(Images); cover_ = CoverEntryName(Images, edit_.cover_->suffix_);
            if (cover_.isEmpty()) return Fail(ErrorCategory::InvalidRequest, "comic-cover-name");
        }

        // The files are unpacked to the folder for temporary files, and the new archive is built in its own folder.
        scratch_ = std::make_unique<QTemporaryDir>();
        if (!scratch_->isValid()) return Fail(ErrorCategory::Unavailable, "comic-staging");
        const QDir Folder(QFileInfo(edit_.convertTo_).absolutePath());
        const QStorageInfo Unpack(scratch_->path()), Build(Folder.absolutePath());
        const auto Archive = Total + edit_.after_->size() + (edit_.cover_ ? edit_.cover_->bytes_.size() : 0);
        const bool Together = Unpack.rootPath().compare(Build.rootPath(), Qt::CaseInsensitive) == 0;
        for (const auto& [Volume, Needed] : {std::pair(&Build, Archive + (Together ? Total : 0)), std::pair(&Unpack, Total)})
            if (Volume->isValid() && Volume->bytesAvailable() >= 0 && Volume->bytesAvailable() < Needed)
                return Fail(ErrorCategory::Unavailable, "comic-disk-space", QString("%1/%2").arg(Needed).arg(Volume->bytesAvailable()).toStdString());

        const auto Publish = Context.reportProgress_;
        const auto Report = [&](double Part, OperationContext::Progress::Stage Stage) {
            if (!Publish) return;
            OperationContext::Progress Now; Now.stage_ = Stage; Now.workTotal_ = 1000; Now.workDone_ = std::uint64_t(qBound(0.0, Part, 1.0) * 1000); Publish(Now);
        };
        using Stage = OperationContext::Progress::Stage;
        QFile Out; bool Written = true; qint64 Done = 0, Told = 0;
        auto Quiet = Context; Quiet.reportProgress_ = {};
        const auto Streamed = StreamBookEntries(edit_.path_, Entries, [&](qsizetype At, QByteArrayView Bytes, bool End) {
            auto& One = Members[At];
            if (!Out.isOpen()) { Out.setFileName(scratch_->filePath(QString::number(At))); Written = Out.open(QIODevice::WriteOnly) && Written; }
            Written = Written && Out.write(Bytes.data(), Bytes.size()) == Bytes.size(); One.crc_ = Crc(One.crc_, Bytes); Done += Bytes.size();
            if (End) { if (One.time_ > 0) Out.setFileTime(QDateTime::fromMSecsSinceEpoch(One.time_), QFileDevice::FileModificationTime); Written = Out.flush() && Written; Out.close(); One.crc_ = ~One.crc_; }
            if (Done - Told > 4 * 1024 * 1024) { Told = Done; Report(.4 * double(Done) / double(qMax<qint64>(1, Total)), Stage::Original); }
        }, Quiet, backend_);
        if (!Streamed.HasValue()) return Streamed.Failure();
        const auto Info = scratch_->filePath("info"), Cover = scratch_->filePath("cover");
        if (!Written || !WriteAll(Info, *edit_.after_) || (edit_.cover_ && !WriteAll(Cover, edit_.cover_->bytes_))) return Fail(ErrorCategory::Unavailable, "comic-staging");

        plugins::ArchiveUpdate Create; QHash<QString, std::pair<quint64, quint32>> Expected;
        const auto Add = [&](const QString& Name, const QString& File, qint64 Size, quint32 Sum) { Create.add_.push_back(Name.toStdString()); Create.sourcePaths_.push_back(Native(File)); Expected.insert(Name, {quint64(Size), Sum}); };
        if (edit_.cover_) Add(cover_, Cover, edit_.cover_->bytes_.size(), ~Crc(~0u, edit_.cover_->bytes_));
        for (qsizetype At = 0; At < Members.size(); ++At) Add(Members[At].name_, scratch_->filePath(QString::number(At)), Members[At].size_, Members[At].crc_);
        Add(QString::fromLatin1(InfoFileName), Info, edit_.after_->size(), ~Crc(~0u, *edit_.after_));
        // The pages are compressed already.
        Create.inputDirectory_ = Native(scratch_->path()); Create.creation_ = plugins::ArchiveCreationOptions{Raw ? 5u : 0u, false};
        made_ = Folder.filePath(QStringLiteral(".hc-comic-%1.zip").arg(QUuid::createUuid().toString(QUuid::Id128).left(12))); Create.archive_ = Native(made_);
        auto Building = Context; Building.reportProgress_ = [&](const OperationContext::Progress& Now) { if (const auto All = Now.bytesTotal_.value_or(quint64(Archive))) Report(.4 + .5 * double(Now.bytesDone_) / double(All), Stage::Rewriting); };
        if (const auto Built = backend_->Update(Create, Building); !Built.HasValue()) return Built.Failure();

        // Every file has to be there with its size and its checksum before the archive gets its name.
        Report(.9, Stage::Verifying);
        const auto Checked = List(*backend_, made_, Context, [&](Listed Entry) {
            const auto Found = Expected.constFind(EntryName(Entry.header_));
            if (Found == Expected.cend() || Found->first != Entry.header_.size_ || Found->second != Entry.header_.crc_) { Plain = false; return; }
            Expected.erase(Found);
        });
        if (!Checked.HasValue()) return Checked.Failure();
        if (!Plain || !Expected.isEmpty()) return Fail(ErrorCategory::Internal, "comic-convert-check");
        Report(1, Stage::Saving);
        return Unit{};
    }
    Result<Unit> BookWriter::prepareArchive(OperationContext Context)
    {
        // The new archive is built beside the old one.
        const QStorageInfo Volume(QFileInfo(edit_.path_).absolutePath());
        const auto Needed = edit_.revision_.size_ + (edit_.after_ ? edit_.after_->size() : 0) + (edit_.cover_ ? edit_.cover_->bytes_.size() : 0);
        if (Volume.isValid() && Volume.bytesAvailable() >= 0 && Volume.bytesAvailable() < Needed)
            return Fail(ErrorCategory::Unavailable, "comic-disk-space", QString("%1/%2").arg(Needed).arg(Volume.bytesAvailable()).toStdString());
        if (!backend_) backend_ = MakeBookBackend();
        scratch_ = std::make_unique<QTemporaryDir>();
        if (!scratch_->isValid()) return Fail(ErrorCategory::Unavailable, "comic-staging");
        const Locator Root{LocatorKind::Archive, Native(edit_.path_), {{"wcx", "/"}}};
        auto Reader = MakeWcxReadProvider({}, Root, Native(scratch_->path()), backend_);
        auto Local = MakeNativeReadProvider(LocatorKind::Local);
        std::vector<ArchiveChange> Changes;
        const auto Remove = [&](const QString& Name) -> Result<Unit> {
            auto At = Root; At.nesting_.back().entry_ = "/" + Name.toStdString();
            auto Entry = Reader->Resolve(At, Context).get(); if (!Entry.HasValue()) return Entry.Failure();
            ArchiveChange Change; Change.kind_ = ArchiveChangeKind::Remove; Change.path_ = At.nesting_.back().entry_; Change.source_ = Entry.Value().id_;
            Changes.push_back(std::move(Change)); return Unit{};
        };
        const auto Put = [&](const QString& Name, const QByteArray& Bytes) -> Result<Unit> {
            const auto Path = scratch_->filePath("input-" + QString::number(Changes.size()));
            if (!WriteAll(Path, Bytes)) return Fail(ErrorCategory::Unavailable, "comic-staging");
            const auto Input = Local->Resolve({LocatorKind::Local, Native(Path)}, Context).get(); if (!Input.HasValue()) return Input.Failure();
            ArchiveChange Change; Change.path_ = "/" + Name.toStdString();
            Change.content_ = std::make_shared<ProviderContentSource>(Local, Input.Value());
            auto At = Root; At.nesting_.back().entry_ = Change.path_;
            if (const auto Entry = Reader->Resolve(At, Context).get(); Entry.HasValue()) Change.destination_ = {true, Entry.Value().id_.revision_};
            else if (Entry.Failure().category_ != ErrorCategory::NotFound) return Entry.Failure();
            Changes.push_back(std::move(Change)); return Unit{};
        };
        // A file named "comicinfo.xml" is replaced: servers look for the exact name.
        if (!edit_.infoEntry_.isEmpty() && (!edit_.after_ || edit_.infoEntry_ != QLatin1StringView(InfoFileName)))
            if (const auto Done = Remove(edit_.infoEntry_); !Done.HasValue()) return Done.Failure();
        for (const auto& Name : std::as_const(edit_.remove_)) if (const auto Done = Remove(Name); !Done.HasValue()) return Done.Failure();
        if (edit_.after_)
            if (const auto Done = Put(QString::fromLatin1(InfoFileName), *edit_.after_); !Done.HasValue()) return Done.Failure();
        if (edit_.cover_)
        {
            QList<BookImage> Images;
            const auto Read = List(*backend_, edit_.path_, Context, [&](Listed Entry) {
                if (const auto Name = EntryName(Entry.header_); !Entry.header_.directory_ && IsImage(Name)) Images.append({Name, qint64(Entry.header_.size_)});
            });
            if (!Read.HasValue()) return Read.Failure();
            Sort(Images); cover_ = CoverEntryName(Images, edit_.cover_->suffix_);
            if (cover_.isEmpty()) return Fail(ErrorCategory::InvalidRequest, "comic-cover-name");
            if (const auto Done = Put(cover_, edit_.cover_->bytes_); !Done.HasValue()) return Done.Failure();
        }
        if (Changes.empty()) return Fail(ErrorCategory::InvalidRequest, "comic-no-change");
        auto Session = BeginWcxMutation({}, Root, Reader, Native(scratch_->path()), {}, Context, {}, backend_);
        if (!Session.HasValue()) return Session.Failure();
        session_ = std::move(Session.Value());
        return session_->Prepare(std::move(Changes), Context);
    }
    Result<BookChange> BookWriter::Commit(OperationContext Context)
    {
        if (!prepared_) return Fail(ErrorCategory::InvalidRequest, "comic-not-prepared");
        prepared_ = false;
        BookChange Out;
        if (edit_.discard_)
        {
            if (!QFile::moveToTrash(edit_.path_)) return Fail(ErrorCategory::AccessDenied, "comic-trash");
            return Out;
        }
        if (!made_.isEmpty())
        {
            // Both can have changed while the archive was built.
            const bool Same = RevisionOf(edit_.path_) == edit_.revision_, Free = !QFileInfo::exists(edit_.convertTo_);
            if (!Same || !Free || !QFile::rename(made_, edit_.convertTo_))
            {
                Abort();
                return !Same ? Fail(ErrorCategory::StaleRevision, "comic-book-changed") : !Free ? Fail(ErrorCategory::InvalidRequest, "comic-convert-occupied") : Fail(ErrorCategory::AccessDenied, "comic-convert-write");
            }
            made_.clear(); scratch_.reset();
            if (edit_.keepTime_) RestoreTime(edit_.convertTo_, edit_.revision_.modified_);
            Out.revision_ = RevisionOf(edit_.convertTo_); Out.infoEntry_ = QString::fromLatin1(InfoFileName); Out.coverEntry_ = cover_; Out.created_ = edit_.convertTo_;
            return Out;
        }
        if (session_)
        {
            auto Receipt = session_->Commit(Context); session_.reset(); scratch_.reset();
            if (!Receipt.HasValue()) return Receipt.Failure();
            Out.cleanup_ = std::move(Receipt.Value().cleanupErrors_);
            if (edit_.keepTime_) RestoreTime(edit_.path_, edit_.revision_.modified_);
        }
        else
        {
            const QDir Folder(edit_.path_);
            const auto Path = edit_.sidecar_ ? SidecarPath(edit_.path_) : Folder.filePath(edit_.infoEntry_.isEmpty() ? QString::fromLatin1(InfoFileName) : edit_.infoEntry_);
            const auto Cover = cover_.isEmpty() ? QString{} : Folder.filePath(cover_);
            if (!Cover.isEmpty() && (QFileInfo::exists(Cover) || !WriteAll(Cover, edit_.cover_->bytes_))) return Fail(ErrorCategory::AccessDenied, "comic-cover-write");
            const bool Written = edit_.after_ ? WriteAll(Path, *edit_.after_) : !QFileInfo::exists(Path) || QFile::remove(Path);
            if (!Written) { if (!Cover.isEmpty()) QFile::remove(Cover); return Fail(ErrorCategory::AccessDenied, "comic-info-write"); }
            for (const auto& Name : std::as_const(edit_.remove_)) if (!QFile::remove(Folder.filePath(Name))) Out.cleanup_.push_back(Fail(ErrorCategory::AccessDenied, "comic-cover-remove"));
        }
        Out.revision_ = RevisionOf(edit_.path_);
        if (edit_.after_) Out.infoEntry_ = kind_ == BookKind::Folder && !edit_.infoEntry_.isEmpty() ? edit_.infoEntry_ : QString::fromLatin1(InfoFileName);
        Out.coverEntry_ = cover_;
        return Out;
    }
}
