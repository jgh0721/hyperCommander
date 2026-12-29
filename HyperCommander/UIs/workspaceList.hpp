#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/previewDocumentKey.hpp"
#include "UniqueLibs/workspace/workspaceState.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QTimer>
#include <QDeadlineTimer>
#include <QPointer>

class CWorkspacePage;
class CWorkspaceManager;
class QMainWindow;
class QStackedWidget;

// 창과 별개로 되돌리기를 기다리는 페이지까지 한 곳에서 소유한다.
class CWorkspaceList final : public QObject
{
    Q_OBJECT
    Q_MOC_INCLUDE( "HyperCommander/UIs/workspacePage.hpp" )
    friend class CWorkspaceManager;
public:
    explicit CWorkspaceList( QObject* Parent );
    ~CWorkspaceList() override;
    void Load( const hc::workspace::Session& Saved, QMainWindow* Window, QStackedWidget* Stack );
    void Capture( hc::workspace::Session& Into ) const;
    const QList<CWorkspacePage*>& Pages() const { return pages_; }
    QList<CWorkspacePage*> LivePages() const;
    int Count() const { return int( pages_.size() ); }
    int Room() const { return 32 - int( pages_.size() + removed_.size() ) - skipped_; }
    int IndexOf( const QString& Id ) const;
    CWorkspacePage* Find( const QString& Id ) const { return pages_.value( IndexOf( Id ) ); }
    CWorkspacePage* Owner( const QWidget* Any ) const;
    CWorkspaceManager* Showing( const CWorkspacePage* Page ) const;
    QSet<QString> TabIds() const;
    void Protect( QSet<QString> Closed, int Skipped );
    bool ProtectedTab( const QString& Tab ) const { return closed_.contains( Tab ); }
    CWorkspacePage* Add( QMainWindow* Window, QStackedWidget* Stack, hc::workspace::Workspace Value, int At, int Leaving );
    hc::workspace::Workspace Copy( const QString& Id, const QString& Name ) const;
    QString FreeName( const QString& Wanted ) const;
    void SetLook( const QString& Id, const QString& Name, const QString& Icon );
    void Reorder( const QStringList& Ids );
    bool Remove( const QString& Id );
    bool Restore( const QString& Id );
    QString Discard( const QString& Id, const hc::ui::UnsavedItems& Approved, QDeadlineTimer Until );
    QList<hc::workspace::TabState> RemovedTabs( const QString& Id ) const;
    void SetPictures( bool On );
    void SetSleep( int Minutes );
    void RestIdle();
signals:
    void changed();
    void pageRemoving( CWorkspacePage* Page );
private:
    struct Removed { CWorkspacePage* page_ = nullptr; int at_ = 0; };
    QList<Removed> removed_;
    QList<CWorkspacePage*> pages_;
    QList<QPointer<CWorkspaceManager>> views_;
    QJsonObject defaults_;
    QSet<QString> closed_;
    int skipped_ = 0;
    bool pictures_ = true;
    QTimer sleep_;
    int sleepMinutes_ = 0;
};
