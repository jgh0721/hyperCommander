#include "stdafx.h"
#include "searchWindow.hpp"

/// 모듈
#include "peerText.hpp"
#include "previewPane.hpp"
#include "resultView.hpp"
#include "searchStyle.hpp"
#include "core/searchText.hpp"
#include "runtime/hcBridge.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QMenu>

namespace hc::search
{
    namespace
    {
        using Pc = SearchSession::Pc;
        using Link = Pc::Link;

        QStringList driveNames(const QJsonArray& Volumes)
        {
            QStringList Drives;
            for (const auto& Volume : Volumes) {
                auto Root = Volume.toObject()["root"].toString();
                if (Root.size() >= 2 && Root[1] == ':') Root.truncate(2);
                if (!Root.isEmpty() && !Drives.contains(Root)) Drives << Root;
            }
            return Drives;
        }

        QString volumesLabel(const QJsonArray& Volumes)
        {
            const auto Drives = driveNames(Volumes);
            return Drives.empty() ? SearchWindow::tr("모든 볼륨") : SearchWindow::tr("모든 볼륨 (%1)").arg(Drives.join(' '));
        }

        // 한 자리는 소수점까지 보여야 차이를 알 수 있다.
        QString elapsed(double Ms)
        {
            return (Ms < 9.95 ? QString::number(Ms,'f',1) : QString::number(qRound64(Ms))) + " ms";
        }
    }

    void SearchWindow::reloadPeers()
    {
        // 등록 파일만 읽는다. 다른 PC에는 접속하지 않는다.
        const auto Next = services_.peers_.Computers();
        if (computers_ == Next) return;
        computers_ = Next;
        if (auto* Scope = buttons_.value("scope")) Scope->setFixedWidth(computers_.empty() ? 216 : 240);
    }

    void SearchWindow::chooseScope(QString Text)
    {
        auto Place = SearchScope::Parse(Text);
        notice_ = PeerNotice::None;
        reloadPeers();
        QStringList Known;
        for (const auto& Item : std::as_const(computers_)) Known << Item.id_;
        if (!Place.Keep(Known).isEmpty()) notice_ = PeerNotice::Dropped;
        if (Place.places_.empty()) Place = {};
        if (Place.LocalOnly()) Place.all_ = false;
        scope_ = Place.Text();
        if (notice_ == PeerNotice::None) return;
        // 저장해 둔 범위에서도 빼서 다음 실행 때 같은 안내를 되풀이하지 않는다.
        const auto Forget = [&](const QString& Page, const QString& Key) {
            if (prefs_.pages_[Page].toObject()[Key].toString() == Text) changePage(Page,{{Key,scope_}});
        };
        Forget("search","scope");
        Forget("layout","lastScope");
    }

    bool SearchWindow::connected(const QString& Pc) const
    {
        if (session_->Many()) for (const auto& Item : session_->Computers())
            if (Item.id_ == Pc && Item.link_ != Link::Connecting) return Item.link_ == Link::Ready || Item.link_ == Link::Skipped;
        const auto& Ask = services_.peers_.connected_;
        return session_->Connected(Pc) || (Ask && Ask().contains(Pc));
    }

    QString ScopeText(const QString& Text, const QList<PeerComputer>& Computers, const QJsonArray& Volumes)
    {
        const auto tr = [](const char* Value) { return SearchWindow::tr(Value); };
        const auto Scope = SearchScope::Parse(Text);
        const auto Name = [&](const QString& Pc) {
            for (const auto& Item : Computers) if (Item.id_ == Pc) return Item.name_;
            return Pc.isEmpty() ? tr("내 PC") : tr("등록하지 않은 PC");
        };
        if (Scope.places_.empty()) return {};
        const auto& First = Scope.places_.first();
        const auto Folder = QDir::toNativeSeparators(First.folder_);
        if (Scope.LocalOnly()) return Folder.isEmpty() ? volumesLabel(Volumes) : Folder;
        if (Scope.all_) return tr("연결된 모든 PC (%1대)").arg(Scope.places_.size());
        if (Scope.places_.size() == 1) return Name(First.pc_) + " · " + (Folder.isEmpty() ? tr("모든 볼륨") : Folder);
        QStringList Names;
        for (const auto& Place : Scope.places_) Names << Name(Place.pc_);
        return Names.join(" · ");
    }

    QString SearchWindow::scopeLabel(const QString& Text) const
    {
        return ScopeText(Text,computers_,services_.volumes_);
    }

    QString SearchWindow::peerScopeTip() const
    {
        QStringList Lines;
        for (const auto& Place : SearchScope::Parse(scope_).places_) {
            SearchScope One{false,{Place}};
            Lines << (Place.pc_.isEmpty() ? tr("내 PC · %1") : QString("%1")).arg(scopeLabel(One.Text()));
        }
        return Lines.join('\n');
    }

    bool SearchWindow::sortable(int Column) const
    {
        return Column >= 0 && Column != ResultModel::Attributes && Column < ResultModel::Columns
            && !(input_.query_.content_ && Column == ResultModel::Path);
    }

    void SearchWindow::sortBy(int Column, bool Descending)
    {
        if (!sortable(Column)) return;
        input_.byPc_ = Column == ResultModel::Pc;
        if (!input_.byPc_) input_.sort_ = index::SortColumn(Column);
        input_.descending_ = Descending;
        search(true);
    }

    QStringList SearchWindow::rowFilters() const
    {
        auto Filters = input_.conditions_;
        for (const auto& Chip : chips_) if (Chip.source_) Filters << QString::number(*Chip.source_) + ' ' + Chip.expression_;
        return Filters;
    }

    void SearchWindow::fillScopes(QMenu* Menu)
    {
        reloadPeers();
        const bool Peers = !computers_.empty();
        const auto Now = SearchScope::Parse(scope_);
        const auto Hc = hcScope_.isEmpty() ? std::optional<ScopePlace>{} : SearchScope::Parse(hcScope_).places_.value(0);
        const auto Mark = [this,Menu] {
            const auto Scope = SearchScope::Parse(scope_);
            for (auto* Item : Menu->actions()) {
                const auto Place = Item->property("place");
                if (!Place.isValid()) continue;
                const auto At = Place.toStringList();
                Item->setChecked(Item->isEnabled() && !Scope.all_ && Scope.places_.contains(ScopePlace{At[0],At[1]}));
            }
        };
        const auto Add = [&](const QString& Label, const ScopePlace& Place, const QString& Note = {}, bool Enabled = true) {
            auto* A = Menu->addAction(Label,this,[this,Place,Peers,Mark] {
                auto Next = SearchScope::Parse(scope_);
                if (!Peers) Next = {false,{Place}};
                else if (Next.all_) Next = {false,{Place}};
                else Next.Toggle(Place);
                notice_ = PeerNotice::None;
                scope_ = Next.Text();
                Mark();
                search(true);
            });
            A->setCheckable(true);
            A->setEnabled(Enabled);
            A->setProperty("place",QStringList{Place.pc_,Place.folder_});
            A->setProperty("keyLabel",Note);
            // 등록한 PC가 있으면 여러 곳을 함께 고를 수 있다. 고를 때마다 메뉴를 닫지 않는다.
            A->setProperty("radio",!Peers);
            A->setProperty("keep",Peers);
        };
        const auto Folders = [&](const QString& Pc) {
            for (const auto& Path : services_.folders_) {
                const auto Place = SearchScope::Parse(Path).places_.value(0);
                if (Path.isEmpty() || Place.pc_ != Pc || Place.folder_.isEmpty()) continue;
                Add(QDir::toNativeSeparators(Place.folder_),Place,Peers ? tr("즐겨찾기") : QString{});
            }
        };
        const auto Heading = [&](const QString& Label, const QString& State = {}, int Tone = -1, bool Hollow = false) {
            auto* A = Menu->addSection(Label);
            A->setProperty("state",State);
            A->setProperty("tone",Tone);
            A->setProperty("hollow",Hollow);
        };
        if (Peers) Heading(tr("내 PC"));
        Add(Peers ? volumesLabel(services_.volumes_) : tr("모든 볼륨"),{});
        const bool Mine = Hc && Hc->pc_.isEmpty();
        if (!Peers || Mine || !Hc) Add(tr("HC 현재 폴더"),Mine ? *Hc : ScopePlace{{},"?"},
            Peers && Mine ? QDir::toNativeSeparators(Hc->folder_) : QString{},Mine);
        Folders({});
        if (!Peers) { Mark(); return; }

        SearchScope All{true,{ScopePlace{}}};
        for (const auto& Item : std::as_const(computers_)) {
            const bool On = connected(Item.id_);
            const auto* Found = [&]() -> const Pc* {
                for (const auto& Each : session_->Computers()) if (Each.id_ == Item.id_) return &Each;
                return nullptr;
            }();
            const bool Wait = Found && (Found->link_ == Link::Retrying || Found->link_ == Link::Connecting);
            if (On || Now.Find(Item.id_)) All.places_.append(ScopePlace{Item.id_,{}});
            Menu->addSeparator();
            Heading(Item.name_,On ? tr("연결됨") : Wait ? Found->Lost() ? tr("다시 연결 중") : tr("연결 중") : tr("연결 안 됨"),
                int(On ? T::Ok : Wait ? T::Warn : T::Fg3),!On && !Wait);
            Add(volumesLabel(session_->Volumes(Item.id_)),{Item.id_,{}},On || Wait ? QString{} : tr("고르면 연결"));
            if (Hc && Hc->pc_ == Item.id_) Add(tr("HC 현재 폴더"),*Hc,QDir::toNativeSeparators(Hc->folder_));
            Folders(Item.id_);
        }
        Mark();
        Menu->addSeparator();
        auto* Every = Menu->addAction(tr("연결된 모든 PC"),this,[this,All,Mark] {
            const auto Scope = SearchScope::Parse(scope_);
            notice_ = PeerNotice::None;
            scope_ = Scope.all_ ? QString{} : All.Text();
            Mark();
            search(true);
        });
        Every->setObjectName("allPcs");
        Every->setCheckable(true);
        Every->setChecked(Now.all_);
        Every->setEnabled(All.places_.size() > 1);
        Every->setProperty("keyLabel",tr("%1대").arg(All.places_.size()));
        if (!Every->isEnabled()) Every->setProperty("reason",tr("아직 연결한 PC가 없습니다. 위에서 PC를 고르면 연결합니다."));
        Menu->addSeparator();
        auto* AddPc = Menu->addAction(tr("PC 추가…"),this,[this] { run("addPc"); });
        AddPc->setObjectName("addPc");
        AddPc->setEnabled(services_.bridge_);
    }

    QString SearchWindow::savedScope() const
    {
        // PC와 드라이브 필터는 검색어로 나타낼 수 없다. 저장할 때는 범위를 그만큼 좁힌다.
        auto Scope = SearchScope::Parse(scope_);
        QSet<quint32> Pcs;
        QHash<quint32,QStringList> Drives;
        for (const auto& Chip : chips_) {
            if (!Chip.source_) continue;
            if (Chip.expression_.isEmpty()) Pcs.insert(*Chip.source_);
            else Drives[*Chip.source_] << QDir::fromNativeSeparators(Chip.expression_);
        }
        if (!session_->Many() || (Pcs.empty() && Drives.empty())) return scope_;
        Scope.all_ = false;
        for (auto& Place : std::exchange(Scope.places_,{})) {
            const auto Number = session_->Number(Place.pc_);
            if ((!Pcs.empty() && !Pcs.contains(Number)) || (!Drives.empty() && !Drives.contains(Number))) continue;
            if (Drives.value(Number).size() == 1 && Place.folder_.isEmpty()) Place.folder_ = Drives[Number].first();
            Scope.places_.append(Place);
        }
        return Scope.places_.empty() ? scope_ : Scope.Text();
    }

    bool SearchWindow::peerConditions(quint32 Source, QStringList& Conditions) const
    {
        QStringList Drives;
        bool Pcs = false, Mine = false, Places = false;
        for (const auto& Chip : chips_) {
            if (!Chip.source_) continue;
            if (Chip.expression_.isEmpty()) {
                Pcs = true;
                Mine |= *Chip.source_ == Source;
            } else {
                Places = true;
                if (*Chip.source_ == Source) Drives << Chip.expression_;
            }
        }
        if ((Pcs && !Mine) || (Places && Drives.empty())) return false;
        if (!Drives.empty()) Conditions << (Drives.size() == 1 ? Drives.first() : '<' + Drives.join(" | ") + '>');
        return true;
    }

    PreviewOrigin SearchWindow::originOf(const index::SearchRow* Row) const
    {
        if (!Row || !session_->Many()) return {};
        const auto* Item = session_->Find(Row->source_);
        if (!Item || Item->id_.isEmpty()) return {};
        return {PeerUri(Item->id_,Row->path_),Item->name_,Item->Lost()};
    }

    QString SearchWindow::denied(const QString& Id) const
    {
        bool Remote = false, Lost = false;
        if (Id.startsWith("pv")) {
            const auto& Origin = preview_->Origin();
            Remote = !Origin.uri_.isEmpty();
            Lost = Origin.lost_;
        } else {
            const auto& Rows = session_->Cache().Rows();
            const auto Chosen = Id == "shell" ? results_->Selected() : QList<int>{selected_};
            for (const int I : Chosen) {
                if (I < 0 || I >= Rows.size()) continue;
                const auto Origin = originOf(&Rows[I]);
                Remote |= !Origin.uri_.isEmpty();
                Lost |= Origin.lost_;
            }
        }
        if (!Remote) return {};
        if (Id == "openWith" || Id == "pvOpenWith") return tr("다른 PC의 파일은 HyperViewer나 HyperEditor로 엽니다.");
        if (Id == "shell" || Id == "properties") return tr("탐색기 메뉴와 Windows 속성은 이 PC의 파일에만 쓸 수 있습니다.");
        if (Lost && QStringList{"open","location","pvOpen","pvLocation"}.contains(Id))
            return tr("연결이 끊긴 PC의 파일입니다. 다시 연결되면 열 수 있습니다.");
        return {};
    }

    SearchWindow::Banner SearchWindow::peerBanner() const
    {
        if (notice_ == PeerNotice::Dropped) return {tr("등록을 해제한 PC를 찾을 범위에서 뺐습니다."),
            tr("그 PC에서 찾으려면 PC 추가로 다시 등록하세요."),int(T::Accent),{{tr("PC 추가…"),"addPc"},{tr("확인"),"dismiss"}}};
        if (notice_ == PeerNotice::Unregistered) return {tr("저장한 검색의 PC가 등록 해제되어 찾지 않았습니다."),
            tr("찾을 범위를 다시 고르세요."),int(T::Warn),{{tr("범위 고르기"),"scope"}}};
        if (!session_->Many()) return {};
        QStringList Lost, Broken, Skipped;
        const Pc *First = nullptr, *Mine = nullptr, *Refused = nullptr, *Stale = nullptr;
        for (const auto& Item : session_->Computers()) {
            if (Item.link_ == Link::Skipped) {
                Skipped << Item.name_;
                if (!Refused) Refused = &Item;
            }
            if (Item.changed_ && !Stale) Stale = &Item;
            if (!Item.Lost()) continue;
            if (Item.id_.isEmpty()) { Mine = &Item; continue; }
            (Item.seen_ ? Broken : Lost) << Item.name_;
            // 받은 결과가 흐려진 까닭을 먼저 알린다.
            if (!First || (Item.seen_ && !First->seen_)) First = &Item;
        }
        if (First) {
            const auto& Names = First->seen_ ? Broken : Lost;
            const auto Name = Names.join(" · ");
            const auto Drop = Names.size() == 1 ? tr("%1 빼기").arg(Name) : tr("끊긴 PC 빼기");
            Banner Out{First->seen_ ? tr("%1 연결이 끊겼습니다.").arg(WithPeer(Name)) : tr("%1에 연결할 수 없습니다.").arg(Name),
                {},int(T::Warn),{{tr("지금 다시 연결"),"reconnect"},{Drop,"dropPc"}}};
            if (Settled(First->fault_) || !First->seen_) Out.message_ = PeerReason(*First);
            else Out.message_ = tr("받은 결과는 흐리게 남겨 둡니다. 다시 연결하면 %1에서만 다시 찾습니다.").arg(Name);
            if (First->link_ == Link::Retrying) Out.message_ = (Out.message_ + ' ' +
                tr("(%1번째 시도, %2초 뒤)").arg(First->attempt_).arg(First->seconds_)).trimmed();
            return Out;
        }
        if (Mine) {
            Banner Out{tr("내 PC의 색인기에 연결할 수 없습니다."),tr("다른 PC의 결과만 보입니다."),int(T::Warn),{}};
            // Everything은 이 PC에서만 찾는다. 다른 PC의 결과를 대신하지 않는다.
            if (session_->CanFallback()) Out.actions_ << qMakePair(text::Fallback,QString("fallback"));
            Out.actions_ << qMakePair(text::Start,QString("start"));
            return Out;
        }
        if (Refused) return {tr("%1 찾지 않았습니다.").arg(ui::WithTopic(Skipped.join(" · "))),PeerReason(*Refused),int(T::Warn),
            {{Skipped.size() == 1 ? tr("%1 빼기").arg(Skipped.first()) : tr("찾지 않은 PC 빼기"),"dropPc"}}};
        if (Stale) return {text::Changed,text::ChangedBody,int(T::Accent),{{text::Retry,"refresh"}}};
        if (session_->Everything()) return {tr("내 PC에서는 Everything으로 찾았습니다."),
            tr("Everything은 이 PC에서만 쓸 수 있어 다른 PC에서는 그 PC의 색인기로 찾습니다."),int(T::Accent),{}};
        return {};
    }

    void SearchWindow::updatePeers()
    {
        marks_.clear();
        if (!session_->Many()) return;
        QStringList Timing, Waiting;
        for (const auto& Item : session_->Computers()) {
            auto Text = driveNames(Item.volumes_);
            auto Tone = T::Ok;
            for (const auto& Value : Item.volumes_) {
                const auto Volume = Value.toObject();
                const auto State = Volume["state"].toString();
                if (State.isEmpty() || State == "ready") continue;
                const auto At = Text.indexOf(Volume["root"].toString().left(2));
                if (At < 0) continue;
                Text[At] += State == "offline" ? tr(" 연결 끊김") : tr(" 갱신 중");
                if (State != "offline") Tone = T::Warn;
            }
            auto State = Text.join(' ');
            bool Hollow = false;
            if (Item.link_ == Link::Retrying) { State = tr("다시 연결 중"); Tone = T::Warn; }
            else if (Item.link_ == Link::Connecting && !connected(Item.id_)) { State = tr("연결 중"); Tone = T::Warn; }
            else if (Item.link_ == Link::Skipped) { State = tr("찾지 않음"); Tone = T::Warn; }
            else if (Item.link_ == Link::Down) { State = tr("연결 안 됨"); Tone = T::Fg3; Hollow = true; }
            marks_.append({Item.name_ + (State.isEmpty() ? QString{} : " · " + State),int(Tone),Hollow,PeerReason(Item)});
            if (Item.link_ == Link::Retrying) Waiting << tr("%1에 다시 연결하는 중").arg(Item.name_);
            else if (Item.link_ == Link::Connecting) Timing << tr("%1 찾는 중").arg(Item.name_);
            else if (Item.link_ == Link::Ready && Item.elapsed_ >= 0) Timing << Item.name_ + ' ' + elapsed(Item.elapsed_);
        }
        for (const auto& Item : std::as_const(computers_)) {
            const auto& Used = session_->Computers();
            if (std::any_of(Used.cbegin(),Used.cend(),[&](const Pc& Each) { return Each.id_ == Item.id_; })) continue;
            const bool On = connected(Item.id_);
            const auto Drives = driveNames(session_->Volumes(Item.id_)).join(' ');
            marks_.append({Item.name_ + " · " + (!On ? tr("연결 안 됨") : Drives.isEmpty() ? tr("연결됨") : Drives),
                int(On ? T::Ok : T::Fg3),!On,{}});
        }
        timing_ = Waiting.empty() ? Timing.join(" · ") : Waiting.join(" · ");
    }

    void SearchWindow::reconnectPeers(bool Drop)
    {
        auto Scope = SearchScope::Parse(scope_);
        const auto Items = session_->Computers();
        const bool Lost = std::any_of(Items.cbegin(),Items.cend(),[](const Pc& Item) { return Item.Lost() && !Item.id_.isEmpty(); });
        for (const auto& Item : Items) {
            if (!(Lost ? Item.Lost() && !Item.id_.isEmpty() : Item.link_ == Link::Skipped)) continue;
            if (Drop) Scope.places_.removeIf([&](const ScopePlace& Place) { return Place.pc_ == Item.id_; });
            else session_->Reconnect(Item.id_);
        }
        if (!Drop) return;
        Scope.all_ = false;
        if (Scope.places_.empty()) Scope = {};
        scope_ = Scope.Text();
        search(true);
    }
}
