#include "stdafx.h"
#include "comicFinder.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "comicCover.hpp"
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QPointer>
#include <QRegularExpression>
#include <QUrl>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcComicFinder, "hc.comic.finder")

namespace hc::comic
{
    namespace
    {
        QString Encoded(const QString& Text) { return QString::fromLatin1(QUrl::toPercentEncoding(Text)); }
        QString pageOf(const QString& Text)
        {
            const QUrl Url(Text);
            return Url.scheme() == "https" && (IsRidi(Url) || Url.host() == "yes24.com" || Url.host().endsWith(".yes24.com")) ? Text : QString{};
        }
        QString FailureText(const QString& Service, const QString& Code)
        {
            if (Code == "comic-online-key" || Code == "tag-online-reconnect") return QObject::tr("%1: 키를 받아들이지 않았습니다. 온라인 서비스 설정을 확인하세요.").arg(Service);
            if (Code == "comic-online-limit" || Code == "tag-online-limit") return QObject::tr("%1: 이용 한도에 닿았습니다. 나중에 다시 찾으세요.").arg(Service);
            return QObject::tr("%1: 응답을 받지 못했습니다.").arg(Service);
        }
    }

    QString NoteOf(const QUrl& Page)
    {
        static const QRegularExpression Number("(\\d{3,20})/?$");
        const auto Found = Number.match(Page.path());
        if (!Found.hasMatch()) return {};
        return QStringLiteral("[%1 (%2)] HyperCommander").arg(IsRidi(Page) ? QStringLiteral("RIDI") : QStringLiteral("YES24"), Found.captured(1));
    }

    ComicFinder::ComicFinder(ComicSession* Session, LookupPort* Port) : QObject(Session), session_(Session), port_(Port)
    {
        connect(Session, &ComicSession::changed, this, &ComicFinder::follow);
    }

    QList<const BookItem*> ComicFinder::books() const
    {
        QList<const BookItem*> Out;
        for (const auto* Book : session_->Items()) if (Book->Ready()) Out << Book;
        return Out;
    }
    WantedWork ComicFinder::Wanted() const
    {
        QList<BookName> Names;
        for (const auto* Book : books()) {
            auto Name = Book->name_;
            // The document knows better than the name.
            if (const auto Series = Book->base_.Value(Field::Series); !Series.isEmpty()) Name.title_ = Series;
            if (const auto Writer = Book->base_.Value(Field::Writer); !Writer.isEmpty()) Name.authors_ = SplitNames(Writer);
            if (Book->Webtoon()) Name.webtoon_ = true;
            Names << Name;
        }
        return WantedOf(Names);
    }
    QString ComicFinder::id() const
    {
        // Every book has to be the same work, whatever author one of the names lacks.
        QString Out, Author;
        for (const auto* Book : books()) {
            auto One = WantedOf({Book->name_});
            if (const auto Series = Book->base_.Value(Field::Series); !Series.isEmpty()) One.title_ = Series;
            const auto Title = ComparableTitle(One.title_) + '|' + EditionMarks(One.title_).join(',') + (One.chapters_ ? "|c" : "|v");
            const auto Name = One.authors_.isEmpty() ? QString{} : ComparableTitle(One.authors_.first());
            if (One.title_.isEmpty() || (!Out.isEmpty() && (Out != Title || (!Name.isEmpty() && !Author.isEmpty() && Name != Author)))) return {};
            Out = Title; if (Author.isEmpty()) Author = Name;
        }
        return Out.isEmpty() ? Out : Out + '|' + Author;
    }
    const ComicFinder::Look* ComicFinder::look() const
    {
        const auto Found = looks_.constFind(id());
        return Found == looks_.cend() ? nullptr : &*Found;
    }
    QUrl ComicFinder::LinkedPage() const
    {
        for (const auto* Book : books()) {
            const auto Known = pageOf(Book->base_.Value(Field::Web).section(' ', 0, 0));
            if (!Known.isEmpty()) return QUrl(Known);
        }
        return {};
    }
    ComicSettings::Finder ComicFinder::Where() const
    {
        const auto* Now = look();
        const auto Out = Now && Now->where_ ? *Now->where_ : session_->Settings().finder_;
        return Out == ComicSettings::Finder::Ridi && !session_->Settings().ridi_ ? ComicSettings::Finder::Services : Out;
    }
    ComicFinder::State ComicFinder::Now() const
    {
        if (!OneWork()) return State::Idle;
        const auto* Now = look();
        if (Now && Now->state_ != State::Idle) return Now->state_;
        if ((!Now || !Now->unlinked_) && !LinkedPage().isEmpty()) return State::Linked;
        if (Where() == ComicSettings::Finder::Ridi) return State::Pick;
        return port_ && (port_->Ready(LookupPort::Service::Kmas) || port_->Ready(LookupPort::Service::Yes24)) ? State::Idle : State::NoKey;
    }
    QString ComicFinder::Query() const { const auto* Now = look(); return Now && !Now->query_.isEmpty() ? Now->query_ : Wanted().Query(); }
    QString ComicFinder::Reason() const { const auto* Now = look(); return Now ? Now->reason_ : QString{}; }
    QList<FoundWork> ComicFinder::Works() const { const auto* Now = look(); return Now ? Now->works_ : QList<FoundWork>{}; }
    int ComicFinder::Chosen() const { const auto* Now = look(); return Now ? Now->chosen_ : -1; }
    const FoundWork* ComicFinder::Work() const { const auto* Now = look(); return Now && Now->chosen_ >= 0 && Now->chosen_ < Now->works_.size() ? &Now->works_[Now->chosen_] : nullptr; }
    bool ComicFinder::Undecided() const
    {
        const auto* Now = look();
        // One candidate, or a poor one, never stops the user.
        return Now && Now->state_ == State::Found && Now->chosen_ < 0 && Now->works_.size() > 1 && Now->works_[0].score_ >= session_->Settings().certain_;
    }

    void ComicFinder::SetWhere(ComicSettings::Finder Where)
    {
        const auto Id = id(); if (Id.isEmpty() || Where == this->Where()) return;
        Stop();
        auto& Now = looks_[Id]; Now.where_ = Where;
        if (Now.chosen_ < 0) Now.state_ = Where == ComicSettings::Finder::Ridi ? State::Pick : Now.works_.isEmpty() ? State::Idle : State::Found;
        emit changed();
    }
    void ComicFinder::Unlink() { if (const auto Id = id(); !Id.isEmpty()) { looks_[Id].unlinked_ = true; Search(); } }
    void ComicFinder::SetCheck() { if (const auto Id = id(); !Id.isEmpty()) { looks_[Id].state_ = State::Check; emit changed(); } }
    void ComicFinder::OpenBrowser(bool Direct)
    {
        const auto Page = LinkedPage(); const auto* Now = look();
        emit browserRequested(Query(), !Now || !Now->unlinked_ ? (IsRidi(Page) ? Page : QUrl{}) : QUrl{}, Direct);
    }

    void ComicFinder::Search(const QString& Text)
    {
        const auto Id = id(); if (Id.isEmpty()) return;
        const auto Words = Text.simplified().isEmpty() ? Wanted().Query() : Text.simplified();
        auto& Now = looks_[Id]; Now.query_ = Words; Now.unlinked_ = true;
        if (Where() == ComicSettings::Finder::Ridi) {
            const bool Direct = session_->Settings().ridiMode_ == ComicSettings::RidiMode::Direct;
            Now.state_ = Direct ? State::Searching : State::Pick; Now.run_ = ++runs_; Now.chosen_ = -1; Now.works_.clear(); Now.books_[FromRidi].clear(); emit changed();
            OpenBrowser(Direct); return;
        }
        start(Id, Words, false);
    }
    void ComicFinder::SearchOnce(bool Partly)
    {
        const auto Is = Now(); if (session_->Reading() || Where() != ComicSettings::Finder::Services || !(Is == State::Idle || (Partly && Is == State::Linked)) || look()) return;
        const auto Books = books(); const auto Known = std::ranges::count_if(Books, [](const BookItem* Book) { return Book->book_.HasInfo(); });
        if (Partly ? Known == Books.size() : Known > 0) return;
        for (const auto* Book : Books) if (Book->name_.generic_) return;
        if (const auto Id = id(); !Id.isEmpty()) start(Id, Wanted().Query(), false);
    }
    void ComicFinder::Stop()
    {
        const auto Found = looks_.find(id());
        if (Found == looks_.end() || Found->state_ != State::Searching) return;
        Found->run_ = ++runs_; Found->state_ = Found->works_.isEmpty() ? State::Idle : State::Found;
        if (port_) port_->Cancel(this);
        pictures_ = 0;
        emit changed();
    }
    void ComicFinder::start(const QString& Id, const QString& Text, bool Shorter)
    {
        auto& Now = looks_[Id]; const auto Files = Wanted();
        Now.query_ = Shorter ? Now.query_ : Text; Now.shorter_ = Shorter; Now.run_ = ++runs_; Now.waiting_ = 0; Now.reason_.clear(); Now.failures_.clear();
        Now.books_[FromKmas].clear(); Now.books_[FromYes24].clear(); Now.works_.clear(); Now.chosen_ = -1; Now.filled_ = false; Now.shift_ = 0;
        const auto Run = Now.run_;
        struct Ask { LookupPort::Service service_; Place place_; QString path_; };
        QList<Ask> Asks;
        // One service has a field for the title, the other one a line for all words.
        const auto Title = Text == Files.Query() ? Files.title_ : Text;
        if (port_ && port_->Ready(LookupPort::Service::Kmas)) Asks << Ask{LookupPort::Service::Kmas, FromKmas, QStringLiteral("/openapi/search/bookAndWebtoonList?title=%1&pageNo=0&viewItemCnt=100").arg(Encoded(Title))};
        if (port_ && port_->Ready(LookupPort::Service::Yes24)) Asks << Ask{LookupPort::Service::Yes24, FromYes24, QStringLiteral("/v1/goods/itemList?query=%1&category=BOOK&sort=RELATION&page=1&pageSize=100&detail=N").arg(Encoded(Text))};
        Now.state_ = Asks.isEmpty() ? State::NoKey : State::Searching; Now.waiting_ = int(Asks.size());
        emit changed();
        for (const auto& One : Asks) port_->Request(One.service_, One.path_, false, this, [this, Id, Run, From = One.place_](const QByteArray& Data, const QString& Error) { answer(Id, Run, From, Data, Error); });
    }
    void ComicFinder::answer(const QString& Id, std::uint64_t Run, Place From, const QByteArray& Data, const QString& Error)
    {
        const auto Found = looks_.find(Id);
        if (Found == looks_.end() || Found->run_ != Run) return;
        auto& Now = *Found; const auto Service = From == FromKmas ? tr("만화규장각") : QStringLiteral("YES24");
        auto Reply = Error.isEmpty() ? From == FromKmas ? ParseKmas(Data) : ParseYes24(Data) : ServiceReply{{}, 0, Error};
        if (!Reply.error_.isEmpty()) Now.failures_ << FailureText(Service, Reply.error_);
        Now.books_[From] = std::move(Reply.books_);
        if (--Now.waiting_ > 0) return;
        // Meanwhile the user can have gone to another file: the names of this work are gone then.
        const bool Here = id() == Id; const auto Files = Here ? Wanted() : WantedWork{};
        if (!Here) { looks_.remove(Id); return; }
        rank(Now, Files, false);
        // The author of the name can be the one who made the file.
        if (Now.works_.isEmpty() && !Now.shorter_ && Now.failures_.isEmpty() && Now.query_ == Files.Query() && Files.title_ != Now.query_) { start(Id, Files.title_, true); return; }
        Now.reason_ = Now.failures_.join('\n');
        Now.state_ = !Now.works_.isEmpty() ? State::Found : Now.failures_.isEmpty() ? State::Nothing : State::Failed;
        if (IsCertain(Now.works_, session_->Settings().certain_)) Choose(0); else emit changed();
    }
    void ComicFinder::rank(Look& Now, const WantedWork& Files, bool Keep)
    {
        auto Works = GroupWorks(Now.books_[FromKmas] + Now.books_[FromYes24] + Now.books_[FromRidi]);
        if (!Keep) { Now.works_ = RankWorks(std::move(Works), Files); return; }
        // The user took a work from the browser: it stays, however different its title is.
        for (auto& Work : Works) Compare(Work, Files);
        std::ranges::stable_sort(Works, [](const FoundWork& A, const FoundWork& B) {
            const bool Left = A.services_.contains(QStringLiteral("리디북스")), Right = B.services_.contains(QStringLiteral("리디북스"));
            return Left != Right ? Left : A.score_ > B.score_;
        });
        Now.works_ = Works.mid(0, 20);
    }
    void ComicFinder::Take(const QList<FoundBook>& Books)
    {
        const auto Id = id(); if (Id.isEmpty() || Books.isEmpty()) return;
        auto& Now = looks_[Id]; Now.books_[FromRidi] = Books; Now.unlinked_ = true; Now.run_ = ++runs_; Now.reason_.clear();
        rank(Now, Wanted(), true); Now.state_ = State::Found; Choose(0);
    }

    void ComicFinder::Offer(const QList<FoundBook>& Books)
    {
        const auto Id = id(); const auto Found = looks_.find(Id); if (Found == looks_.end() || Found->state_ != State::Searching) return;
        Found->books_[FromRidi] = Books; Found->reason_.clear(); rank(*Found, Wanted(), false); Found->state_ = Found->works_.isEmpty() ? State::Nothing : State::Found;
        if (IsCertain(Found->works_, session_->Settings().certain_)) Choose(0); else emit changed();
    }
    void ComicFinder::Fail(const QString& Reason)
    {
        const auto Found = looks_.find(id()); if (Found == looks_.end()) return;
        Found->reason_ = Reason; Found->state_ = State::Failed; emit changed();
    }
    QString ComicFinder::FilesOf() const { return FilesText(Wanted()); }

    void ComicFinder::Choose(int Index, bool Fill)
    {
        const auto Id = id(); const auto Found = looks_.find(Id);
        if (Found == looks_.end() || Index < 0 || Index >= Found->works_.size()) return;
        Found->chosen_ = Index; Found->shift_ = 0; Found->filled_ = false; Found->state_ = State::Found;
        if (Fill) this->Fill(); else emit changed();
        details(Id);
    }
    // YES24 tells the introduction and whether a book is a translation only one by one.
    void ComicFinder::details(const QString& Id)
    {
        const auto& Now = looks_[Id]; const auto* Chosen = Now.chosen_ >= 0 && Now.chosen_ < Now.works_.size() ? &Now.works_[Now.chosen_] : nullptr;
        if (!Chosen || !port_ || !port_->Ready(LookupPort::Service::Yes24)) return;
        const bool Every = session_->Settings().summary_; if (!Every && !Chosen->country_.isEmpty()) return;
        QStringList Books;
        for (const auto* Item : books()) {
            const auto Volume = number(*Item, Now.shift_); if (!Volume) continue;
            for (const auto& Book : Chosen->volumes_.value(*Volume)) if (Book.service_ == "YES24" && !Book.id_.isEmpty() && Book.summary_.isEmpty() && !Books.contains(Book.id_)) { Books << Book.id_; break; }
            if (!Every && !Books.isEmpty()) break;
        }
        for (const auto& Book : Books) port_->Request(LookupPort::Service::Yes24, QStringLiteral("/v1/goods/itemDetail?searchType=ItemId&query=%1&detail=Y").arg(Encoded(Book)), false, this, [this, Id, Run = Now.run_, Book](const QByteArray& Data, const QString& Error) {
            const auto Found = looks_.find(Id); if (Found == looks_.end() || Found->run_ != Run || !Error.isEmpty() || id() != Id) return;
            const auto Reply = ParseYes24(Data); if (Reply.books_.isEmpty()) return;
            auto& Now = *Found; const auto& More = Reply.books_.first(); const auto Name = Now.chosen_ >= 0 && Now.chosen_ < Now.works_.size() ? Now.works_[Now.chosen_].title_ : QString{};
            for (auto& Known : Now.books_[FromYes24]) if (Known.id_ == Book) { Known.summary_ = More.summary_; if (Known.country_.isEmpty()) Known.country_ = More.country_; }
            for (auto& Work : Now.works_) for (auto& List : Work.volumes_) for (auto& Known : List) if (Known.service_ == "YES24" && Known.id_ == Book) { Known.summary_ = More.summary_; if (Work.country_.isEmpty()) Work.country_ = More.country_; }
            if (Now.filled_) Fill(); else emit changed();
        });
    }

    std::optional<int> ComicFinder::number(const BookItem& Item, int Shift) const
    {
        const auto Name = WantedOf({Item.name_});
        if (!Name.volumes_.isEmpty()) return Name.volumes_.first() + Shift;
        bool Good = false; const int Own = Compose(Key::Volume, [&](Field Element) { return Item.base_.Value(Element); }, Item.Target(session_->Settings())).toInt(&Good);
        return Good ? std::optional(Own + Shift) : std::nullopt;
    }
    std::optional<int> ComicFinder::VolumeOf(const QString& Path) const
    {
        const auto* Now = look(); const auto* Item = session_->Item(Path);
        return Now && Item && Item->Ready() ? number(*Item, Now->shift_) : std::nullopt;
    }
    int ComicFinder::Linked() const
    {
        const auto* Chosen = Work(); if (!Chosen) return 0;
        return int(std::ranges::count_if(books(), [&](const BookItem* Item) { const auto Volume = VolumeOf(Item->path_); return Volume && Chosen->volumes_.contains(*Volume); }));
    }
    void ComicFinder::Shift()
    {
        const auto Found = looks_.find(id()); const auto* Chosen = Work(); if (Found == looks_.end() || !Chosen) return;
        const auto Numbers = Wanted().volumes_; if (Numbers.isEmpty()) return;
        // After the last volume the first file goes to volume 1 again.
        const int Last = std::max(Chosen->highest_, Chosen->count_.value_or(0));
        ++Found->shift_; if (Numbers.last() + Found->shift_ > std::max(Last, 1)) Found->shift_ = 1 - Numbers.first();
        if (Found->filled_) Fill(); else emit changed();
    }

    QList<std::pair<Key, FoundValue>> ComicFinder::Offers(const QString& Path) const
    {
        QList<std::pair<Key, FoundValue>> Out; const auto* Item = session_->Item(Path); const auto* Now = look(); const auto* Chosen = Work(); if (!Item || !Item->Ready() || !Now || !Chosen) return Out;
        const auto& Settings = session_->Settings(); const auto& Work = *Chosen; const auto Volume = number(*Item, Now->shift_);
        const auto Add = [&](Key Id, const FoundValue& Value) { if (!Value.text_.isEmpty()) Out << std::pair{Id, Value}; };
        // A file without a number is the work itself.
        const auto One = [&](Key Id) { const auto Own = Volume ? Work.ValueOf(*Volume, Id) : FoundValue{}; return Own.text_.isEmpty() && (!Volume || Id == Key::Summary || Id == Key::Rating) ? Work.values_.value(Id) : Own; };
        Add(Key::Series, Work.values_.value(Key::Series));
        if (Volume) Add(Key::Volume, {QString::number(*Volume), Now->shift_ ? tr("권 연결") : tr("파일 이름")});
        if (Work.count_ && !Work.chapters_ && Settings.count_ != ComicSettings::CountPolicy::Never && (Work.complete_ || Settings.count_ == ComicSettings::CountPolicy::Always)) Add(Key::Count, {QString::number(*Work.count_), Work.services_.last()});
        const auto Writer = Work.values_.value(Key::Writer), Penciller = Work.values_.value(Key::Penciller);
        if (!Writer.text_.isEmpty() && Writer.text_ == Penciller.text_) Add(Key::Creators, Writer); else { Add(Key::Writer, Writer); Add(Key::Penciller, Penciller); }
        for (const auto Id : {Key::Translator, Key::Publisher}) Add(Id, Work.values_.value(Id));
        Add(Key::Date, One(Key::Date));
        for (const auto Id : {Key::Genre, Key::Tags, Key::AgeRating}) Add(Id, Work.values_.value(Id));
        Add(Key::Gtin, One(Key::Gtin));
        if (const auto Address = Work.Address(Volume); !Address.isEmpty()) Add(Key::Web, {Address, IsRidi(QUrl(Address)) ? tr("리디북스") : QStringLiteral("YES24")});
        Add(Key::Summary, One(Key::Summary)); Add(Key::Rating, One(Key::Rating));
        return Out;
    }
    bool ComicFinder::Wants(Key Id) const { return !unwanted().contains(Id); }
    QSet<Key> ComicFinder::unwanted() const
    {
        QSet<Key> Out; const auto& Settings = session_->Settings();
        if (!Settings.summary_) Out << Key::Summary;
        if (!Settings.rating_) Out << Key::Rating;
        return Out;
    }
    void ComicFinder::fillBook(const BookItem& Item, const Look& Now, const QSet<Key>& Without)
    {
        const auto Path = Item.path_; const auto& Work = Now.works_[Now.chosen_];
        session_->ForgetFound(Path);
        QString Address;
        for (const auto& [Id, Value] : Offers(Path)) {
            if (Without.contains(Id) || (Id == Key::Volume && !Now.shift_)) continue;
            if (Id == Key::Web) Address = Value.text_;
            session_->Suggest(Path, Id, Value.text_, Origin::Service, Value.label_);
        }
        if (!Address.isEmpty()) session_->SuggestNote(Path, NoteOf(QUrl(Address)));
        session_->SetSource(Path, Work.country_, Work.webtoon_);
        if (session_->Settings().cover_ && !Item.cover_ && !Item.book_.HasInfo())
            if (const auto Found = Covers(Path); !Found.isEmpty()) if (++pictures_; !LoadPicture(Found.first().url_, this, [this, Path](const QByteArray& Bytes) { if (pictures_) --pictures_; if (auto Cover = MakeCover(Bytes)) if (const auto* Item = session_->Item(Path); Item && !Item->cover_) session_->SetCover(Path, std::move(Cover)); })) --pictures_;
    }
    void ComicFinder::Fill(std::optional<QSet<Key>> Without)
    {
        const auto Found = looks_.find(id()); if (Found == looks_.end() || !Work()) return;
        Found->filled_ = true; following_ = true;
        const auto Now = *Found; session_->Hold(true);
        for (const auto* Item : books()) { seen_.insert(Item->path_); fillBook(*Item, Now, Without.value_or(unwanted())); }
        session_->Hold(false); following_ = false; emit changed();
    }
    void ComicFinder::follow()
    {
        if (following_) return;
        // The next volumes of a work which was chosen before.
        if (const auto* Known = look(); Known && Known->filled_ && Work()) {
            following_ = true; const auto Now = *Known; session_->Hold(true);
            for (const auto* Item : books()) if (!seen_.contains(Item->path_)) { seen_.insert(Item->path_); fillBook(*Item, Now, unwanted()); }
            session_->Hold(false); following_ = false;
        }
        emit changed();
    }

    QList<ComicFinder::Picture> ComicFinder::Covers(const QString& Path) const
    {
        QList<Picture> Out; const auto* Chosen = Work(); if (!Chosen) return Out;
        const auto Add = [&](const FoundBook& Book) {
            // A page of the shop has pictures of its own the program does not load.
            const auto Host = QUrl(Book.cover_).host(); if (!Host.endsWith("yes24.com") && Host != "www.kmas.or.kr") return;
            if (std::ranges::none_of(Out, [&](const Picture& One) { return One.url_ == Book.cover_; })) Out << Picture{Book.service_, Book.title_, Book.cover_}; };
        if (const auto Volume = VolumeOf(Path)) for (const auto& Book : Chosen->volumes_.value(*Volume)) Add(Book);
        if (Out.isEmpty()) for (const auto& Books : Chosen->volumes_) for (const auto& Book : Books) if (Book.cover_ == Chosen->cover_) Add(Book);
        return Out;
    }
    bool ComicFinder::LoadPicture(const QString& Address, QObject* Owner, std::function<void(const QByteArray&)> Done)
    {
        const QUrl Url(Address); if (!port_ || Url.scheme() != "https") return false;
        const auto Service = Url.host().endsWith("yes24.com") ? LookupPort::Service::Yes24 : LookupPort::Service::Kmas;
        if (Service == LookupPort::Service::Kmas && Url.host() != "www.kmas.or.kr") return false;
        if (!port_->Ready(Service)) return false;
        port_->Request(Service, Address, true, Owner, [Done = std::move(Done)](const QByteArray& Data, const QString&) { Done(Data); }); return true;
    }
    QPixmap ComicFinder::Cover(const FoundWork& Work)
    {
        if (Work.cover_.isEmpty()) return {};
        const auto Known = covers_.constFind(Work.cover_); if (Known != covers_.cend()) return *Known;
        if (!loading_.contains(Work.cover_)) {
            loading_.insert(Work.cover_);
            LoadPicture(Work.cover_, this, [this, Name = Work.cover_](const QByteArray& Data) {
                QPixmap Picture; Picture.loadFromData(Data); covers_.insert(Name, Picture.isNull() ? Picture : Picture.scaled(QSize(128, 184), Qt::KeepAspectRatio, Qt::SmoothTransformation)); emit coverLoaded();
            });
        }
        return {};
    }
}
