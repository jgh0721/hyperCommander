#pragma once
#include "pipeChannel.hpp"
#include <QJsonObject>
#include <QJsonArray>
#include <mutex>
#include <map>
#include <QTemporaryDir>

namespace hc::plugins
{
    // The foreground session owns enumeration handles. An optional worker
    // only runs negotiated transfers. Both workers finish before unloading.
    class TcDataHostService final
    {
    public:
        TcDataHostService(HMODULE Module, PluginManifest Manifest);
        ~TcDataHostService();
        storage::Result<storage::Unit> Initialize(const QString& Ini);
        storage::Result<QJsonObject> Probe();
        storage::Result<QJsonObject> Handle(WireKind Kind, const QJsonObject& Request, storage::OperationContext Context = {}, bool Background = false);
        int BackgroundFlags() const { return backgroundFlags_; }
    private:
        struct Cursor { HANDLE handle_; WIN32_FIND_DATAW next_; bool end_ = false; QString directory_; };
        storage::Result<QJsonObject> enumerate(const QJsonObject& Request);
        storage::Result<QJsonObject> metadata(const QJsonObject& Request);
        storage::Result<QJsonObject> dispatch(WireKind Kind, const QJsonObject& Request, bool Background = false);
        // Only sanitized LogProc event types and times survive a call.
        std::mutex historyLock_;
        QJsonArray history_;
        int backgroundFlags_ = 0;
        std::unique_ptr<QTemporaryDir> scratch_;
        int number_ = 0;
        HMODULE module_;
        PluginManifest manifest_;
        std::map<int, Cursor> cursors_;
        int nextCursor_ = 1;
    };
}
