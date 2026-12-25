#pragma once
#include "../storageProviders.hpp"
#include "../nativeWritableStorage.hpp"
#include "commonLibs/remote/storage/write.hpp"

namespace hc::remote
{
    enum class Intent
    {
        Read,
        Write
    };
    struct StorageRoute
    {
        Location locator_;
        std::shared_ptr<storage::IStorageProvider> reader_;
        std::shared_ptr<storage::IWritableStorage> writer_;
        bool caseSensitive_ = false;
        std::shared_ptr<void> session_;
        storage::ProviderCapabilities capabilities_;
    };
    struct Bindings
    {
        std::function<std::optional<Endpoint>(QString)> endpoint_;
        std::function<storage::Result<StorageRoute>(Location, Intent)> bound_;
        std::function<storage::Result<StorageRoute>(Location, Intent, const StorageRoute &)> archive_;
    };
    // Only describes the route. Network work starts at the first provider operation.
    inline storage::Result<StorageRoute> ResolveStorage(Location At, Intent Access, const storage::OperationContext &Context,
                                                        const Bindings &B)
    {
        using namespace storage;
        if (auto Stop = Context.Check({}))
            return *Stop;
        StorageRoute Route{At};
        auto Invalid = storage::Error{ErrorCategory::InvalidRequest, "name.invalid"};
        auto Missing = storage::Error{ErrorCategory::Unavailable, "storage.unbound"};
        auto Text = QString::fromStdString(At.root_);
        bool Remote = Text.startsWith("sftp://", Qt::CaseInsensitive) || Text.startsWith("hc://", Qt::CaseInsensitive);
        if (At.root_.empty() || (At.kind_ != LocatorKind::Archive && !At.nesting_.empty()))
            return Invalid;
        if (Remote && (Uri(At).isEmpty() || (At.kind_ != LocatorKind::Plugin && At.kind_ != LocatorKind::Archive)))
            return Invalid;
        if (At.kind_ == LocatorKind::Local || At.kind_ == LocatorKind::Smb)
        {
            Route.reader_ = MakeNativeReadProvider(At.kind_);
            Route.writer_ = MakeNativeWritableStorage(At.kind_, Route.reader_);
        }
        else if (Remote && (At.kind_ == LocatorKind::Plugin || Text.startsWith("hc://")))
        {
            auto Id = Text.section('/', 2, 2);
            auto Server = B.endpoint_ ? B.endpoint_(Id) : std::nullopt;
            if (Server) Server->peer_ = Text.startsWith("hc://");
            if (!Server || Server->id_ != Id || !Server->client_ || !Server->Owns(At))
                return Missing;
            Route.reader_ = MakeReader(*Server);
            if (At.kind_ == LocatorKind::Plugin) Route.writer_ = MakeWriter(*Server);
            Route.caseSensitive_ = !Server->peer_;
            Route.session_ = Server->client_;
        }
        else if (At.kind_ == LocatorKind::Archive && B.archive_)
        {
            if (At.nesting_.empty())
                return Invalid;
            Location Outer{Remote                    ? LocatorKind::Plugin
                           : Text.startsWith("\\\\") ? LocatorKind::Smb
                                                     : LocatorKind::Local,
                           At.root_};
            auto Container = ResolveStorage(Outer, Intent::Read, Context, B);
            if (!Container.HasValue())
                return Container.Failure();
            auto Mounted = B.archive_(At, Access, Container.Value());
            if (!Mounted.HasValue())
                return Mounted.Failure();
            Route = std::move(Mounted.Value());
        }
        else
        {
            if (!B.bound_)
                return Missing;
            auto Bound = B.bound_(At, Access);
            if (!Bound.HasValue())
                return Bound.Failure();
            Route = std::move(Bound.Value());
        }
        if (!Route.reader_ || Route.locator_ != At)
            return Missing;
        if (Access == Intent::Write && !Route.writer_)
            return storage::Error{ErrorCategory::AccessDenied, "save.denied"};
        Route.capabilities_ = Route.reader_->Capabilities();
        return Route;
    }
} // namespace hc::remote
