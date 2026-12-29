#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/previewDocumentKey.hpp"
#include "UniqueLibs/workspace/draftStore.hpp"
#include "UniqueLibs/workspace/workspaceState.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들
class CmpPanel;
class CPanelSet;
class CWorkspacePage;
class CWorkspaceManager;
class QMainUI;
class QtViewerSurface;
namespace hc::workspace { class DraftKeeper; }

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDeadlineTimer>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QTimer>

#include <functional>
#include <optional>
#include <utility>


// 옆 패널에 연 화면 가운데 끄기 전의 것을 되살릴 것. 원본 탭에 적어 두었다가 그 탭을 다시 볼 때 연다.
// 시스템 도구에서 고치던 값은 DraftKeeper 가 암호화해 따로 두며, 되살려도 저장은 하지 않는다.
// 빠른 보기에서 고치던 문서의 내용은 그 뷰어가 보관한다. 여기에는 파일의 위치와 뷰어가 준 세션 id 만 있다.
class CWorkspaceDrafts : public QObject
{
    Q_OBJECT

  public:
    CWorkspaceDrafts( QMainUI* Main, CWorkspaceManager* Manager );

    // 옆에 연 상세 화면을 원본 탭에 적는다.
    static void            CaptureDetails( const CPanelSet* Set, hc::workspace::Workspace& Into );
    // Source 패널의 지금 탭을 저장할 때 상세가 열려 있던 패널. 없어졌으면 nullptr.
    static CmpPanel*       SavedPlace( const CPanelSet* Set, const CmpPanel* Source );

    // 탭이나 화면이 바뀌었다. 여러 번 불러도 한 번만 훑는다.
    void                   Queue();
    void                   Attach( QMainUI* Main );
    void                   Forget( const QSet<QString>& Tabs );
    void                   SetDays( int Days );
    // 보관한 값의 수. 다른 계정의 값처럼 열 수 없는 것도 센다.
    int                    Count() const;
    void                   Clear();
    // 창을 닫기 전에 부른다. 보관하지 못한 것만 묻는다. 닫지 않겠다고 하면 false.
    bool                   ConfirmClose();
    // Windows 가 끝날 때처럼 물을 수 없을 때. Until 까지 쓰지 못했으면 false.
    bool                   FlushNow( QDeadlineTimer Until );
    // 끝내면 사라지는 값. 모두 보관하면 비어 있다.
    struct LostValue
    {
        QPointer<QWidget>   view_;
        QString             name_;
        hc::ui::UnsavedItem content_;
    };
    QList<LostValue>       Losing();
    // 사라져도 된다고 답한 값. 닫기를 새로 시작하면 비운다. 그 뒤에 고친 것은 다시 묻고, 창이 실제로 닫힐 때까지는 아무것도 버리지 않는다.
    void                   Drop( const QList<LostValue>& Items );
    // 그 워크스페이스에서 아직 다시 열지 않은, 보관해 둔 값과 문서가 있는 탭. Panels 가 있으면 그 패널의 것만.
    // 문서 탭은 보통 패널이 세므로 뺀다. Quitting 이면 아직 화면이 없는 문서 탭도 센다. 그것은 뷰어 쪽에서도 세지 못한다.
    // 한 탭에 둘이 있을 수 있으므로 탭은 TabsOf 로 센다.
    hc::ui::UnsavedItems   Held( const CWorkspacePage* Page, const QStringList& Panels = {}, bool Quitting = false ) const;
    static int             TabsOf( const hc::ui::UnsavedItems& Items );
    // 보관해 두었고 아직 화면이 없는 것. at_ 은 다시 열면 그 값의 상세 화면이 덮을 탭이며 문서와 태그에는 없다.
    struct KeptItem
    {
        QString panel_, tab_, title_, at_;
    };
    QList<KeptItem>        Kept( const CWorkspacePage* Page ) const;
    // 저장하지 않은 문서를 보관해도 되면, 보관을 마친 뒤 부를 일을 돌려준다. 다시 켰을 때 열 자리가 없으면 빈 함수.
    std::function<void()>  Place( const QtViewerSurface* Surface );
    // 뷰어가 물어야 하는 문서가 숨은 워크스페이스에 있으면 그곳으로 간다.
    void                   Reveal( const QtViewerSurface* Surface );
    // 창이 닫힌다. 이 뒤로 없어지는 편집 화면은 사용자가 버린 것이 아니다.
    void                   Finish();
    void                   StopWatching() { closing_ = true; scan_.stop(); }

  signals:
    // 저장할 것이 바뀌었다.
    void                   changed();

  protected:
    bool                   eventFilter( QObject* Object, QEvent* Event ) override;

  private:
    // 보고 있는 편집 화면. watched_ 가 false 면 되살리지 못한 보관본이 따로 남아 있다.
    struct Editor
    {
        hc::workspace::DraftKey key_;
        bool                    watched_ = false, edited_ = false;
    };
    void                   scan();
    // 다시 켜서 되살린 것 가운데 저장하지 않은 것이 있으면 창이 뜬 뒤 한 번 알린다.
    void                   greet();
    // 그 탭이 다시 켰을 때 돌아온다.
    bool                   comesBack( const CWorkspacePage* Page, const QString& Tab ) const;
    void                   followDocument( CPanelSet* Set );
    void                   restoreDocument( CPanelSet* Set, CmpPanel* Panel, int Index, const QJsonObject& Saved );
    void                   restoreDetail( CPanelSet* Set, CmpPanel* Panel );
    void                   restoreDiff( CPanelSet* Set, CmpPanel* Panel, int Index, const QJsonObject& Saved );
    template <class T> void adopt( T* Item, const QString& Kind, const QString& Workspace, const QString& Tab );
    template <class T> void watch( T* Item );
    template <class T> bool keeps( const T* Item, const QString& Tab, const QList<hc::workspace::DraftKey>& Lost ) const;
    // 모든 워크스페이스의 편집 화면과 그 원본 탭에 Visit 을 부른다. false 를 돌려주면 그만둔다.
    template <class F> bool each( F Visit ) const;
    void                   forget( QObject* Item );
    // 다른 워크스페이스에서 옮겨 온 탭이면 key_ 는 아직 옛 워크스페이스다.
    std::optional<hc::workspace::Draft> find( const QString& Kind, const QString& Workspace, const QString& Tab ) const;

    QMainUI*                    main_;
    CWorkspaceManager*          manager_;
    hc::workspace::DraftKeeper* keeper_;
    QTimer                      scan_;
    QHash<QObject*, Editor>     editors_;
    // 기간이 지나 지운 값의 이름과 보관 기간. 그 탭을 열면 알린다.
    QHash<QString, std::pair<hc::workspace::Draft, int>> expired_;
    // 이번에 열어 본 문서 세션. 열지 못한 것은 다음에 켤 때 다시 연다.
    QSet<QString>               opened_;
    // 저장소를 읽는 동안 차이 화면을 기다린 횟수(탭마다).
    QHash<QString, int>         waited_;
    // 이번에 켤 때 되살린, 저장하지 않은 것의 수. 알렸으면 0.
    int                         restored_ = 0;
    int                         days_, unreadable_ = 0;
    bool                        loaded_ = false, closing_ = false, told_ = false;
    // 마지막으로 본 탭. 없어진 탭의 값을 지운다. 보관본을 다 읽기 전에 닫은 탭도 알아보도록 만들 때부터 적는다.
    QSet<QString>               known_;
    // 버려도 된다고 답한 값.
    hc::ui::UnsavedItems        dropped_;
};
