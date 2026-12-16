#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include "ruleRunner.hpp"
#include <QJsonArray>

namespace hc::rules
{
    struct Document
    {
        QJsonArray rows_;
        QJsonObject scope_, schedule_;
        QString lua_;
        static Document Example();
        static std::optional<Document> Read(const QByteArray& Bytes);
        QJsonObject Json() const;
        QString Generate() const;
        bool Generated() const;
        QString Subtitle() const;
        Rule Spec() const;
    };
}
