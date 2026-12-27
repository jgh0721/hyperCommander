#pragma once

/// 공통 라이브러리
#include "commonLibs/storage/storage.hpp"
/// 플랫폼/프레임워크 헤더파일
#include <QByteArray>
#include <QString>
#include <map>
#include <mutex>

namespace hc::remote::peer
{
// 다른 PC의 사용자가 알려 준 압축 파일 비밀번호. 그 연결에서만 쓰고 연결이 끝나면 지운다.
// 파일이나 기록에는 남기지 않는다.
class Vault final
{
public:
    // File은 압축 파일의 실제 경로. 빈 비밀번호는 넣어 둔 것을 지운다.
    void Keep(const QByteArray& Session, const QString& File, storage::Password Value);
    void Close(const QByteArray& Session);
    // 알려 준 비밀번호를 먼저 주고, 맞지 않으면 Saved에 차례로 묻는다. 둘 다 없으면 archive-password-required.
    // File은 임시 사본을 고치는 작업에서 원래 압축 파일을 가리킨다.
    static storage::PasswordPrompt Prompt(std::shared_ptr<Vault> Keys, QByteArray Session, QString File,
        storage::PasswordPrompt Saved);
private:
    std::optional<storage::Password> find(const QByteArray& Session, const QString& File) const;
    static QString key(QString File);
    mutable std::mutex mutex_;
    std::map<QByteArray, std::map<QString, storage::Password>> sessions_;
};
}
