#include "stdafx.h"
#include "cmpPanel.hpp"

/// UIs
#include "Components/terminalPage.hpp"
#include "panelPathBar.hpp"

/// 고유 라이브러리
#include "UniqueLibs/builtInFsModel.hpp"
#include "UniqueLibs/remote/panelSessions.hpp"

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
    Page->Start();
    syncPanelChrome();
    return Page;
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
