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
class BackgroundTests final : public QObject
{
    Q_OBJECT
private slots:
    void sessions();
    void resume();
    void watch();
    void lifecycle();
    void receiver();
    void logon();
};
