#include "stdafx.h"
#include "tagCredentials.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include "commonLibs/system/protectedData.hpp"
#include <QCryptographicHash>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcTagCredentials, "hc.tag.tagCredentials")

namespace hc::meta
{
    namespace {
        QByteArray identity(const QString& Service,const QString& Account)
        {
            if (Service.isEmpty() || Account.isEmpty() || Service.contains(QChar::Null) || Account.contains(QChar::Null)) return {};
            return QCryptographicHash::hash("HyperTag/v1/"+Service.toUtf8()+'\0'+Account.toUtf8(),QCryptographicHash::Sha256);
        }
    }

    QByteArray TagCredentials::Protect(const QString& Service,const QString& Account,const QByteArray& Token)
    {
        auto Body=identity(Service,Account);
        if (Body.isEmpty() || Token.isEmpty() || Token.size()>65536) return {};
        Body.append(Token);
        auto Encrypted=system::ProtectUserData(Body);
        SecureZeroMemory(Body.data(),Body.size());
        return Encrypted;
    }

    std::optional<QByteArray> TagCredentials::Reveal(const QString& Service,const QString& Account,const QByteArray& Encrypted)
    {
        const auto Expected=identity(Service,Account);
        if (Expected.isEmpty() || Encrypted.size()>131072) return {};
        auto Body=system::RevealUserData(Encrypted);
        std::optional<QByteArray> Token;
        if (Body.size()>Expected.size() && Body.startsWith(Expected)) Token=Body.mid(Expected.size());
        if (!Body.isEmpty()) SecureZeroMemory(Body.data(),Body.size());
        return Token;
    }
}
