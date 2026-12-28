#pragma once
#include "UniqueLibs/productDefaults.hpp"
#include "commandMgr_Defs.hpp"
#include <QJsonObject>
#include <QJsonArray>
#include <QKeySequence>
#include <QStringList>
#include <QKeyEvent>
#include <functional>
#include <algorithm>
#include <qt_windows.h>

namespace hc::ui {
// IDs are stable across menus, buttons and persisted shortcut aliases. A single
// command can have several default keys, but only one UI action.
inline QString CommandId( const QString& Name )
{
    return hc::defaults::CommandId( Name );
}

inline TyHC_COMMAND FindCommand(const QString& Name)
{
    const auto Id = CommandId(Name);
    static const auto Index = [] {
        QHash<QString, TyHC_COMMAND> Result;
        for (const auto& Command : hc::defaults::Commands()) {
            const auto Canonical = CommandId(Command.Name);
            if (!Result.contains(Canonical)) Result.insert(Canonical, Command);
        }
        return Result;
    }();
    return Index.value(Id);
}

inline bool IsCommandLineShortcut(const QString& Id)
{
    return Id.compare("hc.commandLine.execute", Qt::CaseInsensitive) == 0
        || Id.compare("hc.commandLine.keepOpen", Qt::CaseInsensitive) == 0;
}

inline TyMapShortcutToCMDStr DefaultCommandLineShortcuts()
{
    TyMapShortcutToCMDStr Values;
    for (const auto& Command : {BuiltInCMD_CommandLine_Execute, BuiltInCMD_CommandLine_KeepOpen})
        Values[Command.Default] = Command.Name;
    return Values;
}

// 입력 범위. 명령행 입력처럼 포커스가 있는 보기의 키 맵을 전역 맵보다 먼저 찾는다.
// 범위 키 맵은 settings의 shortcuts 객체 안에 범위 이름으로 둔다. 이름은 키로 해석되지 않아야 한다.
enum class InputScope { Global, CommandLine, ProcessView, ServiceView, RegistryView, SystemEnvironmentView, TagView, VideoView };

inline QString ScopeKey(InputScope Scope)
{
    switch (Scope) {
    case InputScope::CommandLine: return QStringLiteral("commandLine");
    case InputScope::ProcessView: return QStringLiteral("processView");
    case InputScope::ServiceView: return QStringLiteral("serviceView");
    case InputScope::VideoView: return QStringLiteral("videoView");
    case InputScope::TagView: return QStringLiteral("tagView");
    case InputScope::RegistryView: return QStringLiteral("registryView");
    case InputScope::SystemEnvironmentView: return hc::defaults::SystemEnvironmentScopeKey;
    default: return {};
    }
}

inline InputScope ScopeFromKey(const QString& Key)
{
    if (Key == "commandLine") return InputScope::CommandLine;
    if (Key == "processView") return InputScope::ProcessView;
    if (Key == "serviceView") return InputScope::ServiceView;
    if (Key == "videoView") return InputScope::VideoView;
    if (Key == "tagView") return InputScope::TagView;
    if (Key == "registryView") return InputScope::RegistryView;
    if (Key == ScopeKey(InputScope::SystemEnvironmentView)) return InputScope::SystemEnvironmentView;
    return InputScope::Global;
}

// 두 보기 범위가 함께 쓰는 명령. 키는 범위마다 따로 저장한다.
inline bool IsSharedViewCommand(const QString& Id)
{
    const auto Command = CommandId(Id);
    return Command == "hc.system.refreshPause" || Command == "hc.system.followLocation";
}

// 키를 보기 범위에만 두는 명령. hc.process.run은 전역에서도 실행할 수 있어 제외한다.
inline bool IsViewScopedCommand(const QString& Id)
{
    const auto Command = CommandId(Id);
    return Command.startsWith("hc.video.") || Command.startsWith("hc.tagView.") || (Command.startsWith("hc.process.") && Command != "hc.process.run") || Command.startsWith("hc.service.") || Command.startsWith("hc.registry.") || Command.startsWith("hc.systemEnvironment.") || IsSharedViewCommand(Command);
}

// 프로세스·서비스 보기에서도 그대로 실행하는 전역 명령. 나머지(파일 작업)는 덮인 파일 목록에 닿지 않도록
// 보기가 키를 삼키고, 메뉴·도구 모음에서는 비활성으로 보인다.
inline bool IsSystemViewGlobalCommand(const QString& Id)
{
    const auto Command = CommandId(Id);
    static const QStringList Prefixes{"hc.workspace.", "hc.tab.", "hc.system.", "hc.service.", "hc.process.", "hc.registry.", "hc.systemEnvironment.", "hc.audio.", "hc.panel.", "hc.terminal.",
                                      "hc.navigate.gotoDrive", "hc.commandLine.", "hc.app.", "hc.menu."};
    for (const auto& Prefix : Prefixes)
        if (Command.startsWith(Prefix)) return true;
    static const QStringList Exact{"hc.navigate.systemProcesses", "hc.navigate.systemServices", "hc.navigate.systemRegistry", "hc.navigate.systemEnvironment",
                                   "hc.navigate.refresh", "hc.navigate.forceRefresh", "hc.navigate.back", "hc.navigate.forward",
                                   "hc.navigate.path", "hc.navigate.favorites", "hc.search.focus", "hc.search.everything", "hc.search.window",
                                   "hc.viewer.quick", "hc.viewer.close", "hc.viewer.fullscreen", "hc.settings.show", "hc.connection.add", "hc.jobs.show", "hc.automation.show"};
    return Exact.contains(Command);
}

inline bool ScopeAccepts(InputScope Scope, const QString& Id)
{
    const auto Command = CommandId(Id);
    switch (Scope) {
    case InputScope::CommandLine: return IsCommandLineShortcut(Command);
    case InputScope::ProcessView: return Command.startsWith("hc.process.") || IsSharedViewCommand(Command);
    case InputScope::ServiceView: return Command.startsWith("hc.service.") || IsSharedViewCommand(Command);
    case InputScope::VideoView: return Command.startsWith("hc.video.");
    case InputScope::TagView: return Command.startsWith("hc.tagView.");
    case InputScope::RegistryView: return Command.startsWith("hc.registry.");
    case InputScope::SystemEnvironmentView: return Command.startsWith("hc.systemEnvironment.");
    default: return !IsCommandLineShortcut(Command) && !IsViewScopedCommand(Command);
    }
}

inline InputScope HomeScope(const QString& Id)
{
    const auto Command = CommandId(Id);
    if (IsCommandLineShortcut(Command)) return InputScope::CommandLine;
    if (Command.startsWith("hc.service.")) return InputScope::ServiceView;
    if (Command.startsWith("hc.video.")) return InputScope::VideoView;
    if (Command.startsWith("hc.tagView.")) return InputScope::TagView;
    if (Command.startsWith("hc.registry.")) return InputScope::RegistryView;
    if (Command.startsWith("hc.systemEnvironment.")) return InputScope::SystemEnvironmentView;
    if (IsViewScopedCommand(Command)) return InputScope::ProcessView;
    return InputScope::Global;
}

// 패널 전환·탭·검색·탐색 키는 보기 범위에서 다시 정의할 수 없다.
inline bool IsProtectedScopeKey(QKeyCombination Key, InputScope Scope = InputScope::Global)
{
    if (Scope == InputScope::VideoView) {
        // 플레이어가 파일 목록 및 Windows 전역 단축키로 전달하는 조합이다.
        if (Key.key() == Qt::Key_Tab || Key.key() == Qt::Key_Backtab ||
            Key.keyboardModifiers().testFlags(Qt::ControlModifier | Qt::AltModifier)) return true;
        // 동영상에 포커스가 있을 때 F11은 플레이어의 전체 화면 전환에 먼저 쓰인다.
        if (Key == QKeyCombination(Qt::Key_Escape) || Key == QKeyCombination(Qt::Key_F11)) return false;
    }
    if (Scope == InputScope::TagView && (Key == QKeyCombination(Qt::Key_Tab) || Key == QKeyCombination(Qt::Key_Escape))) return false;
    return hc::defaults::ProtectedScopeKeys().contains(QKeyCombination(Key.keyboardModifiers() & ~Qt::KeypadModifier, Key.key()));
}

inline TyMapShortcutToCMDStr DefaultScopeShortcuts(InputScope Scope)
{
    if (Scope == InputScope::CommandLine) return DefaultCommandLineShortcuts();
    TyMapShortcutToCMDStr Values;
    for (const auto& [Key, Id] : hc::defaults::ScopeShortcutDefaults(ScopeKey(Scope))) {
        const auto Command = FindCommand(Id);
        if (!Command.Name.isEmpty()) Values[Key] = Command.Name;
    }
    return Values;
}

inline QJsonObject CommandLineShortcutOverrides(const QJsonObject& Overrides)
{
    auto Scoped = Overrides["commandLine"].toObject();
    // Retain legacy execution-key customizations, but panel bindings (including
    // their explicit removal) never disable the command input's Enter keys.
    for (auto It = Overrides.begin(); It != Overrides.end(); ++It)
        if (It.value().isString() && IsCommandLineShortcut(It.value().toString()) && !Scoped.contains(It.key()))
            Scoped[It.key()] = It.value();
    return Scoped;
}

inline TyMapShortcutToCMDStr EffectiveCommandLineShortcuts(const QJsonObject& Overrides)
{
    // These are input-widget defaults, independent of the panel preset toggle.
    auto Values = DefaultCommandLineShortcuts();
    const auto Scoped = CommandLineShortcutOverrides(Overrides);
    for (auto It = Scoped.begin(); It != Scoped.end(); ++It) {
        const auto Key = QKeySequence::fromString(It.key(), QKeySequence::PortableText);
        if (Key.count() != 1 || Key[0].key() == Qt::Key_unknown) continue;
        if (It.value().isNull()) Values.remove(Key[0]);
        else if (IsCommandLineShortcut(It.value().toString())) Values[Key[0]] = FindCommand(It.value().toString()).Name;
    }
    return Values;
}

// 보기 범위의 실제 키 맵: 기본값 위에 사용자 지정(null은 해제)을 적용한다.
inline TyMapShortcutToCMDStr EffectiveScopeShortcuts(const QJsonObject& Overrides, InputScope Scope)
{
    if (Scope == InputScope::CommandLine) return EffectiveCommandLineShortcuts(Overrides);
    auto Values = DefaultScopeShortcuts(Scope);
    const auto Scoped = Overrides[ScopeKey(Scope)].toObject();
    for (auto It = Scoped.begin(); It != Scoped.end(); ++It) {
        const auto Key = QKeySequence::fromString(It.key(), QKeySequence::PortableText);
        if (Key.count() != 1 || Key[0].key() == Qt::Key_unknown) continue;
        if (It.value().isNull()) { Values.remove(Key[0]); continue; }
        const auto Command = FindCommand(It.value().toString());
        if (Command.Name.isEmpty() || !ScopeAccepts(Scope, Command.Name) || IsProtectedScopeKey(Key[0], Scope)) continue;
        // VideoPlayerWidget은 동작당 한 키를 받는다. 변경한 키가 기본 키를 대신한다.
        if (Scope == InputScope::VideoView)
            Values.removeIf([&](auto It) { return It.value() == Command.Name; });
        Values[Key[0]] = Command.Name;
    }
    return Values;
}

// HC와 HyperViewer 모두 SetKeys에 이 결과를 전달한다. 해제된 키도 빈 시퀀스로 명시한다.
inline QHash<QString, QKeySequence> VideoPlayerKeys(const QJsonObject& Overrides)
{
    QHash<QString, QKeySequence> Result;
    for (const auto& Item : hc::video::ShortcutDefaults)
        Result.insert(QString::fromLatin1(Item.id_), QKeySequence{});
    const auto Values = EffectiveScopeShortcuts(Overrides, InputScope::VideoView);
    for (auto It = Values.cbegin(); It != Values.cend(); ++It)
        Result.insert(CommandId(It.value()), QKeySequence(It.key()));
    return Result;
}

inline TyMapShortcutToCMDStr DefaultShortcuts(const QJsonObject& General)
{
    TyMapShortcutToCMDStr Values;
    if (!General["useBuiltInShortcuts"].toBool(hc::defaults::DefaultValue("general/useBuiltInShortcuts").toBool())) return Values;
    for (const auto& Command : hc::defaults::Commands())
        if (Command.Default.key() != Qt::Key_unknown && !IsCommandLineShortcut(Command.Name) && !IsViewScopedCommand(Command.Name)) Values[Command.Default] = Command.Name;
    for (const auto& [Key, Id] : hc::defaults::AliasShortcuts()) Values[Key] = FindCommand(Id).Name;
    const auto Changes = hc::defaults::ShortcutPresetChanges(General["shortcutPreset"].toString(hc::defaults::ExistingShortcutPreset));
    for (auto It = Changes.cbegin(); It != Changes.cend(); ++It) {
        if (It.value().isEmpty()) Values.remove(It.key());
        else {
            const auto Command = FindCommand(It.value());
            if (!Command.Name.isEmpty()) Values[It.key()] = Command.Name;
        }
    }
    return Values;
}

inline TyMapShortcutToCMDStr EffectiveShortcuts(const QJsonObject& General, const QJsonObject& Overrides)
{
    auto Values = DefaultShortcuts(General);
    const auto& Search = BuiltInCMD_SearchWindow;
    const bool GlobalSearch = General["globalShortcuts"].toObject().value(Search.Name).toBool()
        && Values.value(Search.Default) == Search.Name;
    for (auto It = Overrides.begin(); It != Overrides.end(); ++It) {
        const auto Key = QKeySequence::fromString(It.key(), QKeySequence::PortableText);
        if (Key.count() != 1 || Key[0].key() == Qt::Key_unknown) continue;
        if (It.value().isNull()) { Values.remove(Key[0]); continue; }
        const auto Command = FindCommand(It.value().toString());
        if (!Command.Name.isEmpty() && !IsCommandLineShortcut(Command.Name) && !IsViewScopedCommand(Command.Name)) Values[Key[0]] = Command.Name;
    }
    // A saved null override can leave global search enabled with no key.
    // Respect alternate bindings and never take another command's shortcut.
    if (GlobalSearch && !Values.contains(Search.Default) && !Values.values().contains(Search.Name))
        Values.insert(Search.Default, Search.Name);
    return Values;
}

// 기능 키 막대의 보기 종류. 파일 패널은 기존 functionCommands·functionCaptions를 쓴다.
enum class FunctionBarKind { File, ProcessView, ServiceView, RegistryView, SystemEnvironmentView, TagView };

inline QString FunctionBarKey(FunctionBarKind Kind)
{
    if (Kind == FunctionBarKind::SystemEnvironmentView) return ScopeKey(InputScope::SystemEnvironmentView);
    if (Kind == FunctionBarKind::RegistryView) return QStringLiteral("registryView");
    return Kind == FunctionBarKind::ProcessView ? QStringLiteral("processView") : Kind == FunctionBarKind::ServiceView ? QStringLiteral("serviceView") : QString{};
}

inline QStringList FunctionCommands(const QJsonObject& General) {
    const auto Defaults = hc::defaults::FunctionCommands();
    const auto Items = General["functionCommands"].toArray(); if (Items.size() != 9) return Defaults;
    QStringList Result; for (const auto I : Items) { if (!I.isString() || FindCommand(I.toString()).Name.isEmpty()) return Defaults; Result.append(CommandId(I.toString())); } return Result;
}

inline QString FunctionCaption(const QJsonObject& General, int Slot, const QString& Id, const QString& Fallback)
{
    const auto Captions = General["functionCaptions"].toArray();
    if (Slot >= 0 && Slot < Captions.size() && Captions[Slot].isString() && !Captions[Slot].toString().trimmed().isEmpty())
        return Captions[Slot].toString();
    static const auto Labels = hc::defaults::FunctionCaptions();
    return Labels.value(CommandId(Id), Fallback);
}

inline QStringList FunctionCommandsFor(const QJsonObject& General, FunctionBarKind Kind)
{
    if (Kind == FunctionBarKind::File) return FunctionCommands(General);
    const auto Defaults = Kind == FunctionBarKind::SystemEnvironmentView ? hc::defaults::EnvironmentFunctionCommands() : Kind == FunctionBarKind::RegistryView ? hc::defaults::RegistryFunctionCommands() : Kind == FunctionBarKind::ProcessView ? hc::defaults::ProcessFunctionCommands() : hc::defaults::ServiceFunctionCommands();
    const auto Items = General["functionBars"].toObject()[FunctionBarKey(Kind)].toObject()["commands"].toArray();
    if (Items.size() != 9) return Defaults;
    QStringList Result;
    for (const auto Item : Items) {
        if (!Item.isString() || FindCommand(Item.toString()).Name.isEmpty()) return Defaults;
        Result.append(CommandId(Item.toString()));
    }
    return Result;
}

inline QString FunctionCaptionFor(const QJsonObject& General, FunctionBarKind Kind, int Slot, const QString& Id, const QString& Fallback)
{
    if (Kind == FunctionBarKind::File) return FunctionCaption(General, Slot, Id, Fallback);
    const auto Captions = General["functionBars"].toObject()[FunctionBarKey(Kind)].toObject()["captions"].toArray();
    if (Slot >= 0 && Slot < Captions.size() && Captions[Slot].isString() && !Captions[Slot].toString().trimmed().isEmpty())
        return Captions[Slot].toString();
    static const auto Labels = hc::defaults::FunctionCaptions();
    return Labels.value(CommandId(Id), Fallback);
}

inline void SortCommandKeys(QList<QKeySequence>& Keys, const QString& Id)
{
    const auto Primary = FindCommand(Id).Default;
    std::sort(Keys.begin(), Keys.end(), [Primary](const auto& Left, const auto& Right) {
        // A plain function key is the representative when aliases coexist.
        const bool LeftFunction = Left[0].keyboardModifiers() == Qt::NoModifier && Left[0].key() >= Qt::Key_F1 && Left[0].key() <= Qt::Key_F35;
        const bool RightFunction = Right[0].keyboardModifiers() == Qt::NoModifier && Right[0].key() >= Qt::Key_F1 && Right[0].key() <= Qt::Key_F35;
        if (LeftFunction != RightFunction) return LeftFunction;
        if ((Left[0] == Primary) != (Right[0] == Primary)) return Left[0] == Primary;
        return Left.toString(QKeySequence::PortableText) < Right.toString(QKeySequence::PortableText);
    });
}

using TyCommandKeyIndex = QHash<QString, QList<QKeySequence>>;

inline TyCommandKeyIndex IndexCommandKeys(const TyMapShortcutToCMDStr& Values)
{
    TyCommandKeyIndex Result;
    for (auto It = Values.cbegin(); It != Values.cend(); ++It)
        Result[CommandId(It.value())].append(QKeySequence(It.key()));
    for (auto It = Result.begin(); It != Result.end(); ++It) SortCommandKeys(It.value(), It.key());
    return Result;
}

inline QList<QKeySequence> CommandKeys(const TyMapShortcutToCMDStr& Values, const QString& Id)
{
    QList<QKeySequence> Keys;
    const auto Canonical = CommandId(Id);
    for (auto It = Values.cbegin(); It != Values.cend(); ++It)
        if (CommandId(It.value()) == Canonical) Keys.append(QKeySequence(It.key()));
    SortCommandKeys(Keys, Id);
    return Keys;
}

// 한국어·영어 자판의 윗줄은 같은 물리 키를 숫자나 기호로 보고할 수 있다.
inline Qt::Key ShiftBaseKey(Qt::Key Key)
{
    switch (Key) {
    case Qt::Key_ParenRight: return Qt::Key_0;
    case Qt::Key_Exclam: return Qt::Key_1;
    case Qt::Key_At: return Qt::Key_2;
    case Qt::Key_NumberSign: return Qt::Key_3;
    case Qt::Key_Dollar: return Qt::Key_4;
    case Qt::Key_Percent: return Qt::Key_5;
    case Qt::Key_AsciiCircum: return Qt::Key_6;
    case Qt::Key_Ampersand: return Qt::Key_7;
    case Qt::Key_Asterisk: return Qt::Key_8;
    case Qt::Key_ParenLeft: return Qt::Key_9;
    case Qt::Key_AsciiTilde: return Qt::Key_QuoteLeft;
    case Qt::Key_Question: return Qt::Key_Slash;
    case Qt::Key_Less: return Qt::Key_Comma;
    case Qt::Key_Greater: return Qt::Key_Period;
    default: return Key;
    }
}

// 터미널이 셸에 보내기 전에 대조할 키다. 사용자가 해제하거나 바꾼 키도 반영한다.
inline QList<QKeySequence> WorkspaceHostKeys(const TyMapShortcutToCMDStr& Values)
{
    QList<QKeySequence> Result;
    for (auto It = Values.cbegin(); It != Values.cend(); ++It) {
        const auto Id = CommandId(It.value());
        if (Id.startsWith("hc.workspace.") || Id.startsWith("hc.panel.focus") || Id == "hc.tab.sendTo")
            Result.append(QKeySequence(It.key()));
    }
    const auto Keys = Result;
    for (const auto& Sequence : Keys) {
        const auto Key = Sequence[0];
        if (!Key.keyboardModifiers().testFlag(Qt::ShiftModifier)) continue;
        for (const auto Symbol : QStringLiteral(")!@#$%^&*(~?<>")) {
            const auto Code = Qt::Key(Symbol.unicode());
            const QKeyCombination Alternate(Key.keyboardModifiers(), Code);
            if (ShiftBaseKey(Code) == Key.key() && !Values.contains(Alternate)) Result.append(QKeySequence(Alternate));
        }
    }
    return Result;
}

inline QString ShortcutCommand(const QKeyEvent& Event, const TyMapShortcutToCMDStr& Values)
{
    auto Key = Event.keyCombination();
    if (Values.contains(Key)) return CommandId(Values.value(Key));
    if (Key.keyboardModifiers().testFlag(Qt::ShiftModifier))
        Key = QKeyCombination(Key.keyboardModifiers(), ShiftBaseKey(Key.key()));
    // Windows marks navigation keys from a numeric keypad as KeypadModifier.
    // Use the configured navigation shortcut unless the keypad has its own one.
    if (Key.keyboardModifiers().testFlag(Qt::KeypadModifier)) {
        switch (Key.key()) {
        case Qt::Key_Home: case Qt::Key_End: case Qt::Key_PageUp: case Qt::Key_PageDown:
        case Qt::Key_Left: case Qt::Key_Right: case Qt::Key_Up: case Qt::Key_Down:
            Key = QKeyCombination(Key.keyboardModifiers() & ~Qt::KeypadModifier, Key.key());
            break;
        default: break;
        }
    }
    return CommandId(Values.value(Key));
}

inline bool InvokeShortcut(const QKeyEvent& Event, const TyMapShortcutToCMDStr& Values,
    const std::function<bool(const QString&)>& Invoke)
{
    const auto Command = ShortcutCommand(Event, Values);
    return !Command.isEmpty() && Invoke(Command);
}

// 보기 입력 범위의 키만 해석한다. 찾지 못하면 빈 문자열(호출자가 전역 맵으로 넘어간다).
inline QString ScopeShortcut(const QKeyEvent& Event, const QJsonObject& Overrides, InputScope Scope)
{
    return ShortcutCommand(Event, EffectiveScopeShortcuts(Overrides, Scope));
}

// Resolve only the command input's scope; panel shortcuts may use the same key.
inline QString CommandLineShortcut(const QKeyEvent& Event, const QJsonObject& Overrides)
{
    if (Event.matches(QKeySequence::Copy) || Event.matches(QKeySequence::Cut)
        || Event.matches(QKeySequence::Paste) || Event.matches(QKeySequence::SelectAll)
        || Event.matches(QKeySequence::Undo) || Event.matches(QKeySequence::Redo)) return {};
    auto Key = Event.keyCombination();
    const auto Scoped = CommandLineShortcutOverrides(Overrides);
    const auto Values = EffectiveCommandLineShortcuts(Overrides);
    const auto OriginalName = QKeySequence(Key).toString(QKeySequence::PortableText);
    if (Event.key() == Qt::Key_Enter && !Scoped.contains(OriginalName) && !Values.contains(Key))
        Key = QKeyCombination(Event.modifiers() & ~Qt::KeypadModifier, Qt::Key_Return);
    return CommandId(Values.value(Key));
}

inline QString ShortenedPrompt(const QString& Full, int MaxCharacters)
{
    const auto Characters = Full.toUcs4();
    MaxCharacters = qMax(8, MaxCharacters);
    if (Characters.size() <= MaxCharacters) return Full;
    const auto Prefix = qMin(12, (MaxCharacters - 3) / 2);
    const auto Suffix = MaxCharacters - 3 - Prefix;
    // Count Unicode code points so an emoji/supplementary character is intact.
    return QString::fromUcs4(Characters.constData(), Prefix) + "..."
        + QString::fromUcs4(Characters.constData() + Characters.size() - Suffix, Suffix);
}

inline QString CommandLinePrompt(const QString& Path, int MaxCharacters = 36)
{
    return ShortenedPrompt(Path.endsWith(u'>') ? Path : Path + u'>', MaxCharacters);
}

// RegisterHotKey form of a key: virtual key and MOD_* flags without MOD_NOREPEAT. A punctuation key also
// carries the modifiers VkKeyScan reports for its character. virtualKey_ is 0 when Windows cannot register it.
struct NativeHotKey { UINT virtualKey_ = 0; UINT modifiers_ = 0; };
inline NativeHotKey ToNativeHotKey(QKeyCombination Key)
{
    const int Code = Key.key(); UINT Vk = 0, CharacterModifiers = 0;
    if ((Code >= Qt::Key_A && Code <= Qt::Key_Z) || (Code >= Qt::Key_0 && Code <= Qt::Key_9)) Vk = Code;
    else if (Code >= Qt::Key_F1 && Code <= Qt::Key_F24) Vk = VK_F1 + Code - Qt::Key_F1;
    else switch (Code) {
    case Qt::Key_Space: Vk = VK_SPACE; break; case Qt::Key_Tab: Vk = VK_TAB; break;
    case Qt::Key_Return: case Qt::Key_Enter: Vk = VK_RETURN; break;
    case Qt::Key_Escape: Vk = VK_ESCAPE; break; case Qt::Key_Backspace: Vk = VK_BACK; break;
    case Qt::Key_Delete: Vk = VK_DELETE; break; case Qt::Key_Insert: Vk = VK_INSERT; break;
    case Qt::Key_Home: Vk = VK_HOME; break; case Qt::Key_End: Vk = VK_END; break;
    case Qt::Key_PageUp: Vk = VK_PRIOR; break; case Qt::Key_PageDown: Vk = VK_NEXT; break;
    case Qt::Key_Left: Vk = VK_LEFT; break; case Qt::Key_Right: Vk = VK_RIGHT; break;
    case Qt::Key_Up: Vk = VK_UP; break; case Qt::Key_Down: Vk = VK_DOWN; break;
    case Qt::Key_MediaNext: Vk = VK_MEDIA_NEXT_TRACK; break; case Qt::Key_MediaPrevious: Vk = VK_MEDIA_PREV_TRACK; break;
    case Qt::Key_MediaPlay: case Qt::Key_MediaTogglePlayPause: Vk = VK_MEDIA_PLAY_PAUSE; break;
    case Qt::Key_MediaStop: Vk = VK_MEDIA_STOP; break;
    default:
        if (Code > 0 && Code < 0x10000) {
            const auto Native = VkKeyScanW(wchar_t(Code));
            if (Native != -1) {
                Vk = LOBYTE(Native);
                if (HIBYTE(Native) & 1) CharacterModifiers |= MOD_SHIFT;
                if (HIBYTE(Native) & 2) CharacterModifiers |= MOD_CONTROL;
                if (HIBYTE(Native) & 4) CharacterModifiers |= MOD_ALT;
            }
        }
        break;
    }
    const auto Mods = Key.keyboardModifiers();
    if (!Vk || Mods.testFlag(Qt::KeypadModifier)) return {};
    NativeHotKey Result{Vk, CharacterModifiers};
    if (Mods.testFlag(Qt::ControlModifier)) Result.modifiers_ |= MOD_CONTROL;
    if (Mods.testFlag(Qt::AltModifier)) Result.modifiers_ |= MOD_ALT;
    if (Mods.testFlag(Qt::ShiftModifier)) Result.modifiers_ |= MOD_SHIFT;
    if (Mods.testFlag(Qt::MetaModifier)) Result.modifiers_ |= MOD_WIN;
    return Result;
}
} // namespace hc::ui
