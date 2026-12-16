#include "stdafx.h"
#include "providers.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
#include <libheif/heif.h>
#include <libheif/heif_properties.h>
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::tag
{
    bool ImageHeif(Input& Source, const QString&, Fields& Out)
    {
        if (!Source.Media() || !Source.Media()->heifModule) return false;
        const auto Module = reinterpret_cast<HMODULE>(Source.Media()->heifModule);
        // Resolve only on the host's locked and verified module, including user-approved replacements.
#define HC_HEIF(Name) const auto Name = reinterpret_cast<decltype(&::Name)>(GetProcAddress(Module, #Name)); if (!Name) return false
        HC_HEIF(heif_context_alloc);
        HC_HEIF(heif_context_free);
        HC_HEIF(heif_context_read_from_reader);
        HC_HEIF(heif_context_get_primary_image_handle);
        HC_HEIF(heif_image_handle_release);
        HC_HEIF(heif_image_handle_get_width);
        HC_HEIF(heif_image_handle_get_height);
        HC_HEIF(heif_image_handle_get_list_of_metadata_block_IDs);
        HC_HEIF(heif_image_handle_get_metadata_type);
        HC_HEIF(heif_image_handle_get_metadata_size);
        HC_HEIF(heif_image_handle_get_metadata);
        HC_HEIF(heif_context_get_primary_image_ID);
        HC_HEIF(heif_item_get_properties_of_type);
        HC_HEIF(heif_item_get_property_transform_rotation_ccw);
#undef HC_HEIF
        struct Cursor { Input& source_; int64_t at_ = 0; } File{Source};
        const heif_reader Reader{1,
            [](void* Data) { return static_cast<Cursor*>(Data)->at_; },
            [](void* Dest, size_t Count, void* Data) {
                auto& C = *static_cast<Cursor*>(Data);
                if (Count > INT64_MAX || C.source_.ReadAt(C.at_, static_cast<char*>(Dest), Count) != qint64(Count)) return 1;
                C.at_ += Count;
                return 0;
            },
            [](int64_t Pos, void* Data) {
                auto& C = *static_cast<Cursor*>(Data);
                if (Pos < 0 || Pos > C.source_.Size()) return 1;
                C.at_ = Pos;
                return 0;
            },
            [](int64_t Size, void* Data) {
                return Size <= static_cast<Cursor*>(Data)->source_.Size() ? heif_reader_grow_status_size_reached
                    : heif_reader_grow_status_size_beyond_eof;
            }};
        std::unique_ptr<heif_context, decltype(heif_context_free)> Context(heif_context_alloc(), heif_context_free);
        heif_image_handle* Image = nullptr;
        if (!Context) return Source.Reject("alloc");
        auto Result = heif_context_read_from_reader(Context.get(), &Reader, &File, nullptr);
        if (Result.code == heif_error_Ok) Result = heif_context_get_primary_image_handle(Context.get(),&Image);
        if (Result.code == heif_error_Unsupported_feature) Source.Fail(HC_TAG_UNSUPPORTED);
        if (Result.code != heif_error_Ok || !Image)
            return Source.Reject("heif-"+QByteArray::number(int(Result.code))+"-"+QByteArray::number(int(Result.subcode)));
        std::unique_ptr<heif_image_handle, decltype(heif_image_handle_release)> Guard(Image, heif_image_handle_release);
        if (!Out.Dimensions(heif_image_handle_get_width(Image), heif_image_handle_get_height(Image), Source)) return false;
        heif_item_id Id{};
        heif_property_id Prop{};
        if (heif_context_get_primary_image_ID(Context.get(), &Id).code == heif_error_Ok &&
            heif_item_get_properties_of_type(Context.get(),Id,heif_item_property_type_transform_rotation,&Prop,1) == 1) {
            const int Angle = heif_item_get_property_transform_rotation_ccw(Context.get(),Id,Prop);
            Out.Add("tag.photo.orientation",{qint64(Angle == 90 ? 8 : Angle == 180 ? 3 : Angle == 270 ? 6 : 1)});
        }
        heif_item_id Blocks[32]{};
        const int Count = heif_image_handle_get_list_of_metadata_block_IDs(Image,nullptr,Blocks,32);
        for (int I = 0; I < qMin(Count,32); ++I) {
            const auto N = heif_image_handle_get_metadata_size(Image,Blocks[I]);
            // ExifTool retains empty descriptors when the final metadata field is removed.
            if (!N) continue;
            if (N > 2*1024*1024) { Out.truncated_ = true; continue; }
            QByteArray Block(N,Qt::Uninitialized);
            if (heif_image_handle_get_metadata(Image,Blocks[I],Block.data()).code != heif_error_Ok) return Source.Reject("metadata");
            const QByteArray Type(heif_image_handle_get_metadata_type(Image,Blocks[I]));
            if (Type == "Exif" && N >= 4) {
                const auto Offset = qFromBigEndian<quint32>(Block.data());
                if (Offset < N-4) Exif(Block.mid(4LL+Offset),Out);
            } else if (Type == "mime") Xmp(Block,Out);
        }
        return true;
    }
}
