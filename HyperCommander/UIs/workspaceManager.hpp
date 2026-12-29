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
class CWorkspaceList;
class CWorkspacePage;
class QMainWindow;
class QStackedWidget;

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QObject>
#include <QPointer>
#include <QTimer>

#include <functional>
#include <optional>


// 창 하나의 워크스페이스 목록과 전환. 화면(메뉴 줄 단추 · 전환 화면 · 확인 창)은 CWorkspaceUi 가, 창에 딸린 것(제목 · 명령 줄 ·
// 상태 줄)을 바꾸는 일은 메인 창이 신호를 받아 한다.
class CWorkspaceManager : public QObject
{
    Q_OBJECT
    Q_MOC_INCLUDE( "HyperCommander/UIs/workspacePage.hpp" )

  public:
    static constexpr int       MaxWorkspaces = 32;

    CWorkspaceManager( QMainWindow* Window, QStackedWidget* Stack, CWorkspaceList* List = nullptr );
    CWorkspaceList*            List() const { return list_; }
    void                       Attach( CWorkspaceList* List, CWorkspacePage* Page );
    ~CWorkspaceManager() override;

    // 저장한 목록을 받는다. First 의 화면만 만들고 탭은 아직 열지 않는다. First 가 없으면 마지막에 보던 것이다.
    void                       Load( const hc::workspace::Session& Saved, const QString& First = {} );
    // 창이 준비된 뒤 지금 워크스페이스의 탭을 연다.
    void                       Open();
    // 목록과 배치 · 탭을 Into 에 옮긴다. 창 위치처럼 창에 하나뿐인 값은 메인 창이 적는다.
    void                       Capture( hc::workspace::Session& Into ) const;

    CWorkspacePage*            Current() const { return current_; }
    // 바로 전에 쓰던 것. 없으면 nullptr.
    CWorkspacePage*            Previous() const;
    const QList<CWorkspacePage*>& Pages() const;
    int                        Count() const { return int( Pages().size() ); }
    int                        IndexOf( const QString& Id ) const;
    CWorkspacePage*            Find( const QString& Id ) const { return Pages().value( IndexOf( Id ) ); }
    // 모든 워크스페이스의 탭. 되돌리기를 기다리는 것도 들어간다.
    QSet<QString>              TabIds() const;
    // Any 를 품은 워크스페이스. 되돌리기를 기다리는 것은 들어가지 않는다.
    CWorkspacePage*            Owner( const QWidget* Any ) const;

    // 화면만 바꿔 보인다. 셸과 파일 작업은 계속한다. 처음 가는 곳이면 화면을 만든다.
    bool                       Switch( const QString& Id );
    // 끝(또는 At)에 넣는다. id 가 비어 있거나 겹치면 새로 붙인다. 서른두 개가 찼으면 nullptr.
    // Leaving 은 곧 지울 수다. 새것이 생긴 뒤에 지우려면 잠깐 한도를 넘어야 한다.
    CWorkspacePage*            Add( hc::workspace::Workspace Value, int At = -1, int Leaving = 0 );
    // 더 넣을 수 있는 수. 되돌리기를 기다리는 것도 자리를 차지한다.
    int                        Room() const;
    // 배치와 탭을 그대로 가진 새 것. 다른 id 를 붙이고, 열 설정도 따로 쓴다.
    hc::workspace::Workspace   Copy( const QString& Id, const QString& Name ) const;
    void                       SetLook( const QString& Id, const QString& Name, const QString& Icon );
    void                       Reorder( const QStringList& Ids );
    // 목록에서 뺀다. 화면은 Discard 까지 숨겨 두어 셸과 탭을 그대로 되돌릴 수 있다. 마지막 하나는 뺄 수 없다.
    bool                       Remove( const QString& Id );
    bool                       Restore( const QString& Id );
    // 화면을 없앤다. Approved 는 버려도 된다고 답한 내용이다. 들어갔거나 고친 빠른 보기는 Until 까지 뷰어의 답을 기다린다.
    // 닫지 못하면 아무것도 없애지 않고 목록에 되돌린 뒤 까닭을 돌려준다.
    QString                    Discard( const QString& Id, const hc::ui::UnsavedItems& Approved = {}, QDeadlineTimer Until = QDeadlineTimer( 5000 ) );
    // 되돌리기를 기다리는 워크스페이스의 폴더 탭.
    QList<hc::workspace::TabState> RemovedTabs( const QString& Id ) const;
    // 없앤 패널의 탭에서 '닫은 탭 다시 열기'로 되살릴 것. 셸과 문서 세션은 뺀다.
    static QList<hc::workspace::TabState> ClosedTabs( const QList<hc::workspace::Panel>& Panels );
    // 떠날 때 그림을 찍을지(설정). 끄면 찍어 둔 것도 버린다.
    void                       SetPictures( bool On );
    // 이만큼(분) 넘게 숨어 있으면 목록 메모리와 폴더 감시를 놓는다. 0 이면 놓지 않는다.
    void                       SetSleep( int Minutes );
    void                       RestIdle();
    // 놓지 않을 패널. 재생 중인 음악을 고른 패널처럼 목록을 계속 쓰는 곳이다.
    std::function<QString( const CWorkspacePage* )> busyPanel_;

    // 새 워크스페이스의 바탕: 이름 · 그림과 패널들(탭은 부르는 쪽이 채운다).
    static hc::workspace::Workspace Blank( const QString& Name, const QString& Icon, hc::workspace::PanelLayout::Preset Kind );
    static QString             NewId();
    // 배치의 패널 id 를 바꾼다. Panels 의 패널이 한 번씩 나오지 않으면 빈 값.
    static std::optional<hc::workspace::PanelLayout> Renamed( const hc::workspace::PanelLayout& From, const QHash<QString, QString>& Ids, const QStringList& Panels );
    // 이미 쓰는 이름이면 뒤에 번호를 붙인다.
    QString                    FreeName( const QString& Wanted ) const;

    // 마지막 전환에 걸린 시간(마이크로초): 화면을 바꾸기까지와 첫 화면이 그려지기까지.
    qint64                     LastSwitch() const { return switched_; }
    qint64                     LastPaint() const { return painted_; }

  signals:
    // 화면이 생겼다. 받는 쪽은 패널과 단독 모드의 신호를 잇는다. 탭은 아직 비어 있다.
    void                       pageBuilt( CWorkspacePage* Page );
    // 숨기 직전. 메뉴 · 끌기 · 전체 화면처럼 이 화면에 매인 것을 거둔다.
    void                       leaving( CWorkspacePage* Page );
    // 앞에 왔다. 탭을 열거나 키 입력을 옮기기 전이다.
    void                       arrived( CWorkspacePage* Page );
    // 전환을 마쳤다.
    void                       switched( CWorkspacePage* Page );
    // 화면을 없애기 직전.
    void                       pageRemoving( CWorkspacePage* Page );
    // 목록 · 이름 · 순서 · 지금 것이 바뀌었다.
    void                       changed();

  protected:
    bool                       eventFilter( QObject* Object, QEvent* Event ) override;

  private:
    void                       build( CWorkspacePage* Page );
    void                       show( CWorkspacePage* Page );
    void                       focus( CWorkspacePage* Page );

    QMainWindow*               window_;
    QPointer<QStackedWidget>   stack_;
    friend class CWorkspaceList;
    friend class CAppWindows;
    bool switchTo( const QString& Id, bool Moving, CWorkspaceManager* Donor = nullptr );
    void retire();
    CWorkspaceList*            list_;
    CWorkspacePage*            current_ = nullptr;
    QString                    previous_;
    bool                       ready_ = false, switching_ = false;
    QElapsedTimer              clock_;
    qint64                     switched_ = 0, painted_ = 0;
};
