#pragma once

/// 모듈
#include "browse.hpp"
#include "UniqueLibs/wcxStorage.hpp"

namespace hc::remote::peer
{
// An archive that cannot be listed tells why, such as a password for its names.
struct RefusedListing final : storage::IEntryCursor
{
    explicit RefusedListing(storage::Error Why) : why_(std::move(Why)) {}
    storage::Task<storage::EntryPage> Next(size_t, storage::OperationContext) override { return storage::Ready<storage::EntryPage>(why_); }
    storage::Error why_;
};

// Caller resolves a trusted HC plug-in and its hosted backend. No DLL name,
// password callback or local path is supplied by the remote request.
inline std::unique_ptr<storage::IEntryCursor> WcxListing(const policy::Resolved& File, const QStringList& Hops,
    storage::OperationContext Context, std::string Plugin, std::shared_ptr<plugins::IArchiveBackend> Backend,
    storage::WcxBackends Parents = {})
{
    if (Hops.isEmpty() || Hops.size() > 8 || !Backend || Parents.size() + 1 != Hops.size()
        || File.stop_.stop_requested() || !File.object_ || File.directory_) return {};
    auto Path = File.actual_;
    if (Path.startsWith("\\\\?\\UNC\\")) Path = "\\\\" + Path.mid(8);
    else if (Path.startsWith("\\\\?\\")) Path.remove(0, 4);
    storage::Locator At{storage::LocatorKind::Archive, Path.toStdString()};
    for (const auto& Hop : Hops) At.nesting_.push_back({"wcx", "/" + Hop.toStdString()});
    auto Root = At;
    Root.nesting_.back().entry_ = "/";
    auto Reader = storage::MakeWcxReadProvider(std::move(Plugin), Root, {}, std::move(Backend), std::move(Parents));
    auto Cursor = Reader->Enumerate(At, Context).get();
    if (File.stop_.stop_requested()) return {};
    if (!Cursor.HasValue()) return std::make_unique<RefusedListing>(Cursor.Failure());
    return std::move(Cursor.Value());
}
}
