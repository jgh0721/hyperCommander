#include "stdafx.h"
#include "cmpPanel.hpp"

/// UIs
#include "Components/cmpEnvironmentDetailView.hpp"
#include "Components/cmpRegistryDetailView.hpp"
#include "Components/terminalPage.hpp"
#include "Components/documentPage.hpp"
#include "panelPathBar.hpp"

/// 고유 라이브러리
#include "UniqueLibs/builtInFsModel.hpp"
#include "UniqueLibs/colorSchemeMgr.hpp"
#include "UniqueLibs/git/core/gitLocation.hpp"
#include "UniqueLibs/remote/panelSessions.hpp"
#include "UniqueLibs/tag/tagView.hpp"
#include "UniqueLibs/terminal/terminalState.hpp"
#include "UniqueLibs/workspace/draftStore.hpp"

/// 외부 라이브러리
#include <fmstyle/StylePaint.h>
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/BreadcrumbBar.h>
#include <fmwidgets/Button.h>
#include <fmwidgets/DriveButton.h>
#include <fmwidgets/PanelStatusBar.h>
#include <fmwidgets/PanelTabStrip.h>
#include <fmwidgets/SegmentedControl.h>
#include <fmwidgets/StatusDot.h>

// 터미널 탭(시안 Terminal · PeerTerminal). 파일 탭과 같은 머리 줄 · 경로 줄 · 상태 줄을 쓰고 목록 자리에 셸을 둔다.

namespace {
namespace RemotePanel = hc::remote::panel;

QJsonObject ConnectionProfiles()
{
    return hc::settings::AppSettings().CommittedObject()["connections"].toObject();
}
}

void CmpPanel::initializeTerminal()
{
    const auto Add = [this](const QString& Text, const char* Name) {
        auto* Button = new fm::ui::Button(Text, ui.frmHDR);
        Button->setObjectName(Name);
        Button->setCompact(true);
        // 패널 머리 줄의 작은 단추(시안 .btn.xs): 12 px 글자, 높이 24. 옆의 위치 단추 · 보기 방식과 높이가 같다.
        const auto Small = [Button] { Button->setFont(fm::style::pixelFont(QFont(), 12)); };
        Small();
        connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::fontsChanged, Button, Small);
        Button->setFocusPolicy(Qt::TabFocus);
        Button->hide();
        ui.horizontalLayout->insertWidget(ui.horizontalLayout->indexOf(viewMode_), Button);
        return Button;
    };
    terminalOpen_ = Add(tr("터미널"), "hc.panelTerminal");
    terminalOpen_->setIcon(fm::style::themedGlyphIcon(fm::style::Glyph::Terminal, terminalOpen_));
    connect(terminalOpen_, &QPushButton::clicked, this, [this] { emit sigTerminalRequested(CurrentPath()); });
    terminalFolder_ = Add(tr("패널에서 이 폴더 열기"), "hc.panelTerminalFolder");
    connect(terminalFolder_, &QPushButton::clicked, this, [this] {
        if (const auto* Page = Terminal()) emit sigTerminalFolderRequested(RemotePanel::Path(Page->Folder()));
    });
    terminalNew_ = Add(tr("새 터미널"), "hc.panelTerminalNew");
    connect(terminalNew_, &QPushButton::clicked, this, [this] {
        if (const auto* Page = Terminal())
            if (auto* Next = OpenTerminal(Page->Folder())) Next->EnsureKeyboardFocusOnView();
    });
}

CTerminalPage* CmpPanel::Terminal(int TabIndex) const
{
    if (TabIndex < 0) TabIndex = CurrentTabIndex();
    return TabIndex >= 0 && TabIndex < vecTabStates.size() ? qobject_cast<CTerminalPage*>(vecTabStates[TabIndex]->QuickView) : nullptr;
}

CTerminalPage* CmpPanel::FindTerminal(const QString& Key) const
{
    CTerminalPage* Found = nullptr;
    for (int Index = 0; Index < vecTabStates.size(); ++Index) {
        auto* Page = Terminal(Index);
        if (!Page || (!Key.isEmpty() && Page->Key() != Key)) continue;
        // 살아 있는 셸을 먼저, 그중에서는 지금 보이는 탭을 먼저 고른다.
        const auto Rank = [this](CTerminalPage* Candidate) {
            const auto State = Candidate->CurrentState();
            return (State == CTerminalPage::State::Open || State == CTerminalPage::State::Opening ? 2 : 0) + (Candidate == Terminal() ? 1 : 0);
        };
        if (!Found || Rank(Page) > Rank(Found)) Found = Page;
    }
    return Found;
}

CTerminalPage* CmpPanel::OpenTerminal(const hc::storage::Locator& At)
{
    if (!RemotePanel::IsRemote(At)) return nullptr;
    auto Client = RemotePanel::Sessions::Shared().Connection();
    if (!Client) return nullptr;
    const auto Profile = RemotePanel::Profile(ConnectionProfiles(), RemotePanel::Id(At));
    auto* Page = new CTerminalPage(std::move(Client), At, Profile);
    if (OpenToolTab(Page, Page->Name()) < 0) { delete Page; return nullptr; }
    bindTerminal(Page);
    Page->Start();
    syncPanelChrome();
    return Page;
}

void CmpPanel::bindTerminal(CTerminalPage* Page)
{
    if (auto* Old = Page->listener_.data()) {
        disconnect(Page, &CTerminalPage::changed, Old, nullptr);
        disconnect(Page, &CTerminalPage::closeRequested, Old, nullptr);
        disconnect(Page, &CTerminalPage::panelRequested, Old, nullptr);
        disconnect(Page, &CTerminalPage::nextTabRequested, Old, nullptr);
    }
    Page->listener_ = this;
    connect(Page, &CTerminalPage::changed, this, [this, Page] {
        if (Terminal() == Page) syncTerminal();
        for (int Index = 0; Index < vecTabStates.size() && Index < tabs_->tabBar()->count(); ++Index)
            if (Terminal(Index) == Page) syncRemoteTab(Index);
    });
    connect(Page, &CTerminalPage::closeRequested, this, [this, Page] { CloseToolTab(Page); });
    connect(Page, &CTerminalPage::panelRequested, this, &CmpPanel::sigTerminalToggle);
    connect(Page, &CTerminalPage::nextTabRequested, this, [this] {
        NextTab();
        SetFocusView(CurrentTabIndex());
    });
}

void CmpPanel::prepareTerminal(const TySpTabState& State)
{
    const auto Saved = hc::workspace::TerminalOf(State->workspace_);
    if (!Saved) return;
    const auto Where = hc::terminal::RestoreFolder(*Saved, RemotePanel::Profile(ConnectionProfiles(), Saved->connection_));
    State->tool_ = Where.has_value();
    if (Where) { State->workspace_.location_ = *Where; return; }
    // 연결 정보가 맞지 않아 셸을 열 수 없다. 탭의 자리는 남긴다.
    State->workspace_.view_ = {};
    State->workspace_.location_ = {hc::storage::LocatorKind::Local, QDir::toNativeSeparators(QDir::homePath()).toStdString()};
}

void CmpPanel::restoreTerminal(int Index)
{
    const auto State = vecTabStates[Index];
    auto* Page = CTerminalPage::Restore(State->workspace_);
    State->pending_ = false;
    State->workspace_.view_ = {};
    if (!Page) {
        State->tool_ = false;
        restoreTab(Index);
        restoreFileTitle(Index);
        return;
    }
    // 새 셸은 화면에 처음 보일 때 페이지가 스스로 연다.
    State->QuickView = Page;
    Page->ApplyColorScheme(TyStColorSchemeMgr::GetInstance()->Current());
    connect(Page, &CViewT::sig_NotifyViewActivated, this, &CmpPanel::sig_NotifyPanelActivated);
    bindTerminal(Page);
    replacePage(Index, Page);
    ui.tabWidget->setTabText(Index, Page->Name());
    ui.tabWidget->setTabToolTip(Index, Page->Name());
}

void CmpPanel::addFolderTab(bool Show)
{
    hc::workspace::TabState Tab;
    const auto* Page = Terminal();
    const auto State = retrieveFocusState();
    if (Page) Tab.location_ = Page->Folder();
    else if (State && RemotePanel::IsRemote(State->workspace_.location_)) Tab.location_ = State->workspace_.location_;
    else Tab.location_ = {hc::storage::LocatorKind::Local, QDir::toNativeSeparators(QDir::homePath()).toStdString()};
    InsertTab(std::move(Tab), CurrentTabIndex() + 1, Show);
}

CmpPanel::TabWork CmpPanel::DescribeWork(int Index) const
{
    TabWork Result;
    const auto State = vecTabStates.value(Index);
    if( State && isDocument( Index ) )
    {
        if( const auto* Page = Document( Index ) ) Result.unsaved_ = Page->Document()->HasChanges() || !Page->Document()->Known();
        else Result.unsaved_ = State->workspace_.view_.value( "hc.document.dirty" ).toBool(
            !hc::workspace::ViewerSessionOf( State->workspace_ ).isEmpty() );
        return Result;
    }
    if (!State || State->pending_) return Result;
    if (const auto* Page = Terminal(Index)) {
        Result.shell_ = Page->Running();
        Result.lost_ = Page->CurrentState() == CTerminalPage::State::Lost;
        return Result;
    }
    if (const auto* Quick = qobject_cast<const CQuickView*>(State->QuickView)) Result.unsaved_ = Quick->HasChanges();
    else if (const auto* Registry = qobject_cast<const CRegistryDetailView*>(State->QuickView)) Result.unsaved_ = Registry->CaptureDraft().has_value();
    else if (const auto* Environment = qobject_cast<const CEnvironmentDetailView*>(State->QuickView)) Result.unsaved_ = Environment->CaptureDraft().has_value();
    if (const auto* Tags = TagEditor(Index)) Result.unsaved_ |= Tags->CaptureDraft().has_value();
    if (!State->tool_ && !State->SystemView) Result.lost_ = remoteState(Index) == hc::remote::panel::State::Failed;
    return Result;
}

hc::ui::UnsavedItems CmpPanel::UnsavedOf(int Index, bool Cover) const
{
    const auto State = vecTabStates.value(Index);
    hc::ui::UnsavedItems Result;
    if (!State) return Result;
    const auto Add = [&](hc::ui::UnsavedItem Item, const QString& Name) {
        Item.tab_ = State->workspace_.id_;
        Item.name_ = Name;
        Result.append(std::move(Item));
    };
    if (isDocument(Index)) {
        const auto* Page = Document(Index);
        if (Cover) return Result;
        if (!Page) return UnsavedOf(State->workspace_);
        if (DescribeWork(Index).unsaved_) Add(Page->Document()->Content(), Page->Document()->Title());
        return Result;
    }
    const auto AddDraft = [&](const auto* Editor) {
        if (const auto Draft = Editor ? Editor->CaptureDraft() : std::nullopt) Result.append(UnsavedOf(*Draft, State->workspace_.id_));
    };
    if (const auto* Quick = qobject_cast<const CQuickView*>(State->QuickView); Quick && Quick->HasChanges())
        Add(Quick->Content().value_or(hc::ui::UnsavedItem{hc::ui::UnsavedItem::Kind::Document, "tab:" + State->workspace_.id_}), Quick->Title());
    if (!State->pending_) {
        AddDraft(qobject_cast<const CRegistryDetailView*>(State->QuickView));
        AddDraft(qobject_cast<const CEnvironmentDetailView*>(State->QuickView));
        if (!Cover) AddDraft(TagEditor(Index));
    }
    if (!Cover) Result += KeptOf(Index);
    return Result;
}

hc::ui::UnsavedItems CmpPanel::UnsavedOf(const hc::workspace::TabState& Saved)
{
    using namespace hc::workspace;
    hc::ui::UnsavedItems Result;
    if (!HoldsDocument(Saved)) return Result;
    const auto Add = [&](const QString& Session, const hc::storage::Locator& At) {
        TabState Paper;
        Paper.location_ = At;
        Result.append({hc::ui::UnsavedItem::Kind::Session, Session, {}, Saved.id_, PlaceTitle(Paper)});
    };
    const auto Detail = DetailOf(Saved);
    const auto View = Detail["type"] == "document" ? Detail["view"].toObject() : QJsonObject{};
    if (const auto Session = ViewerSessionOf(Saved); !Session.isEmpty()) Add(Session, Saved.location_);
    if (const auto Session = View["session"].toString(); !Session.isEmpty()) Add(Session, DecodeLocation(View["location"].toObject()).value_or(Saved.location_));
    // 보관본을 잃은 탭이다.
    if (Result.isEmpty()) Add("tab:" + Saved.id_, Saved.location_);
    return Result;
}

hc::ui::UnsavedItem CmpPanel::UnsavedOf(const hc::workspace::Draft& Item, const QString& Tab)
{
    // 지문은 값만 본다. 다른 대상의 같은 값과 섞이지 않게 도구와 이름을 붙인다.
    return {hc::ui::UnsavedItem::Kind::Draft, QStringList{Item.key_.kind_, Item.title_, Item.Fingerprint()}.join('|'), {}, Tab, Item.title_};
}

hc::ui::UnsavedItems CmpPanel::KeptOf(int Index) const
{
    return KeepsDocument(Index) ? UnsavedOf(vecTabStates[Index]->workspace_) : hc::ui::UnsavedItems{};
}

int CmpPanel::Rest()
{
    int Count = 0;
    for (int Index = 0; Index < vecTabStates.size(); ++Index) {
        const auto State = vecTabStates[Index];
        if (State->pending_ || State->tool_ || !State->Model || State->QuickView || State->SystemView || State->searchOrigin_) continue;
        auto* Model = static_cast<CFSModel*>(State->Model);
        if (Model->property("hc.restorePending").toBool() || hc::git::IsGit(Model->WorkspaceLocation())) continue;
        auto Saved = captureTabs(Index, true).tabs_;
        if (Saved.size() != 1) continue;
        State->workspace_ = Saved.takeFirst();
        State->pending_ = State->restoreSelection_ = true;
        // 늦게 오는 응답이 놓은 목록을 되살리지 않게 한다.
        Model->setProperty("hc.restoreTicket", QUuid::createUuid().toString());
        Model->setProperty("hc.historyTarget", {});
        Model->SetPlaceholder(State->workspace_.location_, {}, true);
        Model->SetWatchEnabled(false, false);
        applyPendingTitle(Index);
        ++Count;
    }
    return Count;
}

void CmpPanel::Wake()
{
    if (const auto State = retrieveFocusState(); State && State->pending_) on_tabWidget_currentChanged(CurrentTabIndex());
}

QJsonObject CmpPanel::SavedDetail(int Index) const
{
    const auto State = vecTabStates.value(Index);
    return !State || State->pending_ ? QJsonObject{} : hc::workspace::DetailOf(State->workspace_);
}

bool CmpPanel::KeepsDocument(int Index) const
{
    const auto State = vecTabStates.value(Index);
    return State && State->workspace_.provider_ != "hc.document" && hc::workspace::HoldsDocument(State->workspace_);
}

void CmpPanel::KeepDetail(int Index, const QJsonObject& Value)
{
    if (const auto State = vecTabStates.value(Index)) hc::workspace::SetDetail(State->workspace_, Value);
}

QJsonObject CmpPanel::TakeDetail(int Index)
{
    auto Result = SavedDetail(Index);
    if (!Result.isEmpty()) hc::workspace::SetDetail(vecTabStates[Index]->workspace_, {});
    return Result;
}

QString CmpPanel::TakeViewerSession(int Index)
{
    const auto State = vecTabStates.value(Index);
    if (!State || State->pending_) return {};
    auto Result = hc::workspace::ViewerSessionOf(State->workspace_);
    if (!Result.isEmpty()) hc::workspace::SetViewerSession(State->workspace_, {});
    return Result;
}

// 터미널 탭이면 머리 줄을 채우고 true. 파일 탭에서는 '터미널' 단추만 맞춘다.
bool CmpPanel::syncTerminal()
{
    const auto* Page = Terminal();
    const auto Tab = retrieveFocusState();
    const auto* Model = Tab && !Tab->tool_ && !Tab->SystemView ? static_cast<CFSModel*>(Tab->Model) : nullptr;
    const bool Remote = Model && RemotePanel::IsRemote(Model->WorkspaceLocation());
    terminalOpen_->setVisible(Remote);
    terminalOpen_->setEnabled(Remote && remoteState(CurrentTabIndex()) == hc::remote::panel::State::Ready);
    terminalFolder_->setVisible(Page);
    terminalNew_->setVisible(Page);
    if (!Page) return false;
    ui.frmHDR->show();
    path_->parentWidget()->show();
    viewMode_->hide();
    historyButton_->setEnabled(false);
    drive_->setProperty("fm.remote", true);
    drive_->setProperty("fm.computer", RemotePanel::IsPeer(Page->Folder()));
    drive_->setText(Page->Name());
    drive_->update();
    path_->SetBreadcrumbsEnabled(true);
    path_->setTailError(false);
    path_->setFullPath(RemotePanel::Path(Page->Folder()));
    ui.lblVolumeStatus->setText(Page->Header());
    ui.lblVolumeStatus->setToolTip({});
    const auto State = Page->CurrentState();
    remoteDot_->setVisible(State != CTerminalPage::State::Opening);
    const auto Tone = State == CTerminalPage::State::Open ? fm::style::Token::Ok
        : State == CTerminalPage::State::Ended ? fm::style::Token::Fg3 : fm::style::Token::Danger;
    remoteDot_->setPixmap(fm::ui::statusDot(remoteDot_, Tone));
    remoteDot_->setAccessibleName(Page->Header());
    ui.lblStatus->setText(Page->StatusLeft());
    if (status_) {
        status_->setLeftText(Page->StatusLeft());
        status_->setRightText(Page->StatusRight());
        status_->setToolTip({});
    }
    emit sigTerminalChanged();
    return true;
}
