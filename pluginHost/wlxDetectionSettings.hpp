#pragma once
#include "hostedViewerSession.hpp"
#include <QFileInfo>
#include <QCache>
#include <QDateTime>
#include <mutex>
#include "commonLibs/Qt/sha256.hpp"
#include <qt_windows.h>

namespace hc::plugins {
// A cached result only saves a speculative load or an already refused copy.
// Real windows still require admission, source verification and a fresh ListLoad.
class WlxLoadCache
{
public:
    static QByteArray Key(const PluginViewerOptions& Options, const storage::EntrySnapshot& Entry,
        int Flags, bool DirectOriginal)
    {
        if (!Entry.id_.revision_ || Entry.id_.key_.empty() || Options.approval_.reviewed_.sha256_.empty()) return {};
        auto Data = storage::Serialize(Entry.id_);
        storage::AppendField(Data, storage::Serialize(Entry.locator_));
        storage::AppendField(Data, Entry.name_);
        storage::AppendField(Data, std::to_string(Entry.modifiedUtcMs_));
        storage::AppendField(Data, std::to_string(Entry.size_));
        storage::AppendField(Data, Options.approval_.reviewed_.sha256_);
        storage::AppendField(Data, Options.binaryPath_.toStdString());
        storage::AppendField(Data, Options.defaultIniPath_.toStdString());
        const QFileInfo Ini(Options.defaultIniPath_);
        storage::AppendField(Data, std::to_string(Ini.lastModified().toMSecsSinceEpoch()));
        storage::AppendField(Data, std::to_string(Flags));
        storage::AppendField(Data, DirectOriginal ? "original" : "copy");
        return hc::crypto::Sha256::Hash(QByteArray::fromStdString(Data));
    }
    static std::optional<bool> Lookup(const QByteArray& Key)
    {
        std::lock_guard Lock(mutex_);
        if (auto* Found = results_.object(Key)) return *Found;
        return {};
    }
    static void Remember(const QByteArray& Key, bool Loaded)
    {
        if (Key.isEmpty()) return;
        std::lock_guard Lock(mutex_);
        results_.insert(Key, new bool(Loaded));
    }
private:
    inline static std::mutex mutex_;
    inline static QCache<QByteArray, bool> results_{256};
};

// Worker-only: read the SDK declaration through the already approved host.
inline storage::Result<QString> ReadWlxDetection(const PluginViewerOptions& Options, storage::OperationContext Context = {})
{
    auto Inspected = InspectManifestFile(Options.manifestPath_, Context);
    if (!Inspected.HasValue()) return Inspected.Failure();
    if (Inspected.Value().manifest_.format_ != PluginFormat::Wlx || Options.approval_.reviewed_ != Inspected.Value().manifest_
        || QFileInfo(Options.binaryPath_).canonicalFilePath().compare(Inspected.Value().binaryPath_, Qt::CaseInsensitive) != 0)
        return storage::Error{storage::ErrorCategory::AccessDenied, "plugin-review-required"};
    auto Host = PluginProcess::Start(Options.executable_, Options.manifestPath_, Options.approval_, Options.limits_, Context, Options.defaultIniPath_);
    if (!Host.HasValue()) return Host.Failure();
    auto Probe = Host.Value()->Probe(Context);
    Host.Value()->Close();
    if (!Probe.HasValue()) return Probe.Failure();
    if (Probe.Value()["ansiCodePage"].toInt(-1) != int(GetACP()))
        return storage::Error{storage::ErrorCategory::Unsupported, "wlx-detect-code-page"};
    const auto Decoded = QByteArray::fromBase64Encoding(Probe.Value()["detectStringBytes"].toString().toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
    if (!Decoded) return storage::Error{storage::ErrorCategory::InvalidRequest, "wlx-detect-base64"};
    const auto Text = QString::fromLocal8Bit(Decoded.decoded);
    if (Text.toLocal8Bit() != Decoded.decoded) return storage::Error{storage::ErrorCategory::Unsupported, "wlx-detect-encoding"};
    return Text;
}
}
