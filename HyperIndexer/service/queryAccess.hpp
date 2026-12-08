#pragma once
#include <QHash>
#include <QString>
#include <memory>
#include <QtCore/qt_windows.h>
#include "UniqueLibs/indexSearchWire.hpp"

namespace hc::index::service
{
    class QueryAccess
    {
    public:
        static std::shared_ptr<QueryAccess> Capture(HANDLE Pipe);
        bool Allows(const SearchRow& Row);
        bool Administrator() const;
        QByteArray ContextId() const;
        bool CanList(const QString& Path) { return bool(directory(Path)); }
    private:
        using Handle = std::shared_ptr<void>;
        explicit QueryAccess(Handle Token) : token_(std::move(Token)) {}
        bool readable(HANDLE File, DWORD Right) const;
        Handle directory(const QString& Path);
        Handle token_;
        QHash<QString, Handle> parents_;
        ULONGLONG expires_ = 0;
    };
}
