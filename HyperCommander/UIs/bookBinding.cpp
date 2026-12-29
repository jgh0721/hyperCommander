#include "stdafx.h"
#include "bookBinding.hpp"

/// 고유 라이브러리
#include "UniqueLibs/document/bookChannel.hpp"
#include "UniqueLibs/document/bookShortcuts.hpp"
#include "UniqueLibs/commandMgr.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QBuffer>
#include <QUuid>

namespace hc::books
{
    namespace K = hc::document::book;

    QString BookTitle(const Work& Item, const Volume& Part)
    {
        const auto& M = Part.metadata_;
        QString Name = Item.metadata_.series_;
        if (Name.isEmpty()) Name = M.series_.isEmpty() ? M.title_ : M.series_;
        if (Name.isEmpty()) Name = Item.metadata_.title_;
        if (Name.isEmpty()) Name = QFileInfo(Part.path_).completeBaseName();
        if (!M.number_.isEmpty()) Name += QObject::tr(" %1권").arg(M.number_);
        return Name;
    }

    QString BookCaption(const QString& Title, const Volume& Part)
    {
        return !Part.metadata_.number_.isEmpty() && Title.endsWith(QObject::tr("권")) ? Title.chopped(1) : Title;
    }

    const Volume* Selected(const Work& Item, const QString& Id)
    {
        for (const auto& Part : Item.volumes_) if (Part.id_ == (Id.isEmpty() ? Item.currentVolumeId_ : Id)) return &Part;
        return Id.isEmpty() && !Item.volumes_.isEmpty() ? &Item.volumes_.first() : nullptr;
    }

    const Work* Lookup(const Listing& Items, const QString& WorkId, const QString& VolumeId)
    {
        for (const auto& Item : Items.works_)
            if ((!WorkId.isEmpty() && Item.id_ == WorkId) || (!VolumeId.isEmpty() && Selected(Item, VolumeId))) return &Item;
        return nullptr;
    }

    BookBinding::BookBinding(BookService& Service, Work Item, Volume Part, bool Preview, QObject* Owner)
        : QObject(Owner), service_(&Service), item_(std::move(Item)), part_(std::move(Part)),
          binding_(QUuid::createUuid().toString(QUuid::WithoutBraces)), preview_(Preview),
          private_(Service.Locations().privateReading_)
    {
        timer_.setSingleShot(true);
        timer_.setTimerType(Qt::PreciseTimer);
        connect(&timer_, &QTimer::timeout, this, [this] { schedule(); });
        if (!preview_) connect(TyStCommandMgr::GetInstance(), &CCommandMgr::ShortcutsChanged, this, &BookBinding::Configure);
        connect(&Service, &BookService::flushing, this, &BookBinding::Flush);
        connect(qApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState Value) {
            if (Value != Qt::ApplicationActive) Flush();
        });
        connect(&Service, &BookService::catalogChanged, this, [this] {
            if (stopped_) return;
            const auto* Found = Lookup(service_->Catalog(), {}, part_.id_);
            if (!Found) return;
            item_ = *Found;
            const auto Reading = part_.reading_;
            part_ = *Selected(item_,part_.id_);
            part_.reading_ = Reading;
            Configure();
        });
        connect(Service.Store(), &Library::coverReady, this, [this](RequestId Id, const QString& Key, const QImage& Image) {
            if (stopped_ || Id != coverId_ || Key != coverKey_ || Image.isNull()) return;
            QBuffer Bytes;
            Bytes.open(QIODevice::WriteOnly);
            if (Image.scaled(128,184,Qt::KeepAspectRatio,Qt::SmoothTransformation).save(&Bytes,"PNG") && Bytes.size() < 80000) {
                cover_ = QString::fromLatin1(Bytes.data().toBase64());
                Configure();
            }
        });
    }

    BookBinding::~BookBinding() { saved_ = {}; Stop(); }

    static QJsonObject Shortcuts()
    {
        static const auto Allowed = [] {
            QSet<QString> Ids{"hc.panel.focusLeft","hc.panel.focusRight","hc.panel.focusUp","hc.panel.focusDown",
                "hc.workspace.switcher","hc.workspace.previous","hc.workspace.next","hc.workspace.prev",
                "hc.panel.toggleSolo","hc.viewer.fullscreen","hc.viewer.quick","hc.viewer.open","hc.file.edit"};
            for (int N = 1; N <= 9; ++N) Ids.insert(QString("hc.workspace.go.%1").arg(N));
            return Ids;
        }();
        const auto Map = TyStCommandMgr::GetInstance()->Retrieve();
        QJsonObject Keys;
        const auto Add = [&](QKeySequence Key, QString Id) {
            // 서적 화면에서는 단독 보기의 단일 키(F11)가 전체 화면이다.
            if (Id == "hc.panel.toggleSolo" && !Key.isEmpty() && Key[0].keyboardModifiers() == Qt::NoModifier) Id = "hc.viewer.fullscreen";
            if (Allowed.contains(Id) && !Key.isEmpty()) Keys.insert(Key.toString(QKeySequence::PortableText), Id);
        };
        for (auto It = Map.cbegin(); It != Map.cend(); ++It) Add(QKeySequence(It.key()), hc::ui::CommandId(It.value()));
        for (const auto& Key : hc::ui::WorkspaceHostKeys(Map)) {
            const QKeyEvent Event(QEvent::KeyPress, Key[0].key(), Key[0].keyboardModifiers());
            Add(Key, hc::ui::ShortcutCommand(Event, Map));
        }
        return Keys;
    }

    void BookBinding::Configure()
    {
        if (stopped_ || !service_ || !send_) return;
        const auto& Prefs = service_->Current();
        const auto& P = part_.reading_.position_;
        if (config_.isEmpty()) {
            auto Dir = part_.reading_.direction_;
            if (Dir == Direction::Automatic) Dir = Prefs.direction_;
            if (Dir == Direction::Automatic) Dir = part_.metadata_.direction_;
            const auto Type = QStringList{"comic","webtoon","epub","pdf"}.value(int(part_.kind_));
            QJsonObject Pos;
            if ((preview_ || Prefs.resume_) && !private_) {
                Pos = {{K::Page,P.page_},{K::PageCount,P.pageCount_},{K::PageId,P.pageId_},{K::PageName,P.pageName_},
                       {K::Relative,P.relative_},{K::Progress,P.progress_},{K::Part,P.part_},{K::Locator,P.locator_}};
                savedPage_ = P.page_;
            } else if (preview_) Pos = {{K::Page,0}};
            config_ = {{K::Version,K::ProtocolVersion},{K::Binding,binding_},{K::VolumeId,part_.id_},{K::Kind,Type},
                       {K::Position,Pos},{K::Rtl,Dir != Direction::LeftToRight},{K::PrivateReading,private_},{K::Preview,preview_},
                       {K::Episodic,part_.episodic_},{K::ReadablePages,part_.readablePages_},
                       {K::FinishOnLastPage,Prefs.finishOnLastPage_},{K::AskNext,Prefs.askNext_}};
        }
        auto Data = config_;
        if (!preview_) Data[K::HostShortcuts] = Shortcuts();
        Data[K::Title] = BookTitle(item_, part_);
        Data[K::Rating] = item_.rating_;
        Data.remove(K::Previous);
        Data.remove(K::Next);
        auto Key = part_.coverKey_;
        for (int I = 0; I < item_.volumes_.size(); ++I) if (item_.volumes_[I].id_ == part_.id_) {
            for (const int Step : {-1,1}) {
                if (I+Step < 0 || I+Step >= item_.volumes_.size()) continue;
                const auto& Other = item_.volumes_[I+Step];
                Data[Step < 0 ? K::Previous : K::Next] = QJsonObject{{K::VolumeId,Other.id_},{K::Title,BookTitle(item_,Other)}};
                if (Step > 0) Key = Other.coverKey_;
            }
            break;
        }
        if (coverKey_ != Key) {
            coverKey_ = Key;
            cover_.clear();
            if (!Key.isEmpty()) coverId_ = service_->Store()->Submit(Cover{Key,{128,184}});
        }
        Data.remove(K::Cover);
        if (!cover_.isEmpty()) {
            if (Data.contains(K::Next)) {
                auto Next = Data.value(K::Next).toObject();
                Next[K::Cover] = cover_;
                Data[K::Next] = Next;
            } else Data[K::Cover] = cover_;
        }
        if (config_ == Data) return;
        config_ = Data;
        send_(Data);
    }

    QJsonObject BookBinding::View() const
    {
        QJsonObject Data{{"hc.book.volumeId",part_.id_},{"hc.book.title",BookTitle(item_,part_)},{"hc.book.kind",int(part_.kind_)}};
        if (!part_.metadata_.number_.isEmpty()) Data["hc.book.caption"] = BookCaption(BookTitle(item_,part_),part_);
        if (!private_ && savedPage_ >= 0) Data["hc.book.page"] = savedPage_;
        return Data;
    }

    void BookBinding::Restart()
    {
        if (stopped_) return;
        Flush();
        binding_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
        seq_ = event_ = 0;
        config_ = {};
        Configure();
    }

    void BookBinding::Stop()
    {
        if (stopped_) return;
        Flush();
        stopped_ = true;
        timer_.stop();
    }

    void BookBinding::schedule()
    {
        if (!dirty_) return;
        const auto Remaining = last_.isValid() ? 2000 - last_.elapsed() : 0;
        if (Remaining <= 0) Flush();
        else if (!timer_.isActive()) timer_.start(int(Remaining));
    }

    void BookBinding::Flush()
    {
        timer_.stop();
        if (!dirty_ || stopped_ || preview_ || private_ || !service_) return;
        dirty_ = false;
        savedPage_ = part_.reading_.position_.page_;
        last_.start();
        const auto Id = service_->Write(SetReading{part_.id_,part_.reading_});
        save_->pending_ = Id;
        save_->failed_ = !Id;
        if (!Id) return;
        auto Watch = new QObject(service_);
        connect(service_->Store(), &Library::finished, Watch, [Guard=QPointer<BookBinding>(this),Watch,Id,Save=save_](RequestId Done, const QString& Error) {
            if (Done != Id) return;
            Watch->deleteLater();
            if (Save->pending_ == Id) {
                Save->pending_ = 0;
                Save->failed_ = !Error.isEmpty();
            }
            if (Guard && !Error.isEmpty() && Guard->failed_) Guard->failed_(Error);
        });
        if (saved_) saved_();
    }

    bool BookBinding::AllowsCommand(const QString& Id) const
    {
        return !stopped_ && !preview_ && K::Allows(config_.value(K::HostShortcuts).toObject(), Id);
    }

    void BookBinding::Receive(const QJsonObject& State)
    {
        if (stopped_ || !service_ || State.value(K::Version).toInt() != K::ProtocolVersion ||
            State.value(K::Binding) != binding_ || State.value(K::VolumeId) != part_.id_) return;
        const auto Seq = State.value(K::Seq).toInt();
        if (Seq < seq_ || Seq <= 0) return;
        if (preview_) {
            const auto Number = State.value(K::Event).toObject()[K::Seq].toInt();
            if (Number > 0 && acknowledge_) acknowledge_(binding_,Number);
            return;
        }
        if (State.value(K::PrivateReading).toBool() && !private_) {
            private_ = true;
            dirty_ = false;
            if (saved_) saved_();
        }
        auto& R = part_.reading_;
        const auto Place = State.value(K::Position).toObject();
        if (Seq > seq_ && !private_ && State.value(K::Ready).toBool() && !State.contains(K::Error) && Place != position_) {
            Position P;
            P.page_ = Place[K::Page].toInt(-1);
            P.pageCount_ = Place[K::PageCount].toInt();
            P.part_ = Place[K::Part].toInt();
            P.relative_ = Place[K::Relative].toDouble();
            P.progress_ = Place[K::Progress].toDouble(-1);
            P.pageId_ = Place[K::PageId].toString();
            P.pageName_ = Place[K::PageName].toString();
            P.locator_ = Place[K::Locator].toString();
            if (P.part_ >= 0 && P.relative_ >= 0 && P.relative_ <= 1 && P.progress_ >= 0 && P.progress_ <= 1 &&
                P.page_ >= 0 && P.page_ < P.pageCount_ && (part_.kind_ != Kind::Epub || !P.locator_.isEmpty())) {
                R.position_ = P;
                R.state_ = State.value(K::Finished).toBool() ? ReadState::Done : ReadState::Reading;
                R.lastReadMs_ = QDateTime::currentMSecsSinceEpoch();
                position_ = Place;
                dirty_ = true;
            }
        }
        seq_ = Seq;
        const auto Event = State.value(K::Event).toObject();
        const auto Number = Event[K::Seq].toInt();
        if (Number > event_) {
            event_ = Number;
            const auto Action = Event["action"].toString();
            if (Action == K::RateAction) {
                const int Rating = Event[K::Rating].toInt(-1);
                if (!private_ && Rating >= 0 && Rating <= 5) {
                    const auto Id = service_->Write(Rate{item_.id_,Rating});
                    auto* Watch = new QObject(this);
                    connect(service_->Store(),&Library::finished,Watch,[this,Watch,Id](RequestId Done,const QString& Error) {
                        if (Done != Id) return;
                        Watch->deleteLater();
                        if (Error.isEmpty() || stopped_) return;
                        config_.remove(K::Rating);
                        Configure();
                        if (failed_) failed_(tr("별점을 저장하지 못했습니다. %1").arg(Error));
                    });
                }
            } else if (Action == K::DirectionAction) {
                if (!private_ && Event[K::Rtl].isBool()) {
                    R.direction_ = Event[K::Rtl].toBool() ? Direction::RightToLeft : Direction::LeftToRight;
                    dirty_ = true;
                }
            } else if (Action == K::EndAction) {
                if (!private_ && !position_.isEmpty() && R.state_ != ReadState::Done) {
                    R.state_ = ReadState::Done;
                    dirty_ = true;
                }
            } else if (Action == K::HostAction) {
                const auto Id = Event[K::CommandId].toString();
                if (command_ && AllowsCommand(Id)) command_(Id);
            } else if (action_) {
                Flush();
                action_(Action,Event[K::Direction].toInt());
            }
        }
        schedule();
        if (Number > 0 && acknowledge_) acknowledge_(binding_,Number);
    }
}
