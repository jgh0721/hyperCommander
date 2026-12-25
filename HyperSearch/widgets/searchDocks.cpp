#include "stdafx.h"
#include "searchWindow.hpp"

/// 모듈
#include "filterPanel.hpp"
#include "runtime/fontBinding.hpp"
#include "previewPane.hpp"
#include "queryCompleter.hpp"
#include "refineBar.hpp"
#include "resultView.hpp"
#include "searchStyle.hpp"

/// 외부 라이브러리
#include <fmdock/DockArea.h>
#include <fmdock/DockManager.h>
#include <fmdock/DockWidget.h>
#include <fmdock/FloatingWindow.h>

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <Windows.h>
#include <QApplication>
#include <QGraphicsDropShadowEffect>
#include <QGridLayout>
#include <QScreen>
#include <QSplitter>

namespace hc::search
{
    using namespace fm::dock;
    namespace
    {
        constexpr int LayoutVersion = 1;
        constexpr int FilterWidth = 232, PreviewWidth = 420;
    }

    void SearchWindow::buildDocks(QWidget* Center)
    {
        docks_ = new DockManager(body_);
        body_->layout()->addWidget(docks_);
        static_cast<QGridLayout*>(docks_->layout())->setHorizontalSpacing(8);
        docks_->setAutoHideFlag(DockManager::CloseButtonCollapses,false);
        docks_->setAutoHideFlag(DockManager::ShowOnMouseOver,false);
        shade_ = new QWidget(docks_);
        shade_->setObjectName("flyoutShade");
        shade_->setAttribute(Qt::WA_TransparentForMouseEvents);
        shade_->setAutoFillBackground(true);
        auto* Shadow = new QGraphicsDropShadowEffect(shade_);
        Shadow->setOffset(0,4);
        Shadow->setBlurRadius(16);
        Shadow->setColor(QColor(23,23,15,41));
        shade_->setGraphicsEffect(Shadow);
        shade_->hide();
        for (const auto& Id : {"fmDockSideBarLeft","fmDockSideBarRight"}) {
            if (auto* Side = docks_->findChild<QWidget*>(Id)) {
                Side->layout()->setContentsMargins(0,0,0,0);
                Side->setFixedWidth(28);
            }
        }
        docks_->setConfigFlag(DockManager::CentralRejectsTools);
        docks_->setConfigFlag(DockManager::AreaHasCloseButton,false);
        auto* Central = new DockWidget("matches",tr("결과"));
        Central->setWidget(Center,DockWidget::InsertMode::ForceNoScrollArea);
        docks_->setCentralWidget(Central);
        panel_ = new FilterPanel(this);
        preview_ = new PreviewPane(this,services_,prefs_.pages_["dock"].toObject());
        connect(preview_,&PreviewPane::command,this,&SearchWindow::run);
        connect(preview_,&PreviewPane::followed,this,[this](bool On) { changePage("dock",{{"follow",On}}); });
        const auto Add = [this](QString Id, QString Title, G Icon, QWidget* Widget, DropArea Side) {
            auto* Dock = new DockWidget(Id,Title);
            Dock->setIcon(fm::style::themedGlyphIcon(Icon,this));
            Dock->setWidget(Widget,DockWidget::InsertMode::ForceNoScrollArea);
            docks_->addDockWidget(Side,Dock);
            connect(Dock,&DockWidget::viewToggled,this,&SearchWindow::updateDocks);
            Dock->installEventFilter(this);
            return Dock;
        };
        filterDock_ = Add("filtersFrame",tr("필터"),G::Funnel,panel_,DropArea::Left);
        previewDock_ = Add("previewFrame",tr("미리 보기"),G::Eye,preview_,DropArea::Right);
        previewDock_->setAutoHideKeepOpenWidget(results_);
        connect(preview_,&PreviewPane::viewerReady,this,[this] {
            if (!docks_ || docks_->expandedAutoHideDockWidget() != previewDock_) return;
            // 첫 뷰어가 HWND를 만들면 형제 목록도 네이티브 창이 되면서 펼침 위로 올라올 수 있다.
            // Qt의 순서는 이미 맨 위이므로 윈도우의 자식 순서도 포커스를 바꾸지 않고 맞춘다.
            auto* Fly = previewDock_->parentWidget();
            if (Fly && Fly->testAttribute(Qt::WA_NativeWindow))
                SetWindowPos(reinterpret_cast<HWND>(Fly->winId()),HWND_TOP,0,0,0,0,SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        });
        const auto Settings = prefs_.pages_["dock"].toObject();
        preview_->Configure(Settings,FontBinding(prefs_.pages_["font"].toObject(),services_.product_).preview_);
        const auto Bytes = QByteArray::fromBase64(prefs_.pages_["layout"].toObject()["state"].toString().toLatin1(),
            QByteArray::AbortOnBase64DecodingErrors);
        const bool Restored = Settings["restore"].toBool(true) && !Bytes.isEmpty() && docks_->restoreState(Bytes,LayoutVersion);
        if (!Restored) {
            if (Settings["filter"] == "closed") filterDock_->toggleView(false);
            else if (Settings["filter"]=="auto") {
                // 자동 숨김은 접는 순간의 폭을 기억한다. 첫 레이아웃 전에도 펼칠 폭을 지정한다.
                auto* Area = filterDock_->dockArea();
                Area->resize(FilterWidth,Area->height());
                docks_->addAutoHideDockWidget(SideBarLocation::Left,filterDock_);
            }
            if (Settings["preview"] == "closed") previewDock_->toggleView(false);
            else if (Settings["preview"]=="auto") docks_->addAutoHideDockWidget(SideBarLocation::Right,previewDock_);
        }
        Central->dockArea()->layout()->setContentsMargins(0,0,0,0);
        for (auto* Split : docks_->findChildren<QSplitter*>()) Split->setHandleWidth(8);
        QTimer::singleShot(0,this,[this,Restored] {
            if (!Restored) {
                auto* Area = filterDock_->dockArea();
                auto* Split = Area ? qobject_cast<QSplitter*>(Area->parentWidget()) : nullptr;
                if (Split && Split->count() == 3 && Split->indexOf(previewDock_->dockArea()) == 2)
                    Split->setSizes({FilterWidth,std::max(1,Split->width()-FilterWidth-PreviewWidth-16),PreviewWidth});
                else {
                    if (Area) docks_->setAreaSize(Area,Qt::Horizontal,FilterWidth);
                    if (previewDock_->dockArea()) docks_->setAreaSize(previewDock_->dockArea(),Qt::Horizontal,PreviewWidth);
                }
            }
            for (auto* Window : docks_->floatingWindows()) {
                const auto Bounds = Window->frameGeometry();
                if (!QGuiApplication::screenAt(Bounds.center())) {
                    const auto Screen = screen()->availableGeometry();
                    Window->resize(Window->size().boundedTo(Screen.size()));
                    Window->move(Screen.center()-Window->rect().center());
                }
            }
            updateDocks();
        });
        connect(docks_,&DockManager::autoHideChanged,this,[this] {
            QTimer::singleShot(0,this,&SearchWindow::updateDocks);
        });
        connect(panel_->List(),&FacetList::cleared,this,[this] { SetConditions({}); });
        connect(panel_->List(),&FacetList::toggled,this,[this](const QString& Group,const QString& Option) {
            counter_.Toggle(Group,Option);
            chips_.clear();
            for (const auto& G : std::as_const(groups_))
                for (const auto& O : G.options_)
                    if (counter_.Selected().value(G.id_).contains(O.id_)) chips_.append({G.chip_,O.label_,O.expression_,O.source_});
            syncConditions();
        });
        connect(refine_,&RefineBar::changed,this,&SearchWindow::refine);
        connect(refine_,&RefineBar::fetch,this,[this] {
            fetching_ = !fetching_;
            if (fetching_) session_->Next();
            else filterRows(true);
        });
        setGroups();
        updateDocks();
    }

    void SearchWindow::destroyDocks()
    {
        for (auto* Dock : {filterDock_,previewDock_}) {
            Dock->removeEventFilter(this);
            disconnect(Dock,nullptr,this,nullptr);
        }
        disconnect(docks_,nullptr,this,nullptr);
        delete docks_;
        docks_ = nullptr;
    }

    void SearchWindow::applyDocks(const QJsonObject& Before)
    {
        const auto Now = prefs_.pages_["dock"].toObject();
        const auto Change = [&](QString Key,DockWidget* Dock,bool Left) {
            if (Before[Key]==Now[Key]) return;
            if (Now[Key]=="auto") {
                docks_->addAutoHideDockWidget(Left ? SideBarLocation::Left : SideBarLocation::Right,Dock);
                return;
            }
            docks_->addDockWidget(Left ? DropArea::Left : DropArea::Right,Dock);
            Dock->toggleView(Now[Key]!="closed");
            if (Dock->dockArea()) docks_->setAreaSize(Dock->dockArea(),Qt::Horizontal,Left ? FilterWidth : PreviewWidth);
        };
        Change("filter",filterDock_,true);
        Change("preview",previewDock_,false);
        for (auto* Split : docks_->findChildren<QSplitter*>()) Split->setHandleWidth(8);
        updateDocks();
        if (Now["restore"].toBool()) saveDocks();
        else changePage("layout",{{"state",""},{"geometry",""}});
    }

    void SearchWindow::saveDocks()
    {
        if (!docks_ || !prefs_.pages_["dock"].toObject()["restore"].toBool(true)) return;
        changePage("layout",{{"state",QString::fromLatin1(docks_->saveState(LayoutVersion).toBase64())},
            {"geometry",QString::fromLatin1(saveGeometry().toBase64())}});
    }

    void SearchWindow::updateDocks()
    {
        if (!docks_ || !filterDock_ || !previewDock_) return;
        if (const auto* Open = docks_->expandedAutoHideDockWidget()) {
            auto* Fly = Open->parentWidget();
            shade_->setGeometry(Fly->geometry());
            shade_->stackUnder(Fly);
            shade_->show();
        } else shade_->hide();
        const auto Shown = [this](DockWidget* Dock) {
            return !Dock->isClosed() && (!Dock->isAutoHidden() || docks_->expandedAutoHideDockWidget() == Dock);
        };
        const auto* Fly = filterDock_->parentWidget();
        panel_->List()->SetGrip(filterDock_->isAutoHidden() && Fly ?
            Fly->width()-filterDock_->geometry().right()-2 : 0);
        buttons_["filter"]->setChecked(Shown(filterDock_));
        buttons_["preview"]->setChecked(Shown(previewDock_));
        buttons_["refine"]->setChecked(refine_->Stack().IsOpen());
        filterDock_->setSideTabBadge(chips_.empty() ? QString{} : QString::number(chips_.size()));
        for (const auto& Id : {"fmDockSideBarLeft","fmDockSideBarRight"}) {
            auto* Side = docks_->findChild<QWidget*>(Id);
            if (!Side || Side->isHidden()) continue;
            for (auto* Tab : Side->findChildren<QAbstractButton*>(Qt::FindDirectChildrenOnly)) {
                const bool Filters = Tab->toolTip() == filterDock_->title();
                Tab->setFixedSize(28,Filters ? (chips_.empty() ? 80 : 104) : 114);
            }
        }
    }

    void SearchWindow::toggleDock(const QString& Name)
    {
        hideCompletion();
        if (Name == "refine") refine_->Toggle();
        else {
            auto* Dock = Name == "filter" ? filterDock_ : previewDock_;
            if (Dock->isAutoHidden() && docks_->expandedAutoHideDockWidget() != Dock) {
                docks_->setAutoHidden(Dock,false);
                Dock->toggleView(true);
            } else Dock->toggleView(Dock->isClosed());
        }
        updateDocks();
    }

    void SearchWindow::collapseFilter()
    {
        if (docks_->expandedAutoHideDockWidget() == filterDock_) docks_->expandAutoHide(nullptr);
        updateDocks();
    }

    void SearchWindow::escape()
    {
        if (edit_->Composing() || refine_->Edit()->Composing() || QApplication::activePopupWidget()) return;
        if (session_->Status() == IndexSession::State::Idle && !session_->Cache().Received()
            && edit_->text().isEmpty() && chips_.isEmpty() && !refine_->Stack().IsOpen()
            && !popup_->isVisible() && !docks_->expandedAutoHideDockWidget()) {
            close();
            return;
        }
        resetSearch();
    }

    void SearchWindow::resetSearch()
    {
        if (docks_->expandedAutoHideDockWidget()) docks_->expandAutoHide(nullptr);
        refine_->Reset();
        results_->Model()->SetSteps({});
        fetching_ = remote_ = pendingSearch_ = false;
        searchDefaults();
        chooseScope(scope_);
        edit_->clear();
        // 빈 검색을 실행하면 전체 목록을 다시 받으므로 입력 상태만 갱신한다.
        readQuery(true);
        refine_->Stack().SetBase(input_.query_);
        session_->Cancel();
        SetConditions({});
        edit_->setFocus();
    }

    bool SearchWindow::setGroups()
    {
        auto Next = prefs_.facets_;
        const auto Add = [](FacetGroup& Group, const SearchSession::Pc& Pc) {
            for (const auto& V : Pc.volumes_) {
                auto Drive = QDir::fromNativeSeparators(V.toObject()["root"].toString());
                if (Drive.endsWith('/')) Drive.chop(1);
                if (Drive.isEmpty()) continue;
                Group.options_.append({QString::number(Pc.number_)+'.'+Drive,Pc.name_+' '+Drive,Drive+"\\",true,Pc.number_});
            }
        };
        if (session_->Many()) {
            for (auto& G : Next) if (G.id_ == "vol" && G.options_.empty())
                for (const auto& Pc : session_->Computers()) Add(G,Pc);
            FacetGroup Pcs{"pc",tr("PC"),{},tr("PC")};
            for (const auto& Pc : session_->Computers()) Pcs.options_.append({QString::number(Pc.number_),Pc.name_,{},true,Pc.number_});
            Next.prepend(Pcs);
        } else for (auto& G : Next) {
            if (G.id_ != "vol" || !G.options_.empty()) continue;
            for (const auto& V : std::as_const(services_.volumes_)) {
                const auto Volume = V.toObject();
                auto Drive = QDir::fromNativeSeparators(Volume["root"].toString());
                if (Drive.endsWith('/')) Drive.chop(1);
                if (Drive.isEmpty()) continue;
                auto Label = Volume["label"].toString();
                if (Label.isEmpty() && Drive.compare("C:",Qt::CaseInsensitive) == 0) Label = tr("로컬 디스크");
                G.options_.append({Drive,(Drive+" "+Label).trimmed(),Drive+"\\"});
            }
        }
        if (groups_ == Next) return false;
        const auto Previous = counter_.Selected();
        groups_ = Next;
        counter_ = FacetCounter(Next);
        for (auto It = Previous.cbegin(); It != Previous.cend(); ++It)
            for (const auto& Id : It.value()) counter_.Toggle(It.key(),Id);
        panel_->List()->SetGroups(groups_);
        if (counter_.Selected() == Previous) return true;
        // 범위에서 빠진 PC에 걸어 둔 필터는 함께 없앤다.
        const auto All = chips_;
        chips_.clear();
        for (const auto& Chip : All)
            for (const auto& G : std::as_const(groups_))
                for (const auto& O : G.options_)
                    if (O.expression_ == Chip.expression_ && O.source_ == Chip.source_
                        && counter_.Selected().value(G.id_).contains(O.id_)) chips_.append(Chip);
        updateChips();
        return true;
    }

    void SearchWindow::syncConditions()
    {
        hideCompletion();
        input_.conditions_.clear();
        for (const auto& G : std::as_const(groups_)) {
            QStringList Options;
            for (const auto& O : G.options_)
                // PC를 가리는 조건은 색인기의 식으로 쓸 수 없어 따로 다룬다.
                if (!O.source_ && counter_.Selected().value(G.id_).contains(O.id_)) Options << O.expression_;
            if (!Options.empty()) input_.conditions_ << (Options.size() == 1 ? Options.first() : "<"+Options.join(" | ")+">");
        }
        updateChips();
        updateDocks();
        filterRows(true);
        receiveRows();
        updateBar();
        updateStatus();
    }

    void SearchWindow::beginSearch(bool Now)
    {
        fetching_ = remote_ = false;
        refine_->Stack().SetBase(input_.query_);
        auto Base = input_;
        Base.conditions_.clear();
        session_->Search(Base,Now ? 0 : prefs_.pages_["search"].toObject()["delayMs"].toInt(180));
    }

    void SearchWindow::refine()
    {
        hideCompletion();
        updateDocks();
        auto& Stack = refine_->Stack();
        auto Highlights = Stack.Steps();
        if (!Stack.Editing().isEmpty()) Highlights.append(Stack.Editing());
        results_->Model()->SetSteps(Highlights);
        if (!Stack.IsOpen()) edit_->setFocus();
        fetching_ = false;
        const auto& Cache = session_->Cache();
        const auto Plan = Stack.Plan({},!remote_ && Cache.Complete());
        if (Plan.action_ == RefinePlan::Action::Requery && !session_->Everything()) {
            auto Next = input_;
            Next.query_ = Plan.query_;
            Next.conditions_.clear();
            remote_ = true;
            session_->Search(Next,Stack.Editing().isEmpty() ? 0 : 150);
            return;
        }
        if (remote_) { beginSearch(true); return; }
        filterRows(true);
        receiveRows();
        updateBar();
        updateStatus();
        if (Stack.IsOpen()) refine_->Edit()->setFocus();
    }

    void SearchWindow::filterRows(bool Reset, bool Keep)
    {
        const auto& Cache = session_->Cache();
        const auto& Source = Cache.ReceivedRows();
        auto& Stack = refine_->Stack();
        if (Reset || processed_ > Source.size()) {
            processed_ = 0;
            facets_ = {};
            if (!remote_) stepCounts_.clear();
            results_->ResetSelection(Keep);
            selected_ = -1;
            Reset = true;
        }
        const auto New = Source.mid(processed_);
        const auto Plan = Stack.Plan(New,Cache.Complete());
        processed_ = Source.size();
        QList<index::SearchRow> Refined;
        if (remote_ || Plan.action_ == RefinePlan::Action::Base) Refined = New;
        else for (auto I : Plan.rows_) Refined.append(New[I]);
        if (!remote_) {
            stepCounts_.resize(Plan.counts_.size());
            for (int I = 0; I < Plan.counts_.size(); ++I) stepCounts_[I] += Plan.counts_[I];
        } else {
            stepCounts_.resize(Stack.Steps().size()+1);
            if (Stack.Editing().isEmpty()) stepCounts_.last() = Source.size();
        }
        const auto Delta = counter_.Count(Refined,Cache.Complete());
        for (auto G = Delta.counts_.cbegin(); G != Delta.counts_.cend(); ++G)
            for (auto O = G->cbegin(); O != G->cend(); ++O) facets_.counts_[G.key()][O.key()] += O.value();
        facets_.partial_ = !Cache.Complete();
        panel_->List()->Update(facets_,counter_.Selected());
        const bool Active = !chips_.empty() || (!remote_ && Plan.action_ != RefinePlan::Action::Base);
        QList<index::SearchRow> Display;
        if (Active) for (auto I : Delta.rows_) Display.append(Refined[I]);
        session_->Project(Display,Reset,Active);
        if (Cache.Complete()) fetching_ = false;
        refine_->Update(query_,stepCounts_,Cache.Rows().size(),remote_ ? RefinePlan::Action::Requery : Plan.action_,
            fetching_,Plan.error_.message_);
        if (Cache.Next() && (fetching_ || Cache.Rows().empty())) QTimer::singleShot(0,this,[this] {
            if (session_->Status() == IndexSession::State::Results && (fetching_ || session_->Cache().Rows().empty()))
                session_->Next();
        });
    }
}
