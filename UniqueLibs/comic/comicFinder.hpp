#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "comicFound.hpp"
#include "comicRidi.hpp"
#include "comicSession.hpp"
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QPixmap>
#include <QSet>
#include <array>

namespace hc::comic
{
    // The services with a key of the user. The program implements it over the online
    // module of the tags, the tests with answers of their own.
    class LookupPort
    {
    public:
        enum class Service { Kmas, Yes24 };
        // The text of the reply, or the reason it failed.
        using Handler = std::function<void(const QByteArray& Data, const QString& Error)>;
        virtual ~LookupPort() = default;
        // The build has it, and a key which was not refused.
        virtual bool Ready(Service Id) const = 0;
        virtual void Request(Service Id, const QString& Path, bool Image, QObject* Owner, Handler Done) = 0;
        virtual void Cancel(QObject* Owner) = 0;
    };

    // Looks up the work of the selected books and fills their values. One for a
    // session: a work is chosen once, its other volumes follow without a question.
    class ComicFinder final : public QObject
    {
        Q_OBJECT
    public:
        // Pick: the user chooses the work in the browser. Linked: the document names the
        // page of the book. Check: the site asks for a person.
        enum class State { Idle, Pick, Searching, Found, Nothing, NoKey, Failed, Linked, Check };
        ComicFinder(ComicSession* Session, LookupPort* Port);
        static ComicFinder* Of(const ComicSession& Session) { return Session.findChild<ComicFinder*>(Qt::FindDirectChildrenOnly); }
        // One without services when the session has none yet.
        static ComicFinder* Need(ComicSession& Session) { auto* Known = Of(Session); return Known ? Known : new ComicFinder(&Session, nullptr); }

        // Of the selected books. Several works at once cannot be looked up together.
        State Now() const;
        bool OneWork() const { return !id().isEmpty(); }
        WantedWork Wanted() const;
        QString Query() const;
        ComicSettings::Finder Where() const;
        QString Reason() const;
        QList<FoundWork> Works() const;
        // -1: nothing is chosen.
        int Chosen() const;
        const FoundWork* Work() const;
        // The best candidates are too close: the user has to choose before saving.
        bool Undecided() const;
        // The page the document names.
        QUrl LinkedPage() const;

        void SetWhere(ComicSettings::Finder Where);
        // Without a text the names decide.
        void Search(const QString& Text = {});
        // On opening: only when a key is there, the book has no document yet and nothing was looked up.
        // Partly: also for a work where some of the files have a document already.
        void SearchOnce(bool Partly = false);
        void Stop();
        // Fill: put the values into the inputs right away.
        void Choose(int Index, bool Fill = true);
        // Without: keys to leave out. Missing: the ones the settings leave out.
        void Fill(std::optional<QSet<Key>> Without = {});
        // What Fill can write for this book, in the order of the forms.
        QList<std::pair<Key, FoundValue>> Offers(const QString& Path) const;
        bool Wants(Key Id) const;
        // Read in the browser and accepted by the user.
        void Take(const QList<FoundBook>& Books);
        // The results the program read itself: they are ranked as the ones of a service.
        void Offer(const QList<FoundBook>& Books);
        // The site asks for a person.
        void SetCheck();
        void Fail(const QString& Reason);
        // The names of the selected books, for the window of the browser.
        QString FilesOf() const;
        // Look for another work although the document names one.
        void Unlink();
        void OpenBrowser(bool Direct);

        // The volume of the work which belongs to the file.
        std::optional<int> VolumeOf(const QString& Path) const;
        void Shift();
        // Selected files with a volume of the work.
        int Linked() const;

        // The picture of a candidate; empty until it was loaded.
        QPixmap Cover(const FoundWork& Work);
        // False: nothing was asked for, and Done is not called.
        bool LoadPicture(const QString& Url, QObject* Owner, std::function<void(const QByteArray&)> Done);
        // Covers on their way into the books.
        int Loading() const { return pictures_; }
        // Covers of the chosen work for this file: its own volume first.
        struct Picture { QString service_, title_, url_; };
        QList<Picture> Covers(const QString& Path) const;
    signals:
        void changed();
        void coverLoaded();
        // Direct: the first look at the results is done by the program.
        void browserRequested(const QString& Query, const QUrl& Page, bool Direct);
    private:
        enum Place { FromKmas, FromYes24, FromRidi };
        struct Look
        {
            State state_ = State::Idle;
            QString query_, reason_;
            std::optional<ComicSettings::Finder> where_;
            std::array<QList<FoundBook>, 3> books_;
            QList<FoundWork> works_;
            int chosen_ = -1, shift_ = 0, waiting_ = 0;
            bool unlinked_ = false, filled_ = false, shorter_ = false;
            QStringList failures_;
            std::uint64_t run_ = 0;
        };
        QList<const BookItem*> books() const;
        QString id() const;
        const Look* look() const;
        void start(const QString& Id, const QString& Text, bool Shorter);
        void answer(const QString& Id, std::uint64_t Run, Place From, const QByteArray& Data, const QString& Error);
        void rank(Look& Now, const WantedWork& Files, bool Keep);
        void details(const QString& Id);
        void follow();
        void fillBook(const BookItem& Item, const Look& Now, const QSet<Key>& Without);
        QSet<Key> unwanted() const;
        std::optional<int> number(const BookItem& Item, int Shift) const;
        ComicSession* session_;
        LookupPort* port_;
        QHash<QString, Look> looks_;
        QHash<QString, QPixmap> covers_;
        QSet<QString> loading_, seen_;
        std::uint64_t runs_ = 0;
        bool following_ = false;
        int pictures_ = 0;
    };
    // "[RIDI (100)] HyperCommander": the next lookup goes to this page.
    QString NoteOf(const QUrl& Page);
}
