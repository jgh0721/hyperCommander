#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QProcess>
#include <QTemporaryDir>
#include "UniqueLibs/indexClient.hpp"

class IndexPropsTests final : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase();
    void framing();
    void access();
    void pages();
    void nativeOptions();
    void snippetServiceRefused();
    void snippetAccess();
    void sdkQueries();
    void revoked();
    void replaced();
    void cleanupTestCase();
private:
    QByteArray read(const QString& Path, const QString& Field = "tag.title");
    QTemporaryDir temp_;
    QString root_, pipe_, file_;
    QProcess daemon_;
};
