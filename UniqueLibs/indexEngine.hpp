#pragma once
#include "settings/appSettings.hpp"
#include <QFileInfo>
#include <QtCore/qt_windows.h>

namespace hc::index
{
    inline QString SearchEngine(const QJsonObject& Search)
    {
        auto Engine = Search.value("indexEngine").toString(Search.value("engine").toString());
        if (Engine == "index" || Engine == "hcindex") return "hcindex";
        return Engine == "everything" ? Engine : QStringLiteral("auto");
    }

    inline QJsonObject SearchOptions()
    {
        return settings::AppSettings().Read(settings::Section::General).toObject()["search"].toObject();
    }

    inline bool CanListParent(const QString& Path, QHash<QString, bool>& Cache)
    {
        const auto Parent = QDir::toNativeSeparators(QFileInfo(Path).absolutePath());
        const auto Found = Cache.constFind(Parent);
        if (Found != Cache.cend()) return Found.value();
        const auto Handle = CreateFileW(reinterpret_cast<LPCWSTR>(Parent.utf16()), FILE_LIST_DIRECTORY,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
        const bool Readable = Handle != INVALID_HANDLE_VALUE;
        if (Readable) CloseHandle(Handle);
        Cache.insert(Parent, Readable);
        return Readable;
    }

    inline QString SearchEngine()
    {
        return SearchEngine(SearchOptions());
    }
}
