#include "stdafx.h"
#include "HyperCommander/UIs/cmpPanelGit.hpp"
#include "HyperCommander/UIs/gitCopyDialog.hpp"
#include "gitDisplay.hpp"
#include "UniqueLibs/passwords/passwordUi.hpp"
#include "solTypeDefs_Ver.hpp"
#include "media/mediaDialog.hpp"
#include "media/mediaJob.hpp"
#include "UniqueLibs/productDefaults.hpp"
#include "UniqueLibs/audio/audioMenuMigration.hpp"
#include "commonLibs/remote/path/location.hpp"
#include "UniqueLibs/remote/locationMime.hpp"
#include "UniqueLibs/document/imageUpscaleRuntime.hpp"
#include "UniqueLibs/ProductDefaults_Edit.hpp"
#include "UniqueLibs/temporaryCleanup.hpp"
#include "UniqueLibs/errorPresentation.hpp"
#include "UniqueLibs/packageVerification.hpp"
#include "UniqueLibs/viewerVerification.hpp"
#include "qtMessageDialog.hpp"
#include "builtinPluginCatalog.hpp"
#include "HyperCommander/UIs/dialogShell.hpp"
#include "HyperCommander/UIs/linkCreationDialog.hpp"
#include "HyperCommander/UIs/fileToolsDialogs.hpp"
#include "jobProgressText.hpp"
#include "HyperCommander/UIs/permissionDialogs.hpp"
#include "archive/creationDialog.hpp"
#include "archive/creationJob.hpp"
#include "commonLibs/plugins/archiveVolumeNames.hpp"
#include "pluginHost/manifestFile.hpp"
#include <QCheckBox>
#include "commandUiBridge.hpp"
#include "meta/companionPlanner.hpp"
#include "ui/childProcess.hpp"
#include "settings/openRequest.hpp"
#include "archivePreviewWriteback.hpp"
#include "HyperCommander/UIs/itemSelectionController.hpp"
#include "navigationError.hpp"
#include "HyperCommander/UIs/dlgMain.hpp"
#include "HyperCommander/UIs/soloMode.hpp"
#include "HyperCommander/UIs/panelCommands.hpp"
#include "HyperCommander/UIs/tabManager.hpp"
#include "HyperCommander/UIs/workspaceManager.hpp"
#include "HyperCommander/UIs/workspacePage.hpp"
#include "HyperCommander/UIs/workspaceUi.hpp"
#include "UniqueLibs/workspace/ui/panelDestination.hpp"
#include "UniqueLibs/recycle/recycleView.hpp"
#include "UniqueLibs/workspace/workspaceMenu.hpp"
#include "HyperCommander/UIs/previewFullscreen.hpp"
#include "UniqueLibs/soloSettings.hpp"
#include "UniqueLibs/tabs/tabSettings.hpp"
#include "HyperCommander/UIs/Components/terminalPage.hpp"
#include "HyperCommander/UIs/Components/cmpRegistryView.hpp"
#include "HyperCommander/UIs/Components/cmpEnvironmentView.hpp"
#include "HyperCommander/UIs/Components/cmpSystemView.hpp"
#include "UniqueLibs/system/environmentCommands.hpp"
#include "UniqueLibs/registry/registryCommands.hpp"
#include <fmwidgets/FindBox.h>
#include <fmwidgets/PanelTabStrip.h>
#include <fmstyle/StylePaint.h>
#include <fmstyle/ThemeManager.h>
#include <fmstyle/Glyphs.h>
#include "commandMgr.hpp"
#include "userMenu.hpp"
#include "commandUiWidgets.hpp"
#include <fmwidgets/FunctionKeyBar.h>
#include <QDesktopServices>
#include <QClipboard>
#include <QMimeData>
#include <QFutureWatcher>
#include <QTemporaryDir>
#include <QCryptographicHash>
#include "../commonLibs/Qt/sha256.hpp"
#include <QStatusBar>
#include <QHBoxLayout>
#include <QMenuBar>
#include <QEvent>
#include <QVBoxLayout>
#include <QShortcut>
#include <QToolButton>
#include "HyperCommander/UIs/dlgOpts.hpp"
#include "UIs/cmpPanel.hpp"
#include "UniqueLibs/comic/comicCommands.hpp"
#include "UniqueLibs/comic/comicLookup.hpp"
#include "UniqueLibs/tag/tagLookupDialog.hpp"
#include "UniqueLibs/comic/comicProbe.hpp"
#include "UniqueLibs/comic/comicUi.hpp"
#include "HyperCommander/UIs/cmpPanelBooks.hpp"
#include "HyperCommander/UIs/dlgRecycle.hpp"
#include "HyperCommander/UIs/recycleBar.hpp"
#include "UniqueLibs/recycle/recycleCommands.hpp"
#include "UniqueLibs/recycle/recycleUi.hpp"
#include "UniqueLibs/cmnHCUtils.hpp"
#include "UniqueLibs/qtArchivePassword.hpp"
#include "UniqueLibs/tag/tagCommands.hpp"
#include "UniqueLibs/tag/tagView.hpp"
#include "batchRenameJournal.hpp"
#include "builtInFsModel.hpp"
#include "commonLibs/columns/valueCache.hpp"
#include "inputGate.hpp"
#include "fileJobUi.hpp"
#include "HyperCommander/UIs/fileAttributesDialog.hpp"
#include "internetFile.hpp"
#include "fileContextMenu.hpp"
#include <QFontDatabase>
#include <QPlainTextEdit>
#include <QPromise>
#include <QSaveFile>
#include <QScopeGuard>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>
#include "UniqueLibs/qtDialogOutline.hpp"
#include <QProgressDialog>
#include "nativeWritableStorage.hpp"
#include "storageProviders.hpp"
#include "qtSearch.hpp"
#include "quickFindController.hpp"
#include "qtAutomation.hpp"
#include "automation/ruleRunner.hpp"
#include "columnPluginFields.hpp"
#include "qtWorkspaceRestore.hpp"
#include "remote/panelLocation.hpp"
#include "UniqueLibs/plugin/wfxMount.hpp"
#include "remote/panelName.hpp"
#include "remote/renameBatch.hpp"
#include "remote/panelSessions.hpp"
#include "remote/peerCommands.hpp"
#include "wcxMutation.hpp"
#include "wcxStorage.hpp"
#include "wcxBackend.hpp"
#include "archiveExtractJob.hpp"
#include "commonLibs/operations/providerInteractionTask.hpp"
#include "qtViewerHost.hpp"
#include "audio/audioSession.hpp"
#include "quickVideo.hpp"
#include "system/systemCommands.hpp"
#include "HyperCommander/UIs/audioPopover.hpp"
#include "HyperCommander/UIs/audioTitleWidget.hpp"
#include <fmwidgets/WindowChrome.h>
#include <QStandardPaths>
#include "document/documentOpenController.hpp"
#include "HyperCommanderUpdater/updateController.hpp"
#include "HyperCommander/UIs/dlgExternalConfigure.hpp"
#include "externalEditorMgr.hpp"
#include "qtPluginHostSettings.hpp"
#include "qtPluginReview.hpp"
#include "pluginHost/pluginApplicationRule.hpp"
#include "nativeMaterializer.hpp"
#include "pluginHost/hostedDataProviders.hpp"
#include <QtConcurrent>
#include "commonLibs/storage/materializedContent.hpp"
#include "commonLibs/storage/nativeNetworkPath.hpp"
#include "HyperCommanderBuiltInPlugin/IsoImage/builtinIso.hpp"
#include <QFileDialog>
#include <QFormLayout>
#include <QDialogButtonBox>
#include "UniqueLibs/qtDialogFrame.hpp"
#include <QtitanGrid.h>

using namespace hc::commands;
using namespace hc::storage;

namespace
{
    Result<hc::operations::FileOperationRequest> NativeFileRequest(const QList<QUrl>& Urls, bool Move, OperationContext Context)
    {
        hc::operations::FileOperationRequest Request;
        Request.operation_ = Move ? hc::operations::FileOperation::Move : hc::operations::FileOperation::Copy;
        std::set<std::string> Seen;
        std::map<LocatorKind, std::shared_ptr<IStorageProvider>> Readers;
        for (const auto& Url : Urls) {
            if (Context.stopToken_.stop_requested()) return Error{ErrorCategory::Cancelled, "file-import-cancelled"};
            if (!Url.isLocalFile()) return Error{ErrorCategory::InvalidRequest, "absolute-source-required"};
            const auto Path = QDir::toNativeSeparators(QDir::cleanPath(Url.toLocalFile()));
            if (!QDir::isAbsolutePath(Path) || Path.contains(QChar::Null)) return Error{ErrorCategory::InvalidRequest, "absolute-source-required"};
            Locator Location{Path.startsWith("\\\\") && !Path.startsWith("\\\\?\\") ? LocatorKind::Smb : LocatorKind::Local, Path.toStdString()};
            if (Path.startsWith("\\\\?\\UNC\\", Qt::CaseInsensitive)) Location.kind_ = LocatorKind::Smb;
            if (!Seen.insert(Path.toCaseFolded().toStdString()).second) continue;
            auto& Reader = Readers[Location.kind_];
            if (!Reader) Reader = MakeNativeReadProvider(Location.kind_);
            auto Entry = Reader->Resolve(Location, Context).get();
            if (!Entry.HasValue()) return Entry.Failure();
            Request.sources_.push_back({std::move(Entry.Value()), Reader, MakeNativeWritableStorage(Location.kind_, Reader)});
        }
        if (Request.sources_.empty()) return Error{ErrorCategory::InvalidRequest, "file-selection-empty"};
        // 휴지통에서 끌어오거나 복사한 파일은 원래 이름으로 꺼낸다.
        const auto Ready = hc::recycle::Adapt(Request, hc::recycle::Transfer::Take);
        if (!Ready.HasValue()) return Ready.Failure();
        return Request;
    }

    class ShortcutDropTask final : public hc::operations::IJobTask
    {
    public:
        ShortcutDropTask(QStringList Paths, QString Destination) : paths_(std::move(Paths)), destination_(std::move(Destination)) {}
        static QString targetPath(const QString& Destination, const QString& Name, int Suffix = 1)
        {
            return QDir(Destination).filePath(Name + (Suffix == 1 ? QString{} : QString(" (%1)").arg(Suffix)) + ".lnk");
        }
        hc::operations::JobStep Advance(hc::operations::JobStepContext Context) override
        {
            using namespace hc::operations;
            JobStep Step;
            const auto Fail = [&](const QString& Message) {
                Step.next_ = JobState::Failed; Step.error_ = Error{ErrorCategory::Unavailable, Message.toStdString()}; return Step;
            };
            if (Context.operation_.stopToken_.stop_requested()) { Step.next_ = JobState::Cancelled; return Step; }
            if (next_ >= paths_.size()) { Step.next_ = JobState::Completed; return Step; }
            const auto Path = paths_[next_];
            const auto Name = QFileInfo(Path).fileName();
            if (!QDir::isAbsolutePath(Path) || Path.contains(QChar::Null) || Name.isEmpty()) return Fail(QObject::tr("바로 가기 원본 경로가 올바르지 않습니다: %1").arg(Path));
            // Publish a complete .lnk with a non-replacing rename. Existing
            // shortcuts and files remain untouched, including concurrent creates.
            QTemporaryDir Staging(QDir(destination_).filePath(".hc-shortcuts-XXXXXX"));
            if (!Staging.isValid()) return Fail(QObject::tr("바로 가기를 만들 폴더에 쓸 수 없습니다: %1").arg(destination_));
            QFile Source(Path);
            const auto Temporary = Staging.filePath("shortcut.lnk");
            if (!Source.link(Temporary)) return Fail(QObject::tr("바로 가기를 만들 수 없습니다: %1\n%2").arg(Path, Source.errorString()));
            QFile Shortcut(Temporary);
            bool Created = false;
            for (int Suffix = 1; Suffix <= 10000; ++Suffix) {
                const auto Target = targetPath(destination_, Name, Suffix);
                if (Context.tryReserveWrite_ && !Context.tryReserveWrite_(FileOperationLane({LocatorKind::Local, Target.toStdString()}))) continue;
                if (Shortcut.rename(Target)) { Created = true; break; }
                const QFileInfo Existing(Target);
                if (!Existing.exists() && !Existing.isSymbolicLink()) return Fail(QObject::tr("바로 가기를 저장할 수 없습니다: %1\n%2").arg(Target, Shortcut.errorString()));
            }
            if (!Created) return Fail(QObject::tr("사용 가능한 바로 가기 이름을 찾을 수 없습니다: %1").arg(Name));
            ++next_;
            Step.item_ = ItemOutcome{Path.toStdString(), ItemOutcome::Status::Completed, {}, true, false};
            JobProgress Progress; Progress.currentItem_ = Path.toStdString(); Progress.source_ = Path.toStdString();
            Progress.destination_ = destination_.toStdString(); Progress.itemsDone_ = next_; Progress.plannedItems_ = paths_.size(); Step.progress_ = std::move(Progress);
            return Step;
        }
        std::vector<Error> Finalize(hc::operations::JobState) override { return {}; }
    private:
        QStringList paths_;
        QString destination_;
        qsizetype next_ = 0;
    };

    QByteArray NativeClipboardToken(const QMimeData* Mime)
    {
        if (Mime && Mime->hasFormat(hc::remote::LocationMime)) {
            const auto Bytes = Mime->data(hc::remote::LocationMime);
            return hc::remote::DecodeLocations(Bytes).isEmpty() ? QByteArray{} : hc::crypto::Sha256::Hash(Bytes);
        }
        if (!Mime || !Mime->hasUrls()) return {};
        QJsonArray Urls;
        for (const auto& Url : Mime->urls()) {
            if (!Url.isLocalFile() || Url.toLocalFile().contains(QChar::Null)) return {};
            Urls.append(Url.toString(QUrl::FullyEncoded));
        }
        if (Urls.isEmpty()) return {};
        return hc::crypto::Sha256::Hash(QJsonDocument(QJsonObject{{"urls", Urls},
            {"effect", QString::fromLatin1(Mime->data("application/x-qt-windows-mime;value=\"Preferred DropEffect\"").toBase64())}}).toJson(QJsonDocument::Compact));
    }
    template<class T> std::shared_ptr<T> WorkerOwned(std::shared_ptr<T> Value)
    {
        auto* Pointer = Value.get();
        return std::shared_ptr<T>(Pointer, [Owner = std::move(Value)](T*) mutable {
            (void)QtConcurrent::run([Owner = std::move(Owner)] {});
        });
    }
    QString MetadataText(const Result<hc::plugins::MetadataValue>& Value)
    {
        using namespace hc::plugins;
        if (!Value.HasValue()) return hc::ui::ErrorText(Value.Failure());
        if (Value.Value().status_ == MetadataStatus::Delayed) return QObject::tr("계산 지연");
        if (Value.Value().status_ == MetadataStatus::OnDemand) return QObject::tr("요청 시 계산");
        QString Text;
        std::visit([&Text](const auto& Item) {
            using Type = std::decay_t<decltype(Item)>;
            if constexpr (std::is_same_v<Type, std::string>) Text = QString::fromStdString(Item);
            else if constexpr (std::is_same_v<Type, bool>) Text = Item ? QObject::tr("예") : QObject::tr("아니요");
            else if constexpr (!std::is_same_v<Type, std::monostate>) Text = QString::number(Item);
        }, Value.Value().value_);
        return Text;
    }
    class QtExecutor final : public IExecutor
    {
    public:
        explicit QtExecutor(QObject* Owner) : owner_(Owner) {}
        bool Post(std::function<void()> Work) override
        {
            const auto App = QCoreApplication::instance();
            if (!App) return false;
            // The application is the stable delivery context. The owner guard is
            // examined on the GUI thread, so deleting a tab/window drops its work.
            return QMetaObject::invokeMethod(App, [Owner = owner_, Work = std::move(Work)] { if (Owner) Work(); }, Qt::QueuedConnection);
        }
    private:
        QPointer<QObject> owner_;
    };
    // 기존 사용자의 menu-bar.json 도구 메뉴 끝에 오디오 하위 메뉴를 한 번만 넣는다.
    // 표식(general.menuMigrations)이 있으면 사용자가 지웠어도 다시 넣지 않는다.
    // Marker: 마이그레이션 표식, ItemId: 기본 메뉴의 도구 항목 id, Needle: 이미 쓰고 있으면 넣지 않을 명령 접두사.
    void MigrateMenuItem(const QString& Path, const QByteArray& BuiltIn, const QString& Marker, const QString& ItemId, const QByteArray& Needle, const QString& ParentId = {}, const QString& RootId = "tools")
    {
        auto& Settings = hc::settings::AppSettings();
        auto General = Settings.Read(hc::settings::Section::General).toObject();
        auto Done = General.value("menuMigrations").toArray();
        if (Done.contains(QJsonValue(Marker))) return;
        const auto Mark = [&] { Done.append(Marker); General["menuMigrations"] = Done; Settings.Put(hc::settings::Section::General, General); };
        QFile File(Path);
        // 첫 실행은 새 메뉴가 든 기본 파일을 그대로 복사한다.
        if (!File.exists()) { Mark(); return; }
        if (File.size() > 1024 * 1024 || !File.open(QIODevice::ReadOnly)) return;
        const auto Bytes = File.readAll(); File.close();
        auto Root = QJsonDocument::fromJson(Bytes).object(); auto Menus = Root["menus"].toArray();
        if (Menus.isEmpty()) return;
        if (ItemId=="tag") {
            if (!hc::tag::InsertTagMenu(Menus)) { Mark(); return; }
            Root["menus"]=Menus;
            const auto Next=QJsonDocument(Root).toJson();
            QSaveFile Save(Path);
            if (Save.open(QIODevice::WriteOnly) && Save.write(Next)==Next.size() && Save.commit()) Mark();
            return;
        }
        QJsonObject Stock;
        for (const auto& Menu : QJsonDocument::fromJson(BuiltIn).object()["menus"].toArray())
            if (Menu.toObject()["id"] == RootId)
                for (const auto& Item : Menu.toObject()["items"].toArray()) {
                    if (ParentId.isEmpty() && Item.toObject()["id"] == ItemId) Stock = Item.toObject();
                    else if (Item.toObject()["id"] == ParentId)
                        for (const auto& Child : Item.toObject()["items"].toArray()) if (Child.toObject()["id"] == ItemId) Stock = Child.toObject();
                }
        // 이미 그 명령을 쓰거나 같은 id가 있으면 사용자 구성을 존중한다.
        if (Stock.isEmpty() || Bytes.contains(Needle) || Bytes.contains("\"" + ItemId.toUtf8() + "\"")) { Mark(); return; }
        bool Inserted = false;
        for (qsizetype Index = 0; Index < Menus.size() && !Inserted; ++Index) {
            auto Menu = Menus[Index].toObject();
            if (Menu["id"] != RootId) continue;
            auto Items = Menu["items"].toArray();
            if (ItemId == "search-window") {
                for (qsizetype I = 0; I < Items.size(); ++I) {
                    if (Items[I].toObject()["command"] != "hc.search.everything") continue;
                    Items.insert(I + 1, Stock); Inserted = true; break;
                }
            }
            else if (ParentId.isEmpty()) { Items.append(QJsonObject{{"type", "separator"}}); Items.append(Stock); Inserted = true; }
            else for (qsizetype Child = 0; Child < Items.size(); ++Child) {
                auto Parent = Items[Child].toObject(); if (Parent["id"] != ParentId) continue;
                auto Children = Parent["items"].toArray(); Children.append(Stock); Parent["items"] = Children; Items[Child] = Parent; Inserted = true; break;
            }
            Menu["items"] = Items; Menus[Index] = Menu;
        }
        if (!Inserted) { Mark(); return; }
        Root["menus"] = Menus;
        const auto Next = QJsonDocument(Root).toJson();
        QSaveFile Save(Path); Save.setDirectWriteFallback(false);
        if (Save.open(QIODevice::WriteOnly) && Save.write(Next) == Next.size() && Save.commit()) Mark();
        else qWarning().noquote() << "menu migration failed:" << Marker << Path << Save.errorString();
    }
    QModelIndex SourceIndex(QModelIndex Index)
    {
        while (const auto Proxy = qobject_cast<const QAbstractProxyModel*>(Index.model())) Index = Proxy->mapToSource(Index);
        return Index;
    }
    // A single move opens its document on the next event turn, after the cursor has been painted.
    // Once moves follow each other, wait until they settle: a held key must not open every file on its way.
    constexpr int PreviewQuietMs = 50;
    constexpr int PreviewBurstMs = 80;

    // A row number is only a hint. Sorting, live updates and a queued dispatch may
    // all change it. Check the captured identity before borrowing a provider.
    QList<QModelIndex> DocumentRows(CFSModel* Model, const CommandContext& Context, const QModelIndex& Cursor)
    {
        const auto& Ids = Context.selection_;
        QList<QModelIndex> Rows(qsizetype(Ids.size()));
        auto Remaining = Rows.size();
        const auto Match = [&](const QModelIndex& Index) {
            if (!Index.isValid() || Index.model() != Model) return;
            const auto Entry = Model->GetFileInfo(Index);
            if (!Entry || !Entry->storageEntry_) return;
            for (qsizetype I = 0; I < Rows.size(); ++I) {
                if (!Rows[I].isValid() && Ids[I] == Entry->storageEntry_->id_) {
                    Rows[I] = Index;
                    --Remaining;
                }
            }
        };
        Match(SourceIndex(Cursor));
        for (int Row = 0, Count = Model->rowCount(); Remaining && Row < Count; ++Row)
            Match(Model->index(Row, 0));
        return Rows;
    }
    CmpPanel* PanelOf(QObject* Object)
    {
        for (auto* Parent = Object; Parent; Parent = Parent->parent())
            if (auto* Panel = qobject_cast<CmpPanel*>(Parent)) return Panel;
        return nullptr;
    }
    CFSModel* PanelModel(CmpPanel* Panel)
    {
        if (!Panel) return nullptr;
        const auto View = qobject_cast<CGridView*>(Panel->GetFocusView(Panel->CurrentTabIndex()));
        return View ? qobject_cast<CFSModel*>(View->BaseModel()) : nullptr;
    }
    // 복사를 시작할 때 고른 대상이 아직 그 탭의 목록인가. 셋 이상이면 도구 화면이나 미리 보기에 가린 폴더도 대상이 된다.
    bool StillTarget(const CFSModel* Model)
    {
        auto* Panel = PanelOf(const_cast<CFSModel*>(Model));
        if (PanelModel(Panel) == Model) return Panel != nullptr;
        const auto* Set = Panel ? CPanelSet::Owner(Panel) : nullptr;
        return Set && Set->Count() > 2 && Panel->FindTab(Model->property("hc.tabId").toString()) >= 0;
    }
    Result<hc::operations::ArchiveMoveEndpoint> ArchiveEndpoint(const CFSModel* ArchiveModel, bool BatchRename = false)
    {
        if (!ArchiveModel || !ArchiveModel->ProviderEnabled() || !ArchiveModel->CanUseSnapshot() || !ArchiveModel->SnapshotProvider() || !ArchiveModel->GetRoot())
            return Error{ErrorCategory::Unsupported, "archive-destination-not-open"};
        const auto Pack = dynamic_cast<nsHC::CFSPack*>(ArchiveModel->GetRoot().get());
        if (!Pack || !Pack->GetWCX()) return Error{ErrorCategory::Unsupported, "archive-plugin-required"};
        // 원격 압축 파일은 받아 온 사본이다. 사본을 고치면 원본은 그대로인데 성공으로 보인다.
        if (Pack->property("hc.remoteMount").isValid()) return Error{ErrorCategory::Unsupported, "remote-archive-read-only"};
        const auto Policy = Pack->GetWCX()->WritePolicy(BatchRename); if (!Policy.HasValue()) return Policy.Failure();
        hc::operations::ArchiveMoveEndpoint Value{Pack->ReadLocation("/"), ArchiveModel->SnapshotProvider()};
        const auto Change = [Plugin = Pack->GetWCX()->PluginPath().toStdString(), Root = Value.root_, Limits = Value.limits_, Backend = Pack->GetWCX()->Backend()](
            std::shared_ptr<IStorageProvider> Reader) -> hc::operations::ArchiveBegin {
            return [=](OperationContext Context) { return BeginWcxMutation(Plugin, Root, Reader, {}, Limits, std::move(Context), {}, Backend); };
        };
        Value.begin_ = Change(Value.reader_);
        Value.reopen_ = [Change, Open = Pack->ReaderFactory()] {
            auto Reader = Open();
            return std::pair{Reader, Change(Reader)};
        };
        return Value;
    }

    // 압축 파일이 바뀌면 그 안의 어느 폴더를 보고 있든 다시 읽어야 한다.
    bool ShowsRemote(const Locator& Current, const Locator& Changed) { return Changed == Current || SameArchiveContainer(Changed, Current); }

    void RefreshChangedLocations(CFSModel* Model, std::vector<Locator> Locations)
    {
        // An in-flight listing can still publish names captured before the change.
        // Let it finish, then check where the tab actually landed before reading again.
        const auto Refresh = [Model, Locations = std::move(Locations)] {
            // A newer read started after completion already covers this change.
            if (Model->IsLoading() || !Model->GetRoot()) return;
            const auto Current = Model->GetRoot()->ReadLocation(Model->GetCurrentPathWithRoot());
            const auto Native = [](const Locator& At) { return At.kind_ == LocatorKind::Local || At.kind_ == LocatorKind::Smb; };
            const auto Folder = QDir::cleanPath(QString::fromStdString(Current.root_));
            if (std::any_of(Locations.begin(), Locations.end(), [&](const Locator& At) {
                    if (hc::remote::panel::IsRemote(Current)) return ShowsRemote(Current, At);
                    return (At.kind_ == Current.kind_ || (Native(At) && Native(Current)))
                        && QDir::cleanPath(QString::fromStdString(At.root_)).compare(Folder, Qt::CaseInsensitive) == 0;
                })) Model->Refresh();
        };
        if (!Model->IsLoading()) Refresh();
        else QObject::connect(Model, &CFsModelT::sigRefreshCompleted, Model, Refresh,
            Qt::ConnectionType(Qt::QueuedConnection | Qt::SingleShotConnection));
    }

    QVector<QModelIndex> SelectedEntries(CFSModel* Model, const CommandContext& Context)
    {
        QSet<QString> Pending;
        for (const auto& Id : Context.selection_) Pending.insert(QString::fromStdString(Serialize(Id)));
        QHash<QString, QModelIndex> Found;
        // Resolve the captured identities once, retaining invocation order and
        // invalid indexes for entries which disappeared while a dialog was open.
        for (int Row = 0; Row < Model->rowCount() && !Pending.isEmpty(); ++Row) {
            const auto Index = Model->index(Row, 0); const auto Item = Model->GetFileInfo(Index);
            if (!Item || Item->Name_ == "..") continue;
            const auto Key = QString::fromStdString(Serialize(Item->storageEntry_ ? Item->storageEntry_->id_
                : ResourceId{{"legacy"}, Item->Name_.toStdString(), IdentityScope::NavigationSession, {}}));
            if (Pending.remove(Key)) Found.insert(Key, Index);
        }
        QVector<QModelIndex> Result; Result.reserve(Context.selection_.size());
        for (const auto& Id : Context.selection_) Result.append(Found.value(QString::fromStdString(Serialize(Id))));
        return Result;
    }
}

std::shared_ptr<IExecutor> MakeQtExecutor(QObject* Owner) { return std::make_shared<QtExecutor>(Owner); }

// What the comic forms need from the program: jobs, passwords and the status line.
class CommandUiBridge::ComicBridge final : public hc::comic::ComicHost
{
public:
    explicit ComicBridge(CommandUiBridge* Owner) : owner_(Owner), window_(Owner->Current()) {}
    hc::storage::Result<std::string> Submit(hc::operations::PreparedJob Job, const QString& Label, const QStringList& Paths,
        std::function<void(const hc::operations::JobResult&)> Done, bool Background) override
    {
        auto Started = owner_->fileJobs_->Submit(std::move(Job), Label, {}, {}, Background, false);
        if (!Started.HasValue()) return Started.Failure();
        const auto Id = Started.Value().id_;
        QStringList Folders;
        for (const auto& Path : Paths)
            if (const auto Folder = QFileInfo(Path).absolutePath(); !Folders.contains(Folder)) Folders << Folder;
        std::vector<Locator> Affected;
        for (const auto& Folder : std::as_const(Folders)) Affected.push_back({Folder.startsWith("//") ? LocatorKind::Smb : LocatorKind::Local, Folder.toStdString()});
        owner_->affectedLocations_[Id] = std::move(Affected);
        owner_->jobCompletions_[Id] = std::move(Done);
        owner_->fileJobs_->ReportElsewhere(Id);
        return Id;
    }
    std::optional<hc::operations::JobSnapshot> Snapshot(const std::string& Id) const override
    {
        const auto Found = owner_->fileJobs_->Scheduler().Snapshot(Id);
        return Found.HasValue() ? std::optional(Found.Value()) : std::nullopt;
    }
    void Cancel(const std::string& Id) override { (void)owner_->fileJobs_->Scheduler().Control({Id}, hc::operations::JobControl::Cancel); }
    void Prepare(hc::storage::OperationContext& Context) const override { Context.passwordPrompt_ = hc::plugins::PromptArchivePassword; }
    void Message(const QString& Text) override { CommandScope Scope(*owner_, {window_}); owner_->statusMessage(Text); }
    void OpenEditor(const QString& Path) override { CommandScope Scope(*owner_, {window_}); owner_->OpenRegistrySourceEditor(Path); }
    QString History() const override { return hc::comic::HistoryFolder(); }
    hc::comic::LookupPort* Lookup() override { return owner_->comicLookup_.get(); }
    void RememberRar(hc::comic::ComicSettings::RarPolicy Policy) override { auto Settings = hc::comic::ComicSettings::Load(); Settings.rar_ = Policy; Settings.Save(); }
    void OpenServices() override { QMainOpts Options(window_->main_); Options.ShowTagServices(); Options.exec(); }
    void OpenSettings() override { QMainOpts Options(window_->main_); Options.ShowComicSettings(); Options.exec(); }
    void KeepFocus() override { if (auto* Main = qobject_cast<QMainUI*>(window_->main_.data())) Main->KeepInputFocus(); }
private:
    CommandUiBridge* owner_;
    CommandWindow* window_;
};

// What the recycle bin view needs from the program: the panels, the selection and the job line.
class CommandUiBridge::RecycleBridge final : public hc::recycle::Host
{
public:
    explicit RecycleBridge(CommandUiBridge* Owner) : owner_(Owner), window_(Owner->Current()) {}
    QWidget* Window() const override { return window_->main_; }
    CmpPanel* ActivePanel() const override { return window_->activePanel_; }
    CmpPanel* OtherPanel() const override
    {
        const auto* Set = CPanelSet::Of(window_->Main());
        return Set ? Set->Target(window_->activePanel_) : nullptr;
    }
    CFSModel* Model(CmpPanel* Panel) const override { return Panel ? PanelModel(Panel) : nullptr; }
    std::vector<EntrySnapshot> Selection(const QModelIndex& Index) const override
    {
        std::vector<EntrySnapshot> Output;
        CommandScope Scope(*owner_, {window_});
        const auto Context = owner_->captureFiles(Index, false);
        auto* Model = owner_->findModel(Context.tabId_);
        if (!Model) return Output;
        if (Context.selectionManifest_) {
            auto Page = Context.selectionManifest_->Read(0, 256, {});
            return Page.HasValue() ? std::move(Page.Value().entries_) : Output;
        }
        for (const auto& At : SelectedEntries(Model, Context))
            if (const auto Item = At.isValid() ? Model->GetFileInfo(At) : nsHC::TySpFileSource{}; Item && Item->storageEntry_) Output.push_back(*Item->storageEntry_);
        return Output;
    }
    bool HasSelection() const override
    {
        const auto* Panel = window_->activePanel_.data(); auto* Model = PanelModel(window_->activePanel_);
        auto* View = Panel ? qobject_cast<CGridView*>(Panel->GetFocusView(Panel->CurrentTabIndex())) : nullptr;
        if (!View || !Model || View->BaseModel() != Model) return false;
        const auto Cursor = SourceIndex(View->CursorIndexForMenu());
        if (const auto Item = Cursor.isValid() && Cursor.model() == Model ? Model->GetFileInfo(Cursor) : nsHC::TySpFileSource{}; Item && Item->Name_ != "..") return true;
        return !View->SelectedSourceIndexes().isEmpty();
    }
    std::uint64_t SelectionCount(const QModelIndex& Index) const override
    {
        CommandScope Scope(*owner_, {window_});
        const auto Context = owner_->captureFiles(Index, false);
        return Context.selectionManifest_ ? Context.selectionManifest_->Count() : Context.selection_.size();
    }
    hc::ui::RecycleEntry Describe(const EntrySnapshot& Entry) const override
    {
        hc::ui::RecycleEntry Output{QString::fromStdString(Entry.name_), {}, {}, Entry.directory_};
        if (const auto Size = hc::recycle::RecordedSize(Entry); Size || !Entry.directory_)
            Output.size_ = GetFormattedSizeText(qint64(Size.value_or(Entry.size_)), static_cast<TyEnSizeStyle>(hc::settings::AppSettings().SizeStyle(false)));
        else Output.size_ = tr("폴더");
        // 목록이 이미 그린 그림을 쓴다. 디스크를 다시 읽지 않는다.
        auto* Model = PanelModel(window_->activePanel_);
        for (int Row = 0; Model && Row < qMin(Model->rowCount(), 4096); ++Row) {
            const auto At = Model->index(Row, 0); const auto Item = Model->GetFileInfo(At);
            if (!Item || !Item->storageEntry_ || Item->storageEntry_->locator_ != Entry.locator_) continue;
            const auto Decoration = At.data(Qt::DecorationRole);
            Output.icon_ = Decoration.typeId() == QMetaType::QIcon ? Decoration.value<QIcon>() : QIcon(Decoration.value<QPixmap>());
            break;
        }
        return Output;
    }
    Result<std::string> Submit(hc::operations::FileOperationRequest Request, std::vector<Locator> Affected,
        std::function<void(const hc::operations::JobResult&)> Done) override
    {
        auto Started = owner_->fileJobs_->Submit(std::move(Request), OperationContext{});
        if (!Started.HasValue()) return Started.Failure();
        owner_->affectedLocations_[Started.Value().id_] = std::move(Affected);
        if (Done) owner_->jobCompletions_[Started.Value().id_] = window_->recycle_->WhileOpen(std::move(Done));
        return Started.Value().id_;
    }
    void Send(const QModelIndex& Index, bool AllowReadOnly, std::function<void(const hc::operations::JobResult&)> Done) override
    {
        CommandScope Scope(*owner_, {window_});
        CommandInvocation Invocation;
        Invocation.id_ = "hc.file.delete"; Invocation.source_ = "ui"; Invocation.permissions_.insert("file-write");
        Invocation.context_ = owner_->captureFiles(Index, false);
        Invocation.correlationId_ = QUuid::createUuid().toString(QUuid::Id128).toStdString();
        Invocation.parameters_["deleteMode"] = std::string("recycle");
        Invocation.parameters_["allowReadOnly"] = AllowReadOnly; Invocation.parameters_["confirmed"] = true;
        if (Done) owner_->pendingCompletions_[Invocation.correlationId_] = window_->recycle_->WhileOpen(std::move(Done));
        owner_->submitFileInvocation(std::move(Invocation), "hc.file.delete");
    }
    void SendPaths(const QStringList& Paths, bool AllowReadOnly, std::function<void(const hc::operations::JobResult&)> Done) override
    {
        QList<QUrl> Urls; for (const auto& Path : Paths) Urls.append(QUrl::fromLocalFile(Path));
        using Loaded = Result<hc::operations::FileOperationRequest>;
        auto* Watcher = new QFutureWatcher<Loaded>(window_);
        QObject::connect(Watcher, &QFutureWatcher<Loaded>::finished, window_, [this, Watcher, AllowReadOnly, Done = std::move(Done)]() mutable {
            CommandScope Scope(*owner_, {window_});
            auto Request = Watcher->result(); Watcher->deleteLater();
            const auto Fail = [this](const Error& Error) { hc::ui::MessageDialog::warning(window_->main_, tr("휴지통으로 이동"), hc::ui::ErrorText(Error)); };
            if (!Request.HasValue()) { Fail(Request.Failure()); return; }
            auto& Value = Request.Value();
            Value.operation_ = hc::operations::FileOperation::Delete; Value.deleteMode_ = hc::operations::DeleteMode::Recycle; Value.confirmDelete_ = false;
            Value.readOnly_ = AllowReadOnly ? hc::operations::ReadOnlyPolicy::Allow : hc::operations::ReadOnlyPolicy::Ask;
            std::vector<Locator> Affected;
            for (const auto& Source : Value.sources_) {
                auto Parent = Source.entry_.locator_; Parent.root_ = hc::recycle::ParentFolder(QString::fromStdString(Parent.root_)).toStdString();
                if (std::ranges::find(Affected, Parent) != Affected.end()) continue;
                std::ranges::copy(hc::recycle::BinLocations(QString::fromStdString(Parent.root_).left(3)), std::back_inserter(Affected));
                Affected.push_back(std::move(Parent));
            }
            if (const auto Started = Submit(std::move(Value), std::move(Affected), std::move(Done)); !Started.HasValue()) Fail(Started.Failure());
        });
        Watcher->setFuture(QtConcurrent::run([Urls] { return NativeFileRequest(Urls, true, {}); }));
    }
    void PromptDelete(const QModelIndex& Index) override { CommandScope Scope(*owner_, {window_}); owner_->PromptFileOperation("hc.file.delete", "ui", Index); }
    void Message(const QString& Text) override { CommandScope Scope(*owner_, {window_}); owner_->statusMessage(Text); }
private:
    CommandUiBridge* owner_;
    CommandWindow* window_;
};

CommandUiBridge::CommandUiBridge(QWidget* Main) : QObject(Main), executor_(MakeQtExecutor(this)),
    registry_(std::make_shared<CommandRegistry>()), events_(hc::operations::FileJobService::Events())
{
    auto* Owner = Attach(Main);
    dispatcher_ = std::make_unique<CommandDispatcher>(registry_, events_);
    GitPanel::Initialize();
    auto Commands = hc::defaults::BusCommands();
    for (const auto& Command : GlobalBuiltInCMDs) {
        const auto Id = hc::ui::CommandId(Command.Name);
        if (Id.startsWith("hc.git.") || Id.startsWith("hc.book.")) Commands.push_back({Id.toStdString()});
    }
    for (auto& Descriptor : Commands) if (Descriptor.id_ == "hc.file.copy") {
        Descriptor.parameters_["gitDate"] = {hc::commands::ParameterType::String, false};
        Descriptor.parameters_["gitFiltered"] = {hc::commands::ParameterType::Boolean, false};
    }
    for (const auto& Descriptor : Commands)
    {
        const auto Registered = registry_->Register(Descriptor, {
            [Guard = QPointer<CommandUiBridge>(this)](const CommandInvocation& Invocation) {
                const SupportDecision Closed{Availability::Unsupported, "tab-closed"};
                if (!Guard) return Closed;
                const auto It = Guard->origins_.find(Invocation.correlationId_);
                if (It == Guard->origins_.end()) return Closed;
                CommandScope Scope(*Guard, It->second);
                if (!Guard->sameTab(It->second)) return Closed;
                const bool Available = (Guard->findModel(Invocation.context_.tabId_)
                    || ((Invocation.id_ == "hc.navigate.systemEnvironment" || Invocation.id_ == "hc.navigate.systemProcesses" || Invocation.id_ == "hc.navigate.systemServices" || Invocation.id_ == "hc.navigate.systemRegistry" || Invocation.id_ == "hc.system.registry.open") && Guard->activePanel())
                    || Guard->systemTabCommand(Invocation)
                    || Invocation.id_ == "hc.viewer.close" || ((Invocation.id_ == "hc.viewer.quick" || Invocation.id_ == "hc.viewer.followSelection" || Invocation.id_ == "hc.viewer.returnFocus") && Guard->quick().view_));
                return SupportDecision{Available ? Availability::Supported : Availability::Unsupported, Available ? "tab-available" : "tab-closed"};
            },
            [Guard = QPointer<CommandUiBridge>(this)](const CommandInvocation& Invocation) -> Result<CommandOutcome> {
                if (!Guard) return Error{ErrorCategory::Cancelled, "window-closed"};
                const auto It = Guard->origins_.find(Invocation.correlationId_);
                if (It == Guard->origins_.end()) return Error{ErrorCategory::Cancelled, "window-closed"};
                CommandScope Scope(*Guard, It->second);
                if (!Guard->sameTab(It->second)) return Error{ErrorCategory::Cancelled, "tab-closed"};
                return Guard->execute(Invocation);
            }}, executor_);
        Q_ASSERT(Registered.HasValue());
    }
    const auto Forget = [this](const EventEnvelope& Event) { origins_.erase(Event.correlationId_); };
    acceptedSubscription_ = std::move(events_->Subscribe("command.accepted", executor_, Forget, 65536).Value());
    completedSubscription_ = std::move(events_->Subscribe("command.completed", executor_, Forget, 65536).Value());
    auto Subscription = events_->Subscribe("command.failed", executor_, [this](const EventEnvelope& Event) {
        auto Node = origins_.extract(Event.correlationId_);
        auto* Owner = NotifyAt(Node.empty() ? CommandOrigin{} : Node.mapped());
        if (auto* Window = Owner ? qobject_cast<QMainWindow*>(Owner->Main()) : nullptr)
            Window->statusBar()->showMessage(std::get<std::string>(Event.payload_.at("command")).starts_with("hc.navigate.")
                ? QObject::tr("폴더 이동을 완료하지 못했습니다. 경로와 연결 상태를 확인하세요.")
                : std::get<std::string>(Event.payload_.at("command")) == "hc.file.compare" && std::get<std::string>(Event.payload_.at("code")).starts_with("compare-program-")
                ? QObject::tr("HyperCompare를 실행하지 못했습니다. 오류: %1").arg(QString::fromStdString(std::get<std::string>(Event.payload_.at("code"))))
                : std::get<std::string>(Event.payload_.at("command")) == "hc.file.compare"
                ? QObject::tr("비교할 파일 2~3개 또는 폴더 2개를 선택하세요. 양쪽 패널에서는 각각 1개를 선택할 수 있습니다. 오류: %1").arg(QString::fromStdString(std::get<std::string>(Event.payload_.at("code"))))
                : QObject::tr("명령을 실행할 수 없습니다: %1").arg(QString::fromStdString(std::get<std::string>(Event.payload_.at("code")))), 6000);
    }, 65536);
    errorSubscription_ = std::move(Subscription.Value());
    fileJobs_ = new FileJobUi(Main, events_);
    fileJobs_->setParent(this);
    comicLookup_ = std::make_unique<hc::comic::OnlineLookup>(hc::settings::Paths().directory_, [] { return hc::tag::LookupOptions()["days"].toInt(30); });
    audio_ = new hc::audio::AudioSession(this);
    video_ = new QuickVideo(this);
    audio_->SetPlaybackLease([Guard = QPointer<FileJobUi>(fileJobs_)](const QString& Path) {
        return Guard ? Guard->Scheduler().TryReadPath(Path.toStdString()) : std::shared_ptr<void>{};
    });
    connect(audio_, &hc::audio::AudioSession::sigNowPlayingChanged, this, [this](const QString& Key, int State) {
        for (auto* Model : openModels()) Model->SetNowPlaying(Key, State);
        refreshNowPlayingAnimation();
    });
    // 환경 설정을 다시 읽으면(ReloadSettings) 막대 움직임 설정도 바로 따른다.
    connect(audio_, &hc::audio::AudioSession::sigModeChanged, this, &CommandUiBridge::refreshNowPlayingAnimation);
    // 재생 중인 파일은 엔진이 열고 있어 삭제·이동·이름 변경이 공유 위반으로 실패한다(실측). 작업 전에 놓는다.
    fileJobs_->SetBeforeMutation([Session = QPointer<hc::audio::AudioSession>(audio_), Video = QPointer<QuickVideo>(video_)](const QStringList& Paths) {
        if (Session) Session->ReleaseIfTarget(Paths);
        return Video ? Video->Release(Paths) : std::function<void(const std::string&)>{};
    });
    // 강제 종료로 남은 미리 듣기 임시 파일은 시작이 끝난 뒤 정리한다(계획 D20).
    QTimer::singleShot(3000, audio_, [Session = audio_] { Session->RecoverTemporaryFiles(); });
    // 시작을 늦추지 않도록 엔진과 켜 둔 AI 채우기 모델을 나중에 받는다.
    QTimer::singleShot(3000, this, [] { hc::document::ImageUpscaleRuntime::EnsureAll(
        hc::settings::AppSettings().CommittedObject()["documentViews"].toObject()["imageView"].toObject()["watermark"].toObject()["aiFill"].toBool(true)); });
    // The same for the viewers: ended processes' scratch folders, older releases' %TEMP% folders and lease copies
    // of archive/remote/HWP files whose viewer died. Only the product process, never a test that builds this bridge.
    if (!QStandardPaths::isTestModeEnabled() && QCoreApplication::applicationName() == "HyperCommander")
        QTimer::singleShot(3000, this, [] {
            (void)QtConcurrent::run([] {
                const auto Temp = QDir::tempPath();
                hc::scratch::RunStartupCleanup({Temp + "/hc-viewer-content", Temp,
                    QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/HyperCommander/HyperViewer/cache/rhwp"},
                    QDir(hc::defaults::edit::RstRuntimeDirectory()).filePath("shadow"));
            });
        });
    viewers_ = new QtViewerHost(Main, [] {
        const auto Base=QDir::tempPath()+"/hc-viewer-content";QDir().mkpath(Base);
        MaterializationLimits Limits;Limits.maxActiveFiles_=std::numeric_limits<std::size_t>::max();
        return MakeNativeMaterializer(Base.toStdString(),Limits);
    },
        [] { return QPluginHostSettings::ViewerChoices(hc::settings::AppSettings()); },
        [] { return QPluginHostSettings::ViewerSelection(hc::settings::AppSettings()); });
    viewers_->setParent(this);
    viewers_->owner_ = [this] { return mainWidget().data(); };
    viewers_->windows_ = [this] {
        QList<QWidget*> Result;
        for (const auto& Window : windows_) if (Window && Window->Main()) Result.append(Window->Main());
        return Result;
    };
    viewers_->reviewPlugin_ = [this](const QString& Binary) {
        QMainOpts Settings(mainWidget());
        QTimer::singleShot(0, &Settings, [&Settings, Binary] { Settings.ShowPluginSettingsPage(Binary, true); });
        Settings.exec();
    };
    ApplyPackageVerification();
    // Product startup may retain one idle viewer; Qt test mode owns its own
    // session lifecycle and explicitly prepares viewers in the adoption tests.
    if (!QStandardPaths::isTestModeEnabled() && QCoreApplication::applicationName() == "HyperCommander") QTimer::singleShot(500, viewers_, [this] {
        if (qEnvironmentVariableIsSet(hc::packages::VerifyEachOpen)) return;
        const auto Catalog = hc::document::BuildDocumentHandlerCatalog(hc::settings::AppSettings(), QCoreApplication::applicationDirPath());
        const auto Found = Catalog.targets_.find("builtin.hyperviewer");
        if (Found != Catalog.targets_.end() && Found->second.descriptor_.available_) viewers_->PreparePlugin(Found->second.plugin_);
    });
    documents_ = new hc::document::DocumentOpenController(Main, [] {
        return *hc::document::SharedHandlerCatalog(hc::settings::AppSettings());
    }, [this](const auto& Target, auto Inputs, auto Completion) {
        if (Target.automaticViewers_)
            return viewers_->OpenPlugin(Target.plugin_, std::move(Inputs), QString::fromStdString(Target.descriptor_.name_),
                std::move(Completion), Target.automaticViewers_) != nullptr;
        if (Target.descriptor_.delivery_ == hc::document::FileDelivery::OnePerProcess) {
            auto Left = std::make_shared<std::size_t>(Inputs.size()); auto Failed = std::make_shared<bool>(false);
            const auto Ready = [Left, Failed, Completion](bool Success, const QString& Error) { if (*Failed) return; if (!Success) { *Failed = true; Completion(false, Error); } else if (--*Left == 0) Completion(true, {}); };
            for (const auto& Input : Inputs) if (!viewers_->OpenPlugin(Target.plugin_, {Input}, QString::fromStdString(Target.descriptor_.name_), Ready)) return false;
            return true;
        }
        return viewers_->OpenPlugin(Target.plugin_, std::move(Inputs), QString::fromStdString(Target.descriptor_.name_), std::move(Completion)) != nullptr;
    });
    documents_->setParent(this);
    // QMainUI는 닫기 확인을 모두 끝낸 뒤 앱에서 순서대로 정리한다.
    if (qobject_cast<QMainUI*>(Main)) {
        Main->removeEventFilter(fileJobs_);
        viewers_->SetMain(Main);
        documents_->SetMain(Main);
    }
    documents_->owner_ = [this](const QString& Token) -> QWidget* {
        const auto Origin = documentOrigins_.value(Token);
        return Origin.window_ ? Origin.window_->Main() : nullptr;
    };
    documents_->withOwner_ = [this](QWidget* Window, std::function<void()> Invoke) {
        RunFrom(Window, [&](CommandWindow*) { Invoke(); });
    };
    connect(documents_, &hc::document::DocumentOpenController::ConfigureRequested, this, [this] {
        TyStExternalEditorMgr::GetInstance()->Refresh(); CExternalConfigure Dialog(mainWidget()); Dialog.exec();
    });
    connect(documents_, &hc::document::DocumentOpenController::Finished, this, [this](const QString& Token, const QString& Status, const QString& Reason) {
        const auto Origin = Status == "preparing" ? documentOrigins_.value(Token) : documentOrigins_.take(Token);
        auto* Owner = NotifyAt(Origin);
        if (auto* Window = Owner ? qobject_cast<QMainWindow*>(Owner->Main()) : nullptr) {
            if (Status == "failed" || Status == "rejected") {
                const auto Error = hc::ui::DescribeError(Reason);
                Window->statusBar()->showMessage(tr("문서를 열 수 없습니다. %1 [%2]").arg(Error.description_, Error.code_), 8000);
            }
            else if (Status == "cancelled") Window->statusBar()->showMessage(tr("문서 열기를 취소했습니다."), 3000);
            else Window->statusBar()->showMessage(Status == "ready" ? tr("문서를 열었습니다.") : Status == "started" ? tr("편집기를 실행했습니다.") : tr("문서를 준비하고 있습니다…"), 3000);
        }
    });
    fileJobs_->onTracked_ = [Guard = QPointer<CommandUiBridge>(this)](const std::string& Id, const FileJobUi::Place* Previous) -> FileJobUi::Place {
        if (!Guard) return {};
        auto* Owner = Previous ? Guard->For(Previous->window_) : Guard->Current();
        if (!Owner) Owner = Guard->NotifyAt({});
        CommandScope Scope(*Guard, {Owner});
        auto& Origin = Guard->jobOrigins_[Id] = Guard->CaptureOrigin();
        if (Previous) {
            Origin.workspaceId_ = Previous->workspace_;
            Origin.panelId_ = Previous->panel_;
        }
        return {Owner ? Owner->Main() : nullptr, Origin.workspaceId_, Origin.panelId_};
    };
    fileJobs_->notificationWindow_ = [Guard = QPointer<CommandUiBridge>(this)](const std::string& Id) -> QWidget* {
        if (!Guard) return nullptr;
        const auto It = Guard->jobOrigins_.find(Id);
        auto* Owner = Guard->NotifyAt(It == Guard->jobOrigins_.end() ? CommandOrigin{} : It->second);
        return Owner ? Owner->Main() : nullptr;
    };
    fileJobs_->onFinished_ = [Guard = QPointer<CommandUiBridge>(this)](const hc::operations::JobResult& Result) {
        if (!Guard) return;
        auto Ticket = Guard->jobOrigins_.extract(Result.snapshot_.id_);
        auto Origin = Ticket.empty() ? CommandOrigin{} : Ticket.mapped();
        Origin.window_ = Guard->NotifyAt(Origin);
        CommandScope Scope(*Guard, Origin);
        for (const auto& Owner : std::as_const(Guard->windows_)) if (Owner && Owner->Main())
            for (auto* Panel : CPanelSet::All(Owner->Main())) if (Panel->Git()) Panel->Git()->Refresh(GitPanel::RefreshReason::FileJob);
        if (auto Node = Guard->jobCompletions_.extract(Result.snapshot_.id_); !Node.empty())
            QTimer::singleShot(0, Guard, [Guard, Origin, Completion = std::move(Node.mapped()), Result] {
                CommandScope Frame(*Guard, {Guard->NotifyAt(Origin)});
                Completion(Result);
            });
        Guard->video_->Finished(Result);
        if (auto Selection = Guard->jobSelections_.find(Result.snapshot_.id_); Selection != Guard->jobSelections_.end()) {
            const auto Saved = std::move(Selection->second); Guard->jobSelections_.erase(Selection);
            if (Saved && Result.snapshot_.state_ == hc::operations::JobState::Completed && !Result.snapshot_.cancelRequested_
                && Result.snapshot_.completedItems_ > 0 && !Result.snapshot_.skippedItems_ && !Result.snapshot_.failedItems_
                && !Result.snapshot_.error_ && Result.cleanupErrors_.empty()) Saved();
        }
        if (auto Move = Guard->clipboardMoves_.find(Result.snapshot_.id_); Move != Guard->clipboardMoves_.end()) {
            const auto Token = Move->second; Guard->clipboardMoves_.erase(Move);
            if (Token == Guard->clipboardToken_ && Result.snapshot_.state_ == hc::operations::JobState::Completed
                && Result.snapshot_.completedItems_ > 0 && !Result.snapshot_.skippedItems_ && !Result.snapshot_.failedItems_)
                Guard->CancelClipboard();
        }
        if (Result.snapshot_.error_) hc::plugins::OfferPluginReview(Guard->mainWidget(), QString::fromStdString(Result.snapshot_.error_->code_), {}, Guard->viewers_->reviewPlugin_);
        else for (const auto& Item : Result.items_) if (Item.error_ && hc::plugins::OfferPluginReview(Guard->mainWidget(), QString::fromStdString(Item.error_->code_), {}, Guard->viewers_->reviewPlugin_)) break;
        if (auto It = Guard->inlineRenameCompletions_.find(Result.snapshot_.correlationId_); It != Guard->inlineRenameCompletions_.end()) {
            auto Completion = std::move(It->second); Guard->inlineRenameCompletions_.erase(It);
            const bool Success = Result.snapshot_.state_ == hc::operations::JobState::Completed
                && Result.snapshot_.completedItems_ > 0 && Result.snapshot_.skippedItems_ == 0 && Result.snapshot_.failedItems_ == 0;
            using hc::ui::InlineRenameResult;
            auto Outcome = Success ? InlineRenameResult::Completed : InlineRenameResult::Failed;
            if (Result.snapshot_.state_ == hc::operations::JobState::Cancelled) Outcome = InlineRenameResult::Cancelled;
            // Deliver after the refresh below has entered its loading state.
            QTimer::singleShot(0, Guard, [Guard, Origin, Completion = std::move(Completion), Outcome] {
                CommandScope Frame(*Guard, {Guard->NotifyAt(Origin)});
                Completion(Outcome);
            });
        }
        const auto Navigation = Guard->createdFolderNavigation_.find(Result.snapshot_.id_);
        if (Navigation != Guard->createdFolderNavigation_.end()) {
            if (Result.snapshot_.state_ != hc::operations::JobState::Completed) Guard->createdFolderNavigation_.erase(Navigation);
            else { Navigation->second.ready_ = true; Guard->finishCreatedFolderNavigation(); }
        }
        if (auto Focus = Guard->createdFileFocus_.find(Result.snapshot_.id_); Focus != Guard->createdFileFocus_.end()) {
            if (Result.snapshot_.state_ == hc::operations::JobState::Completed) Focus->second.ready_ = true;
            else Guard->createdFileFocus_.erase(Focus);
        }
        if(Result.snapshot_.metadata_.options_.starts_with("security-")) {
            auto Path=QDir::fromNativeSeparators(QString::fromStdString(Result.snapshot_.metadata_.source_));if(Path.startsWith("//?/"))Path=Path.mid(4);
            const auto Parent=QFileInfo(Path).absolutePath();
            for (auto* Model : Guard->openModels())
                if (Model->ProviderEnabled()) RefreshChangedLocations(Model, {{LocatorKind::Local, Parent.toStdString()}});
        }
        if (auto Node = Guard->tagRenames_.extract(Result.snapshot_.id_); !Node.empty() && Node.mapped()) {
            Node.mapped()->BatchFinished();
            const auto& Options = Result.snapshot_.metadata_.options_;
            if (Options.starts_with("rename-record=") && Result.snapshot_.state_ == hc::operations::JobState::Completed) {
                const auto Record = hc::filetools::ReadRenameRecord(hc::filetools::RenameJournalDirectory(), QString::fromStdString(Options.substr(14)));
                if (Record.HasValue() && Record.Value().state_ == hc::filetools::RenameState::Completed) {
                    QHash<QString,QString> Paths;
                    for (const auto& Row : Record.Value().rows_)
                        Paths.insert(QDir::cleanPath(Row.source_.path_),QDir::cleanPath(Row.target_));
                    Node.mapped()->Renamed(Paths);
                }
            }
        }
        if (Result.snapshot_.metadata_.options_.starts_with("rename-record=")) {
            const auto Folder = QDir::cleanPath(QString::fromStdString(Result.snapshot_.metadata_.source_));
            for (auto* Model : Guard->openModels())
                RefreshChangedLocations(Model, {{LocatorKind::Local, Folder.toStdString()}});
        }
        const auto It = Guard->affectedLocations_.find(Result.snapshot_.id_);
        if (It == Guard->affectedLocations_.end()) {
            if (const auto Folders = hc::remote::panel::ChangedFolders(Result.snapshot_.metadata_); Result.snapshot_.external_ && !Folders.empty())
                for (auto* Model : Guard->openModels()) RefreshChangedLocations(Model, Folders);
            return;
        }
        using hc::operations::JobKind;
        const auto Kind = hc::jobs::BaseKind(Result.snapshot_.metadata_.kind_);
        const bool WatchedDeletion = Kind == JobKind::Delete || Kind == JobKind::Recycle;
        const bool WatchedTransfer = Kind == JobKind::Copy || Kind == JobKind::Move;
        for (auto* Model : Guard->openModels()) {
            // 평면 보기는 영향받은 폴더만 다시 확인한다. 기준 폴더 전체를 다시 열거하지 않는다.
            if (Model->IsFlatListing()) {
                QStringList Folders;
                for (const auto& At : It->second)
                    if ((At.kind_ == LocatorKind::Local || At.kind_ == LocatorKind::Smb) && At.nesting_.empty())
                        Folders.append(QDir::toNativeSeparators(QString::fromStdString(At.root_)));
                Model->RefreshFlatLocations(Folders);
                continue;
            }
            // A job may finish while the tab is still reading the old listing.
            // Do not interrupt navigation or discard the completion in that case.
            if (Model->ProviderEnabled() && Model->IsLoading() && !Model->IsSearchResults()) {
                RefreshChangedLocations(Model, It->second);
                continue;
            }
            if (Model->GetRoot() && Model->ProviderEnabled() && !Model->IsLoading())
                for (const auto& At : It->second)
                {
                    if (Model->IsSearchResults()) {
                        bool Affected = false;
                        for (int Row = 0; Row < Model->rowCount(); ++Row) {
                            const auto Item = Model->GetFileInfo(Model->index(Row, 0));
                            if (!Item || !Item->storageEntry_ || Item->storageEntry_->locator_.kind_ != At.kind_) continue;
                            const auto Parent = QFileInfo(QString::fromStdString(Item->storageEntry_->locator_.root_)).absolutePath();
                            if (QDir::cleanPath(QString::fromStdString(At.root_)).compare(QDir::cleanPath(Parent), Qt::CaseInsensitive) == 0) { Affected = true; break; }
                        }
                        if (Affected) { Model->Refresh(); break; }
                        continue;
                    }
                    const auto Current = Model->GetRoot()->ReadLocation(Model->GetCurrentPathWithRoot());
                    if (hc::remote::panel::IsRemote(Current) ? ShowsRemote(Current, At) :
                        Current.kind_ == At.kind_ && QDir::cleanPath(QString::fromStdString(At.root_)).compare(
                        QDir::cleanPath(QString::fromStdString(Current.root_)), Qt::CaseInsensitive) == 0)
                    {
                        QStringList Removed;
                        if ((WatchedDeletion || WatchedTransfer) && (Current.kind_ == LocatorKind::Local || Current.kind_ == LocatorKind::Smb)) {
                            const auto Folder = QDir::cleanPath(QString::fromStdString(Current.root_));
                            // The preview is bounded for large jobs. The continuous native
                            // watch covers the remainder, including skipped and concurrent work.
                            for (const auto& Outcome : Result.items_) {
                                if (!Outcome.sourceRemoved_ || !Outcome.source_ || Outcome.source_->locator_.kind_ != Current.kind_) continue;
                                const QFileInfo Source(QString::fromStdString(Outcome.source_->locator_.root_));
                                if (QDir::cleanPath(Source.absolutePath()) == Folder) Removed.append(Source.fileName());
                            }
                            if (Model->ApplyWatchedFileJob(Removed, WatchedTransfer)) break;
                        }
                        Model->Refresh();
                        break;
                    }
                }
        }
        Guard->affectedLocations_.erase(It);
    };
    fileJobs_->onResubmitted_ = [Guard = QPointer<CommandUiBridge>(this)](const std::string& Id, const hc::operations::FileOperationRequest& Request) {
        if (!Guard) return;
        std::vector<Locator> Affected{Request.destination_};
        for (const auto& Source : Request.sources_) { auto Parent = Source.entry_.locator_; Parent.root_ = QFileInfo(QString::fromStdString(Parent.root_)).absolutePath().toStdString(); Affected.push_back(Parent); }
        Guard->affectedLocations_[Id] = std::move(Affected);
    };
    initializeWindow(Owner);
    connect(QApplication::clipboard(), &QClipboard::dataChanged, this, &CommandUiBridge::updateClipboard);
    updateClipboard();
}

CommandUiBridge::~CommandUiBridge() { clipboardImportStop_.request_stop(); }

void CommandUiBridge::ApplyPackageVerification()
{
    if (QStandardPaths::isTestModeEnabled() || QCoreApplication::applicationName() != "HyperCommander") return;
    auto& Settings = hc::settings::AppSettings();
    const bool Strict = Settings.CommittedObject()["options"].toObject()["verifyPackagesOnOpen"].toBool();
    if (verifyPackagesOnOpen_ == Strict) return;
    verifyPackagesOnOpen_ = Strict;
    hc::packages::ConfigureViewerVerification(this, Settings, Strict);
}

std::function<void()> CommandUiBridge::captureSelectionRemoval(const CommandContext& Context) const
{
    auto* Model = findModel(Context.tabId_);
    if (!Model || !mainWidget()) return {};
    std::set<std::string> Ids;
    for (const auto& Entry : Context.selection_) Ids.insert(Serialize(Entry));
    for (auto* View : mainWidget()->findChildren<CGridView*>()) if (View->BaseModel() == Model) {
        QStringList Keys;
        for (const auto& Index : View->SelectedSourceIndexes()) {
            const auto Entry = Model->GetFileInfo(Index);
            if (Entry && Entry->storageEntry_ && (Context.selectionManifest_ || Ids.contains(Serialize(Entry->storageEntry_->id_))))
                Keys.append(hc::workspace::SelectionKey(*Entry->storageEntry_));
        }
        if (Keys.isEmpty()) return {};
        // Capture before a dialog/worker can change the selection or refresh the
        // panel. Completion removes only the original marks at the same location.
        return [View = QPointer<CGridView>(View), Model = QPointer<CFSModel>(Model),
            Location = Model->property("hc.snapshotLocation").toString(), Keys = std::move(Keys)] {
            if (View && Model && View->BaseModel() == Model
                && Location == Model->property("hc.snapshotLocation").toString()) View->RemoveSelection(Keys);
        };
    }
    return {};
}

void CommandUiBridge::rememberJobSelection(const std::string& Id, const CommandContext& Context)
{
    if (auto Completion = captureSelectionRemoval(Context)) jobSelections_[Id] = std::move(Completion);
}

void CommandUiBridge::bindModels()
{
    if (!mainWidget()) return;
    for (auto* View : mainWidget()->findChildren<CGridView*>()) {
        if (View->property("hc.audioBound").toBool()) continue;
        View->setProperty("hc.audioBound", true);
        View->SetNowPlayingAnimated(audio_ && audio_->NowPlayingState() == 1 && audio_->AnimateNowPlaying());
    }
    for (auto* Model : mainWidget()->findChildren<CFSModel*>())
    {
        Model->SetClipboardCut(cutKeys_, cutRoot_);
        if (audio_) Model->SetNowPlaying(audio_->IsActive() && audio_->Current() ? audio_->Current()->key_ : QString(), audio_->NowPlayingState());
        if (Model->property("hc.tabId").isNull()) Model->setProperty("hc.tabId", QUuid::createUuid().toString(QUuid::Id128));
        const auto Tab = Model->property("hc.tabId").toString();
        models_.insert(Tab, Model);
        if (Model->property("hc.commandSignals").toBool()) continue;
        connect(Model, &QObject::destroyed, this, [this, Tab] { if (!models_.value(Tab)) models_.remove(Tab); });
        Model->setProperty("hc.commandSignals", true);
        const auto Publish = [this, Model](bool Success, const QString& Code) {
            CommandScope Scope(*this, {For(Model)});
            EventEnvelope Event;
            Event.id_ = Success ? "navigation.completed" : "navigation.failed";
            Event.producer_ = "qt-navigation";
            Event.correlationId_ = Model->property("hc.correlation").toString().toStdString();
            Model->setProperty("hc.lastNavigationCorrelation", QString::fromStdString(Event.correlationId_));
            Model->setProperty("hc.lastNavigationError", Success ? QString() : Code);
            Model->setProperty("hc.correlation", QVariant{});
            Event.causationId_ = Event.correlationId_;
            Event.payload_ = {{"tab", Model->property("hc.tabId").toString().toStdString()},
                {"path", Model->GetCurrentPathWithRoot().toStdString()}, {"code", Code.toStdString()}};
            events_->Publish(std::move(Event));
            // A request superseded by the next navigation reports its outcome
            // to automation only; the panel never entered a failed state.
            const bool Visible = !Success && Model->LastNavigationError();
            if (Visible)
                hc::plugins::OfferPluginReview(mainWidget(), Code, {}, viewers_->reviewPlugin_);
            if (Visible)
                if (auto* Window = qobject_cast<QMainWindow*>(mainWidget().data()))
                {
                    const auto Failure = Model->LastNavigationError().value_or(hc::storage::Error{hc::storage::ErrorCategory::Unavailable, Code.toStdString()});
                    Window->statusBar()->showMessage(hc::ui::DescribeNavigationError(Failure, Model->GetCurrentPathWithRoot()).summary_, 6000);
                }
        };
        connect(Model, &CFsModelT::sigChangedDirectory, this, [Publish](const QString&) { Publish(true, {}); });
        connect(Model, &CFsModelT::sigNavigationFailed, this, [Publish](const QString& Code) { Publish(false, Code); });
    }
}

CommandContext CommandUiBridge::Capture(const QModelIndex& Index)
{
    Q_ASSERT(QThread::currentThread() == thread());
    const auto Source = SourceIndex(Index);
    auto* Model = Source.isValid() ? qobject_cast<CFSModel*>(const_cast<QAbstractItemModel*>(Source.model())) : PanelModel(activePanel());
    if (!Model) return {};
    if (!Model->property("hc.commandSignals").toBool()) bindModels();
    CommandContext Context;
    Context.tabId_ = Model->property("hc.tabId").toString().toStdString();
    Context.location_ = Model->WorkspaceLocation();
    if (Source.isValid())
    {
        const auto Entry = Model->GetFileInfo(Source);
        if (Entry)
            Context.selection_.push_back(Entry->storageEntry_ ? Entry->storageEntry_->id_
                : ResourceId{{"legacy"}, Entry->Name_.toStdString(), IdentityScope::NavigationSession, {}});
    }
    return Context;
}

Task<CommandOutcome> CommandUiBridge::Dispatch(const QString& Id, const QVariantMap& Parameters, const QString& Source, const QModelIndex& Index)
{
    if (Id.startsWith("hc.book.") || (!Index.isValid() && Source == "ui")) {
        if (executeBook(Id)) return Ready<CommandOutcome>(CommandOutcome{});
        if (BookPanel::Blocked(bookTarget(),Id)) return Ready<CommandOutcome>(Error{ErrorCategory::Unsupported,"book-command-unavailable"});
    }
    if (activePanel() && activePanel()->Git()->Blocked(Id)) {
        activePanel()->Git()->Execute(Id, Index);
        return Ready<CommandOutcome>(Error{ErrorCategory::Unsupported, "git-read-only"});
    }
    if (activePanel() && Source != "git-view" && (Id.startsWith("hc.git.") || Id == "hc.viewer.quick" ||
        Id == "hc.viewer.close" || Id == "hc.file.compare") &&
        activePanel()->Git()->Execute(Id, Index)) return Ready<CommandOutcome>(CommandOutcome{});
    if (activePanel() && activePanel()->TagEditor() && Id.startsWith("hc.file."))
        return Ready<CommandOutcome>(Error{ErrorCategory::Unsupported,"tag-view-active"});
    CommandInvocation Invocation;
    Invocation.id_ = Id.toStdString();
    Invocation.context_ = Id.startsWith("hc.clipboard.") && Id != "hc.clipboard.paste" ? captureFiles(Index, false)
        : Id.startsWith("hc.viewer.") ? captureFiles(Index, Id != "hc.viewer.open" || Source == "video")
        : Id.startsWith("hc.file.") ? captureFiles(Index, Id == "hc.file.rename") : Capture(Index);
    if (activePanel() && Id.startsWith("hc.navigate.") && Invocation.context_.tabId_.empty()) {
        if (auto* Model=activePanel()->TagSource()) {
            Invocation.context_.tabId_=Model->property("hc.tabId").toString().toStdString();
            Invocation.context_.location_=Model->WorkspaceLocation();
        }
    }
    Invocation.permissions_.insert("navigation");
    if (Id.startsWith("hc.file.") || Id == "hc.clipboard.paste") Invocation.permissions_.insert("file-write");
    Invocation.source_ = Source.toStdString();
    Invocation.correlationId_ = QUuid::createUuid().toString(QUuid::Id128).toStdString();
    for (auto It = Parameters.begin(); It != Parameters.end(); ++It)
    {
        if (It.value().metaType().id() == QMetaType::Bool) Invocation.parameters_[It.key().toStdString()] = It.value().toBool();
        else if (It.value().metaType().id() == QMetaType::QString) Invocation.parameters_[It.key().toStdString()] = It.value().toString().toStdString();
        else if (It.value().metaType().id() == QMetaType::Int || It.value().metaType().id() == QMetaType::LongLong)
            Invocation.parameters_[It.key().toStdString()] = std::int64_t(It.value().toLongLong());
        else return Ready<CommandOutcome>(Error{ErrorCategory::InvalidRequest, "unsupported-ui-parameter"});
    }
    if ((Id == "hc.viewer.open" || Id == "hc.file.edit") && !Invocation.parameters_.contains("requestToken")) {
        if (hc::wfx::IsWfx(Invocation.context_.location_)) if (auto* Model = findModel(Invocation.context_.tabId_)) {
            std::vector<EntrySnapshot> Linked;
            for (const auto& At : DocumentRows(Model, Invocation.context_, commandIndex()))
                if (const auto Entry = At.isValid() ? Model->GetFileInfo(At) : nsHC::TySpFileSource{}; Entry && Entry->storageEntry_) Linked.push_back(*Entry->storageEntry_);
            if (openLinkedFiles(Id, Linked)) return Ready<CommandOutcome>(CommandOutcome{CommandOutcome::Status::Accepted});
        }
        auto Token = captureDocument(Invocation, findModel(Invocation.context_.tabId_));
        if (!Token.HasValue()) {
            if (auto* Window = qobject_cast<QMainWindow*>(mainWidget().data()))
                Window->statusBar()->showMessage(tr("문서를 열 수 없습니다: %1").arg(hc::ui::ErrorText(Token.Failure())), 8000);
            return Ready<CommandOutcome>(Token.Failure());
        }
        Invocation.parameters_["requestToken"] = Token.Value();
    }
    return DispatchInvocation(std::move(Invocation));
}

Task<CommandOutcome> CommandUiBridge::DispatchInvocation(CommandInvocation Invocation)
{
    Q_ASSERT(QThread::currentThread() == thread());
    if (Invocation.correlationId_.empty()) Invocation.correlationId_ = QUuid::createUuid().toString(QUuid::Id128).toStdString();
    const auto Id = Invocation.correlationId_;
    auto Origin = CaptureOrigin();
    // 자동화가 이미 고른 탭은 실행 시점의 활성 탭으로 바꾸지 않는다.
    if (auto* Model = findModel(Invocation.context_.tabId_)) {
        Origin.model_ = Model;
        Origin.tab_ = Model->property("hc.tabId").toString();
        Origin.location_ = Model->property("hc.snapshotLocation").toString();
        Origin.panel_ = PanelOf(Model);
        Origin.panelBound_ = !Origin.panel_.isNull();
    }
    if (!origins_.emplace(Id, Origin).second)
        return Ready<CommandOutcome>(Error{ErrorCategory::InvalidRequest, "duplicate-correlation"});
    auto Result = dispatcher_->Dispatch(std::move(Invocation));
    // 등록·권한 검사에서 바로 거절되면 종료 이벤트가 오지 않는다.
    if (Result.wait_for(std::chrono::seconds(0)) == std::future_status::ready) origins_.erase(Id);
    return Result;
}

std::shared_ptr<hc::script::IScriptHostApi> CommandUiBridge::ScriptApi(std::set<std::string> Permissions)
{
    return std::make_shared<hc::script::CommandScriptApi>(AutomationHost(),std::move(Permissions));
}

namespace
{
    hc::automation::RuleOptions scriptOptions()
    {
        auto& Plugins = hc::columns::PluginFields::Instance();
        return [Fields=Plugins.Fields(),Read=Plugins.Loader(true)](std::stop_token Stop) {
            hc::rules::Options Run;
            Run.stop_ = Stop;
            Run.wdx_ = [Fields,Read,Stop](const QString& Path,const QString& Name,const QString& Key) -> hc::script::ScriptValue {
                for (const auto& Field : Fields) {
                    if (Field.provider_!=hc::columns::ProviderKind::Wdx || Field.group_!=Name) continue;
                    const auto Title = Field.title_.mid(Name.size()+3);
                    if (Key!=Field.id_ && Key!=Title && Key!=Title.section(" [",0,0).section(" {",0,0)) continue;
                    const auto Value = Read(QDir::toNativeSeparators(Path),Field.id_,Stop).value(Field.id_);
                    if (Value.State()==hc::columns::ValueState::Ready) return Value.Display().toStdString();
                }
                return {};
            };
            return Run;
        };
    }
}

hc::automation::Host CommandUiBridge::AutomationHost()
{
    static const std::set<std::string> Exposed{"hc.navigate.path", "hc.navigate.parent", "hc.navigate.refresh", "hc.navigate.forceRefresh", "hc.navigate.open",
        "hc.file.copy", "hc.file.move", "hc.file.rename", "hc.file.mkdir", "hc.file.delete", "hc.file.new"};
    const auto Initial = captureFiles({}, false);
    const auto Guard = QPointer<CommandUiBridge>(this);
    struct Binding {
        CommandOrigin origin_;
        QPointer<CFSModel> model_;
        std::stop_source stop_;
        std::stop_source commandStop_;
        std::unique_ptr<std::stop_callback<std::function<void()>>> runStop_;
        std::unique_ptr<std::stop_callback<std::function<void()>>> ownerStop_;
        QMetaObject::Connection destroyed_;
        ~Binding() { QObject::disconnect(destroyed_); }
    };
    auto Lifetime = std::make_shared<Binding>();
    Lifetime->origin_ = CaptureOrigin();
    Lifetime->model_ = findModel(Initial.tabId_);
    if (Lifetime->model_) Lifetime->destroyed_ = connect(Lifetime->model_, &QObject::destroyed,
        [Stop = Lifetime->stop_]() mutable { Stop.request_stop(); });
    hc::automation::Host Host;
    Host.script_ = std::make_shared<hc::script::Services>();
    Host.script_->events_ = events_;
    if (Lifetime->model_ && Lifetime->model_->ProviderEnabled()) {
        const auto Root = Lifetime->model_->GetCurrentPathWithRoot();
        Host.script_->readers_ = [Root,Options=scriptOptions()](std::stop_token Stop) {
            return hc::rules::ManualReads(Root,Options(Stop));
        };
    }
    Host.script_->workspace_ = [Guard, Lifetime]() -> Result<hc::script::ScriptValue> {
        using Value = hc::script::ScriptValue;
        if (!Guard || !Lifetime->origin_.window_) return Error{ErrorCategory::Cancelled, "script-workspace-closed"};
        CommandScope Scope(*Guard, Lifetime->origin_);
        Value::Array Panes;
        const auto* Set = Guard->panels();
        const auto* Target = Set ? Set->Target(Guard->activePanel()) : nullptr;
        for (auto* Panel : Set ? Set->Panels() : QList<CmpPanel*>{}) {
            const auto Snapshot = Panel->CaptureWorkspace(); Value::Array Tabs;
            for (const auto& Tab : Snapshot.tabs_) Tabs.emplace_back(Value::Object{{"id", Tab.id_.toStdString()},
                {"path", Tab.location_.root_}, {"location", Serialize(Tab.location_)}, {"provider", Tab.provider_.toStdString()}});
            Panes.emplace_back(Value::Object{{"active", Panel == Guard->activePanel()}, {"target", Panel == Target},
                {"activeTab", std::int64_t(Snapshot.active_ + 1)}, {"tabs", std::move(Tabs)}});
        }
        // 다른 워크스페이스는 이름과 패널만 알린다. 아직 열지 않은 것도 저장한 값으로 나온다.
        Value::Array Workspaces;
        if (const auto* Main = qobject_cast<const QMainUI*>(Guard->mainWidget().data()); Main && Main->Workspaces())
            for (const auto* Page : Main->Workspaces()->Pages()) {
                const auto Saved = Page->Capture();
                Value::Array Panels;
                for (const auto& Panel : Saved.panels_)
                    Panels.emplace_back(Value::Object{{"id", Panel.id_.toStdString()}, {"name", Panel.name_.toStdString()},
                        {"active", Panel.id_ == Saved.activePanel_}, {"tabs", std::int64_t(Panel.tabs_.size())}});
                Workspaces.emplace_back(Value::Object{{"id", Saved.id_.toStdString()}, {"name", Saved.name_.toStdString()},
                    {"active", Page == Main->Workspaces()->Current()}, {"open", Page->IsOpened()}, {"panels", std::move(Panels)}});
            }
        return Value(Value::Object{{"panes", std::move(Panes)}, {"workspaces", std::move(Workspaces)}});
    };
    Host.script_->job_ = [Guard](const CommandInvocation& Invocation, const CommandOutcome& Outcome) -> Result<Parameters> {
        if (!Guard) return Error{ErrorCategory::Cancelled, "script-window-closed"};
        if (!Invocation.id_.starts_with("hc.file.")) return Parameters{{"state", std::string("running")}};
        auto Snapshot = Guard->fileJobs_->Scheduler().Snapshot(Outcome.jobId_); if (!Snapshot.HasValue()) return Snapshot.Failure();
        const auto& Job = Snapshot.Value();
        if (Job.correlationId_ != Invocation.correlationId_) return Error{ErrorCategory::StaleRevision, "script-job-changed"};
        return Parameters{{"state", std::string(hc::operations::StateName(Job.state_))}, {"bytes", std::int64_t(Job.progress_.bytesDone_)},
            {"completed", std::int64_t(Job.completedItems_)}, {"failed", std::int64_t(Job.failedItems_)},
            {"skipped", std::int64_t(Job.skippedItems_)}, {"waitingForUser", Job.interaction_.has_value()}};
    };
    Host.script_->companions_ = [Guard, Lifetime](const CommandContext& Context, const ResourceId& Id) -> Result<hc::script::ScriptValue> {
        using Value = hc::script::ScriptValue;
        if (!Guard || !Lifetime->origin_.window_) return Error{ErrorCategory::Cancelled, "script-window-closed"};
        CommandScope Scope(*Guard, Lifetime->origin_);
        auto* Model = Guard->findModel(Context.tabId_);
        if (!Model || Model != Lifetime->model_ || Model->WorkspaceLocation() != Context.location_ ||
            !Model->CanUseSnapshot() || !Model->ProviderEnabled()) return Error{ErrorCategory::StaleRevision, "script-context-changed"};
        for (int Row = 0; Row < Model->rowCount(); ++Row) {
            const auto Entry = Model->GetFileInfo(Model->index(Row, 0));
            if (!Entry || !Entry->storageEntry_ || Entry->storageEntry_->id_ != Id) continue;
            const auto& At = Entry->storageEntry_->locator_;
            if (At.kind_ != LocatorKind::Local && At.kind_ != LocatorKind::Smb) return Error{ErrorCategory::Unsupported,"script-companions"};
            auto Options = hc::settings::AppSettings().CommittedObject()["options"].toObject()["companions"].toObject();
            Options["copy"] = true;
            const auto Plan = hc::meta::CompanionPlanner::Plan({{QString::fromStdString(At.root_),{},Entry->storageEntry_->directory_}},
                hc::operations::FileOperation::Copy,Options);
            Value::Array Paths;
            for (const auto& Group : Plan.groups_) for (const auto& Member : Group.members_) Paths.emplace_back(Member.path_.toStdString());
            return Value(std::move(Paths));
        }
        return Error{ErrorCategory::StaleRevision,"script-resource-changed"};
    };
    Host.script_->viewer_ = [Guard, Lifetime](const CommandContext& Context, const ResourceId& Id) -> Result<hc::script::ViewerAccess> {
        using Value = hc::script::ScriptValue;
        if (!Guard || !Lifetime->origin_.window_) return Error{ErrorCategory::Cancelled, "script-window-closed"};
        CommandScope Scope(*Guard, Lifetime->origin_);
        auto* Model = Guard->findModel(Context.tabId_);
        if (!Model || Model != Lifetime->model_ || Model->WorkspaceLocation() != Context.location_)
            return Error{ErrorCategory::StaleRevision, "script-context-changed"};
        auto Reader = Model->SnapshotProvider();
        if (!Model->CanUseSnapshot() || !Model->ProviderEnabled() || !Reader) return Error{ErrorCategory::Unavailable, "script-viewer-source"};
        std::optional<EntrySnapshot> Selected;
        for (int Row = 0; Row < Model->rowCount(); ++Row) {
            const auto Entry = Model->GetFileInfo(Model->index(Row, 0));
            if (Entry && Entry->storageEntry_ && Entry->storageEntry_->id_ == Id) { Selected = *Entry->storageEntry_; break; }
        }
        if (!Selected || Selected->directory_) return Error{ErrorCategory::StaleRevision, "script-viewer-resource"};
        Reader = Model->ProviderFor(*Selected);
        QPointer<QDialog> Window = Guard->viewers_->OpenFull(std::make_shared<ProviderContentSource>(std::move(Reader), *Selected));
        QPointer<QtViewerSurface> Surface = Window->findChild<QtViewerSurface*>();
        if (!Surface) { Window->close(); return Error{ErrorCategory::Internal, "script-viewer-surface"}; }
        const auto Session = QUuid::createUuid().toString(QUuid::Id128).toStdString();
        const auto Publish = [Events = Guard->events_, Session](std::string Id, std::string Code = {}) {
            EventEnvelope Event; Event.id_ = std::move(Id); Event.producer_ = "script-viewer"; Event.correlationId_ = Session;
            Event.payload_ = {{"session", Session}, {"code", std::move(Code)}}; Events->Publish(std::move(Event));
        };
        connect(Surface, &QtViewerSurface::Ready, Window, [Publish](const QString&) { Publish("viewer.ready"); });
        connect(Surface, &QtViewerSurface::Failed, Window, [Publish](const QString& Code) { Publish("viewer.failed", Code.toStdString()); });
        connect(Window, &QDialog::finished, Window, [Publish](int) { Publish("viewer.closed"); });
        hc::script::ViewerAccess Access;
        Access.snapshot_ = [Surface, Window, Session]() -> Result<Value> {
            if (!Surface || !Window || !Window->isVisible()) return Error{ErrorCategory::StaleRevision, "script-viewer-closed"};
            const auto Snapshot = Surface->Snapshot();
            const auto Status = Surface->IsReady() ? "ready" : Snapshot.status_ == hc::viewer::ViewerStatus::Failed ? "failed"
                : Snapshot.status_ == hc::viewer::ViewerStatus::Cancelled || Snapshot.status_ == hc::viewer::ViewerStatus::Closed ? "closed" : "loading";
            return Value(Value::Object{{"session", Session}, {"state", Status}, {"name", Snapshot.source_.name_},
                {"provider", Snapshot.provider_}, {"bytes", std::int64_t(Snapshot.bytesRead_)}, {"error", Snapshot.error_ ? Snapshot.error_->code_ : std::string{}}});
        };
        Access.execute_ = [Surface, Window](std::string_view Command) -> Result<Unit> {
            if (!Surface || !Window || !Window->isVisible()) return Error{ErrorCategory::StaleRevision, "script-viewer-closed"};
            if (!Surface->IsReady()) return Error{ErrorCategory::Unavailable, "script-viewer-not-ready"};
            Surface->Execute(QString::fromUtf8(Command.data(), Command.size())); return Unit{};
        };
        Access.close_ = [Window] { if (Window) Window->close(); };
        return Access;
    };
    Host.capture_ = [Guard, Initial, Lifetime]() -> Result<CommandContext> {
        if (!Guard || !Lifetime->origin_.window_) return Error{ErrorCategory::Cancelled, "automation-window-closed"};
        CommandScope Scope(*Guard, Lifetime->origin_);
        auto* Model = Guard->findModel(Initial.tabId_);
        if (!Model || Model != Lifetime->model_) return Error{ErrorCategory::Cancelled, "automation-tab-closed"};
        if (PanelModel(PanelOf(Model)) != Model) return Error{ErrorCategory::Cancelled, "automation-tab-not-active"};
        auto Context = Initial; Context.location_ = Model->WorkspaceLocation();
        // Selection handles are captured once, never rebound to a later UI selection.
        if (!(Context.location_ == Initial.location_)) Context.selection_.clear();
        return Context;
    };
    Host.dispatch_ = [Guard, Lifetime](CommandInvocation Invocation) -> Task<CommandOutcome> {
        if (!Guard || !Lifetime->origin_.window_) return Ready<CommandOutcome>(Error{ErrorCategory::Cancelled, "automation-window-closed"});
        CommandScope Scope(*Guard, Lifetime->origin_);
        if (!Lifetime->model_) return Ready<CommandOutcome>(Error{ErrorCategory::Cancelled, "automation-tab-closed"});
        // Interactive dialogs, tab switching and viewers need separate lifetime
        // facades. This first DSL stage exposes navigation and M4 file jobs only.
        if (!Exposed.contains(Invocation.id_)) return Ready<CommandOutcome>(Error{ErrorCategory::Unsupported, "automation-command-not-exposed"});
        // The saved workspace may recreate the same tab ID before a queued
        // dispatch executes. Cancel that dispatch when its original model dies.
        Lifetime->runStop_.reset(); Lifetime->ownerStop_.reset(); Lifetime->commandStop_ = std::stop_source{};
        Lifetime->runStop_ = std::make_unique<std::stop_callback<std::function<void()>>>(Invocation.operation_.stopToken_,
            [Stop = Lifetime->commandStop_]() mutable { Stop.request_stop(); });
        Lifetime->ownerStop_ = std::make_unique<std::stop_callback<std::function<void()>>>(Lifetime->stop_.get_token(),
            [Stop = Lifetime->commandStop_]() mutable { Stop.request_stop(); });
        Invocation.operation_.stopToken_ = Lifetime->commandStop_.get_token();
        return Guard->DispatchInvocation(std::move(Invocation));
    };
    Host.poll_ = [Guard, Lifetime](const CommandInvocation& Invocation, const CommandOutcome& Outcome) -> Result<bool> {
        if (!Guard || !Lifetime->origin_.window_) return Error{ErrorCategory::Cancelled, "automation-window-closed"};
        CommandScope Scope(*Guard, Lifetime->origin_);
        auto* Model = Guard->findModel(Invocation.context_.tabId_);
        if (!Model || Model != Lifetime->model_) return Error{ErrorCategory::Cancelled, "automation-tab-closed"};
        if (Invocation.id_.starts_with("hc.file.")) {
            const auto Job = Guard->fileJobs_->Scheduler().Snapshot(Outcome.jobId_);
            if (!Job.HasValue()) return Job.Failure();
            const auto& Snapshot = Job.Value();
            if (Snapshot.correlationId_ != Invocation.correlationId_) return Error{ErrorCategory::StaleRevision, "automation-job-changed"};
            if (!hc::operations::IsTerminal(Snapshot.state_)) return false;
            if (Snapshot.error_) return *Snapshot.error_;
            if (Snapshot.state_ == hc::operations::JobState::Cancelled) return Error{ErrorCategory::Cancelled, "automation-job-cancelled"};
            if (Snapshot.state_ != hc::operations::JobState::Completed || Snapshot.failedItems_ || Snapshot.skippedItems_)
                return Error{ErrorCategory::Internal, "automation-job-incomplete"};
            if (Guard->fileJobs_->IsUiPending(Outcome.jobId_) || Model->IsLoading()) return false;
            return true;
        }
        const auto Current = Model->property("hc.correlation").toString().toStdString();
        if (Model->IsLoading() && Current != Outcome.jobId_)
            return Error{ErrorCategory::Cancelled, "automation-navigation-replaced"};
        if (Model->property("hc.lastNavigationCorrelation").toString().toStdString() == Outcome.jobId_) {
            const auto Code = Model->property("hc.lastNavigationError").toString();
            if (!Code.isEmpty()) return Error{ErrorCategory::Unavailable, Code.toStdString()};
            return true;
        }
        if (Current != Outcome.jobId_)
            return Error{ErrorCategory::Cancelled, "automation-navigation-replaced"};
        return false;
    };
    Host.cancel_ = [Guard, Lifetime](const CommandInvocation& Invocation, const CommandOutcome& Outcome) {
        if (!Guard) return;
        CommandScope Scope(*Guard, Lifetime->origin_);
        if (Invocation.id_.starts_with("hc.file.") && !Outcome.jobId_.empty()) {
            const auto Job = Guard->fileJobs_->Scheduler().Snapshot(Outcome.jobId_);
            if (Job.HasValue() && Job.Value().correlationId_ == Invocation.correlationId_) Guard->fileJobs_->Scheduler().Cancel(Outcome.jobId_);
        } else if (Invocation.id_.starts_with("hc.navigate.")) {
            auto* Model = Guard->findModel(Invocation.context_.tabId_);
            if (Model && Model->property("hc.correlation").toString().toStdString() == Invocation.correlationId_) Model->CancelNavigation();
        }
    };
    Host.schema_ = [Registry = registry_](const std::string& Id) -> Result<CommandDescriptor> {
        if (!Exposed.contains(Id)) return Error{ErrorCategory::Unsupported, "automation-command-not-exposed"};
        const auto Registered = Registry->Resolve(Id); if (!Registered.HasValue()) return Registered.Failure();
        return Registered.Value()->descriptor_;
    };
    Host.output_ = [Guard, Lifetime](const CommandInvocation& Invocation, const CommandOutcome& Outcome) -> Result<Parameters> {
        if (!Guard || !Lifetime->model_) return Error{ErrorCategory::Cancelled, "automation-tab-closed"};
        Parameters Values{{"path", Lifetime->model_->WorkspaceLocation().root_}};
        if (const auto Destination = Invocation.parameters_.find("destination"); Destination != Invocation.parameters_.end()) Values["destination"] = Destination->second;
        if (Invocation.id_.starts_with("hc.file.") && !Outcome.jobId_.empty()) {
            const auto Job = Guard->fileJobs_->Scheduler().Snapshot(Outcome.jobId_); if (!Job.HasValue()) return Job.Failure();
            Values["completedItems"] = std::int64_t(Job.Value().completedItems_);
        }
        return Values;
    };
    return Host;
}

bool CommandUiBridge::DispatchFolder(const QModelIndex& Index)
{
    const auto Source = SourceIndex(Index);
    auto* Model = qobject_cast<CFSModel*>(const_cast<QAbstractItemModel*>(Source.model()));
    if (!Model || !Source.isValid()) return false;
    const auto Entry = Model->GetFileInfo(Source);
    if (!Entry || !(Entry->Attributes_ & FILE_ATTRIBUTE_DIRECTORY)) return false;
    Dispatch("hc.navigate.open", {}, "shortcut", Index);
    return true;
}

bool CommandUiBridge::systemTabCommand(const CommandInvocation& Invocation) const
{
    if (!Invocation.id_.starts_with("hc.tab.") || !Invocation.context_.tabId_.empty() || !activePanel()) return false;
    const auto* View = activePanel()->GetFocusView(activePanel()->CurrentTabIndex());
    return View && (View->GetViewMode() == CViewT::VM_SYSTEM || View->GetViewMode() == CViewT::VM_DETAIL);
}

CFSModel* CommandUiBridge::findModel(const std::string& TabId) const
{
    if (!mainWidget() || TabId.empty()) return nullptr;
    const auto Key = QString::fromStdString(TabId);
    if (auto* Model = models_.value(Key).data(); Model && Model->property("hc.tabId").toString() == Key
        && For(Model) == Current()) return Model;
    for (auto* Model : mainWidget()->findChildren<CFSModel*>())
        if (Model->property("hc.tabId").toString().toStdString() == TabId) return Model;
    return nullptr;
}

CmpPanel* CommandUiBridge::bookTarget() const
{
    auto* Set = panels();
    return Set ? Set->Active() : nullptr;
}

bool CommandUiBridge::executeBook(const QString& Id)
{
    return BookPanel::Execute(bookTarget(),Id);
}

Result<CommandOutcome> CommandUiBridge::execute(const CommandInvocation& Invocation)
{
    Q_ASSERT(QThread::currentThread() == thread());
    // 확인 창이나 바로 이름 바꾸기를 마칠 때는 이미 다른 패널이 활성일 수 있다.
    if (Invocation.id_.starts_with("hc.book.") || (Invocation.context_.tabId_.empty() && Invocation.source_ == "ui")) {
        const auto Name = QString::fromStdString(Invocation.id_);
        if (executeBook(Name)) return CommandOutcome{};
        if (BookPanel::Blocked(bookTarget(),Name)) return Error{ErrorCategory::Unsupported,"book-command-unavailable"};
    }
    if (Invocation.id_ == "hc.viewer.returnFocus") {
        returnQuickFocus();
        return CommandOutcome{};
    }
    // 미리 보기 도구 줄의 '선택 따라가기'와 같다: 미리 보기에서 현재 선택을 다시 따라간다.
    if (Invocation.id_ == "hc.viewer.followSelection") {
        if (!quick().view_) return Error{ErrorCategory::Unavailable, "preview-closed"};
        quick().view_->FollowSelection();
        return CommandOutcome{};
    }
    if (Invocation.id_ == "hc.navigate.systemEnvironment" || Invocation.id_ == "hc.navigate.systemProcesses" || Invocation.id_ == "hc.navigate.systemServices" || Invocation.id_ == "hc.navigate.systemRegistry" || Invocation.id_ == "hc.system.registry.open")
    {
        if (!activePanel()) return Error{ErrorCategory::Cancelled, "panel-closed"};
        // 시스템 보기에는 파일 모델이 없다. 현재 패널의 현재 탭을 직접 전환한다.
        if (Invocation.id_ == "hc.navigate.systemRegistry" || Invocation.id_ == "hc.system.registry.open") {
            QVariantMap Options;
            for (const auto& [Name, Value] : Invocation.parameters_) {
                if (const auto* Text = std::get_if<std::string>(&Value)) Options[QString::fromStdString(Name)] = QString::fromStdString(*Text);
                else if (const auto* Number = std::get_if<std::int64_t>(&Value)) Options[QString::fromStdString(Name)] = qlonglong(*Number);
            }
            if (Options.contains("view") && Options["view"].toInt() != 32 && Options["view"].toInt() != 64)
                return Error{ErrorCategory::InvalidRequest, "registry-view-must-be-32-or-64"};
            ui().registryCommands_->Open(Options);
        }
        else if (Invocation.id_ == "hc.navigate.systemEnvironment") {
            QVariantMap Options;
            for (const auto& [Name, Value] : Invocation.parameters_) {
                if (const auto* Text = std::get_if<std::string>(&Value)) Options[QString::fromStdString(Name)] = QString::fromStdString(*Text);
                else if (const auto* Number = std::get_if<std::int64_t>(&Value)) Options[QString::fromStdString(Name)] = qlonglong(*Number);
            }
            ui().environmentCommands_->Open(Options);
        }
        else activePanel()->ShowSystemView(Invocation.id_ == "hc.navigate.systemServices" ? 1 : 0);
        return CommandOutcome{};
    }
    if (Invocation.id_ == "hc.tab.moveToLeft" || Invocation.id_ == "hc.tab.moveToRight")
    {
        auto* Model = findModel(Invocation.context_.tabId_);
        auto* Source = systemTabCommand(Invocation) ? activePanel().data() : PanelOf(Model);
        const auto* Set = panels();
        // 숨은 워크스페이스의 탭을 지금 화면으로 끌어오지 않는다.
        if (!Source || CPanelSet::Owner(Source) != Set || (Model && PanelModel(Source) != Model)) return Error{ErrorCategory::Cancelled, "tab-not-active"};
        // 패널이 셋 이상이면 화면 순서의 첫째와 둘째다.
        auto* Target = Set ? Set->At(Invocation.id_ == "hc.tab.moveToLeft" ? 0 : 1) : nullptr;
        if (!Target) return Error{ErrorCategory::Unavailable, "tab-move-unavailable"};
        const auto* Tabs = Source->findChild<QTabWidget*>("tabWidget");
        const auto Title = Tabs ? Tabs->tabText(Source->CurrentTabIndex()) : QString{};
        const auto* Mode = solo();
        const bool Unseen = Mode && Source != Target && Mode->IsHidden(Target);
        if (!Source->MoveCurrentTabTo(Target)) return Error{ErrorCategory::Unavailable, "tab-move-unavailable"};
        bindModels();
        if (auto* Window = qobject_cast<QMainWindow*>(mainWidget().data()); Window && Unseen)
            Window->statusBar()->showMessage(Mode->StatusText() + tr(" · ‘%1’ 탭을 %2 옮겼습니다").arg(Title, CTabManager::Toward(Set->DisplayName(Target))), 8000);
        return CommandOutcome{};
    }
    if (systemTabCommand(Invocation))
    {
        const auto& Id = Invocation.id_;
        if (Id == "hc.tab.new") { activePanel()->AddTab(); bindModels(); }
        else if (Id == "hc.tab.close") activePanel()->CloseTab();
        else if (Id == "hc.tab.next") activePanel()->NextTab();
        else if (Id == "hc.tab.previous") activePanel()->PrevTab();
        else return Error{ErrorCategory::NotFound, "unknown-command"};
        return CommandOutcome{};
    }
    if (Invocation.id_ == "hc.viewer.close" || (Invocation.id_ == "hc.viewer.quick" && quick().view_))
    { closeQuick(); return CommandOutcome{}; }
    auto* Model = findModel(Invocation.context_.tabId_);
    if (!Model) return Error{ErrorCategory::Cancelled, "tab-closed"};
    if (Invocation.id_ == "hc.file.batchRename") {
        // The dialog runs a nested event loop: open it after the dispatcher has returned.
        const auto Found = Invocation.parameters_.find("preset");
        const auto Preset = Found == Invocation.parameters_.end() ? QString() : QString::fromStdString(std::get<std::string>(Found->second));
        // 버스가 받은 탭·선택을 두 번 확인한다. preset은 묻지 않고 바로 실행될 수 있다.
        const auto Origin = scopes_.isEmpty() ? CaptureOrigin() : scopes_.back();
        if (!sameSelection(Origin, Invocation.context_)) return Error{ErrorCategory::Cancelled, "selection-changed"};
        QTimer::singleShot(0, Current(), onWindow([this, Preset, Origin, Before = Invocation.context_] {
            if (sameSelection(Origin, Before)) PromptFileTools(true, {}, Preset);
        }));
        return CommandOutcome{};
    }
    if ((!Model->GetRoot() || Model->HasNavigationFallback())
        && (Invocation.id_.starts_with("hc.file.") || Invocation.id_.starts_with("hc.viewer.") || Invocation.id_.starts_with("hc.clipboard.")))
        return Error{ErrorCategory::Unavailable, "tab-not-ready"};
    if (!Model->GetRoot() && !Model->HasNavigationFallback()
        && (Invocation.id_ == "hc.navigate.parent" || Invocation.id_ == "hc.navigate.open"))
        return Error{ErrorCategory::Unavailable, "tab-not-ready"};
    auto* Panel = PanelOf(Model);
    // 가려진 모델은 현재 태그 탭의 탐색과 승인된 칸 안 이름 변경에만 쓴다.
    const bool TagNavigation=Panel && Panel->OwnsTagModel(Model) &&
        (Invocation.id_=="hc.navigate.path" || Invocation.id_.starts_with("hc.navigate.gotoDrive")
        || Invocation.id_=="hc.navigate.parent" || Invocation.id_=="hc.navigate.refresh"
        || Invocation.id_=="hc.navigate.forceRefresh" || Invocation.id_=="hc.navigate.cancel");
    const bool TagRename = Panel && Invocation.id_ == "hc.file.rename" && Invocation.source_ == "inline"
        && inlineRenameCompletions_.contains(Invocation.correlationId_) && Panel->OwnsTagModel(Model);
    if (!Panel || (PanelModel(Panel) != Model && !TagRename && !TagNavigation)) return Error{ErrorCategory::Cancelled, "tab-not-active"};
    const auto& Id = Invocation.id_;
    if (Id.starts_with("hc.git.")) {
        if (Panel != activePanel() || Invocation.context_.location_ != Model->WorkspaceLocation())
            return Error{ErrorCategory::StaleRevision, "navigation-context-changed"};
        if (!Panel->Git()->Execute(QString::fromStdString(Id), commandIndex()))
            return Error{ErrorCategory::Unsupported, "git-command-unavailable"};
        return CommandOutcome{};
    }
    if (Id.starts_with("hc.clipboard.")) return executeClipboard(Invocation, Model);
    const bool DriveRoot = Id.starts_with("hc.navigate.gotoDrive");
    const bool NavigateToPath = Id == "hc.navigate.path" || DriveRoot;
    QString Path;
    if (DriveRoot) Path = QString(QChar::fromLatin1(Id.back())) + ":\\";
    else if (Id == "hc.navigate.path")
    {
        Path = QString::fromStdString(std::get<std::string>(Invocation.parameters_.at("path")));
        if (Path.size() == 2 && Path.endsWith(':')) Path += '\\';
        if (hc::git::IsGit(Path)) {
            const auto At = hc::git::ParseLocation(Path);
            if (!At || !At->folder_) return Error{ErrorCategory::InvalidRequest, "invalid-git-path"};
            Path = hc::git::Address(*At);
        } else if (hc::remote::panel::IsRemote(Path)) {
            if (!hc::remote::panel::ParsePath(Path)) return Error{ErrorCategory::InvalidRequest, "invalid-remote-path"};
        } else {
            if (!QDir::isAbsolutePath(Path) || Path.contains(QChar::Null)) return Error{ErrorCategory::InvalidRequest, "absolute-path-required"};
            Path = QDir::toNativeSeparators(QDir::cleanPath(Path));
        }
    }
    if (!NavigateToPath && !(Invocation.context_.location_ == Model->WorkspaceLocation()))
        return Error{ErrorCategory::StaleRevision, "navigation-context-changed"};
    // 평면 보기에서 상위 폴더는 평면을 끝내고 기준 폴더(시작 전 상태)로 돌아간다. 중지는 열거만 멈춘다.
    if (Model->IsFlatListing() && Id == "hc.navigate.parent") { Panel->StopFlatView(true); return CommandOutcome{}; }
    if (Model->IsFlatListing() && Id == "hc.navigate.cancel") { Model->StopFlatListing(false); return CommandOutcome{}; }
    if (Id.starts_with("hc.navigate.") && Id != "hc.navigate.refresh" && Id != "hc.navigate.forceRefresh"
        && Id != "hc.navigate.cancel" && Id != "hc.navigate.open" && Id != "hc.navigate.enterFile" && Model->IsSearchResults())
        Panel->StopEverythingSearch(false);
    if (Id == "hc.viewer.open" || Id == "hc.file.edit") return executeDocument(Invocation, Model);
    if (Id == "hc.file.compare") {
        const auto Arguments = compareArguments(Invocation.context_, Model);
        if (!Arguments.HasValue()) return Arguments.Failure();
        if (!Arguments.Value().contains("-file2")) {
            // The dialog runs a nested event loop: open it after the dispatcher has returned.
            QTimer::singleShot(0, Current(), [this, Values = Arguments.Value(), Origin = CaptureOrigin()]() mutable {
                CommandScope Scope(*this, Origin);
                if (!sameTab(Origin)) return;
                const auto First = Values.last();
                const auto Second = QFileDialog::getExistingDirectory(mainWidget(), tr("비교할 폴더"), QFileInfo(First).isAbsolute() ? QFileInfo(First).absolutePath() : QString{});
                if (Second.isEmpty()) return;
                if (QDir::cleanPath(First).compare(QDir::cleanPath(Second), Qt::CaseInsensitive) == 0) { statusMessage(tr("같은 폴더는 비교할 수 없습니다. 다른 폴더를 고르세요.")); return; }
                Values << "-file2" << QDir::toNativeSeparators(Second);
                if (const auto Started = startCompare(Values); !Started.HasValue()) statusMessage(tr("HyperCompare를 실행하지 못했습니다. 오류: %1").arg(QString::fromStdString(Started.Failure().code_)));
            });
            return CommandOutcome{};
        }
        return startCompare(Arguments.Value());
    }
    if (Id.starts_with("hc.file.")) return executeFile(Invocation, Model);
    if (Id.starts_with("hc.viewer.")) return executeViewer(Invocation, Model);
    if ((Id.starts_with("hc.navigate.") && Id != "hc.navigate.cancel") || Id == "hc.tab.close")
        if (Model->IsLoading()) Model->CancelNavigation(Id != "hc.tab.close");
    if (Id.starts_with("hc.navigate.") && Id != "hc.navigate.cancel")
        Model->setProperty("hc.correlation", QString::fromStdString(Invocation.correlationId_));
    if (NavigateToPath)
    {
        Panel->ChangeCurrentPath(Path, {});
        if (!hc::git::IsGit(Path) && !Model->IsLoading() && Model->GetCurrentPathWithRoot().compare(Path, Qt::CaseInsensitive) != 0)
            return Error{ErrorCategory::NotFound, "path-not-available"};
    }
    else if (Id == "hc.navigate.refresh" || Id == "hc.navigate.forceRefresh") {
        Panel->Git()->Refresh(GitPanel::RefreshReason::Command);
        if (Id == "hc.navigate.forceRefresh") Model->ForceRefresh();
        else { Model->setProperty("hc.explicitIconRefresh", true); Model->Refresh(); }
    }
    else if (Id == "hc.navigate.parent" && TagNavigation) Panel->ChangeCurrentPath("..", {});
    else if (Id == "hc.navigate.parent") Model->ChangeDirectory("..");
    else if (Id == "hc.navigate.cancel") Model->CancelNavigation();
    else if (Id == "hc.navigate.provider")
    {
        if (Invocation.context_.location_.kind_ == LocatorKind::Plugin && !std::get<bool>(Invocation.parameters_.at("enabled")))
            return Error{ErrorCategory::Unsupported, "plugin-requires-provider"};
        Model->SetProviderEnabled(std::get<bool>(Invocation.parameters_.at("enabled")));
    }
    else if (Id == "hc.navigate.open" || Id == "hc.navigate.enterFile")
    {
        if (Invocation.context_.selection_.size() != 1) return Error{ErrorCategory::InvalidRequest, "single-selection-required"};
        const auto& Selected = Invocation.context_.selection_.front();
        QModelIndex Target;
        for (int Row = 0; Row < Model->rowCount(); ++Row)
        {
            const auto Index = Model->index(Row, 0);
            const auto Entry = Model->GetFileInfo(Index);
            if ((Entry->storageEntry_ && Entry->storageEntry_->id_ == Selected)
                || (!Entry->storageEntry_ && Selected.providerId_.value_ == "legacy" && Entry->Name_.toStdString() == Selected.key_))
            {
                if (!(Entry->Attributes_ & FILE_ATTRIBUTE_DIRECTORY)) {
                    if (Id != "hc.navigate.enterFile")
                        return Error{ErrorCategory::Unsupported, "file-container-not-supported"};
                }
                Target = Index;
                break;
            }
        }
        if (!Target.isValid()) return Error{ErrorCategory::StaleRevision, "selection-changed"};
        if (Id == "hc.navigate.enterFile" && !(Model->GetFileInfo(Target)->Attributes_ & FILE_ATTRIBUTE_DIRECTORY)) {
            const QPointer<CmpPanel> Owner = Panel; const QPointer<CFSModel> View = Model;
            auto Started = Model->EnterFile(Target, [Owner, View] { if (Owner && View) Owner->StopEverythingSearchForModel(View); });
            if (!Started.HasValue()) return Started.Failure();
            return CommandOutcome{CommandOutcome::Status::Accepted, Invocation.correlationId_};
        }
        // Unsupported entries must keep their search snapshot and providers.
        if (Model->IsSearchResults()) Panel->StopEverythingSearch(false);
        Model->ChangeDirectory(Target);
    }
    else if (Id == "hc.tab.new") { Panel->AddTab(); bindModels(); return CommandOutcome{}; }
    else if (Id == "hc.tab.close") { Panel->CloseTab(); return CommandOutcome{}; }
    else if (Id == "hc.tab.next") { Panel->NextTab(); return CommandOutcome{}; }
    else if (Id == "hc.tab.previous") { Panel->PrevTab(); return CommandOutcome{}; }
    else if (Id == "hc.view.columns")
    {
        if (const auto View = qobject_cast<CGridView*>(Panel->GetFocusView(Panel->CurrentTabIndex()))) {
            QMainOpts Settings(mainWidget()); Settings.SetListView(View); Settings.ShowListSettingsPage(); Settings.exec();
        }
        return CommandOutcome{};
    }
    else return Error{ErrorCategory::NotFound, "unknown-command"};
    return CommandOutcome{Model->IsLoading() ? CommandOutcome::Status::Accepted : CommandOutcome::Status::Completed,
        Model->IsLoading() ? Invocation.correlationId_ : std::string{}};
}

void CommandUiBridge::initializeWindow(CommandWindow* Owner)
{
    if (!Owner || Owner->initialized_) return;
    Owner->initialized_ = true;
    fileJobs_->AttachWindow(Owner->Main());
    CommandScope Scope(*this, CommandOrigin{Owner});
    if (const auto* Set = panels()) Owner->activePanel_ = Set->Active();
    Owner->comicBridge_ = std::make_unique<ComicBridge>(this);
    Owner->comics_ = new hc::comic::ComicUi(Owner->comicBridge_.get(), Owner->Main());
    Owner->recycle_ = new hc::recycle::RecycleUi(std::make_unique<RecycleBridge>(this), Owner);
    connect(audio_, &hc::audio::AudioSession::sigStateChanged, Owner, onWindow([this] { refreshAudioActions(); }));
    auto* PreviewTimer = new QTimer(Owner);
    PreviewTimer->setInterval(500);
    connect(PreviewTimer, &QTimer::timeout, Owner, onWindow([this] { refreshPreview(); }));
    PreviewTimer->start();
    bindModels();
    createActions();
}

void CommandUiBridge::createActions()
{
    auto* Window = qobject_cast<QMainWindow*>(mainWidget().data());
    if (!Window) return;
    auto* Menu = Window->findChild<QMenuBar*>("menubar")->addMenu(tr("탐색"));
    auto* Toolbar = Window->addToolBar(tr("탐색 및 파일 작업"));
    Toolbar->setObjectName("hc.navigationToolbar");
    Toolbar->setMovable(false); Toolbar->setFloatable(false); Toolbar->setToolButtonStyle(Qt::ToolButtonIconOnly);
    Toolbar->setIconSize(QSize(16, 16));
    Toolbar->setVisible(hc::settings::AppSettings().Read(hc::settings::Section::General).toObject()["showMainToolbar"].toBool(hc::defaults::DefaultValue("general/showMainToolbar").toBool()));
    const std::vector<std::pair<QString, QString>> Actions{
        {"hc.navigate.path", tr("경로 이동")}, {"hc.navigate.parent", tr("상위 폴더")},
        {"hc.navigate.forceRefresh", tr("강제 새로 고침")}, {"hc.navigate.refresh", tr("새로 고침")}, {"hc.navigate.cancel", tr("중지")},
        {"hc.navigate.enterFile", tr("파일 내부로 들어가기")}
    };
    for (const auto& [Id, Label] : Actions)
    {
            auto* Action = new QAction(Label, Current());
            Action->setObjectName("hc.menu." + Id);
            Menu->addAction(Action); Toolbar->addAction(Action);
            connect(Action, &QAction::triggered, Current(), onWindow([this, Id] {
                // 시스템 보기의 새로 고침은 프로세스·서비스 목록을 다시 읽는다.
                if ((Id == "hc.navigate.refresh" || Id == "hc.navigate.forceRefresh") && activePanel() && activePanel()->HasSystemToolView())
                { activePanel()->RefreshSource(activePanel()->CurrentTabIndex()); return; }
                if (auto* Registry = ui().registryCommands_ ? ui().registryCommands_->ActiveView() : nullptr) {
                    if (Id == "hc.navigate.path") { Registry->EditAddress(); return; }
                    if (Id == "hc.navigate.parent") { Registry->Up(); return; }
                    if (Id == "hc.navigate.refresh" || Id == "hc.navigate.forceRefresh") { Registry->Refresh(); return; }
                }
                QVariantMap Parameters;
                if (Id == "hc.navigate.path")
                {
                    bool Accepted = false;
                    const auto Context = Capture();
                    const auto Path = hc::ui::InputDialog::getText(mainWidget(), tr("폴더 이동"), tr("경로"), QLineEdit::Normal,
                        QString::fromStdString(Context.location_.root_), &Accepted);
                    if (!Accepted) return;
                    Parameters["path"] = Path;
                }
                Dispatch(Id, Parameters, "ui", Id == "hc.navigate.enterFile" ? commandIndex() : QModelIndex{});
            }));
    }
    auto* Compatibility = Menu->addAction(tr("호환 탐색"));
    Compatibility->setObjectName("hc.menu.compatibility");
    Compatibility->setCheckable(true);
    connect(Menu, &QMenu::aboutToShow, Current(), onWindow([this, Compatibility] {
        if (const auto Model = PanelModel(activePanel())) Compatibility->setChecked(!Model->ProviderEnabled());
    }));
    connect(Compatibility, &QAction::triggered, Current(), onWindow<bool>([this](bool Checked) {
        Dispatch("hc.navigate.provider", {{"enabled", !Checked}}, "menu");
    }));
    auto* Files = Window->findChild<QMenuBar*>("menubar")->addMenu(tr("파일 작업"));
    auto* Editors = Files->addAction(tr("외부 편집기 설정…")); Editors->setObjectName("hc.document.configure");
    connect(Editors, &QAction::triggered, Current(), onWindow([this] { TyStExternalEditorMgr::GetInstance()->Refresh(); CExternalConfigure Dialog(mainWidget()); Dialog.exec(); }));
    auto* Viewers = Window->findChild<QMenuBar*>("menubar")->addMenu(tr("뷰어"));
    for (const auto& Item : std::vector<std::pair<QString, QString>>{
        {"hc.viewer.open", tr("문서 보기 · 프로그램 선택")}, {"hc.file.edit", tr("문서 편집 · 프로그램 선택")}, {"hc.viewer.quick", tr("반대 패널 미리 보기")}, {"hc.viewer.close", tr("미리 보기 닫기")}, {"hc.viewer.followSelection", tr("선택 따라가기")}, {"hc.viewer.returnFocus", tr("파일 패널로")}})
    {
        auto* Action = Viewers->addAction(Item.second); Action->setObjectName("hc.menu." + Item.first);
        connect(Action, &QAction::triggered, Current(), onWindow([this, Id = Item.first] {
            if (ui().environmentCommands_ && Id == "hc.viewer.quick" && ui().environmentCommands_->Active()) { ui().environmentCommands_->ToggleDetail(); return; }
            if (ui().environmentCommands_ && Id == "hc.viewer.close" && ui().environmentCommands_->CloseDetail()) return;
            if (ui().registryCommands_ && Id == "hc.viewer.quick" && (ui().registryCommands_->DetailOpen() || ui().registryCommands_->ActiveView())) { ui().registryCommands_->ToggleDetail(); return; }
            if (ui().registryCommands_ && Id == "hc.viewer.close" && ui().registryCommands_->CloseDetail()) return;
            // 시스템 보기에서 Ctrl+Q는 반대 패널 상세 보기를 열고 닫는다.
            if (ui().system_ && Id == "hc.viewer.quick" && (ui().system_->DetailOpen() || ui().system_->ActiveKind() >= 0)) { ui().system_->ToggleDetail(); return; }
            if (ui().system_ && Id == "hc.viewer.close" && ui().system_->CloseDetail()) return;
            Dispatch(Id, {}, "ui", commandIndex());
        }));
    }
    const std::vector<std::pair<QString, QString>> FileActions{
        {"hc.file.copy", tr("복사")}, {"hc.file.move", tr("이동")}, {"hc.file.rename", tr("이름 변경")},
        {"hc.file.mkdir", tr("새 폴더")}, {"hc.file.mklink", tr("링크 만들기…")}, {"hc.file.delete", tr("삭제")}
    };
    for (const auto& [Id, Label] : FileActions)
    {
        auto* Action = Files->addAction(Label);
        Action->setObjectName("hc.menu." + Id);
        connect(Action, &QAction::triggered, Current(), onWindow([this, Id] { PromptFileOperation(Id, "ui", commandIndex()); }));
    }
    auto* NewFile = Files->addAction(tr("새 파일…")); NewFile->setObjectName("hc.menu.file.new");
    auto* RenameBatch = Files->addAction(tr("다중 이름 변경…")); RenameBatch->setObjectName("hc.menu.file.batchRename");
    connect(NewFile, &QAction::triggered, Current(), onWindow([this] { PromptFileTools(false); }));
    connect(RenameBatch, &QAction::triggered, Current(), onWindow([this] { PromptFileTools(true); }));
    auto* Permissions=Files->addAction(tr("선택 항목 권한 확인…")); Permissions->setObjectName("hc.menu.permissions");
    connect(Permissions,&QAction::triggered,Current(), onWindow([this] {
        const auto Context=captureFiles(commandIndex(),false); auto* Model=findModel(Context.tabId_); if(!Model)return;
        if(!Model->IsSearchResults()&&Context.location_.kind_!=LocatorKind::Local){statusMessage(tr("권한 확인은 로컬 파일 · 폴더와 검색 결과에서 사용할 수 있습니다."));return;}
        QStringList Paths; for(int Row=0;Row<Model->rowCount()&&Paths.size()<256;++Row){const auto E=Model->GetFileInfo(Model->index(Row,0));if(E&&E->storageEntry_&&std::find(Context.selection_.begin(),Context.selection_.end(),E->storageEntry_->id_)!=Context.selection_.end())Paths.append(Model->GetFileFullPath(Model->index(Row,0)));}
        if(Paths.isEmpty()&&!Model->IsSearchResults())Paths.append(QString::fromStdString(Context.location_.root_)); if(!Paths.isEmpty())hc::ui::ShowPermissionInspection(Paths,mainWidget());
    }));
    auto* Jobs = Files->addAction(tr("작업 목록"));
    Jobs->setObjectName("hc.menu.jobs.show");
    connect(Jobs, &QAction::triggered, Current(), onWindow([this] { fileJobs_->Show(mainWidget()); }));
    Files->addSeparator();
    auto* CreateArchive = Files->addAction(tr("파일 압축…")); CreateArchive->setObjectName("hc.menu.archive.create");
    connect(CreateArchive, &QAction::triggered, Current(), onWindow([this] { openArchive(); }));
    auto* ExtractArchive = Files->addAction(tr("파일 압축 해제…")); ExtractArchive->setObjectName("hc.menu.archive.extract");
    connect(ExtractArchive, &QAction::triggered, Current(), onWindow([this] { extractArchive(); }));
    auto* CreateIso = Files->addAction(tr("선택 항목으로 ISO 생성…")); CreateIso->setObjectName("hc.menu.iso.create");
    auto* InspectIso = Files->addAction(tr("ISO 구조 확인…")); InspectIso->setObjectName("hc.menu.iso.inspect");
    connect(CreateIso, &QAction::triggered, Current(), onWindow([this] { openIso(false); }));
    connect(InspectIso, &QAction::triggered, Current(), onWindow([this] { openIso(true); }));
    // 사용자 메뉴의 '플러그인' 구역으로 빌려 쓰는 메뉴 — 메뉴 단색 그림(fm.menuIcon)을 그리도록 fm::ui::Menu.
    auto* PluginBar = Window->findChild<QMenuBar*>("menubar");
    auto* Plugins = new fm::ui::Menu(tr("플러그인"), PluginBar); PluginBar->addMenu(Plugins);
    auto* Storage = Plugins->addAction(tr("파일 시스템 열기…")); Storage->setObjectName("hc.menu.wfx.open");
    auto* Metadata = Plugins->addAction(tr("선택 파일 정보…")); Metadata->setObjectName("hc.menu.wdx.query");
    auto* Search = Menu->addAction(tr("범위 검색…")); Search->setObjectName("hc.menu.search");
    connect(Search, &QAction::triggered, Current(), onWindow([this] { openSearch(); }));
    hc::automation::Install(Window,hc::settings::AppSettings(),[Guard = QPointer<CommandUiBridge>(this), Owner = QPointer<CommandWindow>(Current())] {
        if (!Guard || !Owner) return hc::automation::Host{};
        CommandScope Scope(*Guard, {Owner});
        return Guard->AutomationHost();
    },
        [](std::stop_token Stop) { return scriptOptions()(Stop); });
    auto* DopusStorage = Plugins->addAction(tr("DOpus 파일 시스템 열기…")); DopusStorage->setObjectName("hc.menu.dopus.open");
    auto* DopusMetadata = Plugins->addAction(tr("DOpus 선택 파일 정보…")); DopusMetadata->setObjectName("hc.menu.dopus.query");
    for (auto* Item : {Storage, Metadata, DopusStorage, DopusMetadata}) hc::ui::SetMenuIcon(Item, hc::ui::MenuIconKeyForSection(Item->objectName()));
    connect(DopusStorage, &QAction::triggered, Current(), onWindow([this] { openDataPlugin(false, true); }));
    connect(DopusMetadata, &QAction::triggered, Current(), onWindow([this] { openDataPlugin(true, true); }));
    connect(Storage, &QAction::triggered, Current(), onWindow([this] { openDataPlugin(false); }));
    connect(Metadata, &QAction::triggered, Current(), onWindow([this] { openDataPlugin(true); }));
    createCommandUi();
}

QAction* CommandUiBridge::Action(const QString& Id) const
{
    return Current() ? Current()->Action(Id) : nullptr;
}

QModelIndex CommandUiBridge::commandIndex() const
{
    if (ui().commandIndex_.isValid()) return ui().commandIndex_;
    const auto* Panel = activePanel().data();
    auto* View = Panel ? qobject_cast<CGridView*>(Panel->GetFocusView(Panel->CurrentTabIndex())) : nullptr;
    if (!View || !View->BaseView()) return {};
    const auto Row = View->BaseView()->focusedRow();
    return Row.isValid() && Row.type() == Qtitan::GridRow::DataRow ? Row.modelIndex(0) : QModelIndex{};
}

void CommandUiBridge::ReloadVideoSettings() { video_->Reload(); }
void CommandUiBridge::MinimizeVideo() { if (video_) video_->Minimized(); }
void CommandUiBridge::HideVideoToTray() { if (video_) video_->HiddenToTray(); }

CommandOrigin CommandUiBridge::CaptureOrigin() const
{
    CommandOrigin Origin{Current(), activePanel(), PanelModel(activePanel())};
    Origin.panelBound_ = !Origin.panel_.isNull();
    if (Origin.panel_) Origin.panelId_ = Origin.panel_->Id();
    if (auto* Main = qobject_cast<QMainUI*>(mainWidget().data()); Main && Main->Workspaces()) {
        auto* Page = Main->Workspaces()->Owner(Origin.panel_);
        if (!Page) Page = Main->Workspaces()->Current();
        if (Page) Origin.workspaceId_ = Page->Id();
    }
    if (Origin.model_) {
        Origin.tab_ = Origin.model_->property("hc.tabId").toString();
        Origin.location_ = Origin.model_->property("hc.snapshotLocation").toString();
    }
    return Origin;
}

// 명령을 받은 뒤 폴더 읽기가 끝나면 위치가 바뀐다. 받은 명령을 버리지 않도록 위치는 비교하지 않는다.
// 선택이나 위치를 쓰는 명령은 실행할 때 직접 확인한다.
bool CommandUiBridge::sameTab(const CommandOrigin& Origin) const
{
    if (!Origin.window_ || !Origin.window_->Main()) return false;
    if (Origin.panelBound_ && (!Origin.panel_ || For(Origin.panel_) != Origin.window_)) return false;
    if (Origin.tab_.isEmpty()) return !Origin.panelBound_ || Origin.panel_ == Origin.window_->activePanel_;
    return Origin.model_ && Origin.model_->property("hc.tabId").toString() == Origin.tab_
        // 복원한 탭 ID가 다른 패널과 같아도 명령을 보낸 패널의 모델만 확인한다.
        && Origin.panel_ && PanelOf(Origin.model_) == Origin.panel_ && Origin.panel_->FindTab(Origin.tab_) >= 0;
}

bool CommandUiBridge::matchesOrigin(const CommandOrigin& Origin) const
{
    return sameTab(Origin)
        && (Origin.tab_.isEmpty() || Origin.model_->property("hc.snapshotLocation").toString() == Origin.location_);
}

bool CommandUiBridge::CurrentTab(const CommandOrigin& Origin) const
{
    return sameTab(Origin) && Origin.window_ == Current() && Origin.panel_ == activePanel()
        && (!Origin.panel_ || PanelModel(Origin.panel_) == Origin.model_);
}

bool CommandUiBridge::sameSelection(const CommandOrigin& Origin, const CommandContext& Before)
{
    if (!CurrentTab(Origin)) return false;
    const auto Now = captureFiles({}, false);
    return Now.tabId_ == Before.tabId_ && Now.location_ == Before.location_ && Now.selection_ == Before.selection_
        && (Before.selectionManifest_ ? Now.selectionManifest_ && Now.selectionManifest_->Count() == Before.selectionManifest_->Count()
                                      : !Now.selectionManifest_);
}

CommandWindow* CommandUiBridge::NotifyAt(const CommandOrigin& Origin) const
{
    if (Origin.window_ && Origin.window_->Main()) return Origin.window_;
    if (auto* App = CAppWindows::Existing()) if (auto* Last = For(App->Recent())) return Last;
    // 알림만 대체 창을 허용한다. 닫힌 창에서 받았던 명령은 재실행하지 않는다.
    for (const auto& Window : windows_) if (Window && Window->Main()) return Window;
    return nullptr;
}

QList<CFSModel*> CommandUiBridge::openModels() const
{
    QList<CFSModel*> Models;
    for (const auto& Window : windows_)
        if (Window && Window->Main()) Models.append(Window->Main()->findChildren<CFSModel*>());
    return Models;
}

void CommandUiBridge::BindSolo(CSoloMode* Mode)
{
    connect(Mode, &CSoloMode::changed, Current(), onWindow([this] { refreshActionState(); }));
    connect(Mode, &CSoloMode::stepRequested, Current(), onWindow<int>([this](int Delta) { stepPreview(Delta); }));
    connect(&Mode->Fullscreen(), &CPreviewFullscreen::documentLeft, Current(), onWindow<const QString&>([this](const QString& Path) { adoptPreview(Path); }));
    connect(&Mode->Fullscreen(), &CPreviewFullscreen::listFocusRequested, Current(), onWindow([this] { returnQuickFocus(); }));
}

void CommandUiBridge::LeaveWorkspace()
{
    if (video_) video_->Leave();
    if (ui().audioPopover_) ui().audioPopover_->hide();
    // 읽던 미리 보기는 그만두고 돌아왔을 때 커서의 파일을 다시 연다. 다 읽은 문서와 사용자가 들어간 문서는 그대로 둔다.
    auto& Now = quick();
    if (!Now.view_) return;
    const auto* Surface = Now.view_->findChild<QtViewerSurface*>();
    // 다시 여는 중인 문서를 닫으면 사용자가 버린 것이 되어 다음에 열 수 없다.
    if (Surface && Surface->isVisible() && !Surface->IsReady() && !Now.view_->IsPinned() && !Now.view_->IsModified() && !Now.view_->IsResumed()) {
        Now.view_->CloseView();
        Now.key_.clear();
    }
}

void CommandUiBridge::EnterWorkspace()
{
    if (video_) video_->Enter();
    if (ui().quickFind_) ui().quickFind_->Synchronize();
    bindModels();
    refreshActionState();
    if (quick().view_) refreshPreview();
}

void CommandUiBridge::playPauseAudio()
{
    if (!audio_) return;
    const auto* Focus = QApplication::focusWidget();
    const bool PanelInput = QApplication::activeWindow() == mainWidget()
        && activePanel() && Focus && (Focus == activePanel() || activePanel()->isAncestorOf(Focus));
    // Windows 전역 키도 활성 파일 패널에서는 선택 곡을 사용한다.
    // 다른 앱에 포커스가 있으면 현재 곡을 유지한 채 일시정지/재개한다.
    if ((!audio_->IsActive() && !video_->HasLast()) || PanelInput) {
        const auto Index = SourceIndex(commandIndex());
        const auto* Model = qobject_cast<const CFSModel*>(Index.model());
        const auto Item = Model && Index.isValid() ? Model->GetFileInfo(Index) : nullptr;
        if (Item && Item->storageEntry_ && video_->PlaySelection(*Item->storageEntry_)) return;
        if (Item && Item->storageEntry_ && audio_->CanPlay(*Item->storageEntry_)) {
            const auto* Current = audio_->Current();
            if (!Current || Current->key_ != hc::workspace::SelectionKey(*Item->storageEntry_)
                || Current->path_ != Model->GetFileFullPath(Index)
                || (video_->UseVideo() && audio_->State() == hc::audio::SessionState::Playing))
                StartAudioPreview(activePanel(), Index);
            else audio_->PlayPause();
            return;
        }
    }
    if (video_->UseVideo()) video_->Control(hc::video::Action::Toggle);
    else audio_->PlayPause();
}

bool CommandUiBridge::StartAudioPreview(CmpPanel* Panel, const QModelIndex& Index)
{
    auto* Owner = For(Panel);
    if (!Owner || !audio_ || !Panel) return false;
    CommandScope Scope(*this, {Owner});
    auto* View = qobject_cast<CGridView*>(Panel->GetFocusView(Panel->CurrentTabIndex()));
    auto* Model = View ? qobject_cast<CFSModel*>(View->BaseModel()) : nullptr;
    if (!Model || !View->BaseView() || !Model->CanUseSnapshot()) return false;
    const auto Start = SourceIndex(Index);
    const auto Selected = Start.isValid() && Start.model() == Model ? Model->GetFileInfo(Start) : nullptr;
    if (!Selected || !Selected->storageEntry_ || !audio_->CanPlay(*Selected->storageEntry_)) return false;
    const auto MakeTrack = [Model](const QModelIndex& Source, const QString& Name, const EntrySnapshot& Entry) {
        hc::audio::AudioTrack Track;
        Track.name_ = Name; Track.path_ = Model->GetFileFullPath(Source); Track.key_ = hc::workspace::SelectionKey(Entry);
        Track.size_ = Entry.size_;
        Track.modifiedUtcMs_ = Entry.modifiedUtcMs_;
        Track.network_ = Entry.locator_.kind_ == LocatorKind::Smb || hc::remote::panel::IsRemote(Entry.locator_);
        const auto Cut = std::max(Track.path_.lastIndexOf('\\'), Track.path_.lastIndexOf('/'));
        Track.folder_ = Cut > 0 ? Track.path_.left(Cut) : Model->GetCurrentPathWithRoot();
        if (Entry.locator_.kind_ == LocatorKind::Local || Entry.locator_.kind_ == LocatorKind::Smb) Track.localPath_ = QString::fromStdString(Entry.locator_.root_);
        else Track.source_ = std::make_shared<ProviderContentSource>(Model->ProviderFor(Entry), Entry);
        return Track;
    };
    std::vector<hc::audio::AudioTrack> Tracks;
    qsizetype StartAt = -1;
    if (hc::audio::IsCueSheet(Selected->Name_)) {
        // 선택한 CUE는 세션에서 트랙 대기열로 펼친다. 일반 대기열에서는 원본 파일과 중복 재생하지 않는다.
        Tracks.push_back(MakeTrack(Start, Selected->Name_, *Selected->storageEntry_));
        StartAt = 0;
    } else {
        // 패널 화면 순서(그룹·정렬·필터 반영)의 스냅샷이 대기열이 된다(계획 D08).
        auto* Native = View->BaseView();
        for (int Row = 0; Row < Native->getRowCount(); ++Row) {
            const auto GridRow = Native->getRow(Row);
            if (GridRow.type() != Qtitan::GridRow::DataRow) continue;
            const auto Source = SourceIndex(GridRow.modelIndex(0));
            const auto Item = Model->GetFileInfo(Source);
            if (!Item || !Item->storageEntry_ || hc::audio::IsCueSheet(Item->Name_) || !audio_->CanPlay(*Item->storageEntry_)) continue;
            if (Source.row() == Start.row()) StartAt = qsizetype(Tracks.size());
            Tracks.push_back(MakeTrack(Source, Item->Name_, *Item->storageEntry_));
        }
    }
    if (StartAt < 0) return false;
    if (!audio_->IsAvailable()) {
        if (auto* Window = qobject_cast<QMainWindow*>(mainWidget().data())) Window->statusBar()->showMessage(audio_->UnavailableText(), 8000);
        return false;
    }
    if (ui().workspaces_) ui().workspaces_->AudioStarted(Panel);
    audio_->Start(std::move(Tracks), StartAt);
    return true;
}

void CommandUiBridge::LocateAudio()
{
    const auto* Track = audio_ ? audio_->Current() : nullptr;
    if (!Track || !activePanel()) return;
    activePanel()->RevealItem(Track->folder_, Track->key_);
    activePanel()->SetFocusView(activePanel()->CurrentTabIndex());
}

bool CommandUiBridge::HasAudioPreview() const
{
    return audio_ && audio_->IsActive();
}

bool CommandUiBridge::CancelAudioPreview()
{
    if (!HasAudioPreview()) return false;
    audio_->Stop();
    return true;
}

CPanelSet* CommandUiBridge::panels() const
{
    return CPanelSet::Of(mainWidget());
}

CPanelSet::QuickState& CommandUiBridge::quick() const
{
    if (auto* State = quickIfOpen()) return *State;
    // 창이 사라지는 동안 기존 호출자가 읽는 빈 상태다.
    return emptyQuick_ = {};
}

CPanelSet::QuickState* CommandUiBridge::quickIfOpen() const
{
    auto* Set = panels();
    return Set ? &Set->Quick() : nullptr;
}

std::optional<Locator> CommandUiBridge::CopyTarget(const QString& WorkspaceId, const QString& PanelId, QString* TabId) const
{
    const auto* Window = qobject_cast<QMainUI*>(mainWidget().data());
    auto* Manager = Window ? Window->Workspaces() : nullptr;
    auto* Page = Manager ? Manager->Find(WorkspaceId) : nullptr;
    if (!Page) return {};
    if (auto* Panel = Page->Panel(PanelId); Panel && Page->IsOpened()) {
        auto* Model = Panel->TargetModel();
        if (Model) {
            *TabId = Model->property("hc.tabId").toString();
            if (Model->IsRecycleView()) return {};
            return Model->GetRoot()->ReadLocation(Model->GetCurrentPathWithRoot());
        }
        // 도구 뒤에 쓸 수 있는 폴더가 없다. 임의로 다른 경로를 대신 쓰지 않는다.
        if (!Page->IsResting()) return {};
    }
    // 잠든 곳은 저장된 위치만 읽는다. 이 과정에서 세션을 열지 않는다.
    for (const auto& Panel : Page->Capture().panels_) {
        if (Panel.id_ != PanelId || Panel.tabs_.isEmpty()) continue;
        for (int N = 0; N < Panel.tabs_.size(); ++N) {
            const auto& Tab = Panel.tabs_.at((qMax(0, Panel.active_) + N) % Panel.tabs_.size());
            if (!CmpPanel::ToolTitle(Tab).isEmpty() || !hc::workspace::ViewerSessionOf(Tab).isEmpty()) continue;
            *TabId = Tab.id_;
            return Tab.location_;
        }
    }
    return {};
}

void CommandUiBridge::FillCopyTargets(hc::ui::FileOperationDialogRequest& Request, const CmpPanel* From) const
{
    namespace R = hc::remote::panel;
    using namespace hc::ui::workspace;
    const auto* Set = panels();
    if (!From || !Set || Set->Count() < 3 || !ui().workspaces_) return;
    auto Entries = ui().workspaces_->Entries();
    DestinationOptions Options;
    Options.panel_ = From->Id();
    Options.folder_ = true;
    QString Initial;
    QHash<QString, QHash<QString, Locator>> Places;
    for (auto& Entry : Entries) {
        if (Entry.current_) Options.workspace_ = Entry.id_;
        for (auto& Item : Entry.panels_) {
            if (Entry.current_) Item.target_ = Set->Target(From) && Set->Target(From)->Id() == Item.id_;
            QString Tab;
            const auto At = CopyTarget(Entry.id_, Item.id_, &Tab);
            QString Why, Path;
            if (!At) Why = Tab.isEmpty() ? tr("사용할 폴더 탭이 없습니다.") : tr("휴지통에는 보낼 수 없습니다.");
            else if (hc::git::IsGit(*At)) Why = tr("커밋 폴더는 읽기 전용입니다.");
            else if (hc::recycle::IsBinPath(QString::fromStdString(At->root_))) Why = tr("휴지통에는 보낼 수 없습니다.");
            else if (At->kind_ == LocatorKind::Local || At->kind_ == LocatorKind::Smb)
                Path = QDir::toNativeSeparators(QString::fromStdString(At->root_));
            else if (At->kind_ == LocatorKind::Archive && Entry.opened_ && !At->nesting_.empty() && !R::IsPeer(*At)) {
                hc::workspace::TabState Place;
                Place.location_ = *At;
                Path = CmpPanel::PlaceText(Place);
            }
            else if (At->kind_ == LocatorKind::Plugin && R::IsRemote(*At)) {
                Why = R::ReadOnlyReason(*At);
                Path = R::IsPeer(*At) ? R::Label(*At, {}, true) : R::Path(*At);
            } else Why = tr("이 위치는 대상 폴더로 고를 수 없습니다.");
            if (Why.isEmpty() && !Path.isEmpty()) {
                Places[Entry.id_][Item.id_] = *At;
                if (Entry.current_ && Item.target_) Initial = Item.id_;
            } else {
                Path.clear();
                Options.blocked_[Entry.id_][Item.id_] = Why.isEmpty() ? tr("대상 폴더가 없습니다.") : Why;
            }
            Options.folders_[Entry.id_][Item.id_] = Path;
        }
    }
    Request.targetPicker_ = [Entries, Options, Places, Initial](hc::ui::FileOperationDialog* Dialog) {
        auto* Row = new CCopyTarget(Dialog);
        Row->SetEntries(Entries, Options);
        Row->SetTarget(Options.workspace_, Initial);
        const auto Choose = [Dialog, Row, Places](const QString& Workspace, const QString& Panel, const QString& Path) {
            if (!Places.value(Workspace).contains(Panel)) return;
            const auto At = Places.value(Workspace).value(Panel);
            const auto Verify = [At](QWidget* Owner, std::function<void(QString)> Done) {
                const auto Check = [Owner, Done](auto Work) {
                    auto* Watch = new QFutureWatcher<QString>(Owner);
                    QObject::connect(Watch, &QFutureWatcher<QString>::finished, Owner, [Watch, Done] {
                        Watch->deleteLater();
                        Done(Watch->result());
                    });
                    Watch->setFuture(QtConcurrent::run(Work));
                };
                const auto Missing = tr("대상 폴더가 없거나 열 수 없습니다. 경로를 확인하세요.");
                if (At.kind_ == LocatorKind::Archive) {
                    // 압축 파일 안에서는 패널이 이미 읽어 둔 위치만 고른다. 대상이 닫혔으면 다른 패널로 대신하지 않는다.
                    auto* Window = Owner->parentWidget();
                    for (auto* Model : Window->findChildren<CFSModel*>())
                        if (Model->GetRoot() && Model->GetRoot()->ReadLocation(Model->GetCurrentPathWithRoot()) == At) {
                            Check([At, Missing] { return QFileInfo(QString::fromStdString(At.root_)).isFile() ? QString{} : Missing; });
                            return;
                        }
                    Done(Missing);
                    return;
                }
                if (!R::IsRemote(At)) {
                    Check([At, Missing] { return QFileInfo(QString::fromStdString(At.root_)).isDir() ? QString{} : Missing; });
                    return;
                }
                const auto Profiles = hc::settings::AppSettings().CommittedObject()["connections"].toObject();
                R::Sessions::Shared().Open(Owner, Owner, hc::settings::Paths().directory_, Profiles, At,
                    [At, Done, Check, Profiles, Missing](const auto& Frame) {
                        if (Frame.kind_ != hc::remote::Kind::Response) { Done(tr("대상 폴더에 연결하지 못했습니다.")); return; }
                        if (const auto Why = R::ReadOnlyReason(At); !Why.isEmpty()) { Done(Why); return; }
                        auto Route = R::Sessions::Shared().Route(At, Profiles);
                        if (!Route.HasValue() || !Route.Value().reader_ || !Route.Value().writer_) { Done(Missing); return; }
                        Check([At, Reader = Route.Value().reader_, Missing] {
                            const auto Found = Reader->Resolve(At, {}).get();
                            return Found.HasValue() && Found.Value().directory_ ? QString{} : Missing;
                        });
                    });
            };
            Dialog->SelectPanel(Workspace, Panel, Path, Serialize(At), R::IsRemote(At), At.kind_ == LocatorKind::Archive, R::IsPeer(At), Verify, [Row] { Row->SetTarget({}, {}); });
        };
        QObject::connect(Row, &CCopyTarget::selected, Dialog, Choose);
        QObject::connect(Row, &CCopyTarget::browseRequested, Dialog, &hc::ui::FileOperationDialog::BrowsePanel);
        if (!Initial.isEmpty()) Choose(Options.workspace_, Initial, Row->Path());
        return Row;
    };
    Request.initialValue_ = Options.folders_.value(Options.workspace_).value(Initial);
    Request.hiddenNote_.clear();
}

CFSModel* CommandUiBridge::targetFolder(CFSModel* Model) const
{
    const auto* Set = panels();
    const auto* Target = Set ? Set->Target(PanelOf(Model)) : nullptr;
    return Target ? Target->TargetModel() : nullptr;
}

void CommandUiBridge::BindPanel(CmpPanel* Panel)
{
    if (Panel->property("hc.commandBound").toBool()) return;
    Panel->setProperty("hc.commandBound", true);
    connect(Panel, &CmpPanel::sig_NotifyPanelActivated, this, [this, Panel] {
        auto* Owner = For(Panel);
        if (!Owner) return;
        CommandScope Scope(*this, {Owner});
        // 숨은 워크스페이스에서 온 신호는 명령의 대상을 바꾸지 않는다.
        if (CPanelSet::Owner(Panel) == panels()) ui().activePanel_ = Panel;
    });
    connect(Panel, &CmpPanel::sigNavigationStateChanged, this, [this, Panel] {
        auto* Owner = For(Panel);
        if (!Owner) return;
        CommandScope Scope(*this, {Owner});
        if (!activePanel() || Panel == activePanel()) { ui().quickFind_->Synchronize(); refreshActionState(); }
        // 반대 패널이 휴지통을 드나들면 복사 · 이동의 뜻이 바뀐다.
        else if (recycleCaptions() != ui().functionBarRecycle_) refreshActionState();
    });
    connect(Panel, &CmpPanel::sigEnvironmentCommandRequested, this, [this, Panel](const QString& Id) {
        auto* Owner = For(Panel);
        if (!Owner) return;
        CommandScope Scope(*this, {Owner});
        if (Panel == activePanel() && ui().environmentCommands_) ui().environmentCommands_->Execute(Id);
    });
    connect(Panel, &CmpPanel::sigRegistryCommandRequested, this, [this, Panel](const QString& Id) {
        auto* Owner = For(Panel);
        if (!Owner) return;
        CommandScope Scope(*this, {Owner});
        if (Panel == activePanel()) ExecuteCommand(Id);
    });
    // 단추를 누르면 그 패널이 먼저 활성화된다. 메뉴가 닫힌 뒤에 대화상자를 연다.
    connect(Panel, &CmpPanel::sigRecycleCommandRequested, this, [this, Panel = QPointer<CmpPanel>(Panel)](const QString& Id) {
        auto* Owner = For(Panel);
        if (!Owner) return;
        CommandScope Scope(*this, {Owner});
        // 그 사이에 패널을 닫았을 수 있다. 줄에 선 호출은 연결을 끊어도 온다.
        if (!Panel || !CPanelSet::Owner(Panel)) return;
        if (Panel != activePanel()) emit Panel->sig_NotifyPanelActivated();
        if (Panel == activePanel()) ExecuteCommand(Id);
    }, Qt::QueuedConnection);
    bindModels();
}

void CommandUiBridge::ReleasePanel(CmpPanel* Panel)
{
    Panel->setProperty("hc.commandBound", false);
    disconnect(Panel, nullptr, this, nullptr);
    if (quick().panel_ == Panel) {
        video_->Bind(nullptr);
        quick() = {};
    }
    if (activePanel() == Panel) ui().activePanel_ = panels() ? panels()->Active() : nullptr;
}

void CommandUiBridge::refreshNowPlayingAnimation()
{
    if (!audio_) return;
    const bool Animate = audio_->NowPlayingState() == 1 && audio_->AnimateNowPlaying();
    for (const auto& Window : windows_) if (Window && Window->Main())
        for (auto* View : Window->Main()->findChildren<CGridView*>()) View->SetNowPlayingAnimated(Animate);
}

void CommandUiBridge::refreshAudioActions()
{
    const bool Active = (audio_ && audio_->IsActive()) || video_->HasLast();
    if (auto* Command = Action("hc.audio.playPause")) Command->setEnabled(true);
    const bool CanStep = Active && (!video_->UseVideo() || video_->CanStepLast());
    for (const auto* Id : {"hc.audio.next", "hc.audio.prev"})
        if (auto* Command = Action(Id)) Command->setEnabled(CanStep);
    for (const auto* Id : {"hc.audio.stop", "hc.audio.seekForward", "hc.audio.seekBack"})
        if (auto* Command = Action(Id)) Command->setEnabled(Active);
    if (auto* Next = Action("hc.audio.next")) Next->setText(video_->UseVideo() ? tr("다음 동영상") : tr("다음 곡"));
    if (auto* Prev = Action("hc.audio.prev")) Prev->setText(video_->UseVideo() ? tr("이전 동영상") : tr("이전 곡"));
    if (auto* Locate = Action("hc.audio.locate")) Locate->setEnabled(audio_ && audio_->IsActive());
}

void CommandUiBridge::createAudioUi(QWidget* Window)
{
    // 제목표시줄 부속 위젯(A안). 재생 중이 아닐 때는 숨어 있어 제목 폭을 차지하지 않는다.
    auto* Chrome = Window ? Window->findChild<fm::ui::WindowChrome*>() : nullptr;
    if (!Chrome || Chrome->accessoryWidget()) { refreshAudioActions(); return; }
    auto* Widget = new hc::ui::AudioTitleWidget(audio_, Chrome);
    Chrome->setAccessoryWidget(Widget);
    connect(Widget, &hc::ui::AudioTitleWidget::sigPopoverRequested, Current(), onWindow([this, Window, Widget] {
        if (!ui().audioPopover_) {
            ui().audioPopover_ = new hc::ui::AudioPopover(audio_, Window);
            connect(ui().audioPopover_, &hc::ui::AudioPopover::sigLocateRequested, Current(), onWindow([this] { LocateAudio(); }));
        }
        ui().audioPopover_->ShowBelow(Widget->TrackButton()->isVisible() ? static_cast<QWidget*>(Widget->TrackButton()) : Widget);
    }));
    refreshAudioActions();
}

void CommandUiBridge::syncHiddenProgress()
{
    auto* Mode = solo();
    if (!Mode) return;
    auto* Hidden = Mode->HiddenPanel();
    // 단추에 적힌 폴더와 같은 목록을 본다.
    const auto* Set = panels();
    const auto* Model = Hidden && Set && Set->Count() > 2 ? Hidden->TargetModel() : PanelModel(Hidden);
    std::optional<double> Value;
    if (Model && Model->GetRoot() && fileJobs_) {
        const auto Folder = Model->WorkspaceLocation();
        for (const auto& Snapshot : fileJobs_->Scheduler().Snapshots()) {
            if (hc::operations::IsTerminal(Snapshot.state_)) continue;
            const auto Found = affectedLocations_.find(Snapshot.id_);
            if (Found == affectedLocations_.end() || std::ranges::find(Found->second, Folder) == Found->second.end()) continue;
            Value = qBound(0.0, double(hc::jobs::JobFraction(Snapshot).value_or(0)), 1.0);
            break;
        }
    }
    Mode->SetHiddenProgress(Hidden, Value);
}

bool CommandUiBridge::PressSoloKey(bool Modified)
{
    auto* Mode = solo();
    if (!Mode) return false;
    // The main window's QShortcut can consume the key before the separate
    // player receives KeyPress, particularly while activation is in flight.
    // 서적 화면에서는 F11이 전체 화면, 조합 키가 뷰어만 보기다. 열린 책이 없으면 넓힐 것이 없다.
    if (BookPanel::Active(bookTarget())
        && (executeBook(Modified ? "hc.panel.toggleSolo" : "hc.viewer.fullscreen") || !Mode->Active())) return true;
    if (Modified && video_ && video_->LeaveFullscreen()) Mode->ShowBoth();
    else Mode->PressKey(Modified);
    return true;
}

bool CommandUiBridge::ExecuteCommand(const QString& Id, const QModelIndex& Index)
{
    if (!Current() || !Current()->initialized_) return false;
    CommandScope Frame(*this, CommandOrigin{Current()});
    if (!Index.isValid() || Id.startsWith("hc.book.")) {
        if (executeBook(Id)) return true;
        if (BookPanel::Blocked(bookTarget(), Id)) return false;
    } else if (BookPanel::Active(bookTarget()) && (Id == "hc.file.copy" || Id == "hc.file.move" ||
        Id == "hc.file.rename" || Id == "hc.file.delete" || Id == "hc.file.mkdir" || Id == "hc.file.new")) {
        PromptFileOperation(Id, "ui", Index);
        return true;
    }
    const auto Context = qScopeGuard([Owner = QPointer<CommandWindow>(Current()), Saved = ui().commandIndex_] {
        if (Owner) Owner->commandIndex_ = Saved;
    });
    ui().commandIndex_ = Index;
    // 탭 전환 직후 명령 상태가 갱신되기 전에도 가려진 목록에 적용하지 않는다.
    if (activePanel() && activePanel()->Document() && (Id.startsWith("hc.file.") || Id.startsWith("hc.clipboard.") || Id.startsWith("hc.selection."))) return true;
    if (activePanel() && activePanel()->Git()->Execute(Id, Index)) return true;
    // 화면에만 있는 단추( 안내 줄 )의 명령은 QAction 이 없다.
    if (hc::recycle::RecycleUi::Handles(Id)) return ui().recycle_->Invoke(Id, Index);
    // 단축키로 부르면 꺼진 명령도 조용히 지나가지 않고 이유를 알린다.
    if (ui().recycle_->RefuseIfBlocked(Id)) return true;
    // 휴지통으로의 복사는 꺼 두지만, 단축키로 부르면 패널에서 까닭과 대신할 명령을 보인다.
    if (Id == "hc.file.copy" && recycleCaptions() == 2 && ui().recycle_->Intercept(Id, Index)) return true;
    // A play shortcut can arrive before the 250 ms action timer sees the new row.
    if (Id == "hc.audio.playPause") refreshActionState();
    // 탭 명령의 사용 가능 상태는 부르는 순간에 다시 본다. 방금 닫은 탭도 바로 다시 열 수 있다.
    if (CTabManager::Handles(Id))
        if (auto* Manager = tabs()) { Manager->Invoke(Id, commandIndex()); return true; }
    if (ui().workspaces_ && CWorkspaceUi::Handles(Id)) { ui().workspaces_->Invoke(Id); return true; }
    if (auto* Command = Action(Id)) {
        if (Command->isEnabled()) Command->trigger();
        return true;
    }
    return false;
}

bool CommandUiBridge::OpenToolDetail(QWidget* Tool, CmpPanel* Into)
{
    if (auto* View = qobject_cast<CRegistryView*>(Tool)) return ui().registryCommands_ && ui().registryCommands_->OpenDetail(View, Into);
    if (auto* View = qobject_cast<CEnvironmentView*>(Tool)) return ui().environmentCommands_ && ui().environmentCommands_->OpenDetail(View, Into);
    if (auto* View = qobject_cast<CSystemView*>(Tool)) return ui().system_ && ui().system_->OpenDetail(View, Into);
    return false;
}

bool CommandUiBridge::ExecuteSystemCommand(const QString& Id, const QVariant& Argument, QObject* Source)
{
    auto* Window = Source ? For(Source) : Current();
    if (!Window) return false;
    CommandScope Scope(*this, {Window});
    if (ui().environmentCommands_ && hc::environment::EnvironmentCommands::Handles(Id)) return ui().environmentCommands_->Execute(Id, Argument);
    return ui().system_ && ui().system_->Execute(Id, Argument, Source);
}

void CommandUiBridge::ShowShellMenu(const QModelIndex& Index)
{
    const auto Context = Capture(Index);
    const auto Model = findModel(Context.tabId_);
    const auto Panel = Model ? PanelOf(Model) : nullptr;
    const auto View = Panel ? qobject_cast<CGridView*>(Panel->GetFocusView(Panel->CurrentTabIndex())) : nullptr;
    if (!View || !View->ShowShellMenu(Index))
        if (auto* Window = qobject_cast<QMainWindow*>(mainWidget().data()))
            Window->statusBar()->showMessage(tr("이 위치 또는 선택 항목에서는 탐색기 메뉴를 열 수 없습니다."), 6000);
}

void CommandUiBridge::statusMessage(const QString& Text, int Timeout)
{
    if (auto* Window = qobject_cast<QMainWindow*>(mainWidget().data())) Window->statusBar()->showMessage(Text, Timeout);
}

void CommandUiBridge::ShowContextMenu(const QModelIndex& Index)
{
    const auto Context = Capture(Index);
    const auto Model = findModel(Context.tabId_);
    const auto Panel = Model ? PanelOf(Model) : nullptr;
    const auto View = Panel ? qobject_cast<CGridView*>(Panel->GetFocusView(Panel->CurrentTabIndex())) : nullptr;
    if (!View || !View->ShowContextMenu(Index, CGridView::MenuOrigin::Keyboard))
        statusMessage(tr("지금은 문맥 메뉴를 열 수 없습니다. 목록을 읽는 중이면 끝난 뒤 다시 여세요."));
}

QString CommandUiBridge::contextMenuFile() const { return QDir(hc::settings::Paths().directory_).filePath("contextMenu.json"); }

QJsonArray CommandUiBridge::userContextItems()
{
    // 사용자 정의 메뉴(설계 10절 P2): 메뉴 바 JSON 형식에 when 조건을 더한 schemaVersion 2. 작은 로컬 파일이므로 열 때마다 읽는다.
    QFile File(contextMenuFile());
    if (!File.exists()) return {};
    if (!File.open(QIODevice::ReadOnly)) { statusMessage(tr("문맥 메뉴 파일을 읽을 수 없습니다: %1").arg(File.errorString())); return {}; }
    QJsonParseError Error{};
    const auto Document = QJsonDocument::fromJson(File.read(1024 * 1024), &Error);
    if (Error.error != QJsonParseError::NoError || !Document.isObject() || Document.object().value("schemaVersion").toInt() != 2) {
        statusMessage(tr("문맥 메뉴 파일 형식이 올바르지 않습니다(schemaVersion 2 · items 배열): %1").arg(QDir::toNativeSeparators(contextMenuFile())), 8000);
        return {};
    }
    return Document.object().value("items").toArray();
}

void CommandUiBridge::editContextMenuFile()
{
    const auto Path = contextMenuFile();
    if (!QFile::exists(Path)) {
        // 형식을 보여 주는 예시 하나로 시작한다. 지우거나 바꾸면 다음에 메뉴를 열 때 반영된다.
        const QJsonObject Example{{"id", "example-text"}, {"label", tr("예: 텍스트 파일 편집")}, {"command", "hc.file.edit"},
            {"when", QJsonObject{{"kinds", QJsonArray{"file"}}, {"extensions", QJsonArray{"txt", "log", "md"}}, {"count", "single"}}}};
        const auto Bytes = QJsonDocument(QJsonObject{{"schemaVersion", 2}, {"items", QJsonArray{Example}}}).toJson();
        QSaveFile Save(Path);
        if (!QDir().mkpath(QFileInfo(Path).absolutePath()) || !Save.open(QIODevice::WriteOnly) || Save.write(Bytes) != Bytes.size() || !Save.commit()) {
            statusMessage(tr("문맥 메뉴 파일을 만들 수 없습니다: %1").arg(QDir::toNativeSeparators(Path))); return;
        }
    }
    if (!QDesktopServices::openUrl(QUrl::fromLocalFile(Path))) statusMessage(tr("문맥 메뉴 파일을 열 수 없습니다: %1").arg(QDir::toNativeSeparators(Path)));
}

hc::ui::CommandState CommandUiBridge::contextCommandState(const QString& Id, const QVariantMap& Parameters, const hc::filecontext::ContextTarget& Target,
    CGridView* View, bool CompareAvailable)
{
    using hc::filecontext::Place;
    hc::ui::CommandState State;
    auto* Command = Action(Id);
    if (!Command && Id != "hc.view.columns") { State.available_ = false; return State; }
    if (hc::remote::panel::IsRemote(Target.folder_) && (Id == "hc.file.shellMenu" || Id == "hc.file.runAsAdmin"
        || Id == "hc.file.openWith" || Id == "hc.file.properties" || Id == "hc.file.ads.allowInternetBlock"
        || Id == "hc.file.permissions" || Id.startsWith("hc.index."))) {
        State.available_ = false;
        return State;
    }
    if (Command) { State.key_ = Command->property("hc.keyLabel").toString(); State.enabled_ = Command->isEnabled(); }
    const auto Deny = [&State](const QString& Reason) { State.enabled_ = false; State.reason_ = Reason; };
    if (const auto At = hc::remote::panel::IsPeer(Target.folder_) ? hc::remote::panel::ParsePath(Target.folder_) : std::nullopt)
        if (const auto Reason = hc::remote::panel::BlockedReason(*At, Id); !Reason.isEmpty()) { Deny(Reason); return State; }
    const auto Allow = [&State](bool Enabled, const QString& Reason) { State.enabled_ = Enabled; if (!Enabled) State.reason_ = Reason; };
    const bool Native = hc::filecontext::IsNative(Target.place_);
    const int Count = Target.totalCount_;
    const auto* Cursor = Target.items_.empty() ? nullptr : &Target.items_[size_t(qBound(0, Target.cursor_, int(Target.items_.size()) - 1))];
    const bool Single = Count == 1 && Cursor;
    const bool Folders = std::any_of(Target.items_.begin(), Target.items_.end(), [](const auto& Item) { return Item.directory_; });
    const bool Links = std::any_of(Target.items_.begin(), Target.items_.end(), [](const auto& Item) { return (Item.attributes_ & FILE_ATTRIBUTE_REPARSE_POINT) != 0; });
    const bool Complete = !Target.selectAll_ && int(Target.items_.size()) == Count;
    if (!State.enabled_) State.reason_ = tr("이 위치나 지금 상태에서는 사용할 수 없습니다.");
    // 핸들러마다 흩어진 실행 조건을 메뉴에서 미리 보인다(설계 8.3절).
    if (hc::recycle::RecycleUi::Handles(Id)) {
        State.enabled_ = ui().recycle_->CanInvoke(Id);
        if (Id == "hc.recycle.restore") State.key_ = QKeySequence(Qt::CTRL | Qt::Key_R).toString(QKeySequence::NativeText);
    } else if (Target.bin_ != hc::filecontext::RecyclePlace::None && ui().recycle_->Blocks(Id)) {
        Deny(tr("휴지통에서는 쓸 수 없습니다. 먼저 복원하세요."));
    } else if (Id == "hc.media.convertSelection") {
        Allow((Native || Target.searchResults_) && Count > 0, tr("변환할 파일을 선택하세요."));
    } else if (Id.startsWith("hc.comic.")) {
        Allow((Native || Target.searchResults_) && !Target.selectAll_ && Count > 0, tr("로컬 또는 SMB의 만화 파일이나 이미지 폴더를 선택하세요."));
    } else if (Id == "hc.viewer.open" || Id == "hc.file.edit") {
        if (Id == "hc.file.edit" && Single && Cursor->directory_) Deny(tr("폴더는 편집할 수 없습니다."));
        else if (Target.selectAll_ || Count > 16) Deny(tr("16개 이하를 선택했을 때 사용할 수 있습니다."));
    } else if (Id == "hc.clipboard.paste") {
        const bool Into = Parameters.contains("destination");
        if ((!clipboard_ && clipboardRemote_.isEmpty()) || !ownsFileClipboard()) Deny(tr("클립보드에 HyperCommander로 복사하거나 잘라낸 파일이 없습니다."));
        else if (Target.searchResults_) Deny(tr("검색 결과에는 붙여넣을 수 없습니다."));
        else if (Target.place_ == Place::Archive) {
            const auto Blocked = View ? PackBlocked(qobject_cast<CFSModel*>(View->BaseModel())) : QString{};
            if (!Target.writable_) Deny(Blocked.isEmpty() ? tr("이 위치에는 붙여넣을 수 없습니다.") : Blocked);
        }
        else if (Into) Allow(Native || (Target.writable_ && hc::remote::panel::IsRemote(Target.folder_)), tr("이 폴더에는 붙여넣을 수 없습니다."));
        else if (!Target.writable_ || Target.place_ == Place::Shell) Deny(tr("이 위치에는 붙여넣을 수 없습니다."));
    } else if (Id == "hc.clipboard.cut") {
        if (!State.enabled_) State.reason_ = Target.place_ == Place::Archive ? tr("압축 파일 안의 항목은 잘라낼 수 없습니다. 복사한 뒤 붙여넣으세요.")
                                                                             : tr("이 위치의 항목은 잘라낼 수 없습니다.");
    } else if (Id == "hc.file.mklink") {
        if (!Native && !Target.searchResults_) Deny(tr("로컬 또는 SMB 파일 · 폴더에서 사용할 수 있습니다."));
        else if (Links) Deny(tr("기존 링크는 대상으로 쓸 수 없습니다."));
    } else if (Id == "hc.file.batchRename" && Target.place_ == Place::Archive) {
        const auto* Model = View ? qobject_cast<CFSModel*>(View->BaseModel()) : nullptr;
        const auto Endpoint = ArchiveEndpoint(Model, true);
        if (!Endpoint.HasValue()) Deny(tr("현재 압축 처리기에서 내부 이름 변경을 지원하지 않습니다."));
    } else if (Id == "hc.archive.extract") {
        if (!Native && Target.place_ != Place::Archive && !Target.searchResults_ && !hc::remote::panel::IsRemote(Target.folder_)) Deny(tr("로컬 · SMB · SFTP 서버 · 압축 내부 · 검색 결과에서 사용할 수 있습니다."));
    } else if (Id == "hc.iso.inspect") {
        Allow(Single && !Cursor->directory_ && hc::filecontext::Extension(Cursor->name_) == "iso" && Native, tr("로컬 또는 SMB의 ISO 파일 하나를 고르면 사용할 수 있습니다."));
    } else if (Id == "hc.file.attributes" || Id == "hc.file.ads.allowInternetBlock") {
        if (Id == "hc.file.attributes" && (Target.folder_.startsWith("sftp://") || Target.folder_.startsWith("wfx:")))
            Allow(Count > 0, tr("파일이나 폴더를 선택하세요."));
        else if (!Native) Deny(tr("로컬 또는 SMB 파일 · 폴더에서 사용할 수 있습니다."));
    } else if (Id == "hc.file.permissions") {
        if (!(Target.place_ == Place::Local || Target.searchResults_)) Deny(tr("로컬 파일 · 폴더와 검색 결과에서 사용할 수 있습니다. SMB 위치의 권한은 확인할 수 없습니다."));
    } else if (Id == "hc.file.shellMenu") {
        Allow(Native || Target.searchResults_, tr("탐색기 메뉴는 로컬 · SMB · 검색 결과에서 열 수 있습니다."));
    } else if (Id == "hc.file.compare") {
        Allow(CompareAvailable, tr("파일 2~3개, 폴더 2개, 또는 양쪽 패널에서 하나씩 고르면 비교할 수 있습니다."));
    } else if (Id == "hc.file.runAsAdmin") {
        Allow(Single && !Cursor->directory_ && hc::filecontext::IsRunnableName(Cursor->name_) && Native, tr("로컬 또는 SMB의 실행 파일 하나를 고르면 사용할 수 있습니다."));
    } else if (Id == "hc.file.openWith") {
        Allow(Single && !Cursor->directory_ && (Native || Target.searchResults_), tr("로컬 또는 SMB 파일 하나를 고르면 사용할 수 있습니다."));
    } else if (Id == "hc.file.properties") {
        const auto Mounted = Target.folder_.startsWith("wfx:") ? hc::wfx::Mounts::Shared().Find(Target.folder_) : nullptr;
        if (Mounted && !Mounted->Has("FsExecuteFile")) State.available_ = false;
        else if (Mounted) Allow(Single, tr("파일이나 폴더 하나를 고르면 사용할 수 있습니다."));
        else Allow(Complete && Count > 0 && (Native || Target.searchResults_), tr("로컬 · SMB · 검색 결과에서 %1개 이하를 고르면 사용할 수 있습니다.").arg(hc::filecontext::MaxDetailed));
    } else if (Id == "hc.file.hash") {
        if (Folders) Deny(tr("파일만 계산할 수 있습니다. 폴더를 선택에서 빼세요."));
        else Allow(Complete && Count > 0 && (Native || Target.searchResults_), tr("로컬 · SMB · 검색 결과의 파일 %1개 이하에서 사용할 수 있습니다.").arg(hc::filecontext::MaxDetailed));
    } else if (Id == "hc.navigate.linkTarget") {
        Allow(Single && Native && hc::filecontext::LinkKindOf(Cursor->attributes_, Cursor->reparseTag_, Cursor->name_) != hc::filecontext::LinkKind::None,
            tr("심볼릭 링크 · 정션 · 바로 가기 하나를 고르면 사용할 수 있습니다."));
    } else if (Id == "hc.tab.openDocument") {
        if (!Single || Cursor->directory_ || !View) Deny(tr("파일 하나를 고르면 사용할 수 있습니다."));
        else Allow(CmpPanel::SupportsDocument(Cursor->name_), tr("내장 뷰어가 지원하는 형식만 패널 탭에서 열 수 있습니다."));
    } else if (Id == "hc.tab.openFolder" || Id == "hc.tab.openFolderOther") {
        // 명령의 상태는 커서를 본다. 메뉴는 누른 항목을 본다.
        const auto* Panel = View ? PanelOf(qobject_cast<CFSModel*>(View->BaseModel())) : nullptr;
        Allow(Single && Cursor->directory_ && Panel, tr("폴더 하나를 고르면 사용할 수 있습니다."));
    } else if (Id == "hc.view.hidden") {
        State.checkable_ = true; State.checked_ = View && View->ShowsHiddenItems();
    } else if (Id == "hc.view.columns" || Id == "hc.clipboard.copyPath") {
        State.enabled_ = true; State.reason_.clear();
    }
    if (State.enabled_) State.reason_.clear();
    return State;
}

bool CommandUiBridge::ExecFileContextMenu(CGridView* View, const QModelIndex& Cursor, bool Background, const QPoint& Anchor, bool Keyboard)
{
    using namespace hc::filecontext;
    auto* Model = View ? qobject_cast<CFSModel*>(View->BaseModel()) : nullptr;
    if (!Model || !Model->GetRoot() || Model->HasNavigationFallback() || !Model->CanUseSnapshot()) return false;
    // 메뉴 항목은 활성 패널을 대상으로 실행된다. 다른 패널의 목록에서 열었으면 먼저 그 패널을 활성화한다.
    if (auto* Panel = PanelOf(Model); Panel && Panel != activePanel()) emit Panel->sig_NotifyPanelActivated();
    bindModels();
    const auto TabId = Model->property("hc.tabId").toString().toStdString();
    const auto Location = Model->WorkspaceLocation();
    if (hc::git::IsGit(Location) && activePanel()) {
        QMenu Git(mainWidget());
        Git.setObjectName("hc.git.context");
        if (activePanel()->Git()->ContextMenu(&Git, Cursor)) { Git.exec(Anchor); return true; }
    }
    const auto PlaceOf = [](LocatorKind Kind) {
        switch (Kind) {
        case LocatorKind::Local: return Place::Local;
        case LocatorKind::Smb: return Place::Smb;
        case LocatorKind::Archive: return Place::Archive;
        case LocatorKind::Plugin: return Place::Plugin;
        default: return Place::Shell;
        }
    };
    ContextTarget Target;
    Target.place_ = PlaceOf(Location.kind_);
    Target.searchResults_ = Model->IsSearchResults();
    Target.background_ = Background;
    Target.folder_ = hc::remote::panel::IsRemote(Location) ? hc::remote::panel::Path(Location)
        : QDir::toNativeSeparators(Model->GetCurrentPathWithRoot());
    if (const auto Bin = hc::recycle::ViewOf(Model)) {
        using Kind = hc::recycle::PanelView::Kind;
        Target.bin_ = Bin.kind_ == Kind::Drive || Bin.kind_ == Kind::Everywhere ? RecyclePlace::List : Bin.kind_ == Kind::Others ? RecyclePlace::Others
            : Bin.kind_ == Kind::Inside ? RecyclePlace::Inside : RecyclePlace::Raw;
        Target.binEverywhere_ = Bin.kind_ == Kind::Everywhere;
        if (Bin.kind_ != Kind::Raw) { Target.binTitle_ = Bin.title_; Target.place_ = Place::Local; }
    }
    Target.writable_ = Location.kind_ == LocatorKind::Local || Location.kind_ == LocatorKind::Smb
        || (Location.kind_ == LocatorKind::Plugin && Model->GetRoot()->WriteProvider())
        || (Location.kind_ == LocatorKind::Archive && PackBlocked(Model).isEmpty());
    if (!clipboardRemote_.isEmpty() && ownsFileClipboard()) Target.clipboardCount_ = int(clipboardRemote_.size());
    else if (clipboard_ && ownsFileClipboard())
        Target.clipboardCount_ = clipboard_->selection_ ? int(clipboard_->selection_->Count()) : int(clipboard_->sources_.size());
    std::vector<ResourceId> Ids;
    QModelIndex CursorSource = SourceIndex(Cursor);
    if (!Background) {
        const bool Comics = hc::comic::ComicSettings::Load().menu_ && Target.bin_ == RecyclePlace::None;
        Target.selectAll_ = Model->UsesIndexedOrder() && Model->property("hc.selectAllEntries").toBool();
        QList<QModelIndex> Selected;
        for (const auto& At : View->SelectedSourceIndexes()) Selected.push_back(At);
        if (Selected.isEmpty() && CursorSource.isValid()) Selected.push_back(CursorSource);
        for (const auto& At : Selected) {
            const auto Item = At.isValid() && At.model() == Model ? Model->GetFileInfo(At) : nsHC::TySpFileSource{};
            if (!Item || Item->Name_ == "..") continue;
            ++Target.totalCount_;
            Ids.push_back(Item->storageEntry_ ? Item->storageEntry_->id_ : ResourceId{{"legacy"}, Item->Name_.toStdString(), IdentityScope::NavigationSession, {}});
            if (int(Target.items_.size()) >= MaxDetailed) continue;
            TargetItem Entry;
            Entry.name_ = Item->Name_;
            Entry.path_ = Item->storageEntry_ && hc::remote::panel::IsRemote(Item->storageEntry_->locator_)
                ? hc::remote::panel::Path(Item->storageEntry_->locator_) : QDir::toNativeSeparators(Model->GetFileFullPath(At));
            Entry.probePath_ = Model->FieldQueryPath(Item);
            Entry.attributes_ = Item->Attributes_; Entry.reparseTag_ = Item->Reserved0_;
            Entry.directory_ = Item->Attributes_ & FILE_ATTRIBUTE_DIRECTORY;
            Entry.size_ = Entry.directory_ ? (Item->directorySize_ ? qint64(*Item->directorySize_) : -1) : Item->Size_;
            Entry.modified_ = Item->Modified_;
            if (Target.bin_ == RecyclePlace::List || Target.bin_ == RecyclePlace::Others) {
                if (const auto Deleted = Item->storageEntry_ ? hc::recycle::DeletedUtcMs(*Item->storageEntry_) : std::nullopt) Entry.deleted_ = QDateTime::fromMSecsSinceEpoch(*Deleted);
                if (const auto Size = Item->storageEntry_ ? hc::recycle::RecordedSize(*Item->storageEntry_) : std::nullopt) Entry.size_ = qint64(*Size);
            }
            // 검색 결과는 항목마다 원래 위치가 있다. 첫 항목의 위치로 메뉴 위치를 정한다.
            if (Target.searchResults_ && Target.items_.empty() && Item->storageEntry_) Target.place_ = PlaceOf(Item->storageEntry_->locator_.kind_);
            // 모델 캐시만 본다(I/O 없음). 색상 규칙 · 열이 이미 읽은 값은 그대로 쓰고, 없으면 메뉴가 지연 조회한다(7.2절).
            const auto Cached = [&](const QString& Field, Probe& State) {
                const auto Value = Model->RuleFieldValue(Item, Field);
                switch (Value.State()) {
                case hc::columns::ValueState::Ready: State = Probe::Ready; break;
                case hc::columns::ValueState::Pending: case hc::columns::ValueState::OnDemand: State = Probe::Pending; break;
                case hc::columns::ValueState::Unsupported: State = Probe::Unsupported; break;
                default: State = Probe::Empty; break;
                }
                return Value;
            };
            if (!Entry.directory_ && !IsCloudOnly(Entry.attributes_) && !Target.selectAll_ && Target.bin_ == RecyclePlace::None) {
                const auto Zone = Cached(ZoneField, Entry.zone_); if (Entry.zone_ == Probe::Ready) Entry.zoneValue_ = quint32(Zone.Raw().toULongLong());
            }
            if (const auto Link = LinkKindOf(Entry.attributes_, Entry.reparseTag_, Entry.name_); Link == LinkKind::Symlink || Link == LinkKind::Junction) {
                const auto Value = Cached(LinkField, Entry.link_); if (Entry.link_ == Probe::Ready) Entry.linkTarget_ = Value.Raw().toString();
            }
            if (Comics && !Target.selectAll_ && (Entry.directory_ || hc::comic::MayHoldBook(Entry.name_))) {
                Entry.comicByName_ = !Entry.directory_ && hc::comic::IsComicName(Entry.name_);
                Entry.comic_ = IsCloudOnly(Entry.attributes_) ? Probe::Unsupported : Probe::Pending;
            }
            if (At == CursorSource) Target.cursor_ = int(Target.items_.size());
            Target.items_.push_back(std::move(Entry));
        }
        if (Target.selectAll_) Target.totalCount_ = std::max(Target.totalCount_, int(Model->rowCount()) - 1);
        if (Target.items_.empty()) Target.background_ = Background = true;
    }
    ProbeInputs Inputs;
    if (audio_) {
        Inputs.audioOpensInternally_ = audio_->OpenInternally();
        Inputs.playable_ = [Extensions = audio_->Extensions(), Native = IsNative(Target.place_)](const QString& Name) {
            return hc::audio::IsPlayable(Name, Extensions, Native);
        };
    }
    // 규칙 JSON을 매번 해석하는 함수이므로 이름마다 한 번만 부른다(5.1절).
    auto Archives = std::make_shared<QHash<QString, bool>>();
    Inputs.archive_ = [Archives](const QString& Name) {
        if (const auto Found = Archives->constFind(Name); Found != Archives->cend()) return *Found;
        const bool Supported = !TyStPlugInMgr::GetInstance()->RetrieveWCXByExts(QFileInfo(Name).suffix(), Name).isEmpty();
        Archives->insert(Name, Supported); return Supported;
    };
    const auto CursorView = View->ViewIndex(CursorSource);
    Inputs.compareAvailable_ = !Target.background_ && !Target.selectAll_ && Target.totalCount_ <= 3
        && CompareArguments(CursorView).HasValue();
    const QPointer<CGridView> Owner(View); const QPointer<CFSModel> Listing(Model);
    auto* Menu = new hc::ui::FileContextMenu(Target, Inputs, [this, Owner, Target, Compare = Inputs.compareAvailable_](const QString& Id, const QVariantMap& Parameters) {
        return contextCommandState(Id, Parameters, Target, Owner, Compare);
    }, View);
    Menu->SetShare([Listing](const QString& Path, const QString& Field, const hc::columns::CellValue& Value) {
        if (Listing) Listing->ShareRuleFieldValues(Path, {{Field, Value}});
    });
    if (Target.bin_ == RecyclePlace::None || Target.bin_ == RecyclePlace::Raw) Menu->SetUserItems(userContextItems());
    const QPointer<hc::ui::FileContextMenu> Guard(Menu);
    // 로컬 고정 디스크에서만 지연 판정을 잠깐 기다린다(7.2절). SMB · 이동식 · 네트워크 드라이브는 기다리지 않는다.
    bool Wait = Target.place_ == Place::Local && !Target.items_.empty();
    if (Wait) {
        const auto Root = Target.items_.front().path_.left(3);
        Wait = Root.size() == 3 && Root[1] == ':' && GetDriveTypeW(reinterpret_cast<LPCWSTR>(Root.utf16())) == DRIVE_FIXED;
    }
    if (!Background && activePanel() && (Location.kind_ == LocatorKind::Local || Location.kind_ == LocatorKind::Smb))
        connect(Menu, &QMenu::aboutToShow, Menu, [Menu, Panel = activePanel(), CursorView] {
            if (Panel) Panel->Git()->ContextMenu(Menu, CursorView);
        });
    const auto Choice = Menu->Exec(Anchor, Wait);
    if (Guard) Guard->deleteLater();
    if (!Choice) return true;
    // 메뉴가 열린 동안 목록이 바뀌었으면 실행하지 않는다(6절).
    if (!Listing || !Owner || Listing->WorkspaceLocation() != Location || Listing->property("hc.tabId").toString().toStdString() != TabId) {
        statusMessage(tr("메뉴가 열린 동안 대상이 바뀌어 실행하지 않았습니다.")); return true;
    }
    if (!Target.background_ && !Target.selectAll_) {
        const auto Now = captureFiles(CursorView, false);
        if (Now.selection_ != Ids) { statusMessage(tr("메뉴가 열린 동안 대상이 바뀌어 실행하지 않았습니다.")); return true; }
    }
    const auto& Id = Choice->commandId_;
    if (Id.startsWith("hc.tag.")) { hc::tag::Invoke(activePanel(),Id,CursorView); return true; }
    if (Id.startsWith("hc.comic.")) { ui().comics_->Invoke(activePanel(), Id, CursorView); return true; }
    if (Id == "hc.media.convertSelection" || Id == "hc.media.convert") { PromptMedia(CursorView); return true; }
    if (Id == "hc.file.shellMenu") {
        const auto Paths = Target.background_ ? QStringList{QDir::fromNativeSeparators(Listing->GetCurrentPathWithRoot())} : Owner->ShellMenuPaths(CursorView, true);
        if (!Owner->OpenShellMenuAt(Paths, Anchor, CursorView)) statusMessage(tr("이 위치 또는 선택 항목에서는 탐색기 메뉴를 열 수 없습니다."));
        return true;
    }
    if (!Choice->parameters_.isEmpty() || !Action(Id)) {
        // 매개변수가 있는 항목은 명령 버스로 보낸다. JSON 숫자(double)는 정수로 바꾼다.
        QVariantMap Parameters;
        for (auto It = Choice->parameters_.cbegin(); It != Choice->parameters_.cend(); ++It)
            Parameters[It.key()] = It.value().metaType().id() == QMetaType::Double && std::trunc(It.value().toDouble()) == It.value().toDouble()
                ? QVariant(qint64(It.value().toDouble())) : It.value();
        const auto Outcome = Dispatch(Id, Parameters, "contextMenu", CursorView);
        Q_UNUSED(Outcome);
        return true;
    }
    // 단축키와 같은 경로: 브리지 액션, 없으면 CCommandMgr 핸들러(설계 8.2절).
    if (!ExecuteCommand(Id, CursorView)) TyStCommandMgr::GetInstance()->InvokeCommand(Id, CursorView);
    return true;
}

QStringList CommandUiBridge::nativeTargetPaths(const QModelIndex& Index, bool Files, int Limit, QString* Reason)
{
    const auto Fail = [Reason](const QString& Text) { if (Reason) *Reason = Text; return QStringList{}; };
    const auto Context = captureFiles(Index, false);
    auto* Model = findModel(Context.tabId_);
    if (!Model || !Model->GetRoot() || !Model->CanUseSnapshot()) return Fail(tr("목록을 읽는 중입니다."));
    if (Context.selectionManifest_) return Fail(tr("전체 선택 목록에서는 사용할 수 없습니다. 항목을 %1개 이하로 고르세요.").arg(Limit));
    if (Context.selection_.empty()) return Fail(tr("대상 항목이 없습니다."));
    if (int(Context.selection_.size()) > Limit) return Fail(tr("%1개 이하를 고르세요.").arg(Limit));
    QStringList Paths;
    for (const auto& At : SelectedEntries(Model, Context)) {
        const auto Item = At.isValid() ? Model->GetFileInfo(At) : nsHC::TySpFileSource{};
        if (!Item || Item->Name_ == "..") continue;
        const auto Kind = Item->storageEntry_ ? Item->storageEntry_->locator_.kind_ : Context.location_.kind_;
        if (Kind != LocatorKind::Local && Kind != LocatorKind::Smb) return Fail(tr("로컬 또는 SMB 항목에서만 사용할 수 있습니다."));
        if (Files && (Item->Attributes_ & FILE_ATTRIBUTE_DIRECTORY)) return Fail(tr("파일만 고르세요."));
        const auto Path = QDir::toNativeSeparators(Model->GetFileFullPath(At));
        if (!QDir::isAbsolutePath(Path) || Path.contains(QChar::Null)) return Fail(tr("경로를 확인할 수 없습니다."));
        Paths.append(Path);
    }
    if (Paths.size() != int(Context.selection_.size())) return Fail(tr("선택이 바뀌었습니다. 다시 실행하세요."));
    return Paths;
}

void CommandUiBridge::navigateLinkTarget(const QModelIndex& Index)
{
    QString Reason;
    const auto Paths = nativeTargetPaths(Index, false, 1, &Reason);
    if (Paths.size() != 1) { statusMessage(Reason.isEmpty() ? tr("링크 하나를 고르세요.") : Reason); return; }
    const auto Kind = Paths.front().startsWith("\\\\") ? LocatorKind::Smb : LocatorKind::Local;
    struct Resolved { QString target_; bool directory_ = false, exists_ = false; };
    auto* Watcher = new QFutureWatcher<Resolved>(this);
    connect(Watcher, &QFutureWatcher<Resolved>::finished, this, [this, Watcher, Kind, Origin = CaptureOrigin()] {
        const auto Found = Watcher->result(); Watcher->deleteLater();
        CommandScope Scope(*this, Origin);
        if (!matchesOrigin(Origin) || !Origin.panel_ || PanelModel(Origin.panel_) != Origin.model_) return;
        if (Found.target_.isEmpty()) { statusMessage(tr("링크가 아니거나 대상을 읽을 수 없습니다.")); return; }
        if (!Found.exists_) { statusMessage(tr("링크 대상이 없습니다: %1").arg(Found.target_), 8000); return; }
        if (Found.directory_) { Origin.panel_->ChangeCurrentPath(Found.target_, {}); return; }
        // 파일이면 상위 폴더로 이동하고 그 파일에 커서를 둔다.
        Origin.panel_->RevealItem(QFileInfo(Found.target_).absolutePath(), hc::workspace::LocationKey(Locator{Kind, Found.target_.toStdString()}));
    });
    // 링크 대상 읽기는 SMB에서 왕복이 생긴다. 작업 스레드에서 읽는다.
    Watcher->setFuture(QtConcurrent::run([Path = Paths.front()]() -> Resolved {
        const QFileInfo Link(Path);
        auto Target = Link.isJunction() ? Link.junctionTarget() : Link.symLinkTarget();
        if (Target.isEmpty()) return {};
        Target = QDir::toNativeSeparators(QDir::cleanPath(Target));
        const QFileInfo Destination(Target);
        return {Target, Destination.isDir(), Destination.exists()};
    }));
}

void CommandUiBridge::runAsAdmin(const QModelIndex& Index)
{
    QString Reason;
    const auto Paths = nativeTargetPaths(Index, true, 1, &Reason);
    if (Paths.size() != 1 || !hc::filecontext::IsRunnableName(QFileInfo(Paths.front()).fileName())) {
        statusMessage(Reason.isEmpty() ? tr("실행 파일(exe · com · bat · cmd · msi) 하나를 고르세요.") : Reason); return;
    }
    const auto File = Paths.front().toStdWString();
    const auto Folder = QDir::toNativeSeparators(QFileInfo(Paths.front()).absolutePath()).toStdWString();
    SHELLEXECUTEINFOW Info{sizeof(Info)};
    Info.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI; Info.hwnd = mainWidget() ? reinterpret_cast<HWND>(mainWidget()->winId()) : nullptr;
    Info.lpVerb = L"runas"; Info.lpFile = File.c_str(); Info.lpDirectory = Folder.c_str(); Info.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&Info))
        if (const auto Error = GetLastError(); Error != ERROR_CANCELLED)
            statusMessage(tr("관리자 권한으로 실행할 수 없습니다: %1").arg(qt_error_string(int(Error))), 8000);
}

void CommandUiBridge::openWith(const QModelIndex& Index)
{
    QString Reason;
    const auto Paths = nativeTargetPaths(Index, true, 1, &Reason);
    if (Paths.size() != 1) { statusMessage(Reason.isEmpty() ? tr("파일 하나를 고르세요.") : Reason); return; }
    const auto File = Paths.front().toStdWString();
    OPENASINFO Info{File.c_str(), nullptr, OPEN_AS_INFO_FLAGS(OAIF_ALLOW_REGISTRATION | OAIF_EXEC)};
    const auto Result = SHOpenWithDialog(mainWidget() ? reinterpret_cast<HWND>(mainWidget()->winId()) : nullptr, &Info);
    if (FAILED(Result) && Result != HRESULT_FROM_WIN32(ERROR_CANCELLED))
        statusMessage(tr("연결 프로그램 선택 창을 열 수 없습니다(0x%1).").arg(quint32(Result), 8, 16, QChar('0')), 8000);
}

void CommandUiBridge::showProperties(const QModelIndex& Index)
{
    if (activePanel() && activePanel()->ShowPluginProperties(findModel(captureFiles(Index, false).tabId_), SourceIndex(Index))) return;
    QString Reason;
    const auto Paths = nativeTargetPaths(Index, false, hc::filecontext::MaxDetailed, &Reason);
    if (Paths.isEmpty()) { statusMessage(Reason); return; }
    ShowProperties(Paths);
}

void CommandUiBridge::ShowProperties(const QStringList& Paths)
{
    if (Paths.isEmpty()) return;
    const auto Owner = mainWidget() ? reinterpret_cast<HWND>(mainWidget()->winId()) : nullptr;
    if (Paths.size() == 1) {
        const auto Path = Paths.front().toStdWString();
        if (!SHObjectProperties(Owner, SHOP_FILEPATH, Path.c_str(), nullptr)) statusMessage(tr("Windows 속성 창을 열 수 없습니다."));
        return;
    }
    // 여러 항목: 같은 폴더의 항목을 하나의 데이터 개체로 묶어 탐색기와 같은 합계 속성 창을 연다.
    std::vector<PIDLIST_ABSOLUTE> Items; const auto Free = qScopeGuard([&Items] { for (auto* Item : Items) CoTaskMemFree(Item); });
    for (const auto& Path : Paths) {
        PIDLIST_ABSOLUTE Item = nullptr;
        if (FAILED(SHParseDisplayName(reinterpret_cast<LPCWSTR>(Path.utf16()), nullptr, &Item, 0, nullptr)) || !Item) { statusMessage(tr("Windows 속성 창을 열 수 없습니다.")); return; }
        Items.push_back(Item);
    }
    Microsoft::WRL::ComPtr<IShellItemArray> Array;
    Microsoft::WRL::ComPtr<IDataObject> Data;
    std::vector<PCIDLIST_ABSOLUTE> Lists(Items.begin(), Items.end());
    if (FAILED(SHCreateShellItemArrayFromIDLists(UINT(Lists.size()), Lists.data(), Array.GetAddressOf()))
        || FAILED(Array->BindToHandler(nullptr, BHID_DataObject, IID_PPV_ARGS(Data.GetAddressOf()))) || FAILED(SHMultiFileProperties(Data.Get(), 0)))
        statusMessage(tr("Windows 속성 창을 열 수 없습니다."));
}

void CommandUiBridge::computeHashes(const QModelIndex& Index)
{
    QString Reason;
    const auto Paths = nativeTargetPaths(Index, true, hc::filecontext::MaxDetailed, &Reason);
    if (Paths.isEmpty()) { statusMessage(Reason); return; }
    struct Digest { QString path_; QByteArray md5_, sha1_, sha256_; QString error_; };
    using Digests = QList<Digest>;
    auto* Progress = new QProgressDialog(tr("해시를 계산하는 중…"), tr("취소"), 0, 1000, mainWidget());
    hc::ui::InstallDialogOutline(Progress);
    Progress->setWindowTitle(tr("해시 계산")); Progress->setObjectName("hc.hashProgress"); Progress->setMinimumDuration(400);
    Progress->setAttribute(Qt::WA_DeleteOnClose); Progress->setWindowModality(Qt::WindowModal);
    auto* Watcher = new QFutureWatcher<Digests>(this);
    connect(Watcher, &QFutureWatcher<Digests>::progressValueChanged, Progress, &QProgressDialog::setValue);
    connect(Progress, &QProgressDialog::canceled, Watcher, &QFutureWatcher<Digests>::cancel);
    connect(Watcher, &QFutureWatcher<Digests>::finished, this, [this, Watcher, Progress = QPointer<QProgressDialog>(Progress), Origin = CaptureOrigin()] {
        CommandScope Frame(*this, {NotifyAt(Origin)});
        Watcher->deleteLater(); if (Progress) Progress->close();
        if (Watcher->isCanceled() || Watcher->future().resultCount() == 0) { statusMessage(tr("해시 계산을 취소하였습니다.")); return; }
        const auto Results = Watcher->result();
        QStringList Lines;
        for (const auto& Item : Results) {
            Lines << (hc::remote::panel::IsRemote(Item.path_) ? Item.path_ : QDir::toNativeSeparators(Item.path_));
            if (!Item.error_.isEmpty()) Lines << "  " + tr("오류: %1").arg(Item.error_);
            else Lines << "  SHA-256  " + QString::fromLatin1(Item.sha256_.toHex()) << "  SHA-1    " + QString::fromLatin1(Item.sha1_.toHex())
                       << "  MD5      " + QString::fromLatin1(Item.md5_.toHex());
            Lines << QString{};
        }
        QDialog Box(mainWidget()); Box.setWindowTitle(tr("해시 계산")); Box.setObjectName("hc.hashResult"); Box.resize(720, 360);
        auto* Layout = new QVBoxLayout(&Box);
        auto* Text = new QPlainTextEdit(Lines.join('\n').trimmed(), &Box); Text->setReadOnly(true); Text->setObjectName("hc.hashText");
        fm::style::bindMonoFont(Text); Text->setLineWrapMode(QPlainTextEdit::NoWrap); Layout->addWidget(Text);
        auto* Buttons = new QDialogButtonBox(QDialogButtonBox::Close, &Box); Layout->addWidget(Buttons);
        Buttons->button(QDialogButtonBox::Close)->setText(tr("닫기"));
        auto* Copy = Buttons->addButton(tr("모두 복사"), QDialogButtonBox::ActionRole); Copy->setObjectName("hc.hashCopy");
        connect(Copy, &QPushButton::clicked, &Box, [Text] { QApplication::clipboard()->setText(Text->toPlainText()); });
        connect(Buttons, &QDialogButtonBox::rejected, &Box, &QDialog::reject);
        hc::ui::ApplyDialogFrame(&Box, Buttons);
        Box.exec();
    });
    // 파일 내용을 읽는다. 한 번 읽으면서 세 알고리즘을 함께 계산하고, 1 MiB마다 취소를 확인한다.
    Watcher->setFuture(QtConcurrent::run([Paths](QPromise<Digests>& Promise) {
        Promise.setProgressRange(0, 1000);
        qint64 Total = 0, Done = 0;
        for (const auto& Path : Paths) Total += qMax<qint64>(0, QFileInfo(Path).size());
        Digests Results;
        QByteArray Buffer(1 << 20, Qt::Uninitialized);
        for (const auto& Path : Paths) {
            Digest Item; Item.path_ = Path;
            QFile File(Path);
            if (!File.open(QIODevice::ReadOnly)) { Item.error_ = File.errorString(); Results << Item; continue; }
            QCryptographicHash Md5(QCryptographicHash::Md5), Sha1(QCryptographicHash::Sha1); hc::crypto::Sha256 Sha256;
            for (;;) {
                if (Promise.isCanceled()) return;
                const auto Read = File.read(Buffer.data(), Buffer.size());
                if (Read < 0) { Item.error_ = File.errorString(); break; }
                if (Read == 0) break;
                const QByteArrayView Chunk(Buffer.constData(), Read);
                Md5.addData(Chunk); Sha1.addData(Chunk); Sha256.AddData(Chunk);
                Done += Read; Promise.setProgressValue(Total > 0 ? int(qMin<qint64>(1000, Done * 1000 / Total)) : 0);
            }
            if (Item.error_.isEmpty()) { Item.md5_ = Md5.result(); Item.sha1_ = Sha1.result(); Item.sha256_ = Sha256.Result(); }
            Results << Item;
        }
        Promise.setProgressValue(1000);
        Promise.addResult(Results);
    }));
}

bool CommandUiBridge::terminalActive() const { return activePanel() && activePanel()->Terminal(); }

namespace
{
    void retireFunctionBar(QVBoxLayout* Layout, fm::ui::FunctionKeyBar* Old)
    {
        if (!Old) return;
        // 활성 창을 바꾸는 도중에도 패널이 바뀐다. Qt가 아직 참조하는 기능 키 창은 이벤트가 끝난 뒤 없앤다.
        Old->setObjectName({});
        for (auto* Button : Old->buttons()) Button->setObjectName({});
        Layout->removeWidget(Old);
        Old->hide();
        Old->deleteLater();
    }
}

// 셸로 보내지 않는 키는 이 일곱 개뿐이다. 사용자가 바꾼 기능 키 막대와 섞지 않는다.
void CommandUiBridge::showTerminalKeys(QVBoxLayout* Layout, fm::ui::FunctionKeyBar* Old, bool Visible)
{
    if (Old && Old->property("hc.terminal").toBool() && (!solo() || Old->property("hc.solo").toBool() == solo()->Active())) { Old->setVisible(Visible); return; }
    retireFunctionBar(Layout, Old);
    auto* Bar = new fm::ui::FunctionKeyBar(Layout->parentWidget());
    Bar->setObjectName("hc.functionBar");
    Bar->setProperty("hc.terminal", true);
    const auto Key = [&](const char* Keys, const QString& Text, const char* Name, auto Run) {
        auto* Button = Bar->addKey(Keys, Text);
        Button->setObjectName(Name);
        Button->setFocusPolicy(Qt::NoFocus);
        Button->setAccessibleName(Text + ' ' + Keys);
        connect(Button, &QPushButton::clicked, Current(), onWindow([this, Run] {
            if (auto* Page = activePanel() ? activePanel()->Terminal() : nullptr) Run(Page);
        }));
    };
    Key("Ctrl+Shift+C", tr("복사"), "hc.terminal.copy", [](CTerminalPage* Page) { Page->Copy(); });
    Key("Ctrl+Shift+V", tr("붙여넣기"), "hc.terminal.paste", [](CTerminalPage* Page) { Page->Paste(); });
    Key("Ctrl+Shift+F", tr("찾기"), "hc.terminal.find", [](CTerminalPage* Page) { Page->Find(); });
    Key("Ctrl+Shift+K", tr("화면 지우기"), "hc.terminal.clear", [](CTerminalPage* Page) { Page->Clear(); });
    Key("Ctrl+`", tr("파일 패널로"), "hc.terminal.files", [](CTerminalPage* Page) { emit Page->panelRequested(); });
    Key("Ctrl+Tab", tr("다음 탭"), "hc.terminal.next", [](CTerminalPage* Page) { emit Page->nextTabRequested(); });
    if (const auto Keys = CSoloMode::BothKeyText(); !Keys.isEmpty()) {
        const auto* Mode = solo();
        const bool Active = Mode && Mode->Active();
        auto* Button = Bar->addKey(Keys, Active ? tr("양쪽 보기") : tr("단독 모드"));
        Button->setObjectName("hc.terminal.solo");
        Button->setFocusPolicy(Qt::NoFocus);
        Button->setAccessibleName(Button->text() + ' ' + Keys);
        Bar->setProperty("hc.solo", Active);
        connect(Button, &QPushButton::clicked, Current(), onWindow([this] { PressSoloKey(true); }));
    }
    Layout->addWidget(Bar);
    Bar->setVisible(Visible);
}

QList<hc::ui::DocumentKey> CommandUiBridge::documentKeys() const
{
    if (BookPanel::Active(bookTarget())) return {
        {"hc.book.resume",tr("이어 읽기"),"Enter"},{"hc.book.follow",tr("선택 따라가기"),"Ctrl+Q"},
        {"hc.book.separate",tr("따로 보기"),"F3"},{"hc.book.edit",tr("책 정보 편집"),"F4"},
        {"hc.book.bookmark",tr("책갈피"),"Ctrl+D"},{"hc.book.previous",tr("이전 권"),"["},
        {"hc.book.next",tr("다음 권"),"]"},{"hc.viewer.fullscreen",tr("전체 화면"),"F11"},
        {"hc.panel.toggleSolo",tr("뷰어만"),"Ctrl+Alt+F9"}};
    const auto* Mode = solo();
    const auto* View = Mode ? Mode->InsidePreview() : nullptr;
    return View ? View->DocumentKeys() : QList<hc::ui::DocumentKey>{};
}

// 단독 모드로 문서를 보고 키 입력이 문서 안에 있을 때의 막대. 앞은 그 문서의 키, 뒤는 화면을 바꾸는 키다.
void CommandUiBridge::showDocumentKeys(QVBoxLayout* Layout, fm::ui::FunctionKeyBar* Old, const QList<hc::ui::DocumentKey>& Keys, bool Visible)
{
    retireFunctionBar(Layout, Old);
    ui().functionBarKeys_ = Keys;
    auto* Bar = new fm::ui::FunctionKeyBar(Layout->parentWidget());
    Bar->setObjectName("hc.functionBar");
    Bar->setProperty("hc.document", true);
    const auto Add = [&](const QString& Key, const QString& Text, const QString& Name, auto Run) {
        auto* Button = Bar->addKey(Key, Text);
        Button->setObjectName(Name);
        Button->setFocusPolicy(Qt::NoFocus);
        Button->setAccessibleName((Text + ' ' + Key).trimmed());
        connect(Button, &QPushButton::clicked, Current(), onWindow(Run));
    };
    for (const auto& Item : Keys)
        Add(Item.key_, Item.label_, "hc.document." + Item.id_, [this, Id = Item.id_] {
            if (Id.startsWith("hc.")) { ExecuteCommand(Id); return; }
            if (auto* View = solo() ? solo()->InsidePreview() : nullptr) View->RunDocumentKey(Id);
        });
    if (BookPanel::Active(bookTarget())) {
        Layout->addWidget(Bar);
        BookPanel::UpdateKeys(bookTarget(),Bar);
        Bar->setVisible(Visible);
        return;
    }
    const auto KeyOf = [this](const char* Id) { const auto* Command = Action(Id); return Command ? Command->property("hc.keyLabel").toString() : QString{}; };
    Add(KeyOf("hc.viewer.quick"), tr("미리 보기 닫기"), "hc.document.close", [this] { ExecuteCommand("hc.viewer.quick", {}); });
    if (solo()->Fullscreen().CanToggle())
        Add(CSoloMode::FullscreenKeyText(), tr("전체 화면"), "hc.document.fullscreen", [this] { solo()->ToggleFullscreen(); });
    Add(CSoloMode::BothKeyText(), tr("양쪽 보기"), "hc.document.both", [this] { PressSoloKey(true); });
    Add(KeyOf("hc.viewer.returnFocus"), tr("파일 패널로"), "hc.document.return", [this] { ExecuteCommand("hc.viewer.returnFocus", {}); });
    Layout->addWidget(Bar);
    Bar->setVisible(Visible);
}

int CommandUiBridge::recycleCaptions() const
{
    const auto View = activePanel() ? activePanel()->RecycleView() : hc::recycle::PanelView{};
    if (View) return View.kind_ == hc::recycle::PanelView::Kind::Raw ? 0 : 1;
    return ui().recycle_ && ui().recycle_->OtherIsBin() ? 2 : 0;
}

void CommandUiBridge::SyncTerminalKeys()
{
    const auto* Bar = mainWidget() ? mainWidget()->findChild<fm::ui::FunctionKeyBar*>("hc.functionBar") : nullptr;
    if (terminalActive() != (ui().functionBarKind_ == 4) || (ui().functionBarKind_ == 4 && solo() && Bar && Bar->property("hc.solo").toBool() != solo()->Active()))
        RefreshFunctionBar();
}

void CommandUiBridge::RefreshFunctionBar() {
    auto* Window = qobject_cast<QMainWindow*>(mainWidget().data()); if (!Window) return;
    auto* Layout = qobject_cast<QVBoxLayout*>(Window->centralWidget()->layout()); if (!Layout) return;
    auto* Old = Window->findChild<fm::ui::FunctionKeyBar*>("hc.functionBar");
    const auto General = hc::settings::AppSettings().Read(hc::settings::Section::General).toObject();
    if (terminalActive()) {
        ui().functionBarKind_ = 4;
        showTerminalKeys(Layout, Old, General["showFunctionBar"].toBool(hc::defaults::DefaultValue("general/showFunctionBar").toBool()));
        return;
    }
    if (const auto Keys = documentKeys(); !Keys.isEmpty()) {
        ui().functionBarKind_ = 5;
        showDocumentKeys(Layout, Old, Keys, General["showFunctionBar"].toBool(hc::defaults::DefaultValue("general/showFunctionBar").toBool()));
        return;
    }
    // 활성 패널이 프로세스·서비스 보기면 그 보기의 기능 키 막대를 보인다.
    ui().functionBarKind_ = ui().environmentCommands_ && ui().environmentCommands_->Active() ? 3 : ui().registryCommands_ && ui().registryCommands_->Active() ? 2 : ui().system_ ? ui().system_->ActiveKind() : -1;
    ui().functionBarRecycle_ = recycleCaptions();
    const auto RecycleCaption = [this](const QString& Id, const QString& Caption) {
        if (ui().functionBarRecycle_ == 1 && Id == "hc.file.delete") return tr("영구 삭제");
        if (ui().functionBarRecycle_ == 2 && Id == "hc.file.move") return tr("휴지통으로");
        return Caption;
    };
    const auto Kind = ui().functionBarKind_ == 3 ? hc::ui::FunctionBarKind::SystemEnvironmentView : ui().functionBarKind_ == 2 ? hc::ui::FunctionBarKind::RegistryView : ui().functionBarKind_ == 0 ? hc::ui::FunctionBarKind::ProcessView : ui().functionBarKind_ == 1 ? hc::ui::FunctionBarKind::ServiceView : hc::ui::FunctionBarKind::File;
    const auto Desired = hc::ui::FunctionCommandsFor(General, Kind); QStringList Current;
    if (Old) for (auto* Button : Old->buttons()) Current.append(Button->property("hc.commandId").toString());
    if (Old && Current == Desired) {
        for (int Slot = 0; Slot < Desired.size(); ++Slot) {
            auto* Command = Action(Desired[Slot]);
            const auto Label = Command ? Command->property("hc.baseLabel").toString() : Desired[Slot];
            hc::ui::SetFunctionCaption(Old->buttons()[Slot], Command, RecycleCaption(Desired[Slot], hc::ui::FunctionCaptionFor(General, Kind, Slot, Desired[Slot], Label)));
        }
        Old->setVisible(General["showFunctionBar"].toBool(hc::defaults::DefaultValue("general/showFunctionBar").toBool())); return;
    }
    retireFunctionBar(Layout, Old);
    auto* Bar = new fm::ui::FunctionKeyBar(Window->centralWidget()); Bar->setObjectName("hc.functionBar");
    for (int Slot = 0; Slot < Desired.size(); ++Slot) {
        const auto& Id = Desired[Slot];
        auto* Command = Action(Id); const auto Label = Command ? Command->property("hc.baseLabel").toString() : Id;
        auto* Button = Bar->addKey({}, RecycleCaption(Id, hc::ui::FunctionCaptionFor(General, Kind, Slot, Id, Label))); Button->setObjectName("hc.function." + Id); Button->setProperty("hc.commandId", Id);
        if (Command) hc::ui::BindFunctionButton(Button, Command); else Button->setEnabled(false);
    }
    Layout->addWidget(Bar); Bar->setVisible(hc::settings::AppSettings().Read(hc::settings::Section::General).toObject()["showFunctionBar"].toBool(hc::defaults::DefaultValue("general/showFunctionBar").toBool()));
}

bool CommandUiBridge::ReloadMenu() { return !ui().userMenu_ || ui().userMenu_->Reload(); }

void CommandUiBridge::RefreshShortcutLabels()
{
    const auto* Manager = TyStCommandMgr::GetInstance();
    const auto Global = hc::ui::IndexCommandKeys(Manager->Retrieve());
    const auto CommandLine = hc::ui::IndexCommandKeys(Manager->RetrieveForScope(hc::ui::InputScope::CommandLine));
    const auto Process = hc::ui::IndexCommandKeys(Manager->RetrieveForScope(hc::ui::InputScope::ProcessView));
    const auto Service = hc::ui::IndexCommandKeys(Manager->RetrieveForScope(hc::ui::InputScope::ServiceView));
    const auto Registry = hc::ui::IndexCommandKeys(Manager->RetrieveForScope(hc::ui::InputScope::RegistryView));
    const auto TagKeys = hc::ui::IndexCommandKeys(Manager->RetrieveForScope(hc::ui::InputScope::TagView));
    const auto Environment = hc::ui::IndexCommandKeys(Manager->RetrieveForScope(hc::ui::InputScope::SystemEnvironmentView));
    for (auto It = ui().actions_.begin(); It != ui().actions_.end(); ++It) {
        if (!It.value()) continue;
        auto* Command = It.value().data();
        const hc::ui::TyCommandKeyIndex* Index = &Global;
        switch (hc::ui::HomeScope(It.key())) {
        case hc::ui::InputScope::TagView: Index = &TagKeys; break;
        case hc::ui::InputScope::CommandLine: Index = &CommandLine; break;
        case hc::ui::InputScope::ProcessView: Index = &Process; break;
        case hc::ui::InputScope::ServiceView: Index = &Service; break;
        case hc::ui::InputScope::RegistryView: Index = &Registry; break;
        case hc::ui::InputScope::SystemEnvironmentView: Index = &Environment; break;
        default: break;
        }
        const auto Keys = Index->value(hc::ui::CommandId(It.key()));
        QStringList Labels;
        // Qt 는 Shift+Tab 을 Backtab 으로 적는다. 자판에 있는 이름으로 보인다.
        for (const auto& Key : Keys) Labels.append(Key.toString(QKeySequence::NativeText).replace("Backtab", "Tab"));
        const auto Label = Labels.value(0);
        const auto Base = Command->property("hc.baseLabel").toString();
        Command->setProperty("hc.keyLabel", Label);
        Command->setProperty("hc.ownKeyLabel", Label);
        Command->setToolTip(Base + (Labels.isEmpty() ? tr(" · 단축키 없음") : " · " + Labels.join(", ")));
        Command->setText(Base + (Label.isEmpty() ? QString{} : "\t" + Label));
    }
    if (mainWidget()) mainWidget()->setProperty("hc.shortcutRevision", mainWidget()->property("hc.shortcutRevision").toInt() + 1);
    if (auto* Find = mainWidget() ? mainWidget()->findChild<fm::ui::FindBox*>("hc.mainFind") : nullptr) {
        const auto* Focus = Action("hc.search.focus");
        const auto Key = Focus ? Focus->property("hc.keyLabel").toString() : QString{};
        const auto Hint = tr("현재 폴더에서 찾기") + (Key.isEmpty() ? QString{} : "  " + Key);
        Find->setProperty("hc.folderHint", Hint);
        if (!activePanel() || !activePanel()->Document()) Find->setPlaceholderText(Hint);
    }
    if (const auto* NewTab = Action("hc.tab.new"))
        for (auto* Strip : mainWidget()->findChildren<fm::ui::PanelTabStrip*>()) Strip->newTabButton()->setToolTip(NewTab->toolTip());
}

void CommandUiBridge::finishCreatedFolderNavigation()
{
    for (auto It = createdFolderNavigation_.begin(); It != createdFolderNavigation_.end();) {
        const auto& Navigation = It->second;
        if (!Navigation.ready_) { ++It; continue; }
        if (Navigation.model_ && For(Navigation.model_) != Current()) { ++It; continue; }
        auto* Model = findModel(Navigation.tab_);
        if (!Model || Model != Navigation.model_ || !Model->GetRoot() || PanelModel(PanelOf(Model)) != Model
            || Model->WorkspaceLocation() != Navigation.source_) { It = createdFolderNavigation_.erase(It); continue; }
        // A watcher refresh can overlap job completion. Keep the intent until
        // it settles, but never navigate a replaced tab/model or changed root.
        if (Model->IsLoading()) { ++It; continue; }
        const auto Target = Navigation.target_; It = createdFolderNavigation_.erase(It);
        PanelOf(Model)->ChangeCurrentPath(QString::fromStdString(Target.root_), {});
    }
}

void CommandUiBridge::finishCreatedFileFocus()
{
    for (auto It = createdFileFocus_.begin(); It != createdFileFocus_.end();) {
        const auto& Intent = It->second;
        if (!Intent.ready_) { ++It; continue; }
        if (Intent.model_ && For(Intent.model_) != Current()) { ++It; continue; }
        auto* Model = findModel(Intent.tab_);
        if (!Model || Model != Intent.model_ || !Model->GetRoot() || Model->WorkspaceLocation() != Intent.source_
            || PanelModel(PanelOf(Model)) != Model) { It = createdFileFocus_.erase(It); continue; }
        if (Model->IsLoading()) { ++It; continue; }
        const auto Panel = PanelOf(Model); const auto View = qobject_cast<CGridView*>(Panel->GetFocusView(Panel->CurrentTabIndex()));
        for (int Row = 0; View && Row < Model->rowCount(); ++Row) {
            const auto Source = Model->index(Row,0); const auto Entry = Model->GetFileInfo(Source);
            if (!Entry || Entry->Name_ != Intent.name_) continue;
            if (Entry->storageEntry_) {
                const auto Key = hc::workspace::SelectionKey(*Entry->storageEntry_);
                // Creation moves the cursor without marking the new entry.
                View->RestoreSelection(View->CaptureSelection(), Key);
            }
            break;
        }
        It = createdFileFocus_.erase(It);
    }
}

CSoloMode* CommandUiBridge::solo() const
{
    const auto* Main = qobject_cast<QMainUI*>(mainWidget().data());
    return Main ? Main->Solo() : nullptr;
}

CTabManager* CommandUiBridge::tabs() const
{
    const auto* Main = qobject_cast<QMainUI*>(mainWidget().data());
    return Main ? Main->Tabs() : nullptr;
}

bool CommandUiBridge::StepTab(int Delta)
{
    auto* Manager = tabs();
    return Manager && Manager->Step(Delta);
}

void CommandUiBridge::refreshTabCommands()
{
    auto* Manager = tabs();
    if (!Manager || !activePanel()) return;
    for (auto It = ui().actions_.cbegin(); It != ui().actions_.cend(); ++It)
        if (It.value() && CTabManager::Handles(It.key())) It.value()->setEnabled(Manager->CanInvoke(It.key()));
    Manager->RefreshSections();
    const auto* Set = panels();
    const int Count = Set ? Set->Count() : 0;
    // 메뉴의 이름은 미리 보기가 열릴 자리를 말한다.
    if (auto* Quick = Action("hc.viewer.quick")) {
        const auto Label = Count == 1 ? tr("빠른 보기") : Count > 2 ? tr("대상 패널 미리 보기") : tr("반대 패널 미리 보기");
        if (Quick->property("hc.baseLabel").toString() != Label) {
            Quick->setProperty("hc.baseLabel", Label);
            const auto Key = Quick->property("hc.keyLabel").toString();
            Quick->setText(Label + (Key.isEmpty() ? QString{} : "\t" + Key));
        }
    }
    // 키를 따로 지정하지 않았으면 지금 패널에서 같은 일을 하는 '왼쪽/오른쪽 패널로 이동' 키를 보인다. 둘일 때만 같은 일이다.
    if (auto* Move = Action("hc.tab.moveToOther"); Move && Move->property("hc.ownKeyLabel").toString().isEmpty()) {
        const int At = Count == 2 ? Set->IndexOf(Set->Target(activePanel())) : -1;
        const auto* Side = At == 0 ? Action("hc.tab.moveToLeft") : At == 1 ? Action("hc.tab.moveToRight") : nullptr;
        const auto Key = Side ? Side->property("hc.keyLabel").toString() : QString{};
        if (Move->property("hc.keyLabel").toString() != Key || !Move->text().endsWith(Key)) {
            Move->setProperty("hc.keyLabel", Key);
            Move->setText(Move->property("hc.baseLabel").toString() + (Key.isEmpty() ? QString{} : "\t" + Key));
        }
    }
}

void CommandUiBridge::refreshActionState()
{
    auto* Books = bookTarget();
    BookPanel::RestoreCommands(this,Books);
    const bool Reading = BookPanel::Active(Books);
    const bool Tags=hc::tag::TagView::Enabled();
    if (auto* Root=mainWidget()->findChild<QMenu*>("hc.userMenu.tag")) Root->menuAction()->setVisible(Tags);
    for (const auto& C : hc::tag::Commands) {
        const auto Id=QString::fromLatin1(C.id_);
        if (auto* A=Action(Id)) {
            A->setVisible(Tags);
            A->setEnabled(Tags && hc::tag::CanInvoke(activePanel(),Id));
        }
    }
    for (const auto& C : hc::comic::Commands) if (auto* A = Action(QString::fromLatin1(C.id_))) A->setEnabled(ui().comics_->CanInvoke(activePanel(), A->property("hc.commandId").toString()));
    for (const auto& C : hc::recycle::Commands) if (auto* A = Action(QString::fromLatin1(C.id_))) A->setEnabled(ui().recycle_->CanInvoke(A->property("hc.commandId").toString()));
    finishCreatedFolderNavigation();
    finishCreatedFileFocus();
    // 시스템 보기를 떠났을 때만 껐던 명령을 되돌린다. 아래 규칙이 파일 보기 기준으로 다시 정한다.
    // 시스템 보기에 머무는 동안에는 켰다 끄기를 반복하지 않는다(QAction::changed가 메뉴·기능 키 막대를 매번 다시 그린다).
    const int SystemKind = ui().environmentCommands_ && ui().environmentCommands_->Active() ? 3 : ui().registryCommands_ && ui().registryCommands_->Active() ? 2 : ui().system_ ? ui().system_->ActiveKind() : -1;
    if (SystemKind < 0)
        for (const auto& Id : std::exchange(ui().systemDisabled_, {})) if (auto* Command = Action(Id)) Command->setEnabled(true);
    // 메뉴 체크와 사용 가능 상태. 누를 때 QAction 이 스스로 바꾼 체크도 여기서 실제 상태로 맞춘다.
    if (const auto* Mode = solo()) {
        if (auto* Toggle = Action("hc.panel.toggleSolo")) Toggle->setChecked(Mode->Active());
        if (auto* Both = Action("hc.panel.showBoth")) Both->setEnabled(Mode->Active());
        if (auto* Full = Action("hc.viewer.fullscreen"); Full && !Reading) Full->setEnabled(Mode->Fullscreen().CanToggle());
        if (auto* Swap = Action("hc.panel.swapPosition")) Swap->setEnabled(Mode->CanExchange());
    }
    refreshTabCommands();
    if (ui().workspaces_) ui().workspaces_->Refresh();
    if (auto* Back = Action("hc.navigate.back")) Back->setEnabled(activePanel() && activePanel()->CanNavigateHistory(-1));
    if (auto* Forward = Action("hc.navigate.forward")) Forward->setEnabled(activePanel() && activePanel()->CanNavigateHistory(1));
    const auto* Model = PanelModel(activePanel());
    if (auto* Compatibility = Action("hc.navigate.compatibility")) Compatibility->setChecked(Model && !Model->ProviderEnabled());
    const bool Ready = Model && Model->GetRoot() && !Model->HasNavigationFallback() && Model->CanUseSnapshot();
    const auto Here = Ready ? Model->WorkspaceLocation() : Locator{};
    const auto Enable = [&](const QString& Id, bool Enabled) {
        if (Reading && (BookPanel::Redirected(Id) || BookPanel::Blocked(Books,Id))) return;
        hc::remote::panel::EnableCommand(Action(Id), Id, Enabled, hc::remote::panel::BlockedReason(Here, Id));
    };
    for (auto It = ui().actions_.cbegin(); It != ui().actions_.cend(); ++It)
        if (It.key().startsWith("hc.selection.") && It.value()) It.value()->setEnabled(Ready);
    if (auto* Command = Action("hc.file.folderSize")) Command->setEnabled(Ready && Model->ProviderEnabled());
    for (const auto* Id : {"hc.file.shellMenu"})
        if (auto* Command = Action(Id)) Command->setEnabled(Ready && (Model->WorkspaceLocation().kind_ == LocatorKind::Local || Model->WorkspaceLocation().kind_ == LocatorKind::Smb));
    for (const auto* Id : {"hc.file.mklink", "hc.file.copy", "hc.file.move", "hc.file.rename", "hc.file.mkdir", "hc.file.delete", "hc.file.new",
        "hc.file.compare", "hc.file.edit", "hc.viewer.open", "hc.viewer.quick", "hc.file.permissions", "hc.archive.create", "hc.archive.extract", "hc.iso.create"})
        Enable(Id, Ready);
    // These legacy handlers are still empty. Keep their IDs for old settings,
    // but don't advertise an operation which cannot change anything yet.
    for (const auto* Id : {"hc.file.normalize"}) if (auto* Command = Action(Id)) Command->setEnabled(false);
    for (const auto* Id : {"hc.file.new", "hc.file.mkdir"})
        Enable(Id, Ready && (!Model->IsSearchResults() || (Model->IsFlatListing() && QString(Id) == "hc.file.mkdir")));
    // HC 문맥 메뉴는 모든 위치에서 열린다. 쓸 수 없는 항목은 메뉴가 항목마다 이유와 함께 끈다(설계 8.3절).
    const bool NativeLocation = Ready && (Model->IsSearchResults() || Model->IsRecycleView() || Model->WorkspaceLocation().kind_ == LocatorKind::Local
        || Model->WorkspaceLocation().kind_ == LocatorKind::Smb);
        Enable("hc.file.batchRename", NativeLocation || (Ready && Model->WorkspaceLocation().kind_ == LocatorKind::Plugin
            && hc::remote::panel::IsRemote(Model->WorkspaceLocation()) && Model->GetRoot()->WriteProvider())
            || (Ready && Model->WorkspaceLocation().kind_ == LocatorKind::Archive
            && ArchiveEndpoint(Model, true).HasValue()));
    for (const auto* Id : {"hc.file.contextMenu", "hc.clipboard.copyPath"}) if (auto* Command = Action(Id)) Command->setEnabled(Ready);
    for (const auto* Id : {"hc.navigate.linkTarget", "hc.file.runAsAdmin", "hc.file.openWith", "hc.file.properties", "hc.file.hash"})
        if (auto* Command = Action(Id)) Command->setEnabled(NativeLocation);
    // 파일 시스템 플러그인은 자기 속성 창을 연다.
    if (const auto Mounted = Ready ? hc::wfx::Mounts::Shared().Find(Model->WorkspaceLocation()) : nullptr)
        if (auto* Command = Action("hc.file.properties")) Command->setEnabled(Mounted->Has("FsExecuteFile"));
    // 권한 확인은 로컬과 검색 결과만 지원한다. SMB에서 켜 둔 채 아무 안내 없이 끝나지 않게 한다.
    if (auto* Command = Action("hc.file.permissions"))
        Command->setEnabled(Ready && (Model->IsSearchResults() || Model->WorkspaceLocation().kind_ == LocatorKind::Local));
    if (auto* Convert = Action("hc.media.convertSelection"))
        Convert->setVisible(NativeLocation);
    const bool ClipboardSource = Ready && Model->ProviderEnabled() && Model->SnapshotProvider();
    if (auto* Command = Action("hc.clipboard.copy")) Command->setEnabled(ClipboardSource);
    Enable("hc.clipboard.cut", ClipboardSource
        && (Model->IsSearchResults() || Model->IsRecycleView() || Model->WorkspaceLocation().kind_ == LocatorKind::Local
            || Model->WorkspaceLocation().kind_ == LocatorKind::Smb
            || (Model->WorkspaceLocation().kind_ == LocatorKind::Plugin && Model->GetRoot()->WriteProvider())));
    Enable("hc.clipboard.paste", ClipboardSource && (clipboard_ || !clipboardRemote_.isEmpty())
        && !Model->IsSearchResults() && (Model->WorkspaceLocation().kind_ == LocatorKind::Local
            || Model->WorkspaceLocation().kind_ == LocatorKind::Smb
            || (Model->WorkspaceLocation().kind_ == LocatorKind::Plugin && Model->GetRoot()->WriteProvider())
            || (Model->WorkspaceLocation().kind_ == LocatorKind::Archive && PackBlocked(Model).isEmpty())));
    if (auto* Command = Action("hc.search.openLocation")) Command->setEnabled(Ready && Model->IsSearchResults());
    if (auto* Command = Action("hc.view.flat.toggle")) {
        const bool Flat = Model && Model->IsFlatListing();
        if (Command->isChecked() != Flat) Command->setChecked(Flat);
        const bool Enabled = !(Reading && BookPanel::Blocked(Books, "hc.view.flat.toggle"))
            && (Flat || (activePanel() && activePanel()->CanStartFlatView()));
        if (Command->isEnabled() != Enabled) Command->setEnabled(Enabled);
        const auto Tip = Enabled ? QString{} : tr("로컬 · 네트워크 드라이브 폴더에서만 사용할 수 있습니다.");
        if (Command->toolTip() != Tip) Command->setToolTip(Tip);
    }
    if (auto* Command = Action("hc.audio.playPause")) {
        bool Playable = false;
        if (Ready && audio_) {
            const auto Index = SourceIndex(commandIndex());
            // A reset can leave no focused row, or activate another panel while
            // a modal command still carries its original source model.
            if (Index.isValid() && Index.model() == Model)
                if (const auto Item = Model->GetFileInfo(Index))
                    Playable = Item->storageEntry_ && (audio_->CanPlay(*Item->storageEntry_) || video_->CanPlay(*Item->storageEntry_));
        }
        Command->setEnabled(Playable || (audio_ && audio_->IsActive()) || video_->HasLast() || (quick().view_ && quick().view_->HasVideo()));
    }
    if (auto* Command = Action("hc.file.ads.allowInternetBlock"))
        Command->setEnabled(Ready && (Model->WorkspaceLocation().kind_ == LocatorKind::Local || Model->WorkspaceLocation().kind_ == LocatorKind::Smb));
    if (auto* Command = Action("hc.file.attributes")) {
        const bool Native = Ready && (Model->IsRecycleView() || Model->WorkspaceLocation().kind_ == LocatorKind::Local || Model->WorkspaceLocation().kind_ == LocatorKind::Smb);
        const bool Remote = Ready && Model->WorkspaceLocation().kind_ == LocatorKind::Plugin
            && (Model->WorkspaceLocation().root_.starts_with("sftp://") || hc::wfx::IsWfx(Model->WorkspaceLocation()));
        Command->setEnabled(Native || Remote);
        Command->setToolTip(Remote ? tr("원격 파일이나 폴더의 권한을 변경합니다.")
            : Native ? tr("선택한 파일·폴더의 속성과 수정 시각을 변경합니다.") : tr("로컬 또는 SMB 파일·폴더에서 사용할 수 있습니다."));
    }
    // 휴지통에서 막는 명령. 위의 규칙이 켠 것만 끈다.
    if (activePanel() && activePanel()->RecycleView()) {
        for (auto It = ui().actions_.cbegin(); It != ui().actions_.cend(); ++It)
            if (It.value() && It.value()->isEnabled() && ui().recycle_->Blocks(It.key())) It.value()->setEnabled(false);
    }
    else if (ui().recycle_->OtherIsBin()) { if (auto* Command = Action("hc.file.copy")) Command->setEnabled(false); }
    if (!ui().system_) return;
    ui().system_->RefreshState();
    if (ui().registryCommands_ && ui().registryCommands_->ActiveView())
        for (const auto& Id : {"hc.navigate.refresh", "hc.navigate.forceRefresh", "hc.navigate.path"})
            if (auto* Command = Action(Id)) Command->setEnabled(true);
    for (auto It = ui().actions_.cbegin(); It != ui().actions_.cend(); ++It)
        if (It.value() && It.key().startsWith("hc.registry."))
            It.value()->setEnabled(ui().registryCommands_ && ui().registryCommands_->ActiveView() && ui().registryCommands_->ActiveView()->CanExecuteCommand(It.key()));
    if (ui().registryCommands_) ui().registryCommands_->RefreshState();
    if (ui().environmentCommands_) ui().environmentCommands_->RefreshState();
    const int Kind = SystemKind;
    // Ctrl+Q는 시스템 보기에서 반대 패널 상세 보기를 연다. 열린 미리 보기는 문서 안에 있을 때(활성 패널이 목록이 아닐 때)도 닫는다.
    if (auto* Command = Action("hc.viewer.quick"); Command && !Reading) Command->setEnabled(Ready || quick().view_ || Kind >= 0 || ui().system_->DetailOpen() || (ui().registryCommands_ && (ui().registryCommands_->ActiveView() || ui().registryCommands_->DetailOpen())));
    if (Kind >= 0) {
        // 덮인 파일 목록에 닿는 명령은 메뉴·도구 모음에서도 끈다.
        for (auto It = ui().actions_.cbegin(); It != ui().actions_.cend(); ++It)
            if (It.value() && It.value()->isEnabled() && !hc::ui::IsSystemViewGlobalCommand(It.key())) { It.value()->setEnabled(false); ui().systemDisabled_.insert(It.key()); }
    }
    // 책장에서는 Git 명령을 끈 채로 둔다. 매번 켰다가 끄면 메뉴와 기능 키를 계속 다시 그린다.
    if (activePanel() && activePanel()->Git() && !(Reading && BookPanel::Blocked(Books, "hc.git.history")))
        activePanel()->Git()->UpdateCommands(this);
    BookPanel::UpdateCommands(bookTarget(),this);
    if (terminalActive()) SyncTerminalKeys();
    else if (const auto Keys = documentKeys(); !Keys.isEmpty() ? ui().functionBarKind_ != 5 || Keys != ui().functionBarKeys_ : Kind != ui().functionBarKind_ || recycleCaptions() != ui().functionBarRecycle_)
        RefreshFunctionBar();
}

void CommandUiBridge::createCommandUi()
{
    auto* Window = qobject_cast<QMainWindow*>(mainWidget().data());
    if (!Window) return;
    // Adopt existing actions rather than reconnecting their operations. Dynamic
    // plugin and automation menus keep their hosts, including script reloads.
    const QHash<QString, QString> Names{
        {"hc.menu.file.new", "hc.file.new"}, {"hc.menu.file.batchRename", "hc.file.batchRename"},
        {"hc.menu.permissions", "hc.file.permissions"}, {"hc.menu.jobs.show", "hc.jobs.show"},
        {"hc.menu.archive.create", "hc.archive.create"}, {"hc.menu.archive.extract", "hc.archive.extract"}, {"hc.menu.iso.create", "hc.iso.create"}, {"hc.menu.iso.inspect", "hc.iso.inspect"},
        {"hc.menu.search", "hc.search.show"}, {"hc.menu.compatibility", "hc.navigate.compatibility"},
        {"hc.menu.wfx.open", "hc.plugin.wfx.open"}, {"hc.menu.wdx.query", "hc.plugin.wdx.query"},
        {"hc.menu.dopus.open", "hc.plugin.dopus.open"}, {"hc.menu.dopus.query", "hc.plugin.dopus.query"},
        {"hc.menu.automation", "hc.automation.show"}, {"acShowMainOpts", "hc.settings.show"}
    };
    for (auto* Existing : Window->findChildren<QAction*>()) {
        auto Id = Names.value(Existing->objectName());
        if (Id.isEmpty() && Existing->objectName().startsWith("hc.menu.hc.")) Id = Existing->objectName().mid(8);
        if (!Id.isEmpty()) ui().actions_.insert(Id, Existing);
    }
    const auto Add = [this](const QString& Id, const QString& Label, std::function<void()> Invoke) {
        auto* Command = new QAction(Label, Current()); Command->setObjectName("hc.action." + Id); ui().actions_.insert(Id, Command);
        Command->setProperty("hc.commandId", Id); Command->setProperty("hc.baseLabel", Label);
        connect(Command, &QAction::triggered, Current(), onWindow(std::move(Invoke)));
    };
    for (const auto& C : hc::tag::Commands) {
        const auto Id=QString::fromLatin1(C.id_);
        Add(Id,QCoreApplication::translate("TagCommands",C.label_),[this,Id] {
            hc::tag::Invoke(activePanel(),Id,commandIndex());
        });
    }
    for (const auto& C : hc::comic::Commands) {
        const auto Id = QString::fromLatin1(C.id_);
        Add(Id, hc::comic::CommandLabel(C), [this, Id] { ui().comics_->Invoke(activePanel(), Id, commandIndex()); });
    }
    for (const auto& C : hc::recycle::Commands) {
        const auto Id = QString::fromLatin1(C.id_);
        Add(Id, hc::recycle::CommandLabel(C), [this, Id] { ui().recycle_->Invoke(Id, commandIndex()); });
    }
    Add("hc.file.compare", tr("파일·폴더 비교"), [this] { Dispatch("hc.file.compare", {}, "ui", commandIndex()); });
    Add("hc.file.edit", tr("문서 편집"), [this] { Dispatch("hc.file.edit", {}, "ui", commandIndex()); });
    Add("hc.media.convert",tr("포맷 변환기…"),[this]{PromptMedia(commandIndex());});
    Add("hc.media.convertSelection",tr("포맷 변환기…"),[this]{PromptMedia(commandIndex());});
    Add("hc.app.activate", tr("HyperCommander 창 활성화"), [Window] {
        if (!Window->isVisible()) Window->show();
        const auto Main = reinterpret_cast<HWND>(Window->winId());
        if (IsIconic(Main)) ShowWindow(Main, SW_RESTORE);
        auto* Modal = QApplication::activeModalWidget();
        const auto Target = Modal ? reinterpret_cast<HWND>(Modal->winId()) : Main;
        if (SetForegroundWindow(Target)) return;
        // A chord handled by the keyboard hook may not grant foreground access.
        const auto Foreground = GetForegroundWindow();
        const auto Thread = GetCurrentThreadId();
        const auto Other = GetWindowThreadProcessId(Foreground, nullptr);
        if (Other && Other != Thread && !IsHungAppWindow(Foreground) && AttachThreadInput(Thread, Other, TRUE)) {
            BringWindowToTop(Target);
            SetForegroundWindow(Target);
            AttachThreadInput(Thread, Other, FALSE);
        }
    });
    Add("hc.app.exit", tr("종료"), [Window] {
        if (auto* Main = qobject_cast<QMainUI*>(Window)) Main->RequestExit();
        else Window->close();
    });
    Add("hc.menu.reload", tr("메뉴 파일 다시 읽기"), [this] { QTimer::singleShot(0, Current(), onWindow([this] { if (ui().userMenu_) ui().userMenu_->Reload(); })); });
    Add("hc.menu.edit", tr("메뉴 파일 열기"), [this, Window] {
        if (ui().userMenu_ && !QDesktopServices::openUrl(QUrl::fromLocalFile(ui().userMenu_->FileName())))
            Window->statusBar()->showMessage(tr("메뉴 파일을 열 수 없습니다: %1").arg(ui().userMenu_->FileName()));
    });
    Add("hc.app.about", tr("HyperCommander 정보"), [Window] {
        QDialog Box(Window); Box.setWindowTitle(QObject::tr("HyperCommander 정보")); Box.setObjectName("hc.about");
        // Reserve room for the title, application badge and caption controls.
        Box.setMinimumWidth(Box.fontMetrics().horizontalAdvance(Box.windowTitle()) + 208);
        auto* Layout = new QVBoxLayout(&Box);
        auto* Description = new QLabel(QObject::tr("HyperCommander\n버전 %1\n두 패널 파일 관리자 · Watercolor UI")
            .arg(QString::fromLatin1(nsHC::CLIENT_VERSION)), &Box);
        Description->setTextFormat(Qt::PlainText); Description->setTextInteractionFlags(Qt::TextSelectableByMouse); Layout->addWidget(Description);
        auto* Buttons = new QDialogButtonBox(QDialogButtonBox::Close, &Box); Layout->addWidget(Buttons);
        Buttons->button(QDialogButtonBox::Close)->setText(QObject::tr("닫기"));
        auto* Update = Buttons->addButton(QObject::tr("업데이트 확인…"), QDialogButtonBox::ActionRole); Update->setObjectName("hc.about.checkUpdate");
        Update->setEnabled(Window->findChild<QAction*>("hc.update.check") != nullptr);
        bool CheckRequested = false;
        QObject::connect(Update, &QPushButton::clicked, &Box, [&] { CheckRequested = true; Box.accept(); });
        QObject::connect(Buttons, &QDialogButtonBox::rejected, &Box, &QDialog::reject);
        hc::ui::ApplyDialogFrame(&Box, Buttons);
        if (Box.exec() == QDialog::Accepted && CheckRequested)
            if (auto* Action = Window->findChild<QAction*>("hc.update.check")) Action->trigger();
    });
    Add("hc.app.update", tr("업데이트 확인"), [Window] { if (auto* Action = Window->findChild<QAction*>("hc.update.check")) Action->trigger(); });
    Add("hc.file.shellMenu", tr("탐색기 메뉴"), [this] { ShowShellMenu(commandIndex()); });
    Add("hc.file.folderSize", tr("하위 폴더 점유 공간 계산"), [this] {
        if (auto* Model = PanelModel(activePanel())) Model->RequestDirectorySizes();
    });
    // HC 문맥 메뉴와 메뉴의 새 명령(설계 261110). 단축키 · 메뉴 바 · 자동화에서도 같은 ID로 쓴다.
    Add("hc.file.contextMenu", tr("문맥 메뉴"), [this] { ShowContextMenu(commandIndex()); });
    Add("hc.navigate.linkTarget", tr("링크 대상 위치로 이동"), [this] { navigateLinkTarget(commandIndex()); });
    Add("hc.file.runAsAdmin", tr("관리자 권한으로 실행"), [this] { runAsAdmin(commandIndex()); });
    Add("hc.file.openWith", tr("연결 프로그램 선택…"), [this] { openWith(commandIndex()); });
    Add("hc.file.properties", tr("Windows 속성…"), [this] { showProperties(commandIndex()); });
    Add("hc.file.hash", tr("해시 계산…"), [this] { computeHashes(commandIndex()); });
    Add("hc.menu.contextEdit", tr("문맥 메뉴 파일 열기"), [this] { editContextMenuFile(); });
    Add("hc.commandLine.activate", tr("명령행 입력 활성화"), [Window] {
        QMetaObject::invokeMethod(Window, "ActivateCommandLine", Qt::DirectConnection);
    });
    Add("hc.commandLine.execute", tr("명령행 실행"), [Window] {
        QMetaObject::invokeMethod(Window, "SubmitCommandLine", Qt::DirectConnection, Q_ARG(bool, false));
    });
    Add("hc.commandLine.keepOpen", tr("명령행 실행 후 창 유지"), [Window] {
        QMetaObject::invokeMethod(Window, "SubmitCommandLine", Qt::DirectConnection, Q_ARG(bool, true));
    });
    // 오디오 미리 듣기. 목록 루프의 기본 처리(InvokeCommand)로 빠지지 않도록 먼저 만든다.
    Add("hc.audio.playPause", tr("재생/일시정지"), [this] { playPauseAudio(); });
    Add("hc.audio.stop", tr("정지"), [this] { if (video_->UseVideo()) video_->Control(hc::video::Action::Stop); else audio_->Stop(); });
    Add("hc.audio.next", tr("다음 곡"), [this] { if (video_->UseVideo()) video_->StepLast(1); else audio_->Next(); });
    Add("hc.audio.prev", tr("이전 곡"), [this] { if (video_->UseVideo()) video_->StepLast(-1); else audio_->Previous(); });
    Add("hc.audio.seekForward", tr("5초 앞으로"), [this] { if (video_->UseVideo()) video_->Control(hc::video::Action::SeekBy, 5000); else audio_->SeekBy(5000); });
    Add("hc.audio.seekBack", tr("5초 뒤로"), [this] { if (video_->UseVideo()) video_->Control(hc::video::Action::SeekBy, -5000); else audio_->SeekBy(-5000); });
    Add("hc.audio.locate", tr("재생 중인 파일 위치 보기"), [this] { LocateAudio(); });
    createAudioUi(Window);
    ui().system_ = new hc::sys::SystemCommands(Window, this, [Owner = QPointer<CommandWindow>(Current())] { return Owner ? Owner->activePanel_.data() : nullptr; });
    ui().registryCommands_ = new hc::registry::RegistryCommands(Window, this, [Owner = QPointer<CommandWindow>(Current())] { return Owner ? Owner->activePanel_.data() : nullptr; });
    ui().environmentCommands_ = new hc::environment::EnvironmentCommands(Window, this, [Owner = QPointer<CommandWindow>(Current())] { return Owner ? Owner->activePanel_.data() : nullptr; });
    Add("hc.terminal.toggle", tr("파일 패널과 터미널 오가기"), [this] {
        if (auto* Main = qobject_cast<QMainUI*>(mainWidget().data())) Main->ToggleTerminal();
    });
    Add("hc.terminal.open", tr("이 폴더에서 새 터미널 열기"), [this] {
        if (auto* Main = qobject_cast<QMainUI*>(mainWidget().data())) Main->OpenTerminalHere();
    });
    Add("hc.connection.add", tr("연결 추가"), [this] {
        QMainOpts Options(mainWidget());
        Options.ShowSearchPage("connections");
        QTimer::singleShot(0, &Options, [&Options] {
            if (auto* Add = Options.findChild<QPushButton*>("remote.add")) Add->click();
        });
        Options.exec();
    });
    Add("hc.view.flat.toggle", tr("평면 보기"), [this] {
        if (!activePanel()) return;
        if (activePanel()->HasSystemToolView() && !activePanel()->HideSystemView()) return;
        activePanel()->ToggleFlatView();
    });
    if (auto* Flat = Action("hc.view.flat.toggle")) Flat->setCheckable(true);
    for (const auto& Command : GlobalBuiltInCMDs) {
        const auto Id = hc::ui::CommandId(Command.Name);
        if (ui().actions_.contains(Id)) continue;
        Add(Id, Command.Desc, [this, Id] {
            if ((Id.startsWith("hc.book.") || !commandIndex().isValid()) &&
                (executeBook(Id) || BookPanel::Blocked(bookTarget(),Id))) return;
            if (activePanel() && activePanel()->Git()->Execute(Id, commandIndex())) return;
            if (Id == "hc.navigate.systemEnvironment" || Id == "hc.navigate.systemProcesses" || Id == "hc.navigate.systemServices" || Id == "hc.navigate.systemRegistry") { Dispatch(Id, {}, "ui"); return; }
            if (ui().environmentCommands_ && hc::environment::EnvironmentCommands::Handles(Id)) { ui().environmentCommands_->Execute(Id); return; }
            if (hc::registry::RegistryCommands::Handles(Id)) { ui().registryCommands_->Execute(Id); return; }
            if (hc::sys::SystemCommands::Handles(Id)) { ui().system_->Execute(Id); return; }
            if (auto* Mode = solo()) {
                if (Id == "hc.panel.toggleSolo") { PressSoloKey(true); return; }
                if (Id == "hc.panel.showBoth") { video_->LeaveFullscreen(); Mode->ShowBoth(); return; }
                if (Id == "hc.panel.swapPosition") { static_cast<QMainUI*>(mainWidget().data())->SwapPanels(); return; }
                if (Id == "hc.viewer.fullscreen") { Mode->ToggleFullscreen(); return; }
                if (Id == "hc.panel.soloLeft" || Id == "hc.panel.soloRight") {
                    const auto* Set = panels();
                    if (auto* Panel = Set ? Set->At(Id == "hc.panel.soloRight" ? 1 : 0) : nullptr) Mode->ShowOnly(Panel);
                    return;
                }
            }
            if (ui().environmentCommands_ && Id == "hc.viewer.quick" && ui().environmentCommands_->Active()) { ui().environmentCommands_->ToggleDetail(); return; }
            if (ui().environmentCommands_ && Id == "hc.viewer.close" && ui().environmentCommands_->CloseDetail()) return;
            if (ui().registryCommands_ && Id == "hc.viewer.quick" && (ui().registryCommands_->DetailOpen() || ui().registryCommands_->ActiveView())) { ui().registryCommands_->ToggleDetail(); return; }
            if (ui().registryCommands_ && Id == "hc.viewer.close" && ui().registryCommands_->CloseDetail()) return;
            // 시스템 보기에서 Ctrl+Q는 반대 패널 상세 보기를 열고 닫는다.
            if (Id == "hc.viewer.quick" && (ui().system_->DetailOpen() || ui().system_->ActiveKind() >= 0)) { ui().system_->ToggleDetail(); return; }
            if (Id == "hc.viewer.close" && ui().system_->CloseDetail()) return;
            if (Id.startsWith("hc.navigate.gotoDrive") && activePanel() && !activePanel()->TagEditor() && activePanel()->HasSystemToolView() && !activePanel()->HideSystemView()) return;
            if (Id.startsWith("hc.clipboard.")) { Dispatch(Id, {}, "ui", commandIndex()); return; }
            if (Id.startsWith("hc.selection.") && Id != "hc.selection.invert") {
                auto* Panel = activePanel().data();
                auto* View = Panel ? qobject_cast<CGridView*>(Panel->GetFocusView(Panel->CurrentTabIndex())) : nullptr;
                if (auto* Selection = hc::ui::ItemSelectionController::For(View)) Selection->Execute(Id);
                return;
            }
            if (Id.startsWith("hc.navigate.gotoDrive")) { Dispatch(Id, {}, "ui"); return; }
            if (CTabManager::Handles(Id)) { if (auto* Manager = tabs()) Manager->Invoke(Id, commandIndex()); return; }
            if (CWorkspaceUi::Handles(Id)) { if (ui().workspaces_) ui().workspaces_->Invoke(Id); return; }
            // 패널 이동 · 나누기 · 이름 명령은 보고 있는 워크스페이스의 패널 명령이 실행한다.
            if (auto* Manager = Id.startsWith("hc.panel.") ? tabs() : nullptr)
                if (auto* Commands = Manager->Commands(); Commands && Commands->Query(Id).known_) { Commands->Execute(Id); return; }
            if (Id.startsWith("hc.tab.")) { Dispatch(Id, {}, "ui"); return; }
            if (Id == "hc.viewer.quick" || Id == "hc.viewer.open") { Dispatch(Id, {}, "ui"); return; }
            // These operations retain their list-local context and are
            // intentionally not installed as window-wide QAction shortcuts.
            TyStCommandMgr::GetInstance()->InvokeCommand(Id, commandIndex());
        });
    }
    if (auto* Settings = Action("hc.settings.show")) Settings->setText(tr("환경 설정"));
    if (auto* Solo = Action("hc.panel.toggleSolo")) Solo->setCheckable(true);
    for (auto It = ui().actions_.begin(); It != ui().actions_.end(); ++It) {
        It.value()->setProperty("hc.commandId", It.key());
        It.value()->setProperty("hc.baseLabel", It.value()->text().section('\t', 0, 0));
    }
    connect(TyStCommandMgr::GetInstance(), &CCommandMgr::ShortcutsChanged, Current(), onWindow([this] { RefreshShortcutLabels(); }));
    // SetMainUI emits ShortcutsChanged after construction, once every action
    // (including the navigation/search replacements below) is installed.
    Add("hc.navigate.back", tr("뒤로"), [this] { if (activePanel()) activePanel()->NavigateHistory(-1); });
    Add("hc.navigate.forward", tr("앞으로"), [this] { if (activePanel()) activePanel()->NavigateHistory(1); });
    auto* Toolbar = Window->findChild<QToolBar*>("hc.navigationToolbar"); Toolbar->clear();
    const QList<QPair<QString, fm::style::Glyph>> Tools{
        {"hc.navigate.back", fm::style::Glyph::Back}, {"hc.navigate.forward", fm::style::Glyph::Forward},
        {"hc.navigate.parent", fm::style::Glyph::ArrowUp}, {"hc.navigate.forceRefresh", fm::style::Glyph::Refresh}, {"hc.navigate.refresh", fm::style::Glyph::Refresh},
        {"hc.file.mkdir", fm::style::Glyph::NewFolder}, {"hc.file.new", fm::style::Glyph::NewFile},
        {"hc.file.copy", fm::style::Glyph::Copy}, {"hc.file.move", fm::style::Glyph::Move},
        {"hc.file.rename", fm::style::Glyph::Rename}, {"hc.file.delete", fm::style::Glyph::Trash},
        {"hc.file.batchRename", fm::style::Glyph::MultiRename}, {"hc.jobs.show", fm::style::Glyph::Clock}
    };
    const auto RefreshIcons = [this, Window, Tools] {
        const auto& Colors = fm::style::themeColorsFor(Window);
        for (const auto& [Id, Glyph] : Tools)
            if (auto* Command = Action(Id)) Command->setIcon(fm::style::glyphIcon(Glyph,
                Glyph == fm::style::Glyph::Trash ? Colors[fm::style::Token::Danger] : Colors[fm::style::Token::Fg], 16,
                Glyph == fm::style::Glyph::NewFolder ? Colors[fm::style::Token::Folder] : QColor{}));
    };
    RefreshIcons(); connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, Current(), onWindow(RefreshIcons));
    for (int Index = 0; Index < Tools.size(); ++Index) {
        if (Index == 4 || Index == 6 || Index == 10) Toolbar->addSeparator();
        Toolbar->addAction(Action(Tools[Index].first));
    }
    auto* Spacer = new QWidget(Toolbar); Spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred); Toolbar->addWidget(Spacer);
    auto* Find = new fm::ui::FindBox(Window); Find->setObjectName("hc.mainFind"); Find->setMinimumWidth(120); Find->setMaximumWidth(300);
    Find->setToolTip(tr("현재 패널 검색 · name:문자 ext:확장자. 탭마다 검색을 유지합니다."));
    ui().quickFind_ = new hc::ui::QuickFindController(Window, Find, [Owner = QPointer<CommandWindow>(Current())] { return Owner ? Owner->activePanel_.data() : nullptr; }, onWindow<const QString&>([this](const QString& Path) {
        if (!activePanel()) return;
        const QFileInfo File(Path);
        activePanel()->SetSearch({});
        activePanel()->ChangeCurrentPath(File.isDir() ? File.absoluteFilePath() : File.absolutePath(), {});
    }));
    ui().quickFind_->setParent(Current());
    for (auto* Panel : CPanelSet::All(Window)) BindPanel(Panel);
    if (auto* Main = qobject_cast<QMainUI*>(Window)) connect(Main, &QMainUI::sigActivePanelChanged, Current(), onWindow<CmpPanel*>([this](CmpPanel* Panel) { ui().activePanel_ = Panel; ui().quickFind_->Synchronize(); refreshActionState(); }));
    if (auto* Mode = solo()) {
        BindSolo(Mode);
        // 목록뿐 아니라 도구 화면, 경로 칸, 미리 보기 옆에서도 받는다. 키마다 하는 일이 달라 따로 건다.
        const auto Bind = [this, Window] {
            for (auto* Old : Window->findChildren<QShortcut*>("hc.soloShortcut", Qt::FindDirectChildrenOnly)) delete Old;
            for (const auto& Sequence : hc::ui::CommandKeys(TyStCommandMgr::GetInstance()->Retrieve(), "hc.panel.toggleSolo")) {
                auto* Key = new QShortcut(Sequence, Window); Key->setObjectName("hc.soloShortcut");
                Key->setContext(Qt::WindowShortcut); Key->setAutoRepeat(false);
                connect(Key, &QShortcut::activated, Current(), onWindow([this, Modified = Sequence[0].keyboardModifiers() != Qt::NoModifier] { PressSoloKey(Modified); }), Qt::QueuedConnection);
            }
        };
        Bind(); connect(TyStCommandMgr::GetInstance(), &CCommandMgr::ShortcutsChanged, Current(), onWindow(Bind));
    }
    // 탭 관리가 연 탭의 목록에도 이 창의 신호를 건다.
    if (auto* Manager = tabs()) connect(Manager, &CTabManager::tabsOpened, Current(), onWindow([this] { bindModels(); refreshActionState(); }));
    Add("hc.search.focus", tr("설정 범위에서 찾기"), [this] { if (ui().environmentCommands_ && ui().environmentCommands_->ActiveView()) ui().environmentCommands_->Execute("hc.systemEnvironment.findCommand"); else if (ui().registryCommands_ && ui().registryCommands_->ActiveView()) ui().registryCommands_->ActiveView()->OpenFind(); else ui().quickFind_->FocusStandard(); });
    Add("hc.search.everything", tr("파일 색인 서비스에서 찾기"), [this] { ui().quickFind_->FocusEverything(); });
    Add("hc.search.window", tr("파일 검색 창 열기 (HyperSearch)"), [this] {
        const auto Root = QCoreApplication::applicationDirPath();
        const auto Program = Root + "/HyperSearch.exe";
        const auto Args = hc::settings::SearchArguments(Root, hc::settings::Paths().directory_,
            activePanel() ? activePanel()->SearchScopePath() : QString{});
        if (QFileInfo::exists(Program) || QFileInfo::exists(Root + "/Libs/RootFiles/HyperSearch.exe")) {
            if (!hc::update::PrepareRootFiles(Program, mainWidget())) return;
            if (hc::ui::StartChildProcess(Program, Args, Root)) return;
        }
        hc::ui::MessageDialog::warning(mainWidget(), tr("파일 검색"), QFileInfo::exists(Program)
            ? tr("HyperSearch.exe를 실행할 수 없습니다.\n%1").arg(Program)
            : tr("실행 파일을 찾을 수 없습니다.\n%1").arg(Program));
    });
    Add("hc.search.openLocation", tr("검색 결과의 원본 위치 열기"), [this] { if (activePanel()) activePanel()->OpenSearchLocation(); });
    // 오디오 조작은 명령행·팝오버에 포커스가 있어도 동작한다.
    for (const auto* Id : {"hc.search.focus", "hc.search.everything", "hc.search.window", "hc.navigate.back", "hc.navigate.forward", "hc.commandLine.activate", "hc.app.activate",
                           "hc.viewer.fullscreen", "hc.panel.showBoth", "hc.panel.soloLeft", "hc.panel.soloRight", "hc.panel.swapPosition",
                           "hc.tab.menu", "hc.tab.list", "hc.tab.reopen",
                           "hc.workspace.switcher", "hc.workspace.go.1", "hc.workspace.go.2", "hc.workspace.go.3", "hc.workspace.go.4",
                           "hc.workspace.go.5", "hc.workspace.go.6", "hc.workspace.go.7", "hc.workspace.go.8", "hc.workspace.go.9",
                           "hc.workspace.previous", "hc.workspace.next", "hc.workspace.prev", "hc.workspace.new", "hc.workspace.rename",
                           "hc.workspace.delete", "hc.workspace.manage", "hc.workspace.detach", "hc.workspace.gather",
                           "hc.workspace.reopenClosed", "hc.workspace.newWindow",
                           "hc.audio.playPause", "hc.audio.stop", "hc.audio.next", "hc.audio.prev", "hc.audio.seekForward", "hc.audio.seekBack", "hc.audio.locate"}) {
        auto* Key = new QShortcut(Window); Key->setContext(Qt::WindowShortcut);
        const auto Update = [Key, Id] { Key->setKeys(hc::ui::CommandKeys(TyStCommandMgr::GetInstance()->Retrieve(), Id)); };
        Update(); connect(TyStCommandMgr::GetInstance(), &CCommandMgr::ShortcutsChanged, Key, Update);
        connect(Key, &QShortcut::activated, Current(), onWindow([this, Id] { ExecuteCommand(Id); }));
    }
    auto* FindButton = new QToolButton(Toolbar); FindButton->setText(tr("찾기")); Toolbar->addWidget(FindButton);
    connect(FindButton, &QToolButton::clicked, Current(), onWindow([this] { if (ui().environmentCommands_ && ui().environmentCommands_->ActiveView()) ui().environmentCommands_->Execute("hc.systemEnvironment.findCommand"); else if (ui().registryCommands_ && ui().registryCommands_->ActiveView()) ui().registryCommands_->ActiveView()->OpenFind(); else ui().quickFind_->FocusStandard(); }));
    RefreshFunctionBar();
    QHash<QString, QPointer<QMenu>> Sections;
    for (auto* Root : Window->findChild<QMenuBar*>("menubar")->actions()) {
        auto* Menu = Root->menu(); if (!Menu) continue;
        for (auto* Item : Menu->actions()) {
            if (Item->objectName() == "hc.menu.wfx.open") Sections.insert("plugins", Menu);
            if (Item->objectName() == "hc.menu.automation") Sections.insert("automation", Menu);
        }
    }
    if (const auto* Manager = tabs()) Sections.insert(Manager->Sections());
    const auto BuiltInMenu = hc::defaults::MenuBarDefaults();
    const auto MenuPath = hc::defaults::MenuBarFile(hc::settings::Paths().directory_);
    MigrateMenuItem(MenuPath,BuiltInMenu,"tag-menu-1","tag","hc.tag.");
    MigrateMenuItem(MenuPath,BuiltInMenu,"search-window-1","search-window","hc.search.window",{},"navigate");
    MigrateMenuItem(MenuPath,BuiltInMenu,"media-tools-1","convert","\"hc.media.convert\"");
    MigrateMenuItem(MenuPath,BuiltInMenu,"media-file-1","convertSelection","hc.media.convertSelection",{},"file");
    MigrateMenuItem(MenuPath, BuiltInMenu, "audio-1", "audio", "hc.audio.");
    hc::audio::MigrateAudioMenu(MenuPath, hc::settings::AppSettings());
    MigrateMenuItem(MenuPath, BuiltInMenu, "git-navigation-1", "git", "hc.git.", {}, "navigate");
    hc::solo::MigrateViewMenu(MenuPath, hc::settings::AppSettings());
    hc::tabs::MigrateTabMenu(MenuPath, BuiltInMenu, hc::settings::AppSettings());
    hc::workspace::MigrateMenu(MenuPath, BuiltInMenu, hc::settings::AppSettings());
    MigrateMenuItem(MenuPath, BuiltInMenu, "system-1", "system", "hc.system.");
    MigrateMenuItem(MenuPath, BuiltInMenu, "environment-1", "systemEnvironment", "hc.navigate.systemEnvironment", "system");
    ui().userMenu_ = new hc::ui::UserMenu(Window->findChild<QMenuBar*>("menubar"), MenuPath, BuiltInMenu, ui().actions_, Sections,
        [Window](const QString& Diagnostic) { Window->statusBar()->showMessage(Diagnostic); qWarning().noquote() << Diagnostic; },
        onWindow([this] { refreshActionState(); }));
    ui().userMenu_->Reload();
    refreshActionState();
    auto* StateTimer = new QTimer(Current()); StateTimer->setInterval(250);
    connect(StateTimer, &QTimer::timeout, Current(), onWindow([this] { refreshActionState(); syncHiddenProgress(); })); StateTimer->start();
    // 설정 단추 메뉴(시안 hc-x-settings-button): 명령 액션을 그대로 넣고 메뉴에서만 단색 그림(fm.menuIcon)을 쓴다.
    auto* RecoveryMenu = new fm::ui::Menu(Window); RecoveryMenu->setObjectName("hc.menuRecovery.menu");
    for (const auto* Id : {"hc.settings.show", "hc.menu.edit", "hc.menu.reload"}) {
        auto* Command = Action(Id); RecoveryMenu->addAction(Command); hc::ui::SetMenuIcon(Command, hc::ui::MenuIconKey(Id));
    }
    auto* MenuBar = Window->findChild<QMenuBar*>("menubar");
    auto* HeaderActions = new QWidget(MenuBar); HeaderActions->setObjectName("hc.headerActions");
    auto* HeaderLayout = new QHBoxLayout(HeaderActions);
    HeaderLayout->setContentsMargins(0, 0, 0, 0); HeaderLayout->setSpacing(4);
    // Let the surrounding row recalculate both dimensions after font/counter changes.
    HeaderActions->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
    // Search must remain visible and focusable when the optional toolbar is hidden,
    // including the default first-run configuration.
    // 찾기 칸은 화면 기준 12.5px, 옆 단추는 15px다. 더 큰 쪽의 높이에 세 컨트롤을 맞춘다.
    Find->setSizePolicy(Find->sizePolicy().horizontalPolicy(), QSizePolicy::Minimum);
    // 순서: 입력 상태 · 검색 · 워크스페이스 · 작업 관리자 · 설정.
    if (auto* Main = qobject_cast<QMainUI*>(Window)) {
        ui().workspaces_ = new CWorkspaceUi(Main, this);
        HeaderLayout->addWidget(ui().workspaces_->InputState(), 0, Qt::AlignVCenter);
    }
    HeaderLayout->addWidget(Find);
    if (ui().workspaces_) HeaderLayout->addWidget(ui().workspaces_->Button());
    auto* AdminIndicator = new QLabel(tr("관리자 권한으로 실행 중"), HeaderActions);
    AdminIndicator->setObjectName("hc.adminIndicator");
    AdminIndicator->setToolTip(tr("HyperCommander 본체가 관리자 권한으로 실행 중입니다."));
    AdminIndicator->setAccessibleName(AdminIndicator->text());
    // 자리가 모자라면 창이 짧은 글로 바꾼다.
    AdminIndicator->setProperty("hc.short", tr("관리자"));
    HeaderLayout->addWidget(AdminIndicator, 0, Qt::AlignVCenter);
    AdminIndicator->setVisible(hc::permissions::Elevated());
    if (auto* Indicator = Window->findChild<QPushButton*>("hc.jobs.indicator")) {
        Window->statusBar()->removeWidget(Indicator);
        Indicator->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Minimum);
        HeaderLayout->addWidget(Indicator);
        Indicator->show();
    }
    auto* SettingsButton = new QToolButton(HeaderActions); SettingsButton->setObjectName("hc.menuRecovery");
    SettingsButton->setText(tr("설정")); SettingsButton->setToolTip(tr("환경 설정 · 메뉴 파일 복구"));
    SettingsButton->setMenu(RecoveryMenu); SettingsButton->setPopupMode(QToolButton::InstantPopup);
    SettingsButton->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Minimum);
    HeaderLayout->addWidget(SettingsButton);
    MenuBar->setCornerWidget(HeaderActions, Qt::TopRightCorner);
    HeaderActions->show();
    SettingsButton->show();
    // Recovery remains available when a user removes the Settings menu. This
    // binding follows the configurable key and is active only on the main frame.
    // File operation bindings remain in the list's existing key event handler.
    auto* Recovery = new QShortcut(Window); Recovery->setContext(Qt::WindowShortcut);
    const auto UpdateRecovery = [Recovery] {
        const auto Keys = hc::ui::CommandKeys(TyStCommandMgr::GetInstance()->Retrieve(), "hc.settings.show"); Recovery->setKeys(Keys);
    };
    UpdateRecovery(); connect(TyStCommandMgr::GetInstance(), &CCommandMgr::ShortcutsChanged, Recovery, UpdateRecovery);
    connect(Recovery, &QShortcut::activated, Current(), onWindow([this] { ExecuteCommand("hc.settings.show"); }));
}

void CommandUiBridge::PromptMedia(const QModelIndex &Index)
{
    const auto Context = captureFiles(Index, false);
    const auto Extensions = hc::media::InputExtensions();
    const auto Add = [Extensions](QStringList &Paths, const EntrySnapshot &Entry) {
        const auto &At = Entry.locator_;
        if (!Entry.directory_ && (At.kind_ == LocatorKind::Local || At.kind_ == LocatorKind::Smb) && At.nesting_.empty()
            && Extensions.contains(QFileInfo(QString::fromStdString(Entry.name_)).suffix().toLower()))
            Paths << QString::fromStdString(At.root_);
    };
    if (const auto Manifest = Context.selectionManifest_)
    {
        using PathsResult = Result<QStringList>;
        auto *Watch = new QFutureWatcher<PathsResult>(this);
        connect(Watch, &QFutureWatcher<PathsResult>::finished, this, [this, Watch, Context, Origin = CaptureOrigin()] {
            CommandScope Frame(*this, Origin);
            const auto Loaded = Watch->result();
            Watch->deleteLater();
            if (!Origin.window_ || !Origin.window_->Main()) return;
            if (Loaded.HasValue())
                showMediaDialog(Context, Loaded.Value());
            else
                hc::ui::MessageDialog::warning(mainWidget(), tr("포맷 변환기"), hc::ui::ErrorText(Loaded.Failure()));
        });
        Watch->setFuture(QtConcurrent::run([Manifest, Add]() -> PathsResult {
            QStringList Paths;
            for (uint64_t Offset = 0; Offset < Manifest->Count();)
            {
                const auto Page = Manifest->Read(Offset, 256);
                if (!Page.HasValue())
                    return Page.Failure();
                if (Page.Value().entries_.empty())
                    return Error{ErrorCategory::StaleRevision, "selection-changed"};
                for (const auto &Entry : Page.Value().entries_)
                    Add(Paths, Entry);
                Offset += Page.Value().entries_.size();
            }
            return Paths;
        }));
        return;
    }
    QStringList Paths;
    if (auto *Model = findModel(Context.tabId_))
        for (const auto &At : SelectedEntries(Model, Context))
        {
            const auto Entry = At.isValid() ? Model->GetFileInfo(At) : nsHC::TySpFileSource{};
            if (Entry && Entry->storageEntry_)
                Add(Paths, *Entry->storageEntry_);
            else if (Entry && (Context.location_.kind_ == LocatorKind::Local || Context.location_.kind_ == LocatorKind::Smb)
                && !(Entry->Attributes_ & FILE_ATTRIBUTE_DIRECTORY) && Extensions.contains(QFileInfo(Entry->Name_).suffix().toLower()))
                Paths << Model->GetFileFullPath(At);
        }
    showMediaDialog(Context, Paths);
}

void CommandUiBridge::showMediaDialog(const CommandContext &Context, const QStringList &Paths, std::shared_ptr<void> Lease)
{
    auto *Dialog = new hc::media::MediaDialog(Paths, mainWidget());
    Dialog->setAttribute(Qt::WA_DeleteOnClose);
    Dialog->onStart_ = [this, Dialog, Context, Lease] {
        auto* Owner = For(Dialog);
        if (!Owner) return;
        CommandScope Scope(*this, {Owner});
        if (Dialog->property("hc.submitted").toBool())
            return;
        auto Batch = std::make_shared<hc::media::Batch>();
        Batch->outputs_ = Dialog->TakeOutputs();
        std::vector<Locator> Affected;
        for (const auto &P : Batch->outputs_)
        {
            auto At = Context.location_;
            At.root_ = QFileInfo(P.destination_).absolutePath().toStdString();
            At.kind_ = At.root_.starts_with("//") ? LocatorKind::Smb : LocatorKind::Local;
            At.nesting_.clear();
            if (std::find(Affected.begin(), Affected.end(), At) == Affected.end())
                Affected.push_back(std::move(At));
        }
        auto Job = hc::media::PrepareJob(Batch);
        Job.request_.deferred_ = Dialog->Deferred();
        auto Submitted = fileJobs_->Submit(
            std::move(Job), tr("포맷 변환"),
            [Batch, Lease](const hc::operations::JobResult &, OperationContext Operation) {
                auto Retry = hc::media::PrepareJob(Batch);
                Retry.request_.operation_ = std::move(Operation);
                return hc::storage::Result<hc::operations::PreparedJob>(std::move(Retry));
            },
            [Guard = QPointer<CommandUiBridge>(this), Affected](const std::string &Id) {
                if (Guard)
                    Guard->affectedLocations_[Id] = Affected;
            },
            false, false);
        if (!Submitted.HasValue())
        {
            hc::ui::MessageDialog::warning(Dialog, tr("포맷 변환"), hc::ui::ErrorText(Submitted.Failure()));
            return;
        }
        Dialog->setProperty("hc.submitted", true);
        const auto Id = Submitted.Value().id_;
        affectedLocations_[Id] = Affected;
        rememberJobSelection(Id, Context);
        if (Dialog->Deferred())
            Dialog->accept();
        else
            fileJobs_->PresentConversion(Dialog, Id);
    };
    Dialog->show();
}

void CommandUiBridge::PromptArchive(bool Extract, const QModelIndex& Index) {
    if (!Current()) return;
    CommandScope Frame(*this, CommandOrigin{Current()});
    const auto Scope = qScopeGuard([Owner = QPointer<CommandWindow>(Current()), Saved = ui().commandIndex_] {
        if (Owner) Owner->commandIndex_ = Saved;
    });
    ui().commandIndex_ = Index;
    if (Extract) extractArchive(); else openArchive();
}
static auto ArchiveReaders(const Locator& Target)
{
    // Snapshot configured priority and review approvals before entering the
    // worker. A settings edit cannot redirect an already submitted job.
    struct Choice { QString path_; QStringList extensions_; std::shared_ptr<hc::plugins::IArchiveBackend> backend_; QJsonValue applicationRule_; bool sevenZip_; };
    std::vector<Choice> Choices;
    for (const auto& Spec : TyStPlugInMgr::GetInstance()->RetrieveWCX()) {
        auto Plugin = Spec.FileFullPath; Plugin.replace("%COMMANDER_PATH%", QCoreApplication::applicationDirPath(), Qt::CaseInsensitive);
        if (QDir::isRelativePath(Plugin)) Plugin = QDir(QCoreApplication::applicationDirPath()).absoluteFilePath(Plugin);
        if ((Spec.hostEnabled_ && Plugin.endsWith(".wcx", Qt::CaseInsensitive)) || (!Spec.hostEnabled_ && !Plugin.endsWith("64", Qt::CaseInsensitive) && QFileInfo::exists(Plugin+"64"))) Plugin += "64";
        std::shared_ptr<hc::plugins::IArchiveBackend> Backend;
        if (Spec.hostEnabled_) {
            hc::plugins::ApprovedWcxOptions Options; Options.executable_ = QCoreApplication::applicationDirPath()+"/hc-plugin-host-x64.exe";
            Options.binaryPath_ = Plugin; Options.manifestPath_ = Spec.hostManifest_; Options.approval_ = Spec.hostApproval_; Options.passwordPrompt_ = hc::plugins::AskArchivePassword;
            Backend = hc::plugins::MakeApprovedWcxBackend(std::move(Options));
        } else Backend = hc::plugins::MakeInProcessWcxBackend(Plugin.toStdString());
        Choices.push_back({Plugin, Spec.Exts, std::move(Backend), Spec.applicationRule_, Spec.hostEnabled_ && Spec.hostApproval_.reviewed_.format_ == hc::plugins::PluginFormat::SevenZip});
    }
    return [Choices = std::move(Choices), Temporary = Target.kind_==LocatorKind::Local ? Target.root_ : std::string{}](const EntrySnapshot& Entry) {
        std::vector<std::shared_ptr<IStorageProvider>> Readers; const auto Extension = QFileInfo(QString::fromStdString(Entry.name_)).suffix();
        for (const auto& Choice : Choices) {
            const auto Name = QString::fromStdString(Entry.name_);
            bool Supported = Choice.extensions_.contains(Extension, Qt::CaseInsensitive);
            for (const auto& Ext : Choice.extensions_) if (Name.endsWith('.' + Ext, Qt::CaseInsensitive)) Supported = true;
            if (!Supported && Choice.sevenZip_) Supported = hc::plugins::IsArchiveVolumeName(Name);
            if (!Supported) continue;
            const auto Rule = hc::plugins::PluginApplicationRule::Parse(Choice.applicationRule_);
            if (!Rule.HasValue() || !Rule.Value().NameOnly()) continue;
            const auto Match = Rule.Value().Matches(QString::fromStdString(Entry.name_));
            if (!Match.HasValue() || !Match.Value()) continue;
            if (Choice.sevenZip_ && !hc::plugins::BuiltinArchiveAllowed(Rule.Value(), Name)) continue;
            Readers.push_back(MakeWcxReadProvider(Choice.path_.toStdString(), {LocatorKind::Archive, Entry.locator_.root_, {{"wcx", "/"}}}, Temporary, Choice.backend_, {}, true));
        }
        return Readers;
    };
}

void CommandUiBridge::extractArchive() {
    const auto Context = captureFiles(commandIndex(), false); auto* Model = findModel(Context.tabId_);
    if (!Model || !Model->GetRoot() || !Model->ProviderEnabled() || !Model->CanUseSnapshot()) return;
    const bool Inside = !Model->IsSearchResults() && Context.location_.kind_ == LocatorKind::Archive;
    const bool OnPeer = hc::remote::panel::IsPeer(Context.location_);
    const bool OnServer = !OnPeer && hc::remote::panel::IsRemote(Context.location_);
    if (!Model->IsSearchResults() && !Inside && !OnPeer && !OnServer && Context.location_.kind_ != LocatorKind::Local && Context.location_.kind_ != LocatorKind::Smb) {
        hc::ui::MessageDialog::information(mainWidget(), tr("파일 압축 해제"), tr("로컬·SMB·SFTP 서버의 압축 파일 또는 열린 압축 파일 안의 항목을 선택하세요.")); return;
    }
    std::vector<hc::operations::OperationSource> Sources; QStringList Names; auto Reader = Model->SnapshotProvider();
    if (!Context.selectionManifest_) for (const auto& At : SelectedEntries(Model, Context)) {
        const auto Item = At.isValid() ? Model->GetFileInfo(At) : nsHC::TySpFileSource{};
        if (Item && Item->storageEntry_) {
            if (!Inside && Item->storageEntry_->directory_) { hc::ui::MessageDialog::information(mainWidget(), tr("파일 압축 해제"), tr("압축 파일만 선택하세요.")); return; }
            if (!Inside && TyStPlugInMgr::GetInstance()->RetrieveWCXByExts(QFileInfo(Item->Name_).suffix(), Item->Name_).isEmpty()) {
                hc::ui::MessageDialog::information(mainWidget(), tr("파일 압축 해제"), tr("지원하는 압축 파일이 아닙니다: %1").arg(Item->Name_)); return;
            }
            Sources.push_back({*Item->storageEntry_, Model->ProviderFor(*Item->storageEntry_), {}}); Names.append(Item->Name_);
        }
    }
    if (Context.selectionManifest_) Names.append(tr("전체 선택 %1개").arg(Context.selectionManifest_->Count()));
    if (Sources.empty() && !Context.selectionManifest_) { hc::ui::MessageDialog::information(mainWidget(), tr("파일 압축 해제"), tr("압축 파일이나 내부 항목을 먼저 선택하세요.")); return; }
    auto Destination = QString::fromStdString(Context.location_.root_); if (Inside) Destination = QFileInfo(Destination).absolutePath();
    if (Model->IsSearchResults() && !Sources.empty()) Destination = QFileInfo(QString::fromStdString(Sources.front().entry_.locator_.root_)).absolutePath();
    namespace R = hc::remote::panel;
    const auto Connections = hc::settings::AppSettings().CommittedObject()["connections"].toObject();
    auto Initial = OnPeer || OnServer ? R::Outside(Context.location_) : Context.location_;
    const auto Computer = OnPeer ? R::PcLabel(R::Id(Context.location_)) : OnServer ? R::Profile(Connections, R::Id(Context.location_))["name"].toString() : QString();
    if (OnPeer || OnServer) Destination = R::Label(Initial, Connections, true);
    const auto RelativeBase = OnPeer ? R::FolderOnPc(Context.location_) : OnServer ? Destination.mid(Computer.size() + 1) : Destination;
    if (const auto* Target = targetFolder(Model)) {
        const auto Location = Target->WorkspaceLocation();
        if (Location.kind_ == LocatorKind::Local || Location.kind_ == LocatorKind::Smb ||
            (Location.kind_ == LocatorKind::Plugin && R::IsPeer(Location) && !R::Path(Location).section('/', 3, 3).isEmpty())) {
            Initial = Location;
            Destination = R::HistoryText(Location);
        }
        else if (Location.kind_ == LocatorKind::Plugin && R::IsRemote(Location) && !R::IsPeer(Location) && R::Sessions::Shared().Status(R::Id(Location)) == R::State::Ready) {
            Initial = Location;
            Destination = R::Label(Location, Connections, true);
        }
    }
    const bool BrowseRoot = Inside && !Context.selectionManifest_ && Sources.size() == 1 && Sources.front().entry_.hints_.contains("virtualArchiveRoot");
    hc::ui::ArchiveExtractDialog Dialog(Names, Destination, Inside && !BrowseRoot, mainWidget(), RelativeBase,
        Computer, R::DestinationResolver(Context.location_, Initial, true));
    if (Dialog.exec() != QDialog::Accepted) return;
    const auto Chosen = Dialog.Target();
    const auto Path = Chosen.path_;
    if (Path.isEmpty() || !Chosen.error_.isEmpty()) return;
    Locator Target{Path.startsWith("//") ? LocatorKind::Smb : LocatorKind::Local, Path.toStdString()};
    if (!Chosen.id_.isEmpty()) {
        const auto At = R::Chosen(Chosen);
        if (!At) return;
        Target = *At;
    }
    if (Chosen.same_) {
        std::vector<EntrySnapshot> Entries;
        for (auto& Source : Sources) Entries.push_back(std::move(Source.entry_));
        if (BrowseRoot) {
            auto& At = Entries.front().locator_; At.nesting_.clear(); At.kind_ = LocatorKind::Plugin;
            Entries.front().hints_.erase("peerExpected");
        }
        auto Work = R::ExtractWork(Context.location_, std::move(Entries), Context.selectionManifest_,
            {Target, Dialog.Conflict(), Dialog.IncludePattern(), Dialog.SeparateFolders(), Dialog.PreservePaths()});
        Work.foreground_ = !Dialog.Background();
        submitOnPeer(std::move(Work), Context, tr("파일 압축 해제"), {Target, hc::remote::Parent(Target).value_or(Target)});
        return;
    }
    auto& Sessions = R::Sessions::Shared();
    if (R::IsPeer(Target)) Sessions.Ensure(hc::settings::Paths().directory_);
    auto Route = Sessions.Route(Target, Connections);
    if (!Route.HasValue()) { hc::ui::MessageDialog::warning(mainWidget(), tr("파일 압축 해제"), hc::ui::ErrorText(Route.Failure())); return; }
    // 서버의 압축 파일을 연 탭은 받아 둔 사본을 읽는다. 고른 항목의 위치도 그 사본 안이다.
    const auto SourceRoot = Inside && OnServer ? Model->GetRoot()->ReadLocation(Model->GetCurrentPathWithRoot()) : Context.location_;
    auto Writer = Route.Value().writer_;
    const auto Conflict = Dialog.Conflict() == "replace" ? hc::operations::ConflictPolicy::Replace : Dialog.Conflict() == "skip" ? hc::operations::ConflictPolicy::Skip : hc::operations::ConflictPolicy::Ask;
    OperationContext Operation; Operation.passwordPrompt_ = hc::plugins::AskArchivePassword;
    if (OnPeer || OnServer || R::IsRemote(Target) || hc::storage::native::ServerLocation(Target)) Operation.fileCopyWorkers_ = 0; // several files at once to a server
    Result<hc::operations::PreparedJob> Prepared = Error{ErrorCategory::Internal, "extract-prepare"};
    if (Inside && !BrowseRoot && !OnPeer) {
        hc::operations::FileOperationRequest Copy; Copy.sources_ = std::move(Sources); Copy.selection_ = Context.selectionManifest_; Copy.selectionRoot_ = SourceRoot;
        Copy.preservePaths_ = Dialog.PreservePaths(); Copy.includePattern_ = Dialog.IncludePattern().toStdString();
        Copy.destination_ = Target; Copy.destinationWriter_ = Writer; Copy.conflict_ = Conflict; Copy.createParents_ = true; Copy.elevation_ = fileJobs_->ElevationService();
        Prepared = hc::operations::PrepareFileOperation(std::move(Copy), Operation);
        if (Prepared.HasValue()) Prepared.Value().task_ = std::make_unique<hc::operations::ProviderInteractionTask>(std::move(Prepared.Value().task_));
    } else {
        hc::operations::ExtractRequest Request; Request.archives_ = std::move(Sources); Request.selection_ = Context.selectionManifest_; Request.sourceRoot_ = SourceRoot;
        Request.destination_ = Target; Request.writer_ = Writer; Request.conflict_ = Conflict; Request.separateFolders_ = Dialog.SeparateFolders(); Request.preservePaths_ = Dialog.PreservePaths(); Request.includePattern_ = Dialog.IncludePattern().toStdString(); Request.elevation_ = fileJobs_->ElevationService();
        if (BrowseRoot && !OnPeer)
            Request.readers_ = [Reader = Request.archives_.front().reader_](const EntrySnapshot&) { return std::vector<std::shared_ptr<IStorageProvider>>{Reader}; };
        else Request.readers_ = ArchiveReaders(Target);
        Prepared = hc::operations::PrepareExtract(std::move(Request), Operation);
    }
    if (!Prepared.HasValue()) { hc::ui::MessageDialog::warning(mainWidget(), tr("파일 압축 해제"), hc::ui::ErrorText(Prepared.Failure())); return; }
    Prepared.Value().request_.metadata_.source_ = Context.location_.root_; Prepared.Value().request_.metadata_.destination_ = Target.root_;
    Prepared.Value().request_.metadata_.kind_ = hc::operations::JobKind::Extract;
    auto Submitted = fileJobs_->Submit(std::move(Prepared.Value()), tr("파일 압축 해제"), {}, {}, Dialog.Background());
    if (!Submitted.HasValue()) { hc::ui::MessageDialog::warning(mainWidget(), tr("파일 압축 해제"), hc::ui::ErrorText(Submitted.Failure())); return; }
    std::vector<Locator> Affected{Target};
    if (R::IsRemote(Target)) {
        // 바뀐 것을 알려 주지 않는 위치다. 새로 만든 폴더가 보이도록 위쪽 폴더를 보는 탭도 모두 다시 읽는다.
        for (auto Up = hc::remote::Parent(Target); Up && Up->root_ != Affected.back().root_; Up = hc::remote::Parent(*Up)) Affected.push_back(*Up);
    } else {
        Affected.push_back(Target);
        Affected.back().root_ = QFileInfo(Path).absolutePath().toStdString();
    }
    affectedLocations_[Submitted.Value().id_] = std::move(Affected);
    rememberJobSelection(Submitted.Value().id_, Context);
}

void CommandUiBridge::openArchive(std::string InitialFormat)
{
    const auto Context = captureFiles(commandIndex(), false);
    QPointer<CFSModel> Model = findModel(Context.tabId_);
    if (!Model || !Model->ProviderEnabled() || !Model->CanUseSnapshot()) return;
    std::vector<hc::operations::OperationSource> Sources;
    if (!Context.selectionManifest_) for (const auto& At : SelectedEntries(Model, Context)) {
        const auto Item = At.isValid() ? Model->GetFileInfo(At) : nsHC::TySpFileSource{};
        if (Item && Item->storageEntry_)
            Sources.push_back({*Item->storageEntry_, Model->ProviderFor(*Item->storageEntry_), {}});
    }
    const auto Count = Context.selectionManifest_ ? Context.selectionManifest_->Count() : Sources.size();
    if (!Count) { hc::ui::MessageDialog::information(mainWidget(), tr("파일 압축"), tr("압축할 파일이나 폴더를 먼저 선택하십시오.")); return; }
    auto Directory = QString::fromStdString(Context.location_.root_);
    const auto Computer = hc::remote::panel::IsPeer(Context.location_) ? hc::remote::panel::PcLabel(hc::remote::panel::Id(Context.location_)) : QString{};
    if (!Computer.isEmpty()) Directory = hc::remote::panel::FolderOnPc(Context.location_);
    else if (Context.location_.kind_ == LocatorKind::Archive) Directory = QFileInfo(Directory).absolutePath();
    else if (Context.location_.kind_ != LocatorKind::Local && Context.location_.kind_ != LocatorKind::Smb) Directory = QDir::homePath();
    auto SourceLocation = Context.location_;
    if (Model->IsSearchResults() && !Sources.empty()) {
        SourceLocation = Sources.front().entry_.locator_;
        Directory = QFileInfo(QString::fromStdString(SourceLocation.root_)).absolutePath(); SourceLocation.root_ = Directory.toStdString();
    }
    std::vector<EntrySnapshot> Preview;
    for(const auto& Source:Sources){if(Preview.size()==128)break;Preview.push_back(Source.entry_);}
    if(Context.selectionManifest_){auto Page=Context.selectionManifest_->Read(0,std::min<uint64_t>(Count,128),{});if(Page.HasValue())Preview=std::move(Page.Value().entries_);}
    hc::archive::CreationDialog Dialog(hc::settings::AppSettings(), SourceLocation, Directory, Count, mainWidget(), InitialFormat, std::move(Preview), Computer,
        hc::remote::panel::DestinationResolver(SourceLocation, SourceLocation), hc::git::IsGit(SourceLocation) || !hc::remote::panel::ReadOnlyReason(SourceLocation).isEmpty());
    if (Dialog.exec() != QDialog::Accepted) return;
    if (!Model) return;
    hc::archive::CreateJobRequest Request; Request.value_ = Dialog.Request(); Request.creator_ = Dialog.Creator();
    hc::operations::FileOperationRequest Input;
    Input.sources_ = std::move(Sources);
    Input.selection_ = Context.selectionManifest_;
    Input.selectionRoot_ = SourceLocation;
    const auto Ready = GitPanel::ConfigureCopy(PanelOf(Model), Input);
    if (!Ready.HasValue()) { statusMessage(hc::ui::ErrorText(Ready.Failure())); return; }
    if (!Ready.Value() || !Model) return;
    Request.sources_ = std::move(Input.sources_);
    Request.selection_ = std::move(Input.selection_);
    for (const auto& Source : Request.sources_) Request.value_.sources_.push_back(Source.entry_);
    const auto Saved = Dialog.SavePreferences();
    if (!Saved.HasValue()) hc::ui::MessageDialog::warning(mainWidget(), tr("압축 설정 저장"), hc::ui::ErrorText(Saved.Failure()));
    OperationContext Operation; Operation.passwordPrompt_ = hc::plugins::AskArchivePassword;
    auto Secret = Dialog.TakePassword();
    const bool Protected = Secret.has_value();
    namespace R = hc::remote::panel;
    const auto Chosen = Dialog.Target();
    if (!Chosen.error_.isEmpty() || Chosen.path_.isEmpty()) return;
    if (Chosen.same_) {
        auto Work = hc::remote::panel::ArchiveWork(Context.location_, Request.value_, Request.selection_, std::move(Secret));
        if (!Work) { hc::ui::MessageDialog::information(mainWidget(), tr("파일 압축"), tr("%1의 폴더를 D:\\폴더처럼 입력하세요.").arg(Computer)); return; }
        Work->foreground_ = !Dialog.Background();
        auto Folder = *Work->destination_;
        if (!Request.value_.composition_.separateArchives_) Folder = hc::remote::Parent(Folder).value_or(Folder);
        submitOnPeer(std::move(*Work), Context, tr("파일 압축"), {Folder});
        return;
    }
    if (!Chosen.id_.isEmpty()) {
        const auto Target = R::OnPc(Chosen.id_, QString::fromStdString(Request.value_.output_.root_));
        if (!Target) return;
        auto& Sessions = R::Sessions::Shared();
        Sessions.Ensure(hc::settings::Paths().directory_);
        auto Route = Sessions.Route(*Target, {});
        if (!Route.HasValue()) { hc::ui::MessageDialog::warning(mainWidget(), tr("파일 압축"), hc::ui::ErrorText(Route.Failure())); return; }
        Request.value_.output_ = *Target;
        Request.outputWriter_ = Route.Value().writer_;
    }
    if (!Computer.isEmpty() && Request.value_.deleteSources_) Request.removalWriter_ = Model->GetRoot()->WriteProvider();
    auto Prepared = hc::archive::PrepareCreation(Request, Operation, std::move(Secret));
    if (!Prepared.HasValue()) { hc::ui::MessageDialog::warning(mainWidget(), tr("파일 압축"), hc::ui::ErrorText(Prepared.Failure())); return; }
    auto Affected = Request.value_.output_;
    const auto Path = R::IsPeer(Affected) ? R::PcFolder(Affected) : QString::fromStdString(Affected.root_);
    if (!Request.value_.composition_.separateArchives_) {
        if (R::IsPeer(Affected)) Affected = hc::remote::Parent(Affected).value_or(Affected);
        else Affected.root_ = QFileInfo(Path).absolutePath().toStdString();
    }
    std::vector<Locator> AffectedLocations{Affected};
    if (Request.value_.deleteSources_) {
        if (Request.selection_) AffectedLocations.push_back(Request.value_.sourceRoot_);
        for (const auto& Source : Request.sources_) {
            auto Parent = Source.entry_.locator_;
            if (R::IsPeer(Parent)) Parent = hc::remote::Parent(Parent).value_or(Parent);
            else Parent.root_ = QFileInfo(QString::fromStdString(Parent.root_)).absolutePath().toStdString();
            if (std::ranges::find(AffectedLocations, Parent) == AffectedLocations.end())
                AffectedLocations.push_back(std::move(Parent));
        }
    }
    const auto Label = Request.value_.composition_.separateArchives_ ? tr("압축 파일 개별 생성") : tr("압축 파일 생성 · %1").arg(QFileInfo(Path).fileName());
    auto Submitted = fileJobs_->Submit(std::move(Prepared.Value()), Label,
        [Request, Protected](const hc::operations::JobResult& Result, OperationContext RetryContext) mutable -> hc::storage::Result<hc::operations::PreparedJob> {
            Request = hc::archive::RetryCreation(std::move(Request), Result);
            std::optional<Password> NewSecret;
            if (Protected) {
                auto Answer = hc::archive::CreationDialog::ConfirmPassword(QApplication::activeWindow(), Request.value_.format_);
                if (!Answer.HasValue()) return Answer.Failure();
                NewSecret.emplace(std::move(Answer.Value()));
            }
            return hc::archive::PrepareCreation(Request, std::move(RetryContext), std::move(NewSecret));
        }, [Guard = QPointer<CommandUiBridge>(this), AffectedLocations](const std::string& Id) { if (Guard) Guard->affectedLocations_[Id] = AffectedLocations; },
        Dialog.Background());
    if (!Submitted.HasValue()) { hc::ui::MessageDialog::warning(mainWidget(), tr("파일 압축"), hc::ui::ErrorText(Submitted.Failure())); return; }
    affectedLocations_[Submitted.Value().id_] = std::move(AffectedLocations);
    rememberJobSelection(Submitted.Value().id_, Context);
}

void CommandUiBridge::openIso(bool Inspect)
{
    if (!Inspect) { openArchive("iso"); return; }
    const auto Context = captureFiles({}, false);
    auto* Model = findModel(Context.tabId_);
    if (!Model || !Model->ProviderEnabled() || !Model->CanUseSnapshot()) return;
    auto Reader = Model->SnapshotProvider();
    std::vector<hc::operations::OperationSource> Sources;
    for (const auto& At : SelectedEntries(Model, Context)) {
        const auto Item = At.isValid() ? Model->GetFileInfo(At) : nsHC::TySpFileSource{};
        if (Item && Item->storageEntry_)
            Sources.push_back({*Item->storageEntry_, Model->ProviderFor(*Item->storageEntry_), {}});
    }
    const auto CurrentDirectory = Context.location_.kind_ == LocatorKind::Archive ? QFileInfo(QString::fromStdString(Context.location_.root_)).absolutePath() : QString::fromStdString(Context.location_.root_);
    if (Inspect) {
        QString Path;
        if (Sources.size() == 1 && !Sources[0].entry_.directory_ && (Sources[0].entry_.locator_.kind_ == LocatorKind::Local || Sources[0].entry_.locator_.kind_ == LocatorKind::Smb)) Path = QString::fromStdString(Sources[0].entry_.locator_.root_);
        if (Path.isEmpty()) Path = QFileDialog::getOpenFileName(mainWidget(), tr("ISO 구조 확인"), CurrentDirectory, tr("ISO 이미지 (*.iso)"));
        if (Path.isEmpty()) return;
        auto* Dialog = new QDialog(mainWidget()); Dialog->setAttribute(Qt::WA_DeleteOnClose); Dialog->setObjectName("hc.iso.inspect"); Dialog->setWindowTitle(tr("ISO 구조 확인")); Dialog->resize(780, 520);
        auto* Layout = new QVBoxLayout(Dialog);
        auto* FileLabel = new QLabel(QDir::toNativeSeparators(Path), Dialog); FileLabel->setTextFormat(Qt::PlainText); FileLabel->setWordWrap(true); Layout->addWidget(FileLabel);
        auto* Status = new QLabel(tr("구조를 확인하고 있습니다…"), Dialog); Status->setTextFormat(Qt::PlainText); Status->setWordWrap(true); Status->setObjectName("hc.iso.inspect.status"); Layout->addWidget(Status);
        auto* Table = new QTableWidget(0, 3, Dialog); Table->setObjectName("hc.iso.inspect.entries"); Table->setHorizontalHeaderLabels({tr("경로"), tr("종류"), tr("크기")}); Table->setEditTriggers(QAbstractItemView::NoEditTriggers); Table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch); Layout->addWidget(Table, 1);
        auto* Note = new QLabel(tr("ISO에는 파일 내용의 기준 체크섬이 없습니다. 전체 읽기 검사는 읽기 오류를 확인하며, 원본과의 일치 여부를 판정하지 않습니다."), Dialog); Note->setWordWrap(true); Layout->addWidget(Note);
        auto* Buttons = new QDialogButtonBox(QDialogButtonBox::Close, Dialog); Buttons->button(QDialogButtonBox::Close)->setText(tr("닫기")); auto* ReadAll = Buttons->addButton(tr("전체 파일 읽기 검사"), QDialogButtonBox::ActionRole); ReadAll->setObjectName("hc.iso.inspect.readAll"); Layout->addWidget(Buttons);
        auto Stop = std::make_shared<std::stop_source>(); connect(Dialog, &QDialog::finished, Dialog, [Stop] { Stop->request_stop(); }); connect(Buttons, &QDialogButtonBox::rejected, Dialog, &QDialog::close);
        const auto Run = [Dialog, Table, Status, ReadAll, Stop, Path](bool Full) {
            ReadAll->setEnabled(false); Status->setText(Full ? QObject::tr("전체 파일을 읽고 있습니다…") : QObject::tr("구조를 확인하고 있습니다…"));
            using Inspection = Result<hc::plugins::BuiltinIsoInspection>;
            auto* Watcher = new QFutureWatcher<Inspection>(Dialog);
            connect(Watcher, &QFutureWatcher<Inspection>::finished, Dialog, [Watcher, Table, Status, ReadAll, Full] {
                const auto Result = Watcher->result(); Watcher->deleteLater(); ReadAll->setEnabled(true);
                if (!Result.HasValue()) { Status->setText(QObject::tr("확인하지 못했습니다: %1").arg(hc::ui::ErrorText(Result.Failure()))); return; }
                const auto& Value = Result.Value();
                auto Text = QObject::tr("%1 · 볼륨 %2\n%3\n파일 %4개 · 폴더 %5개 · %6바이트")
                    .arg(Full ? QObject::tr("전체 읽기 검사 완료") : QObject::tr("구조 확인 완료"), Value.volumeLabel_, Value.namespaces_.join(" + "))
                    .arg(QLocale().toString(Value.files_), QLocale().toString(Value.directories_), QLocale().toString(Value.bytes_));
                if (Value.files_ + Value.directories_ > Value.preview_.size()) Text += QObject::tr("\n목록은 처음 5,000개 항목을 표시합니다. 전체 탐색은 파일 패널에서 ISO를 여십시오.");
                Status->setText(Text); Table->setRowCount(int(Value.preview_.size()));
                for (int I = 0; I < int(Value.preview_.size()); ++I) { const auto& Entry = Value.preview_[size_t(I)]; Table->setItem(I, 0, new QTableWidgetItem(QString::fromStdString(Entry.name_))); Table->setItem(I, 1, new QTableWidgetItem(Entry.directory_ ? QObject::tr("폴더") : QObject::tr("파일"))); Table->setItem(I, 2, new QTableWidgetItem(Entry.directory_ ? QString{} : QLocale().toString(Entry.size_))); }
            });
            Watcher->setFuture(QtConcurrent::run([Path, Stop, Full] { OperationContext Operation; Operation.stopToken_ = Stop->get_token(); return hc::plugins::InspectBuiltinIso(Path, Full, Operation); }));
        };
        connect(ReadAll, &QPushButton::clicked, Dialog, [Run] { Run(true); });
        FileLabel->hide(); hc::ui::ApplyDialogFrame(Dialog, Buttons, {{}, QDir::toNativeSeparators(Path), fm::ui::glyph::Drive});
        Dialog->show(); Run(false); return;
    }
}

void CommandUiBridge::openSearch()
{
    auto* Model = PanelModel(activePanel());
    if (!Model || !Model->CanUseSnapshot() || !Model->SnapshotProvider()) return;
    hc::workspace::TabState State; State.location_ = Model->WorkspaceLocation();
    State.provider_ = Model->property("hc.workspaceProvider").toString(); State.nativeRoot_ = Model->property("hc.workspaceNativeRoot").toString();
    hc::search::Show(mainWidget(), WorkerOwned(Model->SnapshotProvider()), State.location_, Model->SearchMetadata(),
        [Model = QPointer<CFSModel>(Model), State](const EntrySnapshot& Entry) mutable {
            if (!Model || PanelModel(PanelOf(Model)) != Model) return;
            State.location_ = Entry.locator_;
            if (!Entry.directory_) {
                auto& Path = State.location_.nesting_.empty() ? State.location_.root_ : State.location_.nesting_.back().entry_;
                const auto Last = Path.find_last_of("/\\"); if (Last == std::string::npos) return; Path.resize(Last + 1);
            }
            RestoreWorkspaceLocation(Model, State);
        });
}

void CommandUiBridge::openDataPlugin(bool Metadata, bool Dopus)
{
    using namespace hc::plugins;
    const auto Choices = QPluginHostSettings::DataChoices(hc::settings::AppSettings(), Dopus ? (Metadata ? PluginFormat::DopusViewer : PluginFormat::DopusVfs) : (Metadata ? PluginFormat::Wdx : PluginFormat::Wfx));
    if (Choices.empty()) { hc::ui::MessageDialog::information(mainWidget(), tr("플러그인"), tr("설정의 플러그인 관리에서 플러그인을 추가하고 실행을 승인해 주세요.")); return; }
    const auto Context = captureFiles({}, true);
    QPointer<CmpPanel> Panel = activePanel();
    QPointer<CFSModel> Model = findModel(Context.tabId_);
    const auto MetadataGeneration = Model ? Model->MetadataGeneration() : 0;
    std::shared_ptr<IContentSource> Source;
    if (Metadata)
    {
        if (!Model || !Model->CanUseSnapshot() || !Model->ProviderEnabled() || !Model->SnapshotProvider() || Context.selection_.size() != 1) return;
        for (int Row = 0; Row < Model->rowCount(); ++Row)
        {
            const auto Entry = Model->GetFileInfo(Model->index(Row, 0));
            if (Entry && Entry->storageEntry_ && !Entry->storageEntry_->directory_ && Entry->storageEntry_->id_ == Context.selection_.front())
                Source = std::make_shared<ProviderContentSource>(Model->SnapshotProvider(), *Entry->storageEntry_);
        }
        if (!Source) return;
    }
    QStringList Names; for (const auto& Choice : Choices) Names << Choice.id_ + " — " + Choice.name_;
    bool Accepted = false; const auto Name = hc::ui::InputDialog::getItem(mainWidget(), tr("플러그인 선택"), tr("플러그인"), Names, 0, false, &Accepted);
    if (!Accepted || !Panel) return;
    const auto Options = Choices[Names.indexOf(Name)].options_;
    QString NativeRoot;
    if (Dopus && !Metadata)
    {
        if (Context.location_.kind_ == LocatorKind::Local && Context.location_.nesting_.empty()) NativeRoot = QString::fromStdString(Context.location_.root_);
        if (Model && Context.selection_.size() == 1)
            for (int Row = 0; Row < Model->rowCount(); ++Row)
            {
                const auto Entry = Model->GetFileInfo(Model->index(Row, 0));
                if (Entry && Entry->storageEntry_ && Entry->storageEntry_->id_ == Context.selection_.front()
                    && Entry->storageEntry_->locator_.kind_ == LocatorKind::Local && Entry->storageEntry_->locator_.nesting_.empty())
                    NativeRoot = QString::fromStdString(Entry->storageEntry_->locator_.root_);
            }
        NativeRoot = hc::ui::InputDialog::getText(mainWidget(), tr("DOpus 파일 시스템"), tr("열 파일 또는 폴더의 전체 경로"), QLineEdit::Normal, NativeRoot, &Accepted);
        if (!Accepted || NativeRoot.isEmpty() || !Panel) return;
    }
    const auto Cache = QDir::tempPath().toStdString();
    const auto Session = QUuid::createUuid().toString(QUuid::Id128).toStdString();
    auto* Dialog = new QDialog(mainWidget()); Dialog->setObjectName("hc.dataPluginDialog"); Dialog->setAttribute(Qt::WA_DeleteOnClose); Dialog->setWindowTitle(Name); Dialog->resize(600, 380);
    auto* Layout = new QVBoxLayout(Dialog); auto* Status = new QLabel(tr("플러그인 연결 중…"), Dialog); Layout->addWidget(Status);
    auto* Table = new QTableWidget(0, 2, Dialog); Table->setHorizontalHeaderLabels({tr("항목"), tr("값")}); Table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    Table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch); Layout->addWidget(Table); Table->setVisible(Metadata);
    auto* Buttons = new QDialogButtonBox(QDialogButtonBox::Close, Dialog); Layout->addWidget(Buttons); connect(Buttons, &QDialogButtonBox::rejected, Dialog, &QDialog::close);
    hc::ui::ApplyDialogFrame(Dialog, Buttons, {{}, Metadata ? tr("플러그인이 알려 준 파일 정보입니다.") : tr("플러그인 파일 시스템에 연결합니다."), fm::ui::glyph::Info});
    auto Stop = std::make_shared<std::stop_source>(); connect(Dialog, &QObject::destroyed, this, [Stop] { Stop->request_stop(); });
    struct OpenResult { HostedStorage storage_; std::vector<std::pair<QString, QString>> values_; std::shared_ptr<IMetadataProvider> metadata_; std::vector<int> fields_; QMap<QString, QString> searchable_; };
    auto* Watcher = new QFutureWatcher<Result<OpenResult>>(Dialog);
    connect(Watcher, &QFutureWatcher<Result<OpenResult>>::finished, Dialog, [this, Watcher, Dialog, Status, Table, Panel, Metadata, Source, Stop, Model, MetadataGeneration, Options, NativeRoot, Origin = CaptureOrigin()] {
        CommandScope Frame(*this, {NotifyAt(Origin)});
        const auto Result = Watcher->result(); Watcher->deleteLater();
        if (!Result.HasValue()) {
            const auto Code = QString::fromStdString(Result.Failure().code_); Status->setText(tr("연결 실패: %1").arg(hc::ui::ErrorText(Result.Failure())));
            hc::plugins::OfferPluginReview(mainWidget(), Code, Options.binaryPath_, viewers_->reviewPlugin_); return;
        }
        if (Metadata)
        {
            if (Model) Model->PutMetadata(Source->Describe(), Result.Value().searchable_, MetadataGeneration);
            Status->setText(Source->Describe().locator_.kind_ == LocatorKind::Local
                ? tr("파일 정보 — 항목을 두 번 클릭하면 지연된 값도 계산합니다.")
                : tr("가상·원격 파일의 임시 복사본 기준 정보입니다. 두 번 클릭하면 지연된 값도 계산합니다."));
            for (const auto& [Field, Value] : Result.Value().values_)
            { const auto Row = Table->rowCount(); Table->insertRow(Row); Table->setItem(Row, 0, new QTableWidgetItem(Field)); Table->setItem(Row, 1, new QTableWidgetItem(Value)); }
            connect(Table, &QTableWidget::cellDoubleClicked, Dialog, [Table, Dialog, Source, Stop, Model, MetadataGeneration, Provider = Result.Value().metadata_, Fields = Result.Value().fields_](int Row, int) {
                if (Row < 0 || std::size_t(Row) >= Fields.size()) return;
                Table->setEnabled(false); auto* Query = new QFutureWatcher<hc::storage::Result<MetadataValue>>(Dialog);
                connect(Query, &QFutureWatcher<hc::storage::Result<MetadataValue>>::finished, Dialog, [Query, Table, Row, Model, Source, MetadataGeneration] {
                    const auto Value = Query->result(); const auto Text = MetadataText(Value);
                    Table->item(Row, 1)->setText(Text); Table->setEnabled(true); Query->deleteLater();
                    if (Model && Value.HasValue() && Value.Value().status_ == MetadataStatus::Value)
                        Model->PutMetadata(Source->Describe(), {{Table->item(Row, 0)->text(), Text}}, MetadataGeneration);
                });
                Query->setFuture(QtConcurrent::run([Provider, Source, Stop, Field = Fields[Row]] {
                    OperationContext Operation; Operation.stopToken_ = Stop->get_token(); Operation.deadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(30);
                    return Provider->Query(Source, {Field, 0, false}, Operation).get();
                }));
            });
        }
        else if (Panel)
        {
            if (!Panel->AddTabOrTell(false)) { Dialog->close(); return; }
            bindModels();
            if (auto* Target = PanelModel(Panel))
            {
                const auto& Storage = Result.Value().storage_;
                Target->setProperty("hc.workspaceProvider", Options.manifestPath_);
                Target->setProperty("hc.workspaceNativeRoot", NativeRoot);
                Target->SetRoot(nsHC::TySpFileSystem(new nsHC::CFSPlugin(Storage.root_, Storage.reader_, Storage.writer_)));
                Target->SetCurrentPath("\\"); Target->SetProviderEnabled(true); Target->Refresh();
            }
            Dialog->close();
        }
    });
    Watcher->setFuture(QtConcurrent::run([Options, Cache, Source, Metadata, Dopus, NativeRoot, Stop, Session]() -> Result<OpenResult> {
        OperationContext Operation; Operation.stopToken_ = Stop->get_token(); Operation.deadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        if (Metadata) {
            auto Rule = PluginApplicationRule::Parse(Options.applicationRule_); if (!Rule.HasValue()) return Rule.Failure();
            auto Match = Rule.Value().MatchesSource(*Source, Operation); if (!Match.HasValue()) return Match.Failure();
            if (!Match.Value()) return Error{ErrorCategory::Unsupported, "plugin-rule-excluded"};
        }
        auto Inspected = InspectManifestFile(Options.manifestPath_, Operation); if (!Inspected.HasValue()) return Inspected.Failure();
        if (QFileInfo(Options.binaryPath_).canonicalFilePath().compare(Inspected.Value().binaryPath_, Qt::CaseInsensitive)) return Error{ErrorCategory::InvalidRequest, "plugin-configured-binary-mismatch"};
        auto Started = PluginProcess::Start(Options.executable_, Options.manifestPath_, Options.approval_, {}, Operation, Options.defaultIniPath_);
        if (!Started.HasValue()) return Started.Failure();
        // Provider ownership may end when a GUI tab closes. Reap its host on a
        // worker; active requests retain shared ownership until they return.
        auto Process = std::shared_ptr<PluginProcess>(Started.Value().release(), [](PluginProcess* Value) {
            (void)QtConcurrent::run([Value] { delete Value; });
        });
        OpenResult Result;
        if (!Metadata)
        {
            if (!Dopus) Process->SetWfxInteraction(hc::passwords::StartWfxInteraction);
            auto Store = MakeNativeContentStore(Cache); if (!Store.HasValue()) return Store.Failure();
            auto Storage = Dopus ? MakeHostedDopusVfsProvider(Process, {Session}, Store.Value(), Options.approval_.granted_.contains(Permission::WriteContent), NativeRoot)
                : MakeHostedWfxProvider(Process, {Session}, Store.Value(), Options.approval_.granted_.contains(Permission::WriteContent));
            if (!Storage.HasValue()) return Storage.Failure(); Result.storage_ = std::move(Storage.Value());
            if (!Dopus) hc::wfx::Mounts::Shared().Register(Session, Process, Options.binaryPath_, Options.manifestPath_);
            Result.storage_.reader_ = WorkerOwned(std::move(Result.storage_.reader_));
            if (Result.storage_.writer_) Result.storage_.writer_ = WorkerOwned(std::move(Result.storage_.writer_));
        }
        else
        {
            auto Materializer = MakeNativeMaterializer(Cache); if (!Materializer.HasValue()) return Materializer.Failure();
            auto Provider = Dopus ? MakeHostedDopusMetadataProvider(Process, Materializer.Value()) : MakeHostedWdxProvider(Process, Materializer.Value()); if (!Provider.HasValue()) return Provider.Failure();
            Result.metadata_ = WorkerOwned(Provider.Value());
            auto Fields = Provider.Value()->Fields(Operation).get(); if (!Fields.HasValue()) return Fields.Failure();
            for (const auto& Field : Fields.Value())
            {
                if (const auto Failure = Operation.Check({})) return *Failure;
                auto Value = Provider.Value()->Query(Source, {Field.index_, 0, true}, Operation).get();
                Result.values_.emplace_back(QString::fromStdString(Field.name_), MetadataText(Value)); Result.fields_.push_back(Field.index_);
                if (Value.HasValue() && Value.Value().status_ == MetadataStatus::Value)
                    Result.searchable_.insert(QString::fromStdString(Field.name_), MetadataText(Value));
            }
        }
        return Result;
    }));
    Dialog->show();
}

bool CommandUiBridge::ResumeDocument(CmpPanel* Source, CmpPanel* Into, const hc::storage::Locator& At, const QString& Session)
{
    if (!quick().view_ ? !openQuick(Source, Into) : quick().source_ != Source || quick().view_->IsPinned()) return false;
    quick().key_.clear();
    quick().view_->Resume(*viewers_, At, Session);
    return true;
}

bool CommandUiBridge::openQuick(CmpPanel* SourcePanel, CmpPanel* Into)
{
    auto* Set = panels();
    if (!SourcePanel || CPanelSet::Owner(SourcePanel) != Set) return false;
    auto* Target = !Set ? nullptr : Into ? Into : Set->TargetOrTemporary(SourcePanel);
    if (!Target || !Target->GetFocusView(Target->UseFileTab()))
        return false;
    // 단독 모드는 미리 보기가 열리는 순간 어느 목록의 것인지 본다.
    quick().panel_ = Target; quick().source_ = SourcePanel;
    Target->OpenQuickView(Target->CurrentTabIndex(), {});
    quick().view_ = qobject_cast<CQuickView*>(Target->GetFocusView(Target->CurrentTabIndex()));
    if (!quick().view_) { quick() = {}; return false; }
    if (auto* Grid = qobject_cast<CGridView*>(SourcePanel->GetFocusView(SourcePanel->CurrentTabIndex()))) {
        auto* SelectionTimer = new QTimer(quick().view_);
        SelectionTimer->setSingleShot(true);
        SelectionTimer->setTimerType(Qt::PreciseTimer);
        connect(Grid, &CGridView::sigPreviewSelectionChanged, SelectionTimer, [SelectionTimer] {
            const bool Settling = hc::ui::InputGate::Settling(PreviewQuietMs);
            SelectionTimer->start(!Settling ? 1 : SelectionTimer->isActive() ? PreviewBurstMs : PreviewQuietMs);
        });
        connect(SelectionTimer, &QTimer::timeout, this, [this, SelectionTimer, Preview = quick().view_] {
            auto* Owner = For(Preview);
            if (!Owner) return;
            CommandScope Scope(*this, {Owner});
            if (quick().view_ != Preview) return;
            if (hc::ui::InputGate::Settling(PreviewQuietMs)) {
                const auto Elapsed = hc::ui::InputGate::SinceInput();
                const int Remaining = Elapsed < 0 ? 0 : PreviewQuietMs - int(qMin<qint64>(Elapsed, PreviewQuietMs));
                SelectionTimer->start(Remaining > 0 ? Remaining : 10);
                return;
            }
            refreshPreview();
        });
    }
    connect(quick().view_, &CQuickView::CloseRequested, this, [this, Preview = quick().view_] {
        if (Preview) RunFrom(Preview, [&](CommandWindow*) { if (quick().view_ == Preview) closeQuick(); });
    }, Qt::QueuedConnection);
    connect(quick().view_, &CQuickView::FollowSelectionRequested, this, [this, Preview = quick().view_](bool Closed) {
        auto* Owner = For(Preview);
        if (!Owner) return;
        CommandScope Scope(*this, {Owner});
        if (quick().view_ != Preview) return;
        if (Closed) quick().key_.clear();
        refreshPreview();
    });
    connect(quick().view_, &CQuickView::ReturnFocusRequested, this, [this, Preview = quick().view_] {
        if (Preview) RunFrom(Preview, [&](CommandWindow*) { if (quick().view_ == Preview) returnQuickFocus(); });
    });
    video_->Bind(quick().view_);
    return true;
}

void CommandUiBridge::returnQuickFocus()
{
    if (!quick().source_ || !mainWidget()) return;
    // 전체 화면에서는 목록이 보이지 않는다. 먼저 나온 뒤에 다시 부른다.
    if (auto* Mode = solo(); Mode && Mode->Fullscreen().Active()) { Mode->Fullscreen().Leave(CPreviewFullscreen::Keyboard::List); return; }
    // A preview child of another process (the EPUB reader activates itself) can be the foreground window.
    // Take back only HyperCommander's own window, never another application's.
    const auto Root = reinterpret_cast<HWND>(mainWidget()->winId());
    if (GetAncestor(GetForegroundWindow(), GA_ROOT) != Root) return;
    auto* Grid = qobject_cast<CGridView*>(quick().source_->GetFocusView(quick().source_->CurrentTabIndex()));
    if (!Grid) return;
    // The preview shares this thread's input queue, so both calls apply to HyperCommander's window.
    if (GetForegroundWindow() != Root) SetForegroundWindow(Root);
    if (GetActiveWindow() != Root) SetActiveWindow(Root);
    QApplication::setActiveWindow(mainWidget());
    if (auto* Focus = QApplication::focusWidget()) Focus->clearFocus();
    quick().source_->sig_NotifyPanelActivated();
    Grid->EnsureKeyboardFocusOnView();
    if (auto* Focus = QApplication::focusWidget(); Focus && (Focus == Grid || Grid->isAncestorOf(Focus)))
        SetFocus(reinterpret_cast<HWND>(Focus->effectiveWinId()));
}
void CommandUiBridge::closeQuick()
{
    if (!quick().view_) return;
    auto* Quick = quick().view_.data();
    bool Restored = false;
    // 탭을 다른 패널로 옮겼을 수 있다. 실제로 있는 탭에서 닫지 않으면 그 탭에 없어진 화면의 주소가 남는다.
    if (const auto* Set = panels())
        for (auto* Panel : Set->Shown())
            for (int Index = 0; !Restored && Index < Panel->TabCount(); ++Index)
                if (Panel->GetFocusView(Index) == Quick)
                {
                    if (!Panel->CloseQuickView(Index)) return;
                    Restored = true;
                }
    if (!Restored) {
        if (!Quick->RequestClose()) return;
        Quick->CloseView();
        Quick->deleteLater();
    }
    video_->Bind(nullptr);
    returnQuickFocus();
    quick() = {};
}

QString CommandUiBridge::previewKey(const CFSModel* Model, const QModelIndex& Index) const
{
    const auto Entry = Model && Index.isValid() ? Model->GetFileInfo(Index) : nsHC::TySpFileSource{};
    return !Entry || !Entry->storageEntry_ ? QString{}
        : Model->property("hc.tabId").toString() + QString::fromStdString(Serialize(Entry->storageEntry_->id_) + Serialize(Entry->storageEntry_->locator_));
}

void CommandUiBridge::syncPreviewPosition()
{
    const auto* View = quick().source_ ? qobject_cast<CGridView*>(quick().source_->GetFocusView(quick().source_->CurrentTabIndex())) : nullptr;
    if (!quick().view_ || !View) return;
    const auto Position = View->CursorPosition();
    quick().view_->SetPosition(Position.current_, Position.total_);
}

void CommandUiBridge::stepPreview(int Delta)
{
    auto* View = quick().source_ ? qobject_cast<CGridView*>(quick().source_->GetFocusView(quick().source_->CurrentTabIndex())) : nullptr;
    if (!quick().view_ || !View || !View->StepCursor(Delta)) return;
    refreshPreview();
}

void CommandUiBridge::adoptPreview(const QString& Path)
{
    auto* View = quick().source_ ? qobject_cast<CGridView*>(quick().source_->GetFocusView(quick().source_->CurrentTabIndex())) : nullptr;
    auto* Model = PanelModel(quick().source_);
    if (!View || !Model) return;
    const QFileInfo File(Path);
    // 압축 파일이나 서버의 그림은 임시 폴더의 사본을 보고 있다. 목록과 같은 폴더의 파일일 때만 고른다.
    const auto Kind = Model->WorkspaceLocation().kind_;
    if ((Kind != LocatorKind::Local && Kind != LocatorKind::Smb) || Model->IsSearchResults()
        || !File.isAbsolute() || QDir(File.absolutePath()) != QDir(quick().source_->CurrentPath())) return;
    quick().source_->RevealFile(Path);
    const auto Row = View->BaseView()->focusedRow();
    const auto Index = Row.isValid() && Row.type() == Qtitan::GridRow::DataRow ? SourceIndex(Row.modelIndex(0)) : QModelIndex{};
    const auto Entry = Index.isValid() ? Model->GetFileInfo(Index) : nsHC::TySpFileSource{};
    if (Entry && Entry->Name_.compare(File.fileName(), Qt::CaseInsensitive) == 0) quick().key_ = previewKey(Model, Index);
    syncPreviewPosition();
}

void CommandUiBridge::refreshPreview()
{
    // Both selection changes and the 500 ms polling fallback reach this path.
    // Neither may replace an embedded viewer while navigation is still active.
    if (hc::ui::InputGate::Settling(PreviewQuietMs)) return;
    if (!quick().view_ || !quick().source_ || !quick().panel_ || !quick().view_->isVisible()) return;
    if (quick().view_->IsPinned()) return;
    // 끝내는 동안 새로 열면 창이 그 뷰어까지 기다리느라 닫히지 않는다.
    if (mainWidget()->property("hc.viewer.closePending").toBool()) return;
    if (quick().panel_->GetFocusView(quick().panel_->CurrentTabIndex()) != quick().view_) return;
    // 클릭과 Tab은 고정하지 않는다. 다만 마지막 편집이 아직 보고되지 않았을 수 있어
    // 실제로 다른 항목으로 넘어갈 때만 뷰어의 확인을 기다린다.
    const auto CanReplace = [this] {
        auto* Surface = quick().view_->findChild<QtViewerSurface*>();
        if (!Surface || !Surface->WasInteracted() || !Surface->NeedsReply()) return true;
        Surface->ResumeFollowing(true);
        return false;
    };
    auto* Model = PanelModel(quick().source_);
    auto* View = qobject_cast<CGridView*>(quick().source_->GetFocusView(quick().source_->CurrentTabIndex()));
    if (!Model || !View || !Model->CanUseSnapshot() || !Model->ProviderEnabled())
    { if (CanReplace()) { quick().view_->CloseView(); quick().key_.clear(); } return; }
    // The selection timer can run before the action timer applies a completed
    // rename. Resolve its destination first so we never preview an interim row.
    finishCreatedFileFocus();
    const auto Focused = View->BaseView()->focusedRow();
    const auto Index = Focused.isValid() && Focused.type() == Qtitan::GridRow::DataRow ? SourceIndex(Focused.modelIndex(0)) : QModelIndex{};
    const auto Entry = Index.isValid() ? Model->GetFileInfo(Index) : nsHC::TySpFileSource{};
    if (!Entry || !Entry->storageEntry_)
    { if (CanReplace()) { quick().view_->CloseView(); quick().key_.clear(); } return; }
    const auto Key = previewKey(Model, Index);
    syncPreviewPosition();
    if (quick().key_ == Key) {
        if (!quick().view_->HasVideo() || View->SelectedSourceIndexes().size() <= 1) return;
    } else if (quick().key_ == Key + "#multiple" && View->SelectedSourceIndexes().size() > 1) return;
    if (!CanReplace()) return;
    quick().key_ = Key;
    Dispatch("hc.viewer.preview", {}, "preview", Index);
}

Result<std::string> CommandUiBridge::captureDocument(const CommandInvocation& Invocation, CFSModel* Model)
{
    if (!Model || !Model->CanUseSnapshot()) return Error{ErrorCategory::Unavailable, "document-navigation-in-progress"};
    auto Reader = Model->SnapshotProvider();
    if (!Model->ProviderEnabled() || !Reader) return Error{ErrorCategory::Unsupported, "document-provider-unsupported"};
    if (Invocation.context_.selectionManifest_ || Invocation.context_.selection_.size() > 16)
        return Error{ErrorCategory::BudgetExceeded, "document-selection-limit-16"};
    hc::document::DocumentOpenRequest Request;
    Request.intent_ = Invocation.id_ == "hc.file.edit" ? hc::document::DocumentIntent::Edit : hc::document::DocumentIntent::View;
    // Everything results can span providers. The origin tab's location does not
    // describe SnapshotProvider(); select the writer per result below instead.
    std::shared_ptr<IWritableStorage> Writer;
    if (!Model->IsSearchResults()) {
        const auto Kind = Invocation.context_.location_.kind_;
        Writer = Kind == LocatorKind::Plugin ? Model->GetRoot()->WriteProvider()
            : Kind == LocatorKind::Local || Kind == LocatorKind::Smb ? MakeNativeWritableStorage(Kind, Reader) : nullptr;
    }
    const auto Rows = DocumentRows(Model, Invocation.context_, commandIndex());
    for (const auto& Index : Rows) {
        const auto Entry = Index.isValid() ? Model->GetFileInfo(Index) : nsHC::TySpFileSource{};
        if (!Entry || !Entry->storageEntry_) return Error{ErrorCategory::StaleRevision, "document-selection-changed"};
        auto EntryReader = Model->ProviderFor(*Entry->storageEntry_);
        auto EntryWriter = Model->IsSearchResults() ? MakeNativeWritableStorage(Entry->storageEntry_->locator_.kind_, EntryReader) : Writer;
        Request.documents_.push_back({std::make_shared<ProviderContentSource>(EntryReader, *Entry->storageEntry_), EntryWriter});
        if (Request.intent_ == hc::document::DocumentIntent::View)
            Request.documents_.back().video_ = video_->Handoff(PanelOf(Model), *Entry->storageEntry_);
    }
    const auto Context = Invocation.context_;
    Request.stillCurrent_ = [Guard = QPointer<CFSModel>(Model), Owner = QPointer<CommandWindow>(Current()), Context, Reader] {
        const auto Panel = Guard ? PanelOf(Guard) : nullptr;
        return Owner && Owner->Main() && Guard && Guard->CanUseSnapshot() && Panel && PanelModel(Panel) == Guard
            && Panel->window() == Owner->Main()
            && Guard->property("hc.tabId").toString().toStdString() == Context.tabId_
            && Guard->WorkspaceLocation() == Context.location_ && Guard->SnapshotProvider() == Reader;
    };
    const auto Token = documents_->Capture(std::move(Request));
    documentOrigins_.insert(Token, CaptureOrigin());
    return Token.toStdString();
}
Result<CommandOutcome> CommandUiBridge::executeDocument(const CommandInvocation& Invocation, CFSModel* Model)
{
    QString Token;
    if (const auto At = Invocation.parameters_.find("requestToken"); At != Invocation.parameters_.end()) Token = QString::fromStdString(std::get<std::string>(At->second));
    else { auto Captured = captureDocument(Invocation, Model); if (!Captured.HasValue()) return Captured.Failure(); Token = QString::fromStdString(Captured.Value()); }
    if (!documents_->Open(Token)) {
        documentOrigins_.remove(Token);
        return Error{ErrorCategory::Cancelled, "document-request-expired"};
    }
    return CommandOutcome{CommandOutcome::Status::Accepted};
}
Result<CommandOutcome> CommandUiBridge::executeViewer(const CommandInvocation& Invocation, CFSModel* Model)
{
    if (!Model->CanUseSnapshot()) return Error{ErrorCategory::Unavailable, "navigation-in-progress"};
    auto Reader = Model->SnapshotProvider();
    if (!Model->ProviderEnabled() || !Reader) return Error{ErrorCategory::Unsupported, "provider-snapshot-required"};
    if (Invocation.context_.selection_.size() != 1) return Error{ErrorCategory::InvalidRequest, "single-selection-required"};
    const auto SelectedIndex = DocumentRows(Model, Invocation.context_, commandIndex()).front();
    const auto File = SelectedIndex.isValid() ? Model->GetFileInfo(SelectedIndex) : nsHC::TySpFileSource{};
    if (!File || !File->storageEntry_) return Error{ErrorCategory::StaleRevision, "selection-changed"};
    const auto Selected = File->storageEntry_;
    if (Selected->directory_ && Invocation.id_ == "hc.viewer.open") return Error{ErrorCategory::Unsupported, "viewer-directory"};
    Reader = hc::wfx::LinkedReader(Model->ProviderFor(*Selected), Selected->locator_);
    auto Writer = Selected->locator_.kind_ == LocatorKind::Plugin ? Model->GetRoot()->WriteProvider()
        : Selected->locator_.kind_ == LocatorKind::Local || Selected->locator_.kind_ == LocatorKind::Smb
            ? MakeNativeWritableStorage(Selected->locator_.kind_, Reader) : nullptr;
    auto Content = std::make_shared<ProviderContentSource>(Reader, *Selected);
    if (Selected->locator_.kind_ == LocatorKind::Archive && fileJobs_ && Model->GetRoot()) {
        const auto Pack = dynamic_cast<nsHC::CFSPack*>(Model->GetRoot().get());
        if (Pack && Pack->GetWCX() && Pack->GetWCX()->WritePolicy().HasValue()) {
            const auto Root = Pack->ReadLocation("/");
            const auto Backend = Pack->GetWCX()->Backend();
            const auto Plugin = Pack->GetWCX()->PluginPath().toStdString();
            const auto Entry = *Selected;
            auto* Scheduler = &fileJobs_->Scheduler();
            Content->SetArchiveWriteback(MakeArchivePreviewWriteback(Root, Entry, Reader, Backend, Plugin, *Scheduler, [Root, Guard = QPointer<CommandUiBridge>(this)] {
                if (Guard) QMetaObject::invokeMethod(Guard, [Guard, Root] {
                    if (!Guard || !Guard->mainWidget()) return;
                    for (auto* Model : Guard->openModels()) {
                        const auto Location = Model->WorkspaceLocation();
                        if (Location.kind_ == LocatorKind::Archive && Location.root_ == Root.root_) Model->Refresh();
                    }
                }, Qt::QueuedConnection);

            }));
        }
    }
    if (Invocation.id_ == "hc.viewer.open") { viewers_->OpenFull(std::move(Content)); return CommandOutcome{}; }
    auto* SourcePanel = PanelOf(Model);
    if (Invocation.id_ == "hc.viewer.quick")
    {
        if (!openQuick(SourcePanel)) return Error{ErrorCategory::Unavailable, "preview-panel-unavailable"};
    }
    else if (Invocation.id_ != "hc.viewer.preview") return Error{ErrorCategory::Unsupported, "viewer-command-unavailable"};
    if (!quick().view_ || quick().source_ != SourcePanel || !quick().panel_
        || quick().panel_->GetFocusView(quick().panel_->CurrentTabIndex()) != quick().view_)
        return Error{ErrorCategory::Cancelled, "preview-closed"};
    quick().key_ = Model->property("hc.tabId").toString() + QString::fromStdString(Serialize(Selected->id_) + Serialize(Selected->locator_));
    if (Selected->directory_)
        quick().view_->SetInformation(tr("디렉터리 정보\n\n이름: %1\n위치: %2\n\n하위 항목 수와 전체 크기: 미계산")
            .arg(QString::fromStdString(Selected->name_), QString::fromStdString(Selected->locator_.root_)));
    else if (video_->Preview(Content, Writer)) {
        // The selection may still be waiting for its signature or a private local copy.
    } else if (audio_ && audio_->CanPlay(*Selected)) {
        const auto Path = Model->GetFileFullPath(SelectedIndex);
        quick().view_->SetAudioInformation(*audio_, *Selected, Path);
        if (Invocation.id_ == "hc.viewer.quick") {
            using hc::audio::SessionState;
            const auto* Track = audio_->Current();
            if (!Track || Track->key_ != hc::workspace::SelectionKey(*Selected) || Track->path_ != Path)
                StartAudioPreview(SourcePanel, SelectedIndex);
            else if (audio_->State() == SessionState::Paused || audio_->State() == SessionState::Failed)
                audio_->PlayPause();
        }
    } else quick().view_->SetContent(*viewers_, std::move(Content), std::move(Writer));
    syncPreviewPosition();
    if (Invocation.id_ == "hc.viewer.quick")
        if (auto* Grid = qobject_cast<CGridView*>(SourcePanel->GetFocusView(SourcePanel->CurrentTabIndex()))) Grid->EnsureKeyboardFocusOnView();
    return CommandOutcome{};
}

Result<CommandOutcome> CommandUiBridge::startCompare(const QStringList& Arguments)
{
    const auto Root = QCoreApplication::applicationDirPath();
    const auto Program = QDir(Root).filePath("HyperCompare.exe");
    // Packages carry HyperCompare under Libs/RootFiles for older updaters; place the
    // ROOT copy now when the start-up copy has not run or could not finish.
    if (!hc::update::PrepareRootFiles(Program, mainWidget())) return Error{ErrorCategory::NotFound, "compare-program-not-installed"};
    if (!hc::ui::StartChildProcess(Program, Arguments, Root)) return Error{ErrorCategory::Unavailable, "compare-launch-failed"};
    return CommandOutcome{};
}

Result<QStringList> CommandUiBridge::CompareArguments(const QModelIndex& Index)
{
    const auto Context = captureFiles(Index, false);
    return compareArguments(Context, findModel(Context.tabId_));
}

Result<QStringList> CommandUiBridge::compareArguments(const CommandContext& Context, CFSModel* Model)
{
    struct Item { QString path_; bool directory_; };
    const auto Collect = [](const CommandContext& Captured, CFSModel* Source) -> Result<QList<Item>> {
        if (!Source || !Source->GetRoot() || !Source->CanUseSnapshot() || !(Captured.location_ == Source->WorkspaceLocation()))
            return Error{ErrorCategory::Unavailable, "compare-panel-not-ready"};
        if (Captured.selectionManifest_ || Captured.selection_.empty() || Captured.selection_.size() > 3)
            return Error{ErrorCategory::InvalidRequest, "compare-select-two-or-three-files"};
        auto* Panel = PanelOf(Source);
        auto* View = Panel ? qobject_cast<CGridView*>(Panel->GetFocusView(Panel->CurrentTabIndex())) : nullptr;
        if (!View || View->BaseModel() != Source) return Error{ErrorCategory::Unavailable, "compare-panel-not-ready"};
        auto Candidates = View->SelectedSourceIndexes();
        const auto Row = View->BaseView()->focusedRow();
        const auto Focused = Row.isValid() && Row.type() == Qtitan::GridRow::DataRow ? SourceIndex(Row.modelIndex(0)) : QModelIndex{};
        if (Focused.isValid()) Candidates.append(Focused);
        QList<Item> Items;
        for (const auto& Id : Captured.selection_) {
            bool Found = false;
            for (const auto& Index : Candidates) {
                if (!Index.isValid() || Index.model() != Source) continue;
                const auto Entry = Source->GetFileInfo(Index);
                if (!Entry || Entry->Name_ == "..") continue;
                const auto Current = Entry->storageEntry_ ? Entry->storageEntry_->id_ : ResourceId{{"legacy"}, Entry->Name_.toStdString(), IdentityScope::NavigationSession, {}};
                if (!(Current == Id)) continue;
                const auto Location = Entry->storageEntry_ ? Entry->storageEntry_->locator_ : Source->WorkspaceLocation();
                if (Entry->storageEntry_ && !hc::remote::Uri(Location).isEmpty()) {
                    Items.append({hc::remote::Uri(Location), bool(Entry->Attributes_ & FILE_ATTRIBUTE_DIRECTORY)}); Found = true; break;
                }
                if (Location.kind_ != LocatorKind::Local && Location.kind_ != LocatorKind::Smb)
                    return Error{ErrorCategory::Unsupported, "compare-native-path-required"};
                const auto Path = QDir::toNativeSeparators(Source->GetFileFullPath(Index));
                if (!QDir::isAbsolutePath(Path) || Path.contains(QChar::Null)) return Error{ErrorCategory::InvalidRequest, "compare-invalid-path"};
                Items.append({Path, bool(Entry->Attributes_ & FILE_ATTRIBUTE_DIRECTORY)}); Found = true; break;
            }
            if (!Found) return Error{ErrorCategory::StaleRevision, "compare-selection-changed"};
        }
        return Items;
    };
    auto Selected = Collect(Context, Model); if (!Selected.HasValue()) return Selected.Failure();
    auto Items = Selected.Value();
    if (Items.size() == 1) {
        const auto* Set = panels();
        const auto* Active = PanelOf(Model);
        auto* Other = Set ? Set->Target(Active) : nullptr;
        // 견줄 패널이 없다. 폴더면 나머지 하나는 실행할 때 묻는다.
        if (Set && Set->Count() == 1 && Items[0].directory_) return QStringList{"-mode", "directory", "-file1", Items[0].path_};
        auto* OtherModel = PanelModel(Other);
        if (!OtherModel) return Error{ErrorCategory::Unavailable, "compare-other-panel-not-ready"};
        // Passing the other model's index captures that panel's selection/cursor,
        // without activating it or changing the user's focus.
        auto* OtherView = qobject_cast<CGridView*>(Other->GetFocusView(Other->CurrentTabIndex()));
        if (!OtherView) return Error{ErrorCategory::Unavailable, "compare-other-panel-not-ready"};
        const auto Row = OtherView->BaseView()->focusedRow();
        const auto Cursor = Row.isValid() && Row.type() == Qtitan::GridRow::DataRow ? SourceIndex(Row.modelIndex(0)) : QModelIndex{};
        if (!Cursor.isValid()) return Error{ErrorCategory::InvalidRequest, "compare-other-panel-selection-required"};
        const auto OtherContext = captureFiles(Cursor, false);
        auto Opposite = Collect(OtherContext, OtherModel); if (!Opposite.HasValue()) return Opposite.Failure();
        if (Opposite.Value().size() != 1) return Error{ErrorCategory::InvalidRequest, "compare-one-item-per-panel"};
        // 화면에서 왼쪽이나 위에 있는 패널이 비교 창의 왼쪽이다.
        if (Set->IndexOf(Active) > Set->IndexOf(Other)) Items.prepend(Opposite.Value().front());
        else Items.append(Opposite.Value().front());
    }
    for (int i = 0; i < Items.size(); ++i) {
        if (Items[i].directory_ != Items[0].directory_) return Error{ErrorCategory::InvalidRequest, "compare-mixed-files-and-folders"};
        for (int j = 0; j < i; ++j)
            if (Items[i].path_.startsWith("sftp://") ? Items[i].path_ == Items[j].path_ :
                QDir::cleanPath(Items[i].path_).compare(QDir::cleanPath(Items[j].path_), Qt::CaseInsensitive) == 0)
                return Error{ErrorCategory::InvalidRequest, "compare-same-path"};
    }
    if (Items[0].directory_ && Items.size() != 2) return Error{ErrorCategory::InvalidRequest, "compare-select-two-folders"};
    QStringList Arguments{"-mode", Items[0].directory_ ? "directory" : "compare"};
    for (int i = 0; i < Items.size(); ++i) Arguments << QString("-file%1").arg(i + 1) << Items[i].path_;
    return Arguments;
}

CommandContext CommandUiBridge::captureFiles(const QModelIndex& Index, bool Single)
{
    auto Context = Capture(Index);
    auto* Model = findModel(Context.tabId_);
    if (!Model) return Context;
    const auto Panel = PanelOf(Model);
    const auto View = Panel ? qobject_cast<CGridView*>(Panel->GetFocusView(Panel->CurrentTabIndex())) : nullptr;
    if (!View || View->BaseModel() != Model) return Context;
    const auto Grid = View->BaseView();
    if (!Single && Model->UsesIndexedOrder() && Model->property("hc.selectAllEntries").toBool()) {
        auto Manifest = Model->SelectAllEntries();
        if (Manifest.HasValue() && Model->IsRecycleView()) {
            // 휴지통 항목은 저마다 원래 이름과 기록이 있어 하나씩 넘긴다.
            Context.selection_.clear();
            for (std::uint64_t Offset = 0; Offset < Manifest.Value()->Count();) {
                const auto Page = Manifest.Value()->Read(Offset, 4096, {});
                if (!Page.HasValue() || Page.Value().entries_.empty()) break;
                for (const auto& Entry : Page.Value().entries_) Context.selection_.push_back(Entry.id_);
                Offset += Page.Value().entries_.size();
            }
            return Context;
        }
        if (Manifest.HasValue()) { Context.selectionManifest_ = Manifest.Value(); Context.selection_.clear(); return Context; }
    }
    QList<QModelIndex> Selected;
    if (!Single)
        for (const auto& SelectedIndex : View->SelectedSourceIndexes()) Selected.push_back(SelectedIndex);
    if (Selected.isEmpty())
    {
        const auto Focused = Grid->focusedRow();
        const auto Cursor = Index.isValid() ? SourceIndex(Index) : Focused.isValid() && Focused.type() == Qtitan::GridRow::DataRow ? SourceIndex(Focused.modelIndex(0)) : QModelIndex{};
        if (Cursor.isValid()) Selected.push_back(Cursor);
    }
    Context.selection_.clear();
    for (const auto& At : Selected)
    {
        if (At.model() != Model || !At.isValid()) continue;
        const auto Entry = Model->GetFileInfo(At);
        if (!Entry || Entry->Name_ == "..") continue;
        Context.selection_.push_back(Entry->storageEntry_ ? Entry->storageEntry_->id_
            : ResourceId{{"legacy"}, Entry->Name_.toStdString(), IdentityScope::NavigationSession, {}});
    }
    return Context;
}

void CommandUiBridge::PromptFileOperation(const QString& Id, const QString& Source, const QModelIndex& Index)
{
    if (activePanel() && activePanel()->TagEditor()) return;
    if (!Index.isValid() && (executeBook(Id) || BookPanel::Blocked(bookTarget(),Id))) return;
    if (activePanel() && activePanel()->Git()->Blocked(Id)) { activePanel()->Git()->Execute(Id, Index); return; }
    if (Source == "cell-click" && ui().recycle_->Blocks(Id)) return;
    if (ui().recycle_->Intercept(Id, Index)) return;
    if (Id == "hc.file.mklink") { PromptLinkCreation(Index); return; }
    // Capture before showing a dialog: a nested Qt event loop can change tabs.
    CommandInvocation Invocation;
    Invocation.id_ = Id.toStdString(); Invocation.source_ = Source.toStdString();
    Invocation.permissions_.insert("file-write");
    Invocation.context_ = captureFiles(Index, Id == "hc.file.rename");
    Invocation.correlationId_ = QUuid::createUuid().toString(QUuid::Id128).toStdString();
    auto* Model = findModel(Invocation.context_.tabId_);
    if (!Model || !Model->GetRoot()) return;
    // 평면 보기의 새 폴더는 커서가 있는 폴더(없으면 기준 폴더)에 만든다. Everything 결과에는 목적지가 없다.
    if (Model->IsSearchResults() && !Model->IsFlatListing() && Id == "hc.file.mkdir") {
        hc::ui::MessageDialog::information(mainWidget(), tr("새 폴더"), tr("검색 결과에는 기본 목적지가 없습니다. 실제 폴더를 연 뒤 실행하세요.")); return;
    }
    if (Id == "hc.file.rename") {
        const auto Options = hc::settings::AppSettings().Read(hc::settings::Section::Options).toObject();
        if (Source == "cell-click" && !Options["renameOnSlowClick"].toBool(hc::defaults::DefaultValue("options/renameOnSlowClick").toBool())) return;
        if (archiveChanging(Invocation.context_.location_)) return;
        const auto Panel = PanelOf(Model);
        const auto View = Panel ? qobject_cast<CGridView*>(Panel->GetFocusView(Panel->CurrentTabIndex())) : nullptr;
        if (!Model->IsSearchResults() && (Source == "cell-click" || !Options["renameInDialog"].toBool(hc::defaults::DefaultValue("options/renameInDialog").toBool())) && View && !View->IsThumbnailMode()) {
            View->BeginRename(Index, Options["renameSelectExtension"].toBool(hc::defaults::DefaultValue("options/renameSelectExtension").toBool()),
                [Guard = QPointer<CommandUiBridge>(this)](const QModelIndex& At, const QString& Name, CGridView::RenameCompletion Completion) {
                    if (Guard) Guard->submitInlineRename(At, Name, std::move(Completion));
                    else Completion(hc::ui::InlineRenameResult::Failed);
                });
            return;
        }
    }
    hc::ui::FileOperationDialogRequest DialogRequest;
    DialogRequest.command_ = Id;
    DialogRequest.source_ = QString::fromStdString(Invocation.context_.location_.root_);
    if (const auto At = hc::git::ParseLocation(Invocation.context_.location_)) {
        const auto Known = hc::git::RepositoryRegistry::Shared().Find(At->repository_);
        const auto Recent = hc::git::RepositoryRegistry::Shared().Opened(At->repository_, At->commit_);
        const auto Revision = hc::ui::GitRevision(Recent ? Recent->label_ : QString{}, At->commit_);
        const auto Folder = (Known ? Known->name_ : QStringLiteral("Git")) +
            (At->path_.isEmpty() ? QString{} : '/' + hc::git::DisplayPath(At->path_));
        DialogRequest.sourceText_ = tr("커밋 %1에서 꺼내기 · %2").arg(Revision, QDir::toNativeSeparators(Folder));
    }
    DialogRequest.manifestSelection_ = bool(Invocation.context_.selectionManifest_);
    DialogRequest.nativeSource_ = Invocation.context_.location_.kind_ == LocatorKind::Local || Invocation.context_.location_.kind_ == LocatorKind::Smb;
    const auto SourcePc = hc::remote::panel::IsPeer(Invocation.context_.location_) ? hc::remote::panel::Id(Invocation.context_.location_) : QString{};
    if (!SourcePc.isEmpty()) {
        DialogRequest.source_ = hc::remote::panel::Label(Invocation.context_.location_, {}, true);
        DialogRequest.computer_ = hc::remote::panel::PcLabel(SourcePc);
    }
    if (Model->IsSearchResults()) DialogRequest.nativeSource_ = true;
    QSet<QString> FlatFolders;
    // 휴지통에서 꺼내는 항목은 꺼낸 뒤의 이름으로 보인다. 이름이 같은 항목은 서로 다른 이름을 받는다.
    const bool FromBin = Model->IsRecycleView();
    std::vector<hc::recycle::OutputName> Outputs;
    for (const auto& At : SelectedEntries(Model, Invocation.context_)) {
        const auto Entry = At.isValid() ? Model->GetFileInfo(At) : nsHC::TySpFileSource{};
        if (!Entry || !Entry->storageEntry_) continue;
        if (Model->IsSearchResults() && DialogRequest.names_.isEmpty())
            DialogRequest.source_ = QFileInfo(QString::fromStdString(Entry->storageEntry_->locator_.root_)).absolutePath();
        DialogRequest.names_.append(Model->IsSearchResults() && Id != "hc.file.rename" ? Model->GetFileFullPath(At) : Entry->Name_);
        if (FromBin) {
            DialogRequest.paths_.append(QString::fromStdString(Entry->storageEntry_->locator_.root_));
            Outputs.push_back({{}, Entry->Name_, Entry->storageEntry_->directory_});
        }
        if (DialogRequest.icons_.size() < hc::ui::FileOperationSummaryRows) {
            // 선택 요약 줄은 파일 목록과 같은 셸 아이콘을 쓴다(목록 행 크기로 이미 읽은 그림 — 디스크를 다시 읽지 않는다).
            const auto Decoration = At.data(Qt::DecorationRole);
            DialogRequest.icons_.append(Decoration.typeId() == QMetaType::QIcon ? Decoration.value<QIcon>() : QIcon(Decoration.value<QPixmap>()));
            DialogRequest.directories_.append(Entry->storageEntry_->directory_);
            if (hc::git::IsGit(Invocation.context_.location_))
                DialogRequest.sizes_.append(Entry->storageEntry_->directory_ ? QString{} :
                    QLocale().formattedDataSize(qint64(Entry->storageEntry_->size_), 2));
        }
        if (Id == "hc.file.copy" && Entry->storageEntry_->hints_.contains("git.path")) {
            if (const auto Source = hc::git::ParseLocation(Entry->storageEntry_->locator_); Source && Source->path_.contains('/'))
                FlatFolders.insert(QString::fromUtf8(Source->path_.left(Source->path_.lastIndexOf('/'))));
        }
        if (Model->IsFlatListing() && (Id == "hc.file.copy" || Id == "hc.file.move")) {
            const auto Relative = hc::flat::RelativeParent(Model->FlatBase(), QString::fromStdString(Entry->storageEntry_->locator_.root_));
            if (!Relative.isEmpty()) FlatFolders.insert(Relative.toCaseFolded());
        }
    }
    DialogRequest.flatFolders_ = int(FlatFolders.size());
    if (Model->GetRoot() && Model->GetRoot()->property("hc.git.changed").toBool() && Invocation.context_.selectionManifest_)
        DialogRequest.flatFolders_ = qMax(1, DialogRequest.flatFolders_);
    if (FromBin && !Outputs.empty()) {
        hc::recycle::MakeUnique(Outputs);
        int Renamed = 0;
        for (std::size_t At = 0; At < Outputs.size(); ++At) {
            Renamed += DialogRequest.names_[qsizetype(At)] != Outputs[At].name_;
            DialogRequest.names_[qsizetype(At)] = Outputs[At].name_;
        }
        if (Renamed) DialogRequest.note_ = tr("이름이 같은 항목 %1개는 둘 다 남깁니다. 뒤의 항목 이름에 번호가 붙습니다.").arg(Renamed + 1);
        DialogRequest.sourceText_ = PanelOf(Model)->RecycleView().title_;
        // 원본 볼륨은 항목이 있는 드라이브다. "모든 드라이브" 에는 실제 폴더가 없다.
        DialogRequest.source_ = QDir::toNativeSeparators(QFileInfo(DialogRequest.paths_.front()).absolutePath());
        DialogRequest.nativeSource_ = true;
    }
    if (Id == "hc.file.delete") {
        hc::ui::FileOperationDialog Dialog(DialogRequest, mainWidget());
        if (Dialog.exec() != QDialog::Accepted) return;
        Invocation.parameters_["deleteMode"] = std::string(Dialog.Recycle() ? "recycle" : "permanent");
        Invocation.parameters_["allowReadOnly"] = Dialog.AllowReadOnly();
        Invocation.parameters_["confirmed"] = true;
    }
    if (Id != "hc.file.delete")
    {
        const bool NameOnly = Id == "hc.file.rename" || Id == "hc.file.mkdir";
        auto Destination = Invocation.context_.location_;
        if (Model->IsSearchResults()) {
            const auto Native = QDir::toNativeSeparators(DialogRequest.source_);
            Destination = {Native.startsWith("\\\\") ? LocatorKind::Smb : LocatorKind::Local, Native.toStdString()};
        }
        std::string DestinationTab;
        // 처음 값이 없으면 폴더를 묻는다.
        bool Ask = false;
        if (const auto* Set = panels(); !NameOnly && Set) {
            const auto* From = PanelOf(Model);
            const auto* Other = Set->Target(From);
            if (auto* Target = targetFolder(Model)) {
                Destination = Target->GetRoot()->ReadLocation(Target->GetCurrentPathWithRoot());
                DestinationTab = Target->property("hc.tabId").toString().toStdString();
                if (const auto* Mode = solo(); Mode && Mode->IsHidden(Other)) DialogRequest.hiddenNote_ = tr("숨은 %1의 폴더입니다").arg(Set->DisplayName(Other));
                else if (Set->Count() > 2) DialogRequest.hiddenNote_ = tr("대상: %1").arg(Set->DisplayName(Other));
            }
            else Ask = Set->Count() != 2;
            if (Ask && Destination.kind_ != LocatorKind::Local && Destination.kind_ != LocatorKind::Smb) {
                // 압축 파일이나 서버에서 꺼낼 곳은 이 PC의 폴더로 묻는다.
                const auto Near = QDir::toNativeSeparators(Destination.kind_ == LocatorKind::Archive && SourcePc.isEmpty()
                    ? QFileInfo(QString::fromStdString(Destination.root_)).absolutePath() : QDir::homePath());
                Destination = {Near.startsWith("\\\\") ? LocatorKind::Smb : LocatorKind::Local, Near.toStdString()};
            }
            if (Set->Count() > 2)
                for (auto* Panel : Set->Panels())
                    if (auto* Folder = Panel == From || Panel == Other ? nullptr : Panel->FolderModel(); Folder && Folder->GetRoot() && !Folder->IsSearchResults())
                        if (const auto At = Folder->WorkspaceLocation(); At.kind_ == LocatorKind::Local || At.kind_ == LocatorKind::Smb) DialogRequest.panels_.append(QString::fromStdString(At.root_));
        }
        // 패널 선택과 별개로 직접 입력한 경로는 원본의 폴더를 기준으로 해석한다.
        const bool PickPanel = !NameOnly && ui().workspaces_ && panels() && panels()->Count() >= 3;
        if (PickPanel) {
            Destination = {LocatorKind::Local, QDir::homePath().toStdString()};
            DestinationTab.clear();
        }
        if (hc::git::IsGit(Destination)) { statusMessage(tr("커밋 폴더는 읽기 전용입니다. 다른 대상 폴더를 선택하십시오.")); return; }
        const bool Archive = Destination.kind_ == LocatorKind::Archive;
        DialogRequest.copyEngine_ = Invocation.context_.location_.kind_ != LocatorKind::Archive || Id == "hc.file.copy";
        DialogRequest.archiveTarget_ = Archive;
        // 다른 PC의 압축 파일은 안쪽 위치를 '/' 없이 적는다. 창에서는 내 PC의 압축 파일처럼 맨 위부터 적는다.
        const auto InArchive = [&] {
            const auto Entry = QString::fromStdString(Destination.nesting_.back().entry_);
            return Entry.startsWith('/') ? Entry : '/' + Entry;
        };
        auto Default = Archive ? InArchive() : QString::fromStdString(Destination.root_);
        const bool ToPeer = hc::remote::panel::IsPeer(Destination);
        if (NameOnly || Archive) if (const auto Reason = hc::remote::panel::ReadOnlyReason(Destination); !Reason.isEmpty()) {
            hc::ui::MessageDialog::information(mainWidget(), tr("파일 작업을 시작할 수 없습니다"), Reason); return;
        }
        if (ToPeer && !Archive) Default = hc::remote::panel::Label(Destination, {}, true);
        const bool ChoosePc = !NameOnly && !Archive && (ToPeer || Destination.kind_ == LocatorKind::Local || Destination.kind_ == LocatorKind::Smb);
        if (ChoosePc) DialogRequest.resolve_ = hc::remote::panel::DestinationResolver(Invocation.context_.location_, Destination);
        else if (!ToPeer || Archive) DialogRequest.computer_.clear();
        if (NameOnly) Default = Id == "hc.file.mkdir" ? tr("새 폴더") : DialogRequest.names_.value(0);
        DialogRequest.initialValue_ = Default;
        DialogRequest.relativeBase_ = FromBin ? Default : DialogRequest.nativeSource_ ? DialogRequest.source_
            : Invocation.context_.location_.kind_ == LocatorKind::Archive && SourcePc.isEmpty() ? QFileInfo(DialogRequest.source_).absolutePath() : Default;
        if (ChoosePc && !SourcePc.isEmpty()) DialogRequest.relativeBase_ = hc::remote::panel::FolderOnPc(Invocation.context_.location_);
        if (Ask) DialogRequest.initialValue_.clear();
        DialogRequest.nativeDestination_ = ChoosePc || (Destination.kind_ == LocatorKind::Local || Destination.kind_ == LocatorKind::Smb);
        DialogRequest.providerKey_ = Destination.kind_ == LocatorKind::Local ? "local" : Destination.kind_ == LocatorKind::Smb ? "smb" : "";
        if (PickPanel) FillCopyTargets(DialogRequest, PanelOf(Model));
        hc::ui::FileOperationDialog Dialog(DialogRequest, mainWidget());
        hc::ui::GitCopyDialog::SetDefaultConflict(Dialog);
        if (Dialog.exec() != QDialog::Accepted) return;
        const auto Input = Dialog.Input();
        const auto Choices = hc::ui::GitCopyDialog::Read(Dialog);
        if (!Choices.date_.isEmpty()) {
            Invocation.parameters_["gitDate"] = Choices.date_.toStdString();
            Invocation.parameters_["gitFiltered"] = Choices.filtered_;
        }
        Invocation.parameters_["createParents"] = Choices.parents_;
        if (!NameOnly) Invocation.parameters_["background"] = Choices.background_;
        if (!NameOnly && Dialog.CopyEngine()) {
            Invocation.parameters_["copyMetadata"] = Dialog.PreserveMetadata(); Invocation.parameters_["copyVerify"] = Dialog.VerifyCopy();
            Invocation.parameters_["copyAcl"] = Dialog.CopyAcl(); Invocation.parameters_["copyStreams"] = Dialog.CopyStreams();
            Invocation.parameters_["copyPattern"] = Dialog.IncludePattern().toStdString(); Invocation.parameters_["copySpeed"] = std::int64_t(Dialog.SpeedLimit());
        }
        Invocation.parameters_["targetIsName"] = Choices.rename_;
        Invocation.parameters_["openCreated"] = Dialog.OpenCreatedFolder();
        if (DialogRequest.flatFolders_ > 0) {
            Invocation.parameters_["keepStructure"] = Dialog.KeepStructure();
            if (!Dialog.KeepStructure() && hc::git::IsGit(Invocation.context_.location_)) {
                QSet<QString> Names;
                for (const auto& Name : DialogRequest.names_) {
                    const auto Key = Name.toCaseFolded();
                    if (Names.contains(Key)) {
                        hc::ui::MessageDialog::information(mainWidget(), tr("같은 이름의 파일이 있습니다"),
                            tr("한 폴더에 같은 이름의 파일을 둘 수 없습니다. 폴더 구조 유지를 선택하십시오."));
                        return;
                    }
                    Names.insert(Key);
                }
            }
        }

        if (!NameOnly) Invocation.parameters_["conflict"] = Choices.conflict_.toStdString();
        if (!Dialog.TargetPanel().isEmpty()) {
            // 이동 중인 탭을 다시 읽으면 확인한 폴더와 실제 쓰는 곳이 달라질 수 있다.
            Invocation.parameters_["destination"] = Dialog.TargetLocation();
            Invocation.parameters_["destinationLocation"] = Dialog.TargetLocation();
        } else if (ChoosePc) {
            const auto Chosen = Dialog.Destination();
            if (Chosen.path_.isEmpty() || !Chosen.error_.isEmpty()) return;
            if (!Chosen.id_.isEmpty()) {
                const auto Target = hc::remote::panel::OnPc(Chosen.id_, Chosen.path_);
                if (!Target) return;
                Invocation.parameters_["destination"] = Serialize(*Target);
            } else {
                Invocation.parameters_["destination"] = QDir::toNativeSeparators(Chosen.path_).toStdString();
                Invocation.parameters_["recentProvider"] = std::string(Chosen.path_.startsWith("//") ? "smb" : "local");
            }
        }
        else if (Destination.kind_ == LocatorKind::Plugin && hc::remote::panel::IsRemote(Destination))
        {
            namespace R = hc::remote::panel;
            const auto Section = hc::settings::AppSettings().CommittedObject()["connections"].toObject();
            const auto Codec = R::Charset(R::Profile(Section, R::Id(Destination)));
            std::optional<Locator> Target;
            if (NameOnly) {
                if (auto Bytes = hc::remote::NameBytes(Input, Codec)) Target = hc::remote::Child(Destination, *Bytes);
            } else {
                const auto Prefix = R::Path(Destination).section('/', 0, 2);
                const auto Path = Input.startsWith('/') ? Prefix + Input : Input;
                Target = ToPeer && !R::IsRemote(Path) ? R::PcPath(Path, R::Id(Destination)) : R::ParsePath(Path, Codec);
                Invocation.parameters_["destinationTab"] = DestinationTab;
                Invocation.parameters_["destinationLocation"] = Serialize(Destination);
            }
            if (!Target || Target->kind_ != LocatorKind::Plugin || R::Id(*Target) != R::Id(Destination)
                || R::Path(Destination).section('/', 0, 0) != R::Path(*Target).section('/', 0, 0)) {
                if (auto* Window = qobject_cast<QMainWindow*>(mainWidget().data()))
                    Window->statusBar()->showMessage(ToPeer && !NameOnly ? tr("%1의 폴더를 ‘%1 D:\\폴더’처럼 입력하세요.").arg(R::PcLabel(R::Id(Destination)))
                        : tr("같은 연결의 폴더 또는 올바른 파일 이름을 입력하세요."), 6000);
                return;
            }
            Invocation.parameters_["destination"] = Serialize(*Target);
        }
        else if (Destination.kind_ == LocatorKind::Plugin)
        {
            auto Target = Destination;
            auto Path = QDir::toNativeSeparators(Input);
            const auto PrefixEnd = Destination.root_.find('\\');
            const auto Prefix = QString::fromStdString(Destination.root_.substr(0, PrefixEnd));
            if (NameOnly)
            {
                if (Path.contains('\\') || Path.contains(':') || Path == "." || Path == ".." || Path.contains(QChar::Null)) return;
                Target.root_ += (Target.root_.ends_with('\\') ? "" : "\\") + Path.toStdString();
            }
            else
            {
                if (Path.startsWith('\\')) Path = Prefix + Path;
                if (!Path.startsWith(Prefix + "\\")) return;
                Target.root_ = Path.toStdString();
                Invocation.parameters_["destinationTab"] = DestinationTab;
                Invocation.parameters_["destinationLocation"] = Serialize(Destination);
            }
            Invocation.parameters_["destination"] = Serialize(Target);
        }
        else if (Archive)
        {
            auto Target = Destination;
            const auto Base = InArchive();
            const auto Internal = QDir::fromNativeSeparators(Input);
            Target.nesting_.back().entry_ = QDir::cleanPath(Internal.startsWith('/') ? Internal : QDir(Base).filePath(Internal)).toStdString();
            Invocation.parameters_["destination"] = Serialize(Target);
            if (!NameOnly)
            {
                Invocation.parameters_["destinationTab"] = DestinationTab;
                Invocation.parameters_["destinationLocation"] = Serialize(Destination);
            }
        }
        else Invocation.parameters_["destination"] = Dialog.ResolvedTarget().toStdString();
    }
    submitFileInvocation(std::move(Invocation), Id);
}

void CommandUiBridge::submitFileInvocation(CommandInvocation Invocation, const QString& Id)
{
    // Submission itself can fail before a job/progress window exists. Keep the
    // result visible after the confirmation dialog has closed.
    const auto Correlation = Invocation.correlationId_;
    auto Future = std::make_shared<Task<CommandOutcome>>(DispatchInvocation(std::move(Invocation)));
    auto* Poll = new QTimer(this); Poll->setInterval(15);
    connect(Poll, &QTimer::timeout, this, [this, Poll, Future, Id, Correlation, Origin = CaptureOrigin()] {
        CommandScope Frame(*this, {NotifyAt(Origin)});
        if (Future->wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
        const auto Result = Future->get(); Poll->stop(); Poll->deleteLater();
        if (!Result.HasValue()) pendingCompletions_.erase(Correlation);
        if (!Result.HasValue() && mainWidget()) {
            auto* Error = new hc::ui::MessageDialog(QMessageBox::Warning, tr("파일 작업을 시작할 수 없습니다"),
                hc::ui::ErrorText(Result.Failure()), QMessageBox::Ok, mainWidget());
            Error->setObjectName("hc.operation.submitError"); Error->setAttribute(Qt::WA_DeleteOnClose);
            if (Id == "hc.file.copy" || Id == "hc.file.move")
                statusMessage((Id == "hc.file.copy" ? tr("복사를 시작하지 못했습니다. ") : tr("이동을 시작하지 못했습니다. "))
                              + hc::ui::ErrorText(Result.Failure()), 8000);
            // 오류 화면(Carbon 시안 결정 8): 무엇이 · 왜 · 영향, 코드 · 명령은 접힌 세부 정보에만.
            const auto Verb = Id == "hc.file.copy" ? tr("복사") : Id == "hc.file.move" ? tr("이동") : Id == "hc.file.delete" ? tr("삭제")
                : Id == "hc.file.rename" ? tr("이름 변경") : Id == "hc.file.mkdir" ? tr("새 폴더") : tr("파일");
            auto Screen = hc::ui::DescribeFileJobScreen(hc::ui::DescribeError(Result.Failure()), Verb, {}, 1, QString(), 0, false, false);
            Screen.title_ = tr("%1 작업을 시작하지 못했습니다").arg(Verb);
            Screen.impact_ = tr("아무것도 바뀌지 않았습니다.");
            Screen.details_ += (Screen.details_.isEmpty() ? QString() : QStringLiteral("\n")) + tr("명령: %1").arg(Id);
            Error->SetErrorScreen(Screen, tr("파일 작업을 시작할 수 없습니다"));
            Error->open();
        }
    });
    Poll->start();
}

void CommandUiBridge::RenameTagFile(hc::tag::TagView* Tags, const QModelIndex& Index, const QString& Name)
{
    submitInlineRename(Index, Name, [Guard = QPointer<hc::tag::TagView>(Tags)](hc::ui::InlineRenameResult Result) {
        if (Guard) Guard->FinishRename(Result);
    });
}

void CommandUiBridge::submitInlineRename(const QModelIndex& Index, const QString& Name, std::function<void(hc::ui::InlineRenameResult)> Completion)
{
    const auto Error = hc::filetools::NameError(Name);
    if (!Error.isEmpty()) {
        if (auto* Window = qobject_cast<QMainWindow*>(mainWidget().data())) Window->statusBar()->showMessage(Error, 6000);
        Completion(hc::ui::InlineRenameResult::Failed); return;
    }
    CommandInvocation Invocation;
    Invocation.id_ = "hc.file.rename"; Invocation.source_ = "inline";
    Invocation.permissions_.insert("file-write"); Invocation.context_ = captureFiles(Index, true);
    Invocation.correlationId_ = QUuid::createUuid().toString(QUuid::Id128).toStdString();
    if (archiveChanging(Invocation.context_.location_)) { Completion(hc::ui::InlineRenameResult::Failed); return; }
    auto Destination = Invocation.context_.location_;
    if (Destination.kind_ == LocatorKind::Plugin && hc::remote::panel::IsRemote(Destination)) {
        namespace R = hc::remote::panel;
        const auto Section = hc::settings::AppSettings().CommittedObject()["connections"].toObject();
        const auto Bytes = hc::remote::NameBytes(Name, R::Charset(R::Profile(Section, R::Id(Destination))));
        const auto Target = Bytes ? hc::remote::Child(Destination, *Bytes) : std::nullopt;
        if (!Target) { Completion(hc::ui::InlineRenameResult::Failed); return; }
        Destination = *Target;
    } else if (Destination.kind_ == LocatorKind::Plugin)
        Destination.root_ += (Destination.root_.ends_with('\\') ? "" : "\\") + Name.toStdString();
    else if (Destination.kind_ == LocatorKind::Archive && !Destination.nesting_.empty())
        Destination.nesting_.back().entry_ = QDir(QString::fromStdString(Destination.nesting_.back().entry_)).filePath(Name).toStdString();
    else Destination.root_ = QDir(QString::fromStdString(Destination.root_)).filePath(Name).toStdString();
    Invocation.parameters_["destination"] = Serialize(Destination);
    const auto Correlation = Invocation.correlationId_;
    if (auto* Model = qobject_cast<const CFSModel*>(Index.model())) {
        if (auto UpdateOrder = const_cast<CFSModel*>(Model)->TrackInlineRename(Index, Destination))
            Completion = [UpdateOrder = std::move(UpdateOrder), Done = std::move(Completion)](hc::ui::InlineRenameResult Result) {
                if (Result != hc::ui::InlineRenameResult::Detached) UpdateOrder(Result == hc::ui::InlineRenameResult::Completed);
                Done(Result);
            };
    }
    inlineRenameCompletions_[Correlation] = std::move(Completion);
    auto Future = std::make_shared<Task<CommandOutcome>>(DispatchInvocation(std::move(Invocation)));
    auto* Poll = new QTimer(this); Poll->setInterval(10);
    const auto Archive = Destination.kind_ == LocatorKind::Archive
        ? QPointer<CFSModel>(const_cast<CFSModel*>(qobject_cast<const CFSModel*>(Index.model()))) : QPointer<CFSModel>();
    const auto Key = [&](const QModelIndex& At) {
        const auto Entry = Archive ? Archive->GetFileInfo(At) : nsHC::TySpFileSource{};
        return Entry && Entry->storageEntry_ ? hc::workspace::SelectionKey(*Entry->storageEntry_) : QString();
    };
    connect(Poll, &QTimer::timeout, this, [this, Poll, Future, Correlation, Archive, From = Key(Index), Name, Origin = CaptureOrigin()] {
        CommandScope Frame(*this, {NotifyAt(Origin)});
        if (Future->wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
        auto Result = Future->get(); Poll->stop(); Poll->deleteLater();
        if (Archive && Result.HasValue() && !Result.Value().jobId_.empty()) followInlineRename(Archive, Result.Value().jobId_, Correlation, From, Name);
        if (!Result.HasValue()) {
            if (auto* Window = qobject_cast<QMainWindow*>(mainWidget().data()))
                Window->statusBar()->showMessage(tr("이름을 변경할 수 없습니다: %1").arg(hc::ui::ErrorText(Result.Failure())), 8000);
        }
        if (!Result.HasValue() || Result.Value().jobId_.empty()) {
            if (auto It = inlineRenameCompletions_.find(Correlation); It != inlineRenameCompletions_.end()) {
                auto Done = std::move(It->second); inlineRenameCompletions_.erase(It); Done(hc::ui::InlineRenameResult::Failed);
            }
        }
    });
    Poll->start();
}

bool CommandUiBridge::archiveChanging(const Locator& At)
{
    if (At.kind_ != LocatorKind::Archive || At.nesting_.empty()) return false;
    for (const auto& Snapshot : fileJobs_->Scheduler().Snapshots()) {
        if (hc::operations::IsTerminal(Snapshot.state_) || !hc::jobs::IsArchiveChange(Snapshot.metadata_.kind_)) continue;
        const auto Found = affectedLocations_.find(Snapshot.id_);
        if (Found == affectedLocations_.end() || std::ranges::none_of(Found->second, [&](const auto& Place) {
            return Place.kind_ == LocatorKind::Archive && !Place.nesting_.empty() && SameArchiveContainer(Place, At); })) continue;
        if (auto* Window = qobject_cast<QMainWindow*>(mainWidget().data()))
            Window->statusBar()->showMessage(tr("이 압축 파일을 변경하는 작업이 진행 중입니다. 끝난 뒤 다시 시도하세요."), 6000);
        return true;
    }
    return false;
}

void CommandUiBridge::followInlineRename(CFSModel* Model, const std::string& Id, const std::string& Correlation, const QString& From, const QString& To)
{
    auto* Timer = new QTimer(this); Timer->setInterval(100);
    QElapsedTimer Elapsed; Elapsed.start();
    connect(Timer, &QTimer::timeout, this, [this, Timer, Elapsed, Id, Correlation, From, To, Detached = false, Model = QPointer<CFSModel>(Model),
        Panel = QPointer<CmpPanel>(PanelOf(Model)), Path = Model->GetCurrentPathWithRoot()]() mutable {
        const auto Owner = QString::fromStdString(Id);
        const auto Snapshot = fileJobs_->Scheduler().Snapshot(Id);
        if (!Panel || !Snapshot.HasValue() || hc::operations::IsTerminal(Snapshot.Value().state_)) {
            if (Panel) Panel->ShowJobProgress(Owner, nullptr);
            Timer->stop(); Timer->deleteLater(); return;
        }
        // Short changes finish in the name field, as in an ordinary folder.
        if (Elapsed.elapsed() < 400) return;
        if (!std::exchange(Detached, true))
            if (const auto Found = inlineRenameCompletions_.find(Correlation); Found != inlineRenameCompletions_.end())
                { const auto Completion = Found->second; Completion(hc::ui::InlineRenameResult::Detached); }
        // Another tab or folder keeps its own status text.
        if (!Model || PanelModel(Panel) != Model || Model->GetCurrentPathWithRoot() != Path) { Panel->ShowJobProgress(Owner, nullptr); return; }
        // The cursor follows the new name unless the user has moved it meanwhile.
        const auto View = qobject_cast<CGridView*>(Panel->GetFocusView(Panel->CurrentTabIndex()));
        if (View && !From.isEmpty() && View->CaptureFocus() == From)
            createdFileFocus_[Id] = {Model->property("hc.tabId").toString().toStdString(), Model->WorkspaceLocation(), Model, To, false};
        else createdFileFocus_.erase(Id);
        const auto Line = hc::jobs::DescribeJobProgress(Snapshot.Value(), tr("이름 변경 중"));
        Panel->ShowJobProgress(Owner, &Line, [this, Id] { fileJobs_->Scheduler().Cancel(Id); });
    });
    Timer->start();
}

bool CommandUiBridge::ownsFileClipboard() const
{
    const auto* Mime = QApplication::clipboard()->mimeData();
    return !clipboardToken_.isEmpty() && Mime && (clipboardExternal_ ? NativeClipboardToken(Mime) == clipboardToken_
        : Mime->data("application/x-hypercommander-files") == clipboardToken_);
}

void CommandUiBridge::updateClipboard()
{
    if (HasFileClipboard() && ownsFileClipboard()) { refreshActionState(); return; }
    jobSelections_.erase("clipboard");
    clipboardImportStop_.request_stop(); clipboardImportStop_ = std::stop_source{};
    const auto Generation = ++clipboardGeneration_;
    clipboard_.reset(); clipboardToken_.clear(); clipboardLocations_.clear(); clipboardRemote_.clear(); cutKeys_.clear(); cutRoot_.clear();
    clipboardExternal_ = false; clipboardImporting_ = false;
    refreshClipboardVisuals(); refreshActionState();
    const auto* Mime = QApplication::clipboard()->mimeData();
    const auto Token = NativeClipboardToken(Mime);
    if (Token.isEmpty()) return;
    if (Mime->hasFormat(hc::remote::LocationMime)) {
        clipboardRemote_ = hc::remote::DecodeLocations(Mime->data(hc::remote::LocationMime));
        clipboardToken_ = Token; clipboardExternal_ = true;
        refreshActionState(); return;
    }
    const auto Urls = Mime->urls();
    const auto Effect = Mime->data("application/x-qt-windows-mime;value=\"Preferred DropEffect\"");
    const bool Cut = Effect == QByteArray("\x02\0\0\0", 4);
    clipboardToken_ = Token; clipboardExternal_ = true; clipboardImporting_ = true;
    OperationContext Context; Context.stopToken_ = clipboardImportStop_.get_token();
    using ClipboardResult = Result<hc::operations::FileOperationRequest>;
    auto* Watcher = new QFutureWatcher<ClipboardResult>(this);
    connect(Watcher, &QFutureWatcher<ClipboardResult>::finished, this, [this, Watcher, Generation, Cut, Origin = CaptureOrigin()] {
        CommandScope Frame(*this, Origin);
        auto Loaded = Watcher->result(); Watcher->deleteLater();
        if (!Current()) return;
        if (Generation != clipboardGeneration_ || !clipboardImporting_ || !ownsFileClipboard()) return;
        clipboardImporting_ = false;
        if (!Loaded.HasValue()) {
            clipboardToken_.clear(); clipboardExternal_ = false;
            if (auto* Window = qobject_cast<QMainWindow*>(mainWidget().data()))
                Window->statusBar()->showMessage(tr("클립보드 파일을 확인할 수 없습니다: %1").arg(hc::ui::ErrorText(Loaded.Failure())), 6000);
            refreshActionState(); return;
        }
        clipboard_ = std::move(Loaded.Value());
        for (const auto& Source : clipboard_->sources_) {
            if (Cut) cutKeys_.insert(hc::workspace::SelectionKey(Source.entry_));
            auto Parent = Source.entry_.locator_; Parent.root_ = QFileInfo(QString::fromStdString(Parent.root_)).absolutePath().toStdString();
            clipboardLocations_.push_back(std::move(Parent));
        }
        refreshClipboardVisuals(); refreshActionState();
    });
    // Resolve the native clipboard's immutable URL list away from the GUI thread.
    // A generation and stop token prevent a replaced/cancelled import from returning.
    Watcher->setFuture(QtConcurrent::run([Urls, Cut, Context]() -> ClipboardResult {
        return NativeFileRequest(Urls, Cut, Context);
    }));
}

std::function<void()> CommandUiBridge::DragSelection(CGridView* View, const QStringList& Paths) const
{
    namespace R = hc::remote::panel;
    const auto PathKey = [](const QString& Path) { return QDir::cleanPath(QDir::fromNativeSeparators(Path)).toCaseFolded(); };
    QSet<QString> SourcePaths;
    for (const auto& Path : Paths) SourcePaths.insert(R::IsRemote(Path) || hc::git::IsGit(Path) ? Path : PathKey(Path));
    // 탐색기 등 바깥에서 끌어온 경우에만 받은 창의 목록을 살핀다.
    const auto Views = View ? QList<CGridView*>{View} : mainWidget()->findChildren<CGridView*>();
    std::vector<std::function<void()>> Selections;
    for (auto* Grid : Views) if (auto* Model = qobject_cast<CFSModel*>(Grid->BaseModel())) {
        CommandContext Context; Context.tabId_ = Model->property("hc.tabId").toString().toStdString();
        for (const auto& Index : Grid->SelectedSourceIndexes()) {
            const auto Entry = Model->GetFileInfo(Index);
            if (Entry && Entry->storageEntry_ && SourcePaths.contains(R::IsRemote(Entry->storageEntry_->locator_) || hc::git::IsGit(Entry->storageEntry_->locator_)
                ? R::StoredPath(Entry->storageEntry_->locator_) : PathKey(Model->GetFileFullPath(Index))))
                Context.selection_.push_back(Entry->storageEntry_->id_);
        }
        if (!Context.selection_.empty())
            if (auto Done = captureSelectionRemoval(Context)) Selections.push_back(std::move(Done));
    }
    // 내부에서 표시 없이 끌면 비어 있는 콜백을 넘긴다. 외부에서 온 것으로 오인하지 않는다.
    return [Selections = std::move(Selections)] { for (const auto& Done : Selections) Done(); };
}

void CommandUiBridge::DropFiles(const QStringList& Paths, const QString& Destination, Qt::DropAction Action,
                                std::vector<hc::operations::OperationSource> RemoteSources, std::function<void()> RemoveSelection)
{
    using namespace hc::operations;
    namespace R = hc::remote::panel;
    if (hc::git::IsGit(Destination)) return;
    if (std::any_of(RemoteSources.begin(), RemoteSources.end(), [](const auto& Source) { return hc::git::IsGit(Source.entry_.locator_); })
        && Action != Qt::CopyAction) return;
    const bool Remote = R::IsRemote(Destination);
    std::optional<Locator> Inside;
    if (Destination.startsWith("hcl1"))
        if (auto Parsed = ParseLocator(Destination.toStdString()); Parsed.HasValue() && Parsed.Value().kind_ == LocatorKind::Archive) Inside = std::move(Parsed.Value());
    if (Paths.isEmpty() || Destination.contains(QChar::Null) || (!Remote && !Inside && !QDir::isAbsolutePath(Destination))
        || ((Remote || Inside || !RemoteSources.empty()) && Action == Qt::LinkAction)
        || (Action != Qt::CopyAction && Action != Qt::MoveAction && Action != Qt::LinkAction)) return;
    const auto Target = Remote ? Destination : QDir::toNativeSeparators(QDir::cleanPath(Destination));
    const auto Kind = Target.startsWith("\\\\?\\UNC\\", Qt::CaseInsensitive) || (Target.startsWith("\\\\") && !Target.startsWith("\\\\?\\"))
        ? LocatorKind::Smb : LocatorKind::Local;
    if (!Inside && hc::recycle::IsBinPath(Target)) { statusMessage(hc::ui::DescribeError(QStringLiteral("recycle-destination")).Summary()); return; }
    auto At = Inside.value_or(Locator{Kind, Target.toStdString()});
    std::shared_ptr<IWritableStorage> Writer;
    std::optional<ArchiveMoveEndpoint> Pack;
    if (Inside && !R::IsPeer(At)) {
        // 확인하는 동안 탭이 다른 곳으로 가도 놓은 압축 파일에 넣는다.
        Result<ArchiveMoveEndpoint> Found = Error{ErrorCategory::Unsupported, "archive-destination-not-open"};
        for (const auto* Model : mainWidget()->findChildren<CFSModel*>())
            if (!Found.HasValue() && Model->GetRoot() && SameArchiveContainer(Model->GetRoot()->ReadLocation("/"), At)) Found = ArchiveEndpoint(Model);
        if (!Found.HasValue()) { hc::ui::MessageDialog::warning(mainWidget(), tr("끌어다 놓기"), hc::ui::ErrorText(Found.Failure())); return; }
        Pack = std::move(Found.Value());
    }
    if (Remote) {
        const auto Profiles = hc::settings::AppSettings().CommittedObject()["connections"].toObject();
        auto Parsed = R::ParsePath(Target, R::Charset(R::Profile(Profiles, Target.section('/', 2, 2))));
        if (!Parsed || Parsed->kind_ != LocatorKind::Plugin) return;
        At = *Parsed;
        auto Route = R::Sessions::Shared().Route(At, Profiles);
        if (!Route.HasValue() || !Route.Value().writer_) return;
        Writer = Route.Value().writer_;
    }

    if (!RemoveSelection && mainWidget()) RemoveSelection = DragSelection(nullptr, Paths);
    if (Action == Qt::LinkAction) {
        PreparedJob Job; Job.request_.maxRetries_ = 0;
        for (const auto& Path : Paths) {
            auto Output = At;
            Output.root_ = ShortcutDropTask::targetPath(Target, QFileInfo(Path).fileName()).toStdString();
            Job.request_.resourceLanes_.push_back(FileOperationLane(Output));
            Job.request_.readLanes_.push_back(FileOperationLane({LocatorKind::Local, Path.toStdString()}));
        }
        Job.request_.metadata_.source_ = Paths.front().toStdString(); Job.request_.metadata_.destination_ = At.root_;
        Job.task_ = std::make_unique<ShortcutDropTask>(Paths, Target);
        auto Started = fileJobs_->Submit(std::move(Job), tr("바로 가기 만들기"));
        if (Started.HasValue()) { affectedLocations_[Started.Value().id_] = {At}; jobSelections_[Started.Value().id_] = RemoveSelection; }
        else hc::ui::MessageDialog::warning(mainWidget(), tr("끌어다 놓기"), hc::ui::ErrorText(Started.Failure()));
        return;
    }
    const auto Options = hc::settings::AppSettings().Read(hc::settings::Section::Options).toObject();
    QList<QUrl> Urls;
    if (RemoteSources.empty()) for (const auto& Path : Paths) {
        if (R::IsRemote(Path) || hc::git::IsGit(Path)) return;
        Urls.append(QUrl::fromLocalFile(Path));
    }
    using ImportResult = Result<FileOperationRequest>;
    auto* Watcher = new QFutureWatcher<ImportResult>(this);
    connect(Watcher, &QFutureWatcher<ImportResult>::finished, this, [this, Watcher, At, Options, RemoveSelection, Writer, Pack, Origin = CaptureOrigin()] {
        CommandScope Frame(*this, {NotifyAt(Origin)});
        auto Loaded = Watcher->result(); Watcher->deleteLater();
        if (!Loaded.HasValue()) { hc::ui::MessageDialog::warning(mainWidget(), tr("끌어다 놓기"), tr("파일을 확인할 수 없습니다: %1").arg(hc::ui::ErrorText(Loaded.Failure()))); return; }
        auto Request = std::move(Loaded.Value()); Request.destination_ = At;
        const bool Packing = At.kind_ == LocatorKind::Archive;
        if (!Packing) Request.destinationWriter_ = Writer ? Writer : MakeNativeWritableStorage(At.kind_, MakeNativeReadProvider(At.kind_));
        Request.copyOptions_.metadata_ = Options["copyMetadata"].toBool(hc::defaults::DefaultValue("options/copyMetadata").toBool()); Request.copyOptions_.verify_ = Options["copyVerify"].toBool(hc::defaults::DefaultValue("options/copyVerify").toBool());
        Request.copyOptions_.acl_ = Options["copyAcl"].toBool(hc::defaults::DefaultValue("options/copyAcl").toBool()); Request.copyOptions_.streams_ = Options["copyStreams"].toBool(hc::defaults::DefaultValue("options/copyStreams").toBool());
        Request.bytesPerSecondLimit_ = quint64(qBound(0, Options["copySpeedMiB"].toInt(hc::defaults::DefaultValue("options/copySpeedMiB").toInt()), 1048576)) * 1024 * 1024;
        std::vector<Locator> Affected{At};
        for (const auto& Source : Request.sources_) {
            if (hc::git::IsGit(Source.entry_.locator_)) continue;
            if (R::IsRemote(Source.entry_.locator_)) {
                if (auto Parent = R::Up(Source.entry_.locator_)) Affected.push_back(*Parent);
                continue;
            }
            auto Parent = Source.entry_.locator_; Parent.root_ = QFileInfo(QString::fromStdString(Parent.root_)).absolutePath().toStdString(); Affected.push_back(std::move(Parent));
        }
        const auto Submitted = [&](const std::string& Id) { affectedLocations_[Id] = Affected; jobSelections_[Id] = RemoveSelection; };
        const auto Ready = GitPanel::ConfigureCopy(mainWidget(), Request);
        if (!Ready.HasValue()) { statusMessage(hc::ui::ErrorText(Ready.Failure())); return; }
        if (!Ready.Value()) return;
        auto Started = Packing ? addToArchive(std::move(Request), Pack, {}, Submitted) : fileJobs_->Submit(std::move(Request), OperationContext{});
        if (!Started.HasValue()) hc::ui::MessageDialog::warning(mainWidget(), tr("끌어다 놓기"), hc::ui::ErrorText(Started.Failure()));
        else if (!Packing) Submitted(Started.Value().id_);
    });
    // Resolve immutable source paths away from the GUI thread; navigation and
    // clipboard changes during import must not redirect this drop.
    Watcher->setFuture(QtConcurrent::run([Urls, Action, Sources = std::move(RemoteSources)]() mutable -> ImportResult {
        if (Sources.empty()) return NativeFileRequest(Urls, Action == Qt::MoveAction, {});
        FileOperationRequest Request;
        Request.sources_ = std::move(Sources);
        Request.operation_ = Action == Qt::MoveAction ? hc::operations::FileOperation::Move : hc::operations::FileOperation::Copy;
        return Request;
    }));
}

void CommandUiBridge::DropToBin(const QStringList& Paths, CFSModel* Bin)
{
    auto* Panel = Bin ? PanelOf(Bin) : nullptr;
    if (!Panel || PanelModel(Panel) != Bin) return;
    // 끌어온 프로그램은 놓는 동안 멈춰 있다. 대화상자는 끌기가 끝난 뒤에 연다.
    QTimer::singleShot(0, this, [this, Paths, Panel = QPointer<CmpPanel>(Panel), Model = QPointer<CFSModel>(Bin)] {
        if (!Panel || !Model || PanelModel(Panel) != Model || !Model->IsRecycleView()) return;
        RunFrom(Panel, [&](CommandWindow* Owner) { if (Owner->recycle_) Owner->recycle_->Drop(Panel, Paths); });
    });
}

void CommandUiBridge::refreshClipboardVisuals()
{
    for (auto* Model : openModels()) Model->SetClipboardCut(cutKeys_, cutRoot_);
}

void CommandUiBridge::ShowColumnSettings(CGridView* View, const QUuid& FlatProfile)
{
    if (!View) return;
    QMainOpts Settings(mainWidget()); Settings.SetListView(View); Settings.ShowListSettingsPage(FlatProfile); Settings.exec();
}

bool CommandUiBridge::CancelFlatListing()
{
    return activePanel() && !activePanel()->HasSystemToolView() && activePanel()->StopFlatEnumeration();
}

bool CommandUiBridge::CancelClipboard()
{
    if (!HasFileClipboard()) return false;
    jobSelections_.erase("clipboard");
    const bool Owned = ownsFileClipboard();
    clipboardImportStop_.request_stop(); ++clipboardGeneration_; clipboardImporting_ = false; clipboardExternal_ = false;
    clipboard_.reset(); clipboardToken_.clear(); cutKeys_.clear(); cutRoot_.clear(); clipboardLocations_.clear(); clipboardRemote_.clear();
    if (Owned) QApplication::clipboard()->clear();
    refreshClipboardVisuals(); refreshActionState();
    return true;
}

// 다른 PC의 파일은 붙여 넣을 때 확인한다. 클립보드가 바뀐 것만으로는 그 PC에 접속하지 않는다.
// PC마다 작업을 하나씩 만든다. 대상과 같은 PC의 파일은 그 PC가 스스로 복사할 수 있다.
Result<CommandOutcome> CommandUiBridge::pasteLocations(hc::operations::FileOperationRequest Target, const CommandInvocation& Invocation,
    std::optional<hc::operations::ArchiveMoveEndpoint> Pack)
{
    using hc::operations::FileOperationRequest;
    using Requests = Result<std::vector<FileOperationRequest>>;
    namespace R = hc::remote::panel;
    struct Group { hc::remote::StorageRoute route_; std::vector<Locator> files_; };
    std::map<QString, Group> Groups;
    QList<QUrl> Here;
    auto& Sessions = R::Sessions::Shared();
    Sessions.Ensure(hc::settings::Paths().directory_);
    for (const auto& Text : clipboardRemote_) {
        if (!R::IsRemote(Text)) { Here.append(QUrl::fromLocalFile(Text)); continue; }
        const auto At = hc::settings::PeerFolder(Text) ? hc::remote::Parse(Text) : std::nullopt;
        if (!At) return Error{ErrorCategory::InvalidRequest, "name.invalid"};
        auto& Owner = Groups[R::Id(*At)];
        if (!Owner.route_.reader_) {
            auto Route = Sessions.Route(*At, {});
            if (!Route.HasValue()) return Route.Failure();
            Owner.route_ = std::move(Route.Value());
        }
        Owner.files_.push_back(*At);
    }
    std::vector<Locator> Affected{Invocation.context_.location_};
    if (Target.destination_ != Invocation.context_.location_) Affected.push_back(Target.destination_);
    auto* Watcher = new QFutureWatcher<Requests>(this);
    connect(Watcher, &QFutureWatcher<Requests>::finished, this, [this, Watcher, Affected, Pack, Operation = Invocation.operation_, Origin = CaptureOrigin()] {
        CommandScope Frame(*this, {NotifyAt(Origin)});
        auto Loaded = Watcher->result(); Watcher->deleteLater();
        const auto Fail = [this](const Error& Reason) { hc::ui::MessageDialog::warning(mainWidget(), tr("붙여넣기"), hc::ui::ErrorText(Reason)); };
        if (!Loaded.HasValue()) return Fail(Loaded.Failure());
        const auto Submitted = [&](const std::string& Id) { affectedLocations_[Id] = Affected; };
        for (auto& Request : Loaded.Value()) {
            const bool Packing = Request.destination_.kind_ == LocatorKind::Archive;
            auto Started = Packing ? addToArchive(std::move(Request), Pack, Operation, Submitted) : fileJobs_->Submit(std::move(Request), Operation);
            if (!Started.HasValue()) return Fail(Started.Failure());
            if (!Packing) Submitted(Started.Value().id_);
        }
    });
    Watcher->setFuture(QtConcurrent::run([Target = std::move(Target), Groups = std::move(Groups), Here]() -> Requests {
        std::vector<FileOperationRequest> All;
        if (!Here.isEmpty()) {
            auto Local = NativeFileRequest(Here, false, {});
            if (!Local.HasValue()) return Local.Failure();
            All.push_back(Target);
            All.back().sources_ = std::move(Local.Value().sources_);
        }
        for (const auto& [Id, Owner] : Groups) {
            All.push_back(Target);
            for (const auto& File : Owner.files_) {
                auto Entry = Owner.route_.reader_->Resolve(File, {}).get();
                if (!Entry.HasValue()) return Entry.Failure();
                All.back().sources_.push_back({std::move(Entry.Value()), Owner.route_.reader_, Owner.route_.writer_});
            }
        }
        return All;
    }));
    statusMessage(tr("붙여넣을 파일을 확인하는 중…"), 4000);
    return CommandOutcome{};
}

Result<CommandOutcome> CommandUiBridge::executeClipboard(const CommandInvocation& Invocation, CFSModel* Model)
{
    using namespace hc::operations;
    const auto Text = [&Invocation](const char* Key, const char* Fallback) {
        const auto Found = Invocation.parameters_.find(Key);
        return Found != Invocation.parameters_.end() && std::holds_alternative<std::string>(Found->second)
            ? QString::fromStdString(std::get<std::string>(Found->second)) : QString::fromLatin1(Fallback);
    };
    if (Invocation.id_ == "hc.clipboard.copyPath") {
        // 경로 복사(설계 4.3절). 호환 탐색에서도 목록의 표시 경로를 쓴다. 여러 항목은 한 줄에 하나.
        if (!Model->CanUseSnapshot()) return Error{ErrorCategory::Unavailable, "navigation-in-progress"};
        if (Invocation.context_.location_ != Model->WorkspaceLocation()) return Error{ErrorCategory::StaleRevision, "navigation-context-changed"};
        const auto Format = Text("format", "full");
        if (Format != "full" && Format != "name" && Format != "parent" && Format != "stored") return Error{ErrorCategory::InvalidRequest, "copy-path-format-unknown"};
        QStringList Lines;
        const auto Add = [&](const QString& Path, const QString& Name) {
            if (const auto At = hc::git::ParseLocation(Path)) {
                const auto Parent = hc::git::ParentOf(*At);
                Lines << (Format == "name" ? Name : Format == "parent" && Parent ? hc::git::Address(*Parent) : Path);
                return;
            }
            if (hc::remote::panel::IsRemote(Path)) {
                const auto Location = hc::remote::panel::ParsePath(Path);
                if (!Location) return;
                const auto Parent = hc::remote::panel::Up(*Location);
                Lines << (Format == "name" ? Name : Format == "parent" && Parent ? hc::remote::panel::Path(*Parent) : Path);
                return;
            }
            if (const auto Shown = hc::wfx::DisplayPath(Path); !Shown.isEmpty()) {
                Lines << (Format == "name" ? Name : Format == "parent" ? Shown.left(std::max(Shown.lastIndexOf('\\'), Shown.indexOf('\\') + 1)) : Shown);
                return;
            }
            const auto Native = QDir::toNativeSeparators(Path);
            Lines << (Format == "name" ? Name : Format == "parent" ? QDir::toNativeSeparators(QFileInfo(Path).absolutePath()) : Native);
        };
        if (Text("scope", "selection") == "folder") {
            const auto Here = Model->WorkspaceLocation();
            if (const auto At = hc::git::ParseLocation(Here))
                Add(hc::git::Address(*At), At->path_.isEmpty() ? hc::git::ShortId(At->commit_) : hc::git::DisplayPath(At->path_).section('/', -1));
            else if (hc::remote::panel::IsRemote(Here))
                Add(hc::remote::panel::Path(Here), hc::remote::panel::LastSegment(Here, hc::settings::AppSettings().CommittedObject()["connections"].toObject()));
            else Add(Model->GetCurrentPathWithRoot(), QFileInfo(Model->GetCurrentPathWithRoot()).fileName());
        }
        else {
            if (Invocation.context_.selectionManifest_) return Error{ErrorCategory::InvalidRequest, "copy-path-select-all-unsupported"};
            for (const auto& At : SelectedEntries(Model, Invocation.context_))
                if (const auto Item = At.isValid() ? Model->GetFileInfo(At) : nsHC::TySpFileSource{}; Item && Item->Name_ != "..") {
                    // 휴지통에서는 지우기 전의 경로가 쓸모 있다. 디스크의 $R… 경로는 따로 고른다.
                    const auto Original = Format != "stored" && Item->storageEntry_ && Model->IsRecycleView() ? hc::recycle::OriginalPath(*Item->storageEntry_) : QString{};
                    Add(!Original.isEmpty() ? Original : Item->storageEntry_ && (hc::remote::panel::IsRemote(Item->storageEntry_->locator_) || hc::git::IsGit(Item->storageEntry_->locator_))
                        ? hc::remote::panel::StoredPath(Item->storageEntry_->locator_) : Model->GetFileFullPath(At), Item->Name_);
                }
        }
        if (Lines.isEmpty()) return Error{ErrorCategory::InvalidRequest, "copy-path-selection-empty"};
        Lines.removeDuplicates();
        QApplication::clipboard()->setText(Lines.join("\r\n"));
        statusMessage(Lines.size() == 1 ? tr("복사함: %1").arg(Lines.front()) : tr("경로 %1개를 복사했습니다.").arg(Lines.size()), 4000);
        return CommandOutcome{};
    }
    if (!Model->CanUseSnapshot() || !Model->ProviderEnabled() || !Model->SnapshotProvider())
        return Error{ErrorCategory::Unavailable, "clipboard-provider-not-ready"};
    if (Invocation.context_.location_ != Model->WorkspaceLocation())
        return Error{ErrorCategory::StaleRevision, "navigation-context-changed"};
    // 모든 드라이브의 휴지통은 셸 위치지만 항목은 모두 로컬 파일이다.
    const auto Kind = Model->IsRecycleView() ? LocatorKind::Local : Invocation.context_.location_.kind_;
    if (Invocation.id_ == "hc.clipboard.paste") {
        if (hc::recycle::ViewOf(Model)) return Error{ErrorCategory::Unsupported, "recycle-destination"};
        if ((!clipboard_ && clipboardRemote_.isEmpty()) || !ownsFileClipboard()) return Error{ErrorCategory::Unavailable, "file-clipboard-empty"};
        if (Model->IsSearchResults()) return Error{ErrorCategory::InvalidRequest, "search-results-have-no-destination"};
        const bool Packing = Kind == LocatorKind::Archive;
        if (!Packing && Kind != LocatorKind::Local && Kind != LocatorKind::Smb && Kind != LocatorKind::Plugin)
            return Error{ErrorCategory::Unsupported, "clipboard-destination-not-writable"};
        std::optional<ArchiveMoveEndpoint> Pack;
        if (Packing && !hc::remote::panel::IsPeer(Invocation.context_.location_)) {
            auto Found = ArchiveEndpoint(Model); if (!Found.HasValue()) return Found.Failure();
            Pack = std::move(Found.Value());
        }
        if (std::any_of(clipboardMoves_.begin(), clipboardMoves_.end(), [this](const auto& Move) { return Move.second == clipboardToken_; }))
            return Error{ErrorCategory::Unavailable, "clipboard-move-in-progress"};
        auto Request = clipboard_ ? *clipboard_ : FileOperationRequest{};
        Request.destination_ = Invocation.context_.location_;
        // "이 폴더에 붙여넣기": 현재 목록에 보이는 하위 폴더만 받는다. 임의 경로로 쓰지 않는다.
        if (const auto Into = Text("destination", ""); !Into.isEmpty()) {
            const bool Remote = hc::remote::panel::IsRemote(Invocation.context_.location_);
            const bool Native = Kind == LocatorKind::Local || Kind == LocatorKind::Smb;
            if (!Native && !Packing && !Remote) return Error{ErrorCategory::Unsupported, "clipboard-destination-not-writable"};
            bool Listed = false;
            for (int Row = 0; Row < Model->rowCount() && !Listed; ++Row) {
                const auto At = Model->index(Row, 0); const auto Item = Model->GetFileInfo(At);
                if (!Item || Item->Name_ == ".." || !(Item->Attributes_ & FILE_ATTRIBUTE_DIRECTORY) || (!Native && !Item->storageEntry_)) continue;
                Listed = Remote ? hc::remote::panel::Path(Item->storageEntry_->locator_) == Into
                    : QDir::toNativeSeparators(Model->GetFileFullPath(At)).compare(QDir::toNativeSeparators(Into), Qt::CaseInsensitive) == 0;
                if (Listed && !Native) Request.destination_ = Item->storageEntry_->locator_;
            }
            if (!Listed) return Error{ErrorCategory::StaleRevision, "paste-destination-not-listed"};
            if (Native) Request.destination_ = Locator{Kind, QDir::toNativeSeparators(Into).toStdString()};
        }
        if (Request.destination_.kind_ == LocatorKind::Local && hc::recycle::IsBinPath(QString::fromStdString(Request.destination_.root_)))
            return Error{ErrorCategory::Unsupported, "recycle-destination"};
        if (!Packing) Request.destinationWriter_ = Kind == LocatorKind::Plugin ? Model->GetRoot()->WriteProvider()
            : MakeNativeWritableStorage(Kind, MakeNativeReadProvider(Kind));
        if (!Packing && !Request.destinationWriter_) return Error{ErrorCategory::Unsupported, "clipboard-destination-not-writable"};
        Request.correlationId_ = Invocation.correlationId_;
        const auto Options = hc::settings::AppSettings().Read(hc::settings::Section::Options).toObject();
        Request.copyOptions_.metadata_ = Options["copyMetadata"].toBool(hc::defaults::DefaultValue("options/copyMetadata").toBool());
        Request.copyOptions_.verify_ = Options["copyVerify"].toBool(hc::defaults::DefaultValue("options/copyVerify").toBool());
        Request.copyOptions_.acl_ = Options["copyAcl"].toBool(hc::defaults::DefaultValue("options/copyAcl").toBool());
        Request.copyOptions_.streams_ = Options["copyStreams"].toBool(hc::defaults::DefaultValue("options/copyStreams").toBool());
        Request.bytesPerSecondLimit_ = quint64(qBound(0, Options["copySpeedMiB"].toInt(hc::defaults::DefaultValue("options/copySpeedMiB").toInt()), 1048576)) * 1024 * 1024;
        if (!clipboard_) return pasteLocations(std::move(Request), Invocation, std::move(Pack));
        auto Affected = clipboardLocations_; Affected.push_back(Invocation.context_.location_);
        if (Request.destination_ != Invocation.context_.location_) Affected.push_back(Request.destination_);
        const auto Submitted = [&](const std::string& Id) {
            affectedLocations_[Id] = Affected;
            if (const auto Selection = jobSelections_.find("clipboard"); Selection != jobSelections_.end()) jobSelections_[Id] = Selection->second;
            if (clipboard_->operation_ == hc::operations::FileOperation::Move) clipboardMoves_[Id] = clipboardToken_;
        };
        const auto Token = clipboardToken_;
        const auto Ready = GitPanel::ConfigureCopy(mainWidget(), Request);
        if (!Ready.HasValue()) return Ready.Failure();
        if (!Ready.Value() || !clipboard_ || Token != clipboardToken_) return CommandOutcome{};
        auto Started = Packing ? addToArchive(std::move(Request), std::move(Pack), Invocation.operation_, Submitted)
            : fileJobs_->Submit(std::move(Request), Invocation.operation_);
        if (!Started.HasValue()) return Started.Failure();
        if (!Packing) Submitted(Started.Value().id_);
        return CommandOutcome{CommandOutcome::Status::Accepted, Started.Value().id_};
    }
    const bool Cut = Invocation.id_ == "hc.clipboard.cut";
    if (!Cut && Invocation.id_ != "hc.clipboard.copy") return Error{ErrorCategory::Unsupported, "clipboard-command-unknown"};
    if (Cut && Kind == LocatorKind::Archive) return Error{ErrorCategory::Unsupported, "clipboard-archive-cut-unavailable"};
    FileOperationRequest Request; Request.operation_ = Cut ? hc::operations::FileOperation::Move : hc::operations::FileOperation::Copy;
    const auto Reader = Model->SnapshotProvider();
    const auto Writer = Kind == LocatorKind::Plugin ? Model->GetRoot()->WriteProvider()
        : Kind == LocatorKind::Local || Kind == LocatorKind::Smb ? MakeNativeWritableStorage(Kind, Reader) : nullptr;
    QSet<QString> Keys;
    QList<QUrl> Urls;
    std::vector<Locator> Locations;
    if (!Model->IsSearchResults()) Locations.push_back(Invocation.context_.location_);
    if (Invocation.context_.selectionManifest_) {
        Request.selection_ = Invocation.context_.selectionManifest_;
        if (Request.selection_->Provider() != Reader) return Error{ErrorCategory::StaleRevision, "selection-provider-changed"};
        Request.selectionRoot_ = Invocation.context_.location_; Request.selectionWriter_ = Writer;
        if (!Request.selection_->Count()) return Error{ErrorCategory::InvalidRequest, "clipboard-selection-empty"};
        if (Cut && !Writer) return Error{ErrorCategory::Unsupported, "clipboard-source-not-writable"};
    } else {
        // Match all IDs in one pass; retaining snapshots keeps the clipboard valid
        // when the source tab changes folder or closes before paste.
        std::set<std::string> Selected;
        for (const auto& Id : Invocation.context_.selection_) Selected.insert(Serialize(Id));
        if (Selected.empty()) return Error{ErrorCategory::InvalidRequest, "clipboard-selection-empty"};
        for (int Row = 0; Row < Model->rowCount(); ++Row) {
            const auto Item = Model->GetFileInfo(Model->index(Row, 0));
            if (!Item || Item->Name_ == ".." || !Item->storageEntry_ || !Selected.contains(Serialize(Item->storageEntry_->id_))) continue;
            const auto& Entry = *Item->storageEntry_;
            auto SourceReader = Model->ProviderFor(Entry);
            auto SourceWriter = Model->IsSearchResults() ? MakeNativeWritableStorage(Entry.locator_.kind_, SourceReader) : Writer;
            if (!SourceReader || (Cut && !SourceWriter)) return Error{ErrorCategory::Unsupported, "clipboard-source-not-writable"};
            Request.sources_.push_back({Entry, SourceReader, SourceWriter});
            Keys.insert(hc::workspace::SelectionKey(Entry));
            if (Entry.locator_.kind_ == LocatorKind::Local || Entry.locator_.kind_ == LocatorKind::Smb) {
                Urls.append(QUrl::fromLocalFile(QString::fromStdString(Entry.locator_.root_)));
                if (Model->IsSearchResults()) {
                    auto Parent = Entry.locator_; Parent.root_ = QFileInfo(QString::fromStdString(Parent.root_)).absolutePath().toStdString();
                    Locations.push_back(std::move(Parent));
                }
            }
        }
        if (Request.sources_.empty()) return Error{ErrorCategory::InvalidRequest, "clipboard-selection-empty"};
        if (Request.sources_.size() != Selected.size()) return Error{ErrorCategory::StaleRevision, "selection-changed"};
    }
    if (const auto Ready = prepareRecycle(Request, Model); !Ready.HasValue()) return Ready.Failure();
    auto* Mime = new QMimeData;
    const auto Token = QUuid::createUuid().toByteArray();
    Mime->setData("application/x-hypercommander-files", Token);
    if (!Urls.isEmpty() && Urls.size() == Request.sources_.size()) {
        Mime->setUrls(Urls);
        // Qt's native MIME bridge publishes Explorer's preferred copy/move effect.
        QByteArray Effect(4, '\0'); Effect[0] = Cut ? 2 : 1;
        Mime->setData("application/x-qt-windows-mime;value=\"Preferred DropEffect\"", Effect);
        // 탐색기에 붙여넣어도 $R… 이 아니라 원래 이름이 된다.
        if (Model->IsRecycleView()) {
            QStringList Paths; for (const auto& Url : std::as_const(Urls)) Paths.append(Url.toLocalFile());
            if (const auto Map = hc::recycle::FileNameMap(Paths); !Map.isEmpty()) Mime->setData("application/x-qt-windows-mime;value=\"FileNameMapW\"", Map);
        }
    }
    clipboardImportStop_.request_stop(); ++clipboardGeneration_; clipboardImporting_ = false; clipboardExternal_ = false;
    clipboard_ = std::move(Request); clipboardToken_ = Token; clipboardLocations_ = std::move(Locations); clipboardRemote_.clear();
    cutKeys_ = Cut ? std::move(Keys) : QSet<QString>{};
    cutRoot_ = Cut && clipboard_->selection_ ? hc::workspace::LocationKey(Invocation.context_.location_) : QString{};
    jobSelections_.erase("clipboard"); rememberJobSelection("clipboard", Invocation.context_);
    QApplication::clipboard()->setMimeData(Mime);
    if (!ownsFileClipboard()) {
        CancelClipboard(); return Error{ErrorCategory::Unavailable, "clipboard-write-failed"};
    }
    refreshClipboardVisuals(); refreshActionState();
    return CommandOutcome{};
}

Result<Unit> CommandUiBridge::prepareRecycle(hc::operations::FileOperationRequest& Request, CFSModel* Model)
{
    using hc::operations::FileOperation;
    const auto View = hc::recycle::ViewOf(Model);
    const bool Writes = Request.operation_ != FileOperation::Delete;
    if (Writes && Request.destination_.kind_ == LocatorKind::Local && Request.destination_.nesting_.empty()
        && hc::recycle::IsBinPath(QString::fromStdString(Request.destination_.root_))) return Error{ErrorCategory::Unsupported, "recycle-destination"};
    using Kind = hc::recycle::PanelView::Kind;
    if (View.kind_ == Kind::None || View.kind_ == Kind::Raw) return Unit{};
    if (Request.operation_ == FileOperation::Rename || Request.operation_ == FileOperation::MakeDirectory) return Error{ErrorCategory::Unsupported, "recycle-item-locked"};
    if (View.kind_ == Kind::Inside) {
        // 지운 폴더 안의 파일은 이름이 그대로다. 묶음 복사 · 삭제가 되도록 로컬 공급자를 직접 쓴다.
        if (Request.selection_) return Unit{};
        const auto Reader = MakeNativeReadProvider(LocatorKind::Local); const auto Writer = MakeNativeWritableStorage(LocatorKind::Local, Reader);
        for (auto& Source : Request.sources_) { Source.reader_ = Reader; Source.writer_ = Writer; }
        return Unit{};
    }
    return hc::recycle::Adapt(Request, Writes ? hc::recycle::Transfer::Take : hc::recycle::Transfer::Purge);
}

QString CommandUiBridge::PackBlocked(const CFSModel* Model) const
{
    if (!Model) return {};
    if (const auto At = Model->WorkspaceLocation(); hc::remote::panel::IsPeer(At)) return hc::remote::panel::BlockedReason(At, "hc.clipboard.paste");
    const auto Pack = ArchiveEndpoint(Model);
    return Pack.HasValue() ? QString{} : hc::ui::DescribeError(Pack.Failure()).description_;
}

Result<hc::operations::JobHandle> CommandUiBridge::submitIntoArchive(hc::operations::FileOperationRequest Request,
    std::optional<hc::operations::ArchiveMoveEndpoint> Source, std::optional<hc::operations::ArchiveMoveEndpoint> Pack,
    const OperationContext& Context, bool Deferred, bool Background, bool Foreground)
{
    using namespace hc::operations;
    namespace R = hc::remote::panel;
    if (Request.sources_.empty() && !Request.selection_) return Error{ErrorCategory::InvalidRequest, "file-selection-empty"};
    const bool Moving = Request.operation_ == hc::operations::FileOperation::Move;
    // 휴지통이나 검색 결과의 항목은 목록이 아니라 항목이 가진 공급자로 읽고 지운다.
    const auto Reader = Request.sources_.empty() ? Request.selection_->Provider() : Request.sources_.front().reader_;
    const auto Writer = Request.sources_.empty() ? Request.selectionWriter_ : Request.sources_.front().writer_;
    if (Moving && !Source && !Writer) return Error{ErrorCategory::Unsupported, "plugin-write-not-approved"};
    if (Moving && std::ranges::any_of(Request.sources_, [&](const auto& Item) { return Item.entry_.id_.providerId_ != Reader->Id(); }))
        return Error{ErrorCategory::InvalidRequest, "invalid-move-source"};
    if (R::IsPeer(Request.destination_)) {
        // 그 PC 밖의 항목은 이 PC가 보내고, 압축 파일을 고치는 일은 그 PC가 한다.
        auto Work = R::PeerWork::Into(Request);
        const auto& From = Request.sources_.empty() ? Request.selectionRoot_ : Request.sources_.front().entry_.locator_;
        if (!Work || (R::IsPeer(From) && R::Id(From) == Work->pc_)) return Error{ErrorCategory::Unsupported, "peer.archive-nested"};
        if (Moving) {
            // 압축 파일에 들어간 것을 확인한 항목만 지운다. 지울 수 없는 원본이면 보내기 전에 알린다.
            auto& Remove = Work->remove_.emplace();
            Remove.selectionRoot_ = Request.selectionRoot_;
            Remove.sourceReader_ = Reader; Remove.sourceWriter_ = Writer; Remove.sourceArchive_ = std::move(Source);
        }
        Work->deferred_ = Deferred; Work->foreground_ = !Deferred && !Background;
        return fileJobs_->Submit(std::move(*Work), std::move(Request), Context, Foreground);
    }
    if (!Pack) return Error{ErrorCategory::Unsupported, "archive-destination-not-open"};
    if (!SameArchiveContainer(Request.destination_, Pack->root_)) return Error{ErrorCategory::InvalidRequest, "archive-destination-container-mismatch"};
    if (Moving) {
        MoveOperationRequest Move;
        Move.conflict_ = Request.conflict_;
        Move.createParents_ = Request.createParents_; Move.destinationName_ = Request.destinationName_;
        Move.selection_ = Request.selection_; Move.selectionRoot_ = Request.selectionRoot_;
        Move.sourceReader_ = Reader; Move.sourceWriter_ = Writer;
        Move.destination_ = Request.destination_; Move.correlationId_ = Request.correlationId_;
        for (const auto& Item : Request.sources_) Move.sources_.push_back(Item.entry_);
        Move.maxBytes_ = std::min(Source ? Source->limits_.maxInputBytes_ : UINT64_MAX, Pack->limits_.maxInputBytes_);
        Move.sourceArchive_ = std::move(Source); Move.destinationArchive_ = std::move(Pack);
        return fileJobs_->Submit(std::move(Move), Context, Deferred, Background);
    }
    if (Request.createParents_ || !Request.destinationName_.empty()) return Error{ErrorCategory::Unsupported, "archive-nested-target-policy-pending"};
    ArchiveOperationRequest Archive;
    Archive.conflict_ = Request.conflict_; Archive.confirmDelete_ = Request.confirmDelete_;
    Archive.selection_ = Request.selection_; Archive.selectionRoot_ = Request.selectionRoot_;
    Archive.archive_ = Pack->root_; Archive.destination_ = Request.destination_; Archive.limits_ = Pack->limits_;
    Archive.sources_ = std::move(Request.sources_); Archive.reader_ = Pack->reader_; Archive.begin_ = std::move(Pack->begin_); Archive.reopen_ = std::move(Pack->reopen_);
    Archive.correlationId_ = Request.correlationId_;
    return fileJobs_->Submit(std::move(Archive), Context, Deferred, Background, Foreground);
}

Result<hc::operations::JobHandle> CommandUiBridge::addToArchive(hc::operations::FileOperationRequest Request,
    std::optional<hc::operations::ArchiveMoveEndpoint> Pack, const OperationContext& Context, const std::function<void(const std::string&)>& Submitted)
{
    using hc::operations::FileOperationRequest;
    namespace R = hc::remote::panel;
    // 폴더로 복사할 때의 설정(검증 · 권한 · 속도)은 압축 파일에 넣을 때 쓰지 않는다.
    Request.copyOptions_ = {}; Request.copyOptions_.metadata_ = true; Request.bytesPerSecondLimit_ = 0;
    // 압축 파일이나 그 압축 파일이 든 폴더를 자기 자신에게 넣을 수는 없다.
    const auto Place = [](Locator At) {
        if (!R::IsRemote(At)) return QDir::cleanPath(QDir::fromNativeSeparators(QString::fromStdString(At.root_)));
        At.nesting_.clear(); At.kind_ = LocatorKind::Plugin;
        return R::Path(At);
    };
    const auto File = Place(Request.destination_);
    std::vector<FileOperationRequest> Parts;
    if (Request.selection_) Parts.push_back(Request);
    for (auto& Source : Request.sources_) {
        if (Source.entry_.locator_.kind_ != LocatorKind::Archive && R::Holds(Place(Source.entry_.locator_), File))
            return Error{ErrorCategory::InvalidRequest, "destination-inside-source"};
        // 이동은 원본을 지울 공급자마다 나눈다.
        auto Part = Request.operation_ == hc::operations::FileOperation::Copy ? Parts.begin() : std::ranges::find_if(Parts, [&](const auto& One) {
            return One.sources_.front().entry_.id_.providerId_ == Source.entry_.id_.providerId_; });
        if (Part == Parts.end()) {
            auto One = Request; One.sources_.clear();
            Part = Parts.insert(Parts.end(), std::move(One));
        }
        Part->sources_.push_back(Source);
    }
    Result<hc::operations::JobHandle> First = Error{ErrorCategory::InvalidRequest, "file-selection-empty"};
    for (auto& Part : Parts) {
        auto Work = R::PeerWork::Of(Part);
        auto Started = Work ? fileJobs_->Submit(std::move(*Work)) : submitIntoArchive(std::move(Part), {}, Pack, Context, false, false, true);
        if (!Started.HasValue()) return Started;
        Submitted(Started.Value().id_);
        if (!First.HasValue()) First = std::move(Started);
    }
    return First;
}

Result<CommandOutcome> CommandUiBridge::executeFile(const CommandInvocation& Invocation, CFSModel* Model)
{
    using namespace hc::operations;
    if (!Model->CanUseSnapshot()) return Error{ErrorCategory::InvalidRequest, "navigation-in-progress"};
    if (Model->IsSearchResults() && (Invocation.id_ == "hc.file.new" || Invocation.id_ == "hc.file.mkdir"))
        return Error{ErrorCategory::InvalidRequest, "search-results-have-no-destination"};
    if (Invocation.id_ == "hc.file.new" && hc::recycle::ViewOf(Model)) return Error{ErrorCategory::Unsupported, "recycle-destination"};
    if (Invocation.id_ == "hc.file.new") {
        const auto Kind = Invocation.context_.location_.kind_; auto Reader = Model->SnapshotProvider();
        if (!Model->ProviderEnabled() || !Reader) return Error{ErrorCategory::Unsupported, "provider-snapshot-required"};
        auto Writer = Kind == LocatorKind::Plugin ? Model->GetRoot()->WriteProvider()
            : Kind == LocatorKind::Local || Kind == LocatorKind::Smb ? MakeNativeWritableStorage(Kind, Reader) : nullptr;
        const auto Name = QString::fromStdString(std::get<std::string>(Invocation.parameters_.at("name")));
        const auto Type = Invocation.parameters_.contains("template") ? std::get<std::int64_t>(Invocation.parameters_.at("template")) : 0;
        if (Type < 0 || Type >= hc::filetools::Templates().size()) return Error{ErrorCategory::InvalidRequest, "invalid-file-template"};
        const bool Bom = Invocation.parameters_.contains("bom") && std::get<bool>(Invocation.parameters_.at("bom"));
        const auto Resolve = hc::remote::panel::NewName(Invocation.context_.location_,
            hc::settings::AppSettings().CommittedObject()["connections"].toObject());
        auto Prepared = hc::filetools::PrepareCreate(Writer, Invocation.context_.location_, Name, int(Type), Bom,
            Invocation.operation_, Resolve ? nullptr : fileJobs_->ElevationService(), !Invocation.operation_.workload_.IsAutomatic(), Resolve);
        if (!Prepared.HasValue()) return Prepared.Failure();
        Prepared.Value().request_.correlationId_ = Invocation.correlationId_;
        Prepared.Value().request_.deferred_ = Invocation.parameters_.contains("queued") && std::get<bool>(Invocation.parameters_.at("queued"));
        auto Submitted = fileJobs_->Submit(std::move(Prepared.Value()), tr("새 파일 · %1").arg(Name)); if (!Submitted.HasValue()) return Submitted.Failure();
        affectedLocations_[Submitted.Value().id_] = {Invocation.context_.location_};
        createdFileFocus_[Submitted.Value().id_] = {Invocation.context_.tabId_, Invocation.context_.location_, Model, Name, false};
        rememberJobSelection(Submitted.Value().id_, Invocation.context_);
        CommandOutcome Outcome; Outcome.jobId_ = Submitted.Value().id_; return Outcome;
    }
    FileOperationRequest Request;
    Request.operation_ = Invocation.id_ == "hc.file.copy" ? hc::operations::FileOperation::Copy : Invocation.id_ == "hc.file.move" ? hc::operations::FileOperation::Move
        : Invocation.id_ == "hc.file.rename" ? hc::operations::FileOperation::Rename : Invocation.id_ == "hc.file.mkdir" ? hc::operations::FileOperation::MakeDirectory : hc::operations::FileOperation::Delete;
    Request.correlationId_ = Invocation.correlationId_;
    const auto Flag = [&](const char* Name) {
        const auto It = Invocation.parameters_.find(Name);
        return It != Invocation.parameters_.end() && std::holds_alternative<bool>(It->second) && std::get<bool>(It->second);
    };
    Request.copyOptions_.metadata_ = !Invocation.parameters_.contains("copyMetadata") || Flag("copyMetadata");
    Request.copyOptions_.verify_ = Flag("copyVerify"); Request.copyOptions_.acl_ = Flag("copyAcl"); Request.copyOptions_.streams_ = Flag("copyStreams");
    if (const auto It = Invocation.parameters_.find("copyPattern"); It != Invocation.parameters_.end()) Request.includePattern_ = std::get<std::string>(It->second);
    if (const auto It = Invocation.parameters_.find("copySpeed"); It != Invocation.parameters_.end()) {
        const auto Speed = std::get<std::int64_t>(It->second); if (Speed < 0 || Speed > (1ll << 40)) return Error{ErrorCategory::InvalidRequest, "invalid-copy-speed"};
        Request.bytesPerSecondLimit_ = std::uint64_t(Speed);
    }
    if (!IsValidCopyPattern(Request.includePattern_)) return Error{ErrorCategory::InvalidRequest, "invalid-copy-pattern"};
    Request.createParents_ = Flag("createParents");
    const bool KeepStructure = Flag("keepStructure") && Model->IsFlatListing()
        && (Request.operation_ == hc::operations::FileOperation::Copy || Request.operation_ == hc::operations::FileOperation::Move);
    Request.confirmDelete_ = !Flag("confirmed");
    Request.readOnly_ = Flag("allowReadOnly") ? ReadOnlyPolicy::Allow : ReadOnlyPolicy::Ask;
    if (const auto Mode = Invocation.parameters_.find("deleteMode"); Mode != Invocation.parameters_.end()) {
        const auto* Value = std::get_if<std::string>(&Mode->second);
        if (!Value || (*Value != "recycle" && *Value != "permanent")) return Error{ErrorCategory::InvalidRequest, "invalid-delete-mode"};
        Request.deleteMode_ = *Value == "recycle" ? DeleteMode::Recycle : DeleteMode::Permanent;
    }
    if (const auto It = Invocation.parameters_.find("conflict"); It != Invocation.parameters_.end()) {
        const auto& Policy = std::get<std::string>(It->second);
        if (Policy != "ask" && Policy != "replace" && Policy != "skip")
            return Error{ErrorCategory::InvalidRequest, "invalid-conflict-policy"};
        hc::ui::GitCopyDialog::Apply(Request, QString::fromStdString(Policy), Request.createParents_);
    }
    const auto Kind = Model->IsFlatListing() ? Model->WorkspaceLocation().kind_ : Model->IsSearchResults() || Model->IsRecycleView() ? LocatorKind::Local : Invocation.context_.location_.kind_;
    if (Kind != LocatorKind::Local && Kind != LocatorKind::Smb && Kind != LocatorKind::Archive && Kind != LocatorKind::Plugin)
        return Error{ErrorCategory::Unsupported, "file-operation-provider-required"};
    auto Reader = Model->SnapshotProvider();
    if (!Model->ProviderEnabled() || !Reader) return Error{ErrorCategory::Unsupported, "provider-snapshot-required"};
    auto Writer = Kind == LocatorKind::Plugin ? Model->GetRoot()->WriteProvider() : Kind == LocatorKind::Archive ? nullptr : MakeNativeWritableStorage(Kind, Reader);
    if (Invocation.context_.selectionManifest_) {
        if (Invocation.context_.selectionManifest_->Provider() != Reader) return Error{ErrorCategory::StaleRevision, "selection-provider-changed"};
        Request.selection_ = Invocation.context_.selectionManifest_; Request.selectionRoot_ = Invocation.context_.location_; Request.selectionWriter_ = Writer;
        if (Kind == LocatorKind::Archive && Model->GetRoot()->property("hc.remoteMount").isValid() && !hc::remote::panel::IsPeer(Invocation.context_.location_))
            Request.selectionRoot_ = Model->GetRoot()->ReadLocation(Model->GetCurrentPathWithRoot());
    }
    if (Request.operation_ != hc::operations::FileOperation::MakeDirectory)
        for (const auto& At : SelectedEntries(Model, Invocation.context_))
        {
            const auto Entry = At.isValid() ? Model->GetFileInfo(At) : nsHC::TySpFileSource{};
            if (!Entry || !Entry->storageEntry_) return Error{ErrorCategory::StaleRevision, "selection-changed-or-provider-disabled"};
            auto EntryReader = Model->ProviderFor(*Entry->storageEntry_);
            auto EntryWriter = Model->IsSearchResults() ? MakeNativeWritableStorage(Entry->storageEntry_->locator_.kind_, EntryReader) : Writer;
            Request.sources_.push_back({*Entry->storageEntry_, EntryReader, EntryWriter});
            // 평면 보기 "폴더 구조 유지": 기준 폴더에 대한 상대 폴더를 대상 아래에 다시 만든다.
            if (KeepStructure) Request.sources_.back().relativeParent_ = hc::flat::RelativeParent(Model->FlatBase(), QString::fromStdString(Entry->storageEntry_->locator_.root_)).toStdString();
        }
    if (hc::git::IsGit(Invocation.context_.location_)) {
        if (Request.operation_ != hc::operations::FileOperation::Copy) return Error{ErrorCategory::Unsupported, "git-read-only"};
        const auto It = Invocation.parameters_.find("gitDate");
        const auto Date = It == Invocation.parameters_.end() ? QString{} : QString::fromStdString(std::get<std::string>(It->second));
        const auto Filtered = Invocation.parameters_.contains("gitFiltered") ? std::optional<bool>(Flag("gitFiltered")) : std::nullopt;
        const auto Gather = Invocation.parameters_.contains("keepStructure") && !Flag("keepStructure");
        auto* Panel = PanelOf(Model);
        if (!Panel) return Error{ErrorCategory::Unavailable, "git-copy-source-unavailable"};
        const QPointer<CFSModel> Guard(Model);
        const auto Ready = GitPanel::ConfigureCopy(Panel, Request, Date, Filtered, Gather);
        if (!Guard || PanelOf(Guard) != Panel || PanelModel(Panel) != Guard) return CommandOutcome{};
        if (!Ready.HasValue()) return Ready.Failure();
        if (!Ready.Value()) return CommandOutcome{};
    }
    if (Request.operation_ != hc::operations::FileOperation::Delete)
    {
        const auto Text = std::get<std::string>(Invocation.parameters_.at("destination"));
        if (Text.starts_with("hcl1"))
        {
            auto Parsed = ParseLocator(Text); if (!Parsed.HasValue()) return Parsed.Failure();
            Request.destination_ = std::move(Parsed.Value());
        }
        else if (Kind == LocatorKind::Archive && (Request.operation_ == hc::operations::FileOperation::Rename || Request.operation_ == hc::operations::FileOperation::MakeDirectory))
        {
            Request.destination_ = Invocation.context_.location_;
            const auto Path = QDir::fromNativeSeparators(QString::fromStdString(Text));
            Request.destination_.nesting_.back().entry_ = Path.startsWith('/') ? Path.toStdString()
                : QDir(QString::fromStdString(Request.destination_.nesting_.back().entry_)).filePath(Path).toStdString();
        }
        else
        {
            auto Path = QDir::toNativeSeparators(QString::fromStdString(Text));
            if (Path.isEmpty() || Path.contains(QChar::Null) || !QDir::isAbsolutePath(Path)) return Error{ErrorCategory::InvalidRequest, "absolute-destination-required"};
            Request.destination_ = {Path.startsWith("\\\\") && !Path.startsWith("\\\\?\\") ? LocatorKind::Smb : LocatorKind::Local, Path.toStdString()};
            if (Path.startsWith("\\\\?\\UNC\\", Qt::CaseInsensitive)) Request.destination_.kind_ = LocatorKind::Smb;
        }
    }
    const auto FullTarget = Request.destination_;
    const bool NativeTarget = Request.destination_.kind_ == LocatorKind::Local || Request.destination_.kind_ == LocatorKind::Smb;
    const auto SourceParent = Model->IsSearchResults() && Request.sources_.size() == 1
        ? QFileInfo(QString::fromStdString(Request.sources_[0].entry_.locator_.root_)).absolutePath() : QString::fromStdString(Invocation.context_.location_.root_);
    const bool RenameToOtherFolder = Request.operation_ == hc::operations::FileOperation::Rename && NativeTarget
        && QDir::cleanPath(QFileInfo(QString::fromStdString(Request.destination_.root_)).absolutePath()).compare(QDir::cleanPath(SourceParent), Qt::CaseInsensitive) != 0;
    if (NativeTarget && (Flag("targetIsName") || RenameToOtherFolder)) {
        if (Request.selection_ || Request.sources_.size() != 1) return Error{ErrorCategory::InvalidRequest, "single-source-name-required"};
        hc::ui::GitCopyDialog::UseTargetName(Request);
        if (RenameToOtherFolder) Request.operation_ = hc::operations::FileOperation::Move;
    }
    const bool OnPeer = hc::remote::panel::IsPeer(Invocation.context_.location_);
    if (Flag("targetIsName") && hc::remote::panel::IsPeer(Request.destination_)) {
        const auto Folder = hc::remote::Parent(Request.destination_);
        if (!Folder || Request.selection_ || Request.sources_.size() != 1) return Error{ErrorCategory::InvalidRequest, "single-source-name-required"};
        Request.destinationName_ = hc::remote::panel::LastSegment(Request.destination_, {}).toStdString(); Request.destination_ = *Folder;
    }
    if (Request.deleteMode_ == DeleteMode::Recycle && Kind != LocatorKind::Local && !(OnPeer && Kind == LocatorKind::Plugin))
        return Error{ErrorCategory::Unsupported, "recycle-requires-fixed-local-volume"};
    const auto FromBin = hc::recycle::ViewOf(Model);
    // 휴지통에 있는 것을 다시 휴지통으로 보낼 수는 없다.
    if (FromBin && Request.operation_ == hc::operations::FileOperation::Delete && Request.deleteMode_ == DeleteMode::Recycle)
        return Error{ErrorCategory::Unsupported, "recycle-item-locked"};
    if (const auto Ready = prepareRecycle(Request, Model); !Ready.HasValue()) return Ready.Failure();
    const auto RecentTarget = Request.destination_;
    const bool Remember = Invocation.parameters_.contains("recentProvider");
    const auto RecentProvider = Remember ? std::get<std::string>(Invocation.parameters_.at("recentProvider")) : std::string{};
    if (Remember && ((!NativeTarget) || RecentProvider != (Request.destination_.kind_ == LocatorKind::Smb ? "smb" : "local")))
        return Error{ErrorCategory::InvalidRequest, "recent-provider-mismatch"};
    std::vector<Locator> Affected;
    if (!Model->IsSearchResults()) Affected.push_back(Invocation.context_.location_);
    else if (Request.operation_ != hc::operations::FileOperation::Copy)
        for (const auto& Source : Request.sources_) {
            auto Parent = Source.entry_.locator_; Parent.root_ = QFileInfo(QString::fromStdString(Parent.root_)).absolutePath().toStdString(); Affected.push_back(std::move(Parent));
        }
    if (Request.operation_ != hc::operations::FileOperation::Delete)
    {
        auto Destination = Request.destination_;
        if (Destination.kind_ != LocatorKind::Archive && (Request.operation_ == hc::operations::FileOperation::Rename || Request.operation_ == hc::operations::FileOperation::MakeDirectory))
        {
            if (hc::remote::panel::IsRemote(Destination)) Destination = hc::remote::Parent(Destination).value_or(Destination);
            else Destination.root_ = QFileInfo(QString::fromStdString(Destination.root_)).path().toStdString();
        }
        Affected.push_back(std::move(Destination));
    }
    // 휴지통을 드나드는 작업은 드라이브 하나 · 모든 드라이브의 휴지통 목록을 함께 바꾼다.
    if (FromBin || (Request.operation_ == hc::operations::FileOperation::Delete && Request.deleteMode_ == DeleteMode::Recycle)) {
        QStringList Volumes;
        const auto Add = [&](const std::string& Path) {
            const auto Volume = QString::fromStdString(Path).left(3).toUpper();
            if (Volume.size() == 3 && Volume[1] == u':' && !Volumes.contains(Volume)) Volumes.append(Volume);
        };
        for (const auto& Source : Request.sources_) Add(Source.entry_.locator_.root_);
        if (Request.selection_) Add(Request.selectionRoot_.root_);
        for (const auto& Volume : std::as_const(Volumes)) std::ranges::copy(hc::recycle::BinLocations(Volume), std::back_inserter(Affected));
    }
    const auto DestinationModel = [&]() -> Result<CFSModel*> {
        CFSModel* Target = nullptr;
        if (Invocation.parameters_.contains("destinationTab"))
        {
            Target = findModel(std::get<std::string>(Invocation.parameters_.at("destinationTab")));
            if (!Target || !StillTarget(Target) || !Target->CanUseSnapshot() || !Target->GetRoot())
                return Error{ErrorCategory::StaleRevision, "archive-destination-tab-changed"};
            const auto Current = Target->GetRoot()->ReadLocation(Target->GetCurrentPathWithRoot());
            if (Invocation.parameters_.contains("destinationLocation"))
            {
                auto Expected = ParseLocator(std::get<std::string>(Invocation.parameters_.at("destinationLocation")));
                if (!Expected.HasValue() || Expected.Value() != Current)
                    return Error{ErrorCategory::StaleRevision, "archive-destination-location-changed"};
            }
            if (!SameArchiveContainer(Current, Request.destination_))
                return Error{ErrorCategory::StaleRevision, "archive-destination-container-changed"};
        }
        else
            for (auto* Candidate : mainWidget()->findChildren<CFSModel*>())
                if (Candidate->GetRoot() && Candidate->GetRoot()->ReadLocation(Candidate->GetCurrentPathWithRoot()).kind_ == LocatorKind::Archive
                    && SameArchiveContainer(Candidate->GetRoot()->ReadLocation("/"), Request.destination_))
                { Target = Candidate; break; }
        if (!Target) return Error{ErrorCategory::Unsupported, "archive-destination-not-open"};
        return Target;
    };
    const auto DestinationWriter = [&]() -> Result<std::shared_ptr<IWritableStorage>> {
            if (Request.destination_.kind_ == LocatorKind::Plugin && Invocation.parameters_.contains("destinationLocation")
                && !Invocation.parameters_.contains("destinationTab") && hc::remote::panel::IsRemote(Request.destination_)) {
                auto& Sessions = hc::remote::panel::Sessions::Shared();
                const auto Profiles = hc::settings::AppSettings().CommittedObject()["connections"].toObject();
                auto Route = Sessions.Route(Request.destination_, Profiles);
                if (!Route.HasValue()) return Route.Failure();
                if (!Route.Value().writer_) return Error{ErrorCategory::Unsupported, "plugin-write-not-approved"};
                return Route.Value().writer_;
            }
            if (Request.destination_.kind_ == LocatorKind::Plugin && hc::remote::panel::IsPeer(Request.destination_)) {
                auto& Sessions = hc::remote::panel::Sessions::Shared();
                Sessions.Ensure(hc::settings::Paths().directory_);
                auto Route = Sessions.Route(Request.destination_, {});
                if (!Route.HasValue()) return Route.Failure();
                return Route.Value().writer_;
            }
            if (Request.destination_.kind_ == LocatorKind::Plugin)
            {
                auto* Target = Model;
                if (Invocation.parameters_.contains("destinationTab"))
                    Target = findModel(std::get<std::string>(Invocation.parameters_.at("destinationTab")));
                if (!Target || !StillTarget(Target) || !Target->CanUseSnapshot() || !Target->ProviderEnabled() || !Target->GetRoot()) return Error{ErrorCategory::StaleRevision, "plugin-destination-tab-changed"};
                const auto Current = Target->GetRoot()->ReadLocation(Target->GetCurrentPathWithRoot());
                if (Invocation.parameters_.contains("destinationLocation") && Serialize(Current) != std::get<std::string>(Invocation.parameters_.at("destinationLocation")))
                    return Error{ErrorCategory::StaleRevision, "plugin-destination-location-changed"};
                const auto ProviderKey = [](const Locator& At) {
                    if (hc::remote::panel::IsRemote(At)) return hc::remote::panel::Path(At).section('/', 0, 2).toStdString();
                    return At.root_.substr(0, At.root_.find('\\'));
                };
                if (Current.kind_ != LocatorKind::Plugin || ProviderKey(Current) != ProviderKey(Request.destination_))
                    return Error{ErrorCategory::InvalidRequest, "plugin-destination-session-mismatch"};
                auto Writer = Target->GetRoot()->WriteProvider();
                if (!Writer) return Error{ErrorCategory::Unsupported, "plugin-write-not-approved"};
                return Writer;
            }
            else
            {
                if (Request.destination_.kind_ != LocatorKind::Local && Request.destination_.kind_ != LocatorKind::Smb)
                    return Error{ErrorCategory::Unsupported, "native-destination-required"};
                return MakeNativeWritableStorage(Request.destination_.kind_, MakeNativeReadProvider(Request.destination_.kind_));
            }
    };
    const bool Deferred = Flag("queued");
    const bool Background = Flag("background");
    // An inline rename opens a window only if the job needs a reply.
    const bool ShowForeground = !inlineRenameCompletions_.contains(Invocation.correlationId_);
    Result<JobHandle> Started = Error{ErrorCategory::Unsupported, "file-operation-unavailable"};
    const bool CrossMove = Request.operation_ == hc::operations::FileOperation::Move && (Kind == LocatorKind::Archive || Request.destination_.kind_ == LocatorKind::Archive)
        && !SameArchiveContainer(Request.destination_, Invocation.context_.location_);
    const bool ArchiveMutation = Request.destination_.kind_ == LocatorKind::Archive
        || (Kind == LocatorKind::Archive && Request.operation_ != hc::operations::FileOperation::Copy);
    const bool IntoPeerArchive = Request.destination_.kind_ == LocatorKind::Archive && hc::remote::panel::IsPeer(Request.destination_)
        && (Request.operation_ == hc::operations::FileOperation::Copy || Request.operation_ == hc::operations::FileOperation::Move);
    std::optional<hc::remote::panel::PeerWork> RemoveMembers;
    if (OnPeer && Kind == LocatorKind::Archive && Request.operation_ == hc::operations::FileOperation::Move
        && (NativeTarget || (Request.destination_.kind_ == LocatorKind::Plugin && hc::remote::panel::IsPeer(Request.destination_))
            || (IntoPeerArchive && !SameArchiveContainer(Request.destination_, Invocation.context_.location_)))) {
        // 선택한 버전 전체를 옮길 때만, 꺼내기가 전부 성공한 뒤 그 PC에 원본 삭제를 맡긴다.
        if (Invocation.context_.location_.nesting_.size() != 1 || Request.includePattern_ != "*" || !Request.preservePaths_
            || std::ranges::any_of(Request.sources_, [](const auto& Source) {
                return !Source.entry_.hints_.contains("peerExpected") || Source.entry_.hints_.contains("virtualArchiveRoot");
            })) return Error{ErrorCategory::Unsupported, "archive-copy-options-pending"};
        Request.operation_ = hc::operations::FileOperation::Delete;
        RemoveMembers = hc::remote::panel::PeerWork::Of(Request);
        if (!RemoveMembers) return Error{ErrorCategory::Unsupported, "archive-copy-options-pending"};
        RemoveMembers->correlationId_.clear();
        RemoveMembers->foreground_ = !Background;
        Request.operation_ = hc::operations::FileOperation::Copy;
    }
    auto PeerJob = hc::remote::panel::PeerWork::Of(Request);
    if (!PeerJob && (CrossMove || ArchiveMutation) && (!Request.copyOptions_.metadata_ || Request.copyOptions_.verify_ || Request.copyOptions_.acl_ || Request.copyOptions_.streams_
        || Request.includePattern_ != "*" || Request.bytesPerSecondLimit_)) return Error{ErrorCategory::Unsupported, "archive-copy-options-pending"};
    if (PeerJob)
    {
        if (IntoPeerArchive) if (auto Target = DestinationModel(); !Target.HasValue()) return Target.Failure();
        PeerJob->deferred_ = Deferred; PeerJob->foreground_ = !Deferred && !Background;
        Started = fileJobs_->Submit(std::move(*PeerJob), ShowForeground);
    }
    else if (Request.destination_.kind_ == LocatorKind::Archive && (CrossMove || Request.operation_ == hc::operations::FileOperation::Copy)
        && !(IntoPeerArchive && OnPeer && Kind == LocatorKind::Archive))
    {
        auto Target = DestinationModel(); if (!Target.HasValue()) return Target.Failure();
        std::optional<ArchiveMoveEndpoint> Source, Pack;
        if (CrossMove && Kind == LocatorKind::Archive) {
            auto Found = ArchiveEndpoint(Model); if (!Found.HasValue()) return Found.Failure();
            Source = std::move(Found.Value());
        }
        if (!IntoPeerArchive) {
            auto Found = ArchiveEndpoint(Target.Value()); if (!Found.HasValue()) return Found.Failure();
            Pack = std::move(Found.Value());
        }
        Started = submitIntoArchive(std::move(Request), std::move(Source), std::move(Pack), Invocation.operation_, Deferred, Background, ShowForeground);
    }
    else if (OnPeer && Kind == LocatorKind::Archive && Request.operation_ == hc::operations::FileOperation::Copy
        && (NativeTarget || IntoPeerArchive || (Request.destination_.kind_ == LocatorKind::Plugin && hc::remote::panel::IsPeer(Request.destination_))))
    {
        std::optional<hc::remote::panel::PeerWork> Into;
        if (IntoPeerArchive) {
            Into = hc::remote::panel::PeerWork::Into(Request);
            if (!Into || hc::remote::panel::Id(Invocation.context_.location_) == Into->pc_) return Error{ErrorCategory::Unsupported, "peer.archive-nested"};
            if (auto Target = DestinationModel(); !Target.HasValue()) return Target.Failure();
        }
        auto Writer = Into ? Result<std::shared_ptr<IWritableStorage>>(nullptr) : DestinationWriter();
        if (!Writer.HasValue()) return Writer.Failure();
        ExtractRequest Extract;
        Extract.sourceRoot_ = Invocation.context_.location_;
        Extract.archives_ = std::move(Request.sources_); Extract.selection_ = Request.selection_;
        Extract.destination_ = Request.destination_; Extract.writer_ = Writer.Value();
        Extract.readers_ = ArchiveReaders(Request.destination_);
        Extract.separateFolders_ = false; Extract.conflict_ = Request.conflict_;
        Extract.includePattern_ = Request.includePattern_; Extract.preservePaths_ = Request.preservePaths_;
        Extract.preserveTime_ = Request.copyOptions_.metadata_;
        Extract.destinationName_ = Request.destinationName_; Extract.verify_ = Request.copyOptions_.verify_;
        Extract.bytesPerSecondLimit_ = Request.bytesPerSecondLimit_; Extract.elevation_ = fileJobs_->ElevationService();
        auto Operation = Invocation.operation_;
        Operation.fileCopyWorkers_ = 0;
        Operation.passwordPrompt_ = hc::plugins::AskArchivePassword;
        if (Into) {
            // 원본도 다른 PC의 압축 파일이면 꺼낸 항목을 받는 PC의 임시 폴더로 바로 보낸다.
            Into->send_ = [Extract = std::move(Extract), Operation](const Locator& Folder, std::shared_ptr<IWritableStorage> Writer) mutable {
                Extract.destination_ = Folder; Extract.writer_ = std::move(Writer);
                return PrepareExtract(std::move(Extract), Operation);
            };
            Into->deferred_ = Deferred; Into->foreground_ = !Deferred && !Background;
            Started = fileJobs_->Submit(std::move(*Into), ShowForeground);
        }
        else {
            auto Prepared = PrepareExtract(std::move(Extract), Operation);
            if (!Prepared.HasValue()) return Prepared.Failure();
            Prepared.Value().request_.deferred_ = Deferred;
            Prepared.Value().request_.correlationId_ = Invocation.correlationId_;
            Prepared.Value().request_.metadata_.kind_ = JobKind::Copy;
            Started = fileJobs_->Submit(std::move(Prepared.Value()), tr("파일 복사"), {}, {}, Background, ShowForeground);
        }
    }
    else if (CrossMove)
    {
        MoveOperationRequest Move;
        Move.conflict_ = Request.conflict_;
        Move.createParents_ = Request.createParents_; Move.destinationName_ = Request.destinationName_;
        Move.selection_ = Request.selection_; Move.selectionRoot_ = Request.selectionRoot_;
        Move.sourceReader_ = Reader; Move.sourceWriter_ = Writer;
        Move.destination_ = Request.destination_; Move.correlationId_ = Request.correlationId_;
        for (const auto& Source : Request.sources_) Move.sources_.push_back(Source.entry_);
        auto Source = ArchiveEndpoint(Model); if (!Source.HasValue()) return Source.Failure(); Move.sourceArchive_ = std::move(Source.Value());
        auto Writer = DestinationWriter(); if (!Writer.HasValue()) return Writer.Failure(); Move.destinationWriter_ = Writer.Value();
        Move.maxBytes_ = Move.sourceArchive_->limits_.maxInputBytes_;
        Started = fileJobs_->Submit(std::move(Move), Invocation.operation_, Deferred, Background);
    }
    else if (ArchiveMutation)
    {
        if (Invocation.parameters_.contains("destinationTab"))
            if (auto Target = DestinationModel(); !Target.HasValue()) return Target.Failure();
        auto Target = ArchiveEndpoint(Model); if (!Target.HasValue()) return Target.Failure();
        if (Request.operation_ != hc::operations::FileOperation::Delete && !SameArchiveContainer(Request.destination_, Target.Value().root_))
            return Error{ErrorCategory::InvalidRequest, "archive-destination-container-mismatch"};
        ArchiveOperationRequest Archive;
        if (Request.createParents_ || !Request.destinationName_.empty()) return Error{ErrorCategory::Unsupported, "archive-nested-target-policy-pending"};
        Archive.conflict_ = Request.conflict_; Archive.confirmDelete_ = Request.confirmDelete_;
        Archive.selection_ = Request.selection_; Archive.selectionRoot_ = Request.selectionRoot_;
        Archive.operation_ = Request.operation_; Archive.archive_ = Target.Value().root_; Archive.destination_ = Request.destination_;
        Archive.limits_ = Target.Value().limits_;
        Archive.sources_ = std::move(Request.sources_); Archive.reader_ = Target.Value().reader_; Archive.begin_ = std::move(Target.Value().begin_); Archive.correlationId_ = Request.correlationId_;
        Started = fileJobs_->Submit(std::move(Archive), Invocation.operation_, Deferred, Background, ShowForeground);
    }
    else
    {
        if (Request.operation_ != hc::operations::FileOperation::Delete)
        {
            auto Writer = DestinationWriter(); if (!Writer.HasValue()) return Writer.Failure(); Request.destinationWriter_ = Writer.Value();
        }
        const auto RenameFrom = Request.operation_ == hc::operations::FileOperation::Rename && NativeTarget && Request.sources_.size() == 1
            ? QString::fromStdString(Request.sources_.front().entry_.locator_.root_) : QString{};
        Started = fileJobs_->Submit(std::move(Request), Invocation.operation_, Deferred, Background, ShowForeground,
            !Invocation.parameters_.contains("companions") || Flag("companions"));
        if (Started.HasValue() && !RenameFrom.isEmpty())
            video_->Rename(Started.Value().id_, RenameFrom, QString::fromStdString(FullTarget.root_));
    }
    if (!Started.HasValue()) return Started.Failure();
    affectedLocations_.emplace(Started.Value().id_, std::move(Affected));
    if (RemoveMembers) {
        jobCompletions_[Started.Value().id_] = [this, Work = std::move(*RemoveMembers), Context = Invocation.context_](const JobResult& Result) mutable {
            const auto& Job = Result.snapshot_;
            if (Job.state_ != JobState::Completed || Job.cancelRequested_ || Job.error_ || Job.skippedItems_ || Job.failedItems_
                || !Job.completedItems_ || !Result.cleanupErrors_.empty()) return;
            submitOnPeer(std::move(Work), Context, tr("압축 파일에서 삭제"), {Context.location_, hc::remote::panel::Outside(Context.location_)});
        };
    }
    if (auto Node = pendingCompletions_.extract(Invocation.correlationId_); !Node.empty()) jobCompletions_[Started.Value().id_] = std::move(Node.mapped());
    rememberJobSelection(Started.Value().id_, Invocation.context_);
    if (Flag("openCreated") && Invocation.id_ == "hc.file.mkdir" && NativeTarget)
        createdFolderNavigation_[Started.Value().id_] = {Invocation.context_.tabId_, Invocation.context_.location_, FullTarget, Model};
    else if (Invocation.id_ == "hc.file.mkdir") {
        const auto& Source = Invocation.context_.location_;
        const bool ArchiveTarget = FullTarget.kind_ == LocatorKind::Archive && SameArchiveContainer(FullTarget, Source);
        if (hc::remote::panel::IsPeer(FullTarget) && !ArchiveTarget)
            createdFileFocus_[Started.Value().id_] = {Invocation.context_.tabId_, Source, Model, hc::remote::panel::LastSegment(FullTarget, {}), false};
        if ((NativeTarget && FullTarget.kind_ == Source.kind_) || ArchiveTarget) {
            const auto SourcePath = QString::fromStdString(ArchiveTarget ? Source.nesting_.back().entry_ : Source.root_);
            const auto TargetPath = QString::fromStdString(ArchiveTarget ? FullTarget.nesting_.back().entry_ : FullTarget.root_);
            const auto Relative = QDir::fromNativeSeparators(QDir(SourcePath).relativeFilePath(TargetPath));
            // Nested creation focuses the child visible in the original panel.
            if (!QDir::isAbsolutePath(Relative) && Relative != "." && Relative != ".." && !Relative.startsWith("../"))
                createdFileFocus_[Started.Value().id_] = {Invocation.context_.tabId_, Source, Model, Relative.section('/', 0, 0), false};
        }
    }
    if (Remember && !hc::ui::FileOperationDialog::RememberTarget(QString::fromStdString(RecentProvider), QString::fromStdString(RecentTarget.root_)))
        if (auto* Window = qobject_cast<QMainWindow*>(mainWidget().data())) Window->statusBar()->showMessage(tr("작업을 제출했으나 최근 대상 경로를 저장하지 못했습니다."), 6000);
    return CommandOutcome{CommandOutcome::Status::Accepted, Started.Value().id_};
}


void CommandUiBridge::PromptFileTools(bool Rename, const QModelIndex& Index, const QString& Preset, hc::tag::TagView* Tags)
{
    const auto Context = Tags ? Capture(Index) : captureFiles(Index, false);
    auto* Model = findModel(Context.tabId_);
    if (!Model || !Model->GetRoot() || !Model->CanUseSnapshot()) return;
    if (!Rename && Model->IsSearchResults()) return;
    const auto RemoveSelection = captureSelectionRemoval(Context);
    const auto Folder = QString::fromStdString(Context.location_.root_);
    // preset=… plans without the dialog and opens it only for conflicts, errors or nothing to rename.
    const auto StartRename = [&Preset](hc::ui::BatchRenameDialog& Dialog) {
        if (!Preset.isEmpty()) { if (Dialog.ApplyPreset(Preset) && Dialog.RunWithoutDialog()) return; }
        else Dialog.ApplyStartRules();
        Dialog.exec();
    };    const bool Supported = Model->IsSearchResults() || Context.location_.kind_ == LocatorKind::Local || Context.location_.kind_ == LocatorKind::Smb;
    // The location and selection are immutable across the nested dialog loop.
    const auto Refresh = [Guard = QPointer<CommandUiBridge>(this), Folder, Kind = Context.location_.kind_] {
        if (!Guard || !Guard->mainWidget()) return;
        for (auto* M : Guard->openModels())
            if (M->GetRoot() && !M->IsLoading() && M->GetRoot()->ReadLocation(M->GetCurrentPathWithRoot()).kind_ == Kind
                && QDir::cleanPath(M->GetCurrentPathWithRoot()).compare(QDir::cleanPath(Folder), Qt::CaseInsensitive) == 0) M->Refresh();
    };
    if (!Rename) {
        auto Reader = Model->SnapshotProvider(); const auto Kind = Context.location_.kind_;
        if (Supported && !Reader) Reader = MakeNativeReadProvider(Kind);
        auto Writer = Kind == LocatorKind::Plugin ? Model->GetRoot()->WriteProvider() : Supported ? MakeNativeWritableStorage(Kind, Reader) : nullptr;
        hc::ui::NewFileDialog Dialog(Folder, bool(Writer), mainWidget());
        if (Writer) Dialog.SetProvider(Writer, Context.location_, [this, Context, RemoveSelection, ModelGuard = QPointer<CFSModel>(Model)](hc::operations::PreparedJob Job) {
            const auto Name = QFileInfo(QString::fromStdString(Job.request_.metadata_.destination_)).fileName();
            auto Submitted = fileJobs_->Submit(std::move(Job), tr("새 파일 · %1").arg(Name));
            if (Submitted.HasValue()) {
                affectedLocations_[Submitted.Value().id_] = {Context.location_};
                createdFileFocus_[Submitted.Value().id_] = {Context.tabId_, Context.location_, ModelGuard, Name, false};
                if (RemoveSelection) jobSelections_[Submitted.Value().id_] = RemoveSelection;
            }
            return Submitted;
        }, [this](const std::string& Id) { fileJobs_->Scheduler().Cancel(Id); });
        if (Dialog.exec() != QDialog::Accepted) return;
        Refresh();
        if (Dialog.OpenEditor()) {
            // Never shell-open a new executable/script template. The explicit text
            // editor receives the successfully created filename as one argument.
            if (!hc::ui::StartChildProcess(Dialog.EditorProgram(), Dialog.EditorArguments(), QFileInfo(Dialog.CreatedPath()).absolutePath()))
                hc::ui::MessageDialog::warning(mainWidget(), tr("편집기 열기 실패"), tr("파일은 생성되었으나 텍스트 편집기를 시작하지 못했습니다."));
        }
        return;
    }
    if (Context.location_.kind_ == LocatorKind::Plugin && hc::remote::panel::IsRemote(Context.location_)) {
        using namespace hc::operations;
        auto Writer = Model->GetRoot()->WriteProvider();
        if (!Writer || !Model->SnapshotProvider()) return;
        hc::ui::BatchRenameDialog::ArchiveInput Input;
        auto& Request = Input.request_;
        Request.operation_ = hc::operations::FileOperation::Rename;
        Request.destination_ = Context.location_;
        Request.reader_ = Model->SnapshotProvider();
        if (!Context.selectionManifest_) for (const auto& At : SelectedEntries(Model, Context)) {
            const auto Item = Model->GetFileInfo(At);
            if (!Item || !Item->storageEntry_ || Item->Name_ == "..") return;
            Request.sources_.push_back({*Item->storageEntry_, Request.reader_, Writer});
        }
        const auto Resolve = hc::remote::panel::NewName(Context.location_,
            hc::settings::AppSettings().CommittedObject()["connections"].toObject());
        Input.submit_ = [this, Writer, Resolve, RemoveSelection](ArchiveOperationRequest Batch, bool Background) -> Result<JobHandle> {
            auto Work = std::make_unique<hc::remote::panel::RenameBatch>();
            Work->writer_ = Writer;
            for (size_t I = 0; I < Batch.sources_.size(); ++I) {
                const auto Target = Resolve(QString::fromStdString(Batch.renameNames_.at(I)));
                if (!Target) return Error{ErrorCategory::InvalidRequest, "unsafe-destination-name"};
                Work->moves_.emplace_back(std::move(Batch.sources_[I].entry_), *Target);
            }
            if (Work->moves_.empty()) return Error{ErrorCategory::InvalidRequest, "empty-rename"};
            PreparedJob Job;
            Job.request_.metadata_ = {tr("다중 이름 변경").toStdString(), Batch.destination_.root_, {}, {}, {}, JobKind::BatchRename};
            Job.request_.resourceLanes_ = {FileOperationLane(Batch.destination_)};
            Job.task_ = std::move(Work);
            auto Started = fileJobs_->Submit(std::move(Job), tr("다중 이름 변경"), {}, {}, Background, !Background);
            if (Started.HasValue()) {
                affectedLocations_[Started.Value().id_] = {Batch.destination_};
                if (RemoveSelection) jobSelections_[Started.Value().id_] = RemoveSelection;
            }
            return Started;
        };
        hc::ui::BatchRenameDialog Dialog({}, true, mainWidget(), Context.selectionManifest_, fileJobs_, std::move(Input));
        StartRename(Dialog);
        return;
    }
    if (Context.location_.kind_ == LocatorKind::Archive) {
        using namespace hc::operations;
        if (archiveChanging(Context.location_)) return;
        const auto Endpoint = ArchiveEndpoint(Model, true);
        if (!Endpoint.HasValue() || !SameArchiveContainer(Context.location_, Endpoint.Value().root_)) {
            hc::ui::MessageDialog::information(mainWidget(), tr("다중 이름 변경"), tr("현재 압축 처리기에서 내부 이름 변경을 지원하지 않습니다."));
            return;
        }
        ArchiveOperationRequest Request;
        Request.operation_ = hc::operations::FileOperation::Rename;
        Request.archive_ = Endpoint.Value().root_;
        Request.destination_ = Context.location_;
        Request.reader_ = Endpoint.Value().reader_;
        Request.begin_ = Endpoint.Value().begin_;
        Request.limits_ = Endpoint.Value().limits_;
        if (!Context.selectionManifest_) for (const auto& At : SelectedEntries(Model, Context)) {
            const auto Item = At.isValid() ? Model->GetFileInfo(At) : nsHC::TySpFileSource{};
            if (!Item || !Item->storageEntry_) {
                hc::ui::MessageDialog::information(mainWidget(), tr("다중 이름 변경"), tr("선택 이후 압축 파일 목록이 변경되었습니다."));
                return;
            }
            Request.sources_.push_back({*Item->storageEntry_, Request.reader_, {}});
        }
        auto Parent = Locator{Request.archive_.root_.starts_with("//") || Request.archive_.root_.starts_with("\\\\")
            ? LocatorKind::Smb : LocatorKind::Local, QFileInfo(Folder).absolutePath().toStdString()};
        auto Shown = std::make_shared<std::shared_ptr<IStorageProvider>>(Request.reader_);
        hc::ui::BatchRenameDialog::ArchiveInput Input{std::move(Request),
            [this, Location = Context.location_, Parent, RemoveSelection](ArchiveOperationRequest Job, bool Background) {
                // The dialog shows the progress. It opens the job window only for the background.
                auto Started = fileJobs_->Submit(std::move(Job), {}, false, Background, false);
                if (Started.HasValue()) {
                    affectedLocations_[Started.Value().id_] = {Location, Parent};
                    if (RemoveSelection) jobSelections_[Started.Value().id_] = RemoveSelection;
                }
                return Started;
            },
            [this, Location = Context.location_, Model = QPointer<CFSModel>(Model), Shown](std::function<void(std::optional<ArchiveOperationRequest>)> Done) {
                // The finished job refreshes the panel, which opens the changed archive with a new reader.
                auto* Poll = new QTimer(this); Poll->setInterval(50);
                connect(Poll, &QTimer::timeout, this, [Poll, Location, Model, Shown, Done = std::move(Done), Until = QDeadlineTimer(30000)] {
                    const bool Waiting = Model && !Until.hasExpired() && (Model->IsLoading() || Model->SnapshotProvider() == *Shown);
                    if (Waiting) return;
                    std::optional<ArchiveOperationRequest> Request;
                    if (Model && !Model->IsLoading() && Model->SnapshotProvider() != *Shown)
                        if (const auto Endpoint = ArchiveEndpoint(Model, true); Endpoint.HasValue() && SameArchiveContainer(Location, Endpoint.Value().root_)) {
                            Request.emplace(); Request->operation_ = hc::operations::FileOperation::Rename;
                            Request->archive_ = Endpoint.Value().root_; Request->destination_ = Location; Request->reader_ = Endpoint.Value().reader_;
                            Request->begin_ = Endpoint.Value().begin_; Request->limits_ = Endpoint.Value().limits_;
                            *Shown = Request->reader_;
                        }
                    Poll->stop(); Poll->deleteLater(); Done(std::move(Request));
                });
                Poll->start();
            }};
        hc::ui::BatchRenameDialog Dialog({}, true, mainWidget(), Context.selectionManifest_, fileJobs_, std::move(Input));
        StartRename(Dialog);
        return;
    }
    if (Tags) {
        if (!Rename || !Supported) return;
        QStringList Paths;
        for (int I : Tags->Selected()) Paths.append(Tags->Model()->Row(I).path_);
        if (Paths.isEmpty()) return;
        hc::ui::BatchRenameDialog Dialog(Paths, Supported, mainWidget(), {}, fileJobs_);
        // The dialog can close while a background job or its undo is still running.
        Dialog.onSubmitted_ = [this, Guard = QPointer<hc::tag::TagView>(Tags)](const std::string& Id) {
            if (Guard) Guard->BatchStarted();
            tagRenames_[Id] = Guard;
        };
        Dialog.SetSelectionOrder(Paths);
        StartRename(Dialog);
        return;
    }
    QStringList Paths, Order;
    QHash<QString, QString> PathOf;
    for (const auto& At : SelectedEntries(Model, Context)) {
        if (!At.isValid()) continue;
        const auto Path = Model->GetFileFullPath(At); Paths.append(Path);
        if (const auto Item = Model->GetFileInfo(At); Item && Item->storageEntry_) PathOf.insert(hc::workspace::SelectionKey(*Item->storageEntry_), Path);
    }
    // [C] numbers follow the order the files were picked in the panel (Space · Insert · Ctrl+click).
    if (auto* Panel = PanelOf(Model))
        if (auto* View = qobject_cast<CGridView*>(Panel->GetFocusView(Panel->CurrentTabIndex())); View && View->BaseModel() == Model)
            for (const auto& Key : View->SelectionOrderKeys()) if (const auto It = PathOf.constFind(Key); It != PathOf.cend()) Order.append(*It);
    hc::ui::BatchRenameDialog Dialog(Paths, Supported, mainWidget(), Context.selectionManifest_, fileJobs_);
    Dialog.onSubmitted_ = [this, RemoveSelection](const std::string& Id) { if (RemoveSelection) jobSelections_[Id] = RemoveSelection; };
    // Native folders refresh from job completion even if the dialog has closed.
    // Search results can have a different base from the folder in the journal.
    if (Model->IsSearchResults()) Dialog.onChanged_ = Refresh;
    Dialog.SetSelectionOrder(Order);
    StartRename(Dialog);
}

void CommandUiBridge::PromptLinkCreation(const QModelIndex& Index)
{
    const auto Context = captureFiles(Index, false);
    auto* Model = findModel(Context.tabId_);
    if (!Model || !Model->GetRoot() || !Model->CanUseSnapshot()) return;
    QString Destination, Base;
    if (!Model->IsSearchResults() && (Context.location_.kind_ == LocatorKind::Local || Context.location_.kind_ == LocatorKind::Smb))
        Base = QString::fromStdString(Context.location_.root_);
    if (auto* Target = targetFolder(Model)) {
        const auto Location = Target->GetRoot()->ReadLocation(Target->GetCurrentPathWithRoot());
        if (Location.kind_ == LocatorKind::Local || Location.kind_ == LocatorKind::Smb)
            Destination = QDir::fromNativeSeparators(QString::fromStdString(Location.root_)) + '/';
    }
    std::vector<EntrySnapshot> Entries;
    if (!Context.selectionManifest_) for (const auto& At : SelectedEntries(Model, Context)) {
        const auto Item = At.isValid() ? Model->GetFileInfo(At) : nsHC::TySpFileSource{};
        if (Item && Item->storageEntry_ && Item->Name_ != "..") Entries.push_back(*Item->storageEntry_);
    }
    using Loaded = Result<std::vector<EntrySnapshot>>;
    const auto RemoveSelection = captureSelectionRemoval(Context);
    auto* Watcher = new QFutureWatcher<Loaded>(this);
    connect(Watcher, &QFutureWatcher<Loaded>::finished, this, [this, Watcher, Destination, Base, RemoveSelection, Origin = CaptureOrigin()] {
        CommandScope Frame(*this, Origin);
        auto Result = Watcher->result(); Watcher->deleteLater();
        // 만들 원본은 이미 정해졌다. 그 사이 목록이 새로 고쳐져도 그대로 만든다.
        if (!Origin.window_ || !Origin.window_->Main()) return;
        if (!Result.HasValue()) { hc::ui::MessageDialog::warning(mainWidget(), tr("링크 만들기"), hc::ui::ErrorText(Result.Failure())); return; }
        if (Result.Value().empty()) return;
        hc::links::Request Request; Request.destination_ = Destination; int Directories = 0;
        for (const auto& Entry : Result.Value()) {
            if ((Entry.locator_.kind_ != LocatorKind::Local && Entry.locator_.kind_ != LocatorKind::Smb)
                || !Entry.locator_.nesting_.empty() || (Entry.attributes_ & FILE_ATTRIBUTE_REPARSE_POINT)) {
                hc::ui::MessageDialog::warning(mainWidget(), tr("링크 만들기"), tr("실제 파일과 폴더만 지원합니다. 기존 링크·압축 내부·가상 항목을 제외하세요.")); return;
            }
            Request.sources_.append(QString::fromStdString(Entry.locator_.root_)); if (Entry.directory_) ++Directories;
        }
        hc::ui::LinkCreationDialog Dialog(Request, Directories, Base, mainWidget());
        if (Dialog.exec() != QDialog::Accepted) return;
        if (!Origin.window_ || !Origin.window_->Main()) return;
        Request = Dialog.Request(); Request.elevation_ = fileJobs_->ElevationService();
        const auto Folder = Request.targetIsName_ ? QFileInfo(Request.destination_).absolutePath() : Request.destination_;
        Locator Affected{Folder.startsWith("//") || Folder.startsWith("\\\\") ? LocatorKind::Smb : LocatorKind::Local, Folder.toStdString()};
        auto Submitted = fileJobs_->Submit(hc::links::Prepare(Request), tr("링크 만들기"));
        if (!Submitted.HasValue()) { hc::ui::MessageDialog::warning(mainWidget(), tr("링크 만들기"), hc::ui::ErrorText(Submitted.Failure())); return; }
        affectedLocations_[Submitted.Value().id_] = {Affected};
        if (RemoveSelection) jobSelections_[Submitted.Value().id_] = RemoveSelection;
        hc::ui::FileOperationDialog::RememberTarget(Affected.kind_ == LocatorKind::Smb ? "smb" : "local", Request.destination_);
    });
    Watcher->setFuture(QtConcurrent::run([Entries = std::move(Entries), Manifest = Context.selectionManifest_]() mutable -> Loaded {
        if (Manifest) for (uint64_t Offset = 0; Offset < Manifest->Count();) {
            auto Page = Manifest->Read(Offset, 256, {}); if (!Page.HasValue()) return Page.Failure();
            if (Page.Value().entries_.empty()) return Error{ErrorCategory::StaleRevision, "link-selection-changed"};
            Offset += Page.Value().entries_.size();
            Entries.insert(Entries.end(), Page.Value().entries_.begin(), Page.Value().entries_.end());
        }
        return Entries;
    }));
}

void CommandUiBridge::AllowInternetBlock(const QModelIndex& Index)
{
    const auto Context = captureFiles(Index, false);
    auto* Model = findModel(Context.tabId_);
    if (!Model || !Model->GetRoot() || !Model->CanUseSnapshot()
        || (Context.location_.kind_ != LocatorKind::Local && Context.location_.kind_ != LocatorKind::Smb)) return;
    std::vector<EntrySnapshot> Entries;
    if (!Context.selectionManifest_) for (const auto& At : SelectedEntries(Model, Context)) {
        const auto Entry = At.isValid() ? Model->GetFileInfo(At) : nsHC::TySpFileSource{};
        if (Entry && Entry->storageEntry_ && Entry->Name_ != "..") Entries.push_back(*Entry->storageEntry_);
    }
    if (Entries.empty() && !Context.selectionManifest_) return;
    auto Reader = Model->SnapshotProvider();
    if (!Reader) Reader = MakeNativeReadProvider(Context.location_.kind_);
    const auto Stop = std::make_shared<std::stop_source>();
    auto* Progress = new QProgressDialog(tr("인터넷 파일 차단을 해제하고 있습니다…"), tr("중지"), 0, 0, mainWidget());
    hc::ui::InstallDialogOutline(Progress);
    Progress->setWindowTitle(tr("인터넷 파일 차단 해제"));
    Progress->setWindowModality(Qt::WindowModal);
    Progress->setMinimumDuration(0);
    Progress->show();
    connect(Progress, &QProgressDialog::canceled, this, [Stop] { Stop->request_stop(); });
    connect(this, &QObject::destroyed, Progress, [Stop] { Stop->request_stop(); });
    struct Outcome { int changed_ = 0, unchanged_ = 0, failed_ = 0; bool complete_ = false; QStringList errors_, unblockedPaths_; };
    auto* Watcher = new QFutureWatcher<Outcome>(this);
    connect(Watcher, &QFutureWatcher<Outcome>::finished, this, [this, Watcher, Progress = QPointer<QProgressDialog>(Progress), Stop,
        Location = Context.location_, RemoveSelection = captureSelectionRemoval(Context), Origin = CaptureOrigin()] {
        CommandScope Frame(*this, {NotifyAt(Origin)});
        const auto Result = Watcher->result(); Watcher->deleteLater();
        if (Progress) { const QSignalBlocker Block(Progress); Progress->close(); Progress->deleteLater(); }
        if (Result.complete_ && !Stop->stop_requested() && RemoveSelection) RemoveSelection();
        // Removing an ADS can leave both size and mtime unchanged. Discard shared
        // values and outstanding cache tickets even if the tab has navigated away.
        auto& Cache = hc::columns::ValueCache::Shared();
        for (const auto& Path : Result.unblockedPaths_) {
            Cache.Invalidate(Path + QChar(0) + "zone");
            Cache.Invalidate(Path + QChar(0) + "streams");
        }
        if (!Result.unblockedPaths_.isEmpty()) for (auto* M : openModels())
            if (M->GetRoot() && M->WorkspaceLocation() == Location) M->ForceRefresh();
        const auto Summary = tr("인터넷 파일 차단 해제: 변경 %1개 · 표시 없음 %2개 · 실패/제외 %3개%4")
            .arg(Result.changed_).arg(Result.unchanged_).arg(Result.failed_).arg(Stop->stop_requested() ? tr(" · 중지됨") : QString{});
        if (auto* Window = qobject_cast<QMainWindow*>(mainWidget().data())) Window->statusBar()->showMessage(Summary, 8000);
        if (Result.failed_) hc::ui::MessageDialog::warning(mainWidget(), tr("인터넷 파일 차단 해제"), Summary + "\n\n" + Result.errors_.join('\n'));
    });
    Watcher->setFuture(QtConcurrent::run([Entries = std::move(Entries), Reader, Manifest = Context.selectionManifest_, Stop]() mutable {
        Outcome Result;
        OperationContext Operation; Operation.stopToken_ = Stop->get_token();
        const auto Plan = hc::attributes::Collect(std::move(Entries), Reader, false, Operation,
            [](const EntrySnapshot&, bool) { return hc::attributes::Decision::Skip; }, Manifest);
        for (const auto& Issue : Plan.issues_) {
            ++Result.failed_;
            if (Result.errors_.size() < 10) Result.errors_.append(QString::fromStdString(Issue.entry_.locator_.root_) + ": " + Issue.detail_);
        }
        if (Plan.blocked_ || Plan.cancelled_) return Result;
        for (const auto& Entry : Plan.entries_) {
            if (Stop->stop_requested()) break;
            const auto Path = QString::fromStdString(Entry.locator_.root_);
            bool Changed = false;
            const auto Error = hc::files::RemoveInternetBlock(Path, Changed);
            if (Error == ERROR_SUCCESS) {
                Result.unblockedPaths_.append(QDir::toNativeSeparators(Path));
                if (Changed) ++Result.changed_; else ++Result.unchanged_;
            } else {
                ++Result.failed_;
                if (Result.errors_.size() < 10) Result.errors_.append(tr("%1: Windows 오류 %2").arg(Path).arg(Error));
            }
        }
        Result.complete_ = !Stop->stop_requested() && !Result.failed_ && Result.changed_ + Result.unchanged_ > 0;
        return Result;
    }));
}

void CommandUiBridge::PromptFileAttributes(const QModelIndex& Index)
{
    const auto Context = captureFiles(Index, false);
    auto* Model = findModel(Context.tabId_);
    if (!Model || !Model->GetRoot() || !Model->CanUseSnapshot()) return;
    if (Context.location_.kind_ == LocatorKind::Plugin && (Context.location_.root_.starts_with("sftp://") || hc::wfx::IsWfx(Context.location_))) {
        std::vector<EntrySnapshot> Remote;
        if (!Context.selectionManifest_) for (const auto& At : SelectedEntries(Model, Context)) {
            const auto Entry = At.isValid() ? Model->GetFileInfo(At) : nsHC::TySpFileSource{};
            if (Entry && Entry->storageEntry_ && Entry->Name_ != "..") Remote.push_back(*Entry->storageEntry_);
        }
        const QPointer<CFSModel> Guard(Model);
        if (promptPermissions(Context.location_, Remote) && Guard) RefreshChangedLocations(Guard, {Context.location_});
        return;
    }
    if (!Model->IsSearchResults() && !Model->IsRecycleView() && Context.location_.kind_ != LocatorKind::Local && Context.location_.kind_ != LocatorKind::Smb) {
        hc::ui::MessageDialog::information(mainWidget(), tr("속성 변경"), tr("이 저장소에서는 속성 변경을 지원하지 않습니다.")); return;
    }
    std::vector<EntrySnapshot> Entries;
    if (!Context.selectionManifest_) for (const auto& At : SelectedEntries(Model, Context)) {
        const auto Entry = At.isValid() ? Model->GetFileInfo(At) : nsHC::TySpFileSource{};
        if (Entry && Entry->storageEntry_ && Entry->Name_ != "..") Entries.push_back(*Entry->storageEntry_);
    }
    if (Entries.empty() && !Context.selectionManifest_) { hc::ui::MessageDialog::information(mainWidget(), tr("속성 변경"), tr("변경할 파일이나 폴더를 선택하세요.")); return; }
    auto Reader = Model->SnapshotProvider(); if (!Reader) Reader = MakeNativeReadProvider(Context.location_.kind_);
    if (Model->IsRecycleView()) Reader = MakeNativeReadProvider(LocatorKind::Local);
    if (Model->IsSearchResults() && !Entries.empty()) {
        Reader = Model->ProviderFor(Entries.front());
        for (const auto& Entry : Entries) if (Model->ProviderFor(Entry) != Reader) {
            hc::ui::MessageDialog::information(mainWidget(), tr("속성 변경"), tr("로컬 파일과 네트워크 파일의 속성은 각각 선택하여 변경하세요.")); return;
        }
    }
    const QPointer<CmpPanel> Panel = PanelOf(Model);
    const auto RemoveSelection = captureSelectionRemoval(Context);
    hc::ui::FileAttributesDialog Dialog(std::move(Entries), Reader, Context.selectionManifest_, mainWidget());
    Dialog.onApplied_ = RemoveSelection;
    Dialog.exec();
    if (Dialog.Changed()) {
        const auto Folder = hc::attributes::Key(Context.location_);
        for (auto* M : openModels()) if (M->GetRoot() && !M->IsLoading()) {
            const auto Location = M->WorkspaceLocation(); const auto Path = hc::attributes::Key(Location);
            if (Location.kind_ == Context.location_.kind_ && (Path == Folder || Path.startsWith(Folder + '/'))) M->Refresh();
        }
    }
    if (Panel) if (auto* View = qobject_cast<CGridView*>(Panel->GetFocusView(Panel->CurrentTabIndex()))) View->EnsureKeyboardFocusOnView();
}
