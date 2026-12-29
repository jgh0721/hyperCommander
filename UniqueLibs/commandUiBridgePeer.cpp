#include "stdafx.h"
#include "commandUiBridge.hpp"

/// 고유 라이브러리
#include "errorPresentation.hpp"
#include "fileJobUi.hpp"
#include "qtMessageDialog.hpp"
#include "remote/peerJobs.hpp"

using namespace hc::storage;

void CommandUiBridge::submitOnPeer(hc::remote::panel::PeerWork Work, const CommandContext& Context, const QString& Title, std::vector<Locator> Affected)
{
    auto Submitted = fileJobs_->Submit(std::move(Work));
    if (!Submitted.HasValue()) { hc::ui::MessageDialog::warning(mainWidget(), Title, hc::ui::ErrorText(Submitted.Failure())); return; }
    affectedLocations_[Submitted.Value().id_] = std::move(Affected);
    rememberJobSelection(Submitted.Value().id_, Context);
}
