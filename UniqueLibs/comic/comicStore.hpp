#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "comicInfo.hpp"
/// 공통 라이브러리
#include "commonLibs/plugins/archiveBackend.hpp"
#include "commonLibs/plugins/archiveVolumeNames.hpp"
#include "commonLibs/storage/storage.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QByteArrayView>
#include <QFileInfo>
#include <QStringList>
#include <functional>
#include <memory>

class QTemporaryDir;
namespace hc::storage { class IArchiveMutationSession; }

namespace hc::comic
{
    enum class BookKind { None, Zip, SevenZip, Rar, Folder };
    struct BookRevision
    {
        qint64 size_ = -1, modified_ = 0;
        bool operator==(const BookRevision&) const = default;
    };
    struct BookImage
    {
        QString name_;
        qint64 size_ = 0;
    };
    // What one archive or image folder holds. Read on a worker.
    struct Book
    {
        QString path_;
        BookKind kind_ = BookKind::None;
        BookRevision revision_;
        // In the reading order of HyperViewer.
        QList<BookImage> images_;
        // Files which are neither a page nor ComicInfo.xml.
        int others_ = 0;
        bool encrypted_ = false;
        // The entry in the root. Its case can differ from InfoFileName.
        QString infoEntry_;
        QByteArray infoBytes_;
        std::optional<ComicInfo> info_;
        ParseFailure failure_;
        // ComicInfo.xml in a sub folder: comic servers do not read it.
        QStringList nested_;
        // An XML file beside an archive which cannot be written.
        QString sidecar_;

        bool HasInfo() const { return !infoEntry_.isEmpty(); }
        bool Writable() const { return kind_ == BookKind::Zip || kind_ == BookKind::SevenZip || kind_ == BookKind::Folder; }
    };
    // By name only: no volumes of a split archive.
    inline bool MayHoldBook(const QString& Path)
    {
        static const QStringList Suffixes{"cbz", "cb7", "cbr", "zip", "zipx", "7z", "rar"};
        const QFileInfo Info(Path);
        return Suffixes.contains(Info.suffix().toLower()) && !plugins::IsArchiveVolumeName(Info.fileName());
    }
    // By content: a .cbz can hold RAR data.
    BookKind KindOf(const QString& Path);
    BookRevision RevisionOf(const QString& Path);
    std::shared_ptr<plugins::IArchiveBackend> MakeBookBackend();
    // "Book.cbr" -> "Book.xml", beside it.
    QString SidecarPath(const QString& Path);
    // "Book.cbr" -> "Book.cbz", beside it.
    QString ConvertedPath(const QString& Path);
    storage::Result<Book> ReadBook(const QString& Path, storage::OperationContext Context = {}, std::shared_ptr<plugins::IArchiveBackend> Backend = {});
    storage::Result<QByteArray> ReadBookEntry(const QString& Path, const QString& Entry, qint64 Limit, storage::OperationContext Context = {},
        std::shared_ptr<plugins::IArchiveBackend> Backend = {});
    // Several entries in one pass, in the order of the archive. At is the place in Entries.
    // Bytes come in parts; the last part of an entry has End.
    using EntryPart = std::function<void(qsizetype At, QByteArrayView Bytes, bool End)>;
    storage::Result<storage::Unit> StreamBookEntries(const QString& Path, const QStringList& Entries, const EntryPart& Part, storage::OperationContext Context = {},
        std::shared_ptr<plugins::IArchiveBackend> Backend = {});
    // The same with whole entries. One larger than Limit is left out.
    storage::Result<storage::Unit> VisitBookEntries(const QString& Path, const QStringList& Entries, qint64 Limit,
        const std::function<void(qsizetype At, const QByteArray& Bytes)>& Visit, storage::OperationContext Context = {}, std::shared_ptr<plugins::IArchiveBackend> Backend = {});

    struct BookCover
    {
        QByteArray bytes_;
        // "jpg", "png" or "webp".
        QString suffix_;
        int width_ = 0, height_ = 0;
    };
    // The first page of the book after the cover is added.
    QString CoverEntryName(const QList<BookImage>& Images, const QString& Suffix);
    // Page numbers and the page count move by one.
    void InsertCover(ComicInfo& Info, const BookCover& Cover);
    // The pages of an edited document without the cover InsertCover put there.
    QList<Page> WithoutCover(QList<Page> Pages);

    struct BookEdit
    {
        QString path_;
        BookRevision revision_;
        // The entry read from the book; empty when there was none.
        QString infoEntry_;
        QByteArray before_;
        // No value: take ComicInfo.xml out of the book.
        std::optional<QByteArray> after_;
        std::optional<BookCover> cover_;
        // Entries to take out as well: the cover of an undone save.
        QStringList remove_;
        // Pages of after_ without a size get it from their pictures while the book is prepared.
        bool fillPages_ = false;
        // Write beside the archive instead of into it.
        bool sidecar_ = false;
        // A RAR book: a new CBZ of this name gets its files and the document. The book itself stays.
        QString convertTo_;
        // Undo of such a book: the CBZ in path_ goes to the recycle bin.
        bool discard_ = false;
        bool keepTime_ = false;
    };
    struct BookChange
    {
        BookRevision revision_;
        // Entry names after the change.
        QString infoEntry_, coverEntry_;
        // The new CBZ of a RAR book.
        QString created_;
        // Files which could not be cleaned up. The book itself is saved.
        std::vector<storage::Error> cleanup_;
    };
    // One edit of one book. Prepare leaves the book as it is and can be cancelled.
    class BookWriter final
    {
    public:
        explicit BookWriter(BookEdit Edit, std::shared_ptr<plugins::IArchiveBackend> Backend = {});
        ~BookWriter();
        BookWriter(const BookWriter&) = delete;
        BookWriter& operator=(const BookWriter&) = delete;
        storage::Result<storage::Unit> Prepare(storage::OperationContext Context);
        const QString& CoverEntry() const { return cover_; }
        storage::Result<BookChange> Commit(storage::OperationContext Context);
        void Abort();
    private:
        storage::Result<storage::Unit> prepareArchive(storage::OperationContext Context);
        storage::Result<storage::Unit> prepareFiles();
        storage::Result<storage::Unit> prepareConversion(storage::OperationContext Context);
        BookEdit edit_;
        std::shared_ptr<plugins::IArchiveBackend> backend_;
        std::unique_ptr<QTemporaryDir> scratch_;
        std::unique_ptr<storage::IArchiveMutationSession> session_;
        QString cover_;
        // The finished CBZ before it has its name.
        QString made_;
        BookKind kind_ = BookKind::None;
        bool prepared_ = false;
    };
}
