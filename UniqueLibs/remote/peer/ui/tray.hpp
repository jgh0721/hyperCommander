#pragma once

/// 모듈
#include "../host/model.hpp"
/// 플랫폼/프레임워크 헤더파일
#include <QMenu>

namespace hc::remote::peer::ui
{
// Populate on opening so the menu cannot retain stale session names.
inline QMenu* AddTrayMenu(QMenu* Parent, Model* Host)
{
    if (!Host) return nullptr;
    auto* Menu = Parent->addMenu(QObject::tr("접속 중인 PC"));
    QObject::connect(Menu, &QMenu::aboutToShow, Host, [Menu, Host] {
        Menu->clear();
        const auto& S = Host->state_;
        for (const auto& Pc : S.peers_) {
            if (S.connected_.contains(Pc.id_))
                Menu->addAction(QString(Pc.name_).replace('&', "&&"))->setEnabled(false);
        }
        if (Menu->isEmpty()) Menu->addAction(QObject::tr("접속 중인 PC 없음"))->setEnabled(false);
        Menu->addSeparator();
        auto* Off = Menu->addAction(QObject::tr("접속 허용 끄기"), Host, [Host] {
            if (!Host->apply_) return;
            auto Value = Host->state_.settings_;
            Value.enabled_ = false;
            Host->apply_(Value, {});
        });
        Off->setEnabled(S.settings_.enabled_ && bool(Host->apply_));
    });
    return Menu;
}
}
