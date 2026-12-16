#include "stdafx.h"
#include "hcXmp.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
#define TXMP_STRING_TYPE std::string
#define XMP_INCLUDE_XMPFILES 0
#include "XMP.hpp"
#include "XMP.incl_cpp"
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

// The DLL owns all SDK objects and allocations. UTF-8 crosses the ABI by copy.
extern "C" __declspec(dllexport) int HcXmpWriteV1(const char* Input, unsigned Length,
    const char* Property, const char* Text, char* Output, unsigned Capacity)
{
    if (!Input || !Property || !Text || !Output || !Capacity || Length>2097152) return -1;
    try {
        if (!SXMPMeta::Initialize()) return -1;
        struct Cleanup { ~Cleanup() { SXMPMeta::Terminate(); } } Guard;
        SXMPMeta Meta;
        if (Length) Meta.ParseFromBuffer(Input,Length);
        const std::string Name(Property);
        const auto Separator=Name.find(':');
        const auto Prefix=Name.substr(0,Separator);
        const auto Local=Name.substr(Separator==std::string::npos ? 0 : Separator+1);
        const char* Uri=Separator==std::string::npos || Prefix=="dc" ? kXMP_NS_DC :
            Prefix=="xmp" ? kXMP_NS_XMP : Prefix=="exif" ? kXMP_NS_EXIF :
            Prefix=="tiff" ? kXMP_NS_TIFF : Prefix=="aux" ? "http://ns.adobe.com/exif/1.0/aux/" : nullptr;
        if (!Uri) return -1;
        if (!*Text) Meta.DeleteProperty(Uri,Local.c_str());
        else if (Local=="title" || Local=="description" || Local=="rights")
            Meta.SetLocalizedText(Uri,Local.c_str(),"","x-default",Text);
        else if (Local=="creator" || Local=="subject" || Local=="ISOSpeedRatings") {
            Meta.DeleteProperty(Uri,Local.c_str());
            const std::string List(Text);
            size_t Start=0;
            for (;;) {
                const auto End=List.find('\x1f',Start);
                Meta.AppendArrayItem(Uri,Local.c_str(),Local=="subject" ? kXMP_PropValueIsArray :
                    kXMP_PropArrayIsOrdered,List.substr(Start,End-Start).c_str());
                if (End==std::string::npos) break;
                Start=End+1;
            }
        } else Meta.SetProperty(Uri,Local.c_str(),Text);
        std::string Bytes;
        Meta.SerializeToBuffer(&Bytes,kXMP_UseCompactFormat | kXMP_OmitPacketWrapper);
        if (Bytes.size()>Capacity) return -1;
        std::memcpy(Output,Bytes.data(),Bytes.size());
        return int(Bytes.size());
    } catch (...) { return -1; }
}
