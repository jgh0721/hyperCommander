#pragma once
#include "commonLibs/storage/storage.hpp"
#include <QByteArray>
#include <QString>

namespace hc::remote
{
    // Plugin root = ASCII URI, WCX hops = raw relative names. Uri joins them
    // with "!/". Literal ! is escaped. Never persist a display name as identity.
    using Location = storage::Locator;
    bool ValidId(QStringView Id);
    std::optional<Location> Parse(QStringView Input, QByteArray Charset = "UTF-8");
    QString Uri(const Location &Value);
    QString Display(const Location &Value, const QString &Name, QByteArray Charset = "UTF-8", bool Edit = false);
    std::optional<Location> Parent(const Location &Value);
    std::optional<Location> Child(const Location &Value, const QByteArray &Raw);
    // Validate a canonical parent once, and every untrusted leaf individually.
    class DirectoryNames
    {
      public:
        explicit DirectoryNames(const Location &Parent);
        std::optional<Location> Child(const QByteArray &Raw) const;
      private:
        Location parent_;
        QString uri_;
    };
    std::optional<QByteArray> NameBytes(QStringView Input, const QByteArray &Charset);
} // namespace hc::remote
