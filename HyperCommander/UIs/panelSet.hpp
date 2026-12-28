#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/previewDocumentKey.hpp"
#include "UniqueLibs/workspace/layoutTree.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들
class CmpPanel;
class CPanelTree;
class CQuickView;
class CViewT;
namespace hc::comic { class ComicSession; }

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDeadlineTimer>
#include <QObject>
#include <QPointer>

#include <functional>

// 한 워크스페이스의 패널 목록. 활성 패널과 대상 패널(복사 · 이동 · 빠른 보기가 쓰는 '반대 패널')을 여기 한 곳에서 정한다.
// 패널을 이름이나 왼쪽 · 오른쪽으로 찾지 않는다. 화면 위치가 필요하면 Panels() 의 순서나 PlaceName 을 쓴다.
class CPanelSet : public QObject
{
    Q_OBJECT
    Q_MOC_INCLUDE( "HyperCommander/UIs/cmpPanel.hpp" )
  public:
    // 만들 패널 하나. columnKey_ 는 열 너비와 기본 열 세트를 기억하는 이름이다.
    struct Seat
    {
        QString id_, name_, columnKey_;
    };
    // 열린 빠른 보기. 워크스페이스마다 하나다.
    struct QuickState
    {
        QPointer<CQuickView> view_;
        // 미리 보기가 있는 패널과, 미리 보기가 따라가는 목록의 패널.
        QPointer<CmpPanel>   panel_, source_;
        QString              key_;
    };

    explicit CPanelSet( CPanelTree* Tree, QObject* Parent = nullptr );
    ~CPanelSet() override;

    // Any 가 든 창에서 지금 보이는 워크스페이스의 목록. 없으면 nullptr.
    static CPanelSet*        Of( const QWidget* Any );
    // Any 를 품은 패널이 속한 목록. 숨은 워크스페이스의 패널에서도 자기 목록을 돌려준다.
    static CPanelSet*        Owner( const QWidget* Any );
    // 그 창의 모든 워크스페이스에 있는, 이미 만든 패널(임시 칸 포함). 모두에게 알릴 일에만 쓴다.
    static QList<CmpPanel*>  All( const QWidget* Any );

    // 한 패널에 탭이 Count 개가 되어 배치를 바꿀 수 없을 때 알릴 글.
    static QString           TooManyTabs( int Count );
    // 처음 쓰는 두 패널. 열 설정의 키는 패널이 둘뿐이던 때의 것을 그대로 쓴다.
    static QList<Seat>       FirstSeats();
    // 빈 목록에 패널을 만들어 놓는다. 첫 패널이 활성이다.
    bool                     Create( const hc::workspace::PanelLayout& Layout, const QList<Seat>& Seats );

    // 화면 순서(왼쪽 · 위부터). 임시 칸은 들어 있지 않다.
    QList<CmpPanel*>         Panels() const;
    // 화면 순서에 임시 칸을 더한 것.
    QList<CmpPanel*>         Shown() const;
    int                      Count() const { return int( Panels().size() ); }
    CmpPanel*                At( int Index ) const { return Panels().value( Index ); }
    int                      IndexOf( const CmpPanel* Panel ) const;
    // Inside 를 품은 이 목록의 패널. 메뉴나 대화상자처럼 따로 뜬 창은 패널 안으로 보지 않는다.
    CmpPanel*                PanelOf( const QObject* Inside ) const;

    CmpPanel*                Active() const;
    void                     SetActive( CmpPanel* Panel );
    // 대상 패널: 고정한 패널 → 바로 전에 쓰던 패널 → 가장 길게 맞닿은 패널. From 이 없으면 활성 패널 기준이고 From 자신은
    // 돌려주지 않는다. 패널이 하나뿐이면 nullptr(임시 칸도 대상이 아니다). From 이 임시 칸이면 쓰던 패널이다.
    CmpPanel*                Target( const CmpPanel* From = nullptr ) const;
    // 빠른 보기나 상세를 열 곳. 대상이 없으면 옆에 임시 칸을 만들어 돌려준다. 거기에 아무것도 열지 않으면 곧 없어진다.
    CmpPanel*                TargetOrTemporary( const CmpPanel* From = nullptr );
    CmpPanel*                Temporary() const;
    void                     Pin( CmpPanel* Panel );
    CmpPanel*                Pinned() const;
    // 붙인 이름, 없으면 자리 이름('왼쪽 패널').
    QString                  DisplayName( const CmpPanel* Panel ) const;
    void                     Rename( CmpPanel* Panel, const QString& Name );
    CPanelTree*              Tree() const;
    QuickState&              Quick() { return quick_; }
    const QuickState&        Quick() const { return quick_; }

    // From 을 나눌 수 없는 까닭. 나눌 수 있으면 비어 있다.
    QString                  SplitProblem( const CmpPanel* From, hc::workspace::Edge Where ) const;
    // From 의 Where 쪽 절반에 새 패널을 만든다. 지금 탭의 폴더와 열 설정을 물려받고, 새 패널이 활성이 된다. 안 되면 nullptr.
    CmpPanel*                Split( CmpPanel* From, hc::workspace::Edge Where );
    // 탭을 모두 닫고 패널을 없앤다. 저장하지 않은 내용을 남기겠다고 하거나 마지막 패널이면 false.
    bool                     Close( CmpPanel* Panel );
    // 두 패널의 자리를 바꾼다. 패널 안의 화면과 열 설정은 그대로 따라간다.
    bool                     Exchange( CmpPanel* A, CmpPanel* B );
    // 이 배치로 바꿀 수 없는 까닭. 바꿀 수 있으면 비어 있다.
    QString                  ArrangeProblem( hc::workspace::PanelLayout::Preset Kind ) const;
    // 미리 만든 배치로 바꾼다. 모자라면 만들고, 남으면 그 패널의 탭을 남는 패널로 옮긴다. 저장하지 않은 내용을 남기겠다고 하거나
    // 하나라도 옮기지 못하면 배치와 탭을 그대로 두고 false.
    bool                     Arrange( hc::workspace::PanelLayout::Preset Kind );
    void                     Equalize();
    // 설정에서 정한 배치로 바꾼다. Layout 의 패널 가운데 없는 것은 Seats 대로 홈 폴더를 열어 만들고, Closed 의 패널은 탭을
    // 둘째 값의 패널로 옮긴 뒤(비었으면 닫은 탭으로 남기고) 없앤다. 안 되면 배치와 탭을 그대로 두고 까닭을 돌려준다.
    // Approved 는 이미 버리기로 답한 내용(CmpPanel::UnsavedOf)이다. 그 밖의 것은 닫기 전에 묻는다.
    QString                  Reshape( const hc::workspace::PanelLayout& Layout, const QList<Seat>& Seats, const QList<std::pair<QString, QString>>& Closed,
                                      const hc::ui::UnsavedItems& Approved = {} );
    // Closed 대로 하면 탭까지 닫히는 패널. 그 패널로 먼저 옮기기로 한 패널도 든다.
    static QStringList       Losing( const hc::workspace::PanelLayout& Layout, const QList<std::pair<QString, QString>>& Closed );
    // 저장한 탭을 되살리면 패널마다 스스로 앞에 나선다. Work 가 끝난 뒤 활성 패널과 쓰던 순서를 되돌린다.
    void                     Quietly( const std::function<void()>& Work );
    // 임시 칸을 닫는다. 저장하지 않은 내용을 남기겠다고 하면 false.
    bool                     CloseTemporary();
    // Panel 의 목록이나 화면을 따라가는 다른 패널의 미리 보기와 상세를 닫는다. 저장하지 않은 내용을 남기겠다고 하면 false.
    bool                     CloseFollowers( const CmpPanel* Panel );
    // 빠른 보기에 들어갔거나 고친 문서가 있으면 뷰어의 답을 받아 닫는다(CmpPanel::SettleQuick). 닫지 못하면 그대로 두고 까닭을 돌려준다.
    QString                  SettleQuick( const hc::ui::UnsavedItems& Approved, QDeadlineTimer Until = QDeadlineTimer( 5000 ) );
    // 빠른 보기가 있는 탭이 다른 패널로 갔다.
    void                     QuickMoved( const CViewT* View, CmpPanel* From, CmpPanel* To );

  signals:
    void                     activeChanged( CmpPanel* Panel );
    void                     targetChanged();
    // 패널을 더하거나 뺐거나 순서 · 이름이 바뀌었다.
    void                     panelsChanged();
    void                     panelAdded( CmpPanel* Panel );
    // 없어지기 직전. 받는 쪽은 이 패널을 가리키는 포인터를 놓고, 키 입력이 그 안에 있으면 활성 패널로 옮긴다.
    void                     panelRemoving( CmpPanel* Panel );
    // 나눈 뒤에는 키 입력도 새 패널로 간다. 활성만 바꾸면 창이 다시 활성화될 때 원래 패널로 되돌아간다.
    void                     focusRequested( CmpPanel* Panel );

  private:
    CmpPanel*                make( const Seat& Which );
    // From 의 열 설정을 물려받은 패널을 만들고, 지금 탭의 폴더를 연다.
    CmpPanel*                makeLike( const QString& Id, const CmpPanel* From );
    void                     openLike( CmpPanel* Panel, const CmpPanel* From );
    // 활성 패널을 바꾸고 알린 뒤 배치에서 뺀다. Next 가 비면 임시 칸이다.
    void                     drop( CmpPanel* Panel, const hc::workspace::PanelLayout* Next );
    // 배치를 바꾸기 전에 받은 답. 버리고 닫는 일은 탭을 모두 옮긴 뒤에 한다. 옮기다가 그만두면 아무것도 버리지 않는다.
    struct Answers
    {
        // 버리기로 한 내용(CmpPanel::UnsavedOf).
        hc::ui::UnsavedItems         approved_;
        // 만화 정보에서 버리기로 한 책과 그때의 내용. 그 뒤에 더 고쳤으면 다시 묻는다.
        struct Comic
        {
            std::shared_ptr<hc::comic::ComicSession> session_;
            QStringList                              books_;
            QByteArray                               edits_;
        };
        QList<Comic>                 comics_;
        // 스스로 물어 닫아도 된다고 한 화면.
        QList<QPointer<CQuickView>>  asked_;
    };
    // 앞의 패널에 있는 탭을 살아 있는 채로 뒤의 패널에 모두 옮기고 앞의 패널을 없앤다. 옮긴 뒤에 따라가던 화면과 임시 칸을 닫는다.
    // 못 하면 모두 되돌리고 까닭을 돌려준다.
    QString                  gather( const QList<std::pair<CmpPanel*, CmpPanel*>>& Moves, const Answers& Given );
    // Panel 의 목록이나 화면을 따라가는 다른 패널의 미리 보기와 상세(패널과 탭 id).
    // Moving: 탭은 다른 패널로 옮겨 간다. 상세는 원본 화면을 따라가므로 그대로 두고, Panel 을 덮은 빠른 보기는 닫는다.
    QList<std::pair<CmpPanel*, QString>> followers( const CmpPanel* Panel, bool Moving ) const;
    QList<QPointer<CViewT>>  followerViews( const CmpPanel* Panel, bool Moving ) const;
    // 이미 답을 받은 화면을 닫는다. 구한 뒤에 다른 패널로 옮겨 갔을 수 있으므로 화면으로 찾고, 그 패널이 보이던 탭은 그대로 둔다.
    void                     closeViews( const QList<QPointer<CViewT>>& Views );
    // 그 일로 닫힐 것. cover_ 면 탭은 남고 그것을 덮은 화면만 닫힌다.
    struct Doomed
    {
        CmpPanel* panel_ = nullptr;
        QString   tab_;
        bool      cover_ = false;
    };
    QList<Doomed>           losing( const QList<CmpPanel*>& Moved, const QList<CmpPanel*>& Shut ) const;
    // 탭을 옮길 패널과 탭까지 닫을 패널, 임시 칸에서 사라질 것을 모두 묻는다. 여기서는 닫지 않으므로 그만둬도 문서와 셸이 그대로다.
    // 받은 답을 Given 에 더한다. 남기겠다고 하면 false.
    bool                     confirm( const QList<CmpPanel*>& Moved, const QList<CmpPanel*>& Shut, Answers& Given );
    // 닫을 빠른 보기에 들어갔거나 고친 문서가 있으면 배치를 바꾸기 전에 뷰어의 답을 받아 닫는다. 답을 기다리는 동안 다른 일이
    // 반쯤 옮긴 배치를 보지 않는다. 닫지 못하면 까닭을 돌려준다. Try 는 옮겨지는지 미리 해 보는 일이며, 안 되면 아무것도 버리지 않는다.
    // 기다리는 동안 사라질 탭이 바뀌었으면 그만두고, 더 고친 것이 있으면 다시 묻는다.
    QString                  settle( const QList<CmpPanel*>& Moved, const QList<CmpPanel*>& Shut, Answers& Given, const std::function<QString()>& Try );
    // Wanted 개만 남길 때 남길 패널. 뒤에 있을수록 오래전에 썼다.
    QList<CmpPanel*>         kept( int Wanted ) const;
    void                     checkTemporary();
    void                     notifyTarget();
    bool                     has( const CmpPanel* Panel ) const;

    // 창이 없어질 때는 배치가 먼저 없어진다.
    QPointer<CPanelTree>     tree_;
    QPointer<CmpPanel>       active_, pinned_, temporary_, lastTarget_;
    QList<QPointer<CmpPanel>> recent_;
    QuickState               quick_;
};
