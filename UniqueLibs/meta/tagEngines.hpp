#pragma once
#include <QByteArray>
#include <QString>
#include <memory>

namespace hc::meta
{
    enum class BundledEngine { ExifTool, XmpToolkit };

    // Keep the files read-locked for the entire lifetime of the child process.
    struct EngineLease {
        QString executable_;
        QByteArray sha256_;
        struct Locks;
        std::shared_ptr<Locks> locks_;
        explicit operator bool() const { return bool(locks_); }
    };

    QString EngineVersion(BundledEngine Engine);
    EngineLease AcquireEngine(BundledEngine Engine);
    EngineLease VerifyEngine(BundledEngine Engine,const QString& ProductRoot);
}
