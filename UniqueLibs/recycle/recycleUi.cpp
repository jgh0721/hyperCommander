#include "stdafx.h"
#include "recycleUi.hpp"

/// 모듈

/// UIs
#include "UIs/cmpPanel.hpp"
#include "UIs/dlgRecycle.hpp"
#include "UIs/recycleBar.hpp"

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/builtInFsModel.hpp"
#include "UniqueLibs/errorPresentation.hpp"
#include "UniqueLibs/nativeFilePath.hpp"
#include "UniqueLibs/nativeWritableStorage.hpp"
#include "UniqueLibs/permissionService.hpp"
#include "UniqueLibs/productDefaults.hpp"
#include "UniqueLibs/qtMessageDialog.hpp"
#include "UniqueLibs/settings/appSettings.hpp"
#include "UniqueLibs/storageProviders.hpp"

/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDir>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QJsonObject>
#include <QPersistentModelIndex>
#include <QStandardPaths>
#include <QtConcurrent/QtConcurrentRun>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcRecycleUi, "hc.recycle.ui")

namespace hc::recycle
{
    using namespace hc::storage;
    using namespace hc::operations;
    using hc::ui::RecycleNotice;
    namespace
    {
        std::wstring native(const QString& Path) { return hc::storage::native::FilePath(Path).toStdWString(); }
        bool exists(const QString& Path) { return GetFileAttributesW(native(Path).c_str()) != INVALID_FILE_ATTRIBUTES; }
        QString driveText(const QString& Volume) { return Volume.endsWith(u'\\') ? Volume.chopped(1) : Volume; }
        QString pathOf(const EntrySnapshot& Entry) { return QDir::toNativeSeparators(QString::fromStdString(Entry.locator_.root_)); }

        hc::ui::RecycleTotals totalsOf(const std::vector<EntrySnapshot>& Entries)
        {
            hc::ui::RecycleTotals Totals;
            for (const auto& Entry : Entries) {
                ++(Entry.directory_ ? Totals.folders_ : Totals.files_);
                Totals.bytes_ += RecordedSize(Entry).value_or(Entry.directory_ ? 0 : Entry.size_);
            }
            return Totals;
        }

        struct OwnItems { std::vector<EntrySnapshot> entries_; int unreadable_ = 0; };
        OwnItems readOwn(const QStringList& Volumes, const OperationContext& Context)
        {
            OwnItems Found;
            const auto Reader = MakeNativeReadProvider(LocatorKind::Local);
            for (const auto& Volume : Volumes) {
                auto Items = ReadFolder(*Reader, OwnFolder(Volume), Context);
                if (!Items.HasValue()) { ++Found.unreadable_; continue; }
                for (auto& Item : Items.Value().items_) Found.entries_.push_back(std::move(Item.entry_));
            }
            return Found;
        }
        OperationContext worker(const std::stop_source& Stop)
        {
            OperationContext Context; Context.workerRead_ = true; Context.stopToken_ = Stop.get_token();
            return Context;
        }
    }

    ConflictPolicy ConflictOf(const QString& Text)
    {
        return Text == "keepBoth" ? ConflictPolicy::KeepBoth : Text == "replace" ? ConflictPolicy::Replace : Text == "skip" ? ConflictPolicy::Skip : ConflictPolicy::Ask;
    }

    std::vector<Locator> BinLocations(const QString& Volume)
    {
        const auto Own = OwnFolder(Volume);
        return {{LocatorKind::Local, BinRoot(Volume).toStdString()}, {LocatorKind::Local, Own.toStdString()}, {LocatorKind::Shell, ShellLocation}};
    }

    // 복원 한 번. 드라이브마다 작업이 하나씩 생기지만 결과는 한 번만 알린다.
    struct RecycleUi::Batch
    {
        QPointer<CmpPanel> panel_;
        QStringList contents_;              // 꺼내는 $R 경로
        QStringList newFolders_;            // 없어서 새로 만드는 원래 폴더
        QString first_;                     // 첫 항목의 원래 경로
        QString target_;                    // 다른 위치로 복원한 폴더( 없으면 원래 위치 )
        int unknown_ = 0;                   // 원래 이름을 몰라 남긴 항목
        int pending_ = 0;
        bool failed_ = false, cancelled_ = false;
    };

    RecycleUi::RecycleUi(std::unique_ptr<Host> Value, QObject* Parent) : QObject(Parent), host_(std::move(Value)) {}
    RecycleUi::~RecycleUi() { stop_.request_stop(); }

    template<class T> void RecycleUi::background(std::function<T()> Work, std::function<void(T)> Done)
    {
        auto* Watcher = new QFutureWatcher<std::shared_ptr<T>>(this);
        connect(Watcher, &QFutureWatcher<std::shared_ptr<T>>::finished, this, [Watcher, Done = std::move(Done)] {
            auto Value = Watcher->result(); Watcher->deleteLater(); Done(std::move(*Value));
        });
        Watcher->setFuture(QtConcurrent::run([Work = std::move(Work)] { return std::make_shared<T>(Work()); }));
    }

    CFSModel* RecycleUi::activeModel() const { auto* Panel = host_->ActivePanel(); return Panel ? host_->Model(Panel) : nullptr; }
    PanelView RecycleUi::activeView() const { const auto* Panel = host_->ActivePanel(); return Panel ? Panel->RecycleView() : PanelView{}; }

    ConflictPolicy RecycleUi::conflictSetting() const
    {
        return ConflictOf(hc::settings::AppSettings().CommittedObject()["options"].toObject()["recycleConflict"].toString(hc::defaults::DefaultValue("options/recycleConflict").toString()));
    }

    QString RecycleUi::currentVolume() const
    {
        const auto View = activeView();
        if (!View.volume_.isEmpty()) return View.volume_;
        const auto* Panel = host_->ActivePanel();
        if (View.kind_ == PanelView::Kind::Everywhere && Panel)
            if (const auto Last = Panel->property("hc.recycle.volume").toString(); !Last.isEmpty()) return Last;
        for (const auto* At : {Panel, static_cast<const CmpPanel*>(host_->OtherPanel())}) {
            const auto Path = At ? QDir::toNativeSeparators(At->CurrentPath()) : QString{};
            if (Path.size() >= 3 && Path[1] == u':' && Path[2] == u'\\') return Path.left(3).toUpper();
        }
        return QDir::toNativeSeparators(QDir::rootPath());
    }

    QString RecycleUi::placeText(const PanelView& View) const
    {
        return View.kind_ == PanelView::Kind::Everywhere ? tr("모든 드라이브의 휴지통")
            : View.own_ ? tr("%1 휴지통").arg(driveText(View.volume_)) : tr("%1 다른 사용자의 휴지통").arg(driveText(View.volume_));
    }

    void RecycleUi::notice(CmpPanel* Panel, RecycleNotice Value)
    {
        if (!Panel) return;
        Value.closable_ = true;
        host_->Message(Value.text_);
        Panel->ShowRecycleNotice(std::move(Value));
    }

    void RecycleUi::failed(const QString& Title, const Error& Error)
    {
        if (Error.category_ == ErrorCategory::Cancelled) return;
        qCWarning(lcRecycleUi) << Title << QString::fromStdString(Error.code_);
        hc::ui::MessageDialog::warning(host_->Window(), Title, hc::ui::ErrorText(Error));
    }

    bool RecycleUi::ActiveIsList() const { return activeView().IsList(); }
    bool RecycleUi::OtherIsBin() const { const auto* Other = host_->OtherPanel(); return Other && Other->RecycleView(); }

    bool RecycleUi::CanInvoke(const QString& Id) const
    {
        const auto* Panel = host_->ActivePanel();
        const auto* Model = Panel ? host_->Model(host_->ActivePanel()) : nullptr;
        if (!Model || busy_) return false;
        if (Id == "hc.recycle.openAll") return true;
        const auto View = Panel->RecycleView();
        using Kind = PanelView::Kind;
        if (Id == "hc.recycle.open") return View || (Model->WorkspaceLocation().kind_ == LocatorKind::Local);
        const bool Own = View.kind_ == Kind::Drive || View.kind_ == Kind::Everywhere;
        if (Id == "hc.recycle.others") return View.kind_ == Kind::Drive || View.kind_ == Kind::Raw;
        if (Id == "hc.recycle.raw") return View.kind_ == Kind::Drive || View.kind_ == Kind::Others;
        if (Id == "hc.recycle.restoreFolder") return View.kind_ == Kind::Inside && View.own_ && !View.original_.isEmpty();
        if (Id == "hc.recycle.elevate") return View.kind_ == Kind::Others;
        if (Id == "hc.recycle.openRestored") return !restored_.isEmpty();
        if (Id == "hc.recycle.openSent") return !sent_.isEmpty();
        if (Id == "hc.recycle.moveToBin" || Id == "hc.recycle.promptDelete") return true;
        if (!View.IsList() || !Model->IsRecycleView() || Model->IsLoading()) return false;
        if (Id == "hc.recycle.openOriginal") return host_->HasSelection();
        if (Id == "hc.recycle.restore" || Id == "hc.recycle.restoreTo") return Own && host_->HasSelection();
        if (Id == "hc.recycle.restoreAll" || Id == "hc.recycle.empty" || Id == "hc.recycle.restoreUnknown") return Own && LastSummary(Model->WorkspaceLocation()).items_ > 0;
        return false;
    }

    bool RecycleUi::Invoke(const QString& Id, const QModelIndex& Index)
    {
        if (!Handles(Id)) return false;
        if (!CanInvoke(Id)) { host_->Message(busy_ ? tr("휴지통을 읽고 있습니다. 잠시 뒤에 다시 하세요.") : tr("지금 위치에서는 쓸 수 없는 명령입니다.")); return true; }
        auto* Panel = host_->ActivePanel(); auto* Model = activeModel();
        const auto View = activeView();
        if (Id == "hc.recycle.restore") restore(host_->Selection(Index), conflictSetting());
        else if (Id == "hc.recycle.restoreTo") restoreTo(host_->Selection(Index));
        else if (Id == "hc.recycle.restoreUnknown") restoreUnknown();
        else if (Id == "hc.recycle.restoreAll") restoreAll();
        else if (Id == "hc.recycle.restoreFolder") restoreFolder();
        else if (Id == "hc.recycle.empty") empty(View.kind_ == PanelView::Kind::Everywhere);
        else if (Id == "hc.recycle.openOriginal") openOriginal(Index);
        else if (Id == "hc.recycle.open") {
            if (Model->RecycleRaw()) { Model->SetRecycleRaw(false); return true; }
            if (Model->RecycleOthers()) { Model->SetRecycleOthers(false); return true; }
            open(BinRoot(currentVolume()));
        }
        else if (Id == "hc.recycle.openAll") {
            if (!View.volume_.isEmpty()) Panel->setProperty("hc.recycle.volume", View.volume_);
            open(QString::fromLatin1(ShellLocation));
        }
        else if (Id == "hc.recycle.others") Model->SetRecycleOthers(true);
        else if (Id == "hc.recycle.raw") Model->SetRecycleRaw(true);
        else if (Id == "hc.recycle.elevate") elevate();
        else if (Id == "hc.recycle.openRestored") { const auto Path = restored_; Panel->ClearRecycleNotice(); Panel->RevealFile(Path); }
        else if (Id == "hc.recycle.openSent") { const auto Volume = sent_; Panel->ClearRecycleNotice(); open(BinRoot(Volume)); }
        else if (Id == "hc.recycle.moveToBin") { Panel->ClearRecycleNotice(); if (!Intercept("hc.file.move", Index)) host_->Message(tr("반대 패널에 휴지통이 열려 있지 않습니다.")); }
        else if (Id == "hc.recycle.promptDelete") { Panel->ClearRecycleNotice(); host_->PromptDelete(Index); }
        else return false;
        return true;
    }

    void RecycleUi::open(const QString& Location) { if (auto* Panel = host_->ActivePanel()) Panel->ChangeCurrentPath(Location, {}); }

    bool RecycleUi::Blocks(const QString& Id) const
    {
        const auto View = activeView();
        if (!View) return false;
        // 실제 파일 구조로 볼 때는 바꾸고 지울 수 있다. 새 파일이 들어가는 것만 막는다.
        if (View.kind_ == PanelView::Kind::Raw)
            return Id == "hc.clipboard.paste" || Id == "hc.file.mkdir" || Id == "hc.file.new" || Id == "hc.file.mklink" || Id == "hc.archive.create" || Id == "hc.iso.create";
        return IsBlockedInside(Id);
    }

    bool RecycleUi::RefuseIfBlocked(const QString& Id)
    {
        if (!Blocks(Id)) return false;
        host_->Message(Id == "hc.clipboard.paste" ? tr("휴지통에는 붙여넣을 수 없습니다. 파일은 바뀌지 않았습니다.")
            : tr("휴지통에서는 쓸 수 없는 명령입니다. 먼저 복원하세요."));
        return true;
    }

    bool RecycleUi::Intercept(const QString& Id, const QModelIndex& Index)
    {
        if (RefuseIfBlocked(Id)) return true;
        const auto View = activeView();
        if (Id == "hc.file.delete") {
            if (!View || View.kind_ == PanelView::Kind::Raw) return false;
            purge(Index); return true;
        }
        if (Id != "hc.file.copy" && Id != "hc.file.move") return false;
        auto* Panel = host_->ActivePanel(); auto* Other = host_->OtherPanel();
        const auto Target = Other ? Other->RecycleView() : PanelView{};
        if (!Target) return false;
        using Tone = RecycleNotice::Tone;
        if (View) {
            notice(Panel, {"blocked", Tone::Warning, tr("휴지통에서 휴지통으로는 복사하거나 옮길 수 없습니다."), tr("꺼내려면 반대 패널에 일반 폴더를 여세요. 파일은 바뀌지 않았습니다."), {}});
            return true;
        }
        if (Target.kind_ == PanelView::Kind::Inside || Target.kind_ == PanelView::Kind::Raw) {
            notice(Panel, {"blocked", Tone::Warning, Target.kind_ == PanelView::Kind::Inside ? tr("지운 폴더 안으로는 복사하거나 옮길 수 없습니다.") : tr("실제 파일 구조로 보는 휴지통에는 복사하거나 옮길 수 없습니다."),
                tr("반대 패널에서 휴지통 목록이나 일반 폴더를 여세요. 파일은 바뀌지 않았습니다."), {}});
            return true;
        }
        if (Id == "hc.file.copy") {
            notice(Panel, {"blocked", Tone::Warning, tr("휴지통으로는 복사할 수 없습니다."), tr("Windows 휴지통은 이동만 받습니다. 파일은 바뀌지 않았습니다."),
                {{"hc.recycle.moveToBin", tr("휴지통으로 이동…"), 'N'}}});
            return true;
        }
        send(Other, Index, {});
        return true;
    }

    void RecycleUi::Drop(CmpPanel* Panel, const QStringList& Paths, std::function<void()> Completed, Recheck Check)
    {
        if (Panel && !Paths.isEmpty()) send(Panel, {}, Paths, std::move(Completed), std::move(Check));
    }

    void RecycleUi::send(CmpPanel* Bin, const QModelIndex& Index, const QStringList& Paths, std::function<void()> Completed, Recheck Check)
    {
        const QPersistentModelIndex At(Index);
        const auto Target = Bin->RecycleView();
        auto* Panel = Paths.isEmpty() ? host_->ActivePanel() : Bin;
        hc::ui::RecycleSendDialog::Request Dialog;
        QStringList Folders; bool Local = true, Network = false;
        const auto Add = [&](const QString& Path, LocatorKind Kind) {
            const auto Folder = ParentFolder(Path);
            if (!Folders.contains(Folder, Qt::CaseInsensitive)) Folders.append(Folder);
            Network |= Kind == LocatorKind::Smb || Path.startsWith(QStringLiteral("\\\\"));
            Local &= Kind == LocatorKind::Local && Path.size() > 3 && Path[1] == u':';
        };
        if (Paths.isEmpty()) {
            const auto Entries = host_->Selection(Index);
            for (const auto& Entry : Entries) {
                Add(pathOf(Entry), Entry.locator_.nesting_.empty() ? Entry.locator_.kind_ : LocatorKind::Archive);
                if (Dialog.entries_.size() < hc::ui::FileOperationSummaryRows) Dialog.entries_.append(host_->Describe(Entry));
            }
            Dialog.count_ = int(host_->SelectionCount(Index));
        } else {
            for (const auto& Path : Paths) {
                const auto Text = QDir::toNativeSeparators(Path);
                Add(Text, Text.startsWith(QStringLiteral("\\\\")) ? LocatorKind::Smb : LocatorKind::Local);
            }
            Dialog.count_ = int(Paths.size());
        }
        if (!Dialog.count_) { host_->Message(tr("휴지통으로 보낼 항목을 고르세요.")); return; }
        // 드라이브 종류만 묻는다. 응답이 없는 네트워크 드라이브에서도 멈추지 않는다.
        QStringList Volumes;
        if (Local) for (const auto& Folder : std::as_const(Folders)) {
            const auto Drive = Folder.left(3).toUpper();
            const auto Type = GetDriveTypeW(Drive.toStdWString().c_str());
            if (Type != DRIVE_FIXED) { Local = false; Network |= Type == DRIVE_REMOTE; break; }
            // 폴더에 탑재한 볼륨은 그 볼륨의 휴지통에 들어간다.
            wchar_t Mount[MAX_PATH]{};
            const auto Volume = GetVolumePathNameW(native(Folder).c_str(), Mount, MAX_PATH) ? QString::fromWCharArray(Mount).remove(QStringLiteral("\\\\?\\")) : Drive;
            if (!Volumes.contains(Volume, Qt::CaseInsensitive)) Volumes.append(Volume);
        }
        using Tone = RecycleNotice::Tone;
        if (!Local) {
            notice(Panel, {"nobin", Tone::Warning, tr("이 위치의 파일은 휴지통으로 보낼 수 없습니다."),
                Network ? tr("네트워크 드라이브에는 휴지통이 없습니다. 파일은 그대로 있습니다.") : tr("이 위치에는 휴지통이 없습니다. 파일은 그대로 있습니다."),
                Paths.isEmpty() ? std::vector<RecycleNotice::Action>{{"hc.recycle.promptDelete", tr("삭제…"), 'N'}} : std::vector<RecycleNotice::Action>{}});
            return;
        }
        // 네트워크 경로를 모두 제외한 뒤에만 폴더 여부를 확인한다. 확인 절차가 있는 파일은 별도로 검사한다.
        for (const auto& Path : Paths) {
            if (Dialog.entries_.size() >= hc::ui::FileOperationSummaryRows) break;
            const auto Text = QDir::toNativeSeparators(Path);
            Dialog.entries_.append({LeafName(Text), {}, {}, !Check && QFileInfo(Text).isDir()});
        }
        QStringList Drives; for (const auto& Volume : std::as_const(Volumes)) Drives.append(driveText(Volume));
        Dialog.source_ = Folders.size() == 1 ? Folders.front() : tr("폴더 %1곳").arg(Folders.size());
        Dialog.drive_ = Drives.join(QStringLiteral(", ")); Dialog.shown_ = Target.title_;
        Dialog.visible_ = Target.kind_ == PanelView::Kind::Everywhere
            || (Target.kind_ == PanelView::Kind::Drive && Volumes.size() == 1 && Volumes.front().compare(Target.volume_, Qt::CaseInsensitive) == 0);
        hc::ui::RecycleSendDialog Box(Dialog, host_->Window());
        if (Box.exec() != QDialog::Accepted) return;
        const auto Done = [this, Guard = QPointer<CmpPanel>(Bin), Dialog, Volumes, Completed = std::move(Completed)](const JobResult& Result) {
            if (Completed && Result.snapshot_.state_ == JobState::Completed && Result.snapshot_.completedItems_ == Dialog.count_) Completed();
            if (Dialog.visible_ || !Guard || Result.snapshot_.state_ != JobState::Completed || !Result.snapshot_.completedItems_) return;
            sent_ = Volumes.front();
            notice(Guard, {"sent", Tone::Done, tr("%1개를 %2 휴지통으로 보냈습니다.").arg(Dialog.count_).arg(Dialog.drive_),
                tr("항목이 있던 드라이브의 휴지통에 보관하므로 이 목록에는 나타나지 않습니다."),
                {{"hc.recycle.openSent", tr("%1 휴지통 열기").arg(driveText(sent_)), 'W'}}});
        };
        if (Paths.isEmpty()) host_->Send(At, Box.AllowReadOnly(), Done);
        else if (Check) Check([Guard=QPointer<RecycleUi>(this),Paths,Allow=Box.AllowReadOnly(),Done] {
            if (Guard) Guard->host_->SendPaths(Paths, Allow, Done);
        });
        else host_->SendPaths(Paths, Box.AllowReadOnly(), Done);
    }

    void RecycleUi::purge(const QModelIndex& Index)
    {
        auto Entries = host_->Selection(Index);
        if (Entries.empty()) { host_->Message(tr("영구 삭제할 항목을 고르세요.")); return; }
        const auto View = activeView();
        hc::ui::RecyclePurgeDialog::Request Request;
        Request.place_ = View.kind_ == PanelView::Kind::Inside ? QStringLiteral("%1 › %2").arg(placeText(View), View.title_) : placeText(View);
        Request.count_ = int(Entries.size()); Request.inside_ = View.kind_ == PanelView::Kind::Inside; Request.others_ = !View.own_;
        for (const auto& Entry : Entries) {
            if (Request.entries_.size() >= hc::ui::FileOperationSummaryRows) break;
            Request.entries_.append(host_->Describe(Entry));
        }
        if (Entries.size() == 1) Request.original_ = ParentFolder(OriginalPath(Entries.front()));
        hc::ui::RecyclePurgeDialog Box(Request, host_->Window());
        if (Box.exec() != QDialog::Accepted) return;
        busy_ = true;
        using Prepared = std::shared_ptr<Result<FileOperationRequest>>;
        background<Prepared>([Entries = std::move(Entries), Context = worker(stop_)] { return std::make_shared<Result<FileOperationRequest>>(PlanPurge(Entries, Context)); }, [this](Prepared Request) {
            busy_ = false;
            if (!Request->HasValue()) { failed(tr("영구 삭제를 시작할 수 없습니다"), Request->Failure()); return; }
            auto Affected = affected(Request->Value());
            const auto Started = host_->Submit(std::move(Request->Value()), std::move(Affected), {});
            if (!Started.HasValue()) failed(tr("영구 삭제를 시작할 수 없습니다"), Started.Failure());
        });
    }

    std::vector<Locator> RecycleUi::affected(const FileOperationRequest& Request) const
    {
        std::vector<Locator> Output; QStringList Folders, Volumes;
        for (const auto& Source : Request.sources_) {
            const auto Path = pathOf(Source.entry_);
            if (const auto Folder = ParentFolder(Path); !Folders.contains(Folder, Qt::CaseInsensitive)) { Folders.append(Folder); Output.push_back({LocatorKind::Local, Folder.toStdString()}); }
            if (const auto Volume = Locate(Path).volume_; !Volume.isEmpty() && !Volumes.contains(Volume, Qt::CaseInsensitive)) { Volumes.append(Volume); std::ranges::copy(BinLocations(Volume), std::back_inserter(Output)); }
        }
        return Output;
    }

    void RecycleUi::restore(std::vector<EntrySnapshot> Entries, ConflictPolicy Conflict)
    {
        if (Entries.empty()) { host_->Message(tr("복원할 항목을 고르세요.")); return; }
        auto Work = std::make_shared<Batch>(); Work->panel_ = host_->ActivePanel();
        busy_ = true;
        background<Result<RestorePlan>>([Entries = std::move(Entries), Conflict] { return PlanRestore(Entries, Conflict); }, [this, Work](Result<RestorePlan> Plan) {
            busy_ = false;
            if (!Plan.HasValue()) { failed(tr("복원을 시작할 수 없습니다"), Plan.Failure()); return; }
            Work->unknown_ = int(Plan.Value().skipped_.size()); Work->newFolders_ = Plan.Value().newFolders_;
            if (Plan.Value().requests_.empty()) {
                notice(Work->panel_, {"unknown", RecycleNotice::Tone::Warning, tr("원래 위치를 알 수 없어 복원하지 못했습니다."),
                    tr("정보 파일이 없거나 손상되었습니다. 다른 위치로는 복원할 수 있습니다."), {{"hc.recycle.restoreTo", tr("다른 위치로 복원…"), 'P'}}});
                return;
            }
            start(std::move(Plan.Value().requests_), Work);
        });
    }

    void RecycleUi::start(std::vector<FileOperationRequest> Requests, std::shared_ptr<Batch> Work)
    {
        Work->pending_ = int(Requests.size());
        for (auto& Request : Requests) {
            std::vector<Locator> Affected; QStringList Volumes;
            for (const auto& Source : Request.sources_) {
                const auto Path = pathOf(Source.entry_);
                Work->contents_.append(Path);
                if (const auto Volume = Locate(Path).volume_; !Volumes.contains(Volume, Qt::CaseInsensitive)) Volumes.append(Volume);
                auto Folder = Request.destination_;
                if (!Source.relativeParent_.empty()) Folder.root_ += (Folder.root_.ends_with('\\') ? "" : "\\") + Source.relativeParent_;
                if (Work->first_.isEmpty()) Work->first_ = QDir::toNativeSeparators(QString::fromStdString(Folder.root_)) + (Folder.root_.ends_with('\\') ? "" : "\\") + QString::fromStdString(Source.entry_.name_);
                if (std::ranges::find(Affected, Folder) == Affected.end()) Affected.push_back(std::move(Folder));
            }
            for (const auto& Volume : std::as_const(Volumes)) std::ranges::copy(BinLocations(Volume), std::back_inserter(Affected));
            auto Started = host_->Submit(std::move(Request), std::move(Affected), [this, Work](const JobResult& Result) {
                Work->failed_ |= Result.snapshot_.failedItems_ || (Result.snapshot_.error_ && Result.snapshot_.state_ != JobState::Cancelled);
                Work->cancelled_ |= Result.snapshot_.state_ == JobState::Cancelled;
                if (!--Work->pending_) finish(Work);
            });
            if (!Started.HasValue()) {
                Work->failed_ = true; failed(tr("복원을 시작할 수 없습니다"), Started.Failure());
                if (!--Work->pending_) finish(Work);
            }
        }
    }

    void RecycleUi::finish(const std::shared_ptr<Batch>& Work)
    {
        // 작업의 항목 수에는 폴더 안의 파일도 들어간다. 사용자가 고른 항목은 휴지통에 남았는지로 센다.
        struct Counted { int left_ = 0; QStringList created_; bool first_ = false; };
        background<Counted>([Work] {
            Counted Value;
            for (const auto& Path : std::as_const(Work->contents_)) Value.left_ += exists(Path);
            for (const auto& Folder : std::as_const(Work->newFolders_)) if (exists(Folder)) Value.created_.append(Folder);
            Value.first_ = exists(Work->first_);
            return Value;
        }, [this, Work](Counted Value) {
            const int Total = int(Work->contents_.size()), Restored = Total - Value.left_;
            if (!Work->panel_ || (!Restored && Work->cancelled_ && !Work->failed_)) return;
            restored_ = Value.first_ ? Work->first_ : QString{};
            RecycleNotice Notice; Notice.id_ = "restored";
            QStringList Detail;
            if (Value.left_) {
                Notice.tone_ = RecycleNotice::Tone::Warning;
                Notice.text_ = Restored ? tr("%1개 중 %2개를 복원했습니다.").arg(Total).arg(Restored) : tr("%1개를 복원하지 못했습니다.").arg(Total);
                Detail.append(tr("나머지 %1개는 휴지통에 그대로 있습니다. 내용은 바뀌지 않았습니다.").arg(Value.left_));
            } else {
                Notice.tone_ = RecycleNotice::Tone::Done;
                Notice.text_ = Work->target_.isEmpty() ? tr("%1개를 원래 위치로 복원했습니다.").arg(Total) : tr("%1개를 %2 폴더로 복원했습니다.").arg(Total).arg(Work->target_);
            }
            if (Value.created_.size() == 1) Detail.append(tr("없던 폴더 %1을(를) 새로 만들었습니다.").arg(Value.created_.front()));
            else if (!Value.created_.isEmpty()) Detail.append(tr("없던 폴더 %1개를 새로 만들었습니다.").arg(Value.created_.size()));
            if (Work->unknown_) Detail.append(tr("원래 위치를 모르는 %1개는 그대로 두었습니다.").arg(Work->unknown_));
            Notice.detail_ = Detail.join(u' ');
            if (!restored_.isEmpty()) Notice.actions_.push_back({"hc.recycle.openRestored", Work->target_.isEmpty() ? tr("원래 위치 열기") : tr("복원한 위치 열기"), 'W'});
            notice(Work->panel_, std::move(Notice));
        });
    }

    void RecycleUi::restoreTo(std::vector<EntrySnapshot> Entries)
    {
        if (Entries.empty()) { host_->Message(tr("복원할 항목을 고르세요.")); return; }
        auto* Panel = host_->ActivePanel(); auto* Other = host_->OtherPanel();
        const auto* OtherModel = Other ? host_->Model(Other) : nullptr;
        QString Initial;
        if (OtherModel && !Other->RecycleView() && (OtherModel->WorkspaceLocation().kind_ == LocatorKind::Local || OtherModel->WorkspaceLocation().kind_ == LocatorKind::Smb)
            && !OtherModel->IsSearchResults()) Initial = Other->CurrentPath();
        if (Initial.isEmpty()) Initial = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
        hc::ui::FileDialogRequest Prompt;
        Prompt.title_ = tr("다른 위치로 복원"); Prompt.summary_ = tr("%1개 항목 · %2").arg(Entries.size()).arg(placeText(activeView()));
        Prompt.label_ = tr("복원할 폴더(&D)"); Prompt.initialValue_ = Initial; Prompt.localFolder_ = true;
        const auto Input = hc::ui::FileInputDialog::Prompt(Prompt, host_->Window());
        if (!Input) return;
        const auto Folder = hc::ui::ResolveNativeDestination(*Input, Initial);
        if (Folder.isEmpty() || !QDir::isAbsolutePath(Folder)) { host_->Message(tr("복원할 폴더의 전체 경로를 적으세요.")); return; }
        if (IsBinPath(Folder)) { host_->Message(tr("휴지통 안으로는 복원할 수 없습니다.")); return; }
        const auto Kind = QDir::toNativeSeparators(Folder).startsWith(QStringLiteral("\\\\")) ? LocatorKind::Smb : LocatorKind::Local;
        FileOperationRequest Request;
        Request.operation_ = FileOperation::Move; Request.destination_ = {Kind, QDir::toNativeSeparators(Folder).toStdString()};
        Request.destinationWriter_ = MakeNativeWritableStorage(Kind, MakeNativeReadProvider(Kind));
        Request.conflict_ = conflictSetting(); Request.createParents_ = true; Request.presentation_ = JobKind::RecycleRestore;
        for (auto& Entry : Entries) { OperationSource Source; Source.entry_ = std::move(Entry); Request.sources_.push_back(std::move(Source)); }
        auto Work = std::make_shared<Batch>(); Work->panel_ = Panel; Work->target_ = QDir::toNativeSeparators(Folder);
        busy_ = true;
        auto Shared = std::make_shared<FileOperationRequest>(std::move(Request));
        background<Result<Unit>>([Shared] { return Adapt(*Shared, Transfer::Take); }, [this, Shared, Work](Result<Unit> Ready) {
            busy_ = false;
            if (!Ready.HasValue()) { failed(tr("복원을 시작할 수 없습니다"), Ready.Failure()); return; }
            std::vector<FileOperationRequest> Requests; Requests.push_back(std::move(*Shared));
            start(std::move(Requests), Work);
        });
    }

    void RecycleUi::restoreUnknown()
    {
        auto* Model = activeModel();
        std::vector<EntrySnapshot> Entries;
        const auto Volumes = activeView().kind_ == PanelView::Kind::Everywhere ? BinVolumes() : QStringList{currentVolume()};
        if (!Model) return;
        busy_ = true;
        background<OwnItems>([Volumes, Context = worker(stop_)] { return readOwn(Volumes, Context); }, [this](OwnItems Found) {
            busy_ = false;
            std::erase_if(Found.entries_, [](const EntrySnapshot& Entry) { return !OriginalPath(Entry).isEmpty(); });
            restoreTo(std::move(Found.entries_));
        });
    }

    void RecycleUi::restoreAll()
    {
        const auto View = activeView();
        const auto Volumes = View.kind_ == PanelView::Kind::Everywhere ? BinVolumes() : QStringList{View.volume_};
        struct Ready { hc::ui::RecycleTotals totals_; Result<RestorePlan> plan_; };
        busy_ = true; host_->Message(tr("휴지통을 읽고 있습니다…"));
        background<Ready>([Volumes, Context = worker(stop_)] {
            const auto Found = readOwn(Volumes, Context);
            return Ready{totalsOf(Found.entries_), PlanRestore(Found.entries_, ConflictPolicy::Ask)};
        }, [this, Panel = QPointer<CmpPanel>(host_->ActivePanel()), Place = placeText(View)](Ready Value) {
            busy_ = false;
            if (!Value.plan_.HasValue()) { failed(tr("복원을 시작할 수 없습니다"), Value.plan_.Failure()); return; }
            if (!Panel) return;
            auto& Plan = Value.plan_.Value();
            const auto Setting = hc::settings::AppSettings().CommittedObject()["options"].toObject()["recycleConflict"].toString(hc::defaults::DefaultValue("options/recycleConflict").toString());
            hc::ui::RecycleRestoreDialog Box({Place, Value.totals_, Plan.missingFolders_, int(Plan.skipped_.size()), Setting}, host_->Window());
            if (Box.exec() != QDialog::Accepted || Plan.requests_.empty() || !Panel) return;
            auto Work = std::make_shared<Batch>(); Work->panel_ = Panel; Work->newFolders_ = Plan.newFolders_; Work->unknown_ = int(Plan.skipped_.size());
            for (auto& Request : Plan.requests_) Request.conflict_ = ConflictOf(Box.Conflict());
            start(std::move(Plan.requests_), Work);
        });
    }

    void RecycleUi::restoreFolder()
    {
        const auto View = activeView();
        // 보고 있는 폴더를 옮기면 이 패널의 감시가 이름 변경을 막는다. 먼저 휴지통 목록으로 나온다.
        const bool All = host_->Model(host_->ActivePanel())->RecycleFromAllDrives();
        open(All ? QString::fromLatin1(ShellLocation) : BinRoot(View.volume_));
        busy_ = true;
        background<Result<EntrySnapshot>>([Path = View.item_, Context = worker(stop_)] { return ViewProvider()->Resolve({LocatorKind::Local, Path.toStdString()}, Context).get(); },
            [this](Result<EntrySnapshot> Entry) {
                busy_ = false;
                if (!Entry.HasValue()) { failed(tr("복원을 시작할 수 없습니다"), Entry.Failure()); return; }
                restore({std::move(Entry.Value())}, conflictSetting());
            });
    }

    void RecycleUi::empty(bool Everywhere)
    {
        const auto Here = Everywhere ? QString{} : currentVolume();
        struct Counted { hc::ui::RecycleTotals here_, all_; int unreadable_ = 0; };
        busy_ = true; host_->Message(tr("휴지통을 읽고 있습니다…"));
        background<Counted>([Here, Context = worker(stop_)] {
            Counted Value;
            auto Volumes = BinVolumes();
            if (!Here.isEmpty() && !Volumes.contains(Here, Qt::CaseInsensitive)) Volumes.append(Here);
            for (const auto& Volume : std::as_const(Volumes)) {
                const auto Found = readOwn({Volume}, Context); const auto Totals = totalsOf(Found.entries_);
                Value.unreadable_ += Found.unreadable_;
                Value.all_.files_ += Totals.files_; Value.all_.folders_ += Totals.folders_; Value.all_.bytes_ += Totals.bytes_;
                if (Volume.compare(Here, Qt::CaseInsensitive) == 0) Value.here_ = Totals;
            }
            return Value;
        }, [this, Here, Everywhere, Panel = QPointer<CmpPanel>(host_->ActivePanel())](Counted Value) {
            busy_ = false;
            if (!Panel) return;
            hc::ui::RecycleEmptyDialog Box({driveText(Here), Value.here_, Value.all_, Everywhere, Value.unreadable_}, host_->Window());
            if (Box.exec() != QDialog::Accepted) return;
            const auto Volumes = Box.Everywhere() ? BinVolumes() : QStringList{Here};
            busy_ = true;
            using Prepared = std::shared_ptr<Result<FileOperationRequest>>;
            background<Prepared>([Volumes, Context = worker(stop_)] { return std::make_shared<Result<FileOperationRequest>>(PlanEmpty(Volumes, Context)); }, [this, Panel, Volumes](Prepared Request) {
                busy_ = false;
                if (!Request->HasValue()) { failed(tr("휴지통을 비울 수 없습니다"), Request->Failure()); return; }
                auto* Model = Panel ? host_->Model(Panel) : nullptr;
                if (Request->Value().sources_.empty()) { if (Model) Model->Refresh(); return; }
                std::vector<Locator> Affected;
                for (const auto& Volume : Volumes) std::ranges::copy(BinLocations(Volume), std::back_inserter(Affected));
                auto Started = host_->Submit(std::move(Request->Value()), std::move(Affected), [this, Panel](const JobResult& Result) {
                    if (!Panel || (!Result.snapshot_.failedItems_ && !Result.snapshot_.error_) || Result.snapshot_.state_ == JobState::Cancelled) return;
                    notice(Panel, {"emptied", RecycleNotice::Tone::Warning, tr("일부 항목을 지우지 못했습니다."), tr("다른 프로그램이 쓰고 있거나 권한이 없는 항목은 휴지통에 그대로 있습니다."), {}});
                });
                if (!Started.HasValue()) failed(tr("휴지통을 비울 수 없습니다"), Started.Failure());
            });
        });
    }

    void RecycleUi::openOriginal(const QModelIndex& Index)
    {
        const auto Entries = host_->Selection(Index);
        const auto Folder = Entries.empty() ? QString{} : ParentFolder(OriginalPath(Entries.front()));
        if (Folder.isEmpty()) { host_->Message(tr("원래 위치를 알 수 없습니다.")); return; }
        background<bool>([Folder] { return exists(Folder); }, [this, Folder, Panel = QPointer<CmpPanel>(host_->ActivePanel())](bool Found) {
            if (!Panel) return;
            if (Found) Panel->ChangeCurrentPath(Folder, {});
            else notice(Panel, {"missing", RecycleNotice::Tone::Info, tr("원래 폴더가 없습니다."), tr("%1 · 복원하면 새로 만듭니다.").arg(Folder), {}});
        });
    }

    void RecycleUi::elevate()
    {
        const auto Volume = activeView().volume_;
        auto* Model = activeModel();
        if (!hc::settings::AppSettings().Read(hc::settings::Section::Options).toObject()["allowElevation"].toBool(hc::defaults::DefaultValue("options/allowElevation").toBool())) {
            host_->Message(tr("설정에서 관리자 실행을 허용해야 합니다.")); return;
        }
        busy_ = true; host_->Message(tr("관리자 권한 승인을 기다리는 중…"));
        using Session = std::shared_ptr<hc::permissions::DirectoryElevationSession>;
        background<Result<Session>>([Volume, Context = worker(stop_)] { return OpenOthers(Volume, Context); }, [this, Volume, Guard = QPointer<CFSModel>(Model)](Result<Session> Opened) {
            busy_ = false;
            if (!Opened.HasValue()) {
                if (Opened.Failure().category_ == ErrorCategory::Cancelled) host_->Message(tr("관리자 권한으로 열지 않았습니다."));
                else failed(tr("관리자 권한으로 열 수 없습니다"), Opened.Failure());
                return;
            }
            // 기다리는 동안 다른 곳으로 옮겼으면 받은 권한을 바로 놓는다.
            if (Guard && Guard->RecycleOthers() && Locate(Guard->GetCurrentPathWithRoot()).volume_.compare(Volume, Qt::CaseInsensitive) == 0) {
                Guard->OpenRecycleOthers(std::move(Opened.Value())); host_->Message(tr("다른 사용자의 휴지통을 관리자 권한으로 읽었습니다."));
            }
        });
    }
}
