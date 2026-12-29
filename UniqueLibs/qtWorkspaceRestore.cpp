#include "stdafx.h"
#include "UniqueLibs/passwords/passwordUi.hpp"
#include "qtWorkspaceRestore.hpp"
#include "remote/panelLocation.hpp"
#include "builtInFsModel.hpp"
#include "qtPluginHostSettings.hpp"
#include "storageProviders.hpp"
#include "plugin/wfxMount.hpp"
#include "fileContainerOpen.hpp"
#include "pluginHost/hostedDataProviders.hpp"
#include <QtConcurrent>

namespace {
using namespace hc::storage;
class WorkspaceNative final : public nsHC::CFileSystemT {
public:
    WorkspaceNative(const QString& Root, LocatorKind Kind) : CFileSystemT(Root) {
        cate_ = Kind == LocatorKind::Smb ? nsHC::FS_CATE_REMOTE : nsHC::FS_CATE_LOCAL;
        features_ = nsHC::TyEnFSFeatures(nsHC::FS_FEA_LIST) | nsHC::FS_FEA_READABLE | nsHC::FS_FEA_WRITABLE | nsHC::FS_FEA_MOVABLE
            | nsHC::FS_FEA_DELETABLE | nsHC::FS_FEA_RENAMABLE;
        remote_ = Kind == LocatorKind::Smb || GetDriveTypeW(qUtf16Printable(Root + "\\")) == DRIVE_REMOTE;
    }
    bool IsRemote() const override { return remote_; }
private:
    bool remote_;
};
class WorkspaceShell final : public nsHC::CFileSystemT {
public:
    explicit WorkspaceShell(const Locator& Location) : CFileSystemT({}), location_(Location) {
        cate_ = nsHC::FS_CATE_VIRTUAL; features_ = nsHC::FS_FEA_LIST;
        readProvider_ = MakeShellReadProvider(Location.root_);
    }
    Locator ReadLocation(const QString&) const override { return location_; }
private:
    Locator location_;
};
template<class T> std::shared_ptr<T> WorkerOwned(std::shared_ptr<T> Value) {
    auto* Pointer = Value.get();
    return std::shared_ptr<T>(Pointer, [Owner = std::move(Value)](T*) mutable { (void)QtConcurrent::run([Owner = std::move(Owner)] {}); });
}
void NativeRoot(CFSModel* Model, const Locator& Location, const nsHC::TySpFileSystem& Cached) {
    auto Path = QDir::toNativeSeparators(QString::fromStdString(Location.root_));
    const auto Root = Location.kind_ == LocatorKind::Smb ? QString("\\") : Path.left(2);
    Model->SetRoot(Cached && Cached->GetRoot().compare(Root, Qt::CaseInsensitive) == 0
        ? Cached : nsHC::TySpFileSystem(new WorkspaceNative(Root, Location.kind_)));
    Model->SetCurrentPath(Path.mid(Root.size()));
}

// 압축 파일을 연 상태로 되돌린다. Source 는 가장 바깥 압축 파일, Parent 는 그 파일이 있는 폴더를 여는 함수다.
void restoreArchive(CFSModel* Model, const hc::workspace::TabState& Tab, const QString& Ticket, const Locator& Source,
    std::shared_ptr<IStorageProvider> Reader, std::function<void()> Parent, std::function<void(const Error&)> Failed)
{
    auto Candidates = hc::navigation::FileContainerCandidates();
    std::erase_if(Candidates, [](const auto& Choice) { return Choice.dopus_; });
    using OpenResult = Result<std::vector<hc::navigation::OpenedContainer>>;
    auto* Watcher = new QFutureWatcher<OpenResult>(Model);
    auto Stop = std::make_shared<std::stop_source>(); Model->setProperty("hc.restorePending", true);
    QObject::connect(Watcher, &QObject::destroyed, [Stop] { Stop->request_stop(); });
    QObject::connect(Model, &CFSModel::NavigationCancelled, Watcher, [Stop] { Stop->request_stop(); });
    QObject::connect(Watcher, &QFutureWatcher<OpenResult>::finished, Model, [Model, Watcher, Ticket, Tab, Source, Parent = std::move(Parent), Failed = std::move(Failed)] {
        auto Result = Watcher->future().takeResult(); Watcher->deleteLater();
        if (Model->property("hc.restoreTicket").toString() != Ticket || !Model->HasPlaceholder()) return;
        Model->setProperty("hc.restorePending", false);
        if (!Result.HasValue()) { Failed(Result.Failure()); return; }
        Parent();
        const auto Remote = hc::remote::panel::Path(Source);
        QString Display = Remote.isEmpty() ? QString::fromStdString(Source.root_) : Remote;
        auto Mount = Source;
        for (std::size_t Level = 0; Level < Result.Value().size(); ++Level) {
            auto& Opened = Result.Value()[Level]; const auto Wcx = TySpWCX(new CTCPlugInWCX);
            Wcx->LoadWCX(Opened.choice_.wcx_, Opened.backend_); Wcx->OpenArchive(QString::fromStdString(Opened.location_.root_));
            auto* Pack = new nsHC::CFSPack(Display, Wcx); Pack->SetParent(Model->GetCurrentPath());
            Pack->SetArchiveChain(Opened.location_, Opened.ancestors_); Pack->UseReadProvider(Opened.reader_);
            const auto& Hop = Tab.location_.nesting_[Level];
            if (!Remote.isEmpty()) {
                Mount.kind_ = LocatorKind::Archive; Mount.nesting_.push_back({"wcx", "/"});
                Pack->setProperty("hc.remoteMount", hc::remote::panel::Path(Mount));
                Mount.nesting_.back() = Hop;
            }
            Model->AppendRoot(nsHC::TySpFileSystem(Pack));
            auto Internal = QString::fromStdString(Hop.entry_);
            if (!Internal.startsWith('/')) Internal.prepend('/');
            Model->SetCurrentPath(Level + 1 == Result.Value().size() ? Internal : QFileInfo(Internal).path()); Display += Internal;
        }
        Model->ClearPlaceholder(); Model->Refresh();
    });
    Watcher->setFuture(QtConcurrent::run([Candidates = std::move(Candidates), Tab, Source, Reader = std::move(Reader), Stop]() mutable -> OpenResult {
        OperationContext Context; Context.stopToken_ = Stop->get_token();
        // 원격 압축 파일은 먼저 임시 사본을 받는다. 멈춘 전송은 연결 쪽 시간 제한이 끝낸다.
        if (!hc::remote::panel::IsRemote(Source)) Context.deadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        std::vector<hc::navigation::OpenedContainer> Opened;
        for (std::size_t Level = 0; Level < Tab.location_.nesting_.size(); ++Level) {
            hc::navigation::ContainerRequest Request; Request.candidates_ = Candidates;
            if (Level + 1 == Tab.location_.nesting_.size() && !Tab.provider_.isEmpty())
                std::erase_if(Request.candidates_, [&](const auto& Choice) { return Choice.options_.manifestPath_.compare(Tab.provider_, Qt::CaseInsensitive) != 0; });
            if (!Level) {
                Request.entry_.locator_ = Source; Request.source_ = Reader;
            } else {
                Request.source_ = Opened.back().reader_; Request.entry_.locator_ = Opened.back().location_;
                Request.entry_.locator_.nesting_.back().entry_ = Tab.location_.nesting_[Level - 1].entry_;
                Request.ancestors_ = Opened.back().ancestors_; Request.ancestors_.push_back(Opened.back().backend_);
            }
            auto Result = hc::navigation::OpenFileContainer(std::move(Request), Context); if (!Result.HasValue()) return Result.Failure();
            Opened.push_back(std::move(Result.Value()));
        }
        return Opened;
    }));
}
}

void RestoreRemoteArchive(CFSModel* Model, const Locator& Target, const hc::remote::StorageRoute& Route, std::function<void(const Error&)> Failed)
{
    auto Source = Target; Source.kind_ = LocatorKind::Plugin; Source.nesting_.clear();
    hc::workspace::TabState Tab; Tab.location_ = Target;
    const auto Ticket = Model->property("hc.restoreTicket").toString();
    if (!Model->HasPlaceholder()) Model->SetPlaceholder(Target, QObject::tr("위치 연결 중…"), true);
    Model->setProperty("hc.restoreTicket", Ticket);
    Model->setProperty("hc.workspaceProvider", {}); Model->setProperty("hc.workspaceNativeRoot", {});
    restoreArchive(Model, Tab, Ticket, Source, Route.reader_, [Model, Source, Route] {
        const auto Folder = hc::remote::panel::Path(hc::remote::panel::Up(Source).value_or(Source));
        const auto Root = Folder.section('/', 0, 2) + '/';
        Model->SetRoot(nsHC::TySpFileSystem(new nsHC::CFSPlugin(*hc::remote::panel::ParsePath(Root), Route.reader_, Route.writer_)));
        Model->SetCurrentPath(Folder.mid(Root.size() - 1).replace('/', '\\'));
    }, std::move(Failed));
}

void RestoreWorkspaceLocation(CFSModel* Model, const hc::workspace::TabState& Tab, nsHC::TySpFileSystem Native)
{
    using namespace hc::storage;
    using namespace hc::plugins;
    // A new navigation invalidates a pending host connection without retaining
    // widget/model pointers in its worker. Failed roots remain explicit tabs.
    const auto Ticket = QUuid::createUuid().toString();
    Model->setProperty("hc.workspaceProvider", Tab.provider_); Model->setProperty("hc.workspaceNativeRoot", Tab.nativeRoot_);
    const auto& Location = Tab.location_;
    if (hc::remote::panel::IsRemote(Location)) {
        const auto Uri = hc::remote::panel::Path(Location);
        const auto Profiles = hc::settings::AppSettings().CommittedObject()["connections"].toObject();
        const auto Profile = hc::remote::panel::Profile(Profiles, hc::remote::panel::Id(Location));
        Model->setProperty("hc.workspaceProvider", {});
        Model->setProperty("hc.workspaceNativeRoot", {});
        Model->setProperty("hc.restorePending", false);
        Model->SetPlaceholder(Location, Uri.isEmpty() ? QObject::tr("잘못된 원격 위치입니다.")
            : Profile.isEmpty() ? QObject::tr("삭제되었거나 등록되지 않은 연결입니다.") : QObject::tr("연결 안 됨"));
        if (!Uri.isEmpty()) emit Model->sigChangedDirectory(Uri);
        return;
    }
    const auto Root = Model->GetRoot();
    if (Location.kind_ == LocatorKind::Local && Location.nesting_.empty() && Root && !Root->IsRemote()
        && Model->ProviderEnabled() && !Model->HasNavigationFallback()
        && !Model->HasPlaceholder() && !Model->IsLoading() && !Model->IsSearchResults() && !Model->LastNavigationError()
        && Model->WorkspaceLocation().kind_ == LocatorKind::Local && Model->GetRootCount() == 1
        && Model->property("hc.snapshotLocation").isValid()) {
        const auto Path = QDir::toNativeSeparators(QString::fromStdString(Location.root_));
        if (Path.size() >= 3 && Path[1] == ':' && Path[2] == '\\' && Path.left(2).compare(Root->GetRoot(), Qt::CaseInsensitive) == 0) {
            Model->ChangeDirectory(Path.mid(2));
            return;
        }
    }
    Model->SetPlaceholder(Tab.location_, QObject::tr("위치 연결 중…"), true);
    // SetPlaceholder cancels the previous navigation and clears its ticket.
    Model->setProperty("hc.restoreTicket", Ticket);
    if (Location.kind_ == LocatorKind::Local || Location.kind_ == LocatorKind::Smb) {
        const auto Path = QString::fromStdString(Location.root_);
        if (!QDir::isAbsolutePath(Path)) { Model->SetPlaceholder(Location, QObject::tr("전체 경로가 필요합니다.")); return; }
        if (!Location.nesting_.empty() || (Location.kind_ == LocatorKind::Local && (Path.size() < 3 || Path[1] != ':' || (Path[2] != '/' && Path[2] != '\\')))
            || (Location.kind_ == LocatorKind::Smb && !Path.startsWith("\\\\"))) {
            Model->SetPlaceholder(Location, QObject::tr("저장된 경로를 확인하십시오.")); return;
        }
        NativeRoot(Model, Location, Native); Model->ClearPlaceholder(); Model->Refresh(); return;
    }
    if (Location.kind_ == LocatorKind::Shell && Location.nesting_.empty()) {
        Model->SetRoot(nsHC::TySpFileSystem(new WorkspaceShell(Location))); Model->SetCurrentPath("\\");
        Model->ClearPlaceholder(); Model->Refresh(); return;
    }
    if (Location.kind_ == LocatorKind::Archive && !Location.nesting_.empty() && Location.nesting_.size() <= 8
        && std::ranges::all_of(Location.nesting_, [](const ContainerHop& Hop) { return Hop.provider_ == "wcx"; })) {
        const auto Path = QString::fromStdString(Location.root_);
        if (!QDir::isAbsolutePath(Path)) { Model->SetPlaceholder(Location, QObject::tr("전체 경로가 필요합니다.")); return; }
        const auto Kind = Path.startsWith("\\\\") ? LocatorKind::Smb : LocatorKind::Local;
        restoreArchive(Model, Tab, Ticket, {Kind, Location.root_}, MakeNativeReadProvider(Kind), [Model, Tab, Native, Path, Kind] {
            auto Parent = Tab.location_; Parent.kind_ = Kind; Parent.nesting_.clear();
            Parent.root_ = QFileInfo(Path).absolutePath().toStdString(); NativeRoot(Model, Parent, Native);
        }, [Model, Tab](const Error& Failure) { Model->SetPlaceholder(Tab.location_, QString::fromStdString(Failure.code_)); });
        return;
    }
    if (Location.kind_ != LocatorKind::Plugin || Tab.provider_.isEmpty() || !Location.nesting_.empty()) {
        Model->SetPlaceholder(Location, QObject::tr("위치를 제공하는 플러그인을 사용할 수 없습니다. 설정 확인 후 다시 시도하십시오.")); return;
    }
    if (hc::workspace::PluginPath(Location).isEmpty()) { Model->SetPlaceholder(Location, QObject::tr("플러그인 내부 경로를 확인하십시오.")); return; }
    for (const auto Format : {PluginFormat::Wfx, PluginFormat::DopusVfs})
        for (const auto& Choice : QPluginHostSettings::DataChoices(hc::settings::AppSettings(), Format, Format == PluginFormat::DopusVfs)) {
            if (Choice.options_.manifestPath_.compare(Tab.provider_, Qt::CaseInsensitive)) continue;
            const auto Options = Choice.options_;
            using OpenResult = Result<HostedStorage>;
            auto* Watcher = new QFutureWatcher<OpenResult>(Model);
            auto FileMount = std::make_shared<std::atomic_bool>(false);
            Model->setProperty("hc.restorePending", true);
            auto Stop = std::make_shared<std::stop_source>();
            QObject::connect(Watcher, &QObject::destroyed, [Stop] { Stop->request_stop(); });
            QObject::connect(Model, &CFSModel::NavigationCancelled, Watcher, [Stop] { Stop->request_stop(); });
            QObject::connect(Watcher, &QFutureWatcher<OpenResult>::finished, Model, [Model, Watcher, Ticket, Tab, FileMount] {
                const auto Result = Watcher->result(); Watcher->deleteLater();
                if (Model->property("hc.restoreTicket").toString() != Ticket || !Model->HasPlaceholder()) return;
                Model->setProperty("hc.restorePending", false);
                if (!Result.HasValue()) { Model->SetPlaceholder(Tab.location_, QString::fromStdString(Result.Failure().code_)); return; }
                const auto& Storage = Result.Value();
                auto Root = nsHC::TySpFileSystem(new nsHC::CFSPlugin(Storage.root_, Storage.reader_, Storage.writer_));
                if (FileMount->load()) {
                    const auto Parent = QFileInfo(Tab.nativeRoot_).absolutePath();
                    NativeRoot(Model, {Parent.startsWith("\\\\") ? LocatorKind::Smb : LocatorKind::Local, Parent.toStdString()}, {});
                    Root->setProperty("hc.fileContainer", true); Root->setProperty("hc.containerParentPath", Model->GetCurrentPath());
                    Model->AppendRoot(Root);
                } else Model->SetRoot(Root);
                const auto Path = hc::workspace::PluginPath(Tab.location_);
                Model->SetCurrentPath(QDir::toNativeSeparators(Path)); Model->ClearPlaceholder(); Model->Refresh();
            });
            Watcher->setFuture(QtConcurrent::run([Options, Format, Native = Tab.nativeRoot_, Stop, FileMount]() -> OpenResult {
                OperationContext Operation; Operation.stopToken_ = Stop->get_token(); Operation.deadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(60);
                if (Format == PluginFormat::DopusVfs && QFileInfo(Native).isFile()) {
                    hc::navigation::ContainerCandidate Candidate; Candidate.dopus_ = Candidate.content_ = true; Candidate.application_ = Options.applicationRule_;
                    Candidate.options_ = {Options.executable_, Options.manifestPath_, Options.binaryPath_, Options.approval_, Options.limits_, Options.defaultIniPath_};
                    hc::navigation::ContainerRequest Request;
                    Request.entry_.locator_ = {Native.startsWith("\\\\") ? LocatorKind::Smb : LocatorKind::Local, Native.toStdString()};
                    Request.source_ = MakeNativeReadProvider(Request.entry_.locator_.kind_); Request.candidates_.push_back(std::move(Candidate));
                    auto Opened = hc::navigation::OpenFileContainer(std::move(Request), Operation); if (!Opened.HasValue()) return Opened.Failure();
                    FileMount->store(true); return HostedStorage{Opened.Value().reader_, Opened.Value().writer_, Opened.Value().location_};
                }
                if (Options.applicationRule_.toObject().value("mode").toString("all") != "all") return Error{ErrorCategory::Unsupported, "plugin-application-scope"};
                auto Manifest = InspectManifestFile(Options.manifestPath_, Operation); if (!Manifest.HasValue()) return Manifest.Failure();
                if (QFileInfo(Options.binaryPath_).canonicalFilePath().compare(Manifest.Value().binaryPath_, Qt::CaseInsensitive)) return Error{ErrorCategory::InvalidRequest, "plugin-configured-binary-mismatch"};
                auto Started = PluginProcess::Start(Options.executable_, Options.manifestPath_, Options.approval_, {}, Operation, Options.defaultIniPath_);
                if (!Started.HasValue()) return Started.Failure();
                auto Process = std::shared_ptr<PluginProcess>(Started.Value().release(), [](PluginProcess* Value) { (void)QtConcurrent::run([Value] { delete Value; }); });
                if (Format == PluginFormat::Wfx) Process->SetWfxInteraction(hc::passwords::StartWfxInteraction);
                auto Store = MakeNativeContentStore(QDir::tempPath().toStdString()); if (!Store.HasValue()) return Store.Failure();
                const ProviderId Session{QUuid::createUuid().toString(QUuid::Id128).toStdString()};
                auto Storage = Format == PluginFormat::DopusVfs ? MakeHostedDopusVfsProvider(Process, Session, Store.Value(), Options.approval_.granted_.contains(Permission::WriteContent), Native)
                    : MakeHostedWfxProvider(Process, Session, Store.Value(), Options.approval_.granted_.contains(Permission::WriteContent));
                if (!Storage.HasValue()) return Storage.Failure();
                if (Format == PluginFormat::Wfx) hc::wfx::Mounts::Shared().Register(Session.value_, Process, Options.binaryPath_, Options.manifestPath_);
                Storage.Value().reader_ = WorkerOwned(std::move(Storage.Value().reader_));
                if (Storage.Value().writer_) Storage.Value().writer_ = WorkerOwned(std::move(Storage.Value().writer_));
                return Storage;
            }));
            return;
        }
    Model->SetPlaceholder(Location, QObject::tr("승인된 플러그인을 찾을 수 없습니다. 설정 확인 후 다시 시도하십시오."));
}
