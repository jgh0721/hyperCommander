#include "tcDataHostService.hpp"
#include <QDir>
#include <QImage>
#include <QImageReader>
#include <QJsonArray>
#include <QFileInfo>
#include <QDate>
#include <QDateTime>
#include <QScopeGuard>
#include <mutex>
#include <atomic>
#include <QTime>
#include <array>
#include <cstring>
#include <cmath>

namespace hc::plugins
{
    using namespace storage;
    namespace
    {
        // ABI declarations derived from the official WFX 2.1 / WDX 2.12
        // contracts. These types are private to the process boundary.
        struct Defaults { int size_; DWORD low_, high_; char ini_[MAX_PATH]; };
        struct RemoteInfo { DWORD low_, high_; FILETIME modified_; int attributes_; };
        template<class T> T Export(HMODULE Module, const char* Name)
        { return reinterpret_cast<T>(GetProcAddress(Module, Name)); }
        Error Invalid(const char* Code) { return {ErrorCategory::InvalidRequest, Code, {"tc-data"}}; }
        Error Unsupported(const char* Code) { return {ErrorCategory::Unsupported, Code, {"tc-data"}}; }
        bool Integer(QJsonValue Value, int Minimum, int Maximum)
        { return Value.isDouble() && Value.toDouble() == Value.toInt(Minimum - 1) && Value.toInt() >= Minimum && Value.toInt() <= Maximum; }
        bool Path(QString Value, bool Remote)
        {
            if (Value.isEmpty() || Value.size() > (Remote ? 1023 : 32767) || Value.contains(QChar::Null)) return false;
            if (!Remote) return QDir::isAbsolutePath(Value);
            if (!Value.startsWith('\\') || Value.startsWith("\\\\") || Value.contains('/')) return false;
            for (const auto& Part : Value.split('\\')) if (Part == "." || Part == "..") return false;
            return true;
        }
        std::array<wchar_t, 1024> Buffer(const QString& Text)
        { std::array<wchar_t, 1024> Out{}; Text.toWCharArray(Out.data()); return Out; }
        QString Ansi(const char* Bytes, int Length)
        {
            const auto Size = MultiByteToWideChar(CP_ACP, 0, Bytes, Length, nullptr, 0);
            std::wstring Text(Size, L'\0'); MultiByteToWideChar(CP_ACP, 0, Bytes, Length, Text.data(), Size);
            return QString::fromStdWString(Text);
        }
        std::optional<QByteArray> ToAnsi(QString Text)
        {
            BOOL Substituted = FALSE; const bool Utf8 = GetACP() == CP_UTF8;
            const auto Wide = Text.toStdWString();
            const auto Size = WideCharToMultiByte(CP_ACP, Utf8 ? WC_ERR_INVALID_CHARS : WC_NO_BEST_FIT_CHARS,
                Wide.c_str(), -1, nullptr, 0, nullptr, Utf8 ? nullptr : &Substituted);
            if (!Size || Substituted) return {};
            QByteArray Bytes(Size, '\0');
            if (!WideCharToMultiByte(CP_ACP, Utf8 ? WC_ERR_INVALID_CHARS : WC_NO_BEST_FIT_CHARS,
                Wide.c_str(), -1, Bytes.data(), Size, nullptr, Utf8 ? nullptr : &Substituted) || Substituted) return {};
            if (Ansi(Bytes.constData(), Size - 1) != Text) return {};
            return Bytes;
        }
        // PluginNr is the only cookie supplied by the SDK. Keep a strong
        // reference for an in-flight callback, never a pointer to the service.
        struct Invocation
        {
            OperationContext context_;
            std::atomic_uint64_t signals_{0};
            std::mutex mutex_;
            QJsonArray events_;
            std::atomic_bool denied_{false};
        };
        std::atomic_int NextNumber{int(GetCurrentProcessId() & 0x3fffffff) + 1};
        std::mutex RegistryLock;
        std::map<int, std::map<DWORD, std::shared_ptr<Invocation>>> Registry;
        std::shared_ptr<Invocation> Active(int Number)
        {
            std::lock_guard Lock(RegistryLock);
            const auto It = Registry.find(Number);
            if (It == Registry.end()) return {};
            const auto& Calls = It->second;
            auto At = Calls.find(GetCurrentThreadId());
            if (At != Calls.end()) return At->second;
            // A plugin-created helper thread only supplies PluginNr. Never send a
            // prompt or secret to the wrong job if that cookie is ambiguous.
            return Calls.size() == 1 ? Calls.begin()->second : nullptr;
        }
        template<class C> std::optional<QString> ReadText(const C* Text, int Bound = 4097)
        {
            if (!Text) return QString{};
            int Count = 0;
            while (Count < Bound && Text[Count]) ++Count;
            if (Count == Bound) return {};
            if constexpr (sizeof(C) == 1) {
                auto Value = Ansi(Text, Count);
                auto Bytes = ToAnsi(Value);
                if (!Bytes || *Bytes != QByteArray(Text, Count + 1)) return {};
                return Value;
            } else {
                const auto Value = QString::fromWCharArray(Text, Count);
                if (!Value.isValidUtf16()) return {};
                return Value;
            }
        }
        template<class C> bool WriteText(C* Buffer, int Limit, const QString& Text)
        {
            if (!Buffer || Limit <= 0 || Text.contains(QChar::Null) || !Text.isValidUtf16()) return false;
            if constexpr (sizeof(C) == 1) {
                auto Bytes = ToAnsi(Text);
                if (!Bytes || Bytes->size() > Limit) return false;
                std::memcpy(Buffer, Bytes->constData(), Bytes->size());
                Bytes->fill(0);
            } else {
                if (Text.size() >= Limit) return false;
                Buffer[Text.toWCharArray(Buffer)] = 0;
            }
            return true;
        }
        template<class C> int __stdcall Progress(int Number, C*, C*, int Percent) try
        {
            const auto Call = Active(Number);
            if (!Call || Call->context_.Check({"wfx"})) return 1;
            const auto& Context = Call->context_;
            if (Context.progress_) Context.progress_(++Call->signals_);
            if (Context.reportProgress_ && Percent >= 0 && Percent <= 100) {
                OperationContext::Progress Value;
                Value.bytesDone_ = Percent; Value.bytesTotal_ = 100;
                Context.reportProgress_(Value);
            }
            return Context.stopToken_.stop_requested() ? 1 : 0;
        } catch (...) { return 1; }
        template<class C> void __stdcall Log(int Number, int Type, C*) try
        {
            // Arbitrary plugin strings can include credentials. Retain only
            // the event type and timestamp, including connect/disconnect.
            const auto Call = Active(Number);
            if (!Call || Type < 1 || Type > 7) return;
            std::lock_guard Lock(Call->mutex_);
            if (Call->events_.size() < 128)
                Call->events_.append(QJsonObject{{"type", Type}, {"utc", QDateTime::currentMSecsSinceEpoch()}});
        } catch (...) {}
        template<class C> BOOL __stdcall RequestInput(int Number, int Type, C* Title, C* Text, C* Output, int Limit) try
        {
            const auto Call = Active(Number);
            if (!Call || Type < 0 || Type > 10) return FALSE;
            const auto& Context = Call->context_;
            if (!Context.interactionPrompt_ || Context.workload_.IsAutomatic()) { Call->denied_ = true; return FALSE; }
            const bool Edit = Type < 8;
            if (Edit && (!Output || Limit < 1)) return FALSE;
            const auto Caption = ReadText(Title), Message = ReadText(Text);
            const auto Initial = Edit ? ReadText(Output, std::min(Limit, 4097)) : std::optional<QString>{QString{}};
            if (!Caption || !Message || !Initial) return FALSE;
            ProviderInteractionRequest Query{ProviderInteractionKind::WfxRequest};
            Query.type_ = Type; Query.capacity_ = Edit ? std::min(4096, Limit - 1) : 0;
            Query.title_ = Caption->toStdString(); Query.text_ = Message->toStdString();
            Query.initial_ = Initial->toStdString();
            auto Reply = Context.interactionPrompt_(Query, Context);
            if (!Reply.HasValue() || !Reply.Value().accepted_) return FALSE;
            return !Edit || WriteText(Output, Limit, QString::fromStdString(Reply.Value().value_.Value()));
        } catch (...) { return FALSE; }
        template<class C> int __stdcall Crypt(int Number, int Key, int Mode, C* Name, C* Value, int Limit) try
        {
            const auto Call = Active(Number);
            if (!Call || Key != Number || Mode < 1 || Mode > 6) return 6;
            const auto& Context = Call->context_;
            const auto Connection = ReadText(Name);
            if (!Connection || Connection->isEmpty() || !Context.interactionPrompt_) return 3;
            ProviderInteractionRequest Query{ProviderInteractionKind::WfxCrypt};
            Query.type_ = Mode; Query.subject_ = Connection->toStdString();
            const bool Load = Mode == 2 || Mode == 3;
            if (Load) {
                if (!Value || Limit <= 0) return 6;
                Query.capacity_ = std::min(4096, Limit - 1);
            } else if (Mode != 6) {
                auto Input = ReadText(Value);
                if (!Input || !Value) return 6;
                Query.initial_ = Input->toStdString();
            }
            auto Reply = Context.interactionPrompt_(Query, Context);
            if (!Reply.HasValue()) return 6;
            const auto& Answer = Reply.Value().value_.Value();
            if (!Reply.Value().accepted_) return Answer == "2" ? 2 : Answer == "6" ? 6 : Answer == "3" || Load ? 3 : 4;
            if (!Load) return Answer == "2" ? 2 : Answer == "3" ? 3 : Answer == "4" ? 4 : Answer == "6" ? 6 : 0;
            return WriteText(Value, Limit, QString::fromStdString(Answer)) ? 0 : 6;
        } catch (...) { return 6; }
        Result<QJsonObject> FileResult(int Code)
        {
            static constexpr const char* Codes[]{"ok", "exists", "not-found", "read-error", "write-error", "cancelled", "unsupported", "resume-allowed"};
            if (!Code) return QJsonObject{};
            if (Code < 1 || Code > 7) return HostError("host-wfx-invalid-result");
            const auto Category = Code == 2 ? ErrorCategory::NotFound : Code == 5 ? ErrorCategory::Cancelled
                : Code == 6 ? ErrorCategory::Unsupported : ErrorCategory::Unavailable;
            return Error{Category, std::string("host-wfx-") + Codes[Code], {"wfx"}};
        }
        bool Convert(const WIN32_FIND_DATAA& From, WIN32_FIND_DATAW& To)
        {
            static_assert(offsetof(WIN32_FIND_DATAA, cFileName) == offsetof(WIN32_FIND_DATAW, cFileName));
            std::memcpy(&To, &From, offsetof(WIN32_FIND_DATAA, cFileName));
            const auto Name = ReadText(From.cFileName, MAX_PATH);
            return Name && WriteText(To.cFileName, MAX_PATH, *Name);
        }
        template<class... Args> Result<int> InvokePath(HMODULE Module, const char* Missing, const char* Wide, wchar_t* Path, Args... Extra)
        {
            if (auto Fn = Export<int(__stdcall*)(wchar_t*, Args...)>(Module, Wide)) return Fn(Path, Extra...);
            auto Fn = Export<int(__stdcall*)(char*, Args...)>(Module, QByteArray(Wide).chopped(1).constData());
            if (!Fn) return Unsupported(Missing);
            char Narrow[MAX_PATH]{};
            if (!WriteText(Narrow, MAX_PATH, QString::fromWCharArray(Path))) return Invalid("host-wfx-ansi-path");
            return Fn(Narrow, Extra...);
        }
        template<class... Args> Result<QJsonObject> Transfer(HMODULE Module, const char* Wide, wchar_t* From, wchar_t* To, Args... Extra)
        {
            if (auto Fn = Export<int(__stdcall*)(wchar_t*, wchar_t*, Args...)>(Module, Wide))
                return FileResult(Fn(From, To, Extra...));
            auto Fn = Export<int(__stdcall*)(char*, char*, Args...)>(Module, QByteArray(Wide).chopped(1).constData());
            if (!Fn) return Unsupported("host-wfx-unsupported");
            char A[MAX_PATH]{}, B[MAX_PATH]{};
            if (!WriteText(A, MAX_PATH, QString::fromWCharArray(From)) || !WriteText(B, MAX_PATH, QString::fromWCharArray(To)))
                return Invalid("host-wfx-ansi-path");
            return FileResult(Fn(A, B, Extra...));
        }
#include "tcWfxOptions.inl"
        std::uint64_t Ticks(FILETIME Value) { return (std::uint64_t(Value.dwHighDateTime) << 32) | Value.dwLowDateTime; }
        QJsonObject Entry(const WIN32_FIND_DATAW& Data)
        {
            const auto End = std::find(std::begin(Data.cFileName), std::end(Data.cFileName), L'\0');
            const auto Name = QString::fromWCharArray(Data.cFileName, End - std::begin(Data.cFileName));
            QJsonObject Item{{"name", Name}, {"attributes", qint64(Data.dwFileAttributes & 0x7fffffff)},
                {"size", QString::number((quint64(Data.nFileSizeHigh) << 32) | Data.nFileSizeLow)},
                {"created", QString::number(Ticks(Data.ftCreationTime))}, {"modified", QString::number(Ticks(Data.ftLastWriteTime))}};
            if (Data.dwFileAttributes & 0x80000000) Item["unixMode"] = qint64(Data.dwReserved0);
            return Item;
        }
    }
    TcDataHostService::TcDataHostService(HMODULE Module, PluginManifest Manifest) : module_(Module), manifest_(std::move(Manifest)) {}
    TcDataHostService::~TcDataHostService()
    {
        if (const auto Close = Export<int(__stdcall*)(HANDLE)>(module_, "FsFindClose"))
            for (const auto& [Id, Cursor] : cursors_) {
                Close(Cursor.handle_);
                Status(module_, Cursor.directory_, 1, 1);
            }
        const auto Name = manifest_.format_ == PluginFormat::Wdx ? "ContentPluginUnloading" : "FsContentPluginUnloading";
        if (const auto Unload = Export<void(__stdcall*)()>(module_, Name)) Unload();
    }
    Result<Unit> TcDataHostService::Initialize(const QString& Ini)
    {
        const bool Wfx = manifest_.format_ == PluginFormat::Wfx;
        if (const auto Set = Export<void(__stdcall*)(Defaults*)>(module_, Wfx ? "FsSetDefaultParams" : "ContentSetDefaultParams"))
        {
            auto Encoded = ToAnsi(QDir::toNativeSeparators(Ini));
            if (!Path(Ini, false) || !Encoded || Encoded->size() > MAX_PATH) return Unsupported("host-data-ini-encoding");
            if (!QDir().mkpath(QFileInfo(Ini).absolutePath())) return HostError("host-data-ini-directory");
            Defaults Parameters{}; Parameters.size_ = sizeof(Parameters); Parameters.high_ = 2; Parameters.low_ = Wfx ? 10 : 12;
            std::memcpy(Parameters.ini_, Encoded->constData(), Encoded->size()); Set(&Parameters);
        }
        if (Wfx)
        {
            number_ = NextNumber++;
            if (GetProcAddress(module_, "FsGetPreviewBitmapW") || GetProcAddress(module_, "FsGetPreviewBitmap")) {
                scratch_ = std::make_unique<QTemporaryDir>();
                if (!scratch_->isValid()) return HostError("host-wfx-scratch");
                // This process owns one plugin. Limit SDK temporary preview cleanup to this directory.
                const auto Scratch = QDir::toNativeSeparators(scratch_->path()).toStdWString();
                SetEnvironmentVariableW(L"TEMP", Scratch.c_str());
                SetEnvironmentVariableW(L"TMP", Scratch.c_str());
            }
            const auto InitA = Export<int(__stdcall*)(int, decltype(&Progress<char>), decltype(&Log<char>), decltype(&RequestInput<char>))>(module_, "FsInit");
            const auto InitW = Export<int(__stdcall*)(int, decltype(&Progress<wchar_t>), decltype(&Log<wchar_t>), decltype(&RequestInput<wchar_t>))>(module_, "FsInitW");
            if (!InitA && !InitW) return Unsupported("host-wfx-init");
            // A third-party thread may still be returning through its DLL when
            // the host closes. This process owns one module for its lifetime.
            HMODULE Pinned{};
            if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                    reinterpret_cast<LPCWSTR>(module_), &Pinned)) return HostError("host-wfx-pin");
            if (InitA) InitA(number_, Progress<char>, Log<char>, RequestInput<char>);
            if (InitW) InitW(number_, Progress<wchar_t>, Log<wchar_t>, RequestInput<wchar_t>);
            if (auto Set = Export<void(__stdcall*)(decltype(&Crypt<wchar_t>), int, int)>(module_, "FsSetCryptCallbackW"))
                Set(Crypt<wchar_t>, number_, 0);
            else if (auto Set = Export<void(__stdcall*)(decltype(&Crypt<char>), int, int)>(module_, "FsSetCryptCallback"))
                Set(Crypt<char>, number_, 0);
            if (auto Flags = Export<int(__stdcall*)()>(module_, "FsGetBackgroundFlags")) {
                const int Value = Flags();
                backgroundFlags_ = Value & 7;
            }
        }
        auto Probed = Probe(); if (!Probed.HasValue()) return Probed.Failure(); return Unit{};
    }
    Result<QJsonObject> TcDataHostService::Probe()
    {
        const bool Wfx = manifest_.format_ == PluginFormat::Wfx;
        // Resolve each export independently for mixed ANSI and Unicode plugins.
        for (auto Name : Wfx ? std::vector<const char*>{"FsFindClose"}
                            : std::vector<const char*>{"ContentGetSupportedField"})
            if (!GetProcAddress(module_, Name)) return Unsupported("host-data-required-exports");
        if (Wfx && ((!GetProcAddress(module_, "FsFindFirstW") && !GetProcAddress(module_, "FsFindFirst"))
            || (!GetProcAddress(module_, "FsFindNextW") && !GetProcAddress(module_, "FsFindNext"))))
            return Unsupported("host-data-required-exports");
        if (!Wfx && !GetProcAddress(module_, "ContentGetValueW") && !GetProcAddress(module_, "ContentGetValue"))
            return Unsupported("host-wdx-value-export");
        QJsonArray Exports;
        for (auto Name : {"FsInit", "FsInitW", "FsSetDefaultParams", "FsSetCryptCallback", "FsSetCryptCallbackW",
            "FsFindFirst", "FsFindFirstW", "FsFindNext", "FsFindNextW", "FsFindClose", "FsExecuteFile", "FsExecuteFileW",
            "FsDisconnect", "FsDisconnectW", "FsStatusInfo", "FsStatusInfoW", "FsGetDefRootName", "FsGetBackgroundFlags",
            "FsLinksToLocalFiles", "FsGetLocalName", "FsGetLocalNameW", "FsExtractCustomIcon", "FsExtractCustomIconW",
            "FsGetPreviewBitmap", "FsGetPreviewBitmapW", "FsContentGetSupportedField", "FsContentGetValue", "FsContentGetValueW",
            "FsContentStopGetValue", "FsContentStopGetValueW", "FsContentGetDefaultSortOrder", "FsContentPluginUnloading",
            "FsContentGetSupportedFieldFlags", "FsContentSetValue", "FsContentSetValueW", "FsContentGetDefaultView",
            "FsContentGetDefaultViewW", "FsGetFileW", "FsPutFileW", "FsMkDirW", "FsDeleteFileW", "FsRemoveDirW", "FsRenMovFileW", "FsSetAttrW", "FsSetTimeW",
            "FsGetFile", "FsPutFile", "FsMkDir", "FsDeleteFile", "FsRemoveDir", "FsRenMovFile", "FsSetAttr", "FsSetTime",
            "ContentGetValueW", "ContentGetValue", "ContentStopGetValueW", "ContentGetDefaultSortOrder", "ContentGetDetectString"})
            if (Wfx == (Name[0] == 'F') && GetProcAddress(module_, Name)) Exports.append(Name);
        if (Wfx) return QJsonObject{{"format", "wfx"}, {"exports", Exports}, {"backgroundFlags", backgroundFlags_},
            {"serverCopy", Exports.contains("FsRenMovFileW") || Exports.contains("FsRenMovFile")},
            {"unicode", bool(GetProcAddress(module_, "FsFindFirstW"))}};
        return QJsonObject{{"format", Wfx ? "wfx" : "wdx"}, {"exports", Exports}, {"unicode", bool(GetProcAddress(module_, Wfx ? "FsFindFirstW" : "ContentGetValueW"))}};
    }
    Result<QJsonObject> TcDataHostService::enumerate(const QJsonObject& Request)
    {
        const auto Action = Request["action"].toString();
        if (Action == "open")
        {
            if (Request.size() != 2 || !Path(Request["path"].toString(), true)) return Invalid("host-wfx-path");
            if (cursors_.size() >= 64 || nextCursor_ == INT_MAX) return Error{ErrorCategory::BudgetExceeded, "host-wfx-cursors", {"wfx"}};
            auto Name = Buffer(Request["path"].toString()); Cursor Value{};
            Value.directory_ = Request["path"].toString();
            Status(module_, Value.directory_, 0, 1);
            auto End = qScopeGuard([&] { Status(module_, Value.directory_, 1, 1); });
            SetLastError(ERROR_SUCCESS);
            if (auto First = Export<HANDLE(__stdcall*)(wchar_t*, WIN32_FIND_DATAW*)>(module_, "FsFindFirstW"))
                Value.handle_ = First(Name.data(), &Value.next_);
            else {
                char Narrow[MAX_PATH]{}; WIN32_FIND_DATAA Data{};
                if (!WriteText(Narrow, MAX_PATH, Request["path"].toString())) return Invalid("host-wfx-ansi-path");
                auto FirstA = Export<HANDLE(__stdcall*)(char*, WIN32_FIND_DATAA*)>(module_, "FsFindFirst");
                SetLastError(ERROR_SUCCESS);
                Value.handle_ = FirstA(Narrow, &Data);
                if (Value.handle_ && Value.handle_ != INVALID_HANDLE_VALUE && !Convert(Data, Value.next_)) {
                    Export<int(__stdcall*)(HANDLE)>(module_, "FsFindClose")(Value.handle_);
                    return Invalid("host-wfx-ansi-name");
                }
            }
            if (Value.handle_ == INVALID_HANDLE_VALUE || !Value.handle_)
            {
                const auto Code = GetLastError();
                if (Code != ERROR_SUCCESS && Code != ERROR_NO_MORE_FILES && Code != ERROR_FILE_NOT_FOUND) return HostError("host-wfx-find-first", Code);
                return QJsonObject{{"cursor", 0}, {"end", true}};
            }
            const int Id = nextCursor_++; cursors_.emplace(Id, Value); End.dismiss(); return QJsonObject{{"cursor", Id}, {"end", false}};
        }
        if (!Integer(Request["cursor"], 1, INT_MAX)) return Invalid("host-wfx-cursor");
        const auto At = cursors_.find(Request["cursor"].toInt()); if (At == cursors_.end()) return Invalid("host-wfx-cursor");
        auto& Cursor = At->second;
        if (Action == "close" && Request.size() == 2)
        { Export<int(__stdcall*)(HANDLE)>(module_, "FsFindClose")(Cursor.handle_); Status(module_, Cursor.directory_, 1, 1); cursors_.erase(At); return QJsonObject{}; }
        if (Action != "next" || Request.size() != 3 || !Integer(Request["count"], 1, 256)) return Invalid("host-wfx-page");
        QJsonArray Entries; int Examined = 0;
        while (!Cursor.end_ && Entries.size() < Request["count"].toInt() && ++Examined <= 1024)
        {
            auto Item = Entry(Cursor.next_); const auto Name = Item["name"].toString();
            if (Name.size() >= MAX_PATH || !Name.isValidUtf16() || Name.isEmpty() || Name.contains('\\') || Name.contains('/')) return Invalid("host-wfx-entry-name");
            if (Name != "." && Name != "..") Entries.append(Item);
            SetLastError(ERROR_SUCCESS);
            BOOL More;
            if (auto Next = Export<BOOL(__stdcall*)(HANDLE, WIN32_FIND_DATAW*)>(module_, "FsFindNextW"))
                More = Next(Cursor.handle_, &Cursor.next_);
            else {
                WIN32_FIND_DATAA Data{};
                More = Export<BOOL(__stdcall*)(HANDLE, WIN32_FIND_DATAA*)>(module_, "FsFindNext")(Cursor.handle_, &Data);
                if (More && !Convert(Data, Cursor.next_)) return Invalid("host-wfx-ansi-name");
            }
            if (!More)
            {
                const auto Code = GetLastError(); Cursor.end_ = true;
                if (Code != ERROR_SUCCESS && Code != ERROR_NO_MORE_FILES) return HostError("host-wfx-find-next", Code);
            }
        }
        return QJsonObject{{"entries", Entries}, {"end", Cursor.end_}};
    }
    Result<QJsonObject> TcDataHostService::metadata(const QJsonObject& Request)
    {
        const bool Wfx = manifest_.format_ == PluginFormat::Wfx;
        if (Wfx && Request["action"] == "events" && Request.size() == 1) {
            std::lock_guard Guard(historyLock_);
            return QJsonObject{{"events", history_}};
        }
        if (Wfx && Request["action"] != "fields" && Request["action"] != "value")
            return Query(module_, Request, scratch_ ? scratch_->path() : QString{});
        if (Request["action"] == "fields" && Request.size() == 1)
        {
            QJsonArray Fields;
            const auto Field = Export<int(__stdcall*)(int, char*, char*, int)>(module_, Wfx ? "FsContentGetSupportedField" : "ContentGetSupportedField");
            if (!Field) return Unsupported("host-wfx-fields");
            const auto Flags = Wfx ? Export<int(__stdcall*)(int)>(module_, "FsContentGetSupportedFieldFlags") : nullptr;
            const int AllFlags = Flags ? Flags(-1) & 15 : 0;
            const auto Sort = Export<int(__stdcall*)(int)>(module_, Wfx ? "FsContentGetDefaultSortOrder" : "ContentGetDefaultSortOrder");
            for (int Index = 0; Index <= 256; ++Index)
            {
                std::array<char, 1024> Name{}, Units{};
                const auto Type = Field(Index, Name.data(), Units.data(), int(Name.size()));
                if (Type == 0) {
                    QJsonObject Reply{{"fields", Fields}};
                    if (Wfx) Reply["flags"] = AllFlags;
                    return Reply;
                }
                if (Index == 256) return Error{ErrorCategory::BudgetExceeded, "host-wdx-field-budget", {"wdx"}};
                if (!memchr(Name.data(), 0, Name.size()) || !memchr(Units.data(), 0, Units.size())) return Invalid("host-wdx-field-termination");
                // Comparison pseudo-fields do not describe a column value.
                if ((!Wfx && Type == 100) || (Wfx && Type > 11)) continue;
                if (Type < 1 || Type > (Wfx ? 11 : 12)) return Unsupported("host-wdx-field-type");
                const auto FieldName = ReadText(Name.data(), int(Name.size())), Unit = ReadText(Units.data(), int(Units.size()));
                const int Order = Sort ? Sort(Index) : 1, Bits = Flags ? Flags(Index) & 15 : 0;
                if (!FieldName || !Unit || (Wfx && FieldName->isEmpty())) return Invalid("host-data-field");
                QJsonObject Item{{"index", Index}, {"name", *FieldName}, {"units", *Unit}, {"type", Type}, {"descending", Wfx ? Order == -1 : Order < 0}};
                if (Wfx) Item["flags"] = Bits;
                Fields.append(Item);
            }
        }
        if (Request.size() != 5 || Request["action"] != "value" || !Path(Request["path"].toString(), Wfx)
            || !Integer(Request["field"], 0, 255) || !Integer(Request["unit"], 0, INT_MAX) || !Request["defer"].isBool()) return Invalid("host-wdx-request");
        alignas(16) std::array<std::byte, 65536> Bytes{};
        auto Name = QDir::toNativeSeparators(Request["path"].toString()).toStdWString();
        const auto Wide = Export<int(__stdcall*)(wchar_t*, int, int, void*, int, int)>(module_, Wfx ? "FsContentGetValueW" : "ContentGetValueW");
        int Type;
        if (Wide) Type = Wide(Name.data(), Request["field"].toInt(), Request["unit"].toInt(), Bytes.data(), int(Bytes.size()), Request["defer"].toBool() ? 1 : 0);
        else
        {
            auto Narrow = ToAnsi(QString::fromWCharArray(Name.data())); if (!Narrow) return Unsupported("host-wdx-path-encoding");
            auto Get = Export<int(__stdcall*)(char*, int, int, void*, int, int)>(module_, Wfx ? "FsContentGetValue" : "ContentGetValue");
            if (!Get) return Unsupported("host-data-value");
            if (Wfx && Narrow->size() > MAX_PATH) return Invalid("host-wfx-ansi-path");
            Type = Get(Narrow->data(), Request["field"].toInt(), Request["unit"].toInt(), Bytes.data(), int(Bytes.size()), Request["defer"].toBool() ? 1 : 0);
        }
        const auto DisplayText = [&](int Offset) -> std::optional<QString> {
            if (Wide) {
                const auto* Begin = reinterpret_cast<const wchar_t*>(Bytes.data() + Offset);
                return ReadText(Begin, int((Bytes.size() - Offset) / 2));
            }
            const auto* Begin = reinterpret_cast<const char*>(Bytes.data() + Offset);
            return ReadText(Begin, int(Bytes.size()) - Offset);
        };
        if (Wfx && (Type < -4 || Type > 11 || (Type == 11 && !Wide))) return Invalid("host-wfx-value-type");
        if (Type == -3) return QJsonObject{{"type", Type}};
        if (Type == -4 || Type == 0) {
            const auto Text = DisplayText(0); if (!Text) return Invalid("host-wdx-display-termination");
            return QJsonObject{{"type", Type}, {"display", *Text}};
        }
        if (Type < 0) return Error{Type == -2 ? ErrorCategory::Unavailable : ErrorCategory::Unsupported, "host-wdx-value-" + std::to_string(Type), {"wdx"}};
        QJsonValue Value;
        if (Type == 1 || Type == 6) { int Number; std::memcpy(&Number, Bytes.data(), 4); Value = Type == 6 ? QJsonValue(Number != 0) : QJsonValue(QString::number(Number)); }
        else if (Type == 2 || Type == 10) { qint64 Number; std::memcpy(&Number, Bytes.data(), 8); Value = QString::number(Number); }
        else if (Type == 3) { double Number; std::memcpy(&Number, Bytes.data(), 8); if (!std::isfinite(Number)) return Invalid("host-wdx-nonfinite"); Value = Number; }
        else if (Type == 4 || Type == 5)
        {
            WORD Parts[3]; std::memcpy(Parts, Bytes.data(), 6);
            const auto Text = Type == 4 ? QDate(Parts[0], Parts[1], Parts[2]).toString(Qt::ISODate) : QTime(Parts[0], Parts[1], Parts[2]).toString(Qt::ISODate);
            if (Text.isEmpty()) return Invalid("host-wdx-calendar"); Value = Text;
        }
        else if (Type == 11 || Type == 12)
        {
            const auto* Begin = reinterpret_cast<const wchar_t*>(Bytes.data()); const auto* End = std::find(Begin, Begin + Bytes.size() / 2, L'\0');
            if (End == Begin + Bytes.size() / 2) return Invalid("host-wdx-value-termination"); Value = QString::fromWCharArray(Begin, End - Begin);
        }
        else if (Type >= 7 && Type <= 9)
        {
            const auto* Begin = reinterpret_cast<const char*>(Bytes.data()); const auto* End = static_cast<const char*>(memchr(Begin, 0, Bytes.size()));
            if (!End) return Invalid("host-wdx-value-termination"); auto Text = ReadText(Begin, int(Bytes.size())); if (!Text) return Invalid("host-data-value-encoding"); Value = *Text;
        }
        else return Unsupported("host-wdx-value-type");
        if (Value.isString() && !Value.toString().isValidUtf16()) return Invalid("host-data-value-encoding");
        QJsonObject Reply{{"type", Type}, {"value", Value}};
        if (Type == 3) { const auto Text = DisplayText(8); if (!Text) return Invalid("host-wdx-display-termination"); Reply["display"] = *Text; }
        return Reply;
    }
    Result<QJsonObject> TcDataHostService::Handle(WireKind Kind, const QJsonObject& Request, OperationContext Context, bool Background)
    {
        if (manifest_.format_ != PluginFormat::Wfx) return dispatch(Kind, Request);
        auto Call = std::make_shared<Invocation>();
        Call->context_ = std::move(Context);
        { std::lock_guard Lock(RegistryLock); Registry[number_].emplace(GetCurrentThreadId(), Call); }
        auto Release = qScopeGuard([&] {
            std::lock_guard Lock(RegistryLock);
            auto& Calls = Registry.at(number_);
            Calls.erase(GetCurrentThreadId());
            if (Calls.empty()) Registry.erase(number_);
        });
        // 값을 계산하는 함수는 이 스레드에 머문다. 취소되면 규격대로 다른 스레드에서 멈추라고 알린다.
        std::optional<std::stop_callback<std::function<void()>>> Halt;
        if (Kind == WireKind::MetadataQuery && Request["action"] == "value")
            Halt.emplace(Call->context_.stopToken_, [this, Stop = QJsonObject{{"action", "stop"}, {"path", Request["path"]}}] {
                try { (void)Query(module_, Stop, {}); } catch (...) {}
            });
        auto Result = dispatch(Kind, Request, Background);
        Halt.reset();
        std::lock_guard Lock(Call->mutex_);
        if (!Call->events_.isEmpty()) {
            std::lock_guard Guard(historyLock_);
            for (const auto& Event : std::as_const(Call->events_)) {
                if (history_.size() == 128) history_.removeFirst();
                history_.append(Event);
            }
            if (Result.HasValue()) Result.Value()["events"] = Call->events_;
        }
        if (Call->denied_) return Error{ErrorCategory::AccessDenied, "wfx-interaction-required", {"wfx"}};
        return Result;
    }
    Result<QJsonObject> TcDataHostService::dispatch(WireKind Kind, const QJsonObject& Request, bool Background)
    {
        if (!manifest_.permissions_.contains(Permission::ReadContent)) return Error{ErrorCategory::AccessDenied, "host-data-read-denied", {"tc-data"}};
        if (manifest_.format_ == PluginFormat::Wdx && Kind == WireKind::MetadataQuery) return metadata(Request);
        if (manifest_.format_ != PluginFormat::Wfx) return Invalid("host-data-format");
        if (Kind == WireKind::StorageEnumerate) return enumerate(Request);
        if (Kind == WireKind::MetadataQuery) return metadata(Request);
        const auto Action = Request["action"].toString();
        const bool Mutation = Kind == WireKind::StorageMutate;
        const bool Direct = Mutation && Action == "execute" && (Request["verb"] == "open" || Request["verb"] == "properties");
        if (Direct && !manifest_.permissions_.contains(Permission::UserInterface))
            return Error{ErrorCategory::AccessDenied, "host-wfx-ui-denied", {"wfx"}};
        if (Mutation && !Direct && (!manifest_.extensions_.contains(Extension::StorageWrite) ||
            !manifest_.permissions_.contains(Permission::WriteContent)))
            return Error{ErrorCategory::AccessDenied, "host-wfx-write-denied", {"wfx"}};
        if (Mutation && Action == "flush") return SetField(module_, Request);
        const auto Remote = Request["path"].toString(); if (!Path(Remote, true)) return Invalid("host-wfx-path");
        auto Name = Buffer(Remote);
        const int Op = Kind == WireKind::StorageGet ? (Background ? 19 : 2) : Action == "put" ? (Background ? 20 : 4) :
            Action == "rename" || Action == "copy" ? 6 : Action == "delete" || Action == "rmdir" ? 8 :
            Action == "attributes" || Action == "modified" ? 9 :
            Action == "mkdir" ? 10 : Action == "execute" ? 11 : 0;
        const auto Dir = Remote.left(std::max<qsizetype>(1, Remote.lastIndexOf('\\')));
        Status(module_, Dir, 0, Op);
        auto End = qScopeGuard([&] { Status(module_, Dir, 1, Op); });
        if (Mutation && Action == "set") return SetField(module_, Request);
        if (Mutation && Action == "execute" && Request.size() == 3) return Execute(module_, Remote, Request["verb"].toString());
        const bool HasFlags = Request.contains("flags");
        if (HasFlags && (!Integer(Request["flags"], 0, 7) || (Request["flags"].toInt() & 3) == 3))
            return Invalid("host-wfx-flags");
        if (Request["local"].toString().size() > 1023) return Invalid("host-wfx-local-path");
        if (Kind == WireKind::StorageGet && Request.size() == 3 + HasFlags && Path(Request["local"].toString(), false) && Request["info"].isObject())
        {
            const int Flags = Request["flags"].toInt(1);
            if ((Flags & 4) && (!manifest_.extensions_.contains(Extension::StorageWrite) || !manifest_.permissions_.contains(Permission::WriteContent)))
                return Error{ErrorCategory::AccessDenied, "host-wfx-write-denied", {"wfx"}};
            auto Local = Buffer(QDir::toNativeSeparators(Request["local"].toString())); RemoteInfo Info{};
            const auto Data = Request["info"].toObject(); bool Parsed = false; auto Size = Data["size"].toString().toULongLong(&Parsed);
            if (!Parsed) return Invalid("host-wfx-remote-info"); Info.low_ = DWORD(Size); Info.high_ = DWORD(Size >> 32);
            const auto Time = Data["modified"].toString().toULongLong(&Parsed); if (!Parsed) return Invalid("host-wfx-remote-info");
            Info.modified_ = {DWORD(Time), DWORD(Time >> 32)}; Info.attributes_ = Data["attributes"].toInt();
            return Transfer(module_, "FsGetFileW", Name.data(), Local.data(), Flags, &Info);
        }
        if (Kind != WireKind::StorageMutate) return Invalid("host-data-command");

        if (Action == "attributes" && Request.size() == 3 && Integer(Request["value"], 0, 65535))
        {
            auto Code = InvokePath(module_, "host-wfx-attributes", "FsSetAttrW", Name.data(), Request["value"].toInt());
            if (!Code.HasValue()) return Code.Failure();
            if (!Code.Value()) return HostError("host-wfx-attributes-failed");
            return QJsonObject{};
        }
        if (Action == "modified" && Request.size() == 3 && Request["value"].isString())
        {
            bool Parsed; const auto Ticks = Request["value"].toString().toULongLong(&Parsed); if (!Parsed) return Invalid("host-wfx-time");
            FILETIME Time{DWORD(Ticks), DWORD(Ticks >> 32)};
            auto Code = InvokePath(module_, "host-wfx-time", "FsSetTimeW", Name.data(), (FILETIME*)nullptr, (FILETIME*)nullptr, &Time);
            if (!Code.HasValue()) return Code.Failure();
            if (!Code.Value()) return HostError("host-wfx-time-failed");
            return QJsonObject{};
        }
        if (Action == "put" && Request.size() == 4 + HasFlags && Path(Request["local"].toString(), false) && Request["replace"].isBool())
        {
            auto Local = Buffer(QDir::toNativeSeparators(Request["local"].toString()));
            const int Flags = Request["flags"].toInt(Request["replace"].toBool() ? 1 : 0);
            return Transfer(module_, "FsPutFileW", Local.data(), Name.data(), Flags);
        }
        const char* Function = Action == "mkdir" ? "FsMkDirW" : Action == "delete" ? "FsDeleteFileW" : Action == "rmdir" ? "FsRemoveDirW" : nullptr;
        if (Function && Request.size() == 2)
        {
            auto Code = InvokePath(module_, "host-wfx-mutation", Function, Name.data());
            if (!Code.HasValue()) return Code.Failure();
            if (!Code.Value()) return HostError("host-wfx-mutation-failed");
            return QJsonObject{};
        }
        const bool Copy = Action == "copy" && Request.size() == 4 + Request.contains("info") && Request["replace"].isBool();
        if ((Copy || (Action == "rename" && Request.size() == 3)) && Path(Request["to"].toString(), true))
        {
            auto To = Buffer(Request["to"].toString()); RemoteInfo Info{};
            if (Copy && Request.contains("info")) {
                const auto Data = Request["info"].toObject();
                bool Ok = false;
                const auto Size = Data["size"].toString().toULongLong(&Ok);
                if (!Ok || !Integer(Data["attributes"], 0, INT_MAX)) return Invalid("host-wfx-copy-info");
                const auto Time = Data["modified"].toString().toULongLong(&Ok);
                if (!Ok) return Invalid("host-wfx-copy-time");
                Info = {DWORD(Size), DWORD(Size >> 32), {DWORD(Time), DWORD(Time >> 32)}, Data["attributes"].toInt()};
            }
            return Transfer(module_, "FsRenMovFileW", Name.data(), To.data(), BOOL(!Copy), BOOL(Copy && Request["replace"].toBool()), &Info);
        }
        return Invalid("host-wfx-mutation-request");
    }
}
