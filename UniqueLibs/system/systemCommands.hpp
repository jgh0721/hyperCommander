#pragma once

// 프로세스·서비스 명령(설계 7.5). 브리지가 QAction을 만들고, 실행·활성 상태는 여기서 정한다.
// 동작은 먼저 현재 권한으로 시도하고, 접근이 거부되면 관리자 도우미 세션으로 다시 보낸다.

#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QVariant>
#include <QVector>

#include <functional>

class CmpPanel;
class CSystemView;
class CSystemDetailView;
class CommandUiBridge;
class QMainWindow;
struct ProcessRef;

namespace hc::sys {

class SystemCommands : public QObject
{
    Q_OBJECT
public:
    using PanelAccessor = std::function<CmpPanel*()>;
    SystemCommands( QMainWindow* Main, CommandUiBridge* Bridge, PanelAccessor Active );

    static bool Handles( const QString& Id );
    // Source가 없으면 활성 패널의 시스템 보기를 대상으로 한다. 처리했으면 true.
    bool Execute( const QString& Id, const QVariant& Argument = {}, QObject* Source = nullptr );
    // 활성 패널이 보이는 시스템 보기 종류(0 프로세스, 1 서비스). 없으면 -1.
    int  ActiveKind() const;
    // Ctrl+Q: 반대 패널의 상세 보기를 열거나 닫는다.
    void ToggleDetail();
    bool CloseDetail();
    bool DetailOpen() const { return detail() != nullptr; }
    // Into 가 없으면 대상 패널에 연다. 키 입력은 옮기지 않는다.
    CSystemDetailView* OpenDetail( CSystemView* View, CmpPanel* Into );
    void RefreshState();

private:
    CSystemView* target( QObject* Source ) const;
    // 지금 워크스페이스에 열린 상세 보기.
    CSystemDetailView* detail() const;
    CmpPanel*    panelOf( const QObject* Object ) const;
    // 대상 패널. 패널이 하나뿐이면 nullptr.
    CmpPanel*    opposite( CmpPanel* Panel ) const;
    // 다른 화면을 열 패널. 대상이 없으면 Panel 에 새 탭을 열고 Panel 을 돌려준다. 새 탭도 열 수 없으면 nullptr.
    CmpPanel*    beside( CmpPanel* Panel ) const;
    void         status( const QString& Text ) const;
    void         report( const QString& Title, const QStringList& Failures, const QString& Success ) const;

    void openView( int Kind );
    void openLocation( CSystemView* View, bool NewTab );
    void revealIn( CmpPanel* Panel, const QString& Path, bool NewTab, bool Focus );
    void selectLater( CSystemView* View, std::function<bool( CSystemView* )> Select, int Tries = 40 );

    void terminate( CSystemView* View, bool Tree, bool Restart );
    void suspend( CSystemView* View );
    void priority( CSystemView* View, const QVariant& Argument );
    void efficiency( CSystemView* View );
    void run( CSystemView* View );
    void copyProcess( CSystemView* View, const QVariant& Argument );
    void processProperties( CSystemView* View );

    void serviceControl( CSystemView* View, const QString& Control, QStringList Names = {} );
    void serviceStartType( CSystemView* View, const QVariant& Argument );
    void serviceProperties( CSystemView* View );
    void copyService( CSystemView* View, const QVariant& Argument );
    void startHelper();

    void setFollow( bool Follow, bool Announce = true );
    void followNow();

    QPointer<QMainWindow>       main_;
    CommandUiBridge*            bridge_ = nullptr;
    PanelAccessor               active_;
    bool                        follow_ = false;
    QPointer<CSystemView>       followSource_;
    QMetaObject::Connection     followConnection_;
    QTimer                      followTimer_;
    // 마지막으로 보인 위치와 그것을 보인 패널. 대상이 바뀌면 같은 위치라도 다시 보인다.
    QString                     followShown_;
    QPointer<CmpPanel>          followPanel_;
};

} // namespace hc::sys
