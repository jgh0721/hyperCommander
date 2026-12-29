#pragma once

/// 고유 라이브러리
#include "workspaceModel.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QPointer>
#include <QRegularExpression>
#include <QWidget>

class QLabel;
class QListView;
class QScrollArea;
class QStandardItemModel;
namespace fm::ui { class Button; }

namespace hc::ui::workspace {
class CWorkspaceButton;
class CardBoard;
class FindEdit;
class HintLine;
class ResultPane;

// 찾는 글을 식으로 바꾼다. 초성, 띄어쓰기를 뺀 글, 조합 중인 글자(ComposingIndex)를 받는다. 비어 있으면 잘못된 식을 돌려준다.
QRegularExpression SearchExpression(const QString& Text, int ComposingIndex = -1);

// 워크스페이스 전환 화면. Owner 의 창 안에 뜨는 판이고 닫히면 스스로 사라진다.
// 자료를 모두 넣고 Open() 을 부른다. 고른 것은 판을 닫은 뒤에 신호로 알린다.
class CWorkspaceSwitcher final : public QWidget {
    Q_OBJECT
public:
    explicit CWorkspaceSwitcher(QWidget* Owner);
    ~CWorkspaceSwitcher() override;

    // 떠 있는 동안 다시 불러도 된다(복사 진행률 같은 표시). 고른 것과 찾는 글은 그대로 둔다.
    void    SetEntries(const QList<Entry>& Entries);
    void    SetFolders(const QList<FolderEntry>& Folders);
    // 바로 전에 쓰던 워크스페이스. 열 때 이 카드를 골라 둔다.
    void    SetPrevious(const QString& Id);
    // 끄면 그림 없이 이름만 늘어놓는다(설정 '전환 화면에 그림 표시').
    void    SetPictures(bool On);
    // 여는 단축키의 표시. 떠 있는 동안 이 키를 다시 누르면 다음 카드로 간다.
    void    SetOverviewKey(const QKeySequence& Key);
    void    SetWindowOptions(WindowOptions Options);
    void    Open();
    // 다음 워크스페이스를 고른다. 끝이면 처음으로 돌아간다.
    void    Next();
    QString Selected() const;          // 고른 워크스페이스. '새 워크스페이스' 카드나 탭 · 폴더를 고르고 있으면 빈 글자
    QRect   PanelRect() const;         // 그림자를 뺀 판의 자리

signals:
    void    badgeRequested(const QString& Id);
    void    switchRequested(const QString& Id);
    void    alternateRequested(const QString& Id);
    void    mergeAllRequested();
    void    reorderRequested(const QString& Id, int Index);
    void    detachAtRequested(const QString& Id, const QPoint& Global);
    void    mergeAtRequested(const QString& Id, CWorkspaceButton* Target);
    void    tabRequested(const QString& WorkspaceId, const QString& PanelId, const QString& TabId);
    void    folderRequested(const QString& Place);
    void    createRequested();
    void    manageRequested();
    void    renameRequested(const QString& Id);
    void    duplicateRequested(const QString& Id);
    void    deleteRequested(const QString& Id);

protected:
    void    keyPressEvent(QKeyEvent* Event) override;
    void    paintEvent(QPaintEvent* Event) override;
    void    mousePressEvent(QMouseEvent* Event) override;

private:
    enum class View { Cards, Names, Found };
    View    view() const;
    bool    key(QKeyEvent* Event);
    void    rebuild();                 // 자료나 찾는 글이 바뀌었을 때
    void    fillList();
    void    arrange();                 // 판의 크기와 자리
    void    choose(int Index);         // 카드. 워크스페이스 수와 같으면 '새 워크스페이스'
    void    moveRow(int Step);
    void    accept(bool Alternate = false, bool BadgeClick = false);
    void    updateHints();
    void    acceptRow(int Row, bool BadgeClick = false);
    void    showRow();
    void    showMenu(const QString& Id, const QPoint& Global);
    int     indexOf(const QString& Id) const;
    template<typename Signal, typename... Values> void finish(Signal What, Values... Data);

    QPointer<QWidget>   owner_;
    QList<Entry>        entries_;
    QList<FolderEntry>  folders_;
    QString             previous_, find_;
    QRegularExpression  query_;
    QKeySequence        overview_;
    WindowOptions       options_;
    bool                pictures_ = true, opened_ = false, done_ = false;
    bool                dragging_ = false;
    int                 chosen_ = 0;
    QSize               frame_;        // 그림자를 뺀 판 크기

    QWidget*            head_ = nullptr;
    FindEdit*           edit_ = nullptr;
    fm::ui::Button*     merge_ = nullptr;
    fm::ui::Button*     manage_ = nullptr;
    QScrollArea*        scroll_ = nullptr;
    CardBoard*          board_ = nullptr;
    QListView*          list_ = nullptr;
    QStandardItemModel* rows_ = nullptr;
    ResultPane*         pane_ = nullptr;
    QLabel*             nothing_ = nullptr;
    HintLine*           hints_ = nullptr;
};
}
