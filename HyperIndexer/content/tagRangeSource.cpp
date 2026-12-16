#include "stdafx.h"
#include "tagRangeSource.hpp"

/// 모듈
#include "HyperCommanderBuiltInPlugin/HyperTag/core/byteSource.hpp"
#include "hcTagManifest.hpp"
#include "commonLibs/layout/productLayout.hpp"
#include "commonLibs/Qt/sha256.hpp"
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include <ShlObj.h>
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDir>
#include <QFileInfo>
#include <QScopeGuard>
#include <objbase.h>

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::index::content
{
    namespace
    {
        bool revision(HANDLE File, meta::Revision& Value)
        {
            FILE_STANDARD_INFO Size{};
            FILE_BASIC_INFO Times{};
            if (!GetFileInformationByHandleEx(File, FileStandardInfo, &Size, sizeof(Size)) ||
                !GetFileInformationByHandleEx(File, FileBasicInfo, &Times, sizeof(Times)) ||
                Size.Directory || Size.DeletePending || Size.EndOfFile.QuadPart < 0 ||
                (Times.FileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_OFFLINE))) return false;
            Value = {Size.EndOfFile.QuadPart, Times.LastWriteTime.QuadPart, Times.ChangeTime.QuadPart};
            return true;
        }

        // 승인 교체 설정과 플러그인 탐색은 참조하지 않는다. 빌드 때 서명 후 고정한 두 파일만 허용한다.
        HMODULE loadPinned(const QString& Relative, QByteArrayView Expected)
        {
            const auto Root = QDir(QCoreApplication::applicationDirPath()).canonicalPath();
            const auto Path = Root + '/' + Relative;
            if (Root.isEmpty() || QFileInfo(Path).canonicalFilePath().compare(Path, Qt::CaseInsensitive)) return nullptr;
            const auto Native = QDir::toNativeSeparators(Path).toStdWString();
            HANDLE File = CreateFileW(Native.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
            if (File == INVALID_HANDLE_VALUE) return nullptr;
            const auto Close = qScopeGuard([&] { CloseHandle(File); });
            meta::Revision Info;
            if (!revision(File, Info) || Info.size_ > (512LL << 20)) return nullptr;
            crypto::Sha256 Hash;
            char Buffer[32768];
            DWORD Count{};
            do {
                if (!ReadFile(File, Buffer, sizeof(Buffer), &Count, nullptr)) return nullptr;
                Hash.AddData(QByteArrayView(Buffer, Count));
            } while (Count);
            if (Hash.Result().toHex() != Expected) return nullptr;
            return LoadLibraryExW(Native.c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        }

        struct Channel
        {
            quint32 id_;
            RangeFrame& frame_;
            char* block_;
            HANDLE request_, response_;
            quint32 sequence_ = 0;
            int error_ = 0;

            static int64_t readAt(void* Context, int64_t Offset, char* Buffer, int64_t Count)
            {
                auto& Self = *static_cast<Channel*>(Context);
                auto& Frame = Self.frame_;
                if (Self.error_ || !Buffer || Offset < 0 || Count < 0 || Count > INT64_MAX - Offset || Count > RangeBytes)
                    return -1;
                Frame.offset_ = Offset;
                Frame.length_ = Count;
                Frame.sequence_ = ++Self.sequence_;
                Frame.request_ = Self.id_;
                if (!SetEvent(Self.response_) || WaitForSingleObject(Self.request_, 10000) != WAIT_OBJECT_0 ||
                    Frame.ack_ != Self.sequence_ || Frame.returned_ > Count) {
                    Self.error_ = ERROR_INVALID_DATA;
                    return -1;
                }
                std::memcpy(Buffer, Self.block_, Frame.returned_);
                return Frame.returned_;
            }
        };
    }

    TagRangeSource::TagRangeSource(const QString& Path)
    {
        auto Native = QDir::toNativeSeparators(Path);
        if (Native.size() > 2 && Native[1] == ':' && Native[2] == '\\') Native.prepend("\\\\?\\");
        file_ = CreateFileW(Native.toStdWString().c_str(), GENERIC_READ,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
            FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_OVERLAPPED | FILE_FLAG_RANDOM_ACCESS, nullptr);
        if (!Valid()) return;
        if (GetFileType(file_) != FILE_TYPE_DISK || !revision(file_, key_.rev_) ||
            !(event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr))) {
            CloseHandle(file_);
            file_ = INVALID_HANDLE_VALUE;
            return;
        }
        struct Identity { ULONGLONG serial_; BYTE id_[16]; } Id{};
        if (GetFileInformationByHandleEx(file_, FILE_INFO_BY_HANDLE_CLASS(18), &Id, sizeof(Id))) {
            key_.volumeSerial_ = Id.serial_;
            key_.fileId_ = QByteArray(reinterpret_cast<const char*>(Id.id_), 16);
            // 같은 볼륨의 파일마다 파일 시스템 종류를 다시 묻지 않는다. ID와 일련번호는 매번 핸들에서 얻는다.
            static thread_local quint64 LastVolume = 0;
            static thread_local meta::IdSource LastKind = meta::IdSource::PathOnly;
            if (!Id.serial_ || LastVolume != Id.serial_) {
                wchar_t Fs[32]{};
                const bool Known = GetVolumeInformationByHandleW(file_, nullptr, 0, nullptr, nullptr, nullptr, Fs, 32);
                LastVolume = Known ? Id.serial_ : 0;
                LastKind = Known && !_wcsicmp(Fs, L"ReFS") ? meta::IdSource::Refs128 : meta::IdSource::Ntfs128;
            }
            key_.idSource_ = LastKind;
        }
        key_.path_ = Path;
    }

    TagRangeSource::~TagRangeSource()
    {
        if (event_) CloseHandle(event_);
        if (Valid()) CloseHandle(file_);
    }

    bool TagRangeSource::Unchanged() const
    {
        meta::Revision Current;
        return Valid() && revision(file_, Current) && Current == key_.rev_;
    }

    ExtractFailure TagRangeSource::Read(qint64 Offset, qint64 Length, char* Buffer, DWORD& Done,
        const std::atomic_bool& Cancel, QDeadlineTimer Deadline)
    {
        Done = 0;
        if (Cancel) return ExtractFailure::Cancelled;
        if (Deadline.hasExpired()) return ExtractFailure::Timeout;
        if (!Valid() || !Buffer || Offset < 0 || Length < 0 || Length > INT64_MAX - Offset)
            return ExtractFailure::Corrupt;
        if (++requests_ > MaxRanges || Length > RangeBytes) return ExtractFailure::TooLarge;
        if (!Length || Offset >= key_.rev_.size_) return ExtractFailure::None;
        const auto Count = std::min(Length, key_.rev_.size_ - Offset);
        if (Count > meta::limits::IndexReadBytes - bytes_) return ExtractFailure::TooLarge;
        OVERLAPPED Op{};
        Op.hEvent = event_;
        Op.Offset = DWORD(Offset);
        Op.OffsetHigh = DWORD(Offset >> 32);
        if (!ReadFile(file_, Buffer, DWORD(Count), &Done, &Op)) {
            if (GetLastError() != ERROR_IO_PENDING) return ExtractFailure::Corrupt;
            while (WaitForSingleObject(event_, 20) == WAIT_TIMEOUT) {
                if (!Cancel && !Deadline.hasExpired()) continue;
                CancelIoEx(file_, &Op);
                GetOverlappedResult(file_, &Op, &Done, TRUE);
                return Cancel ? ExtractFailure::Cancelled : ExtractFailure::Timeout;
            }
            if (!GetOverlappedResult(file_, &Op, &Done, TRUE)) return ExtractFailure::Corrupt;
        }
        bytes_ += Done;
        if (Cancel) return ExtractFailure::Cancelled;
        if (Deadline.hasExpired()) return ExtractFailure::Timeout;
        return Done ? ExtractFailure::None : ExtractFailure::Corrupt;
    }

    ExtractOutcome ReadWorkerTags(QByteArrayView Extension, quint32 Id, RangeFrame& Frame, char* Block,
        HANDLE Request, HANDLE Response, bool TestHooks)
    {
        Channel Input{Id, Frame, Block, Request, Response};
        const auto Type = QString::fromLatin1(Extension);
#ifdef HC_EXTRACT_TEST_HOOKS
        if (TestHooks && Type == "delay") {
            char Byte{};
            Channel::readAt(&Input, 0, &Byte, 1);
            Sleep(450);
            return {ExtractStatus::Success};
        }
#else
        Q_UNUSED(TestHooks);
#endif
        static const auto Core = loadPinned(QString::fromLatin1(layout::HyperTagPackage) + "/hc_tag_core.dll", HcBuiltinTagSha256);
        static const auto Heif = loadPinned(QString::fromLatin1(layout::HeifLibraries) + "/libheif.dll", HcBuiltinHeifSha256);
        static const auto Get = Core ? reinterpret_cast<decltype(&HcTagGetApi)>(GetProcAddress(Core, "HcTagGetApi")) : nullptr;
        const auto* Api = Get ? Get(HC_TAG_ABI_VERSION) : nullptr;
        if (!tag::Compatible(Api) || (!Heif && (Type == "heic" || Type == "heif" || Type == "avif")))
            return ExtractOutcome::Fail(ExtractFailure::Unavailable, "tag-module");
        HcTagMediaSource Source{{sizeof(HcTagMediaSource), HC_TAG_ABI_VERSION, &Input,
            [](void* Data) -> int64_t { return static_cast<Channel*>(Data)->frame_.size_; }, Channel::readAt,
            [](void* Data) { return static_cast<Channel*>(Data)->error_; },
            [](void* Data) { return int(static_cast<Channel*>(Data)->error_ != 0); }}, uintptr_t(Heif), nullptr};
        const auto Query = QJsonDocument(QJsonObject{{"protocol", meta::Protocol}, {"format", Type}}).toJson(QJsonDocument::Compact);
        HcTagBuffer Result{};
        const auto Com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const auto Cleanup = qScopeGuard([&] {
            if (Result.data) Api->free(Result);
            if (SUCCEEDED(Com)) CoUninitialize();
        });
        const auto Code = Api->read(&Source.source, {Query.constData(), uint64_t(Query.size())}, &Result);
        if (Code != HC_TAG_OK || !Result.data || Result.size > meta::limits::ResponseBytes)
            return ExtractOutcome::Fail(Code == HC_TAG_LIMIT ? ExtractFailure::TooLarge :
                Code == HC_TAG_UNSUPPORTED ? ExtractFailure::Unsupported : ExtractFailure::Corrupt, "tag-read");
        return {ExtractStatus::Success, ExtractFailure::None, {}, QString::fromUtf8(Result.data, qsizetype(Result.size))};
    }
}
