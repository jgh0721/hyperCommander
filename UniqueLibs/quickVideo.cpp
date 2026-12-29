#include "stdafx.h"
#include "quickVideo.hpp"

/// 모듈
#include "commandUiBridge.hpp"
/// UIs
#include "UIs/cmpPanel.hpp"
#include "UIs/dlgMain.hpp"
#include "UIs/panelSet.hpp"
#include "UIs/soloMode.hpp"
#include "UIs/workspaceManager.hpp"
#include "UIs/workspacePage.hpp"
#include "UIs/Components/cmpView.hpp"
#include "video/ui/videoPlayerWidget.hpp"
#include "video/ui/subtitleDialog.hpp"
#include "storageProviders.hpp"
/// 기타 헤더파일
#include "commandUiConfig.hpp"
#include "commandMgr.hpp"
/// 고유 라이브러리
#include "audio/audioSession.hpp"
#include "automation/backgroundController.hpp"
#include "builtInFsModel.hpp"
#include "document/documentOpenController.hpp"
#include "errorPresentation.hpp"
#include "fileAttributes.hpp"
#include "nativeMaterializer.hpp"
#include "plugin/wfxMount.hpp"
#include "qtViewerHost.hpp"
#include "qtPluginHostSettings.hpp"
#include "qtWorkspaceState.hpp"
#include "video/service/videoHost.hpp"
#include "video/videoFormats.hpp"
/// 공통 라이브러리
#include "commonLibs/operations/itemOutcomeStore.hpp"
#include "commonLibs/storage/nativeNetworkPath.hpp"
/// 외부 라이브러리
#include <QtitanGrid.h>
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDesktopServices>
#include <QEvent>
#include <QEventLoop>
#include <QFutureWatcher>
#include <QLoggingCategory>
#include <QScopeGuard>
#include <QtConcurrent>

DECLARE_CMNLIBSV2_NAMESPACE
Q_LOGGING_CATEGORY(quickVideoLog, "hc.video.quick")

namespace
{
    using namespace hc::storage;
    using namespace hc::video;
    using Content = std::shared_ptr<ProviderContentSource>;

    CGridView* GridFor(CmpPanel* Panel)
    {
        return Panel ? qobject_cast<CGridView*>(Panel->GetFocusView(Panel->CurrentTabIndex())) : nullptr;
    }

    QModelIndex SourceRow(const Qtitan::GridRow& Row)
    {
        if (!Row.isValid() || Row.type() != Qtitan::GridRow::DataRow) return {};
        auto Index = Row.modelIndex(0);
        while (const auto* Proxy = qobject_cast<const QAbstractProxyModel*>(Index.model()))
            Index = Proxy->mapToSource(Index);
        return Index;
    }

    QString PreviewKey(CFSModel* Model, const EntrySnapshot& Entry)
    {
        return Model->property("hc.tabId").toString() + QString::fromStdString(Serialize(Entry.id_) + Serialize(Entry.locator_));
    }

    bool NativeFile(const EntrySnapshot& Entry)
    {
        return Entry.locator_.kind_ == LocatorKind::Local || Entry.locator_.kind_ == LocatorKind::Smb;
    }

    QString ItemKey(const EntrySnapshot& Entry)
    {
        return NativeFile(Entry) ? QString::fromStdString(Entry.locator_.root_)
                                 : QString::fromStdString(Serialize(Entry.locator_)) + hc::workspace::SelectionKey(Entry);
    }

    QString Normalized(const QString& Path)
    {
        return QDir::cleanPath(QDir::fromNativeSeparators(Path)).toCaseFolded();
    }

    bool Under(const QString& Path, const QStringList& Roots)
    {
        if (Path.isEmpty()) return false;
        const auto File = Normalized(Path);
        for (const auto& Root : Roots)
            if (File == Root || File.startsWith(Root.endsWith('/') ? Root : Root + '/')) return true;
        return false;
    }

    bool Matches(const OpenRequest& Media, const EntrySnapshot& Entry)
    {
        return NativeFile(Entry) ? Normalized(Media.path_) == Normalized(ItemKey(Entry)) : Media.itemKey_ == ItemKey(Entry);
    }

    struct ReleaseTarget {
        Content source_;
        QString path_;
        std::optional<bool> removed_;
        std::optional<EntrySnapshot> entry_;
        std::string locator_;
    };

    // Outcomes can live in a paged store. Read it and verify missing entries
    // off the UI thread while the paths are still reserved.
    std::pair<bool, bool> RemovedSources(ReleaseTarget Panel, ReleaseTarget Pip,
        const std::shared_ptr<hc::operations::IItemOutcomeStore>& Store,
        const std::vector<hc::operations::ItemOutcome>& Items)
    {
        for (auto* Target : {&Panel, &Pip}) {
            if (!Target->source_) continue;
            Target->entry_ = Target->source_->Describe();
            Target->locator_ = Serialize(Target->entry_->locator_);
        }
        const auto Inspect = [&](const auto& Page) {
            for (const auto& Item : Page) {
                for (auto* Target : {&Panel, &Pip}) {
                    if (Target->removed_ || Target->path_.isEmpty()) continue;
                    if (Item.source_ && Target->entry_) {
                        const auto& Source = *Target->entry_;
                        if (Source.id_ != Item.source_->id_ && Source.locator_ != Item.source_->locator_) continue;
                    } else if (Item.source_ || Target->locator_.empty() || Target->locator_ != Item.item_) {
                        const auto Path = Item.source_ ? QString::fromStdString(Item.source_->locator_.root_)
                            : QString::fromStdString(Item.item_);
                        if (Normalized(Path) != Normalized(Target->path_)) continue;
                    }
                    Target->removed_ = Item.sourceRemoved_;
                }
            }
        };
        const auto Context = OperationContext::WithStallLimit({}, std::chrono::seconds(30));
        if (Store) {
            const auto Total = Store->Count();
            for (std::uint64_t Offset = 0; Offset < Total; ) {
                if ((Panel.path_.isEmpty() || Panel.removed_) && (Pip.path_.isEmpty() || Pip.removed_)) break;
                const auto Page = Store->Read(Offset, 256, Context);
                if (!Page.HasValue() || Page.Value().items_.empty()) break;
                Inspect(Page.Value().items_);
                Offset += Page.Value().items_.size();
                if (Page.Value().end_) break;
            }
        } else Inspect(Items);
        const auto Removed = [&](const ReleaseTarget& Target) {
            if (Target.removed_) return *Target.removed_;
            if (Target.path_.isEmpty()) return false;
            if (Target.source_) return !Target.source_->Verify(Context).get().HasValue();
            return !QFileInfo::exists(Target.path_);
        };
        return {Removed(Panel), Removed(Pip)};
    }

    QString Suffix(const EntrySnapshot& Entry)
    {
        return QFileInfo(QString::fromStdString(Entry.name_)).suffix().toLower();
    }

    bool Probe(const Content& File, const QStringList& Extensions, std::stop_token Token)
    {
        const auto Ext = Suffix(File->Describe());
        QByteArray Bytes;
        if (Ext == "ts" || Ext == "vob") {
            OperationContext Context;
            Context.stopToken_ = Token;
            Context.deadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            Context.maxReadBytes_ = 512;
            auto Stream = File->OpenRead(Context).get();
            if (!Stream.HasValue()) return false;
            while (Bytes.size() < 512 && !Context.Check({})) {
                const auto Chunk = Stream.Value()->Read(512 - Bytes.size(), Context).get();
                if (!Chunk.HasValue()) return false;
                const auto& Part = Chunk.Value().bytes_;
                if (Part.empty() || Part.size() > size_t(512 - Bytes.size())) break;
                Bytes.append(reinterpret_cast<const char*>(Part.data()), qsizetype(Part.size()));
                if (Chunk.Value().eof_) break;
            }
            if (Context.Check({}) || !File->Verify(Context).get().HasValue()) return false;
            const auto* Data = reinterpret_cast<const std::byte*>(Bytes.constData());
            File->RememberPrefix({Data, Data + Bytes.size()}, Stream.Value());
        }
        return IsVideoDocument(Ext, Bytes, Extensions);
    }

    bool Playing(const PlaybackSnapshot& S)
    {
        return S.state_ == State::Playing || S.state_ == State::Buffering;
    }

    EndAction EndSetting(const QJsonObject& Settings)
    {
        const auto Value = Settings.value("atEnd");
        return Value == "next" ? EndAction::Next : Value == "repeat" ? EndAction::Repeat : EndAction::Stop;
    }
}

using namespace hc::video;
using namespace hc::storage;

QuickVideo::QuickVideo(CommandUiBridge* Owner) : QObject(Owner), owner_(Owner),
    client_(new VideoClient(hc::settings::Paths().directory_, this))
{
    Reload();
    connect(TyStCommandMgr::GetInstance(), &CCommandMgr::ShortcutsChanged, this, &QuickVideo::Reload);
    connect(client_, &VideoClient::LastChanged, this, [this](const QString& Id) {
        if (Id.isEmpty()) videoLast_ = false;
        owner_->refreshAudioActions();
    });
    connect(client_, &VideoClient::PlaybackStarted, this, [this] {
        videoLast_ = true;
        auto* Audio = owner_->audio_;
        if (settings_.value("pauseAudioPreview").toBool(true) && Audio->IsActive()) {
            if (Audio->State() == hc::audio::SessionState::Playing) Audio->PlayPause();
            else if (Audio->State() != hc::audio::SessionState::Paused) Audio->Stop();
        }
        owner_->refreshAudioActions();
    });
    connect(owner_->audio_, &hc::audio::AudioSession::sigStateChanged, this, [this] {
        const bool Active = owner_->audio_->State() == hc::audio::SessionState::Playing;
        if (!std::exchange(audioPlaying_, Active) && Active) {
            videoLast_ = false;
            if (HasLast()) Control(Action::Pause);
        }
    });
    connect(client_, &VideoClient::StepRequested, this, [this](Session* Target, int Direction) {
        if (session_ == Target) step(Direction, false, current_);
    });
    connect(client_, &VideoClient::PipStepRequested, this, [this](int Direction, const Request& Media) {
        if (client_->OwnsPip()) step(Direction, true, Media);
    });
    connect(client_, &VideoClient::PipReturnRequested, this, [this](const Request& Media) {
        if (client_->OwnsPip()) take(Media, false);
    });
    connect(client_, &VideoClient::PipReplaceRejected, this, [this](const QString& Key) {
        if (!replacing_ || replacing_->expected_ != Key) return;
        replacing_.reset();
        sending_ = false;
    });
    connect(client_, &VideoClient::PipChanged, this, [this](const QString& Id, bool Released) {
        const auto Refresh = qScopeGuard([this] { owner_->refreshAudioActions(); });
        if (Id != client_->PipId()) return;
        if (!client_->OwnsPip()) pendingTake_.reset();
        if (sending_ && client_->OwnsPip() && !Id.isEmpty()) {
            const bool Replaced = replacing_.has_value();
            if (Replaced) {
                if (replacing_->expected_ == Id) return;
                pip_ = std::move(replacing_->media_);
                pipContent_ = std::move(replacing_->content_);
                pipLease_ = std::move(replacing_->lease_);
                pipSize_ = replacing_->size_;
                replacing_.reset();
            }
            sending_ = false;
            pipId_ = Id;
            if (player_ && current_.itemKey_ == pip_.itemKey_ && shown_) shown_->SetVideoAway(true);
            if (auto Pending = std::exchange(pendingTake_, {}); Pending && !Replaced && player_
                && current_.itemKey_ == pip_.itemKey_ && client_->PipRequest()->path_ == pip_.path_) {
                requestTake(*Pending);
            }
            if (!Replaced) return;
            // 숨은 미리 보기는 돌아왔을 때 맞춘다.
            if (hidden()) {
                if (auto* State = stateOf(shown_)) State->key_.clear();
            } else if (owner_->quick().view_) {
                owner_->quick().key_.clear();
                owner_->refreshPreview();
            }
        } else if (client_->OwnsPip() && !Id.isEmpty() && pipId_ != Id) {
            // A child viewer exited or this main client joined an orphaned PIP.
            // The host supplies the request only to the owner of this key.
            pipLoading_.request_stop();
            pipSource_.clear();
            pipLease_.reset();
            pipContent_.reset();
            pipSize_ = -1;
            pip_ = *client_->PipRequest();
            pipId_ = Id;
        } else if ((Released && sending_) || ((!sending_ || replacing_) && !pipId_.isEmpty()
                && (Id != pipId_ || !client_->OwnsPip()))) {
            pendingTake_.reset();
            sending_ = false;
            replacing_.reset();
            pipLoading_.request_stop();
            const bool Away = player_ && current_.itemKey_ == pip_.itemKey_;
            pipId_.clear();
            pip_ = {};
            pipLease_.reset();
            pipContent_.reset();
            if (Away && shown_) {
                const bool Hidden = hidden();
                if (auto* State = Hidden ? stateOf(shown_) : nullptr) State->key_.clear();
                shown_->CloseView();
                // A file operation can release a PIP owned by this window.
                // Reopening the same row would race the pending mutation.
                if (!Released && !Hidden) {
                    owner_->quick().key_.clear();
                    owner_->refreshPreview();
                }
            }
        }
    });
    connect(client_, &VideoClient::HostLost, this, [this] {
        pendingTake_.reset();
        replacing_.reset();
        sending_ = false;
        pipId_.clear();
        pip_ = {};
        pipLease_.reset();
        pipContent_.reset();
        pipLoading_.request_stop();
        if (player_ && shown_) shown_->SetVideoAway(false);
    });
    client_->SetRole(ClientRole::Main);
}

QuickVideo::~QuickVideo()
{
    probing_.request_stop();
    loading_.request_stop();
    stepping_.request_stop();
    pipLoading_.request_stop();
}

void QuickVideo::Reload()
{
    auto& Store = hc::settings::AppSettings();
    const auto Values = Store.Read(hc::settings::Section::General).toObject().value("videoPlayer").toObject();
    const bool Changed = Values != settings_;
    settings_ = Values;
    extensions_ = VideoExtensions(settings_);
    keys_ = hc::ui::VideoPlayerKeys(Store.Read(hc::settings::Section::Shortcuts).toObject());
    QJsonObject Keys;
    for (auto It = keys_.cbegin(); It != keys_.cend(); ++It) Keys[It.key()] = It.value().toString(QKeySequence::PortableText);
    auto PipSettings = settings_;
    PipSettings["keys"] = Keys;
    client_->SetKeepPipOnExit(settings_.value("pipOnExit") == "keep");
    client_->SetPipSettings(PipSettings);
    if (player_) {
        player_->SetKeys(keys_);
        if (Changed) configure(false);
    }
}

void QuickVideo::configure(bool Initial)
{
    player_->SetKeys(keys_);
    player_->SetSettings(settings_);
    session_->SetSubtitleStyle(VideoSubtitleStyle(settings_.value("subtitle").toObject()));
    session_->SetEndAction(EndSetting(settings_));
    if (Initial) {
        session_->SetVolume(settings_.value("volume").toInt(70));
        session_->SetMuted(settings_.value("muted").toBool());
    }
}

void QuickVideo::save(const QString& Key, QJsonValue Value)
{
    auto& Store = hc::settings::AppSettings();
    if (Store.Editing()) return;
    // Use an independent snapshot. The application repository reports each
    // rejected commit to the user, even a transient conflict we can resolve.
    const auto& Paths = hc::settings::Paths();
    hc::settings::Repository Latest(Paths.directory_, Paths.legacy_);
    for (int Attempt = 0; Attempt < 2; ++Attempt) {
        auto General = Latest.Read(hc::settings::Section::General).toObject();
        auto Video = General.value("videoPlayer").toObject();
        const QJsonValue Next = Key == "subtitle"
            ? QJsonValue(SubtitleDialog::Merged(Video.value(Key).toObject(), Value.toObject())) : Value;
        if (Video.value(Key) != Next) {
            Video[Key] = Next;
            General["videoPlayer"] = Video;
            if (!Latest.Put(hc::settings::Section::General, General)) {
                if (!Attempt && Latest.Error().endsWith("changed-on-disk") && Latest.Reload()) continue;
                owner_->statusMessage(Latest.Error());
                return;
            }
        }
        if (!Store.Editing() && Store.Reload()) Reload();
        return;
    }
}

bool QuickVideo::HasLast() const
{
    // 숨은 워크스페이스에 멈춰 둔 영상을 키로 재생하지 않는다. PIP 는 어디서나 보인다.
    if (hidden() && session_->Snapshot().place_ == Place::Panel && session_->Snapshot().playSequence_ == client_->LastSequence())
        return false;
    return !client_->LastPlayedId().isEmpty();
}
bool QuickVideo::UseVideo() const { return HasLast() && (videoLast_ || !owner_->audio_->IsActive()); }

void QuickVideo::Control(Action Op, qint64 Delta)
{
    Command Cmd{Op};
    Cmd.positionMs_ = Delta;
    client_->ControlLast(Cmd);
}

bool QuickVideo::canStep(const Request& Media, bool Pip) const
{
    // A materialized member has no meaningful neighbours in its cache directory.
    if (!Media.temporary_) return true;
    auto* Panel = Pip && pipSource_ ? pipSource_.data() : owner_->quick().source_ ? owner_->quick().source_.data() : owner_->activePanel().data();
    auto* Grid = GridFor(Panel);
    auto* Model = Grid ? qobject_cast<CFSModel*>(Grid->BaseModel()) : nullptr;
    if (!Model || !Model->CanUseSnapshot() || !Grid->BaseView()) return false;
    auto* Rows = Grid->BaseView();
    for (int Row = 0; Row < Rows->getRowCount(); ++Row) {
        const auto Index = SourceRow(Rows->getRow(Row));
        const auto Item = Index.isValid() ? Model->GetFileInfo(Index) : nullptr;
        if (Item && Item->storageEntry_ && Matches(Media, *Item->storageEntry_)) return true;
    }
    return false;
}

bool QuickVideo::LeaveFullscreen()
{
    if (!player_ || !player_->Fullscreen()) return false;
    player_->ToggleFullscreen();
    return true;
}

bool QuickVideo::CanStepLast() const
{
    if (client_->OwnsPip() && client_->LastPlayedId() == client_->PipId()) return canStep(pip_, true);
    return !session_ || session_->Snapshot().playSequence_ != client_->LastSequence() || (!hidden() && canStep(current_, false));
}

void QuickVideo::StepLast(int Direction) { if (CanStepLast()) client_->StepLast(Direction); }

void QuickVideo::Bind(CQuickView* Quick)
{
    // CloseView also clears the video while the file model is rebuilding.
    // A pending rename belongs to the quick tab, not that temporary surface.
    resume_.reset();
    if (!Quick) return;
    Quick->installEventFilter(this);
    connect(Quick, &QObject::destroyed, this, [this, Quick] {
        left_.remove(Quick);
        if (!owner_->quick().view_) resume_.reset();
        // 숨은 워크스페이스와 함께 없어지면 닫는다는 신호가 오지 않는다.
        if (session_ && !shown_) drop();
    });
    connect(Quick, &CQuickView::VideoClosed, this, [this, Quick] {
        CommandScope Scope(*owner_, {owner_->For(Quick)});
        // 여기서 글을 열어도 숨은 워크스페이스에 멈춰 둔 영상은 그대로 둔다.
        const bool Here = Quick == owner_->quick().view_;
        if (Here) stopLoading();
        if (Quick == shown_ || (Here && !hidden())) drop();
    });
    connect(Quick, &CQuickView::VideoCancelled, this, [this, Quick] {
        CommandScope Scope(*owner_, {owner_->For(Quick)});
        if (Quick == owner_->quick().view_) Quick->SetInformation(tr("동영상 열기를 취소했습니다."));
    });
    connect(Quick, &CQuickView::VideoViewerRequested, this, [this, Quick] {
        owner_->RunFrom(Quick, [&](CommandWindow*) { openViewer(); });
    });
}

bool QuickVideo::eventFilter(QObject* Object, QEvent* Event)
{
    if (shown_ && Object == shown_ && Event->type() == QEvent::Hide && player_) {
        // Panel swaps can briefly hide the tab. Pause only if it stays hidden
        // after layout, leaving the independent PIP and fullscreen sessions alone.
        QTimer::singleShot(0, this, [this, Old = player_, View = shown_] {
            if (!View || View != shown_) return;
            CommandScope Scope(*owner_, {owner_->For(View)});
            if (!Old || player_ != Old || !session_ || sending_ || Old->Fullscreen() || Old->IsAway()
                || !shown_ || !owner_->mainWidget() || shown_->isVisibleTo(owner_->mainWidget())) return;
            const auto& StateNow = session_->Snapshot();
            if (StateNow.place_ == Place::Panel && (Playing(StateNow) || StateNow.state_ == State::Opening))
                session_->Pause();
        });
    }
    return QObject::eventFilter(Object, Event);
}

void QuickVideo::stopLoading()
{
    stepping_.request_stop();
    loading_.request_stop();
    loadingKey_.clear();
    loadingPath_.clear();
    playPending_.clear();
}

void QuickVideo::drop()
{
    pendingTake_.reset();
    content_.reset();
    if (player_) player_->disconnect(this);
    if (session_) {
        session_->disconnect(this);
        session_->Close();
        session_->deleteLater();
        session_.clear();
    }
    player_.clear();
    shown_.clear();
    lease_.reset();
    current_ = {};
}

bool QuickVideo::hidden() const
{
    if (!session_ || !shown_) return false;
    auto* Window = owner_->For(shown_);
    CommandScope Scope(*owner_, {Window ? Window : owner_->Current()});
    const auto* State = owner_->quickIfOpen();
    return !State || shown_ != State->view_;
}

CPanelSet::QuickState* QuickVideo::stateOf(const CQuickView* View) const
{
    if (!View) return nullptr;
    auto* Window = owner_->For(View);
    CommandScope Scope(*owner_, {Window ? Window : owner_->Current()});
    if (auto* State = owner_->quickIfOpen(); State && State->view_ == View) return State;
    if (const auto* Main = qobject_cast<QMainUI*>(owner_->mainWidget().data()))
        for (auto* Page : Main->Workspaces()->Pages())
            if (Page->Panels() && Page->Panels()->Quick().view_ == View) return &Page->Panels()->Quick();
    return nullptr;
}

bool QuickVideo::candidate(const EntrySnapshot& Entry) const
{
    if (Entry.directory_ || !extensions_.contains(Suffix(Entry))) return false;
    const auto Catalog = hc::document::SharedHandlerCatalog(hc::settings::AppSettings());
    const auto Result = hc::document::DocumentHandlerResolver::Resolve(Catalog->registry_, hc::document::DocumentIntent::View,
        {{Entry.name_}}, Catalog->defaultView_);
    return !Result.candidates_.empty() && Result.candidates_.front() == "builtin.hyperviewer"
        && (Result.candidates_.size() == 1 || (Catalog->preferBuiltinView_
            && QPluginHostSettings::ViewerSelection(hc::settings::AppSettings()) == QtViewerSurface::PluginViewerSelectionMode::Manual));
}

bool QuickVideo::PlaySelection(const EntrySnapshot& Entry)
{
    probing_.request_stop();
    probePath_.clear();
    if (!candidate(Entry) || blocked(QString::fromStdString(Entry.locator_.root_))) return false;
    auto* Panel = owner_->activePanel().data();
    auto* Grid = GridFor(Panel);
    auto* Model = Grid ? qobject_cast<CFSModel*>(Grid->BaseModel()) : nullptr;
    if (!Model || !Model->CanUseSnapshot() || Grid->SelectedSourceIndexes().size() > 1) return false;
    if (!NativeFile(Entry) && Entry.size_ > quint64(settings_.value("materializeLimitMiB").toInt(1024)) * 1024 * 1024)
        return false;
    if (client_->OwnsPip() && Matches(pip_, Entry)) {
        // The focused PIP is the requested destination even if another viewer
        // played more recently. A lost ownership race must not toggle that viewer.
        client_->ControlPip({Action::Toggle});
        return true;
    }
    if (session_ && !hidden() && Matches(current_, Entry) && session_->Snapshot().state_ != State::Idle) {
        if (UseVideo() && session_->Snapshot().playSequence_ == client_->LastSequence()) return false;
        session_->Play();
        return true;
    }
    const auto Start = [this, Panel = QPointer<CmpPanel>(Panel), Entry] {
        CommandScope Scope(*owner_, {owner_->For(Panel)});
        if (!Panel || Panel != owner_->activePanel() || blocked(QString::fromStdString(Entry.locator_.root_))) return false;
        if (owner_->quick().view_ && (owner_->quick().source_ != Panel || !owner_->quick().view_->isVisible()))
            owner_->closeQuick();
        if (owner_->quick().view_ && (owner_->quick().source_ != Panel || !owner_->quick().view_->isVisible() || owner_->quick().view_->IsPinned()))
            return false;
        if (!owner_->quick().view_ && !owner_->openQuick(Panel)) return false;
        playPending_ = ItemKey(Entry);
        if (loadingKey_ != playPending_) {
            owner_->quick().key_.clear();
            owner_->refreshPreview();
        }
        return true;
    };
    if (IsVideoDocument(Suffix(Entry), {}, extensions_)) return Start();

    // Check ambiguous extensions before switching panels. A text .ts file
    // must leave the current player in place and toggle the original target.
    auto Content = std::make_shared<ProviderContentSource>(
        hc::wfx::LinkedReader(Model->ProviderFor(Entry), Entry.locator_), Entry);
    probePath_ = QString::fromStdString(Entry.locator_.root_);
    probing_ = std::stop_source{};
    const auto Token = probing_.get_token();
    const auto Focus = Grid->CaptureFocus();
    const bool Video = UseVideo();
    auto* Watch = new QFutureWatcher<bool>(this);
    connect(Watch, &QFutureWatcher<bool>::finished, this,
        [this, Token, Watch, Start, Focus, Video, View = QPointer<CGridView>(Grid)] {
            Watch->deleteLater();
            if (Token.stop_requested()) return;
            probePath_.clear();
            if (!View || View->CaptureFocus() != Focus) return;
            if (Watch->result() && Start()) return;
            if (Video) Control(Action::Toggle);
            else owner_->audio_->PlayPause();
        });
    Watch->setFuture(QtConcurrent::run([Content, Extensions = extensions_, Token] { return Probe(Content, Extensions, Token); }));
    return true;
}

bool QuickVideo::Preview(Source Content, std::shared_ptr<IWritableStorage> Writer)
{
    const auto Entry = Content->Describe();
    auto Restore = std::exchange(resume_, {});
    const auto Same = [&Entry](const Resume& Saved) {
        // Local provider keys include the path. Its strong revision carries
        // the file identity across a rename, including same-size replacements.
        const auto Previous = Saved.content_ ? Saved.content_->Describe() : EntrySnapshot{};
        const bool Alike = Previous.id_.providerId_ == Entry.id_.providerId_ && Previous.size_ == Entry.size_
            && ((hc::attributes::Strong(Previous) && Previous.id_.revision_ == Entry.id_.revision_)
                || (Previous.id_.scope_ == IdentityScope::Persistent && Previous.id_ == Entry.id_)
                // 압축 안의 항목은 목록을 다시 읽을 때마다 id 가 달라진다. 압축 파일과 CRC 를 담은 판이 같으면 같은 파일이다.
                || (!NativeFile(Entry) && Previous.id_.revision_ == Entry.id_.revision_ && Previous.modifiedUtcMs_ == Entry.modifiedUtcMs_));
        // 꺼낸 임시 파일의 경로는 열 때마다 바뀌므로 원래 위치로 견준다.
        return Alike && (NativeFile(Entry) ? Normalized(Saved.target_) == Normalized(ItemKey(Entry)) : Saved.media_.itemKey_ == ItemKey(Entry));
    };
    if (Restore && !Same(*Restore)) Restore.reset();
    const bool Told = Restore.has_value();
    // 멈춘 자리는 그 영상을 실제로 보일 때까지 둔다. 꺼내는 도중에 떠났다 돌아와도 이어 본다.
    if (const auto Left = left_.constFind(owner_->quick().view_.data()); Left != left_.cend()) {
        if (!Same(*Left)) left_.erase(Left);
        else if (!Restore) Restore = *Left;
    }
    if (!candidate(Entry)) return false;
    if (blocked(QString::fromStdString(Entry.locator_.root_))) {
        owner_->quick().view_->CloseView();
        return true;
    }
    stepping_.request_stop();
    auto* Quick = owner_->quick().view_.data();
    const auto* Selection = GridFor(owner_->quick().source_);
    const bool Multiple = Selection && Selection->SelectedSourceIndexes().size() > 1;
    const int Limit = settings_.value("materializeLimitMiB").toInt(1024);
    const bool TooLarge = !NativeFile(Entry) && Entry.size_ > quint64(Limit) * 1024 * 1024;
    if (Multiple || TooLarge) {
        const auto Explain = [this, Multiple, Limit, Entry] {
            if (Multiple) owner_->quick().view_->SetInformation(tr("동영상을 한 개만 선택하세요."));
            else owner_->quick().view_->SetInformation(tr("임시 파일 크기 제한(%1 MiB)을 초과했습니다.\n\n%2")
                .arg(Limit).arg(QString::fromStdString(Entry.name_)));
        };
        if (Multiple) owner_->quick().key_ += "#multiple";
        const auto Ext = Suffix(Entry);
        if (Ext != "ts" && Ext != "vob") {
            Explain();
            return true;
        }
        // The extension is ambiguous. Probe at most the first 512 bytes and
        // keep the original content source for text preview, even above the
        // materialization limit. Never extract the whole file just to classify it.
        Quick->CloseView();
        Quick->ShowVideoProgress(tr("파일 형식을 확인하는 중…\n\n%1").arg(QString::fromStdString(Entry.name_)), -1);
        loading_ = std::stop_source{};
        const auto Token = loading_.get_token();
        loadingKey_ = ItemKey(Entry);
        loadingPath_ = QString::fromStdString(Entry.locator_.root_);
        auto* Watch = new QFutureWatcher<bool>(this);
        connect(Watch, &QFutureWatcher<bool>::finished, this, [this, Watch, Token, Content, Writer, Explain, View = owner_->quick().view_] {
            CommandScope Scope(*owner_, {owner_->For(View)});
            if (!View || owner_->quick().view_ != View) { Watch->deleteLater(); return; }
            const bool Video = Watch->result();
            Watch->deleteLater();
            if (Token.stop_requested() || !owner_->quick().view_) return;
            loadingKey_.clear();
            loadingPath_.clear();
            if (Video) Explain();
            else owner_->quick().view_->SetContent(*owner_->viewers_, Content, Writer);
        });
        Watch->setFuture(QtConcurrent::run([Content, Extensions = extensions_, Token] { return Probe(Content, Extensions, Token); }));
        return true;
    }
    if (!pipId_.isEmpty() && client_->OwnsPip() && Matches(pip_, Entry)) {
        yield();
        left_.remove(Quick);
        Quick->CloseView();
        size_ = pipSize_;
        content_ = pipContent_;
        display(pip_, pipLease_);
        if (shown_) shown_->SetVideoAway(true);
        return true;
    }
    // Selection and directory notifications can both request the same preview.
    // A second Open would replace the position restored by the first one with the poster.
    if (session_ && !hidden() && player_ && content_ && NativeFile(Entry) && Matches(current_, Entry)
        && playPending_.isEmpty() && loadingKey_.isEmpty() && !Told
        && session_->Snapshot().state_ != State::Failed && session_->Snapshot().state_ != State::Idle) {
        const auto Previous = content_->Describe();
        if (Previous.id_ == Entry.id_ && Previous.size_ == Entry.size_ && Previous.modifiedUtcMs_ == Entry.modifiedUtcMs_)
            return true;
    }
    const auto Pending = std::exchange(playPending_, {});
    const auto Name = QString::fromStdString(Entry.name_);
    if (!NativeFile(Entry)) {
        Quick->CloseView();
        Quick->ShowVideoProgress(tr("동영상을 임시 파일로 꺼내는 중…\n\n%1 · %2\n크기 제한 %3 MiB")
            .arg(Name, QLocale().formattedDataSize(qint64(Entry.size_))).arg(Limit), 0);
    } else if (Suffix(Entry) == "ts" || Suffix(Entry) == "vob") {
        Quick->CloseView();
        Quick->ShowVideoProgress(tr("파일 형식을 확인하는 중…\n\n%1").arg(Name), -1);
    }
    playPending_ = Pending;
    loadingKey_ = ItemKey(Entry);
    size_ = qint64(Entry.size_);
    prepare(Content, false, [this, Content, Restore = std::move(Restore)](Request Media, Lease File) mutable {
        loadingKey_.clear();
        yield();
        content_ = Content;
        const auto Action = settings_.value("quickAction");
        Media.start_ = std::exchange(playPending_, {}) == Media.itemKey_ ? Start::Play
            : !client_->PipId().isEmpty() ? Start::Still
            : Action == "play" ? Start::Play : Action == "mutedPlay" ? Start::MutedPlay : Start::Still;
        if (Restore && Media.temporary_) Restore->target_ = Media.path_;
        resume_ = std::move(Restore);
        display(Media, File);
    }, [this, Content, Writer] {
        const bool Fallback = !playPending_.isEmpty();
        loadingKey_.clear();
        playPending_.clear();
        if (Fallback) {
            if (UseVideo()) Control(Action::Toggle);
            else owner_->audio_->PlayPause();
        }
        owner_->quick().view_->SetContent(*owner_->viewers_, Content, Writer);
    });
    return true;
}

void QuickVideo::prepare(Source Content, bool Pip, std::function<void(Request, Lease)> Ready, std::function<void()> NotVideo)
{
    auto& Stop = Pip ? pipLoading_ : loading_;
    Stop.request_stop();
    Stop = std::stop_source{};
    const auto Token = Stop.get_token();
    const auto Entry = Content->Describe();
    const auto Path = QString::fromStdString(Entry.locator_.root_);
    if (blocked(Path)) return;
    (Pip ? pipLoadingPath_ : loadingPath_) = Path;
    Request Media;
    Media.itemKey_ = ItemKey(Entry);
    Media.temporary_ = !NativeFile(Entry);
    Media.displayName_ = QString::fromStdString(Entry.name_);
    Media.start_ = Start::Play;
    Media.resume_ = !Media.temporary_ && settings_.value("resume").toBool(true);
    Media.posterPercent_ = settings_.value("posterPercent").toInt(10);
    Media.hardware_ = settings_.value("hardwareDecoding") != "off";
    Media.subtitleLanguages_ = settings_.value("subtitleLanguages").toString("ko,en");
    Media.audioLanguage_ = settings_.value("audioLanguage").toString();
    Media.autoSubtitle_ = settings_.value("autoSubtitle").toBool(true);
    if (!Media.temporary_) Media.path_ = Media.itemKey_;
    if (!Media.temporary_ && IsVideoDocument(Suffix(Entry), {}, extensions_)) {
        (Pip ? pipLoadingPath_ : loadingPath_).clear();
        Ready(Media, {});
        return;
    }

    const auto Limit = quint64(settings_.value("materializeLimitMiB").toInt(1024)) * 1024 * 1024;
    if (Media.temporary_ && !store_) {
        const auto Base = QDir::temp().filePath("hc-video-preview");
        if (QDir().mkpath(Base)) {
            MaterializationLimits Limits;
            Limits.maxActiveFiles_ = 6;
            auto Store = MakeNativeMaterializer(QDir::toNativeSeparators(Base).toStdString(), Limits);
            if (Store.HasValue()) {
                store_ = Store.Value();
                (void)QtConcurrent::run([Store = store_] { Store->Recover(); });
            }
        }
    }
    struct Result { Lease file_; QString error_; bool matched_ = false; };
    auto* Watch = new QFutureWatcher<Result>(this);
    const auto Progress = std::make_shared<std::atomic<int>>(0);
    if (!Pip && Media.temporary_) {
        auto* Timer = new QTimer(Watch);
        connect(Timer, &QTimer::timeout, Watch, [Token, Progress, View = owner_->quick().view_] {
            if (!Token.stop_requested() && View) View->ShowVideoProgress({}, Progress->load());
        });
        connect(Watch, &QFutureWatcher<Result>::finished, Timer, &QTimer::stop);
        Timer->start(100);
    }
    connect(Watch, &QFutureWatcher<Result>::finished, this, [this, Watch, Token, Ready, NotVideo, Media, Pip,
            View = owner_->quick().view_, Origin = owner_->CaptureOrigin()]() mutable {
        CommandScope Scope(*owner_, {Pip ? owner_->NotifyAt(Origin) : owner_->For(View)});
        const auto Output = Watch->result();
        Watch->deleteLater();
        if (Token.stop_requested() || (!Pip && (!View || View != owner_->quick().view_))) return;
        (Pip ? pipLoadingPath_ : loadingPath_).clear();
        if (!Output.matched_) {
            if (NotVideo) NotVideo();
            return;
        }
        if (Media.temporary_ && !Output.file_) {
            const auto Message = tr("동영상을 꺼낼 수 없습니다. %1").arg(hc::ui::ErrorText(Output.error_));
            if (Pip) owner_->statusMessage(Message);
            else owner_->quick().view_->SetInformation(Message);
            return;
        }
        if (Output.file_) Media.path_ = QString::fromStdString(Output.file_->LocalPath());
        Ready(Media, Output.file_);
    });
    Watch->setFuture(QtConcurrent::run([Content, Token, Store = store_, Entry, Limit, Progress, Extensions = extensions_] {
        Result Out;
        if (Token.stop_requested() || !Probe(Content, Extensions, Token)) return Out;
        Out.matched_ = true;
        if (NativeFile(Entry)) return Out;
        if (!Store || Entry.size_ > Limit) {
            Out.error_ = Store ? "materialization-file-budget" : "materialization-folder";
            return Out;
        }
        auto Context = OperationContext::WithStallLimit(Token, std::chrono::seconds(30));
        Context.reportProgress_ = [Progress, Total = Entry.size_](const OperationContext::Progress& P) {
            if (Total) Progress->store(int(qMin<quint64>(100, P.bytesDone_ * 100 / Total)));
        };
        auto Copy = Store->Materialize({Content}, Context).get();
        if (Copy.HasValue()) Out.file_ = Copy.Value();
        else Out.error_ = QString::fromStdString(Copy.Failure().code_);
        return Out;
    }));
}

void QuickVideo::display(Request Media, Lease File, bool Take, bool Pause)
{
    auto* Quick = owner_->quick().view_.data();
    if (!Quick) return;
    yield();
    const auto Expected = Take ? client_->PipId() : QString{};
    if (Take) {
        Quick->CloseView();
        loading_ = std::stop_source{};
    }
    const bool New = !session_;
    if (New) session_ = Take ? client_->TakePip(Place::Panel, Expected) : client_->CreateSession();
    shown_ = Quick;
    current_ = Media;
    lease_ = File;
    const auto Entry = content_ ? content_->Describe() : EntrySnapshot{};
    player_ = Quick->SetVideo(session_, Media.displayName_, size_, QDir::fromNativeSeparators(Media.path_).startsWith("//"),
        content_ ? &Entry : nullptr);
    player_->SetFileStepEnabled(canStep(Media, false));
    if (New) {
        wire();
        configure(!Take);
    }
    Quick->SetVideoAway(false);
    // 받는 동안 다른 워크스페이스로 바꿀 수 있다. 영상을 받은 화면이 보이는지로 정한다.
    if (Take) {
        const auto Taken = session_;
        const auto Token = loading_.get_token();
        connect(Taken, &Session::PipTaken, this, [this, Taken, Pause, Token](const Request& Actual) {
            if (session_ != Taken || Token.stop_requested()) return;
            current_ = Actual;
            if (Pause || !shown_ || !shown_->isVisible()) Taken->Pause();
        });
        connect(Taken, &Session::PipUnavailable, this, [this, Taken, Media, Pause, Token] {
            if (session_ != Taken || Token.stop_requested() || blocked(Media.path_)) return;
            auto Original = Media;
            if (Pause || !shown_ || !shown_->isVisible()) Original.start_ = Start::Still;
            Taken->Open(Original);
        });
    } else if ((sending_ || !pipId_.isEmpty()) && Media.itemKey_ == pip_.itemKey_) {
        Quick->SetVideoAway(true);
    } else {
        if (auto Saved = std::exchange(resume_, {}); Saved && Normalized(Saved->target_) == Normalized(Media.path_)) {
            const auto S = Saved->state_;
            Media.startMs_ = S.positionMs_;
            Media.start_ = Playing(S) ? Start::Play : Start::Still;
            session_->SetVolume(S.volume_);
            session_->SetMuted(S.muted_);
            session_->SetRate(S.rate_);
        }
        // The active tab can change during signature probing or extraction.
        // Resolve the start policy after applying any saved position.
        if (!Quick->isVisible() || (owner_->mainWidget() && owner_->mainWidget()->isHidden())) Media.start_ = Start::Still;
        session_->Open(Media);
    }
    owner_->refreshAudioActions();
}

void QuickVideo::wire()
{
    connect(player_, &Player::ViewerRequested, this, &QuickVideo::openViewer);
    connect(player_, &Player::PipRequested, this, &QuickVideo::send);
    connect(player_, &Player::FileStepRequested, this, [this](int Direction) { step(Direction, false, current_); });
    connect(player_, &Player::ReturnRequested, this, [this] { requestTake(false); });
    connect(player_, &Player::ClosePipRequested, this, [this] { requestTake(true); });
    connect(player_, &Player::OpenCancelled, this, [this] {
        const auto Token = loading_.get_token();
        QTimer::singleShot(0, this, [this, Token] {
            if (!Token.stop_requested() && shown_) emit shown_->VideoCancelled();
        });
    });
    connect(player_, &Player::ConvertRequested, this, [this] {
        owner_->RunFrom(shown_, [&](CommandWindow*) { owner_->showMediaDialog({}, {current_.path_}, lease_); });
    });
    connect(player_, &Player::ExternalOpenRequested, this, [this] {
        QDesktopServices::openUrl(QUrl::fromLocalFile(current_.path_));
    });
    connect(player_, &Player::FileInfoRequested, this, [this] { owner_->RunFrom(shown_, [&](CommandWindow*) { owner_->ShowProperties({current_.path_}); }); });
    connect(player_, &Player::SubtitleChanged, this, [this](const QJsonObject& Style) { save("subtitle", Style); });
    connect(player_, &Player::EndActionChanged, this, [this](EndAction End) {
        save("atEnd", QStringList{"stop", "repeat", "next"}.at(int(End)));
    });
    connect(session_, &Session::Ended, this, [this] {
        if (session_->Snapshot().endAction_ == EndAction::Next && session_->Snapshot().place_ != Place::Pip)
            step(1, false, current_);
    });
    connect(session_, &Session::SnapshotChanged, this, [this](const Snapshot& S) {
        CommandScope Scope(*owner_, {shown_ ? owner_->For(shown_) : owner_->Current()});
        if (S.place_ == Place::Pip && player_ && shown_) shown_->SetVideoAway(true);
        // Play may have been queued just before the close button was clicked, or the workspace was left.
        if (S.place_ == Place::Panel && Playing(S) && !sending_ && owner_->mainWidget() && (owner_->mainWidget()->isHidden() || hidden())) {
            session_->Pause();
            return;
        }
        if (S.state_ != State::Idle && S.state_ != State::Opening && S.state_ != State::Failed && !hidden()) left_.remove(shown_.data());
        // Starting the new selection replaces our PIP. A ControlLast(Pause)
        // here would pause the player that just started on the host.
        if (S.state_ == State::Playing && S.place_ == Place::Panel && client_->OwnsPip()
            && !sending_ && !pipId_.isEmpty() && current_.itemKey_ != pip_.itemKey_) {
            auto* Old = client_->TakePip(Place::Panel, std::exchange(pipId_, {}));
            connect(Old, &Session::PipTaken, Old, [Old] { Old->Close(); Old->deleteLater(); });
            connect(Old, &Session::PipUnavailable, Old, &QObject::deleteLater);
            pip_ = {};
            pipLease_.reset();
            pipContent_.reset();
        }
    });
}

void QuickVideo::send()
{
    if (!player_ || !session_ || sending_ || session_->Snapshot().place_ == Place::Pip
        || session_->Snapshot().state_ == State::Idle || session_->Snapshot().state_ == State::Failed) return;
    if (player_->Fullscreen()) player_->ToggleFullscreen();
    const auto* State = stateOf(shown_);
    pipSource_ = State ? State->source_.data() : nullptr;
    pip_ = current_;
    pipSize_ = size_;
    pipLease_ = lease_;
    pipContent_ = content_;
    sending_ = true;
    client_->SendToPip(session_);
    if (shown_) shown_->SetVideoAway(true);
    owner_->returnQuickFocus();
}

void QuickVideo::Minimized()
{
    if (settings_.value("pipOnMinimize").toBool() && session_ && Playing(session_->Snapshot())) send();
}

void QuickVideo::HiddenToTray()
{
    // A minimized window still has taskbar controls. Only an actual tray hide
    // pauses the panel. Leave the independent PIP and other clients alone.
    probing_.request_stop();
    stepping_.request_stop();
    playPending_.clear();
    if (player_ && player_->Fullscreen()) player_->ToggleFullscreen();
    if (!session_ || sending_ || session_->Snapshot().place_ == Place::Pip) return;
    const auto& StateNow = session_->Snapshot();
    if (Playing(StateNow) || StateNow.state_ == State::Opening) session_->Pause();
}

void QuickVideo::Leave()
{
    // 합칠 창의 이전 워크스페이스가 떠날 때 다른 창에서 옮겨 오는 영상은 계속 재생한다.
    if (shown_ && owner_->quick().view_ != shown_) return;
    HiddenToTray();
    // 다 읽지 못한 파일은 돌아왔을 때 다시 연다.
    if (!loadingKey_.isEmpty()) {
        loading_.request_stop();
        loadingKey_.clear();
        loadingPath_.clear();
        owner_->quick().key_.clear();
    }
}

void QuickVideo::Enter()
{
    const auto* Quick = owner_->quick().view_.data();
    if (Quick && left_.contains(Quick)) resume_ = left_.value(Quick);
    owner_->refreshAudioActions();
}

void QuickVideo::yield()
{
    if (!hidden()) return;
    auto* Old = shown_.data();
    const auto& StateNow = session_->Snapshot();
    // 아직 첫 장면도 열지 못했으면 적을 자리가 없다. 돌아왔을 때 처음부터 열거나, 앞서 적어 둔 자리가 있으면 그것을 쓴다.
    if (StateNow.state_ != State::Idle && StateNow.state_ != State::Failed && StateNow.state_ != State::Opening) {
        auto& Left = left_[Old] = Resume{current_.path_, StateNow, current_, {}, content_, size_};
        // 멈추라는 명령의 답이 아직 오지 않았을 수 있다. 돌아왔을 때 저절로 재생하지 않는다.
        Left.state_.state_ = State::Paused;
    }
    if (auto* Home = stateOf(Old)) Home->key_.clear();
    drop();
    Old->CloseView();
}

void QuickVideo::requestTake(bool Pause)
{
    // The away controls are visible before the first pip event. Never carry
    // a click across a replacement, a tab close or a file-operation release.
    if (replacing_) return;
    if (sending_) {
        pendingTake_ = Pause;
        return;
    }
    QTimer::singleShot(0, this, [this, Pause, Key = pipId_, Source = player_] {
        if (Source && Source == player_ && !Key.isEmpty() && Key == client_->PipId() && Key == pipId_)
            take(pip_, Pause);
    });
}

void QuickVideo::take(Request Media, bool Pause)
{
    CommandScope Scope(*owner_, {pipSource_ ? owner_->For(pipSource_) : owner_->Current()});
    if (blocked(Media.path_) || !client_->OwnsPip() || Media.path_.isEmpty() || (!pipId_.isEmpty() && client_->PipId() != pipId_)) return;
    auto* Main = owner_->mainWidget().data();
    if (!Main) return;
    // Restore through the tray controller before transferring the live session.
    // This also restores the menu, background state and application marker.
    if (Main->isHidden()) {
        auto* Background = hc::rules::BackgroundController::Instance();
        if (Background && Background->open_) Background->open_();
        else Main->show();
    }
    if (Main->isMinimized()) Main->showNormal();
    if (!Main->isVisible()) return;
    // 숨은 워크스페이스에서 띄운 영상은 그 화면으로 돌아간다. 대화상자가 떠 있으면 그 뒤의 화면을 바꾸지 않고 작은 창에 둔다.
    const auto* State = current_.itemKey_ == Media.itemKey_ ? stateOf(shown_) : nullptr;
    const auto* Home = CPanelSet::Owner(State ? State->source_.data() : pipSource_.data());
    if (Home && Home != owner_->panels()) {
        auto* Window = qobject_cast<QMainUI*>(Main);
        if (!Window || QApplication::activeModalWidget()) return;
        for (auto* Page : Window->Workspaces()->Pages())
            if (Page->Panels() == Home) { Main = Window->Windows().Select(Page->Id(), Window); break; }
    }
    if (!Main || !owner_->For(Main)) return;
    CommandScope Resumed(*owner_, {owner_->For(Main)});
    if (Home && Home != owner_->panels()) return;
    auto* Panel = owner_->quick().view_ ? owner_->quick().source_.data() : pipSource_ ? pipSource_.data() : owner_->activePanel().data();
    if (!Panel || (!owner_->quick().view_ && !owner_->openQuick(Panel))) return;
    const auto Quick = owner_->quick().view_;
    const auto Target = owner_->quick().panel_;
    if (!Quick || !Target) return;
    if (Target->GetFocusView(Target->CurrentTabIndex()) != Quick) {
        for (int I = 0; I < Target->TabCount(); ++I) {
            if (Target->GetFocusView(I) != Quick) continue;
            Target->ShowTab(I);
            break;
        }
    }
    if (!Quick || !Target || Target->GetFocusView(Target->CurrentTabIndex()) != Quick) return;
    if (!Quick->isVisible()) {
        if (auto* Solo = owner_->solo()) Solo->ShowBoth();
    }
    if (!Quick || !Quick->isVisible() || owner_->quick().view_ != Quick) return;
    if (Quick->IsPinned() && !Quick->RequestClose()) return;
    auto* Grid = GridFor(Panel);
    auto* Model = Grid ? qobject_cast<CFSModel*>(Grid->BaseModel()) : nullptr;
    size_ = pipSize_;
    if (Model && Grid->BaseView()) {
        auto* Rows = Grid->BaseView();
        for (int Row = 0; Row < Rows->getRowCount(); ++Row) {
            const auto Index = SourceRow(Rows->getRow(Row));
            const auto Item = Index.isValid() ? Model->GetFileInfo(Index) : nullptr;
            if (!Item || !Item->storageEntry_ || !Matches(Media, *Item->storageEntry_)) continue;
            owner_->quick().key_ = PreviewKey(Model, *Item->storageEntry_);
            size_ = qint64(Item->storageEntry_->size_);
            Grid->RestoreSelection({}, hc::workspace::SelectionKey(*Item->storageEntry_));
            break;
        }
        // An adopted PIP may come from a folder not open in either panel.
        // Keep following the cursor from its current position.
        const auto Focus = SourceRow(Rows->focusedRow());
        const auto Item = Focus.isValid() ? Model->GetFileInfo(Focus) : nullptr;
        if (Item && Item->storageEntry_) owner_->quick().key_ = PreviewKey(Model, *Item->storageEntry_);
    }
    pipLoading_.request_stop();
    pipId_.clear();
    display(Media, std::exchange(pipLease_, {}), true, Pause);
    content_ = std::exchange(pipContent_, {});
    pip_ = {};
    Main->raise();
    Main->activateWindow();
    Quick->EnsureKeyboardFocusOnView();
}

void QuickVideo::replacePip(const QString& Expected, Request Media, Lease File, Source Content, qint64 Size)
{
    if (sending_ || Expected.isEmpty() || !client_->OwnsPip() || client_->PipId() != Expected || pipId_ != Expected)
        return;
    // Keep both leases until the host acknowledges the replacement or rejects its old key.
    replacing_ = Replacement{Expected, std::move(Media), std::move(File), std::move(Content), Size};
    sending_ = true;
    client_->OpenInPip(replacing_->media_, Expected);
}

void QuickVideo::step(int Direction, bool Pip, Request Current)
{
    auto* SourceWindow = Pip && pipSource_ ? owner_->For(pipSource_) : owner_->For(shown_);
    CommandScope Scope(*owner_, {SourceWindow ? SourceWindow : owner_->Current()});
    if (Direction != -1 && Direction != 1) return;
    const auto Expected = Pip ? client_->PipId() : QString{};
    if (Pip ? sending_ || Expected.isEmpty() || !client_->OwnsPip() || pipId_ != Expected : hidden()) return;
    auto* Panel = Pip && pipSource_ ? pipSource_.data() : owner_->quick().source_ ? owner_->quick().source_.data() : owner_->activePanel().data();
    auto* Grid = GridFor(Panel);
    auto* Model = Grid ? qobject_cast<CFSModel*>(Grid->BaseModel()) : nullptr;
    struct Choice { QPersistentModelIndex index_; Source content_; };
    QList<Choice> Choices;
    bool Found = false;
    if (Model && Model->CanUseSnapshot() && Grid->BaseView()) {
        auto* Rows = Grid->BaseView();
        for (int Row = Direction > 0 ? 0 : Rows->getRowCount() - 1; Row >= 0 && Row < Rows->getRowCount(); Row += Direction) {
            const auto Index = SourceRow(Rows->getRow(Row));
            const auto Item = Index.isValid() ? Model->GetFileInfo(Index) : nullptr;
            if (!Item || !Item->storageEntry_) continue;
            const auto& Entry = *Item->storageEntry_;
            if (!Found) { Found = Matches(Current, Entry); continue; }
            if (!candidate(Entry)) continue;
            auto Reader = hc::wfx::LinkedReader(Model->ProviderFor(Entry), Entry.locator_);
            Choices.append({Index, std::make_shared<ProviderContentSource>(Reader, Entry)});
            if (IsVideoDocument(Suffix(Entry), {}, extensions_)) break;
        }
    }
    if (Found && Choices.isEmpty()) return;
    if (!Found && Current.temporary_) return;
    auto& Targets = Pip ? pipStepTargets_ : stepTargets_;
    Targets = {Current.path_};
    for (const auto& Choice : Choices)
        Targets.append(QString::fromStdString(Choice.content_->Describe().locator_.root_));
    auto& Stop = Pip ? pipLoading_ : stepping_;
    Stop.request_stop();
    Stop = std::stop_source{};
    const auto Token = Stop.get_token();
    auto* Watch = new QFutureWatcher<int>(this);
    const auto Fallback = std::make_shared<QString>();
    connect(Watch, &QFutureWatcher<int>::finished, this,
        [this, Watch, Token, Choices, Pip, Current, Expected, Fallback, View = QPointer<CGridView>(Grid)] {
        CommandScope Scope(*owner_, {View ? owner_->For(View) : owner_->Current()});
        const int At = Watch->result();
        Watch->deleteLater();
        if (Token.stop_requested() || (Pip && (!client_->OwnsPip() || Expected != client_->PipId()))) return;
        (Pip ? pipStepTargets_ : stepTargets_).clear();
        if (At < 0) {
            if (Fallback->isEmpty()) return;
            auto Next = Current;
            Next.path_ = Next.itemKey_ = *Fallback;
            Next.displayName_ = QFileInfo(Next.path_).fileName();
            Next.startMs_ = -1;
            Next.start_ = Start::Play;
            if (blocked(Next.path_)) return;
            if (Pip) replacePip(Expected, Next, {}, {}, -1);
            else { size_ = -1; content_.reset(); display(Next, {}); }
            return;
        }
        const auto& Choice = Choices.at(At);
        if (!View || !Choice.index_.isValid() || View->BaseModel() != Choice.index_.model()) return;
        auto* Model = qobject_cast<CFSModel*>(View->BaseModel());
        const auto Entry = Choice.content_->Describe();
        const auto Item = Model->GetFileInfo(Choice.index_);
        if (!Item || !Item->storageEntry_ || Item->storageEntry_->id_ != Entry.id_) return;
        const auto Key = hc::workspace::SelectionKey(Entry);
        View->RestoreSelection({}, Key);
        if (!Pip) {
            owner_->quick().key_ = PreviewKey(Model, Entry);
            playPending_ = ItemKey(Entry);
            Preview(Choice.content_, {});
        } else {
            prepare(Choice.content_, true, [this, Expected, Content = Choice.content_, Size = qint64(Entry.size_)](Request Media, Lease File) {
                replacePip(Expected, std::move(Media), std::move(File), Content, Size);
            });
        }
    });
    Watch->setFuture(QtConcurrent::run([Token, Choices, Extensions = extensions_, Current, Direction, Fallback, Settings = settings_, Found] {
        if (!Found) *Fallback = AdjacentVideo(Current.path_, Direction, Settings);
        for (int I = 0; I < Choices.size() && !Token.stop_requested(); ++I)
            if (Probe(Choices.at(I).content_, Extensions, Token)) return I;
        return -1;
    }));
}

QJsonObject QuickVideo::transfer()
{
    QJsonObject Data;
    if (!session_ || session_->Snapshot().place_ == Place::Pip || session_->Snapshot().state_ == State::Idle
        || session_->Snapshot().state_ == State::Failed) return Data;
    const auto& StateNow = session_->Snapshot();
    Data["snapshot"] = ToJson(StateNow);
    for (const auto& Track : session_->Info().subtitles_) {
        if (Track.source_ == hc::video::Source::Embedded || Track.path_.isEmpty()) continue;
        const QJsonObject Origin{{"source", int(Track.source_)}, {"path", Track.path_}};
        if (Track.id_ == StateNow.subtitle_) Data["subtitle"] = Origin;
        if (Track.id_ == StateNow.secondary_) Data["secondary"] = Origin;
    }
    session_->Pause();
    return Data;
}

QJsonObject QuickVideo::Handoff(CmpPanel* Panel, const EntrySnapshot& Entry)
{
    QJsonObject Data;
    if (!candidate(Entry)) return Data;
    if (Matches(current_, Entry)) Data = transfer();
    auto* Grid = GridFor(Panel);
    auto* Model = Grid ? qobject_cast<CFSModel*>(Grid->BaseModel()) : nullptr;
    if (!Model || !NativeFile(Entry) || !Grid->BaseView()) return Data;
    const auto Folder = QFileInfo(ItemKey(Entry)).absolutePath();
    QStringList Names;
    qsizetype Bytes = 0;
    auto* Rows = Grid->BaseView();
    for (int Row = 0; Row < Rows->getRowCount(); ++Row) {
        const auto Index = SourceRow(Rows->getRow(Row));
        const auto Item = Index.isValid() ? Model->GetFileInfo(Index) : nullptr;
        if (!Item || !Item->storageEntry_) continue;
        const auto& Other = *Item->storageEntry_;
        if (Other.directory_ || !NativeFile(Other) || !extensions_.contains(Suffix(Other))
            || QFileInfo(ItemKey(Other)).absolutePath().compare(Folder, Qt::CaseInsensitive) != 0) continue;
        const auto Name = QString::fromStdString(Other.name_);
        Bytes += Name.toUtf8().size() + 3;
        if (Bytes > 128 * 1024) return Data;
        Names.append(Name);
    }
    const auto Order = QJsonArray::fromStringList(Names);
    if (Names.contains(QString::fromStdString(Entry.name_)) && QJsonDocument(Order).toJson(QJsonDocument::Compact).size() <= 128 * 1024)
        Data["order"] = Order;
    return Data;
}

QModelIndex QuickVideo::viewerRow() const
{
    const auto* State = stateOf(shown_);
    auto* Grid = GridFor(State ? State->source_.data() : nullptr);
    if (!Grid || !Grid->BaseView()) return {};
    const auto Index = SourceRow(Grid->BaseView()->focusedRow());
    const auto* Model = qobject_cast<const CFSModel*>(Index.model());
    const auto File = Model && Index.isValid() ? Model->GetFileInfo(Index) : nullptr;
    return File && File->storageEntry_ && Matches(current_, *File->storageEntry_) ? Index : QModelIndex{};
}

void QuickVideo::openViewer()
{
    if (!session_ || blocked(current_.path_)) return;
    const auto Index = viewerRow();
    if (Index.isValid()) {
        owner_->Dispatch("hc.viewer.open", {}, "video", Index);
        return;
    }
    // An adopted PIP need not belong to either panel. Never use unrelated rows.
    const auto Media = current_;
    const auto Launch = [this, Media](Source Content) {
        if (!Content || !session_ || current_.path_ != Media.path_ || blocked(Media.path_)) return;
        hc::document::DocumentOpenRequest Request;
        Request.stillCurrent_ = [Guard = QPointer<QuickVideo>(this), Path = Media.path_] {
            return Guard && Guard->current_.path_ == Path && !Guard->blocked(Path);
        };
        Request.documents_.push_back({Content, {}, transfer()});
        auto* Documents = owner_->documents_;
        Documents->Open(Documents->Capture(std::move(Request)));
    };
    if (content_ && Matches(Media, content_->Describe())) return Launch(content_);
    if (Media.path_.isEmpty()) return;
    auto* Watch = new QFutureWatcher<Source>(this);
    connect(Watch, &QFutureWatcher<Source>::finished, this, [Watch, Launch] {
        Watch->deleteLater();
        Launch(Watch->result());
    });
    Watch->setFuture(QtConcurrent::run([Path = Media.path_]() -> Source {
        const auto Kind = QDir::fromNativeSeparators(Path).startsWith("//") ? LocatorKind::Smb : LocatorKind::Local;
        auto Reader = MakeNativeReadProvider(Kind);
        if (!Reader) return {};
        auto Entry = Reader->Resolve(Locator{Kind, QDir::toNativeSeparators(Path).toStdString()}, {}).get();
        return Entry.HasValue() ? std::make_shared<ProviderContentSource>(Reader, Entry.Value()) : Source{};
    }));
}

bool QuickVideo::blocked(const QString& Path) const
{
    for (const auto& [Job, Change] : mutations_)
        if (Under(Path, Change.paths_)) return true;
    return false;
}

std::function<void(const std::string&)> QuickVideo::Release(const QStringList& Paths)
{
    // The job ID is assigned after preparation. Reserve the paths before any
    // nested event loop can dispatch a preview or a second file operation.
    const auto Ticket = "preparing:" + std::to_string(++token_);
    auto& Change = mutations_[Ticket];
    Change.view_ = owner_->quick().view_;
    Change.selection_ = owner_->quick().key_;
    const auto Bind = [Guard = QPointer<QuickVideo>(this), Ticket](const std::string& Job) {
        if (!Guard) return;
        if (Job.empty()) return Guard->Finished(Ticket, false);
        auto Node = Guard->mutations_.extract(Ticket);
        if (Node) {
            Node.key() = Job;
            Guard->mutations_.insert(std::move(Node));
        }
    };
    QStringList Targets;
    for (const auto& Path : Paths) {
        if (Path.isEmpty()) continue;
        Change.paths_.append(Normalized(Path));
        if (IsMediaPath(Path)) Targets.append(Path);
    }
    const auto Affected = [&](const QString& Path) { return Under(Path, Change.paths_); };
    const auto SourceAffected = [&](const Source& Content) {
        return Content && Affected(QString::fromStdString(Content->Describe().locator_.root_));
    };
    if (Affected(pip_.path_) || SourceAffected(pipContent_)) pendingTake_.reset();
    if (Affected(probePath_)) probing_.request_stop();
    if (std::any_of(stepTargets_.cbegin(), stepTargets_.cend(), Affected)) stepping_.request_stop();
    if (Affected(pipLoadingPath_) || std::any_of(pipStepTargets_.cbegin(), pipStepTargets_.cend(), Affected))
        pipLoading_.request_stop();
    if (Affected(loadingPath_)) {
        Change.pending_ = true;
        loading_.request_stop();
        if (owner_->quick().view_) owner_->quick().view_->CloseView();
    }
    const bool Away = !pipId_.isEmpty() && pip_.itemKey_ == current_.itemKey_;
    const bool Hidden = hidden();
    bool Leave = false;
    const bool ReleasePip = client_->OwnsPip() && !pipId_.isEmpty() && (Affected(pip_.path_) || SourceAffected(pipContent_));
    if (session_ && !Away) {
        const auto& Tracks = session_->Info().subtitles_;
        if (Affected(current_.path_) || SourceAffected(content_) ||
            std::any_of(Tracks.cbegin(), Tracks.cend(), [&](const auto& Track) { return Affected(Track.path_); })) {
            Leave = Hidden;
            if (!Hidden) Change.panel_ = Resume{current_.path_, session_->Snapshot(), current_, lease_, content_, size_};
            if (current_.temporary_ && IsMediaPath(current_.path_)) Targets.append(current_.path_);
            if (!Hidden) loading_.request_stop();
        }
    }
    QEventLoop Loop;
    QPointer<Session> Taking;
    if (ReleasePip) {
        pipLoading_.request_stop();
        if (pip_.temporary_ && IsMediaPath(pip_.path_)) Targets.append(pip_.path_);
        Change.pip_ = Resume{pip_.path_, {}, pip_, pipLease_, pipContent_, pipSize_};
        Taking = client_->TakePip(Place::Panel, std::exchange(pipId_, {}));
        connect(Taking, &Session::PipTaken, &Loop, [Taking, &Change](const Request& Actual) {
            Change.pip_->media_ = Actual;
            Change.pip_->state_ = Taking->Snapshot();
        });
        connect(Taking, &Session::PipUnavailable, &Loop, [&Change] { Change.pip_.reset(); });
        pip_ = {};
        pipLease_.reset();
        pipContent_.reset();
    }
    if (Targets.isEmpty() || (!client_->HostConnected() && !session_ && !Taking)) return Bind;
    QTimer Timer;
    Timer.setSingleShot(true);
    connect(&Timer, &QTimer::timeout, &Loop, &QEventLoop::quit);
    connect(client_, &VideoClient::HostLost, &Loop, &QEventLoop::quit);
    QSet<qint64> Pending;
    connect(client_, &VideoClient::TargetsReleased, &Loop, [&](qint64 Token) {
        if (Pending.remove(Token) && Pending.isEmpty()) Loop.quit();
    });
    // Bound both the message size and the total UI wait, even for very large selections.
    for (int Offset = 0; Offset < Targets.size();) {
        QStringList Part;
        qsizetype Bytes = 0;
        while (Offset < Targets.size() && Part.size() < 2048 && Bytes < 256 * 1024) {
            Bytes += Targets[Offset].toUtf8().size() + 3;
            Part.append(Targets[Offset++]);
        }
        Pending.insert(++token_);
        client_->ReleaseIfTarget(Part, token_);
    }
    // Queue the host release before closing the panel proxy, so the release
    // acknowledgement covers the file users of that session as well.
    if (Hidden && (Leave || (ReleasePip && Away))) {
        // 숨은 화면은 돌아왔을 때 다시 연다. 작업하는 동안 돌아왔으면 끝난 뒤에 연다.
        if (auto* State = Change.pending_ ? nullptr : stateOf(shown_)) {
            Change.view_ = shown_;
            Change.selection_ = State->key_;
            Change.pending_ = true;
        }
        yield();
    } else if ((Change.panel_ || (ReleasePip && Away)) && Change.view_ && owner_->quick().view_ == Change.view_
        && owner_->quick().key_ == Change.selection_) Change.view_->CloseView();
    Timer.start(2000);
    if (!Pending.isEmpty()) Loop.exec(QEventLoop::ExcludeUserInputEvents);
    if (Taking) Taking->deleteLater();
    if (!Pending.isEmpty()) qCWarning(quickVideoLog) << "video release acknowledgement missing";
    return Bind;
}

void QuickVideo::Rename(const std::string& Job, const QString& From, const QString& To)
{
    const auto Found = mutations_.find(Job);
    if (Found == mutations_.end()) return;
    auto& Change = Found->second;
    for (auto& Left : left_)
        if (Normalized(Left.target_) == Normalized(From)) Left.target_ = To;
    for (auto* Item : {&Change.panel_, &Change.pip_}) {
        if (!*Item || Normalized((*Item)->target_) != Normalized(From)) continue;
        (*Item)->target_ = To;
        Change.renamed_ = true;
    }
    if (!(Change.renamed_ || Change.pending_)) return;
    // A directory notification can expose the destination before the job result.
    Change.paths_.append(Normalized(To));
    if (!Change.pip_ || current_.itemKey_.isEmpty()) {
        const auto* State = stateOf(Change.view_);
        auto* Grid = GridFor(State ? State->source_.data() : owner_->quick().source_.data());
        auto* Model = Grid ? qobject_cast<CFSModel*>(Grid->BaseModel()) : nullptr;
        if (Model) owner_->createdFileFocus_[Job] = {Model->property("hc.tabId").toString().toStdString(),
            Model->WorkspaceLocation(), Model, QFileInfo(To).fileName(), false};
    }
}

void QuickVideo::Finished(const hc::operations::JobResult& Result)
{
    using namespace hc::operations;
    const auto& Job = Result.snapshot_;
    const auto Found = mutations_.find(Job.id_);
    if (Found == mutations_.end()) return;
    const auto& Change = Found->second;
    const bool Success = Job.state_ == JobState::Completed && !Job.cancelRequested_ && !Job.error_
        && Job.completedItems_ > 0 && !Job.failedItems_ && !Job.skippedItems_;
    if ((!Change.panel_ && !Change.pip_) || (Success && Job.metadata_.kind_ != JobKind::Move))
        return Finished(Job.id_, Success);

    const auto Target = [](const std::optional<Resume>& Saved) {
        return Saved ? ReleaseTarget{Saved->content_, Saved->media_.path_} : ReleaseTarget{};
    };
    using Answer = std::pair<bool, bool>;
    auto* Watch = new QFutureWatcher<Answer>(this);
    connect(Watch, &QFutureWatcher<Answer>::finished, this, [this, Watch, Id = Job.id_] {
        const auto [PanelRemoved, PipRemoved] = Watch->result();
        Watch->deleteLater();
        const auto Found = mutations_.find(Id);
        if (Found == mutations_.end()) return;
        auto& Change = Found->second;
        if (PanelRemoved) Change.panel_.reset();
        if (PipRemoved) Change.pip_.reset();
        Finished(Id, false);
    });
    Watch->setFuture(QtConcurrent::run(RemovedSources, Target(Change.panel_), Target(Change.pip_), Result.outcomes_,
        Result.outcomes_ ? std::vector<ItemOutcome>{} : Result.items_));
}

void QuickVideo::Finished(const std::string& Job, bool Success)
{
    auto Found = mutations_.extract(Job);
    if (!Found) return;
    auto& Change = Found.mapped();
    const bool SameView = Change.view_ && Change.view_ == owner_->quick().view_;
    if (Change.pip_ && (!Success || Change.renamed_) && !sending_ && client_->PipId().isEmpty()
        && Change.pip_->state_.state_ != State::Idle) {
        const auto& Saved = *Change.pip_;
        auto Media = Saved.media_;
        if (Success) {
            Media.path_ = Media.itemKey_ = Saved.target_;
            Media.displayName_ = QFileInfo(Media.path_).fileName();
        }
        if (!blocked(Media.path_)) {
            pip_ = Media;
            pipLease_ = Saved.lease_;
            pipContent_ = Saved.content_;
            pipSize_ = Saved.size_;
            pip_.startMs_ = Saved.state_.positionMs_;
            pip_.start_ = Playing(Saved.state_) ? Start::Play : Start::Still;
            auto* Restored = client_->CreateSession();
            connect(Restored, &Session::SnapshotChanged, Restored, [Restored](const Snapshot& S) {
                if (S.place_ == Place::Pip || S.state_ == State::Failed) Restored->deleteLater();
            });
            Restored->SetVolume(Saved.state_.volume_);
            Restored->SetMuted(Saved.state_.muted_);
            Restored->SetRate(Saved.state_.rate_);
            Restored->SetEndAction(Saved.state_.endAction_);
            Restored->SetSubtitleStyle(VideoSubtitleStyle(settings_.value("subtitle").toObject()));
            Restored->Open(pip_);
            sending_ = true;
            client_->SendToPip(Restored);
        }
    }
    if (!SameView) {
        // 작업하는 동안 다른 워크스페이스로 옮겨 갔다. 돌아왔을 때 다시 연다.
        auto* State = stateOf(Change.view_);
        if (State && Change.panel_ && (!Success || Change.renamed_)) {
            if (!Success) Change.panel_->target_ = Change.panel_->media_.path_;
            left_[Change.view_] = *Change.panel_;
        }
        if (State && State->key_ == Change.selection_) State->key_.clear();
        return;
    }
    if (Success && (Change.renamed_ || Change.pending_)) {
        // During a model reset the selection key may be empty or already refer to
        // the blocked destination. Retry that preview only when no other one is open.
        if (!owner_->quick().view_->HasVideo()) owner_->quick().key_.clear();
    } else if (Change.selection_ != owner_->quick().key_) return;
    if (Change.panel_ && (!Success || Change.renamed_)) {
        auto Saved = *Change.panel_;
        if (!Success) Saved.target_ = Saved.media_.path_;
        if (blocked(Saved.target_)) return;
        if (!Success) yield();
        resume_ = Saved;
        if (!Success) {
            content_ = Saved.content_;
            size_ = Saved.size_;
            display(Saved.media_, Saved.lease_);
        }
    }
    // A successful rename is reopened by the refreshed model, never from a
    // stale row. Failed preparations retry the selection that was cancelled.
    if (!Success && Change.pip_ && sending_ && !session_) {
        size_ = pipSize_;
        content_ = pipContent_;
        display(pip_, pipLease_);
        if (player_ && shown_) shown_->SetVideoAway(true);
    }
    if (!Success && Change.pending_) {
        owner_->quick().key_.clear();
        owner_->refreshPreview();
    }
}
