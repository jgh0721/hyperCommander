#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/workspace/closedWorkspaces.hpp"
#include "UniqueLibs/workspace/windowPlace.hpp"
#include "UniqueLibs/workspace/ui/workspaceModel.hpp"
#include "UniqueLibs/settings/instanceRequest.hpp"
#include "UniqueLibs/previewDocumentKey.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <memory>
#include <QPointer>
#include <QAbstractNativeEventFilter>

class QMainUI;
namespace hc::ui { struct UnsavedItem; }
class CWorkspaceList;
class CWorkspacePage;
class CWorkspaceDrafts;
class CommandUiBridge;
class QSHChangeNotify;
namespace hc::workspace { class TaskbarMenu; class SessionWriter; }
namespace hc::document { class DocumentTabs; }

// QApplication과 함께 산다. 창을 실제로 다 닫으면 UI 세션만 정리한다.
class CAppWindows final : public QObject, public QAbstractNativeEventFilter
{
    Q_OBJECT
    friend class QMainUI;
public:
    using Request = hc::settings::InstanceRequest::Request;
    static CAppWindows& Ensure();
    static CAppWindows* Existing();
    void SetTaskbar( hc::workspace::TaskbarMenu* Menu );
    QList<QMainUI*> All() const;
    QSHChangeNotify* Shell();
    QMainUI* Recent( const QMainUI* Except = nullptr ) const;
    QMainUI* RequestTarget( QMainUI* Preferred ) const;
    CWorkspacePage* Previous( const QMainUI* Main ) const;
    QMainUI* Showing( const QString& Id ) const;
    QMainUI* Owner( const QObject* Object ) const;
    QMainUI* ShowMain( const Request& Start = {}, QMainUI* Preferred = nullptr );
    // 실패하면 화면을 바꾸지 않고 nullptr을 돌려준다.
    QMainUI* Select( const QString& Id, QMainUI* From, bool Alternate = false );
    QMainUI* Detach( const QString& Id, QMainUI* From, const QPoint* Drop = nullptr );
    QMainUI* Merge( const QString& Id, QMainUI* Target = nullptr );
    QMainUI* GatherAll( QMainUI* Into );
    QMainUI* OpenWindow( QMainUI* From );
    QMainUI* OpenWindow( const QString& Id, QMainUI* From, const hc::workspace::WindowPosition& At, const QByteArray& Geometry );
    bool IsFirst( const QMainUI* Main ) const;
    bool CanDetach( const QString& Id, const QMainUI* From ) const;
    void RetireWindow( QMainUI* Main );
    bool Closing() const;
    bool DeleteShowing( const QString& Id, QMainUI* From, const hc::ui::UnsavedItems& Approved = {} );
    void UndoDelete( const QString& Id, QMainUI* From, const QString& Name );
    using ClosedEntry = hc::ui::workspace::ClosedEntry;
    QMainUI* Reopen( const QString& Token, QMainUI* From );
    void ClearClosed();
    QList<ClosedEntry> ClosedEntries() const;
    bool RequestExit( QMainUI* From = nullptr );
    void Shutdown();
    void HideWindows();
    void Activate( QMainUI* Main );
    void UpdateTaskbar( bool Closing = false );
    CWorkspaceList* List() const { return list_; }
    CWorkspaceDrafts* Drafts() const { return drafts_; }
    hc::workspace::SessionWriter* Writer() const { return writer_; }
    hc::document::DocumentTabs* DocumentsIfCreated() const;
    CommandUiBridge& Commands() const;
    bool ProtectsViewer( const QString& Id ) const;
    void TrimClosed();
    bool nativeEventFilter( const QByteArray&, void*, qintptr* ) override;
signals:
    void windowsChanged();
private:
    void registerWindow( QMainUI* Main );
    void unregisterWindow( QMainUI* Main );
    void setHistory( const QStringList& Values );
    explicit CAppWindows( QObject* Parent );
    static hc::workspace::Workspace blank( const QString& Name );
    CWorkspacePage* replacement( const QMainUI* Main ) const;
    QMainUI* separate( CWorkspacePage* Page, QMainUI* From, const hc::workspace::WindowPosition& At,
                       const QByteArray& Geometry, const QPoint* Drop );
    QMainUI* present( QMainUI* Main, CWorkspacePage* Page );
    void remember( QMainUI* Main );
    bool moving_ = false;
    static void prepareRestore( QMainUI* Main, hc::workspace::Session& Saved, QString& First, bool All, bool New );
    static bool restorePlace( QMainUI* Main );
    void restoreWindows();
    bool eventFilter( QObject* Object, QEvent* Event ) override;
    QList<hc::workspace::WindowState> restore_;
    bool restoreQueued_ = false;
    QList<QPointer<QMainUI>> tray_;
    void startSession( QMainUI* Main );
    hc::workspace::Session captureSession() const;
    void saved();
    void recordUse( QMainUI* Main );
    QStringList used_;
    QList<QPointer<QMainUI>> recent_;
    QPointer<QMainUI> pending_;
    QList<QPointer<QMainUI>> owned_;
    hc::workspace::LoadedSession session_;
    hc::workspace::RecoveryIds retiring_, writing_;
    QVector<hc::workspace::ClosedWorkspace> discarded_;
    qsizetype writingCount_ = 0;
    QStringList history_;
    CWorkspaceList* list_ = nullptr;
    CWorkspaceDrafts* drafts_ = nullptr;
    hc::workspace::SessionWriter* writer_ = nullptr;
    QPointer<hc::workspace::TaskbarMenu> menu_;
    enum class Step { Idle, Asking, Approved, Draining, Committing };
    enum class Reason { Last, Tray, Exit, Update };
    bool localClosing_ = false;
    friend class CWorkspaceDrafts;
    friend class CWorkspaceUi;
    bool answeredClose( const hc::ui::UnsavedItem& Item ) const;
    struct PendingClose;
    QList<std::shared_ptr<PendingClose>> undoClose_;
    bool closeWindow( QMainUI* Main, bool Delete );
    void beginUndo( const std::shared_ptr<PendingClose>& Pending, QMainUI* Target );
    void updateUndo();
    void expireClose( const QString& Token );
    bool finishCloses();
    void captureCloses( hc::workspace::Session& State ) const;
    bool allowClose( QMainUI* Main );
    bool drainClose( QMainUI* Main );
    bool retryClose( quint64 Attempt );
    void abandonClose();
    void closeOthers( QMainUI* Main );
    QSHChangeNotify* shell_ = nullptr;
    QPointer<QMainUI> closing_;
    Step step_ = Step::Idle;
    Reason reason_ = Reason::Last;
    quint64 attempt_ = 0;
    bool retrying_ = false;
    bool ending_ = false, retry_ = false;
};
