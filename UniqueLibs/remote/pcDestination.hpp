#pragma once

/// 플랫폼/프레임워크 헤더파일
#include <QString>
#include <QObject>
#include <functional>

namespace hc::remote::panel
{
    // 창은 표시 이름만 쓰고 작업 제출은 선택한 PC 식별자를 쓴다.
    struct PcDestination
    {
        QString id_, name_, path_, error_;
        bool same_ = false;
        // SSH 연결의 서버. id_는 연결이고 path_는 '/'로 시작한다. 주소 표시줄과 같이 '이름:/폴더'로 적는다.
        bool server_ = false;
        QString Text() const { return name_.isEmpty() ? path_ : name_ + (server_ ? ':' : ' ') + path_; }
    };
    struct ResolvePc
    {
        std::function<PcDestination(const QString &Input, const QString &Native)> path_;
        std::function<QString(const QString &Id, QObject *Owner, std::function<void()> Refresh)> check_;
    };
}
