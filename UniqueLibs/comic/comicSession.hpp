#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "comicFields.hpp"
#include "comicJob.hpp"
#include "comicName.hpp"
#include "comicSettings.hpp"
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QObject>
#include <QThreadPool>
#include <QTimer>
#include <stop_token>

namespace hc::comic
{
    // Where a value came from. The forms show it beside every input.
    enum class Origin { None, File, Name, Folder, Series, Setting, Smart, Service, User };
    struct Draft
    {
        QString value_;
        Origin origin_ = Origin::None;
        // The service, for example "YES24 · 1권".
        QString label_;
        bool operator==(const Draft&) const = default;
    };
    struct BookItem
    {
        enum class State { Reading, Ready, Failed };
        QString path_;
        State state_ = State::Reading;
        std::optional<storage::Error> error_;
        Book book_;
        BookName name_;
        bool strip_ = false;
        // The document of the file; empty when there is none.
        ComicInfo base_;
        QMap<Field, Draft> drafts_;
        // Texts which are not allowed yet.
        QMap<Key, QString> invalid_;
        std::optional<BookCover> cover_;
        // The pages the user chose; an empty list leaves them out of the document.
        std::optional<QList<Page>> pages_;
        // One for each picture once they were read.
        QList<QSize> pageSizes_;
        bool scanning_ = false, scanFailed_ = false;
        // The document as the user wrote it in the editor. Its values are in the drafts as well.
        std::optional<ComicInfo> document_;
        bool documentChanged_ = false;
        // Entries to take out: a ComicInfo.xml moved up from a sub folder.
        QStringList remove_;
        // The user made a change, not only the program.
        bool touched_ = false;
        // The damaged ComicInfo.xml is to be replaced.
        bool replace_ = false;
        std::optional<storage::Error> saveError_;
        // The CBZ the last save made from this RAR book.
        QString converted_;
        // Two letters, "KR". Known after a match, as is whether it is a web comic.
        QString country_;
        bool foundStrip_ = false, searched_ = false;
        std::uint64_t reading_ = 0;

        bool Ready() const { return state_ == State::Ready; }
        bool Damaged() const { return Ready() && !book_.failure_.code_.isEmpty() && !replace_; }
        bool Webtoon() const { return strip_ || name_.webtoon_ || foundStrip_; }
        QString Value(Field Element) const;
        NumberElement Target(const ComicSettings& Settings) const;
        QList<Field> Changed() const;
        bool PagesChanged() const { return pages_ && *pages_ != base_.Pages(); }
        // Values, pages and the cover.
        int ChangeCount() const;
        QString FileName() const;
    };
    struct FieldView
    {
        QString text_;
        bool mixed_ = false, changed_ = false, enabled_ = false, valid_ = true;
        // Shown in the accent colour: the user should check it.
        bool own_ = false;
        QString source_;
        // The value in the file when the text differs from it.
        QString before_;
    };

    class LookupPort;
    // What the program does for the forms. The main window implements it.
    class ComicHost
    {
    public:
        virtual ~ComicHost() = default;
        // Done runs on the thread of the forms, also after a failure.
        virtual storage::Result<std::string> Submit(operations::PreparedJob Job, const QString& Label, const QStringList& Paths,
            std::function<void(const operations::JobResult&)> Done, bool Background) = 0;
        virtual std::optional<operations::JobSnapshot> Snapshot(const std::string& Id) const = 0;
        virtual void Cancel(const std::string& Id) = 0;
        // The folder of the previous documents.
        virtual QString History() const = 0;
        // Password questions, server-side copies.
        virtual void Prepare(storage::OperationContext&) const {}
        virtual void Message(const QString&) {}
        // A text file in the editor of the program.
        virtual void OpenEditor(const QString&) {}
        // The services with a key of the user; null without them.
        virtual LookupPort* Lookup() { return nullptr; }
        // "Do not ask again": the choice goes into the settings.
        virtual void RememberRar(ComicSettings::RarPolicy) {}
        // The settings where the keys are entered.
        virtual void OpenServices() {}
        // The page for the information of comics.
        virtual void OpenSettings() {}
        // The keyboard goes to a form in the main window, not back to the list.
        virtual void KeepFocus() {}
    };

    // The books being edited and their unsaved changes. The popup and the two panel
    // places show the same session, so a change of place keeps every value.
    class ComicSession final : public QObject
    {
        Q_OBJECT
    public:
        explicit ComicSession(ComicHost* Host, ComicSettings Settings, QObject* Parent = nullptr);
        ~ComicSession() override;

        const ComicSettings& Settings() const { return settings_; }
        ComicHost* Host() const { return host_; }
        // Changes of books which are not selected any more are kept.
        void Select(const QStringList& Paths);
        const QStringList& Selected() const { return selected_; }
        const BookItem* Item(const QString& Path) const;
        // The one selected book; null for several.
        const BookItem* Single() const;
        QList<const BookItem*> Items() const;
        bool Reading() const;
        // The rules for the names changed: every selected book is read again. Typed values stay.
        void ReadAgain();
        void Reload(const QString& Path, bool AskPassword = false);

        FieldView View(Key Id) const;
        // For every selected book. "(권)" stands for the number of each book.
        void Edit(Key Id, const QString& Text);
        void EditOne(const QString& Path, Key Id, const QString& Text);
        FieldView ViewOne(const QString& Path, Key Id) const;
        // Back to the value of the file.
        void Keep(Key Id);
        // Fills an input unless the user or the file already did.
        void Suggest(const QString& Path, Key Id, const QString& Text, Origin From, const QString& Label = {});
        // What the last lookup filled in; the guesses from the name come back.
        void ForgetFound(const QString& Path);
        // The page the values came from, unless the document has a note already.
        void SuggestNote(const QString& Path, const QString& Text);
        // Decides the reading direction.
        void SetSource(const QString& Path, const QString& Country, bool Webtoon);
        void SetCover(const QString& Path, std::optional<BookCover> Cover);
        // A new document in place of the damaged one.
        void ReplaceDamaged(const QString& Path);
        void MoveNestedUp(const QString& Path);
        void Revert(const QStringList& Paths);
        // Many changes at once tell the forms one time, when the last hold ends.
        void Hold(bool On);
        // Forgets the reason a save failed.
        void Dismiss(const QStringList& Paths);

        // Whether a save writes the pages, and which ones. Numbers do not count a new cover.
        bool UsesPages(const QString& Path) const;
        QList<Page> Pages(const QString& Path) const;
        void UsePages(const QString& Path, bool Use);
        void SetPages(const QString& Path, QList<Page> Pages);
        // Types and sizes from the pictures again; bookmarks stay.
        void FillPages(const QString& Path);
        // Reads the picture sizes once.
        void ScanPages(const QString& Path);
        // The document a save writes, or the damaged one of the file.
        QByteArray Document(const QString& Path) const;
        // Takes the values of a document from an editor. False: it cannot be read.
        bool SetDocument(const QString& Path, const QByteArray& Bytes, ParseFailure* Failure = nullptr);

        bool Valid(const QStringList& Paths) const;
        // Values which the user entered or accepted.
        QStringList Touched() const;
        // Selected books with something to save.
        QStringList Pending() const;
        std::optional<BookEdit> EditOf(const QString& Path) const;

        // How RAR books are saved. Asked before the first one when the settings say so.
        ComicSettings::RarPolicy Rar() const { return rar_; }
        // Always: also for the next files, without a question.
        void SetRar(ComicSettings::RarPolicy Policy, bool Always = false);
        bool Converts(const BookItem& Item) const { return Item.book_.kind_ == BookKind::Rar && rar_ == ComicSettings::RarPolicy::Convert && Item.book_.sidecar_.isEmpty(); }
        // One of these is a RAR book, and nothing says how to save it.
        bool AsksRar(const QStringList& Paths) const;
        // The names say something else: the guesses are made from these words.
        void Rename(const QStringList& Paths, const QString& Title, const QStringList& Authors);
        // Other rules for the next values and saves.
        void Adjust(const ComicSettings& Settings);
        // A job for the books of several sessions saves these. Settle tells how it ended.
        void Lend(const QStringList& Paths, const std::string& Job);
        void Settle(const QStringList& Paths, const operations::JobResult& Result) { saveDone(Paths, Result); }

        bool Saving() const { return !job_.empty(); }
        const QStringList& Storing() const { return storing_; }
        bool Save(const QStringList& Paths, bool Background = true);
        void CancelSave();

    signals:
        // Values, selection or state of a book.
        void changed();
        void read(const QString& Path);
        // Done of 1000.
        void saveProgress(int Done);
        void scanProgress(const QString& Path, int Done);
        void saved(const QStringList& Done, const QStringList& Failed);

    private:
        BookItem* find(const QString& Path);
        void tell();
        FieldView view(const QStringList& Paths, Key Id) const;
        void edit(BookItem& Item, Key Id, const QString& Text, Origin From, const QString& Label);
        void put(BookItem& Item, Field Element, const QString& Value, Origin From, const QString& Label);
        void readDone(const QString& Path, std::uint64_t Generation, storage::Result<Book> Read, BookName Name, bool Strip);
        void guess(BookItem& Item);
        void direction(BookItem& Item);
        void title(BookItem& Item);
        // The changes of the user and the guesses are gone.
        static void forget(BookItem& Item);
        void scan(BookItem& Item, bool Ask);
        void saveDone(const QStringList& Paths, const operations::JobResult& Result);
        ComicHost* host_;
        ComicSettings settings_;
        ComicSettings::RarPolicy rar_;
        QHash<QString, std::shared_ptr<BookItem>> items_;
        QStringList selected_;
        QThreadPool* pool_;
        std::stop_source stop_;
        std::uint64_t generation_ = 0;
        std::string job_;
        QStringList storing_;
        QTimer progress_;
        int held_ = 0;
        bool untold_ = false;
    };

    // "다른 프로그램이 사용 중입니다. 원본은 바뀌지 않았습니다."
    QString ErrorLine(const storage::Error& Error);
    // "CBZ · 만화 188쪽 · ComicInfo 없음"
    QString Describe(const BookItem& Item);
    QString FormatName(const Book& Source);
}
