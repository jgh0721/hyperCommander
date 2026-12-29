#pragma once

/// 고유 라이브러리
#include "workspaceModel.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QElapsedTimer>
#include <QKeySequence>
#include <QPointer>
#include <QTimer>
#include <QWidget>

#include <functional>
#include <optional>

class QDropEvent;
class QMenu;
class QPushButton;
namespace fm::ui { class Menu; enum class InputLanguage; }

namespace hc::ui::workspace {
class DropList;
class SegmentButton;
class SingleButton;

// 메뉴 줄의 워크스페이스 단추. 한 곳뿐이고 되살릴 목록도 없으면 숨는다.
class CWorkspaceButton final : public QWidget {
    Q_OBJECT
public:
    static constexpr int DragDelay = 600;      // 끌어온 탭이 이만큼 머무르면 목록을 열고, 이름 위에서 또 머무르면 그곳으로 바꾼다
    static constexpr int WideWindow = 1600;    // 창이 이보다 좁으면 '모두 펼치기'도 단추 하나로 돌아간다

    // TabMime: 끌어온 탭을 알아보는 MIME 이름.
    explicit CWorkspaceButton(const QString& TabMime, QWidget* Parent = nullptr);
    ~CWorkspaceButton() override;

    void  SetEntries(const QList<Entry>& Entries);
    void  SetPrevious(const QString& Id);                  // '바로 전 워크스페이스'가 가리키는 곳. 없으면 흐리게
    void  SetExpanded(bool On);                            // 설정 '메뉴 줄 표시': 모두 펼치기
    // 메뉴 줄에 자리가 모자랄 때 줄이는 순서. Whole: 설정대로, Single: 펼치지 않는다, Compact: 그림과 개수만.
    enum class Form { Whole, Single, Compact };
    void  ShowAs(Form Value);
    int   WidthOf(Form Value) const;                       // 그 모습일 때의 너비. 지금 모습과 상관없이 같은 값이다
    bool  IsExpanded() const { return wide_; }             // 지금 펼쳐 보이는가
    void  SetOverviewKey(const QKeySequence& Key);         // '모두 보기' 옆에 적는 키
    void  OpenMenu();
    void  SetDetachKey(const QKeySequence& Key) { detachKey_ = Key; }
    void  SetWindowKeys(const QKeySequence& Gather, const QKeySequence& Reopen) { gatherKey_ = Gather; reopenKey_ = Reopen; }
    void  SetClosed(const QList<ClosedEntry>& Items);
    void  OpenClosedMenu();

signals:
    void  pictureRequested(const QString& Id, QPixmap* Picture);
    void  switchRequested(const QString& Id);
    void  detachRequested();
    void  mergeAllRequested();
    void  reopenRequested(const QString& Id);
    void  clearClosedRequested();
    void  reorderRequested(const QString& Id, int Index);
    void  detachAtRequested(const QString& Id, const QPoint& Global);
    void  mergeAtRequested(const QString& Id, CWorkspaceButton* Target);
    void  overviewRequested();
    void  createRequested();
    void  renameRequested(const QString& Id);
    void  manageRequested();
    // 놓을 수 있는지 묻는다. 받는 쪽이 바로 *Allowed 를 바꾼다(직접 연결). 아무도 없으면 놓을 수 있다.
    void  dropAsked(const QString& Id, QObject* Source, const QString& Tab, bool Copy, bool* Allowed);
    void  tabDropped(const QString& Id, QObject* Source, bool Copy);
    void  hoverRequested(const QString& Id);

protected:
    bool  eventFilter(QObject* Object, QEvent* Event) override;
    void  showEvent(QShowEvent* Event) override;
    void  dragEnterEvent(QDragEnterEvent* Event) override;
    void  dragMoveEvent(QDragMoveEvent* Event) override;
    void  dragLeaveEvent(QDragLeaveEvent* Event) override;
    void  dropEvent(QDropEvent* Event) override;

private:
    friend class DropList;
    friend class WorkspaceDrag;
    void  setDropActive(bool On);
    const Entry* current() const;
    const Entry* waiting() const;                          // 답을 기다리는 다른 워크스페이스
    void  refresh();
    bool  spreads() const;                                 // 펼치기로 했고 창이 넉넉하다
    void  watchWindow();
    void  openList();
    void  fillClosed(fm::ui::Menu* Menu);
    void  watchDrag(QPushButton* Source);
    void  closeList();
    bool  mayDrop(const QString& Id);
    bool  accepts(const QString& Id, const QDropEvent* Event);
    void  hover(const QString& Id);                        // 끌어온 탭이 그 이름 위에 있다. 빈 글자면 아무 이름도 아니다
    QString segmentAt(const QPoint& At) const;

    QString                tabMime_, previous_, hovered_, tab_;
    QPointer<QObject>      source_;
    bool                   copy_ = false;
    QList<Entry>           entries_;
    QKeySequence           overview_, gatherKey_, reopenKey_;
    QKeySequence           detachKey_ = QKeySequence("Ctrl+Alt+Shift+W");
    QList<ClosedEntry>     recent_;
    bool                   expanded_ = false, wide_ = false;
    Form                   form_ = Form::Whole;
    SingleButton*          single_ = nullptr;
    QWidget*               row_ = nullptr;
    QList<SegmentButton*>  segments_;
    QPointer<QWidget>      window_;
    QPointer<QMenu>        menu_;
    QPointer<DropList>     list_;
    QTimer                 openTimer_, switchTimer_, hideTimer_;
    QElapsedTimer          closed_;
};

// 지금 키 입력을 받는 곳의 한글 · 영문 상태. 보여 주기만 한다. 한국어 자판이 아니면 숨는다.
class CInputStateLabel final : public QWidget {
    Q_OBJECT
public:
    // nullopt: 알 수 없어 마지막 상태를 지킨다. Unknown: 한국어 자판이 아니다.
    using Reader = std::function<std::optional<fm::ui::InputLanguage>()>;

    explicit CInputStateLabel(QWidget* Parent = nullptr);
    void  SetReader(Reader Read);                          // 시험용. 비우면 Windows 상태를 읽는다
    void  Refresh();
    // 포커스가 글자 칸이 아니어도, 다른 프로세스의 터미널 창이어도 읽는다.
    static std::optional<fm::ui::InputLanguage> WindowsState();

signals:
    void  languageChanged();

protected:
    void  paintEvent(QPaintEvent*) override;
    QSize sizeHint() const override { return {32, 32}; }

private:
    Reader                 read_;
    QTimer                 poll_;
    int                    language_ = 0;                  // fm::ui::InputLanguage
};
}
