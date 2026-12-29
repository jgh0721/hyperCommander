#include "stdafx.h"
#include "commandMgr.hpp"
#include "commandUiConfig.hpp"
#include "UniqueLibs/meta/tagSettings.hpp"

/// UIs
#include "UIs/dlgMain.hpp"
#include "UIs/cmpPanel.hpp"

/// 공통 라이브러리
#include "cmnBase.hpp"

/// 외부 라이브러리
#include <QtnGridBase.h>

#include "builtInFsModel.hpp"

#include "ShlObj.h"

#include <QTimer>

using namespace nsCmn;
using namespace nsCmn::nsCmnQt;

////////////////////////////////////////////////////////////////////////////////

CCommandMgr::CCommandMgr( QObject* parent )
    : QObject( parent )
{
    SpMapKeyToCMDText_ = std::make_shared< TyMapShortcutToCMDStr >();
    connect(this, &CCommandMgr::ShortcutsChanged, this, &CCommandMgr::refreshGlobalShortcuts);
}

void CCommandMgr::Refresh()
{
    const auto General=hc::settings::AppSettings().Read(hc::settings::Section::General).toObject();
    SpMapKeyToCMDText_ = std::make_shared<TyMapShortcutToCMDStr>(hc::ui::EffectiveShortcuts(General,
        hc::settings::AppSettings().Read(hc::settings::Section::Shortcuts).toObject()));
    if (!hc::meta::TagsEnabled(General["tags"].toObject())) {
        for (auto It=SpMapKeyToCMDText_->begin();It!=SpMapKeyToCMDText_->end();) {
            if (It.value().startsWith(QLatin1StringView("hc.tag."))) It=SpMapKeyToCMDText_->erase(It);
            else ++It;
        }
    }
    emit ShortcutsChanged();
}

TyMapShortcutToCMDStr CCommandMgr::Retrieve() const
{
    return *( retrieve() );
}

TyHC_COMMAND CCommandMgr::GetDefaultCMD( const QString& Command )
{
    return hc::ui::FindCommand(Command);
}

TyMapShortcutToCMDStr CCommandMgr::RetrieveForCommand(const QString& Id) const
{
    if (hc::ui::IsViewScopedCommand(Id)) return RetrieveForScope(hc::ui::HomeScope(Id));
    return hc::ui::IsCommandLineShortcut(Id)
        ? hc::ui::EffectiveCommandLineShortcuts(hc::settings::AppSettings().Read(hc::settings::Section::Shortcuts).toObject())
        : Retrieve();
}

TyMapShortcutToCMDStr CCommandMgr::RetrieveForScope(hc::ui::InputScope Scope) const
{
    if (Scope == hc::ui::InputScope::Global) return Retrieve();
    return hc::ui::EffectiveScopeShortcuts(hc::settings::AppSettings().Read(hc::settings::Section::Shortcuts).toObject(), Scope);
}

void CCommandMgr::SetShortcutInScope(QKeyCombination Key, const QString& CMD, hc::ui::InputScope Scope)
{
    if (Scope == hc::ui::InputScope::Global || Scope == hc::ui::InputScope::CommandLine) { SetShortcutWithCMD(Key, CMD); return; }
    if (GetDefaultCMD(CMD).Name.isEmpty() || !hc::ui::ScopeAccepts(Scope, CMD) || hc::ui::IsProtectedScopeKey(Key, Scope)) return;
    auto Overrides = hc::settings::AppSettings().Read(hc::settings::Section::Shortcuts).toObject();
    auto Scoped = Overrides[hc::ui::ScopeKey(Scope)].toObject();
    if (Scope == hc::ui::InputScope::VideoView) {
        for (const auto& Old : hc::ui::CommandKeys(RetrieveForScope(Scope), CMD))
            Scoped[Old.toString(QKeySequence::PortableText)] = QJsonValue::Null;
    }
    Scoped[QKeySequence(Key).toString(QKeySequence::PortableText)] = hc::ui::CommandId(CMD);
    Overrides[hc::ui::ScopeKey(Scope)] = Scoped;
    hc::settings::AppSettings().Put(hc::settings::Section::Shortcuts, Overrides);
    emit ShortcutsChanged();
}

void CCommandMgr::DelShortcutInScope(QKeyCombination Key, const QString& Id, hc::ui::InputScope Scope)
{
    if (Scope == hc::ui::InputScope::Global || Scope == hc::ui::InputScope::CommandLine) { DelShortcut(Key, Id); return; }
    auto Overrides = hc::settings::AppSettings().Read(hc::settings::Section::Shortcuts).toObject();
    auto Scoped = Overrides[hc::ui::ScopeKey(Scope)].toObject();
    // 기본 키를 지우는 경우를 포함해 null로 표시한다. 기본값에 없는 키의 null은 효과가 없다.
    Scoped[QKeySequence(Key).toString(QKeySequence::PortableText)] = QJsonValue::Null;
    Overrides[hc::ui::ScopeKey(Scope)] = Scoped;
    hc::settings::AppSettings().Put(hc::settings::Section::Shortcuts, Overrides);
    emit ShortcutsChanged();
}

void CCommandMgr::ResetScope(hc::ui::InputScope Scope)
{
    auto Overrides = hc::settings::AppSettings().Read(hc::settings::Section::Shortcuts).toObject();
    Overrides.remove(hc::ui::ScopeKey(Scope));
    hc::settings::AppSettings().Put(hc::settings::Section::Shortcuts, Overrides);
    emit ShortcutsChanged();
}

bool CCommandMgr::ProcessScopedKeyPress(QKeyEvent* KeyEvent, hc::ui::InputScope Scope, const QModelIndex& CursorIndex)
{
    const auto Id = hc::ui::ScopeShortcut(*KeyEvent, hc::settings::AppSettings().Read(hc::settings::Section::Shortcuts).toObject(), Scope);
    if (Id.isEmpty() || !bridge_) return false;
    if (bridge_->ExecuteCommand(Id, CursorIndex)) { KeyEvent->accept(); return true; }
    return false;
}

void CCommandMgr::SetShortcutWithCMD( QKeyCombination Key, const QString& CMD )
{
    if (GetDefaultCMD(CMD).Name.isEmpty()) return;
    if (hc::ui::IsViewScopedCommand(CMD)) { SetShortcutInScope(Key, CMD, hc::ui::HomeScope(CMD)); return; }
    if (hc::ui::IsCommandLineShortcut(CMD)) {
        auto Overrides = hc::settings::AppSettings().Read(hc::settings::Section::Shortcuts).toObject();
        auto Scoped = hc::ui::CommandLineShortcutOverrides(Overrides);
        Scoped[QKeySequence(Key).toString(QKeySequence::PortableText)] = hc::ui::CommandId(CMD);
        Overrides["commandLine"] = Scoped;
        hc::settings::AppSettings().Put(hc::settings::Section::Shortcuts, Overrides);
        emit ShortcutsChanged(); return;
    }
    auto Overrides = hc::settings::AppSettings().Read(hc::settings::Section::Shortcuts).toObject();
    Overrides[QKeySequence(Key).toString(QKeySequence::PortableText)] = hc::ui::CommandId(CMD);
    if (hc::settings::AppSettings().Put(hc::settings::Section::Shortcuts, Overrides)) Refresh();
}

void CCommandMgr::DelShortcut( QKeyCombination Key, const QString& Id )
{
    if (hc::ui::IsViewScopedCommand(Id)) { DelShortcutInScope(Key, Id, hc::ui::HomeScope(Id)); return; }
    if (hc::ui::IsCommandLineShortcut(Id)) {
        auto Overrides = hc::settings::AppSettings().Read(hc::settings::Section::Shortcuts).toObject();
        auto Scoped = hc::ui::CommandLineShortcutOverrides(Overrides);
        Scoped[QKeySequence(Key).toString(QKeySequence::PortableText)] = QJsonValue::Null;
        Overrides["commandLine"] = Scoped;
        hc::settings::AppSettings().Put(hc::settings::Section::Shortcuts, Overrides);
        emit ShortcutsChanged(); return;
    }
    auto Overrides = hc::settings::AppSettings().Read(hc::settings::Section::Shortcuts).toObject();
    Overrides[QKeySequence(Key).toString(QKeySequence::PortableText)] = QJsonValue::Null;
    if (!hc::settings::AppSettings().Put(hc::settings::Section::Shortcuts, Overrides)) return;
    // Explicitly clearing the last search key must also cancel its global fallback.
    const auto Current = SpMapKeyToCMDText_->value(Key);
    if (Current == "hc.search.window" && GlobalShortcutEnabled(Current)
        && hc::ui::CommandKeys(*SpMapKeyToCMDText_, Current).size() == 1)
        SetGlobalShortcutEnabled(Current, false);
    else Refresh();
}

QWidget* CCommandMgr::GetMainUI() const
{
    if (bridge_) {
        auto* Window = bridge_->Current();
        return Window ? Window->Main() : nullptr;
    }
    return MainUI_;
}

void CCommandMgr::SetMainUI( QWidget* MainUI )
{
    if (!MainUI) return;
    const bool First = !bridge_;
    if (First) MainUI_ = MainUI;
    Ensure(MainUI);
    if (First) {
        qApp->installNativeEventFilter(this);
        Refresh();
    }
}

void CCommandMgr::Detach(QWidget* Main, QWidget* Next)
{
    if (!bridge_ || !bridge_->For(Main)) return;
    if (MainUI_ == Main) MainUI_ = Next;
    bridge_->Detach(Main);
    if (Next) return;
    clearGlobalShortcuts();
    if (qApp) qApp->removeNativeEventFilter(this);
    bridge_->setParent(Main);
    bridge_.clear();
}

CommandWindow* CCommandMgr::Ensure(QWidget* Main)
{
    if (!Main) return nullptr;
    if (!bridge_) {
        bridge_ = new CommandUiBridge(Main);
        bridge_->setParent(&CAppWindows::Ensure());
    }
    auto* Window = bridge_->Attach(Main);
    if (qobject_cast<QMainUI*>(Main)) bridge_->initializeWindow(Window);
    return Window;
}

bool CCommandMgr::ProcessKeyPressEvent(const QObject* Receiver, QKeyEvent* Key, const QModelIndex& Index)
{
    bool Handled = false;
    if (bridge_) bridge_->RunFrom(Receiver, [&](CommandWindow*) { Handled = ProcessKeyPressEvent(Key, Index); });
    return Handled;
}

bool CCommandMgr::ProcessScopedKeyPress(const QObject* Receiver, QKeyEvent* Key, hc::ui::InputScope Scope, const QModelIndex& Index)
{
    bool Handled = false;
    if (bridge_) bridge_->RunFrom(Receiver, [&](CommandWindow*) { Handled = ProcessScopedKeyPress(Key, Scope, Index); });
    return Handled;
}

bool CCommandMgr::InvokeCommand(const QObject* Receiver, const QString& Id, const QModelIndex& Index)
{
    bool Handled = false;
    if (bridge_) bridge_->RunFrom(Receiver, [&](CommandWindow*) { Handled = InvokeCommand(Id, Index); });
    return Handled;
}

bool CCommandMgr::ProcessKeyPressEvent( QKeyEvent* KeyEvent, const QModelIndex& CursorIndex )
{
    // Esc 는 패널에 걸린 일시 상태를 한 번에 하나씩 끝낸다. 방금 켠 미리 듣기가 클립보드 표시보다 먼저다.
    if (bridge_ && KeyEvent->key() == Qt::Key_Escape && KeyEvent->modifiers() == Qt::NoModifier
        && (bridge_->CancelAudioPreview() || bridge_->CancelClipboard() || bridge_->CancelFlatListing())) {
        KeyEvent->accept(); return true;
    }
    const bool Executed = hc::ui::InvokeShortcut(*KeyEvent, *retrieve(), [this, &CursorIndex, Modified = KeyEvent->modifiers() != Qt::NoModifier](const QString& Id) {
        if (Id.startsWith("hc.tag.")) {
            // Keep EPUB, document and command line shortcuts in their own windows.
            auto* Focus=QApplication::focusWidget();
            if (!Focus || Focus->window()!=GetMainUI()) return false;
            while (Focus && !qobject_cast<CGridView*>(Focus)) Focus=Focus->parentWidget();
            if (!Focus) return false;
        }
        if (bridge_ && Id == "hc.panel.toggleSolo" && bridge_->PressSoloKey(Modified)) return true;
        if (bridge_ && (Id == "hc.tab.next" || Id == "hc.tab.previous") && bridge_->StepTab(Id == "hc.tab.next" ? 1 : -1)) return true;
        if (bridge_ && bridge_->ExecuteCommand(Id, CursorIndex)) return true;
        return InvokeCommand( Id, CursorIndex );
    });
    if (Executed) KeyEvent->accept();
    return Executed;
}

bool CCommandMgr::InvokeCommand( const QString& Id, const QModelIndex& CursorIndex )
{
    using TyHandler = void ( CCommandMgr::* )( const QModelIndex& );
    struct TyCommandHandler
    {
        QLatin1String commandId_;
        TyHandler     handler_;
    };
    static const TyCommandHandler Handlers[] = {
        { QLatin1String( "hc.tab.new" ),               &CCommandMgr::TabNew },
        { QLatin1String( "hc.tab.previous" ),          &CCommandMgr::TabPrevious },
        { QLatin1String( "hc.tab.next" ),              &CCommandMgr::TabNext },
        { QLatin1String( "hc.tab.close" ),             &CCommandMgr::TabClose },
        { QLatin1String( "hc.viewer.quick" ),          &CCommandMgr::ViewerQuick },
        { QLatin1String( "hc.file.copy" ),             &CCommandMgr::FileCopy },
        { QLatin1String( "hc.file.rename" ),           &CCommandMgr::FileRename },
        { QLatin1String( "hc.viewer.open" ),           &CCommandMgr::ViewerOpen },
        { QLatin1String( "hc.navigate.open" ),         &CCommandMgr::NavigateOpen },
        { QLatin1String( "hc.file.mkdir" ),            &CCommandMgr::FileMkdir },
        { QLatin1String( "hc.file.delete" ),           &CCommandMgr::FileDelete },
        { QLatin1String( "hc.file.normalize" ),        &CCommandMgr::FileNormalize },
        { QLatin1String( "hc.file.attributes" ),       &CCommandMgr::FileAttributes },
        { QLatin1String( "hc.file.ads.allowInternetBlock" ), &CCommandMgr::AllowInternetBlock },
        { QLatin1String( "hc.selection.invert" ),      &CCommandMgr::SelectionInvert },
        { QLatin1String( "hc.file.batchRename" ),      &CCommandMgr::FileBatchRename },
        { QLatin1String( "hc.file.new" ),              &CCommandMgr::FileNew },
        { QLatin1String( "hc.media.convert" ),          &CCommandMgr::MediaConvert },
        { QLatin1String( "hc.archive.create" ),        &CCommandMgr::ArchiveCreate },
        { QLatin1String( "hc.archive.extract" ),       &CCommandMgr::ArchiveExtract },
        { QLatin1String( "hc.view.hidden" ),           &CCommandMgr::ViewHidden },
        { QLatin1String( "hc.navigate.refresh" ),      &CCommandMgr::NavigateRefresh },
        { QLatin1String( "hc.navigate.favorites" ),    &CCommandMgr::NavigateFavorites },
        { QLatin1String( "hc.panel.switch" ),          &CCommandMgr::PanelSwitch },
        { QLatin1String( "hc.file.edit" ),             &CCommandMgr::FileEdit },
    };
    const auto CommandId = hc::ui::CommandId( Id );
    for( const auto& Handler : Handlers )
    {
        if( Handler.commandId_ != CommandId ) continue;
        ( this->*Handler.handler_ )( CursorIndex );
        return true;
    }
    return false;
}

void CCommandMgr::ProcessFavoriteDir( const QString& Command, const QString& Path )
{
    if( Command.startsWith( "cd ", Qt::CaseInsensitive ) == true )
    {
        auto Arg = Command.mid( 3 );

        if( Arg.startsWith( R"(\\\)" ) == true )
        {
            // VFS 플러그인
        }
        else
        {
            if( Arg.startsWith( "\"" ) == true && Arg.endsWith( "\"" ) == true )
                Arg = Arg.mid( 1, Arg.size() - 2 );

            NavigatePath( QModelIndex(), QStringList() << Arg << Path );
            return;
        }
    }

    Q_ASSERT( false );
}

////////////////////////////////////////////////////////////////////////////
/// 명령 핸들러

namespace
{
    // 호출을 기다리는 동안 닫힌 탭의 색인을 새 탭에서 해석하지 않는다.
    void PostCommand(CCommandMgr* Commands, const char* Name, const QModelIndex& Index, std::optional<QVariant> Parameter = {})
    {
        const auto Dropped = [Name](const char* Reason) { qWarning("PostCommand %s dropped (%s)", Name, Reason); };
        const QPointer<QWidget> Main = Commands->GetMainUI();
        if (!Main) return Dropped("no window");
        if (!Commands->Bridge()) return Dropped("no bridge");
        const auto Origin = Commands->Bridge()->CaptureOrigin();
        QTimer::singleShot(0, Commands, [Commands, Main, Name, Origin, Saved = QPersistentModelIndex(Index), Valid = Index.isValid(), Parameter, Dropped] {
            if (!Main) return Dropped("window closed");
            if (Valid && !Saved.isValid()) return Dropped("index invalidated");
            auto* Bridge = Commands->Bridge();
            if (!Bridge) return Dropped("bridge closed");
            if (!Bridge->RunFrom(Main, [&](CommandWindow*) {
                if (!Bridge->CurrentTab(Origin)) return Dropped("panel or tab changed");
                const QModelIndex At = Saved;
                const bool Invoked = Parameter
                    ? QMetaObject::invokeMethod(Main.data(), Name, Qt::DirectConnection, Q_ARG(const QModelIndex&, At), Q_ARG(const QVariant&, *Parameter))
                    : QMetaObject::invokeMethod(Main.data(), Name, Qt::DirectConnection, Q_ARG(const QModelIndex&, At));
                if (!Invoked) Dropped("method unavailable");
            })) Dropped("window detached");
        });
    }
}

DEFINE_HC_COMMAND( CCommandMgr, TabNew )
{
    if (bridge_) { bridge_->Dispatch("hc.tab.new", {}, "shortcut", CursorIndex); return; }
    PostCommand(this, __FUNCNAME__, CursorIndex);
}

DEFINE_HC_COMMAND( CCommandMgr, TabPrevious )
{
    if (bridge_) { bridge_->Dispatch("hc.tab.previous", {}, "shortcut", CursorIndex); return; }
    PostCommand(this, __FUNCNAME__, CursorIndex);
}

DEFINE_HC_COMMAND( CCommandMgr, TabNext )
{
    if (bridge_) { bridge_->Dispatch("hc.tab.next", {}, "shortcut", CursorIndex); return; }
    PostCommand(this, __FUNCNAME__, CursorIndex);
}

DEFINE_HC_COMMAND( CCommandMgr, TabClose )
{
    if (bridge_) { bridge_->Dispatch("hc.tab.close", {}, "shortcut", CursorIndex); return; }
    PostCommand(this, __FUNCNAME__, CursorIndex);
}

DEFINE_HC_COMMAND( CCommandMgr, ViewerQuick )
{
    if (bridge_) { bridge_->Dispatch("hc.viewer.quick", {}, "shortcut", CursorIndex); return; }
    PostCommand(this, __FUNCNAME__, CursorIndex);
}

DEFINE_HC_COMMAND( CCommandMgr, FileCopy )
{
    if (bridge_) { bridge_->PromptFileOperation("hc.file.copy", "shortcut", CursorIndex); return; }
    PostCommand(this, __FUNCNAME__, CursorIndex);
}

DEFINE_HC_COMMAND( CCommandMgr, FileRename )
{
    if (bridge_) { bridge_->PromptFileOperation("hc.file.rename", "shortcut", CursorIndex); return; }
    PostCommand(this, __FUNCNAME__, CursorIndex);
}

DEFINE_HC_COMMAND( CCommandMgr, ViewerOpen )
{
    if (bridge_) { bridge_->Dispatch("hc.viewer.open", {}, "shortcut", CursorIndex); return; }
    PostCommand(this, __FUNCNAME__, CursorIndex);
}

DEFINE_HC_COMMAND( CCommandMgr, NavigateOpen )
{
    if (bridge_ && bridge_->DispatchFolder(CursorIndex)) return;
    PostCommand(this, __FUNCNAME__, CursorIndex);
}

DEFINE_HC_COMMAND(CCommandMgr, MediaConvert) { if (bridge_) bridge_->PromptMedia(CursorIndex); }
DEFINE_HC_COMMAND(CCommandMgr, ArchiveCreate) { if (bridge_) bridge_->PromptArchive(false, CursorIndex); }
DEFINE_HC_COMMAND(CCommandMgr, ArchiveExtract) { if (bridge_) bridge_->PromptArchive(true, CursorIndex); }

DEFINE_HC_COMMAND( CCommandMgr, FileMkdir )
{
    if (bridge_) bridge_->PromptFileOperation("hc.file.mkdir", "shortcut", CursorIndex);
}

DEFINE_HC_COMMAND( CCommandMgr, FileDelete )
{
    if (bridge_) bridge_->PromptFileOperation("hc.file.delete", "shortcut", CursorIndex);
}

DEFINE_HC_COMMAND( CCommandMgr, FileNormalize )
{
    PostCommand(this, __FUNCNAME__, CursorIndex);
}

DEFINE_HC_COMMAND( CCommandMgr, AllowInternetBlock )
{
    if (bridge_) bridge_->AllowInternetBlock(CursorIndex);
}

DEFINE_HC_COMMAND( CCommandMgr, FileAttributes )
{
    if (bridge_) { bridge_->PromptFileAttributes(CursorIndex); return; }
    PostCommand(this, __FUNCNAME__, CursorIndex);
}
DEFINE_HC_COMMAND( CCommandMgr, SelectionInvert )
{
    // Complete the cursor move before a queued selection repeat resolves its index.
    QMetaObject::invokeMethod( GetMainUI(), __FUNCNAME__, Qt::AutoConnection, Q_ARG( const QModelIndex&, CursorIndex ) );
}

DEFINE_HC_COMMAND( CCommandMgr, FileNew )
{
    if (bridge_) bridge_->PromptFileTools(false, CursorIndex);
}

DEFINE_HC_COMMAND( CCommandMgr, FileBatchRename )
{
    if (bridge_) { bridge_->PromptFileTools(true, CursorIndex); return; }
    PostCommand(this, __FUNCNAME__, CursorIndex);
}

DEFINE_HC_COMMAND( CCommandMgr, ViewHidden )
{
    PostCommand(this, __FUNCNAME__, CursorIndex);
}

DEFINE_HC_COMMAND( CCommandMgr, NavigateRefresh )
{
    if (bridge_) { bridge_->Dispatch("hc.navigate.refresh", {}, "shortcut", CursorIndex); return; }
    PostCommand(this, __FUNCNAME__, CursorIndex);
}

DEFINE_HC_COMMAND( CCommandMgr, NavigateFavorites )
{
    PostCommand(this, __FUNCNAME__, CursorIndex);
}

DEFINE_HC_COMMAND_EX( CCommandMgr, NavigateDrive )
{
    if (bridge_)
    {
        auto Path = Parameter.toString();
        if (Path.size() == 1 && Path[0].isLetter()) Path += ":\\";
        auto* Main = qobject_cast<QMainUI*>(GetMainUI());
        if (!Main || Main->NavigateFromSystemTool(Path)) return;
        bridge_->Dispatch("hc.navigate.path", {{"path", Path}}, "shortcut", CursorIndex);
        return;
    }
    PostCommand(this, __FUNCNAME__, CursorIndex, Parameter);
}

DEFINE_HC_COMMAND_EX( CCommandMgr, NavigatePath )
{
    if (bridge_)
    {
        const auto Paths = Parameter.toStringList();
        const auto Path = Paths.isEmpty() ? Parameter.toString() : Paths.front();
        auto* Main = qobject_cast<QMainUI*>(GetMainUI());
        if (!Main || Main->NavigateFromSystemTool(Path)) return;
        bridge_->Dispatch("hc.navigate.path", {{"path", Path}}, "legacy", CursorIndex);
        return;
    }
    PostCommand(this, __FUNCNAME__, CursorIndex, Parameter);
}

DEFINE_HC_COMMAND( CCommandMgr, PanelSwitch )
{
    PostCommand(this, __FUNCNAME__, CursorIndex);
}

DEFINE_HC_COMMAND( CCommandMgr, FileEdit )
{
    if (bridge_) { bridge_->Dispatch("hc.file.edit", {}, "shortcut", CursorIndex); return; }
    PostCommand(this, __FUNCNAME__, CursorIndex);
}

CCommandMgr::TySpMapKeyToCMDStr CCommandMgr::retrieve() const
{
    return SpMapKeyToCMDText_;
}

CCommandMgr::~CCommandMgr()
{
    clearGlobalShortcuts();
    if (qApp) qApp->removeNativeEventFilter(this);
}

bool CCommandMgr::GlobalShortcutEnabled(const QString& Id) const
{
    const auto Values = hc::settings::AppSettings().Read(hc::settings::Section::General).toObject()["globalShortcuts"].toObject();
    const bool Default = Id == "hc.audio.next" || Id == "hc.audio.prev" || Id == "hc.audio.playPause"
        || Id == "hc.audio.stop" || Id == "hc.app.activate";
    return Values.value(Id).toBool(Default);
}

void CCommandMgr::SetGlobalShortcutEnabled(const QString& Id, bool Enabled)
{
    auto General = hc::settings::AppSettings().Read(hc::settings::Section::General).toObject();
    auto Values = General["globalShortcuts"].toObject(); Values[Id] = Enabled; General["globalShortcuts"] = Values;
    if (hc::settings::AppSettings().Put(hc::settings::Section::General, General)) Refresh();
}

QString CCommandMgr::GlobalShortcutError(const QString& Id) const { return globalErrors_.value(Id); }

thread_local CCommandMgr* CCommandMgr::activationKeyOwner_ = nullptr;

LRESULT CALLBACK CCommandMgr::activationKeyProc(int Code, WPARAM Message, LPARAM Data)
{
    auto* Owner = activationKeyOwner_;
    if (Code == HC_ACTION && Owner && reinterpret_cast<const KBDLLHOOKSTRUCT*>(Data)->vkCode == 'E') {
        if (Message == WM_KEYUP || Message == WM_SYSKEYUP) {
            if (std::exchange(Owner->activationKeyDown_, false)) return 1;
        } else if (Message == WM_KEYDOWN || Message == WM_SYSKEYDOWN) {
            if (Owner->activationKeyDown_) return 1;
            const auto Down = [](int Key) { return (GetAsyncKeyState(Key) & 0x8000) != 0; };
            if (Down(VK_CONTROL) && (Down(VK_LWIN) || Down(VK_RWIN)) && !Down(VK_MENU) && !Down(VK_SHIFT)
                && PostThreadMessageW(GetCurrentThreadId(), WM_HOTKEY, Owner->activationKeyId_, MAKELPARAM(MOD_CONTROL | MOD_WIN, 'E'))) {
                Owner->activationKeyDown_ = true;
                return 1;
            }
        }
    }
    return CallNextHookEx(nullptr, Code, Message, Data);
}

void CCommandMgr::clearGlobalShortcuts()
{
    if (activationKeyHook_) {
        UnhookWindowsHookEx(std::exchange(activationKeyHook_, nullptr));
        activationKeyOwner_ = nullptr;
        activationKeyDown_ = false;
    }
    for (auto It = globalKeys_.cbegin(); It != globalKeys_.cend(); ++It)
        if (It.key() != activationKeyId_) UnregisterHotKey(nullptr, It.key());
    activationKeyId_ = 0;
    globalKeys_.clear();
}

void CCommandMgr::refreshGlobalShortcuts()
{
    clearGlobalShortcuts(); globalErrors_.clear();
    if (!MainUI_) return;
    int NextId = 0x4000;
    for (auto It = SpMapKeyToCMDText_->cbegin(); It != SpMapKeyToCMDText_->cend(); ++It) {
        const auto Id = hc::ui::CommandId(It.value());
        if (!GlobalShortcutEnabled(Id)) continue;
        const auto Key = It.key(); const auto Native = hc::ui::ToNativeHotKey(Key);
        if (!Native.virtualKey_) {
            globalErrors_[Id] += tr("%1: 글로벌 등록을 지원하지 않는 키입니다. ").arg(QKeySequence(Key).toString()); continue;
        }
        const int Number = NextId++;
        const GlobalKey Binding{Id, Key, Native.modifiers_, Native.virtualKey_};
        if (RegisterHotKey(nullptr, Number, Native.modifiers_ | MOD_NOREPEAT, Native.virtualKey_)) {
            globalKeys_.insert(Number, Binding);
            continue;
        }
        const auto Error = GetLastError();
        // Windows can reserve this product default. Handle only its exact chord
        // here and let all other shortcuts use their ordinary conflict reporting.
        if (Error == ERROR_HOTKEY_ALREADY_REGISTERED && Id == "hc.app.activate"
            && Native.modifiers_ == (MOD_CONTROL | MOD_WIN) && Native.virtualKey_ == 'E') {
            activationKeyHook_ = SetWindowsHookExW(WH_KEYBOARD_LL, activationKeyProc, GetModuleHandleW(nullptr), 0);
            if (activationKeyHook_) {
                activationKeyId_ = Number;
                activationKeyOwner_ = this;
                globalKeys_.insert(Number, Binding);
                continue;
            }
        }
        globalErrors_[Id] += tr("%1: Windows 등록 실패(%2). 다른 앱의 사용 여부를 확인하세요. ").arg(QKeySequence(Key).toString()).arg(Error);
    }
}

bool CCommandMgr::nativeEventFilter(const QByteArray&, void* Message, qintptr* Result)
{
    const auto* Event = static_cast<MSG*>(Message);
    if (Event->message != WM_HOTKEY || !globalKeys_.contains(int(Event->wParam))) return false;
    const auto Binding = globalKeys_.value(int(Event->wParam));
    if (LOWORD(Event->lParam) != Binding.modifiers_ || HIWORD(Event->lParam) != Binding.virtualKey_) return false;
    // Thread hotkeys arrive as windows_dispatcher_MSG without result storage.
    if (Result) *Result = 0;
    // 다른 창이 모달 루프에서 실행 중이어도 전역 키는 현재 활성 창이 받는다.
    const auto Trigger = [&] {
        if (!bridge_) return;
        auto* Window = bridge_->For(QApplication::activeWindow());
        if (!Window) Window = bridge_->For(QApplication::focusWidget());
        if (!Window) Window = bridge_->Current();
        if (Window) bridge_->ExecuteFrom(Window, Binding.command_);
    };
    // 등록된 키도 설정의 키 캡처와 모달 대화상자에서는 정상 입력으로 전달한다.
    if (QApplication::activeModalWidget()) {
        // 창 활성화는 다른 앱에서 돌아올 때 열린 대화상자에도 포커스를 준다.
        if (Binding.command_ == "hc.app.activate") {
            DWORD ForegroundProcess = 0;
            GetWindowThreadProcessId(GetForegroundWindow(), &ForegroundProcess);
            if (ForegroundProcess != GetCurrentProcessId()) {
                Trigger();
                return true;
            }
        }
        if (auto* Focus = QApplication::focusWidget()) {
            QKeyEvent Key(QEvent::KeyPress, Binding.key_.key(), Binding.key_.keyboardModifiers());
            QCoreApplication::sendEvent(Focus, &Key);
        }
        return true;
    }
    Trigger();
    return true;
}
