#pragma once
#include "commonLibs/meta/metaTypes.hpp"
#include <QHash>
#include <QSet>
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
        std::optional<meta::FileKey> ReadableFile(const QString& Path) const;
        bool Allows(const meta::FileKey& File) const;
        bool Administrator() const;
        QByteArray ContextId() const;
        bool CanList(const QString& Path) { return bool(directory(Path)); }
    private:
        using Handle = std::shared_ptr<void>;
        explicit QueryAccess(Handle Token) : token_(std::move(Token)) {}
        bool readable(HANDLE File, DWORD Right) const;
        Handle directory(const QString& Path);
        Handle token_;
        // 판정에 쓴 폴더 핸들(조상 폴더 재사용). 볼륨 꺼내기 등을 막지 않게 짧게(1초)만 들고 있는다.
        QHash<QString, Handle> parents_;
        ULONGLONG expires_ = 0;
        // 폴더별 판정(목록 권한 여부)과 거부된 경로는 이 요청 동안 기억한다. 일치 행마다 경로를 다시 열지 않게 한다.
        QHash<QString, bool> verdicts_;
        QSet<QString> denied_;
    };
}
