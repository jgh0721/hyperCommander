#pragma once

/// 모듈

/// UIs
#include "cmpPanel.hpp"
#include "dialogShell.hpp"

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/tabs/tabGroups.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들
class QListWidget;
class QListWidgetItem;
class QRadioButton;
class QStandardItemModel;
class QTreeView;
namespace fm::ui { class SegmentedControl; }

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <functional>
#include <optional>

namespace hc::ui
{
// 묶음에 넣을 수 있는 탭 하나.
struct GroupEntry
{
    bool                    left_ = true;
    hc::workspace::TabState tab_;
    CmpPanel::TabInfo       info_;
    bool                    checked_ = true;
};

// 지금 열린 탭을 이름을 붙여 저장한다.
class TabGroupSaveDialog final : public DialogShell
{
    Q_OBJECT
public:
    // Names 는 이미 있는 묶음의 이름이다. 같은 이름이면 그 묶음을 바꾼다고 알린다.
    TabGroupSaveDialog( const QList<GroupEntry>& Entries, const QStringList& Names, bool LeftActive, QWidget* Parent = nullptr );
    hc::tabs::Group Result() const;

private:
    void filter();
    void validate();
    QList<GroupEntry>         entries_;
    QStringList               names_;
    QLineEdit*                name_ = nullptr;
    fm::ui::SegmentedControl* scope_ = nullptr;
    QListWidget*              list_ = nullptr;
    QRadioButton*             replace_ = nullptr;
};

// 저장한 묶음을 열고, 고치고, 순서를 바꾼다. 확인을 눌러야 저장한다.
class TabGroupsDialog final : public DialogShell
{
    Q_OBJECT
public:
    // Current 는 받은 묶음의 탭을 지금 열린 탭으로 바꿔 돌려준다.
    using TyCurrent = std::function<hc::tabs::Group( hc::tabs::Group )>;
    TabGroupsDialog( const QList<hc::tabs::Group>& Groups, TyCurrent Current, QWidget* Parent = nullptr );
    const QList<hc::tabs::Group>&  Groups() const { return groups_; }
    // '열기'로 닫았으면 그 묶음.
    std::optional<hc::tabs::Group> Opened() const { return opened_; }

protected:
    bool eventFilter( QObject* Object, QEvent* Event ) override;

private:
    int  current() const;
    void fillList( int Choose );
    void showGroup();
    void showRow( int Row );
    void move( int Delta );
    void removeGroup();
    void removeTab();
    void validate();
    QList<hc::tabs::Group>         groups_;
    TyCurrent                      current_;
    std::optional<hc::tabs::Group> opened_;
    QListWidget*                   list_ = nullptr;
    QLineEdit*                     name_ = nullptr;
    QTreeView*                     tabs_ = nullptr;
    QStandardItemModel*            model_ = nullptr;
    QRadioButton *                 add_ = nullptr, *replace_ = nullptr;
    QList<QWidget*>                fields_;
    QPushButton *                  up_ = nullptr, *down_ = nullptr, *delete_ = nullptr, *takeOut_ = nullptr, *open_ = nullptr;
    bool                           filling_ = false;
};
}
