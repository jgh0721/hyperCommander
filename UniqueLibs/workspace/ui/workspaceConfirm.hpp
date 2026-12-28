#pragma once

/// 고유 라이브러리
#include "workspaceModel.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDialog>
#include <QTimer>

class QPushButton;

namespace hc::ui::workspace {
class TextLabel;

// 지우거나 끝내면 끊기는 일 하나.
struct RunningItem {
    enum class Kind { Shell, Copy, Playing, Other, Document };   // Document: 저장하지 않아 사라질 문서나 고치던 값
    Kind     kind_ = Kind::Shell;
    QString  workspace_;            // 워크스페이스 id
    QString  icon_;                 // IconNames() 가운데 하나
    QString  title_, detail_;       // '서버' / '셸 3개 실행 중'
};

// 실행 중인 것이 있는 워크스페이스를 지우기 전에 묻는다. 없으면 묻지 않고 지운 뒤 CUndoLine 을 보인다.
class CWorkspaceDeleteDialog final : public QDialog {
    Q_OBJECT
public:
    CWorkspaceDeleteDialog(const Entry& Value, const QList<RunningItem>& Running, QWidget* Parent = nullptr);
};

// 프로그램을 끝낼 때 끊기는 일이 있으면 한 번에 묻는다.
class CQuitDialog final : public QDialog {
    Q_OBJECT
public:
    explicit CQuitDialog(const QList<RunningItem>& Items, QWidget* Parent = nullptr);

signals:
    // '보기'를 눌렀다. 끝내지 않고 창을 닫은 뒤 알린다.
    void  showRequested(const QString& Workspace);
};

// 상태 줄의 '되돌리기'. 정한 시간이 지나면 expired 를 알리고 숨는다. 마우스를 올리거나 단추에 포커스가 있는 동안에는 기다린다.
class CUndoLine final : public QWidget {
    Q_OBJECT
public:
    static constexpr int Keep = 10000;

    explicit CUndoLine(QWidget* Parent = nullptr);
    // 이미 다른 것이 떠 있으면 그것을 먼저 끝낸다(expired).
    void  Show(const QString& Token, const QString& Text, int Milliseconds = Keep);
    void  Finish();                 // 기다리지 않고 끝낸다. 프로그램을 끝내거나 저장하기 전에 부른다
    bool  IsWaiting() const { return !token_.isEmpty(); }

signals:
    void  undoRequested(const QString& Token);
    void  expired(const QString& Token);

protected:
    void  enterEvent(QEnterEvent* Event) override;
    void  leaveEvent(QEvent* Event) override;
    bool  eventFilter(QObject* Object, QEvent* Event) override;

private:
    void  hold(bool On);

    QString      token_;
    TextLabel*   text_ = nullptr;
    QPushButton* undo_ = nullptr;
    QTimer       timer_;
    int          left_ = 0;
};
}
