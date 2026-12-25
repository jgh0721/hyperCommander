#pragma once

/// 모듈
#include "../host/model.hpp"
#include "commonLibs/remote/peer/update.hpp"
/// 플랫폼/프레임워크 헤더파일
#include <QWidget>

namespace hc::remote::peer::ui
{
// Host the notice in the panel while UpdateBand::visible_ is true.
QWidget* UpdateNotice(QWidget* Parent, const UpdateBand& State, std::function<void()> Retry);

// A draft is tied to a specific public key and permission generation.
class Accept final : public QWidget
{
    Q_OBJECT
public:
    Accept(Model* Host, QWidget* Parent);
    ~Accept() override;
    void Commit();
signals:
    void Changed();
private:
    struct Page;
    std::unique_ptr<Page> page_;
};
}
