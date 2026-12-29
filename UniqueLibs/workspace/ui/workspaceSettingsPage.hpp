#pragma once

/// 고유 라이브러리
#include "workspaceConfirm.hpp"
#include "workspaceCreateDialog.hpp"
#include "UniqueLibs/previewDocumentKey.hpp"
#include "UniqueLibs/workspace/layoutTree.hpp"
#include "UniqueLibs/workspace/workspaceSettings.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QJsonObject>
#include <QWidget>

#include <functional>
#include <optional>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QHBoxLayout;
class QListWidget;
class QPushButton;
namespace fm::ui { class Card; class ReorderListWidget; class Switch; }

namespace hc::ui::workspace {
class CIconButton;
class LayoutButton;
class MultiWindowCard;
class ListBox;
class TextLabel;
class WorkspacePicture;

struct PanelSetup {
    QString id_, name_;            // name_ 이 비어 있으면 자리 이름을 쓴다
    int     tabs_ = 1;             // 보여 주기만 한다. 새 패널은 1(홈 폴더)
    bool    isNew_ = false;
};
struct WorkspaceSetup {
    QString                       id_, name_, icon_;
    hc::workspace::PanelLayout    layout_;
    QList<PanelSetup>             panels_;
    QString                       target_;            // 언제나 대상인 패널. 없으면 빈 글자
    bool                          fixed_ = false;     // 켤 때 열기: 정한 탭만
    // 이번에 새로 생긴 것. 복제는 source_ 에 바탕의 id 가 있고, 추가는 create_ 가 있다.
    bool                          isNew_ = false;
    QString                       source_;
    std::optional<CreateRequest>  create_;
    QStringList                   made_;               // create_ 의 틀이 처음에 만든 패널의 id. 배치 순서다
    // 닫은 패널. 앞에서부터 차례로 into_ 로 탭을 옮긴다. 빈 글자면 탭도 닫는다. 이번에 만들었다가 닫은 패널은 적지 않는다.
    struct Closed { QString id_, into_; };
    QList<Closed>                 closed_;
};

// 설정 › 파일 패널 › 워크스페이스. 고친 것은 Apply() 를 부를 때까지 이 화면에만 있다.
class CWorkspaceSettingsPage final : public QWidget {
    Q_OBJECT
public:
    static constexpr int MaxTabs = 64;                  // 한 패널에 열 수 있는 탭
    enum class CloseAnswer { Cancel, Move, Close };
    // 탭이 둘 이상인 패널을 닫기 전에 묻는다(패널 화면의 확인 창). 정하지 않으면 묻지 않고 옮긴다.
    using CloseQuestion = std::function<CloseAnswer(const QString& Workspace, const QString& Panel, int Tabs, const QString& Into)>;
    // 워크스페이스나 그 패널을 없애면 끊기는 일과 사라지는 내용을 보이고 묻는다. Panels 가 비면 워크스페이스 전체.
    // 없애기로 하면 그때 있던 저장하지 않은 내용을, 그만두면 빈 값을 돌려준다.
    using LossQuestion = std::function<std::optional<hc::ui::UnsavedItems>(const QString& Workspace, const QStringList& Panels, const QString& Title)>;

    explicit CWorkspaceSettingsPage(QWidget* Parent = nullptr);

    static QString Description();                       // 설정 창의 제목 아래에 적는 글

    // '공통' 카드. 값은 general.workspaces 에 둔다. 다른 버전이 쓴 값이면 보여 주기만 한다.
    void  Load(const QJsonObject& General);
    void  Store(QJsonObject& General) const;
    void  SetDraftCount(int Count);

    void  SetWorkspaces(const QList<WorkspaceSetup>& Items, const QString& Select = {});
    const QList<WorkspaceSetup>& Workspaces() const { return items_; }
    bool  IsChanged() const { return changed_; }        // 목록이나 배치를 고쳤는가
    void  Apply();                                      // 고친 것이 있으면 workspacesApplied 를 알린다
    void  SetCreateOptions(const CreateOptions& Options) { create_ = Options; }
    void  SetLossQuestion(LossQuestion Ask) { loss_ = std::move(Ask); }
    void  SetCloseQuestion(CloseQuestion Ask) { ask_ = std::move(Ask); }
    // 바꿀 수 없는 까닭을 알린다.
    void  SetNotice(std::function<void(const QString& Text)> Show) { notice_ = std::move(Show); }

    // 시험과 부르는 쪽이 함께 쓴다. 고른 워크스페이스에 한다.
    void  SetPreset(hc::workspace::PanelLayout::Preset Kind);
    bool  Split(hc::workspace::Edge Where);
    bool  ClosePanel();
    void  Duplicate();
    bool  Remove();
    void  Add(const CreateRequest& Request);

signals:
    void  edited();                                     // 적용 단추를 켠다
    // Approved: 이 화면에서 버리기로 답한 내용. 그 뒤에 고친 것은 들어 있지 않다.
    void  workspacesApplied(const QList<WorkspaceSetup>& Items, const hc::ui::UnsavedItems& Approved);
    void  draftsClearRequested();                       // '모두 지우기…'. 물어보고 지우는 일은 받는 쪽이 한다

private:
    bool eventFilter(QObject* Watched, QEvent* Event) override;
    int wideWidth_ = 0;
    int fixedWidth_ = 0;
    int listMinimum_ = 0;
    QHBoxLayout* middleRow_ = nullptr;
    QHBoxLayout* listButtons_ = nullptr;
    WorkspaceSetup*       item();
    PanelSetup*           panel();
    QString               panelTitle(const WorkspaceSetup& Item, const PanelSetup& Panel) const;
    void                  fillList(int Select);
    void                  fillStartup();
    void                  showItem();
    void                  showPanels();
    void                  touch();
    QString               freeName(const QString& Wanted) const;
    void                  drop(WorkspaceSetup& Item, const QString& Id, const QString& Into);
    bool                  confirmLoss(const WorkspaceSetup& Item, const QStringList& Panels, const QString& Title);
    bool                  fits(int Tabs);
    void                  addWorkspace();

    QList<WorkspaceSetup> items_;
    QString               chosen_;                      // 고른 패널
    bool                  changed_ = false, filling_ = false, writable_ = true;
    CreateOptions         create_;
    LossQuestion          loss_;
    hc::ui::UnsavedItems  approved_;                    // 버리기로 답한 내용
    CloseQuestion         ask_;
    std::function<void(const QString&)> notice_;

    fm::ui::Card*              listCard_ = nullptr;
    fm::ui::Card*              itemCard_ = nullptr;
    ListBox*                   listBox_ = nullptr;
    fm::ui::ReorderListWidget* list_ = nullptr;
    QPushButton*               remove_ = nullptr;
    QLineEdit*                 name_ = nullptr;
    CIconButton*               icon_ = nullptr;
    LayoutButton*              layout_ = nullptr;
    QPushButton*               right_ = nullptr;
    QPushButton*               down_ = nullptr;
    WorkspacePicture*          picture_ = nullptr;
    ListBox*                   panelBox_ = nullptr;
    QListWidget*               panels_ = nullptr;
    QPushButton*               renamePanel_ = nullptr;
    QPushButton*               closePanel_ = nullptr;
    TextLabel*                 targetLabel_ = nullptr;
    QCheckBox*                 target_ = nullptr;
    QComboBox*                 open_ = nullptr;
    MultiWindowCard*           windows_ = nullptr;
    QWidget*                   common_ = nullptr;
    QComboBox*                 menu_ = nullptr;
    QComboBox*                 startup_ = nullptr;
    fm::ui::Switch*            pictures_ = nullptr;
    QComboBox*                 lastTab_ = nullptr;
    QComboBox*                 sleep_ = nullptr;
    QComboBox*                 drafts_ = nullptr;
    QPushButton*               clearDrafts_ = nullptr;
    QLabel*                    draftsHint_ = nullptr;
    QString                    startupId_ = QStringLiteral("last");
    int                        draftCount_ = 0;
};
}
