#include "stdafx.h"
#include "builtinTag.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
#include "hcTagManifest.hpp"
#include "commonLibs/layout/tagPackage.hpp"
#include "pluginHost/manifestFile.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::tag {
    std::optional<Options> BuiltinTagOptions(bool ForceVerification)
    {
        const auto Root = QCoreApplication::applicationDirPath();
        if (!layout::TagPackageReady(Root, {HcBuiltinTagSha256, HcBuiltinTagManifestSha256, HcBuiltinTagLockSha256}, ForceVerification)) return {};
        const auto Manifest = plugins::ParseManifest(HcBuiltinTagManifest);
        if (!Manifest.HasValue()) return {};
        Options Result;
        Result.executable_ = Root + "/hc-plugin-host-x64.exe";
        Result.manifestPath_ = Root + '/' + QString::fromLatin1(layout::HyperTagPackage) + "/hypertag.json";
        Result.heifPath_ = Root + '/' + QString::fromLatin1(layout::HeifLibraries) + "/libheif.dll";
        Result.heifHash_ = HcBuiltinHeifSha256;
        Result.approval_ = {Manifest.Value(), true, false, Manifest.Value().permissions_};
        return Result;
    }
}
