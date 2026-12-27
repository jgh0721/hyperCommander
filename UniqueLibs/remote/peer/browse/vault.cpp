#include "stdafx.h"
#include "vault.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QDir>

namespace hc::remote::peer
{
QString Vault::key(QString File)
{
    File = QDir::fromNativeSeparators(File);
    if (File.startsWith("//?/UNC/", Qt::CaseInsensitive)) File = "//" + File.mid(8);
    else if (File.startsWith("//?/")) File.remove(0, 4);
    return File.toCaseFolded();
}

void Vault::Keep(const QByteArray& Session, const QString& File, storage::Password Value)
{
    std::lock_guard Lock(mutex_);
    auto& Items = sessions_[Session];
    Items.erase(key(File));
    if (Value.Value().empty()) return;
    if (Items.size() >= 64) Items.erase(Items.begin());
    Items.emplace(key(File), std::move(Value));
}

void Vault::Close(const QByteArray& Session)
{
    std::lock_guard Lock(mutex_);
    sessions_.erase(Session);
}

std::optional<storage::Password> Vault::find(const QByteArray& Session, const QString& File) const
{
    std::lock_guard Lock(mutex_);
    const auto Items = sessions_.find(Session);
    if (File.isEmpty() || Items == sessions_.end()) return {};
    const auto Item = Items->second.find(key(File));
    if (Item == Items->second.end()) return {};
    return storage::Password(std::string(Item->second.Value()));
}

storage::PasswordPrompt Vault::Prompt(std::shared_ptr<Vault> Keys, QByteArray Session, QString File, storage::PasswordPrompt Saved)
{
    return [Keys = std::move(Keys), Session = std::move(Session), File = std::move(File), Saved = std::move(Saved)](
        const std::string& Archive, unsigned Attempt, const storage::OperationContext& Context) -> storage::Result<storage::Password> {
        const auto Asked = QString::fromStdString(Archive);
        for (const auto& Name : QStringList{Asked, key(Asked) == key(File) ? QString() : File})
            if (auto Known = Keys ? Keys->find(Session, Name) : std::nullopt; Known && !--Attempt) return std::move(*Known);
        if (Saved && Attempt) return Saved(Archive, Attempt, Context);
        return storage::Error{storage::ErrorCategory::AccessDenied, "archive-password-required", {"wcx"}, {}, true};
    };
}
}
