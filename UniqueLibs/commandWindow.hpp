#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/previewDocumentKey.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <memory>
#include <QHash>
#include <QSet>
#include <QPersistentModelIndex>
#include <QObject>
#include <QPointer>

class CommandUiBridge;
class CmpPanel;
class CFSModel;
class QWidget;
class QAction;
class CWorkspaceUi;
namespace hc::ui { class AudioPopover; class QuickFindController; class UserMenu; }
namespace hc::comic { class ComicHost; class ComicUi; }
namespace hc::recycle { class RecycleUi; }
namespace hc::sys { class SystemCommands; }
namespace hc::registry { class RegistryCommands; }
namespace hc::environment { class EnvironmentCommands; }

class CommandWindow final : public QObject
{
    friend class CommandUiBridge;
    friend class GitPanel;
    friend struct CommandWindowTests;
public:
    ~CommandWindow() override;
    QWidget* Main() const;
    QAction* Action(const QString& Id) const;
    CWorkspaceUi* Workspaces() const { return workspaces_; }

private:
    explicit CommandWindow(QWidget* Main);
    bool initialized_ = false;
    CWorkspaceUi* workspaces_ = nullptr;
    QPointer<QWidget> main_;
    QPointer<CmpPanel> activePanel_;
    std::unique_ptr<hc::comic::ComicHost> comicBridge_;
    hc::comic::ComicUi* comics_ = nullptr;
    hc::recycle::RecycleUi* recycle_ = nullptr;
    QPointer<hc::ui::AudioPopover> audioPopover_;
    hc::ui::QuickFindController* quickFind_ = nullptr;
    QHash<QString, QPointer<QAction>> actions_;
    hc::ui::UserMenu* userMenu_ = nullptr;
    hc::sys::SystemCommands* system_ = nullptr;
    hc::registry::RegistryCommands* registryCommands_ = nullptr;
    hc::environment::EnvironmentCommands* environmentCommands_ = nullptr;
    int functionBarRecycle_ = 0;
    int functionBarKind_ = -2;              // 기능 키 막대가 보이는 보기 종류(-1 파일, 0 프로세스, 1 서비스, 2 레지스트리, 3 환경 변수, 4 터미널, 5 미리 보기 문서)
    QList<hc::ui::DocumentKey> functionBarKeys_;
    QSet<QString> systemDisabled_;          // 시스템 보기 때문에 끈 명령. 파일 보기로 돌아오면 다시 켠다
    QPersistentModelIndex commandIndex_;
};

struct CommandOrigin
{
    QPointer<CommandWindow> window_;
    QPointer<CmpPanel> panel_;
    QPointer<CFSModel> model_;
    QString tab_;
    QString location_;
    bool panelBound_ = false;
    QString workspaceId_, panelId_;
};

// 중첩 이벤트가 다른 창에서 명령을 받아도 돌아올 때 원래 수신자를 복원한다.
class CommandScope final
{
public:
    CommandScope(CommandUiBridge& Bridge, CommandOrigin Origin);
    ~CommandScope();
    Q_DISABLE_COPY_MOVE(CommandScope)
private:
    QPointer<CommandUiBridge> bridge_;
    qsizetype depth_;
};
