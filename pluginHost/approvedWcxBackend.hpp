#pragma once
#include "hostedArchiveBackend.hpp"

namespace hc::plugins
{
    struct ApprovedWcxOptions
    {
        QString executable_, manifestPath_, binaryPath_;
        PluginApproval approval_;
        HostLimits limits_;
        QString defaultIniPath_;
        storage::PasswordPrompt passwordPrompt_;
        // For readers of image books. A call may ask for less than this, never for more.
        std::optional<storage::ContentCachePolicy> contentCache_ = {};
    };
    // Worker calls share an admitted host until it fails or this backend closes.
    // Listings retain their epoch; final process reaping runs off the GUI thread.
    std::shared_ptr<IArchiveBackend> MakeApprovedWcxBackend(ApprovedWcxOptions Options);
    // Worker-side shutdown after all listing/stream calls have returned.
    void CloseApprovedWcxBackend(const std::shared_ptr<IArchiveBackend>& Backend);
}
