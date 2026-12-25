#pragma once
#include "UniqueLibs/packageVerification.hpp"
#include <QByteArray>
#include <QJsonObject>
#include <QMap>
#include <QString>
#include <cstdint>
#include <memory>
#include <optional>
#include <functional>

namespace hc::document
{
    // Best-effort geometry wake only. The helper reads its authenticated parent's
    // current client rectangle; message arguments never supply sizes or authority.
    inline constexpr wchar_t WebSurfaceResizeMessage[] = L"HyperCommander.DocumentWebSurface.Resize.v1";
    enum class WebProcessKind { Rhwp, EpubPrototype, EpubReadOnly };
    struct WebProcessRuntime
    {
        // Supplied only by the trusted built-in package admission layer. This
        // launcher checks pinned bytes; it does not grant package approval.
        QString root_;
        QMap<QString, QByteArray> sha256_; // Relative paths, including the kind's fixed executable.
        // Product callers select inventory admission and supply a native policy pin.
        // Empty pin denies admission. Nullopt retains the explicit trusted-map port
        // used by diagnostic fixtures; never populate maps from adjacent files.
        // Inventory admission and a caller-provided map are mutually exclusive.
        std::optional<QByteArray> approvedInventorySha256_;
        // EpubPrototype uses its own diagnostic manifest/profile and independent
        // pin. It cannot consume an RHWP inventory or authorize a product release.
        WebProcessKind kind_ = WebProcessKind::Rhwp;
        // RHWP helpers only: the page to prepare while the first document is admitted ("hwp", "office",
        // "hwp-edit" or "office-edit"). A hint without authority; empty prepares nothing.
        QString engine_;
    };
    // Trusted native policy supplies the pin. Never reads adjacent metadata to grant approval.
    // Empty pin remains an explicit denial; the runtime lives outside shared RHWP/Qt paths.
    WebProcessRuntime MakeProductEpubRuntime(const QString& ApplicationDirectory, const QByteArray& ApprovedInventorySha256);
    // Product entry points use the build-time policy; no runtime/environment pin lookup.
    WebProcessRuntime MakeProductEpubRuntime(const QString& ApplicationDirectory);
    QList<packages::VerificationRequest> ProductWebVerificationRequests(const QString& ApplicationDirectory);
    struct WebProcessLimits
    {
        // Zero delegates process/memory capacity to Windows.
        std::uint32_t processes_ = 0;
        std::uint64_t memoryBytes_ = 0;
        std::uint32_t startupMs_ = 5000;
    };
    // kept_: the request was refused before anything was sent; the connection stays usable.
    struct WebProcessError { QString code_; std::uint32_t native_ = 0; std::optional<std::uint32_t> childExitCode_; bool kept_ = false; };
    // Document a large request belongs to. The helper checks the envelope and the request inside against it.
    struct WebProcessIdentity { QString documentId_; qint64 generation_ = 0; };
    struct WebProcessSnapshot
    {
        std::uint32_t processId_ = 0, activeProcesses_ = 0;
        std::uint64_t peakJobBytes_ = 0;
        // Observed at authenticated Ready, not an authority for future UI commands.
        std::uintptr_t childWindow_ = 0;
        bool running_ = false, authenticated_ = false;
        QJsonObject startupMetrics_;
    };
    // Blocking, serialized worker-side owner. Not a generic plugin capability.
    // UI-restricted callers are rejected rather than escaping their existing Job.
    // Destruction waits for proven retirement. Async callers retain failed-start
    // owners via PendingRetirement so this wait never runs on the GUI thread.
    class DocumentWebProcess final
    {
    public:
        // A nonzero parent is an owner-thread native binding retained by the
        // caller until retirement; raw HWND reuse/rebinding is not supported.
        // On failed startup, an async caller supplies an empty PendingRetirement
        // slot to retain any process whose termination is not yet confirmed.
        static std::unique_ptr<DocumentWebProcess> Start(const WebProcessRuntime& Runtime,
            WebProcessLimits Limits, std::uintptr_t ParentWindow, WebProcessError& Error,
            std::unique_ptr<DocumentWebProcess>* PendingRetirement = nullptr,
            const std::function<bool()>& Cancelled = {});
        ~DocumentWebProcess();
        // With Identity (EPUB helpers only), a request above HostInlineLimit is written to a read-only
        // section for this request alone and the frame carries only the envelope. Without it a request
        // travels inline, up to HostPayloadLimit.
        bool Exchange(const QByteArray& Request, QByteArray& Reply, std::uint32_t TimeoutMs, WebProcessError& Error,
            const WebProcessIdentity* Identity = nullptr);
        WebProcessSnapshot Snapshot() const;
        // Private bytes of every process in the Job now, 0 when they cannot be read.
        std::uint64_t PrivateBytes() const;
        // One read-only EPUB snapshot, duplicated only into this authenticated
        // child. The returned decimal handle is meaningful only in that child.
        QString ShareEpubInput(const QByteArray& Bytes, WebProcessError& Error);
        // A read-only copy for one request (a preview reload). The section lives as long as the
        // helper's handle; this side keeps none. The decimal handle is meaningful only in the child.
        QString SharePayload(const QByteArray& Bytes, WebProcessError& Error);
        // False retains the Job and runtime leases; retry until retirement is proved.
        bool Close(std::uint32_t TimeoutMs = 5000);
        DocumentWebProcess(const DocumentWebProcess&) = delete;
        DocumentWebProcess& operator=(const DocumentWebProcess&) = delete;
    private:
        struct State;
        explicit DocumentWebProcess(std::unique_ptr<State> Value);
        std::unique_ptr<State> state_;
    };
}
