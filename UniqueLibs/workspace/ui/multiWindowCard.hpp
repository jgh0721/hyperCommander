#pragma once

/// 고유 라이브러리
#include "UniqueLibs/workspace/workspaceSettings.hpp"

/// 외부 라이브러리
#include <fmwidgets/Card.h>

class QComboBox;
namespace fm::ui { class Switch; }

namespace hc::ui::workspace {
class MultiWindowCard final : public fm::ui::Card {
    Q_OBJECT
public:
    explicit MultiWindowCard(QWidget* Parent = nullptr);
    void Load(const hc::workspace::Settings& Values);
    void Store(hc::workspace::Settings& Values) const;

signals:
    void edited();

private:
    QComboBox* newWindow_;
    QComboBox* bringHere_;
    QComboBox* restore_;
    QComboBox* limit_;
    fm::ui::Switch* remember_;
};
}
