#include "stdafx.h"
#include "comicSession.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "comicPages.hpp"
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDir>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QLocale>
#include <QPromise>
#include <QtConcurrent/QtConcurrentRun>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcComicSession, "hc.comic.session")

namespace hc::comic
{
    using namespace storage;

    namespace
    {
        QString OriginText(const Draft& Value)
        {
            switch (Value.origin_) {
            case Origin::File: return QObject::tr("기존 값");
            case Origin::Name: return QObject::tr("파일 이름");
            case Origin::Folder: return QObject::tr("폴더 이름");
            case Origin::Series: return QObject::tr("시리즈 + 권");
            case Origin::Setting: return QObject::tr("설정");
            case Origin::Smart: return Value.label_.isEmpty() ? QObject::tr("스마트") : Value.label_;
            case Origin::Service: return Value.label_;
            case Origin::User: return QObject::tr("직접 입력");
            default: return {};
            }
        }
        // Values of the program give way to a better source, the ones of the user do not.
        bool Replaceable(Origin From) { return From != Origin::User && From != Origin::File; }
        QString CleanPath(const QString& Path) { return QDir::cleanPath(QDir::fromNativeSeparators(Path)); }
        // Lives as long as the program, not as long as a form.
        QThreadPool* ReadPool()
        {
            static auto* Pool = [] { auto* New = new QThreadPool(qApp); New->setMaxThreadCount(2); New->setObjectName("hc.comic.read"); return New; }();
            return Pool;
        }
        struct ReadOutcome { Result<Book> book_ = Error{}; BookName name_; bool strip_ = false; };
    }

    QString BookItem::Value(Field Element) const
    {
        const auto Found = drafts_.constFind(Element);
        return Found == drafts_.cend() ? base_.Value(Element) : Found->value_;
    }
    NumberElement BookItem::Target(const ComicSettings& Settings) const
    {
        const auto Has = [this](Field Element) { const auto Text = Value(Element); return !Text.isEmpty() && !Text.startsWith('-'); };
        if (Has(Field::Volume)) return NumberElement::Volume;
        if (Has(Field::Number)) return NumberElement::Number;
        if (name_.unit_ == BookName::Unit::Chapter) return NumberElement::Number;
        return Settings.volume_ == ComicSettings::VolumeElement::Number ? NumberElement::Number : NumberElement::Volume;
    }
    QList<Field> BookItem::Changed() const { return drafts_.keys(); }
    int BookItem::ChangeCount() const
    {
        const int Out = int(drafts_.size()) + (PagesChanged() ? 1 : 0) + (cover_ ? 1 : 0);
        // A comment or an element without an input here.
        return Out || !documentChanged_ ? Out : 1;
    }
    QString BookItem::FileName() const { return QFileInfo(path_).fileName(); }

    ComicSession::ComicSession(ComicHost* Host, ComicSettings Settings, QObject* Parent) : QObject(Parent), host_(Host), settings_(std::move(Settings)), rar_(settings_.rar_)
    {
        // Two readers: a slow server answers both, and a hard disk is not split further.
        pool_ = ReadPool();
        progress_.setInterval(100);
        connect(&progress_, &QTimer::timeout, this, [this] {
            const auto Now = host_ && !job_.empty() ? host_->Snapshot(job_) : std::nullopt;
            if (!Now) return;
            const auto Total = Now->progress_.bytesTotal_.value_or(0);
            emit saveProgress(Total ? int(qMin<std::uint64_t>(1000, Now->progress_.bytesDone_ * 1000 / Total)) : 0);
        });
    }
    ComicSession::~ComicSession()
    {
        stop_.request_stop();
        // A share which does not answer must not hold the window. The reader ends on its own and its result has no receiver.
        pool_->clear();
    }

    BookItem* ComicSession::find(const QString& Path) { const auto Found = items_.constFind(CleanPath(Path)); return Found == items_.cend() ? nullptr : Found->get(); }
    const BookItem* ComicSession::Item(const QString& Path) const { return const_cast<ComicSession*>(this)->find(Path); }
    const BookItem* ComicSession::Single() const { return selected_.size() == 1 ? Item(selected_.front()) : nullptr; }
    QList<const BookItem*> ComicSession::Items() const
    {
        QList<const BookItem*> Out;
        for (const auto& Path : selected_) if (const auto* Found = Item(Path)) Out << Found;
        return Out;
    }
    bool ComicSession::Reading() const { return std::ranges::any_of(Items(), [](const auto* Item) { return Item->state_ == BookItem::State::Reading; }); }

    void ComicSession::Select(const QStringList& Paths)
    {
        QStringList Next;
        for (const auto& Path : Paths) if (const auto Clean = CleanPath(Path); !Next.contains(Clean)) Next << Clean;
        if (Next == selected_) return;
        selected_ = Next;
        for (auto At = items_.begin(); At != items_.end();)
            if (!selected_.contains(At.key()) && !(*At)->touched_ && !storing_.contains(At.key())) At = items_.erase(At); else ++At;
        for (const auto& Path : std::as_const(selected_)) {
            if (items_.contains(Path)) continue;
            auto Item = std::make_shared<BookItem>(); Item->path_ = Path;
            items_.insert(Path, std::move(Item));
            Reload(Path);
        }
        emit changed();
    }

    void ComicSession::ReadAgain() { if (!Saving()) for (const auto& Path : QStringList(selected_)) Reload(Path); }
    void ComicSession::Reload(const QString& Path, bool AskPassword)
    {
        auto* Item = find(Path);
        if (!Item) return;
        Item->state_ = BookItem::State::Reading; Item->error_.reset();
        const auto Generation = Item->reading_ = ++generation_;
        OperationContext Context; Context.stopToken_ = stop_.get_token();
        if (AskPassword && host_) host_->Prepare(Context);
        auto* Watch = new QFutureWatcher<std::shared_ptr<ReadOutcome>>(this);
        connect(Watch, &QFutureWatcherBase::finished, this, [this, Watch, Path = Item->path_, Generation] {
            Watch->deleteLater();
            if (Watch->future().resultCount() == 0) return;
            const auto Out = Watch->result();
            readDone(Path, Generation, std::move(Out->book_), std::move(Out->name_), Out->strip_);
        });
        Watch->setFuture(QtConcurrent::run(pool_, [Path = Item->path_, Context] {
            auto Out = std::make_shared<ReadOutcome>();
            const auto Backend = MakeBookBackend();
            Out->book_ = ReadBook(Path, Context, Backend);
            if (!Out->book_.HasValue()) return Out;
            Out->name_ = NameOfBook(Path, Out->book_.Value().kind_ == BookKind::Folder);
            // Solid archives would be unpacked up to the page; the name has to do there.
            const auto Kind = Out->book_.Value().kind_;
            if (Kind == BookKind::Zip || Kind == BookKind::Folder)
                if (const auto Strip = IsStrip(Out->book_.Value(), Context, Backend); Strip.HasValue()) Out->strip_ = Strip.Value();
            return Out;
        }));
        emit changed();
    }

    void ComicSession::readDone(const QString& Path, std::uint64_t Generation, Result<Book> Read, BookName Name, bool Strip)
    {
        auto* Item = find(Path);
        if (!Item || Item->reading_ != Generation) return;
        if (!Read.HasValue()) {
            Item->state_ = BookItem::State::Failed; Item->error_ = Read.Failure();
        } else {
            const auto Before = std::exchange(Item->book_, std::move(Read.Value()));
            Item->state_ = BookItem::State::Ready; Item->name_ = std::move(Name); Item->strip_ = Strip;
            if (!std::ranges::equal(Before.images_, Item->book_.images_, {}, &BookImage::name_, &BookImage::name_)) Item->pages_.reset();
            if (Before.revision_ != Item->book_.revision_ || Item->book_.kind_ == BookKind::Folder) { Item->pageSizes_.clear(); Item->scanFailed_ = false; }
            if (Before.infoBytes_ != Item->book_.infoBytes_) { Item->document_.reset(); Item->documentChanged_ = false; }
            Item->base_ = Item->book_.info_.value_or(ComicInfo{});
            Item->saveError_.reset();
            // The file can have changed meanwhile: its values win over the guesses.
            for (auto At = Item->drafts_.begin(); At != Item->drafts_.end();) {
                const auto Now = Item->base_.Value(At.key());
                if (At->value_ == Now || (!Now.isEmpty() && Replaceable(At->origin_) && At->origin_ != Origin::Service)) At = Item->drafts_.erase(At); else ++At;
            }
            guess(*Item);
        }
        emit read(Item->path_);
        emit changed();
    }

    void ComicSession::guess(BookItem& Item)
    {
        if (Item.book_.HasInfo() || !Item.book_.sidecar_.isEmpty()) return;
        const auto& Name = Item.name_;
        const auto Offer = [&](Key Id, const QString& Text, Origin From) {
            const auto Current = Compose(Id, [&](Field Element) { return Item.Value(Element); }, Item.Target(settings_));
            if (!Text.isEmpty() && Current.isEmpty()) edit(Item, Id, Text, From, {});
        };
        Offer(Key::Series, Name.title_, Name.titleFromFolder_ ? Origin::Folder : Origin::Name);
        QString Number;
        if (Name.unit_ == BookName::Unit::Chapter) Number = Name.number_;
        else if (Name.volume_) Number = QString::number(*Name.volume_);
        else Number = Name.number_;
        Offer(Key::Volume, Number, Origin::Name);
        Offer(Key::Creators, Name.authors_.join(QStringLiteral(", ")), Name.authorsFromFolder_ ? Origin::Folder : Origin::Name);
        Offer(Key::Publisher, Name.publisher_, Origin::Name);
        if (!Name.volumeTitle_.isEmpty()) Offer(Key::Title, Name.volumeTitle_, Origin::Name);
        Offer(Key::Language, settings_.language_, Origin::Setting);
        direction(Item);
    }
    void ComicSession::direction(BookItem& Item)
    {
        if (Item.book_.HasInfo() && !Item.base_.Value(Field::Manga).isEmpty()) return;
        if (const auto Found = Item.drafts_.constFind(Field::Manga); Found != Item.drafts_.cend() && !Replaceable(Found->origin_)) return;
        using Direction = ComicSettings::Direction;
        QString Value;
        switch (settings_.direction_) {
        case Direction::Smart: Value = Item.Webtoon() ? QString{} : Item.country_ == "KR" ? QStringLiteral("No") : QStringLiteral("YesAndRightToLeft"); break;
        case Direction::LeftToRight: Value = QStringLiteral("No"); break;
        case Direction::RightToLeft: Value = QStringLiteral("YesAndRightToLeft"); break;
        case Direction::None: break;
        }
        const bool Smart = settings_.direction_ == Direction::Smart;
        put(Item, Field::Manga, Value, Smart ? Origin::Smart : Origin::Setting, Smart && Item.searched_ && !Item.Webtoon() && Item.country_.isEmpty() ? tr("스마트 · 나라 확인 안 됨") : QString{});
    }

    void ComicSession::put(BookItem& Item, Field Element, const QString& Value, Origin From, const QString& Label)
    {
        // The document drops characters XML cannot hold; compare what it would store.
        if (Item.base_.Value(Element) == Value) Item.drafts_.remove(Element);
        else Item.drafts_.insert(Element, {Value, From, Label});
    }
    void ComicSession::edit(BookItem& Item, Key Id, const QString& Text, Origin From, const QString& Label)
    {
        const auto Values = Split(Id, Text, [&](Field Element) { return Item.Value(Element); }, Item.Target(settings_));
        if (!Values) {
            if (From == Origin::User) Item.invalid_.insert(Id, Text);
            return;
        }
        Item.invalid_.remove(Id);
        for (auto At = Values->cbegin(); At != Values->cend(); ++At)
            // Typing in one of two elements leaves the source of the other.
            if (Item.Value(At.key()) != At.value() || (Values->size() == 1 && From == Origin::User)) put(Item, At.key(), At.value(), From, Label);
        if (Id != Key::Title) title(Item);
    }
    void ComicSession::title(BookItem& Item)
    {
        // A new document gets "Series 1권" until a better name is known.
        if (!Item.base_.Value(Field::Title).isEmpty() || (!Item.replace_ && (Item.book_.HasInfo() || !Item.book_.sidecar_.isEmpty()))) return;
        if (const auto Found = Item.drafts_.constFind(Field::Title); Found != Item.drafts_.cend() && Found->origin_ != Origin::Series) return;
        const auto Series = Item.Value(Field::Series);
        const auto Target = Item.Target(settings_);
        const auto Number = Compose(Key::Volume, [&](Field Element) { return Item.Value(Element); }, Target);
        const bool Chapter = Item.name_.unit_ == BookName::Unit::Chapter;
        put(Item, Field::Title, Series.isEmpty() || Number.isEmpty() ? Series : (Chapter ? tr("%1 %2화") : tr("%1 %2권")).arg(Series, Number), Origin::Series, {});
    }
    void ComicSession::EditOne(const QString& Path, Key Id, const QString& Text)
    {
        auto* Item = find(Path);
        if (!Item || !Item->Ready() || Saving()) return;
        auto Own = Text;
        if (Id == Key::Title && Own.contains(QStringLiteral("(권)")))
            Own.replace(QStringLiteral("(권)"), Compose(Key::Volume, [&](Field Element) { return Item->Value(Element); }, Item->Target(settings_)));
        edit(*Item, Id, Own, Origin::User, {});
        Item->touched_ = true;
        emit changed();
    }
    void ComicSession::Edit(Key Id, const QString& Text)
    {
        {
            // One change for all books.
            const QSignalBlocker Guard(this);
            for (const auto& Path : std::as_const(selected_)) EditOne(Path, Id, Text);
        }
        emit changed();
    }
    void ComicSession::Keep(Key Id)
    {
        for (const auto& Path : std::as_const(selected_)) if (auto* Item = find(Path)) {
            Item->invalid_.remove(Id);
            for (const auto Element : ElementsOf(Id)) Item->drafts_.remove(Element);
        }
        emit changed();
    }
    void ComicSession::Suggest(const QString& Path, Key Id, const QString& Text, Origin From, const QString& Label)
    {
        auto* Item = find(Path);
        if (!Item || !Item->Ready() || Text.isEmpty() || Item->invalid_.contains(Id)) return;
        const bool Overwrite = settings_.existing_ == ComicSettings::Existing::Overwrite;
        const auto Values = Split(Id, Text, [&](Field Element) { return Item->Value(Element); }, Item->Target(settings_));
        if (!Values) return;
        for (auto At = Values->cbegin(); At != Values->cend(); ++At) {
            const auto Found = Item->drafts_.constFind(At.key());
            if (Found != Item->drafts_.cend() ? !Replaceable(Found->origin_) && !Found->value_.isEmpty()
                : !Item->base_.Value(At.key()).isEmpty() && !Overwrite) continue;
            put(*Item, At.key(), At.value(), From, Label);
        }
        if (Id != Key::Title) title(*Item);
        tell();
    }
    void ComicSession::Hold(bool On)
    {
        held_ += On ? 1 : -1;
        if (!held_ && std::exchange(untold_, false)) emit changed();
    }
    void ComicSession::tell() { if (held_) untold_ = true; else emit changed(); }
    void ComicSession::ForgetFound(const QString& Path)
    {
        auto* Item = find(Path); if (!Item || !Item->Ready()) return;
        const auto Before = Item->drafts_;
        Item->drafts_.removeIf([](const auto& One) { return One.value().origin_ == Origin::Service; });
        Item->country_.clear(); Item->foundStrip_ = Item->searched_ = false;
        guess(*Item); title(*Item);
        if (Item->drafts_ != Before) tell();
    }
    void ComicSession::SuggestNote(const QString& Path, const QString& Text)
    {
        auto* Item = find(Path); if (!Item || !Item->Ready() || Text.isEmpty() || !Item->Value(Field::Notes).isEmpty()) return;
        put(*Item, Field::Notes, Text, Origin::Service, {}); tell();
    }
    void ComicSession::SetSource(const QString& Path, const QString& Country, bool Webtoon)
    {
        auto* Item = find(Path); if (!Item || !Item->Ready() || (Item->searched_ && Item->country_ == Country && Item->foundStrip_ == Webtoon)) return;
        Item->country_ = Country; Item->foundStrip_ = Webtoon; Item->searched_ = true; direction(*Item); tell();
    }
    void ComicSession::SetCover(const QString& Path, std::optional<BookCover> Cover)
    {
        if (auto* Item = find(Path); Item && Item->Ready()) { Item->cover_ = std::move(Cover); Item->touched_ = true; emit changed(); }
    }
    void ComicSession::ReplaceDamaged(const QString& Path)
    {
        auto* Item = find(Path);
        if (!Item || !Item->Damaged()) return;
        Item->replace_ = true; Item->touched_ = true; Item->base_ = {}; Item->saveError_.reset();
        // The guesses were left out for a file with a document.
        auto Before = std::exchange(Item->book_.infoEntry_, QString{});
        guess(*Item);
        Item->book_.infoEntry_ = std::move(Before);
        emit changed();
    }
    void ComicSession::MoveNestedUp(const QString& Path)
    {
        auto* Item = find(Path);
        if (!Item || !Item->Ready() || Item->book_.HasInfo() || Item->book_.nested_.isEmpty()) return;
        const auto Entry = Item->book_.nested_.first();
        OperationContext Context; Context.stopToken_ = stop_.get_token();
        auto* Watch = new QFutureWatcher<std::optional<ComicInfo>>(this);
        connect(Watch, &QFutureWatcherBase::finished, this, [this, Watch, Path = Item->path_, Entry] {
            Watch->deleteLater();
            auto* Item = find(Path);
            if (!Item || !Item->Ready()) return;
            const auto Info = Watch->result();
            if (!Info) { Item->saveError_ = Error{ErrorCategory::Unsupported, "comic-info-xml", {"comic"}}; emit changed(); return; }
            // Unknown elements come along: the document itself moves up.
            Item->drafts_.clear();
            for (const auto Element : Info->Fields()) if (Element != Field::Pages) put(*Item, Element, Info->Value(Element), Origin::User, {});
            Item->remove_ = {Entry}; Item->touched_ = true;
            emit changed();
        });
        Watch->setFuture(QtConcurrent::run(pool_, [Path = Item->path_, Entry, Context]() -> std::optional<ComicInfo> {
            const auto Bytes = ReadBookEntry(Path, Entry, 4 << 20, Context);
            return Bytes.HasValue() ? ComicInfo::Parse(Bytes.Value()) : std::nullopt;
        }));
    }
    void ComicSession::Revert(const QStringList& Paths)
    {
        for (const auto& Path : Paths) if (auto* Item = find(Path)) {
            forget(*Item); Item->base_ = Item->book_.info_.value_or(ComicInfo{});
            if (Item->Ready()) guess(*Item);
        }
        emit changed();
    }
    void ComicSession::forget(BookItem& Item)
    {
        Item.drafts_.clear(); Item.invalid_.clear(); Item.cover_.reset(); Item.remove_.clear(); Item.pages_.reset(); Item.document_.reset();
        Item.country_.clear(); Item.foundStrip_ = Item.searched_ = false;
        Item.touched_ = Item.replace_ = Item.documentChanged_ = false; Item.saveError_.reset();
    }
    void ComicSession::Dismiss(const QStringList& Paths)
    {
        for (const auto& Path : Paths) if (auto* Item = find(Path)) Item->saveError_.reset();
        emit changed();
    }

    bool ComicSession::UsesPages(const QString& Path) const
    {
        const auto* Book = Item(Path);
        if (!Book || !Book->Ready()) return false;
        if (Book->pages_) return !Book->pages_->isEmpty();
        // Reading every picture of a RAR file for an XML file beside it takes too long.
        return !Book->base_.Pages().isEmpty() || (settings_.pages_ && (Book->book_.kind_ != BookKind::Rar || Converts(*Book)) && !Book->book_.images_.isEmpty());
    }
    QList<Page> ComicSession::Pages(const QString& Path) const
    {
        const auto* Book = Item(Path);
        if (!Book || !UsesPages(Path)) return {};
        if (Book->pages_) return *Book->pages_;
        if (!Book->base_.Pages().isEmpty()) return Book->base_.Pages();
        auto Out = BuildPages(Book->book_.images_);
        FillPageSizes(Out, Book->book_.images_, Book->pageSizes_);
        return Out;
    }
    void ComicSession::UsePages(const QString& Path, bool Use)
    {
        auto* Item = find(Path);
        if (!Item || !Item->Ready() || Saving() || UsesPages(Path) == Use) return;
        if (!Use) Item->pages_ = QList<Page>{};
        else {
            Item->pages_.reset();
            if (!UsesPages(Path)) { Item->pages_ = BuildPages(Item->book_.images_); FillPageSizes(*Item->pages_, Item->book_.images_, Item->pageSizes_); }
        }
        Item->touched_ = Item->touched_ || Item->PagesChanged();
        emit changed();
    }
    void ComicSession::SetPages(const QString& Path, QList<Page> Pages)
    {
        auto* Item = find(Path);
        if (!Item || !Item->Ready() || Saving()) return;
        Item->pages_ = std::move(Pages); Item->touched_ = true;
        if (!Item->pages_->isEmpty() && !Item->PagesChanged()) Item->pages_.reset();
        emit changed();
    }
    void ComicSession::FillPages(const QString& Path)
    {
        auto* Item = find(Path);
        if (!Item || !Item->Ready() || Saving()) return;
        auto Next = BuildPages(Item->book_.images_);
        for (const auto& Old : Pages(Path)) if (Old.image_ >= 0 && Old.image_ < Next.size()) {
            Next[Old.image_].bookmark_ = Old.bookmark_; Next[Old.image_].key_ = Old.key_; Next[Old.image_].other_ = Old.other_;
        }
        FillPageSizes(Next, Item->book_.images_, Item->pageSizes_);
        Item->scanFailed_ = false;
        SetPages(Path, Next);
        scan(*Item, true);
    }
    void ComicSession::ScanPages(const QString& Path) { if (auto* Item = find(Path)) scan(*Item, false); }
    void ComicSession::scan(BookItem& Item, bool Ask)
    {
        if (!Item.Ready() || Item.scanning_ || Item.scanFailed_ || !Item.pageSizes_.isEmpty() || Item.book_.images_.isEmpty()) return;
        // A look at the pages must not ask for a password.
        if (Item.book_.encrypted_ && !Ask) return;
        const auto Known = Pages(Item.path_);
        if (!Known.isEmpty() && std::ranges::all_of(Known, [](const Page& One) { return One.width_ > 0; })) return;
        Item.scanning_ = true;
        OperationContext Context; Context.stopToken_ = stop_.get_token();
        if (Ask && host_) host_->Prepare(Context);
        using Outcome = std::optional<QList<QSize>>;
        auto* Watch = new QFutureWatcher<Outcome>(this);
        connect(Watch, &QFutureWatcherBase::progressValueChanged, this, [this, Path = Item.path_](int Done) { emit scanProgress(Path, Done); });
        connect(Watch, &QFutureWatcherBase::finished, this, [this, Watch, Path = Item.path_, Revision = Item.book_.revision_] {
            Watch->deleteLater();
            auto* Item = find(Path);
            if (!Item) return;
            Item->scanning_ = false;
            const auto Sizes = Watch->future().resultCount() ? Watch->result() : Outcome{};
            if (Item->Ready() && Item->book_.revision_ == Revision) {
                if (!Sizes) Item->scanFailed_ = true;
                else if (Sizes->size() == Item->book_.images_.size()) {
                    Item->pageSizes_ = *Sizes;
                    if (Item->pages_) FillPageSizes(*Item->pages_, Item->book_.images_, Item->pageSizes_);
                }
            }
            emit changed();
        });
        Watch->setFuture(QtConcurrent::run(pool_, [Book = Item.book_, Context](QPromise<Outcome>& Promise) {
            Promise.setProgressRange(0, 1000);
            const auto Count = Book.images_.size();
            auto Read = ReadPageSizes(Book, Context, {}, [&](qsizetype Done) { Promise.setProgressValue(int(Done * 1000 / Count)); });
            if (!Read.HasValue()) qCInfo(lcComicSession) << "page sizes" << Read.Failure().code_.c_str();
            Promise.addResult(Read.HasValue() ? Outcome(std::move(Read.Value())) : Outcome{});
        }));
        emit changed();
    }
    QByteArray ComicSession::Document(const QString& Path) const
    {
        const auto* Book = Item(Path);
        if (!Book || !Book->Ready()) return {};
        const auto Edit = EditOf(Path);
        return Edit && Edit->after_ ? *Edit->after_ : Book->book_.infoBytes_;
    }
    bool ComicSession::SetDocument(const QString& Path, const QByteArray& Bytes, ParseFailure* Failure)
    {
        auto* Item = find(Path);
        if (!Item || !Item->Ready() || Saving()) return false;
        const auto Before = Item->Damaged() ? std::optional<ComicInfo>{} : ComicInfo::Parse(Document(Path));
        auto Info = ComicInfo::Parse(Bytes, Failure);
        if (!Info) return false;
        if (Before && Before->ToXml() == Info->ToXml()) { emit changed(); return true; }
        if (Item->Damaged()) { Item->replace_ = true; Item->base_ = {}; }
        for (int I = 0; I < int(Field::FieldCount); ++I) {
            const auto Element = Field(I);
            // The program counts the pages itself.
            if (Element == Field::Pages || Element == Field::PageCount) continue;
            if (Item->Value(Element) != Info->Value(Element)) put(*Item, Element, Info->Value(Element), Origin::User, {});
        }
        Item->invalid_.clear();
        const auto Shown = Pages(Path); const auto Next = Item->cover_ ? WithoutCover(Info->Pages()) : Info->Pages();
        if (Next != Shown) Item->pages_ = Next;
        Item->document_ = std::move(Info); Item->documentChanged_ = true; Item->touched_ = true; Item->saveError_.reset();
        emit changed();
        return true;
    }

    FieldView ComicSession::view(const QStringList& Paths, Key Id) const
    {
        FieldView Out; bool First = true; QStringList Sources;
        // "별빛 서점 (권)권" while the names of the books differ only by their numbers.
        std::optional<QString> Pattern; bool Patterned = Id == Key::Title && Paths.size() > 1;
        for (const auto& Path : Paths) {
            const auto* Book = Item(Path);
            if (!Book || !Book->Ready()) continue;
            const auto Target = Book->Target(settings_);
            const auto Bad = Book->invalid_.constFind(Id);
            const auto Text = Bad != Book->invalid_.cend() ? *Bad : Compose(Id, [&](Field Element) { return Book->Value(Element); }, Target);
            if (Bad != Book->invalid_.cend()) Out.valid_ = false;
            if (First) Out.text_ = Text; else if (Out.text_ != Text) Out.mixed_ = true;
            if (Patterned) {
                const auto Number = Compose(Key::Volume, [&](Field Element) { return Book->Value(Element); }, Target);
                const auto At = Number.isEmpty() ? -1 : Text.lastIndexOf(Number + QStringLiteral("권"));
                auto Named = Text; if (At >= 0) Named.replace(At, Number.size(), QStringLiteral("(권)"));
                Patterned = At >= 0 && (!Pattern || *Pattern == Named); Pattern = Named;
            }
            bool Changed = Bad != Book->invalid_.cend();
            for (const auto Element : ElementsOf(Id)) {
                const auto Found = Book->drafts_.constFind(Element);
                const Draft Now = Found != Book->drafts_.cend() ? *Found : Draft{Book->base_.Value(Element), Origin::File, {}};
                if (Found != Book->drafts_.cend()) Changed = true;
                if (Now.value_.isEmpty() && Now.origin_ != Origin::User) continue;
                auto Source = OriginText(Now);
                // "YES24 · 1권, YES24 · 2권, …" says no more than "YES24".
                static const QRegularExpression Volume(QStringLiteral(" · \\d+(?:\\.\\d+)?[권화]$")); if (Paths.size() > 1) Source.remove(Volume);
                if (!Source.isEmpty() && !Sources.contains(Source)) Sources << Source;
                Out.own_ |= Now.origin_ == Origin::User || Now.origin_ == Origin::Name || Now.origin_ == Origin::Folder;
            }
            Out.changed_ |= Changed;
            if (Changed && First) Out.before_ = Compose(Id, [&](Field Element) { return Book->base_.Value(Element); }, Target);
            First = false;
        }
        Out.enabled_ = !First && !Saving();
        // One number or one ISBN for several books is never right; the table of the volumes has them.
        if (Paths.size() > 1 && (Id == Key::Volume || Id == Key::Gtin)) Out.enabled_ = false;
        if (Out.mixed_ && Patterned && Pattern) { Out.text_ = *Pattern; Out.mixed_ = false; Out.before_.clear(); }
        if (Out.mixed_) { Out.text_.clear(); Out.before_.clear(); }
        Out.source_ = Sources.join(QStringLiteral(", "));
        return Out;
    }
    FieldView ComicSession::View(Key Id) const { return view(selected_, Id); }
    FieldView ComicSession::ViewOne(const QString& Path, Key Id) const { return view({Path}, Id); }

    bool ComicSession::Valid(const QStringList& Paths) const
    {
        return std::ranges::all_of(Paths, [this](const auto& Path) { const auto* Book = Item(Path); return !Book || Book->invalid_.isEmpty(); });
    }
    QStringList ComicSession::Touched() const
    {
        QStringList Out;
        for (const auto& Item : items_) if (Item->touched_ && (Item->ChangeCount() || !Item->invalid_.isEmpty() || Item->replace_)) Out << Item->path_;
        Out.sort();
        return Out;
    }
    QStringList ComicSession::Pending() const
    {
        QStringList Out;
        for (const auto* Item : Items()) if (Item->Ready() && !Item->Damaged() && (Item->converted_.isEmpty() || Item->touched_) && (Item->ChangeCount() || Item->replace_)) Out << Item->path_;
        return Out;
    }
    void ComicSession::Rename(const QStringList& Paths, const QString& Title, const QStringList& Authors)
    {
        for (const auto& Path : Paths) if (auto* Item = find(Path); Item && Item->Ready()) {
            Item->name_.title_ = Title; Item->name_.authors_ = Authors; Item->name_.generic_ = Item->name_.titleFromFolder_ = Item->name_.authorsFromFolder_ = false;
            if (!Item->touched_) { forget(*Item); guess(*Item); }
        }
        tell();
    }
    void ComicSession::Adjust(const ComicSettings& Settings) { settings_ = Settings; rar_ = Settings.rar_; tell(); }
    void ComicSession::Lend(const QStringList& Paths, const std::string& Job)
    {
        for (const auto& Path : Paths) if (auto* Item = find(Path)) Item->saveError_.reset();
        job_ = Job; storing_ = Paths; tell();
    }
    void ComicSession::SetRar(ComicSettings::RarPolicy Policy, bool Always)
    {
        if (Always) { settings_.rar_ = Policy; if (host_) host_->RememberRar(Policy); }
        if (std::exchange(rar_, Policy) != Policy) tell();
    }
    bool ComicSession::AsksRar(const QStringList& Paths) const
    {
        return rar_ == ComicSettings::RarPolicy::Ask && std::ranges::any_of(Paths, [this](const QString& Path) { const auto* Book = Item(Path); return Book && Book->book_.kind_ == BookKind::Rar && Book->book_.sidecar_.isEmpty(); });
    }
    std::optional<BookEdit> ComicSession::EditOf(const QString& Path) const
    {
        const auto* Book = Item(Path);
        if (!Book || !Book->Ready() || Book->Damaged()) return std::nullopt;
        auto Info = Book->document_.value_or(Book->base_);
        for (int I = 0; I < int(Field::FieldCount); ++I) if (const auto Element = Field(I); Element != Field::Pages && Info.Value(Element) != Book->Value(Element)) Info.Set(Element, Book->Value(Element));
        const auto Listed = Pages(Path); if (Info.Pages() != Listed) Info.SetPages(Listed);
        if (const int Pages = int(Book->book_.images_.size())) Info.SetInteger(Field::PageCount, Pages);
        if (Book->cover_) InsertCover(Info, *Book->cover_);
        BookEdit Out;
        // Pages the file already had stay as they are.
        Out.fillPages_ = (Book->pages_ || Book->base_.Pages().isEmpty()) && Book->pageSizes_.isEmpty() && (Book->book_.kind_ != BookKind::Rar || Converts(*Book))
            && std::ranges::any_of(Listed, [](const Page& One) { return One.width_ <= 0; });
        Out.path_ = Book->path_; Out.revision_ = Book->book_.revision_; Out.infoEntry_ = Book->book_.infoEntry_; Out.before_ = Book->book_.infoBytes_;
        Out.after_ = Info.ToXml(); Out.cover_ = Book->cover_; Out.remove_ = Book->remove_;
        if (Converts(*Book)) Out.convertTo_ = ConvertedPath(Path);
        Out.sidecar_ = Book->book_.kind_ == BookKind::Rar && Out.convertTo_.isEmpty(); Out.keepTime_ = settings_.keepTime_;
        return Out;
    }

    bool ComicSession::Save(const QStringList& Paths, bool Background)
    {
        if (!host_ || Saving() || !Valid(Paths)) return false;
        SaveRequest Request; Request.history_ = host_->History(); Request.keepDays_ = settings_.keepDays_;
        QStringList Names;
        for (const auto& Path : Paths) if (auto Edit = EditOf(Path)) { Names << Edit->path_; Request.edits_.append(std::move(*Edit)); }
        if (Request.edits_.isEmpty()) return false;
        OperationContext Context; host_->Prepare(Context);
        auto Fail = [&](const Error& Reason) {
            for (const auto& Path : Names) if (auto* Item = find(Path)) Item->saveError_ = Reason;
            emit changed(); emit saved({}, Names); return false;
        };
        auto Job = PrepareComicSave(std::move(Request), std::move(Context));
        if (!Job.HasValue()) return Fail(Job.Failure());
        for (const auto& Path : Names) if (auto* Item = find(Path)) Item->saveError_.reset();
        const auto Label = Names.size() == 1 ? tr("만화 정보 저장 · %1").arg(QFileInfo(Names.front()).fileName()) : tr("만화 정보 저장 · %1개").arg(Names.size());
        const auto Handle = host_->Submit(std::move(Job.Value()), Label, Names,
            [Guard = QPointer<ComicSession>(this), Names](const operations::JobResult& Result) { if (Guard) Guard->saveDone(Names, Result); }, Background);
        if (!Handle.HasValue()) return Fail(Handle.Failure());
        job_ = Handle.Value(); storing_ = Names; progress_.start();
        emit saveProgress(0); emit changed();
        return true;
    }
    void ComicSession::CancelSave() { if (host_ && Saving()) host_->Cancel(job_); }

    void ComicSession::saveDone(const QStringList& Paths, const operations::JobResult& Result)
    {
        job_.clear(); storing_.clear(); progress_.stop();
        QHash<QString, const operations::ItemOutcome*> Outcomes;
        for (const auto& Outcome : Result.items_) Outcomes.insert(CleanPath(QString::fromStdString(Outcome.item_)), &Outcome);
        QStringList Done, Failed;
        for (const auto& Path : Paths) {
            auto* Item = find(Path);
            if (!Item) continue;
            const auto* Outcome = Outcomes.value(Item->path_);
            if (Outcome && Outcome->status_ == operations::ItemOutcome::Status::Completed) {
                Done << Item->path_;
                const auto Made = Converts(*Item) ? ConvertedPath(Item->path_) : QString{};
                forget(*Item); Item->converted_ = Made;
                if (!Made.isEmpty() && host_) host_->Message(tr("%1을(를) 만들었습니다. 원본은 그대로 있습니다.").arg(QFileInfo(Made).fileName()));
                Reload(Item->path_);
                continue;
            }
            Failed << Item->path_;
            // Without an outcome the job stopped before this book.
            Item->saveError_ = Outcome && Outcome->error_ ? *Outcome->error_ : Result.snapshot_.error_.value_or(Error{ErrorCategory::Cancelled, "cancelled", {"comic"}});
        }
        emit saved(Done, Failed);
        emit changed();
    }

    QString FormatName(const Book& Source)
    {
        if (Source.kind_ == BookKind::Folder) return QObject::tr("이미지 폴더");
        return QFileInfo(Source.path_).suffix().toUpper();
    }
    QString Describe(const BookItem& Item)
    {
        if (Item.state_ == BookItem::State::Reading) return QObject::tr("읽는 중…");
        if (!Item.Ready()) return Item.error_ ? ErrorLine(*Item.error_) : QString{};
        const auto& Source = Item.book_; const auto Count = QLocale().toString(Source.images_.size());
        const auto Pages = Item.Webtoon() ? QObject::tr("웹툰 이미지 %1장").arg(Count) : QObject::tr("만화 %1쪽").arg(Count);
        const auto Info = Source.HasInfo() ? QObject::tr("ComicInfo 있음") : !Source.sidecar_.isEmpty() ? QObject::tr("옆에 XML 파일 있음") : QObject::tr("ComicInfo 없음");
        return FormatName(Source) + QStringLiteral(" · ") + Pages + QStringLiteral(" · ") + Info;
    }
    QString ErrorLine(const Error& Error)
    {
        const QString Code = QString::fromStdString(Error.code_);
        if (Code == "win32:32" || Code == "win32:33") return QObject::tr("다른 프로그램이 사용 중입니다. 원본은 바뀌지 않았습니다.");
        if (Code == "comic-book-changed" || Code == "comic-info-changed") return QObject::tr("원본이 바뀌어 저장하지 않았습니다.");
        if (Code == "comic-disk-space") {
            const auto Sizes = QString::fromStdString(Error.userAction_).split('/');
            const auto Size = [](const QString& Text) { return QLocale().formattedDataSize(Text.toLongLong(), 0, QLocale::DataSizeTraditionalFormat); };
            if (Sizes.size() == 2) return QObject::tr("여유 공간이 %1 필요합니다. 지금 %2 있습니다.").arg(Size(Sizes[0]), Size(Sizes[1]));
            return QObject::tr("여유 공간이 부족합니다. 원본은 바뀌지 않았습니다.");
        }
        if (Code == "comic-info-xml" || Code == "comic-info-root" || Code == "comic-info-dtd") return QObject::tr("XML을 읽을 수 없습니다.");
        if (Code == "comic-book-read-only-format") return QObject::tr("이 형식에는 넣을 수 없습니다.");
        if (Code == "comic-convert-occupied") return QObject::tr("같은 이름의 CBZ가 이미 있어 바꾸지 않았습니다. 그 CBZ를 골라 편집하세요.");
        if (Code == "comic-convert-name") return QObject::tr("압축 안에 CBZ로 옮길 수 없는 파일 이름이 있습니다. 원본은 바뀌지 않았습니다.");
        if (Code == "comic-convert-check") return QObject::tr("새 CBZ의 내용이 원본과 달라 지웠습니다. 원본은 바뀌지 않았습니다.");
        if (Code == "comic-trash") return QObject::tr("CBZ를 휴지통으로 보내지 못했습니다.");
        if (Code == "comic-sidecar-occupied") return QObject::tr("같은 이름의 다른 XML 파일이 있어 저장하지 않았습니다.");
        if (Code == "comic-book-not-found") return QObject::tr("파일을 찾을 수 없습니다.");
        if (Code == "comic-book-format") return QObject::tr("만화 파일로 읽을 수 없는 형식입니다.");
        if (Code == "comic-history-write") return QObject::tr("이전 정보를 보관할 수 없어 저장하지 않았습니다.");
        if (Code.startsWith("archive-password")) return QObject::tr("암호를 입력해야 정보를 읽을 수 있습니다.");
        if (Error.category_ == ErrorCategory::Cancelled) return QObject::tr("중지했습니다. 원본은 바뀌지 않았습니다.");
        if (Code == "win32:5" || Error.category_ == ErrorCategory::AccessDenied) return QObject::tr("이 파일에 쓸 권한이 없습니다. 원본은 바뀌지 않았습니다.");
        return QObject::tr("저장하지 못했습니다. 원본은 바뀌지 않았습니다. (%1)").arg(Code);
    }
}
