#pragma once
#include "hwpSdiWindow.hpp"
#include "documentWebProcess.hpp"
class QTimer;
namespace hc::document
{
    struct HwpNativeBinding
    {
        quint64 owner_ = 0, generation_ = 0;
        bool operator==(const HwpNativeBinding&) const = default;
    };
    // One-shot read-only adapter. Native runtime pins and leased input are required.
    // Loaded success follows helper FirstFrame. Stop retains the input lease until the helper has
    // confirmed that it holds nothing of the document any more, or until its Job has retired.
    //
    // One helper of an approved runtime stays started after a read-only document closes. It holds no
    // document and serves the next one. It ends after IdleHelperMs, on any failure, above
    // IdleHelperBytes, and with this lifecycle. No helper is ever started ahead of a document.
    class HwpProcessBackend final : public HwpSdiBackend
    {
    public:
        HwpProcessBackend(WebProcessRuntime Runtime, WebProcessLimits Limits, int LoadTimeoutMs = 30000, bool Editable = false);
        ~HwpProcessBackend() override;
        void Load(quint64 Binding, DocumentOperationTicket Ticket, SourceIdentity Source) override;
        void Cancel(quint64 Binding, DocumentOperationTicket Ticket) override;
        void Stop(quint64 Binding) override;
        bool EditorCommand(const QJsonObject& Request) override;
        bool OwnsLoad(quint64 Binding, const DocumentOperationTicket& Ticket, HwpNativeBinding Native) const;
        bool RequestRetirement(quint64 Binding, const DocumentOperationTicket& Ticket,
            HwpNativeBinding Native, const QString& FailureCode = {});
        HwpNativeBinding NativeBinding() const;
        bool IsCurrentBinding(HwpNativeBinding Binding) const;
        void InvalidateBinding(HwpNativeBinding Binding);
        void FocusInput();
        // GUI-thread shutdown gate. Keep processing events until IsDrained().
        // Normal application Quit events are deferred automatically; exit() is not.
        static void InitializeLifecycle();
        // Release the drained QApplication-owned registry before a plugin unload.
        static void ReleaseLifecycle();
        static void RequestShutdown();
        // True without live documents. An idle helper does not count until RequestShutdown ends it.
        static bool IsDrained();
        static constexpr int IdleHelperMs = 90000;
        static constexpr std::uint64_t IdleHelperBytes = 1024ULL * 1024 * 1024;
        // Process id of the idle helper, 0 without one.
        static std::uint32_t IdleHelper();
        static void DiscardIdleHelper();
    protected:
        bool event(QEvent* Event) override;
        void keyPressEvent(QKeyEvent* Event) override;
    private:
        struct Work;
        struct BindingState;
        class Registry;
        std::shared_ptr<BindingState> native_;
        static void run(const std::shared_ptr<Work>& State, WebProcessRuntime Runtime, WebProcessLimits Limits);
        static bool checkRuntime(DocumentWebProcess& Owner, quint32 TimeoutMs, WebProcessError& Error, QString& Code);
        static bool recycle(Work& State, DocumentWebProcess& Owner, bool Used);
        void collect();
        WebProcessRuntime runtime_;
        WebProcessLimits limits_;
        std::shared_ptr<Work> work_;
        QTimer* timer_;
        QJsonObject reportedPosition_;
        quint64 binding_ = 0;
        int loadTimeoutMs_;
        bool editable_ = false;
        quint64 reportedSequence_ = 0;
        bool bound_ = false, loadReported_ = false;
    };
}
