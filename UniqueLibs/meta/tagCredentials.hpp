#pragma once
#include <QByteArray>
#include <QString>
#include <optional>

namespace hc::meta
{
    // The encrypted envelope is held outside HyperCommander.json.
    class TagCredentials
    {
    public:
        static QByteArray Protect(const QString& Service,const QString& Account,const QByteArray& Token);
        static std::optional<QByteArray> Reveal(const QString& Service,const QString& Account,const QByteArray& Encrypted);
    };
}
