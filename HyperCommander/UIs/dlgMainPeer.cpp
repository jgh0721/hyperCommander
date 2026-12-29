#include "stdafx.h"
#include "dlgMain.hpp"

/// UIs
#include "cmpPanel.hpp"
#include "cmpPanelBooks.hpp"
#include "bookService.hpp"
#include "panelSet.hpp"
#include "soloMode.hpp"
#include "workspaceManager.hpp"
#include "workspacePage.hpp"
#include "UniqueLibs/workspace/ui/workspaceModel.hpp"
#include <QToolButton>

/// 고유 라이브러리
#include "UniqueLibs/productDefaults.hpp"
#include "UniqueLibs/settings/appSettings.hpp"
#include "UniqueLibs/remote/linkFailure.hpp"
#include "UniqueLibs/remote/panelSessions.hpp"

/// 외부 라이브러리
#include <fmwidgets/CommandLine.h>

// 다른 PC와 연결이 끊긴 동안의 명령 줄(시안 PeerUpdating). 평소의 안내는 dlgMainTerminal.cpp 가 맡는다.

namespace {
namespace RemotePanel = hc::remote::panel;
using RemotePanel::State;

// 지금 명령을 보낼 수 없는 PC에 있으면 그 이유를 돌려준다.
QString Blocked(const QString& Path)
{
    const auto At = RemotePanel::IsPeer(Path) ? RemotePanel::ParsePath(Path) : std::nullopt;
    if (!At) return {};
    const auto Id = RemotePanel::Id(*At);
    const auto Now = RemotePanel::Sessions::Shared().Status(Id);
    if (Now != State::Updating && Now != State::Retrying && Now != State::Waiting && Now != State::Failed) return {};
    return QMainUI::tr("%1에 다시 연결되면 명령을 실행할 수 있습니다").arg(RemotePanel::PcLabel(Id));
}
}

void QMainUI::initializePeerCommandLine()
{
    RemotePanel::Sessions::Shared().Observe(this, [this](const QString& Key) {
        const auto* Panel = retrieveSrcPanel();
        const auto Path = Panel ? Panel->CommandLinePath() : QString();
        if (!RemotePanel::IsPeer(Path) || Path.section('/', 2, 2) != Key) return;
        syncCommandLine();
        syncPeerCommandLine();
    });
}

void QMainUI::syncPeerCommandLine()
{
    const auto* Panel = retrieveSrcPanel();
    if (!Panel || !commandLine_ || Panel->Terminal()) return;
    if (const auto Reason = Blocked(Panel->CommandLinePath()); !Reason.isEmpty()) commandLine_->lineEdit()->setPlaceholderText(Reason);
}

void QMainUI::syncWindowTitle()
{
    if (!workspaces_ || !workspaces_->Current()) return;
    const auto* Panel = retrieveSrcPanel();
    // 탭을 교체하는 동안 잠깐 드러난 파일 보기는 건너뛰고 마지막 배치만 한 번 반영한다.
    if (commandLine_ && (hc::books::BookService::Existing() || commandLine_->property("hc.booksOnly").toBool()) &&
        !commandLine_->property("hc.booksLayoutPending").toBool()) {
        commandLine_->setProperty("hc.booksLayoutPending",true);
        QTimer::singleShot(0,commandLine_,[this] {
            commandLine_->setProperty("hc.booksLayoutPending",{});
            if (!panels_) return;
            auto Shown = panels_->Shown();
            Shown.removeIf([this](CmpPanel* P) { return !P || (solo_ && solo_->IsHidden(P)) || !P->isVisibleTo(this); });
            if (Shown.isEmpty()) return;
            const bool Only = std::all_of(Shown.cbegin(),Shown.cend(),BookPanel::Active);
            // 같은 배치에서 단축키로 직접 연 명령줄은 유지한다.
            if (commandLine_->property("hc.booksOnly").toBool() == Only) return;
            commandLine_->setProperty("hc.booksOnly",Only);
            const auto General = hc::settings::AppSettings().Read(hc::settings::Section::General).toObject();
            commandLine_->setVisible(!Only && General["showCommandLine"].toBool(hc::defaults::DefaultValue("general/showCommandLine").toBool()));
        });
    }
    // 미리 보기가 창을 모두 쓰면 보는 파일이 제목이다.
    const auto Preview = solo_ ? solo_->PreviewTitle() : QString();
    auto Place = !Preview.isEmpty() ? Preview : Panel ? Panel->TitleText() : QString();
    if (Preview.isEmpty() && BookPanel::Active(Panel)) {
        if (auto* View = BookPanel::Current(Panel)) Place = View->Category();
        const auto Current = Panel->DescribeTab(Panel->CurrentTabIndex()).bookView_.value("hc.book.title").toString();
        if (!Current.isEmpty()) Place = Current;
        const auto* Set = CPanelSet::Owner(Panel);
        auto* Reader = Set ? Set->Target(Panel) : nullptr;
        if (Current.isEmpty() && Reader && Reader->isVisible() && BookPanel::Active(Reader)) {
            const auto Title = Reader->DescribeTab(Reader->CurrentTabIndex()).bookView_.value("hc.book.title").toString();
            if (!Title.isEmpty()) Place = Title;
        }
    }
    if (soloState_ && solo_) {
        auto* Service = hc::books::BookService::Existing();
        const bool Books = Service && BookPanel::Active(Panel);
        if (Books) {
            auto* Note = statusBar()->findChild<QLabel*>("hc.books.folderStatus");
            if (!Note) {
                Note = new QLabel(statusBar());
                Note->setObjectName("hc.books.folderStatus");
                statusBar()->addPermanentWidget(Note);
                connect(Service,&QObject::destroyed,Note,&QObject::deleteLater);
                connect(Service,&hc::books::BookService::settingsChanged,Note,[this] { syncWindowTitle(); });
                connect(Service,&hc::books::BookService::scansChanged,Note,[this] { syncWindowTitle(); });
            }
            const auto Count = Service->Current().folders_.size();
            Note->setText(Service->FolderStatus());
            Note->show();
            soloState_->setProperty("hc.books",true);
            soloState_->setText(!Count ? tr("서적 워크스페이스") : Service->Locations().privateReading_ ? tr("서적 워크스페이스 · 개인 읽기")
                : tr("서적 워크스페이스 · 읽던 위치는 자동으로 저장됩니다"));
        } else if (soloState_->property("hc.books").toBool()) {
            soloState_->setProperty("hc.books",{});
            soloState_->setText(solo_->StatusText());
            if (auto* Note = statusBar()->findChild<QLabel*>("hc.books.folderStatus")) Note->hide();
        }
    }
    const auto Name = QCoreApplication::applicationName();
    const auto Workspace = workspaces_->Current()->Name();
    const bool Detached = !Windows().IsFirst(this);
    const bool Multiple = Detached || Windows().Recent(this);
    auto Caption = Place;
    if (Multiple) Caption = Place.isEmpty() || Place == Workspace ? Workspace : Workspace + " · " + Place;
    setWindowTitle(Caption.isEmpty() ? Name : Caption + " — " + Name);
    if (auto* Close = menuWidget() ? menuWidget()->findChild<QToolButton*>("fm.window.close") : nullptr) {
        const auto Tip = Detached ? hc::ui::workspace::CloseWindowTip(Workspace) : Close->accessibleName();
        if (Close->toolTip() != Tip) Close->setToolTip(Tip);
        Close->setAccessibleDescription(Detached ? Tip : QString());
    }
}

// 적은 명령은 지우지 않는다. 다시 연결되면 그대로 실행할 수 있다.
bool QMainUI::holdPeerCommand(const QString& Command)
{
    const auto* Panel = retrieveSrcPanel();
    const auto Reason = Panel ? Blocked(Panel->CommandLinePath()) : QString();
    if (Reason.isEmpty()) return false;
    statusBar()->showMessage(Reason, 8000);
    commandLine_->lineEdit()->setText(Command);
    return true;
}
