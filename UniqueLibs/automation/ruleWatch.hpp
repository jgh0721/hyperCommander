#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QObject>
#include <QStringList>
#include <functional>
#include <QSet>
#include <QTimer>
class QLocalSocket;

namespace hc::rules
{
    class RuleWatch final : public QObject
    {
    public:
        RuleWatch(QString Path,QObject* Parent,std::function<void(QStringList)> Notify);
    private:
        void enqueue(const QStringList& Changes);
        void subscribe();
        QString path_;
        std::function<void(QStringList)> notify_;
        QSet<QString> paths_;
        bool rescan_ = false;
        QTimer debounce_, retry_;
        QLocalSocket* peer_ = nullptr;
    };
}
