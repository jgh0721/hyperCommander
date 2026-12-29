#include "stdafx.h"
#include "commandWindow.hpp"

/// 모듈

/// UIs
#include "HyperCommander/UIs/dlgMain.hpp"

/// 기타 헤더파일

/// 고유 라이브러리
#include "commandUiBridge.hpp"
#include "commandUiConfig.hpp"
#include "comic/comicSession.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QAction>
#include <QTimer>
#include <QApplication>
#include <QWidget>
#include <QWindow>

CommandWindow::CommandWindow(QWidget* Main) : QObject(Main), main_(Main) {}

CommandWindow::~CommandWindow() = default;

QAction* CommandWindow::Action(const QString& Id) const
{
    return actions_.value(hc::ui::CommandId(Id));
}

QWidget* CommandWindow::Main() const { return main_; }

CommandWindow* CommandUiBridge::Attach(QWidget* Main)
{
    if (!Main) return nullptr;
    if (auto* Existing = roots_.value(Main).data()) return Existing;
    auto* Window = new CommandWindow(Main);
    windows_.append(Window);
    roots_.insert(Main, Window);
    connect(Window, &QObject::destroyed, this, [this, Main] {
        if (!roots_.value(Main)) roots_.remove(Main);
        windows_.removeIf([](const auto& Item) { return Item.isNull(); });
    });
    return Window;
}

void CommandUiBridge::Detach(QWidget* Main)
{
    const auto Window = roots_.take(Main);
    windows_.removeAll(Window);
    if (!Window) return;
    // 이미 대기열에 들어간 작업과 오디오 알림도 onWindow에서 Main()을 확인한다.
    Window->main_.clear();
    Window->activePanel_.clear();
    Window->commandIndex_ = QPersistentModelIndex{};
    for (auto* Timer : Window->findChildren<QTimer*>(Qt::FindDirectChildrenOnly)) Timer->stop();
}

CommandWindow* CommandUiBridge::For(const QObject* Receiver) const
{
    if (!Receiver) return nullptr;
    for (auto* Parent = Receiver; Parent; Parent = Parent->parent())
        if (auto* Window = roots_.value(Parent).data()) return Window;
    const auto* Widget = qobject_cast<const QWidget*>(Receiver);
    const auto* Handle = Widget ? Widget->window()->windowHandle() : qobject_cast<const QWindow*>(Receiver);
    for (; Handle; Handle = Handle->transientParent())
        for (const auto& Window : windows_)
            if (Window && Window->Main() && Window->Main()->windowHandle() == Handle) return Window;
    return nullptr;
}

CommandWindow* CommandUiBridge::Current() const
{
    // 명시한 창이 닫혔으면 그 명령은 취소한다. 수신자 없는 첫 진입만 포커스를 따른다.
    if (!scopes_.isEmpty()) {
        auto* Window = scopes_.back().window_.data();
        return Window && Window->Main() ? Window : nullptr;
    }
    if (windows_.size() > 1) {
        if (auto* Focus = For(QApplication::focusWidget())) return Focus;
        if (auto* Active = For(QApplication::activeWindow())) return Active;
        if (auto* App = CAppWindows::Existing()) if (auto* Last = For(App->Recent())) return Last;
    }
    for (const auto& Window : windows_) if (Window && Window->Main()) return Window;
    return nullptr;
}

bool CommandUiBridge::ExecuteFrom(const QObject* Receiver, const QString& Id, const QModelIndex& Index)
{
    bool Handled = false;
    RunFrom(Receiver, [&](CommandWindow*) { Handled = ExecuteCommand(Id, Index); });
    return Handled;
}

CommandScope::CommandScope(CommandUiBridge& Bridge, CommandOrigin Origin)
    : bridge_(&Bridge), depth_(Bridge.scopes_.size())
{
    Bridge.scopes_.append(std::move(Origin));
}

CommandScope::~CommandScope()
{
    if (!bridge_) return;
    Q_ASSERT(bridge_->scopes_.size() == depth_ + 1);
    bridge_->scopes_.removeLast();
}
