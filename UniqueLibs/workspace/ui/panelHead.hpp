#pragma once

/// 고유 라이브러리
#include "UniqueLibs/workspace/layoutTree.hpp"

/// 외부 라이브러리
#include <fmwidgets/Menu.h>

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDialog>

class QLineEdit;
class QRadioButton;
namespace fm::ui { class PanelTabStrip; }

namespace hc::ui::workspace {
class CPanelHead final : public QWidget {
    Q_OBJECT
public:
    // 아직 붙이지 않은 Bar를 함께 주거나, 단독 모드 줄이 이미 있으면 그 줄 안에 붙인다.
    static CPanelHead* Attach(fm::ui::PanelTabStrip* Strip, QWidget* Bar = nullptr);
    void SetPanel(const QString& GivenName, int Count, bool Target, bool Pinned);
    void BeginRename();
    QSize sizeHint() const override;
signals:
    void renameRequested(const QString& Name);
    void menuRequested(const QPoint& Global);
protected:
    bool eventFilter(QObject*, QEvent*) override;
    void paintEvent(QPaintEvent*) override;
    void mouseDoubleClickEvent(QMouseEvent*) override;
    void contextMenuEvent(QContextMenuEvent*) override;
private:
    explicit CPanelHead(fm::ui::PanelTabStrip* Strip, QWidget* Bar);
    void refresh();
    void resizeEvent(QResizeEvent*) override;
    void placeWidgets();
    void finish(bool Save);
    fm::ui::PanelTabStrip* strip_;
    QWidget* bar_;
    QLineEdit* edit_;
    QAbstractButton* menu_;
    QString name_, badge_;
    bool editing_ = false, pinned_ = false;
};

struct PanelMenuState {
    int count_ = 2;
    bool pinned_ = false, solo_ = false;
    QString rightProblem_, downProblem_, newProblem_, exchangeProblem_;
    QString soloKey_ = QStringLiteral("F11"), swapKey_ = QStringLiteral("Ctrl+Alt+/");
    std::optional<hc::workspace::PanelLayout::Preset> preset_;
    QHash<hc::workspace::PanelLayout::Preset, QString> disabled_;
};

class CPanelMenu final : public fm::ui::Menu {
    Q_OBJECT
public:
    enum class Command { Rename, Pin, SplitRight, SplitDown, Solo, Exchange, Equalize, Detach, Close };
    Q_ENUM(Command)
    explicit CPanelMenu(const PanelMenuState& State, QWidget* Parent = nullptr);
    QMenu* Layouts() const { return layouts_; }
signals:
    void requested(Command Which);
    void layoutRequested(hc::workspace::PanelLayout::Preset Kind);
private:
    QMenu* layouts_ = nullptr;
};

class CPanelCloseDialog final : public QDialog {
    Q_OBJECT
public:
    CPanelCloseDialog(const QString& Workspace, const QString& Panel, int Tabs, const QString& To,
                      QWidget* Parent = nullptr, const QString& MoveProblem = {}, int Shells = 0);
    bool MoveTabs() const;
private:
    QRadioButton* move_;
};

// 패널을 더 나눌 수 없을 때 보이는 안내 띠.
class CSplitNotice final : public QWidget {
    Q_OBJECT
public:
    CSplitNotice(hc::workspace::Edge Where, const QString& Reason, bool CanTryOther, QWidget* Parent = nullptr);
signals:
    void splitRequested(hc::workspace::Edge Where);
protected:
    void paintEvent(QPaintEvent*) override;
};
}
