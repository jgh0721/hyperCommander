#pragma once
#include "permissionJobController.hpp"
#include "commonLibs/operations/jobScheduler.hpp"
#include <QString>

namespace hc::filetools {
// Dialogs depend only on this submission/lifetime interface. The concrete
// application controller owns the shared scheduler and background windows.
// A window with this property shows the progress, questions and result of the
// job with this id. The job window and the failure message then stay away.
inline constexpr char HostedJobProperty[] = "hc.jobs.hostedJob";
class RenameJobController {
public:
    virtual ~RenameJobController() = default;
    virtual QObject* RenameOwner() = 0;
    virtual operations::JobScheduler& RenameScheduler() = 0;
    // ShowForeground is false when the caller shows the progress itself.
    virtual storage::Result<operations::JobHandle> SubmitRename(operations::PreparedJob Job, const QString& Label, bool Background = false, bool ShowForeground = true) = 0;
    virtual bool BackgroundRename(const std::string& Id) = 0;
};
}
