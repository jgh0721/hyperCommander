#pragma once

/// 고유 라이브러리
#include "workspaceModel.hpp"

/// 외부 라이브러리
#include <fmwidgets/Menu.h>

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDialog>
#include <QHash>
#include <QPushButton>

class QScrollArea;

namespace hc::ui::workspace {
enum class SendMode { Move, Follow, Copy };

struct DestinationOptions {
    QString workspace_, panel_;       // 출발. 비우면 current_인 워크스페이스와 그 활성 패널
    QString title_;
    bool folder_ = false;             // 복사 대화 상자의 폴더 선택. 탭 개수 제한을 적용하지 않는다
    QString copyProblem_, newProblem_;
    // 마지막 폴더를 아는 쪽에서 지정한다. 값이 없으면 활성 폴더 탭을 쓰며 도구 화면의 위치는 쓰지 않는다.
    QHash<QString, QHash<QString, QString>> folders_;
    QHash<QString, QHash<QString, QString>> blocked_; // 읽기 전용 대상의 이유
};

class CTabSendDialog final : public QDialog {
    Q_OBJECT
public:
    CTabSendDialog(const QList<Entry>& Entries, const DestinationOptions& Options, QWidget* Parent = nullptr);
    void Select(const QString& Workspace, const QString& Panel = {});
signals:
    void selected(const QString& Workspace, const QString& Panel, SendMode Mode);
    void newRequested(SendMode Mode);
protected:
    void keyPressEvent(QKeyEvent*) override;
    void paintEvent(QPaintEvent*) override;
    bool eventFilter(QObject*, QEvent*) override;
private:
    struct Place {
        QAbstractButton* button_;
        QString workspace_, panel_;
        int number_;
        bool preferred_;
    };
    void focus(int Index);
    void choose(int Index, Qt::KeyboardModifiers Modifiers);
    void step(int Key);
    QList<Place> places_;
    DestinationOptions options_;
    QScrollArea* scroll_;
    int index_ = -1;
};

// 탭 메뉴의 '다른 곳으로 보내기' 하위 메뉴. 새 패널은 출발 패널 기준이다.
class CTabSendMenu final : public fm::ui::Menu {
    Q_OBJECT
public:
    CTabSendMenu(const QList<Entry>& Entries, const DestinationOptions& Options, const QString& RightProblem,
                 const QString& DownProblem, QWidget* Parent = nullptr, const QString& Key = QStringLiteral("Ctrl+Alt+Shift+/"));
signals:
    void selected(const QString& Workspace, const QString& Panel, SendMode Mode);
    void splitRequested(Qt::Orientation Orientation, SendMode Mode);
    void newRequested(SendMode Mode);
    void pickerRequested(bool Follow);
};

// 복사 · 이동 창의 대상 패널 줄. 경로가 비어 있으면 호출자가 폴더를 묻는다.
class CCopyTarget final : public QWidget {
    Q_OBJECT
public:
    explicit CCopyTarget(QWidget* Parent = nullptr);
    void SetEntries(const QList<Entry>& Entries, const DestinationOptions& Options = {});
    void SetTarget(const QString& Workspace, const QString& Panel);
    QString Path() const;
signals:
    void selected(const QString& Workspace, const QString& Panel, const QString& Folder);
    void browseRequested();
private:
    void popup();
    void other();
    void pick(const QString& Workspace, const QString& Panel);
    QList<Entry> entries_;
    DestinationOptions options_;
    QString workspace_, panel_;
    QPushButton* button_;
};
}
