#pragma once

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QJsonArray>
#include <QJsonObject>
#include <functional>
#include <stop_token>

namespace hc::document::search {
// 다른 PC 가 찾아 보낸 한 묶음. 줄은 {path, relative, line, column, start, length, before, match, after} 이다.
struct RemotePage {
    QJsonArray rows_;
    qint64 files_ = 0, errors_ = 0;
    bool end_ = false, failed_ = false;
    QString message_;
};
// Request["root"] 의 폴더에서 찾는다. Receive 는 Owner 의 스레드에서 받고, 멈추면 더 부르지 않는다.
using RemoteSearch = std::function<void(QObject* Owner, const QJsonObject& Request, std::stop_token Stop, std::function<void(RemotePage)> Receive)>;
}
