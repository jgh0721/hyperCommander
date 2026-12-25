#pragma once
#include "UniqueLibs/productDefaults.hpp"
#include "UniqueLibs/nativeFilePath.hpp"
#include "UniqueLibs/nativeStorageRevision.hpp"
#include "errorPresentation.hpp"
#include <QtCore>
#include "commonLibs/operations/fileOperation.hpp"
#include "commonLibs/storage/writableStorage.hpp"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <memory>
#include <vector>
#include <functional>

namespace hc::filetools {
inline QString NativePath(const QString& Path) {
    return storage::native::FilePath(Path);
}
inline QString NameError(const QString& Name) {
    if (Name.isEmpty() || Name.size() > 255 || Name == "." || Name == ".." || Name.endsWith('.') || Name.endsWith(' ')) return QObject::tr("이름이 비었거나 끝 문자·길이가 올바르지 않습니다.");
    for (const auto C : Name) if (C.unicode() < 32 || QStringLiteral("<>:\"/\\|?*").contains(C)) return QObject::tr("파일명에 사용할 수 없는 문자가 있습니다.");
    // Reserved device names have 3 or 4 letters; the pattern is compiled once (a batch rename checks every row).
    static const QRegularExpression Reserved("^(CON|PRN|AUX|NUL|COM[1-9¹²³]|LPT[1-9¹²³])$");
    const auto Dot = Name.indexOf('.'); const auto Stem = Dot < 0 ? QStringView(Name) : QStringView(Name).left(Dot);
    if ((Stem.size() == 3 || Stem.size() == 4) && Reserved.match(Stem.toString().toUpper()).hasMatch()) return QObject::tr("Windows 예약 이름입니다.");
    return {};
}
inline bool LocalFolder(const QString& Folder) {
    if (!QRegularExpression("^[A-Za-z]:[/\\\\]").match(Folder).hasMatch()) return false;
    const auto Root = QDir::toNativeSeparators(Folder.left(3));
    const auto Type = GetDriveTypeW(reinterpret_cast<LPCWSTR>(Root.utf16()));
    return Type == DRIVE_FIXED || Type == DRIVE_REMOVABLE || Type == DRIVE_RAMDISK;
}
inline bool NativeFolder(const QString& Folder) {
    const auto Path = QDir::toNativeSeparators(Folder);
    if (Path.startsWith("\\\\") && !Path.startsWith("\\\\?\\") && !Path.startsWith("\\\\.\\")) {
        const auto Parts = Folder.mid(2).split(QRegularExpression("[/\\\\]"), Qt::SkipEmptyParts);
        return Parts.size() >= 2 && !Parts[0].contains(':') && !Parts[1].contains(':');
    }
    if (LocalFolder(Folder)) return true;
    return QRegularExpression("^[A-Za-z]:[/\\\\]").match(Folder).hasMatch()
        && GetDriveTypeW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(Folder.left(3)).utf16())) == DRIVE_REMOTE;
}
struct Handle {
    HANDLE value_ = INVALID_HANDLE_VALUE;
    explicit Handle(HANDLE Value) : value_(Value) {}
    ~Handle() { if (value_ != INVALID_HANDLE_VALUE) CloseHandle(value_); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
};
inline QByteArray Identity(HANDLE File, const BY_HANDLE_FILE_INFORMATION& Info) {
    if (storage::native::IsRedirectedHandle(File)) return QByteArray::fromStdString(storage::native::RedirectedRevision(Info).token_);
    return QByteArray::number(Info.dwVolumeSerialNumber) + ':' + QByteArray::number(Info.nFileIndexHigh) + ':' + QByteArray::number(Info.nFileIndexLow);
}
inline QByteArray Identity(HANDLE File) {
    BY_HANDLE_FILE_INFORMATION Info{};
    return GetFileInformationByHandle(File, &Info) ? Identity(File, Info) : QByteArray{};
}
inline DWORD RenameHandle(HANDLE& File, const QString& Destination) {
    const auto Path = NativePath(Destination); const auto Bytes = Path.size() * sizeof(wchar_t);
    BY_HANDLE_FILE_INFORMATION Before{};
    if (storage::native::IsRedirectedPath(Path.toStdWString()) && !GetFileInformationByHandle(File, &Before)) return GetLastError();
    std::vector<unsigned char> Buffer(sizeof(FILE_RENAME_INFO) + Bytes);
    auto* Info = reinterpret_cast<FILE_RENAME_INFO*>(Buffer.data());
    Info->ReplaceIfExists = FALSE; Info->RootDirectory = nullptr; Info->FileNameLength = DWORD(Bytes);
    memcpy(Info->FileName, Path.utf16(), Bytes);
    if (!SetFileInformationByHandle(File, FileRenameInfo, Info, DWORD(Buffer.size()))) return GetLastError();
    return storage::native::RefreshRenamedHandle(File, Path.toStdWString(), DELETE | FILE_READ_ATTRIBUTES, Before);
}
struct Entry {
    QString path_; QByteArray identity_; QDateTime modified_; bool directory_ = false; quint64 size_ = 0; QDateTime captured_;
    // Rename tokens only ([=file.created] …, [=exif.model]); never part of the identity checks.
    QDateTime created_, accessed_; quint64 attributes_ = 0; QString cameraModel_, lensModel_;
};
// Callers that already hold the mutation handle must inspect that same object.
// Reopening its pathname adds I/O and can inspect a different object on rename.
inline Entry InspectOpened(const QString& Path, HANDLE File) {
    Entry E; E.path_ = QDir::cleanPath(Path);
    if (File == INVALID_HANDLE_VALUE) return E;
    BY_HANDLE_FILE_INFORMATION Info{};
    if (!GetFileInformationByHandle(File, &Info) || (Info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) return E;
    E.size_ = (quint64(Info.nFileSizeHigh) << 32) | Info.nFileSizeLow;
    E.identity_ = Identity(File, Info); E.directory_ = Info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY;
    const auto Time = [](const FILETIME& Value) {
        const quint64 Ticks = (quint64(Value.dwHighDateTime) << 32) | Value.dwLowDateTime;
        return Ticks ? QDateTime::fromMSecsSinceEpoch(qint64(Ticks / 10000) - 11644473600000LL).toLocalTime() : QDateTime{};
    };
    E.modified_ = Time(Info.ftLastWriteTime); E.created_ = Time(Info.ftCreationTime); E.accessed_ = Time(Info.ftLastAccessTime);
    E.attributes_ = Info.dwFileAttributes;
    return E;
}
inline Entry Inspect(const QString& Path) {
    const auto Native = NativePath(QDir::cleanPath(Path));
    Handle File(CreateFileW(reinterpret_cast<LPCWSTR>(Native.utf16()), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    return InspectOpened(Path, File.value_);
}
inline QString PinNativeParents(const QString& Folder, std::vector<std::unique_ptr<Handle>>& Pins) {
    if (!NativeFolder(Folder)) return QObject::tr("로컬·SMB 파일 경로만 지원합니다.");
    const auto Path = QDir::toNativeSeparators(QDir::cleanPath(Folder)); int End = 3;
    if (Path.startsWith("\\\\")) {
        const auto Server = Path.indexOf('\\',2); End = Server < 0 ? -1 : Path.indexOf('\\',Server+1);
        if (End < 0) End = Path.size();
    }
    QString Current = Path.left(End); QStringList Parents{Current};
    for (const auto& Part : Path.mid(End).split('\\',Qt::SkipEmptyParts)) { if (!Current.endsWith('\\')) Current += '\\'; Current += Part; Parents.append(Current); }
    for (const auto& Parent : Parents) {
        const auto Native = NativePath(Parent);
        auto Pin = std::make_unique<Handle>(CreateFileW(reinterpret_cast<LPCWSTR>(Native.utf16()),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE,
            nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        if (Pin->value_ == INVALID_HANDLE_VALUE) { const auto Code = GetLastError(); return hc::ui::DescribeWin32Error(Code, QObject::tr("폴더 잠금"), Parent).Text(); }
        BY_HANDLE_FILE_INFORMATION Info{};
        if (!GetFileInformationByHandle(Pin->value_, &Info) || !(Info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (Info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) return QObject::tr("링크 폴더 또는 폴더 확인 실패: %1").arg(Parent);
        Pins.push_back(std::move(Pin));
    }
    return {};
}
struct Template { QString label_, extension_, fixedName_, text_; };
inline QList<Template> Templates() {
    return {{QObject::tr("빈 파일"), {}, {}, {}}, {QObject::tr("텍스트 문서"), "txt", {}, {}},
        {"Markdown", "md", {}, "# 새 문서\r\n"}, {QObject::tr("C++ 소스"), "cpp", {}, "// C++ source\r\n"},
        {QObject::tr("C++ 헤더"), "h", {}, "#pragma once\r\n"}, {"CMake", {}, "CMakeLists.txt", "# CMake project\r\n"},
        {"JSON", "json", {}, "{\r\n}\r\n"}, {QObject::tr("Qt 디자이너 폼"), "ui", {}, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\r\n<ui version=\"4.0\"><class>Form</class><widget class=\"QWidget\" name=\"Form\"/><resources/><connections/></ui>\r\n"}};
}
inline QString TemplateName(const QString& Current, int Index) {
    const auto T = Templates().value(Index); if (!T.fixedName_.isEmpty()) return T.fixedName_;
    auto Stem = QFileInfo(Current).completeBaseName(); if (Stem.isEmpty() || Current == "CMakeLists.txt") Stem = QObject::tr("새 파일");
    return Stem + (T.extension_.isEmpty() ? QString() : '.' + T.extension_);
}
inline QString Create(const QString& Folder, const QString& Name, int Type, bool Bom) {
    if (!LocalFolder(Folder)) return QObject::tr("현재는 로컬 드라이브에서만 새 파일을 만들 수 있습니다.");
    if (const auto Error = NameError(Name); !Error.isEmpty()) return Error;
    if (Type < 0 || Type >= Templates().size()) return QObject::tr("알 수 없는 템플릿입니다.");
    std::vector<std::unique_ptr<Handle>> ParentPins;
    if (const auto Error = PinNativeParents(Folder, ParentPins); !Error.isEmpty()) return Error;
    const auto Destination = NativePath(QDir(Folder).filePath(Name));
    Handle File(CreateFileW(reinterpret_cast<LPCWSTR>(Destination.utf16()), GENERIC_WRITE | DELETE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (File.value_ == INVALID_HANDLE_VALUE) { const auto Code = GetLastError(); return hc::ui::DescribeWin32Error(Code, QObject::tr("파일 생성"), QDir(Folder).filePath(Name)).Text(); }
    const auto Data = (Bom && Type != 0 ? QByteArray::fromHex("efbbbf") : QByteArray()) + Templates()[Type].text_.toUtf8();
    DWORD Written = 0;
    if (!WriteFile(File.value_, Data.constData(), DWORD(Data.size()), &Written, nullptr) || Written != Data.size() || !FlushFileBuffers(File.value_)) {
        const auto Code = GetLastError(); FILE_DISPOSITION_INFO Delete{TRUE};
        const bool Cleaned = SetFileInformationByHandle(File.value_, FileDispositionInfo, &Delete, sizeof(Delete));
        return hc::ui::DescribeWin32Error(Code, QObject::tr("파일 쓰기"), QDir(Folder).filePath(Name)).Text()
            + '\n' + (Cleaned ? QObject::tr("미완성 파일 정리됨") : QObject::tr("미완성 파일이 남아 있습니다"));
    }
    return {};
}
// Reads only classic TIFF/JPEG APP1 metadata, never image pixels or an unbounded
// file. Missing/invalid DateTimeOriginal is explicit, never silently mtime.
inline QDateTime ExifDate(const QByteArray& Data) {
    QByteArray Tiff;
    if (Data.startsWith("II") || Data.startsWith("MM")) Tiff = Data;
    else if (Data.startsWith(QByteArray::fromHex("ffd8"))) {
        qsizetype Pos = 2;
        while (Pos + 4 <= Data.size()) {
            if (uchar(Data[Pos++]) != 0xff) return {};
            while (Pos < Data.size() && uchar(Data[Pos]) == 0xff) ++Pos;
            if (Pos >= Data.size()) return {};
            const auto Marker = uchar(Data[Pos++]);
            if (Marker == 0xda || Marker == 0xd9) break;
            if (Marker == 0x01 || (Marker >= 0xd0 && Marker <= 0xd7)) continue;
            if (Pos + 2 > Data.size()) return {};
            const auto Length = (uchar(Data[Pos]) << 8) | uchar(Data[Pos+1]);
            if (Length < 2 || Length > Data.size() - Pos) return {};
            if (Marker == 0xe1 && Data.mid(Pos+2, 6) == QByteArray("Exif\0\0", 6)) { Tiff = Data.mid(Pos+8, Length-8); break; }
            Pos += Length;
        }
    }
    if (Tiff.size() < 8 || (Tiff.left(2) != "II" && Tiff.left(2) != "MM")) return {};
    const bool Little = Tiff.startsWith("II");
    const auto U16 = [&](quint64 At) -> quint32 {
        if (At > quint64(Tiff.size()) || quint64(Tiff.size()) - At < 2) return 0;
        return Little ? uchar(Tiff[At]) | (uchar(Tiff[At+1]) << 8) : (uchar(Tiff[At]) << 8) | uchar(Tiff[At+1]);
    };
    const auto U32 = [&](quint64 At) -> quint32 { return Little ? U16(At) | (U16(At+2) << 16) : (U16(At) << 16) | U16(At+2); };
    if (U16(2) != 42) return {};
    quint64 Offset = U32(4), Exif = 0; QByteArray Date;
    for (int Pass = 0; Pass < 2; ++Pass) {
        if (!Offset || Offset > quint64(Tiff.size()) || quint64(Tiff.size()) - Offset < 2) return {};
        const auto Count = U16(Offset);
        if (Count > 512 || quint64(Tiff.size()) - Offset < 2 + quint64(Count) * 12) return {};
        for (quint32 I = 0; I < Count; ++I) {
            const auto At = Offset + 2 + quint64(I) * 12; const auto Tag = U16(At), Type = U16(At+2), Size = U32(At+4);
            if (Tag == 0x8769 && Type == 4 && Size == 1) Exif = U32(At+8);
            if (Pass == 1 && Tag == 0x9003 && Type == 2 && Size == 20) {
                const quint64 Value = U32(At+8);
                if (Value > quint64(Tiff.size()) || quint64(Tiff.size()) - Value < Size) return {};
                Date = Tiff.mid(Value, Size);
            }
        }
        Offset = Exif;
    }
    if (Date.size() != 20 || Date.back() != '\0') return {};
    const auto Text = QString::fromLatin1(Date.constData(), 19);
    const auto DatePart = QDate::fromString(Text.left(10), "yyyy:MM:dd");
    const auto TimePart = QTime::fromString(Text.mid(11), "HH:mm:ss");
    // Preserve camera wall time independently of the PC timezone/DST rules.
    const auto Value = QDateTime(DatePart, TimePart, QTimeZone::UTC);
    if (!Value.isValid() || Value.toString("yyyy:MM:dd HH:mm:ss") != Text) return {};
    return Value;
}
inline QDateTime ReadExifDate(const QString& Path) {
    QFile File(Path); if (!File.open(QIODevice::ReadOnly)) return {};
    return ExifDate(File.read(1024 * 1024));
}
// Camera Model (IFD0 0x0110) and LensModel (Exif IFD 0xA434) for [=exif.model] · [=exif.lens].
// Same bounded walk as ExifDate; malformed blocks yield empty strings, never a guess.
struct ExifText { QString model_, lens_; };
inline ExifText ExifStrings(const QByteArray& Data) {
    QByteArray Tiff;
    if (Data.startsWith("II") || Data.startsWith("MM")) Tiff = Data;
    else if (Data.startsWith(QByteArray::fromHex("ffd8"))) {
        qsizetype Pos = 2;
        while (Pos + 4 <= Data.size()) {
            if (uchar(Data[Pos++]) != 0xff) return {};
            while (Pos < Data.size() && uchar(Data[Pos]) == 0xff) ++Pos;
            if (Pos >= Data.size()) return {};
            const auto Marker = uchar(Data[Pos++]);
            if (Marker == 0xda || Marker == 0xd9) break;
            if (Marker == 0x01 || (Marker >= 0xd0 && Marker <= 0xd7)) continue;
            if (Pos + 2 > Data.size()) return {};
            const auto Length = (uchar(Data[Pos]) << 8) | uchar(Data[Pos+1]);
            if (Length < 2 || Length > Data.size() - Pos) return {};
            if (Marker == 0xe1 && Data.mid(Pos+2, 6) == QByteArray("Exif\0\0", 6)) { Tiff = Data.mid(Pos+8, Length-8); break; }
            Pos += Length;
        }
    }
    if (Tiff.size() < 8 || (Tiff.left(2) != "II" && Tiff.left(2) != "MM")) return {};
    const bool Little = Tiff.startsWith("II");
    const auto U16 = [&](quint64 At) -> quint32 {
        if (At > quint64(Tiff.size()) || quint64(Tiff.size()) - At < 2) return 0;
        return Little ? uchar(Tiff[At]) | (uchar(Tiff[At+1]) << 8) : (uchar(Tiff[At]) << 8) | uchar(Tiff[At+1]);
    };
    const auto U32 = [&](quint64 At) -> quint32 { return Little ? U16(At) | (U16(At+2) << 16) : (U16(At) << 16) | U16(At+2); };
    if (U16(2) != 42) return {};
    const auto Ascii = [&](quint64 At, quint32 Size) -> QString {
        if (Size == 0 || Size > 256) return {};
        const quint64 Value = Size <= 4 ? At + 8 : U32(At + 8);
        if (Value > quint64(Tiff.size()) || quint64(Tiff.size()) - Value < Size) return {};
        auto Bytes = Tiff.mid(qsizetype(Value), qsizetype(Size));
        const auto Nul = Bytes.indexOf('\0'); if (Nul >= 0) Bytes.truncate(Nul);
        return QString::fromUtf8(Bytes).trimmed();
    };
    ExifText Result; quint64 Offset = U32(4), Exif = 0;
    for (int Pass = 0; Pass < 2; ++Pass) {
        if (!Offset || Offset > quint64(Tiff.size()) || quint64(Tiff.size()) - Offset < 2) return Result;
        const auto Count = U16(Offset);
        if (Count > 512 || quint64(Tiff.size()) - Offset < 2 + quint64(Count) * 12) return Result;
        for (quint32 I = 0; I < Count; ++I) {
            const auto At = Offset + 2 + quint64(I) * 12; const auto Tag = U16(At), Type = U16(At+2), Size = U32(At+4);
            if (Pass == 0 && Tag == 0x8769 && Type == 4 && Size == 1) Exif = U32(At+8);
            if (Pass == 0 && Tag == 0x0110 && Type == 2) Result.model_ = Ascii(At, Size);
            if (Pass == 1 && Tag == 0xa434 && Type == 2) Result.lens_ = Ascii(At, Size);
        }
        Offset = Exif;
    }
    return Result;
}
// Capture date and camera strings in one read. A JPEG keeps EXIF in its first APP1 segment (at most 64 KiB) and
// a TIFF usually near the start, so read 64 KiB first, skip files without either header, and read up to the
// former 1 MiB only when the date is still missing.
inline void ReadExif(Entry& Item) {
    Item.captured_ = {}; Item.cameraModel_.clear(); Item.lensModel_.clear();
    QFile File(Item.path_); if (!File.open(QIODevice::ReadOnly)) return;
    auto Data = File.read(64 * 1024);
    if (!Data.startsWith(QByteArray::fromHex("ffd8")) && !Data.startsWith(QByteArray("II*\0", 4)) && !Data.startsWith(QByteArray("MM\0*", 4))) return;
    Item.captured_ = ExifDate(Data);
    if (!Item.captured_.isValid() && File.size() > Data.size()) { Data += File.read(1024 * 1024 - Data.size()); Item.captured_ = ExifDate(Data); }
    const auto Text = ExifStrings(Data); Item.cameraModel_ = Text.model_; Item.lensModel_ = Text.lens_;
}
// Provider capability, staging and commit run on the scheduler, never the UI.
// Commit is entered only after the content is complete; cancellation before it
// aborts the private stage and cannot expose a partially written destination.
class CreateTask final : public operations::IJobTask {
public:
    CreateTask(std::shared_ptr<storage::IWritableStorage> Writer, storage::Locator Target, QByteArray Data, std::shared_ptr<operations::IFileElevationService> Elevation = {}, bool AskForName = false)
        : writer_(std::move(Writer)), target_(std::move(Target)), data_(std::move(Data)), elevation_(std::move(Elevation)), askForName_(AskForName) {}
    // A remote name must pass through the same codec on initial creation and conflict retry.
    using ResolveName = std::function<std::optional<storage::Locator>(const QString&)>;
    ResolveName resolveName_;
    operations::JobStep Advance(operations::JobStepContext Context) override {
        using namespace storage; using namespace operations;
        const auto Fail = [&](Error E) {
            if(E.category_==ErrorCategory::AccessDenied && elevation_ && phase_<100) {
                FileElevationRequest Request;Request.jobId_=Context.jobId_;Request.action_=FileElevationAction::CreateContent;Request.destination_=target_;
                Request.content_.assign(reinterpret_cast<const std::byte*>(data_.constData()),reinterpret_cast<const std::byte*>(data_.constData()+data_.size()));
                if(elevation_->CanExecute(Request)) {
                    if(session_) {auto Aborted=session_->Abort();if(!Aborted.HasValue()){JobStep S{JobState::Failed};S.error_=Aborted.Failure();return S;}session_.reset();}
                    permissionError_=E;permissionRequest_=std::move(Request);phase_=100;return JobStep{JobState::Running};
                }
            }
            JobStep S{JobState::Failed}; S.error_=std::move(E); return S;
        };
        if(child_)return child_->Advance(Context);
        if(phase_==101) {
            if(!Context.answer_) {
                JobStep S{JobState::WaitingForUser}; S.interaction_=InteractionRequest{"",InteractionKind::Rename,"destination-exists",
                    {InteractionChoice::Rename,InteractionChoice::Cancel},{},{},Serialize(target_)}; return S;
            }
            const auto Name=QString::fromStdString(Context.answer_->value_);
            if(Context.answer_->choice_!=InteractionChoice::Rename)return JobStep{JobState::Cancelled};
            if(!NameError(Name).isEmpty())return Fail(Error{ErrorCategory::InvalidRequest,"unsafe-destination-name"});
            const auto End=target_.root_.find_last_of("/\\");
            if(End==std::string::npos)return Fail(Error{ErrorCategory::InvalidRequest,"destination-parent-required"});
            auto Target=target_;
            if (resolveName_) {
                const auto Next = resolveName_(Name);
                if (!Next) return Fail(Error{ErrorCategory::InvalidRequest,"unsafe-destination-name"});
                Target = *Next;
            } else { Target.root_.resize(End+1);Target.root_+=Name.toStdString(); }
            if(Context.tryReserveWrite_ && !Context.tryReserveWrite_(FileOperationLane(Target))) {
                JobStep Step{JobState::WaitingForUser};
                Step.interaction_=InteractionRequest{"",InteractionKind::Rename,"destination-reserved",
                    {InteractionChoice::Rename,InteractionChoice::Cancel},{},{},Serialize(Target)};
                return Step;
            }
            target_=std::move(Target);
            phase_=0; return JobStep{JobState::Running};
        }
        if(phase_==100) {
            if(!Context.answer_) {
                JobStep S{JobState::WaitingForUser};S.interaction_=InteractionRequest{"",InteractionKind::Elevation,permissionError_->code_,{InteractionChoice::Elevate,InteractionChoice::Retry,InteractionChoice::Cancel},{},"",target_.root_};return S;
            }
            if(Context.answer_->choice_==InteractionChoice::Retry){phase_=0;return JobStep{JobState::Running};}
            if(Context.answer_->choice_!=InteractionChoice::Elevate)return JobStep{JobState::Cancelled};
            child_=std::make_unique<FileElevationJob>(permissionRequest_,elevation_);return JobStep{JobState::Running};
        }
        auto Operation = Context.operation_; Operation.expectedWriteBytes_ = data_.size();
        JobStep S; S.progress_ = JobProgress{phase_ >= 3 ? std::uint64_t(data_.size()) : 0, std::uint64_t(data_.size()), target_.root_, 0, std::uint64_t(data_.size()), 1};
        S.progress_->destination_ = Serialize(target_);
        S.progress_->phase_ = phase_ == 0 ? JobPhase::Preparing : phase_ >= 3 ? JobPhase::Verifying : JobPhase::Creating;
        if (phase_ == 0) {
            auto Support = writer_->Supports(Mutation::CreateContent, target_, Operation);
            if (!Support.HasValue()) return Fail(Support.Failure());
            if (Support.Value().availability_ == Availability::Unsupported) return Fail(Error{ErrorCategory::Unsupported, Support.Value().reason_.empty() ? "create-content-unavailable" : Support.Value().reason_, writer_->Id()});
            if(askForName_) {
                auto Existing=writer_->Inspect(target_,Operation);if(!Existing.HasValue())return Fail(Existing.Failure());
                if(Existing.Value()) {phase_=101;return JobStep{JobState::Running};}
            }
        } else if (phase_ == 1) {
            auto Started = writer_->BeginWrite(target_, {}, Operation);
            if (!Started.HasValue()) return Fail(Started.Failure()); session_ = std::move(Started.Value());
        } else if (phase_ == 2) {
            const auto Bytes = std::span(reinterpret_cast<const std::byte*>(data_.constData()), std::size_t(data_.size()));
            if (!Bytes.empty()) { auto Wrote = session_->Append(Bytes, Operation); if (!Wrote.HasValue()) return Fail(Wrote.Failure()); }
            S.progress_->bytesDone_ = data_.size(); S.progress_->currentBytes_ = data_.size();
        } else if (phase_ == 3) S.next_ = JobState::Committing;
        else {
            auto Published = session_->Commit(Operation); if (!Published.HasValue()) return Fail(Published.Failure());
            cleanup_ = Published.Value().cleanupErrors_; committed_ = Published.Value().destinationCommitted_;
            if (!committed_) return Fail(Error{ErrorCategory::Unavailable, "create-not-published", writer_->Id()});
            S.next_ = JobState::Completed; S.progress_->bytesDone_ = data_.size(); S.progress_->currentBytes_ = data_.size();
            ItemOutcome Item; Item.item_ = target_.root_; Item.destinationCommitted_ = true; S.item_ = std::move(Item);
        }
        ++phase_; return S;
    }
    std::vector<storage::Error> Finalize(operations::JobState State) override {
        if(child_)return child_->Finalize(State);
        if (session_ && !committed_) { auto Aborted = session_->Abort(); if (!Aborted.HasValue()) cleanup_.push_back(Aborted.Failure()); }
        return cleanup_;
    }
private:
    std::shared_ptr<storage::IWritableStorage> writer_;
    storage::Locator target_;
    QByteArray data_;
    std::unique_ptr<storage::IWriteSession> session_;
    std::vector<storage::Error> cleanup_;
    std::shared_ptr<operations::IFileElevationService> elevation_;
    std::unique_ptr<operations::IJobTask> child_;
    operations::FileElevationRequest permissionRequest_;
    std::optional<storage::Error> permissionError_;
    int phase_ = 0; bool committed_ = false, askForName_ = false;
};
inline storage::Result<operations::PreparedJob> PrepareCreate(std::shared_ptr<storage::IWritableStorage> Writer, storage::Locator Parent,
    const QString& Name, int Type, bool Bom, storage::OperationContext Context = {}, std::shared_ptr<operations::IFileElevationService> Elevation = {}, bool AskForName = false,
    CreateTask::ResolveName Resolve = {}) {
    using namespace storage; using namespace operations;
    if (!Writer || !NameError(Name).isEmpty() || Type < 0 || Type >= Templates().size()
        || (Parent.kind_ != LocatorKind::Local && Parent.kind_ != LocatorKind::Smb && Parent.kind_ != LocatorKind::Plugin))
        return Error{ErrorCategory::InvalidRequest, "invalid-new-file-request"};
    const auto Data = (Bom && Type ? QByteArray::fromHex("efbbbf") : QByteArray()) + Templates()[Type].text_.toUtf8();
    auto Target = Parent;
    // Plugin locators are provider names, not OS filenames. QDir normalization
    // would destroy their root prefix or change separators rejected by WFX.
    if (Resolve) {
        const auto Next = Resolve(Name);
        if (!Next) return Error{ErrorCategory::InvalidRequest, "unsafe-destination-name"};
        Target = *Next;
    } else {
        if (!Target.root_.ends_with('/') && !Target.root_.ends_with('\\')) Target.root_ += '\\';
        Target.root_ += Name.toStdString();
    }
    PreparedJob Job; Job.request_.operation_ = Context; Job.request_.maxItemResults_ = 256;
    Job.request_.resourceLanes_ = {FileOperationLane(Target)};
    Job.request_.metadata_.destination_ = Target.root_; Job.request_.metadata_.options_ = "create-new; template=" + std::to_string(Type) + (Bom && Type ? "; UTF-8 BOM" : "; UTF-8");
    Job.request_.metadata_.kind_ = JobKind::MakeFile;
    auto Task = std::make_unique<CreateTask>(std::move(Writer), std::move(Target), Data, std::move(Elevation), AskForName);
    Task->resolveName_ = std::move(Resolve);
    Job.task_ = std::move(Task);
    return Job;
}
enum class MaskGroup : quint8 { Literal, Name, Folder, Counter, Date, Case, Meta, Function, String, Escape, Replace, Manual, Error };
struct MaskPart { QString text_; MaskGroup group_ = MaskGroup::Literal; };
enum class RenameStatus : quint8 { Ok, Unchanged, Error, MaskError, Excluded, Skipped };
struct Rules {
    QString name_ = hc::defaults::DefaultValue("rename/name").toString();
    QString extension_ = hc::defaults::DefaultValue("rename/extension").toString(), find_, replace_;
    QString dateFormat_ = hc::defaults::DefaultValue("rename/date").toString();
    bool regex_ = hc::defaults::DefaultValue("rename/regex").toBool();
    bool caseSensitive_ = hc::defaults::DefaultValue("rename/sensitive").toBool();
    bool includeExtension_ = hc::defaults::DefaultValue("rename/includeExtension").toBool();
    bool firstOnly_ = hc::defaults::DefaultValue("rename/firstOnly").toBool();
    int dateSource_ = hc::defaults::DefaultValue("rename/dateSource").toInt();   // 0 modified · 1 captured (EXIF) · 2 created
    bool dateFallback_ = hc::defaults::DefaultValue("rename/dateFallback").toBool();
    int dateOffsetSeconds_ = hc::defaults::DefaultValue("rename/dateOffset").toInt();
    int nameCase_ = hc::defaults::DefaultValue("rename/nameCase").toInt();       // 0 keep · 1 lower · 2 upper · 3 title
    int extensionCase_ = hc::defaults::DefaultValue("rename/extensionCase").toInt();
    int start_ = hc::defaults::DefaultValue("rename/start").toInt();
    int step_ = hc::defaults::DefaultValue("rename/step").toInt();
    int digits_ = hc::defaults::DefaultValue("rename/digits").toInt();           // 0 = automatic width
    // Files that differ only by extension (RAW+JPG, sidecars) share one counter value.
    bool pairs_ = hc::defaults::DefaultValue("rename/pairs").toBool();
    int conflict_ = hc::defaults::DefaultValue("rename/conflict").toInt();       // 0 block · 1 number · 2 skip
    int counterOrder_ = hc::defaults::DefaultValue("rename/counterOrder").toInt(); // CounterOrder
};
struct RenameRow {
    Entry source_; QString target_, error_;
    QStringList warnings_;
    QList<MaskPart> nameParts_, extParts_;
    int sourceIndex_ = -1;
    RenameStatus status_ = RenameStatus::Ok;
    bool numbered_ = false, manual_ = false, affixed_ = false;
};
struct BatchResult { QList<Entry> current_; QString error_; bool complete_ = false, cancelled_ = false; };
// All sources are pinned before mutation. File IDs are checked again at execution
// and undo, and every rename refuses replacement, including rollback operations.
inline BatchResult Execute(const QList<RenameRow>& Rows, const std::function<bool(int)>& Stop = {}) {
    BatchResult Result; for (const auto& Row : Rows) Result.current_.append(Row.source_);
    if (Rows.isEmpty()) { Result.error_ = QObject::tr("선택 항목이 없습니다."); return Result; }
    const auto Folder = QFileInfo(Rows.front().source_.path_).absolutePath();
    if (!NativeFolder(Folder)) { Result.error_ = QObject::tr("로컬·SMB 파일 경로만 지원합니다."); return Result; }
    std::vector<std::unique_ptr<Handle>> ParentPins;
    if (const auto Error = PinNativeParents(Folder, ParentPins); !Error.isEmpty()) { Result.error_ = Error; return Result; }
    QSet<QString> Sources, Targets; std::vector<std::unique_ptr<Handle>> Handles;
    for (const auto& Row : Rows) {
        const auto Key = Row.source_.path_.toCaseFolded(), TargetKey = Row.target_.toCaseFolded();
        if (!Row.error_.isEmpty() || !NameError(QFileInfo(Row.target_).fileName()).isEmpty() || Sources.contains(Key) || Targets.contains(TargetKey)
            || QFileInfo(Row.source_.path_).absolutePath().compare(Folder, Qt::CaseInsensitive) || QFileInfo(Row.target_).absolutePath().compare(Folder, Qt::CaseInsensitive)) {
            Result.error_ = QObject::tr("이름 변경 계획에 오류가 있습니다."); return Result;
        }
        Sources.insert(Key); Targets.insert(TargetKey);
        const auto Path = NativePath(Row.source_.path_);
        auto File = std::make_unique<Handle>(CreateFileW(reinterpret_cast<LPCWSTR>(Path.utf16()), DELETE | FILE_READ_ATTRIBUTES, FILE_SHARE_READ,
            nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        const auto Current = InspectOpened(Row.source_.path_, File->value_);
        if (File->value_ == INVALID_HANDLE_VALUE || Row.source_.identity_.isEmpty() || Current.identity_ != Row.source_.identity_
            || Current.modified_ != Row.source_.modified_ || Current.size_ != Row.source_.size_ || Current.directory_ != Row.source_.directory_) {
            Result.error_ = QObject::tr("원본이 바뀌었거나 잠글 수 없습니다: %1").arg(Row.source_.path_); return Result;
        }
        Handles.push_back(std::move(File));
    }
    for (const auto& Row : Rows) if (!Sources.contains(Row.target_.toCaseFolded()) && GetFileAttributesW(reinterpret_cast<LPCWSTR>(NativePath(Row.target_).utf16())) != INVALID_FILE_ATTRIBUTES) {
        Result.error_ = QObject::tr("충돌 · 이미 있음: %1").arg(Row.target_); return Result;
    }
    QStringList Temporary; for (int I = 0; I < Rows.size(); ++I) Temporary.append(QDir(Folder).filePath("hc-rename-" + QUuid::createUuid().toString(QUuid::Id128)));
    int Step = 0;
    const auto Move = [&](int I, const QString& Path, bool Interruptible) {
        if (Interruptible && Stop && Stop(Step++)) { Result.error_ = QObject::tr("작업 중지 요청"); return false; }
        const auto Error = RenameHandle(Handles[I]->value_, Path);
        if (Error) { Result.error_ = hc::ui::DescribeWin32Error(Error, QObject::tr("이름 변경"), Path).Text(); return false; }
        Result.current_[I].path_ = Path; return true;
    };
    bool Success = true;
    for (int I = 0; I < Rows.size(); ++I) if (Rows[I].source_.path_ != Rows[I].target_ && !Move(I, Temporary[I], true)) { Success = false; break; }
    if (Success) for (int I = 0; I < Rows.size(); ++I) if (Rows[I].source_.path_ != Rows[I].target_ && !Move(I, Rows[I].target_, true)) { Success = false; break; }
    if (!Success) {
        const auto Failure = Result.error_; bool Restored = true;
        for (int I = 0; I < Rows.size(); ++I) if (Result.current_[I].path_ != Rows[I].source_.path_ && Result.current_[I].path_ != Temporary[I]) Restored = Move(I, Temporary[I], false) && Restored;
        for (int I = 0; I < Rows.size(); ++I) if (Result.current_[I].path_ != Rows[I].source_.path_) Restored = Move(I, Rows[I].source_.path_, false) && Restored;
        Result.error_ = Failure + (Restored ? QObject::tr("\n원래 이름으로 복구했습니다.") : QObject::tr("\n일부 복구 실패. 목록의 실제 경로를 확인하세요.")); return Result;
    }
    Result.complete_ = true; return Result;
}
} // namespace hc::filetools
