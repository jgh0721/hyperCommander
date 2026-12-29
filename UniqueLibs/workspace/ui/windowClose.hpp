#pragma once

/// UIs
#include "workspaceConfirm.hpp"

namespace hc::ui::workspace {
class SmallButton;

// 분리한 창의 닫기. 저장이 끝나면 처음 넘긴 목록의 같은 자리 번호로 답한다.
class CWindowCloseDialog final : public QDialog {
    Q_OBJECT
public:
    static constexpr int Merge = QDialog::Accepted + 1;
    CWindowCloseDialog(const Entry& Value, const QList<RunningItem>& Items, QWidget* Parent = nullptr);
    void SaveFinished(int Index, bool Ok, const QString& Error = {});

signals:
    void saveRequested(int Index);

private:
    void refresh();
    struct Line {
        QWidget*     row_;
        SmallButton* save_;
        TextLabel*   detail_;
        bool         pending_ = false;
    };
    QList<Line>  lines_;
    QWidget*     list_ = nullptr;
    QPushButton* merge_ = nullptr;
    QPushButton* cancel_ = nullptr;
    QPushButton* close_ = nullptr;
};
}
