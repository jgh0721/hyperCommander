#pragma once
#include "pluginProcess.hpp"
#include "commonLibs/viewer/viewer.hpp"
#include "commonLibs/storage/materializedContent.hpp"
#include <functional>
#include "commonLibs/storage/writableStorage.hpp"

namespace hc::plugins
{
    struct PluginViewerOptions
    {
        QString executable_, manifestPath_, binaryPath_, defaultIniPath_;
        PluginApproval approval_;
        HostLimits limits_;
        QJsonValue applicationRule_;
        std::optional<QString> detectionOverride_;
        std::shared_ptr<storage::IWritableStorage> writer_;
        int flags_ = 0;
        viewer::ViewerPurpose purpose_ = viewer::ViewerPurpose::FullViewer;
        QJsonObject textFont_, video_;
        bool compactPreview_ = false;
        bool followSelection_ = false;
        // How long the first document may stay without progress after the helper accepted it.
        std::chrono::milliseconds initialContentStall_{15000};
        QString sessionId_;
        bool documentTab_ = false;
    };
    struct PluginViewerDetails
    {
        viewer::ViewerSnapshot viewer_;
        HostSnapshot host_;
        // Windows adapter tokens only; never interpreted as memory addresses.
        QString window_, child_;
        bool idle_ = false;
        bool noMatch_ = false;
        bool waitingResponsive_ = false, uiSuspect_ = false, resultUnknown_ = false;
        std::optional<std::size_t> selectedCandidate_;
        struct CandidateFailure { std::size_t index_; storage::Error error_; };
        std::vector<CandidateFailure> candidateFailures_;
        std::uint64_t commandSequence_ = 0;
        // 명령 응답과 문서 상태는 따로 도착한다. 상태까지 확인할 때만 두 순번을 함께 본다.
        std::uint64_t documentStateSequence_ = 0;
        bool HasDocumentState(std::uint64_t Sequence) const
        {
            return commandSequence_ >= Sequence && documentStateSequence_ >= Sequence;
        }
        std::optional<storage::Error> commandError_;
        QString preparationStage_ = "check";
        std::optional<storage::OperationContext::Progress> preparationProgress_;
        bool documentChannel_ = false;
        bool viewerSessions_ = false, networkSessions_ = false, sessionTimeout_ = false;
        // Opt-in local native saving is owned by the plugin, not the document broker.
        bool directOriginal_ = false;
        bool externalArchive_ = false, externalArchiveClosed_ = false, externalArchiveDone_ = false;
        QString externalArchiveDraft_;
        QJsonObject documentState_, documentReply_;
        // First page of a book that is still being taken out of another archive, for the open command frontSequence_.
        QJsonObject frontImage_;
        std::uint64_t frontSequence_ = 0;
    };
    class PluginViewerService;
    struct PluginViewerSelectionPolicy
    {
        bool force_ = false;
        // Only MULTIMEDIA candidates override supported builtin multimedia
        // unless the user explicitly requests forced plugin selection.
        bool builtinMultimedia_ = false;
        // Optional worker-only content probe supplied by the builtin adapter.
        std::function<bool(const storage::EntrySnapshot&, std::span<const std::byte>)> builtinProbe_;
        // How long the input preparation may stay without progress. Calls into the helper do not count.
        std::chrono::milliseconds preparationStall_{30000};
    };
    class HostedViewerSession final : public viewer::IViewerSession
    {
    public:
        ~HostedViewerSession() override;
        viewer::ViewerSnapshot Snapshot() const override;
        // The native presentation is owned by the host, not a decoded document.
        std::shared_ptr<const viewer::ViewerDocument> Document() const override { return {}; }
        std::vector<std::string> Commands() const override;
        void Cancel() override;
        void Close() override;
        void ForceStop();
        PluginViewerDetails Details() const;
        storage::Result<storage::Unit> Resize(std::uint32_t Width, std::uint32_t Height, const QString& MonoFamily = {}, int MonoPx = 0);
        storage::Result<storage::Unit> Focus();
        // Passes a press on the disabled preview (screen pixels) to the viewer window under it. The keyboard stays.
        storage::Result<storage::Unit> Press(int X, int Y, bool Right);
        storage::Result<storage::Unit> SetReturnKey(unsigned Key, unsigned Modifiers, unsigned ReturnMessage, unsigned InteractionMessage);
        // Acceptance queues work; Details reports its completion sequence/error.
        storage::Result<std::uint64_t> SendCommand(int Command, int Parameter);
        storage::Result<std::uint64_t> Search(QString Text, int Flags);
        storage::Result<std::uint64_t> SendDocument(QJsonObject Request);
        // 0: close plugin and inspect, 1: publish saved draft, 2: discard saved draft.
        storage::Result<std::uint64_t> CloseArchive(int Decision = 0);
        struct DocumentInput { std::shared_ptr<storage::IContentSource> source_; std::shared_ptr<storage::IWritableStorage> writer_; QJsonObject video_; QString sessionId_; };
        storage::Result<std::uint64_t> OpenDocuments(std::vector<DocumentInput> Inputs, bool ReplacePrepared = false);
        // A built-in preview accepts another document at any time, also while its first one is still being
        // prepared: the started helper stays and only the input that is no longer wanted is given up.
        bool CanReplace() const;
        // Closes the previewed documents and keeps the helper for the next selection.
        storage::Result<std::uint64_t> ClearPreview();
        // Called on the worker with the session locked whenever Details changed; it may only post an event.
        // Setting it (or clearing it) returns after a running call has ended.
        void SetObserver(std::function<void()> Observer);
    private:
        struct State;
        storage::Result<std::uint64_t> replace(std::vector<DocumentInput> Inputs);
        explicit HostedViewerSession(std::shared_ptr<State> State);
        std::shared_ptr<State> state_;
        friend class PluginViewerService;
    };
    class PluginViewerService final
    {
    public:
        using MaterializerFactory = std::function<storage::Result<std::shared_ptr<storage::IMaterializer>>()>;
        // Factory and every materializer/host operation run on a worker. The
        // owner drains IsIdle before destroying this service on the GUI thread.
        // Service methods use one owner thread; session methods are thread-safe.
        explicit PluginViewerService(MaterializerFactory Factory, std::size_t MaxSessions = 8);
        ~PluginViewerService();
        // 서버 조회 전에 경로와 sessionId로만 복구한다. 이 입력은 원본 저장 권한이 없다.
        static std::shared_ptr<storage::IContentSource> NetworkSessionSource(const QString& Path);
        // Prepare the approved built-in viewer without a content source or document.
        storage::Result<std::shared_ptr<HostedViewerSession>> Prepare(PluginViewerOptions Options, QString ParentWindow,
            std::uint32_t Width, std::uint32_t Height, storage::OperationContext Context = {});
        storage::Result<std::shared_ptr<HostedViewerSession>> Open(PluginViewerOptions Options,
            std::shared_ptr<storage::IContentSource> Source, QString ParentWindow,
            std::uint32_t Width, std::uint32_t Height, storage::OperationContext Context = {});
        storage::Result<std::shared_ptr<HostedViewerSession>> OpenAutomatic(std::vector<PluginViewerOptions> Candidates,
            std::shared_ptr<storage::IContentSource> Source, QString ParentWindow,
            std::uint32_t Width, std::uint32_t Height, PluginViewerSelectionPolicy Policy = {}, storage::OperationContext Context = {});
        void CancelAll();
        bool IsIdle() const;
        void Collect();
    private:
        struct Task;
        storage::Result<std::shared_ptr<HostedViewerSession>> open(std::vector<PluginViewerOptions> Candidates,
            std::optional<PluginViewerSelectionPolicy> Policy, std::shared_ptr<storage::IContentSource> Source,
            QString ParentWindow, std::uint32_t Width, std::uint32_t Height, storage::OperationContext Context, bool Preparing = false);
        static void run(const std::shared_ptr<HostedViewerSession::State>& State, std::vector<PluginViewerOptions> Candidates,
            std::optional<PluginViewerSelectionPolicy> Policy,
            std::shared_ptr<storage::IContentSource> Source, QString ParentWindow,
            MaterializerFactory Factory, storage::OperationContext Context);
        MaterializerFactory factory_;
        std::size_t maxSessions_;
        std::vector<std::unique_ptr<Task>> tasks_;
    };
}
