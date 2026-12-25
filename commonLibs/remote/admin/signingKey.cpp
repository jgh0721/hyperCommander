#include "stdafx.h"
#include "approval.hpp"

/// 공통 라이브러리
#include "../wire/protocol.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QCryptographicHash>
#include <QScopeGuard>
#include <qt_windows.h>
#include <ncrypt.h>
#include <sddl.h>

namespace hc::remote::admin
{
namespace
{
QByteArray signatureDigest(const QByteArray& Body, const QByteArray& Public)
{
    auto Kid = QCryptographicHash::hash(Public, QCryptographicHash::Sha256);
    auto Protected = Encode({{1, -7}, {4, Kid}});
    auto Structure = QCborValue(QCborArray{QStringLiteral("Signature1"), Protected, QByteArray("HC-Admin/v1"), Body});
    return QCryptographicHash::hash(Structure.toCbor(), QCryptographicHash::Sha256);
}

bool restrictKey(NCRYPT_KEY_HANDLE Key)
{
    DWORD Size{};
    GetTokenInformation(GetCurrentProcessToken(), TokenUser, nullptr, 0, &Size);
    QByteArray User(Size, 0);
    if (!Size || !GetTokenInformation(GetCurrentProcessToken(), TokenUser, User.data(), Size, &Size)) return false;
    LPWSTR Sid{};
    if (!ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(User.data())->User.Sid, &Sid)) return false;
    auto Text = std::wstring(L"D:P(A;;GA;;;") + Sid + L")";
    LocalFree(Sid);
    PSECURITY_DESCRIPTOR Sd{};
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(Text.c_str(), SDDL_REVISION_1, &Sd, &Size))
        return false;
    auto Free = qScopeGuard([&] { LocalFree(Sd); });
    return !NCryptSetProperty(Key, NCRYPT_SECURITY_DESCR_PROPERTY, static_cast<PBYTE>(Sd), Size,
        DACL_SECURITY_INFORMATION | NCRYPT_PERSIST_FLAG | NCRYPT_SILENT_FLAG);
}

PBYTE data(const QByteArray& Bytes)
{
    return reinterpret_cast<PBYTE>(const_cast<char*>(Bytes.constData()));
}
}

SigningKey::~SigningKey()
{
    if (key_) NCryptFreeObject(key_);
    if (provider_) NCryptFreeObject(provider_);
}

bool SigningKey::Remove()
{
    if (!key_ || NCryptDeleteKey(key_, NCRYPT_SILENT_FLAG)) return false;
    key_ = 0;
    return true;
}

bool SigningKey::Open(const QString& Name, bool Create)
{
    if (provider_ || Name.isEmpty() || Name.size() > 100 || Name.contains(QChar::Null)
        || NCryptOpenStorageProvider(&provider_, MS_KEY_STORAGE_PROVIDER, 0)) return false;
    const auto Label = ("HyperCommander.Approval." + Name).toStdWString();
    if (Create) {
        if (NCryptCreatePersistedKey(provider_, &key_, NCRYPT_ECDSA_P256_ALGORITHM, Label.c_str(), 0, 0)) return false;
        DWORD Policy = 0;
        if (NCryptSetProperty(key_, NCRYPT_EXPORT_POLICY_PROPERTY, reinterpret_cast<PBYTE>(&Policy), sizeof Policy, 0)
            || NCryptFinalizeKey(key_, NCRYPT_SILENT_FLAG) || !restrictKey(key_)) {
            Remove();
            return false;
        }
    } else if (NCryptOpenKey(provider_, &key_, Label.c_str(), 0, NCRYPT_SILENT_FLAG)) return false;
    DWORD Policy = 1, Count{};
    if (NCryptGetProperty(key_, NCRYPT_EXPORT_POLICY_PROPERTY, reinterpret_cast<PBYTE>(&Policy), sizeof Policy, &Count, 0)
        || Policy || Public().size() != 72) {
        if (Create) Remove();
        else NCryptFreeObject(std::exchange(key_, 0));
        return false;
    }
    return true;
}

QByteArray SigningKey::Public() const
{
    QByteArray Bytes(72, 0);
    DWORD Count{};
    if (!key_ || NCryptExportKey(key_, 0, BCRYPT_ECCPUBLIC_BLOB, nullptr, data(Bytes), 72, &Count, NCRYPT_SILENT_FLAG)
        || Count != 72 || reinterpret_cast<const BCRYPT_ECCKEY_BLOB*>(Bytes.constData())->dwMagic != BCRYPT_ECDSA_PUBLIC_P256_MAGIC)
        return {};
    return Bytes;
}

Signed SigningKey::Sign(const Challenge& Request, const Job& Confirmed, const Context& Expected) const
{
    if (Request.context_ != Expected || Confirmed != Request.job_ || Public() != Expected.key_) return {};
    Signed Result{Request.Body(), QByteArray(64, 0)};
    if (Result.body_.isEmpty()) return {};
    auto Hash = signatureDigest(Result.body_, Expected.key_);
    DWORD Count{};
    if (NCryptSignHash(key_, nullptr, data(Hash), 32, data(Result.signature_), 64, &Count, NCRYPT_SILENT_FLAG)
        || Count != 64) return {};
    return Result;
}

bool Signed::Verify(const QByteArray& Public) const
{
    if (Public.size() != 72 || signature_.size() != 64 || body_.isEmpty() || body_.size() > MaxBody) return false;
    BCRYPT_ALG_HANDLE Alg{};
    if (BCryptOpenAlgorithmProvider(&Alg, BCRYPT_ECDSA_P256_ALGORITHM, nullptr, 0)) return false;
    auto Close = qScopeGuard([&] { BCryptCloseAlgorithmProvider(Alg, 0); });
    BCRYPT_KEY_HANDLE Key{};
    if (BCryptImportKeyPair(Alg, nullptr, BCRYPT_ECCPUBLIC_BLOB, &Key, data(Public), 72, 0)) return false;
    auto Destroy = qScopeGuard([&] { BCryptDestroyKey(Key); });
    auto Hash = signatureDigest(body_, Public);
    return !BCryptVerifySignature(Key, nullptr, data(Hash), 32, data(signature_), 64, 0);
}
}
