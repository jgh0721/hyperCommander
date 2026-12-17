#include "stdafx.h"
#include "heifModule.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
#include "commonLibs/plugins/pluginManifest.hpp"
#include "commonLibs/Qt/sha256.hpp"
#include "commonLibs/system/processInfo.hpp"
#include "pluginHost/pipeChannel.hpp"
/// 외부 라이브러리
#include <libheif/heif.h>
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QSettings>
#include <QDir>
#include <QFileInfo>
#include <QVersionNumber>

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::tag
{
    namespace {
        constexpr auto UserKey = "HKEY_CURRENT_USER\\Software\\HyperCommander\\HyperTag";
        QString owner() { return QString::fromStdWString(hc::system::CurrentUserSid()); }
        bool service()
        {
            DWORD Session = 0;
            if (!ProcessIdToSessionId(GetCurrentProcessId(), &Session) || !Session) return true;
            BYTE Sid[SECURITY_MAX_SID_SIZE]; DWORD Size = sizeof Sid; BOOL Member = FALSE;
            return !CreateWellKnownSid(WinServiceSid, nullptr, Sid, &Size)
                || !CheckTokenMembership(nullptr, Sid, &Member) || Member;
        }
    }

    bool EngineApproval::Eligible(const QString& Owner, const QString& User, bool Service)
    {
        return !Service && !Owner.isEmpty() && Owner == User && User != "S-1-5-18"
            && User != "S-1-5-19" && User != "S-1-5-20" && !User.startsWith("S-1-5-80-");
    }

    std::optional<EngineApproval> EngineApproval::Review(const QString& Path)
    {
        const auto Clean=QDir::cleanPath(QDir::fromNativeSeparators(Path));
        if (Clean.size()<7 || Clean.mid(1,2)!=":/" || Clean.indexOf(':',2)>=0 ||
            !Clean.endsWith(".dll",Qt::CaseInsensitive) ||
            GetDriveTypeW(QDir::toNativeSeparators(Clean.left(3)).toStdWString().c_str())!=DRIVE_FIXED) return {};
        const QFileInfo Main(Clean);
        const auto Files=Main.dir().entryInfoList({"*.dll"},QDir::Files|QDir::Hidden|QDir::System);
        if (Files.isEmpty() || Files.size()>64) return {};
        EngineApproval Choice{Clean,owner(),{}};
        qint64 Total=0;
        for (const auto& Entry : Files) {
            QFile File(Entry.filePath());
            hc::crypto::Sha256 Sum;
            if (Entry.isSymLink() || !File.open(QIODevice::ReadOnly) || File.size()<1 ||
                File.size()>536870912 || (Total+=File.size())>1073741824 || !Sum.AddData(&File)) return {};
            if (!Entry.fileName().compare(Main.fileName(),Qt::CaseInsensitive)) Choice.sha256_=Sum.Result().toHex();
            else Choice.dependencies_[Entry.fileName()]=Sum.Result().toHex();
        }
        if (Choice.sha256_.size()!=64) return {};
        return Choice;
    }

    QJsonObject EngineApproval::Encode() const
    {
        QJsonObject Dlls;
        for (auto It=dependencies_.cbegin();It!=dependencies_.cend();++It) Dlls.insert(It.key(),QString::fromLatin1(It.value()));
        return {{"path", path_}, {"sha256", QString::fromLatin1(sha256_)}, {"owner", owner_},{"dependencies",Dlls}};
    }

    EngineApproval EngineApproval::Decode(const QJsonObject& Value)
    {
        EngineApproval A{Value["path"].toString(), Value["owner"].toString(), Value["sha256"].toString().toLatin1()};
        const auto Dlls=Value["dependencies"].toObject();
        for (auto It=Dlls.begin();It!=Dlls.end();++It) A.dependencies_.insert(It.key(),It.value().toString().toLatin1());
        return A;
    }

    bool EngineApproval::Save(const QString& Path, const QByteArray& ReviewedHash,const Dependencies& Dlls)
    {
        return SaveChanges(EngineApproval{Path,owner(),ReviewedHash,Dlls},{});
    }

    bool EngineApproval::SaveChanges(const std::optional<EngineApproval>& Heif,const std::optional<EngineApproval>& Chromaprint)
    {
        if (!Heif && !Chromaprint) return true;
        const auto User=owner();
        if (!Eligible(User,User,service())) return false;
        // Recheck both selections before changing either approval.
        for (const auto* Item : {&Heif,&Chromaprint}) {
            if (!*Item || (*Item)->path_.isEmpty()) continue;
            const auto& Choice=**Item;
            const auto Actual=Review(Choice.path_);
            if (!Actual || Choice.owner_!=User || Actual->sha256_!=Choice.sha256_ ||
                Actual->dependencies_!=Choice.dependencies_) return false;
        }
        QSettings Settings(UserKey,QSettings::NativeFormat);
        const auto Store=[&](const QString& Key,const std::optional<EngineApproval>& Choice) {
            if (!Choice) return;
            if (Choice->path_.isEmpty()) Settings.remove(Key);
            else Settings.setValue(Key,QJsonDocument(Choice->Encode()).toJson(QJsonDocument::Compact));
        };
        Store("libheif",Heif);
        Store("Chromaprint",Chromaprint);
        Settings.sync();
        return Settings.status()==QSettings::NoError;
    }

    EngineApproval EngineApproval::Current(TagEngine Engine)
    {
        QSettings Settings(UserKey, QSettings::NativeFormat);
        const auto Key=Engine==TagEngine::Heif ? "libheif" : "Chromaprint";
        const auto Choice = Decode(QJsonDocument::fromJson(Settings.value(Key).toByteArray()).object());
        return Eligible(Choice.owner_, owner(), service()) ? Choice : EngineApproval{};
    }

    struct EngineLibrary::State {
        std::vector<hc::plugins::WinHandle> locks_;
        HMODULE module_ = nullptr;
        ~State() { if (module_) FreeLibrary(module_); }
    };
    EngineLibrary::EngineLibrary() : state_(std::make_unique<State>()) {}
    EngineLibrary::~EngineLibrary() = default;
    uintptr_t EngineLibrary::NativeModule() const { return reinterpret_cast<uintptr_t>(state_->module_); }

    struct HeifModule::Library {
        EngineLibrary engine_;
        decltype(&heif_get_version) version_ = nullptr;
        decltype(&heif_have_decoder_for_format) decoder_ = nullptr;
        decltype(&heif_context_alloc) allocate_ = nullptr;
        decltype(&heif_context_free) free_ = nullptr;
        decltype(&heif_context_read_from_memory_without_copy) read_ = nullptr;
        decltype(&heif_context_get_primary_image_handle) primary_ = nullptr;
        decltype(&heif_image_handle_release) release_ = nullptr;
        decltype(&heif_image_handle_get_width) width_ = nullptr;
        decltype(&heif_image_handle_get_height) height_ = nullptr;
    };

    HeifModule::HeifModule(bool Replacement) : library_(std::make_unique<Library>()), replacement_(Replacement) {}
    HeifModule::~HeifModule() = default;

    std::unique_ptr<HeifModule> HeifModule::Open(const QString& PinnedPath, const QByteArray& PinnedHash,
        const EngineApproval& Approved)
    {
        if (!Approved.path_.isEmpty()) {
            auto Selected = std::unique_ptr<HeifModule>(new HeifModule(true));
            if (Selected->load(Approved.path_, Approved.sha256_,&Approved)) return Selected;
        }
        auto Fixed = std::unique_ptr<HeifModule>(new HeifModule(false));
        if (!Fixed->load(PinnedPath, PinnedHash)) return {};
        return Fixed;
    }

    bool EngineLibrary::Load(const QString& Path,const QByteArray& Hash,const EngineApproval* Replacement)
    {
        if (state_->module_ || (Replacement && (!EngineApproval::Eligible(Replacement->owner_,owner(),service())
            || Path!=Replacement->path_ || Hash!=Replacement->sha256_))) return false;
        const auto Clean = QDir::cleanPath(QDir::fromNativeSeparators(Path));
        if (Hash.size() != 64 || Clean.size() < 7 || Clean.mid(1, 2) != ":/" || Clean.indexOf(':', 2) >= 0
            || !Clean.endsWith(".dll", Qt::CaseInsensitive) || GetDriveTypeW(QDir::toNativeSeparators(Clean.left(3)).toStdWString().c_str()) == DRIVE_REMOTE) return false;
        auto& Lib = *state_;
        const auto Lock = [&](const QString& Name, bool Directory) {
            const auto Native = QDir::toNativeSeparators(Name).toStdWString();
            hc::plugins::WinHandle Handle(CreateFileW(Native.c_str(), Directory ? FILE_READ_ATTRIBUTES : GENERIC_READ,
                Directory ? FILE_SHARE_READ | FILE_SHARE_WRITE : FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                FILE_FLAG_OPEN_REPARSE_POINT | (Directory ? FILE_FLAG_BACKUP_SEMANTICS : 0), nullptr));
            BY_HANDLE_FILE_INFORMATION Info{};
            if (!Handle.Valid() || !GetFileInformationByHandle(Handle.Get(), &Info)
                || (Info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
                || bool(Info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != Directory
                || (!Directory && Info.nNumberOfLinks != 1)) return false;
            Lib.locks_.push_back(std::move(Handle));
            return true;
        };
        for (auto Pos = Clean.indexOf('/', 3); Pos >= 0; Pos = Clean.indexOf('/', Pos + 1))
            if (!Lock(Clean.left(Pos), true)) return false;
        if (!Lock(Clean, false)) return false;
        QFile File(Clean);
        hc::crypto::Sha256 Sum;
        if (!File.open(QIODevice::ReadOnly) || File.size() > 536870912 || !Sum.AddData(&File)
            || Sum.Result().toHex() != Hash || !File.seek(0)) return false;
        const auto Header = File.read(1048576);
        const auto Arch = hc::plugins::InspectPe(std::as_bytes(std::span(Header.constData(), size_t(Header.size()))));
        if (!Arch.HasValue() || Arch.Value() != hc::plugins::Architecture::X64) return false;
        // Do not let a module already loaded by a different provider win by basename.
        const auto Name = QFileInfo(Clean).fileName().toStdWString();
        if (GetModuleHandleW(Name.c_str())) return false;
        DWORD Flags=LOAD_LIBRARY_SEARCH_SYSTEM32;
        if (Replacement) {
            const auto& Approved=Replacement->dependencies_;
            const auto Folder=QFileInfo(Clean).dir();
            if (Approved.size()>63) return false;
            for (auto It=Approved.cbegin();It!=Approved.cend();++It) {
                const auto& Leaf=It.key();
                if (Leaf.contains('/') || Leaf.contains('\\') || Leaf.contains(':') || !Leaf.endsWith(".dll",Qt::CaseInsensitive) ||
                    GetModuleHandleW(Leaf.toStdWString().c_str()) || !Lock(Folder.filePath(Leaf),false)) return false;
            }
            // Match the complete directory after acquiring all leases. An added,
            // removed or modified DLL invalidates this user's entire approval.
            const auto Pinned=EngineApproval::Review(Clean);
            if (!Pinned || Pinned->sha256_!=Hash || Pinned->dependencies_!=Approved) return false;
            if (!Approved.isEmpty()) Flags|=LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR;
        }
        Lib.module_ = LoadLibraryExW(QDir::toNativeSeparators(Clean).toStdWString().c_str(), nullptr, Flags);
        if (!Lib.module_) return false;
        wchar_t Loaded[32768];
        const auto Length = GetModuleFileNameW(Lib.module_, Loaded, DWORD(std::size(Loaded)));
        if (!Length || Length >= std::size(Loaded) || QDir::fromNativeSeparators(QString::fromWCharArray(Loaded, Length)).compare(Clean, Qt::CaseInsensitive)) return false;
        return true;
    }

    bool HeifModule::load(const QString& Path,const QByteArray& Hash,const EngineApproval* Approved)
    {
        auto& Lib=*library_;
        if (!Lib.engine_.Load(Path,Hash,Approved)) return false;
        const auto Bind = [&](auto& Function, const char* Symbol) {
            Function = reinterpret_cast<std::remove_reference_t<decltype(Function)>>(GetProcAddress(reinterpret_cast<HMODULE>(NativeModule()), Symbol));
            return Function != nullptr;
        };
        if (!Bind(Lib.version_, "heif_get_version") || QVersionNumber::fromString(Version()).majorVersion() != 1) return false;
        return Bind(Lib.allocate_, "heif_context_alloc") && Bind(Lib.free_, "heif_context_free")
            && Bind(Lib.read_, "heif_context_read_from_memory_without_copy")
            && Bind(Lib.primary_, "heif_context_get_primary_image_handle") && Bind(Lib.release_, "heif_image_handle_release")
            && Bind(Lib.width_, "heif_image_handle_get_width") && Bind(Lib.height_, "heif_image_handle_get_height")
            && Bind(Lib.decoder_, "heif_have_decoder_for_format");
    }

    uintptr_t HeifModule::NativeModule() const { return library_->engine_.NativeModule(); }

    QString HeifModule::Version() const { return QString::fromLatin1(library_->version_()); }

    bool HeifModule::HasDecoder() const
    {
        return library_->decoder_(heif_compression_HEVC) || library_->decoder_(heif_compression_AV1);
    }

    std::optional<HeifMetadata> HeifModule::Read(QByteArrayView Bytes) const
    {
        const auto& Lib = *library_;
        std::unique_ptr<heif_context, decltype(Lib.free_)> Context(Lib.allocate_(), Lib.free_);
        if (!Context || Lib.read_(Context.get(), Bytes.data(), size_t(Bytes.size()), nullptr).code != heif_error_Ok) return {};
        heif_image_handle* Image = nullptr;
        if (Lib.primary_(Context.get(), &Image).code != heif_error_Ok || !Image) return {};
        std::unique_ptr<heif_image_handle, decltype(Lib.release_)> Guard(Image, Lib.release_);
        return HeifMetadata{Lib.width_(Image), Lib.height_(Image)};
    }
}
