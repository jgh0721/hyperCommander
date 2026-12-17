#include "pluginHost/dopusAbi.hpp"
#include <commctrl.h>
#include "viewer plugins.h"
#include "vfs plugins.h"
#include <type_traits>

using namespace hc::plugins::dopus;
static_assert(VIEWERPLUGINVERSION == 4 && VFSPLUGINVERSION == 2);
static_assert(sizeof(DVPINITEXDATA) == 32 && alignof(DVPINITEXDATA) == 8);
static_assert(sizeof(VIEWERPLUGININFOW) == 160 && alignof(VIEWERPLUGININFOW) == 8);
static_assert(sizeof(VIEWERPLUGINFILEINFOW) == 104 && alignof(VIEWERPLUGINFILEINFOW) == 8);
static_assert(VIEWERPLUGININFOW_V1_SIZE == 132 && VIEWERPLUGININFOA_V1_SIZE == 132);
static_assert(VIEWERPLUGINFILEINFOW_V2_SIZE == 80 && VIEWERPLUGINFILEINFOA_V2_SIZE == 80);
static_assert(VIEWERPLUGINFILEINFOW_V3_SIZE == 96 && VIEWERPLUGINFILEINFOA_V3_SIZE == 96);
static_assert(DVPFIF_ExtensionsOnlyIfSlow == 32 && DVPFIF_NoThumbnails == 4096 && DVPFIF_ZeroBytesOk == 16384);
static_assert(DVPMajorType_Image == 0 && DVPMajorType_Text == 2 && DVPMajorType_Other == 3);
static_assert(ViewerBitmap == DVPFIF_CanReturnBitmap && ViewerWindow == DVPFIF_CanReturnViewer);
static_assert(ViewerText == DVPFIF_ReturnsText && ViewerAlpha == DVPFIF_HasAlphaChannel);
static_assert(ViewerJpegStream == DVPFIF_JPEGStream && ViewerPngStream == DVPFIF_PNGStream);

#define HC_SIZE(Own, Sdk) static_assert(sizeof(Own) == sizeof(Sdk)); static_assert(alignof(Own) == alignof(Sdk))
#define HC_OFFSET(Own, Member, Sdk, Field) static_assert(offsetof(Own, Member) == offsetof(Sdk, Field))
HC_SIZE(InitData, DVPINITEXDATA);
HC_SIZE(InitData, VFSINITDATA);
HC_SIZE(ViewerInfo<char>, VIEWERPLUGININFOA);
HC_SIZE(ViewerInfo<wchar_t>, VIEWERPLUGININFOW);
HC_SIZE(ViewerFileInfo<char>, VIEWERPLUGINFILEINFOA);
HC_SIZE(ViewerFileInfo<wchar_t>, VIEWERPLUGINFILEINFOW);
HC_SIZE(LoadTextData<char>, DVPLOADTEXTDATAA);
HC_SIZE(LoadTextData<wchar_t>, DVPLOADTEXTDATAW);
HC_SIZE(VfsInfo<wchar_t>, VFSPLUGININFOW);
HC_SIZE(VfsFileHeader, VFSFILEDATAHEADER);
HC_SIZE(VfsFileData, VFSFILEDATAW);
HC_SIZE(VfsFileColumn, VFSFILEDATACOLUMNW);
HC_SIZE(VfsCustomColumn<wchar_t>, VFSCUSTOMCOLUMNW);
HC_SIZE(VfsCustomColumn<char>, VFSCUSTOMCOLUMNA);
HC_OFFSET(VfsCustomColumn<wchar_t>, id_, VFSCUSTOMCOLUMNW, iID);
HC_SIZE(VfsReadDirectoryData, VFSREADDIRDATAW);
HC_SIZE(VfsBatchData, VFSBATCHDATAW);
// The Opus 13 headers correct field boundaries even in compatibility mode.
// FILEINFO V4 ends before x64 tail padding. HyperViewer still requires sizeof.
#ifdef VFSBATCHDATAW_V1_SIZE
static_assert(VIEWERPLUGININFOW_V4_SIZE == 160 && VIEWERPLUGININFOA_V4_SIZE == 160);
static_assert(VIEWERPLUGINFILEINFOW_V4_SIZE == 100 && VIEWERPLUGINFILEINFOA_V4_SIZE == 100);
HC_OFFSET(VfsBatchData, functionData_, VFSBATCHDATAW, lpBatchOpData);
static_assert(std::is_same_v<VfsWriteFile, PFNVFSWRITEFILE>);
#else
// Explicit external Opus 9 SDK. Its write buffer was declared mutable.
static_assert(VIEWERPLUGININFOW_V4_SIZE == 144 && VIEWERPLUGINFILEINFOW_V4_SIZE == 104);
HC_OFFSET(VfsBatchData, functionData_, VFSBATCHDATAW, lpFuncData);
using LegacyWriteFile = BOOL (*)(HANDLE, void*, HANDLE, void*, DWORD, BOOL, DWORD*);
static_assert(std::is_same_v<LegacyWriteFile, PFNVFSWRITEFILE>);
#endif
static_assert(VfsBatchProperty == VFSPROP_BATCHOPERATION);
HC_OFFSET(InitData, language_, VFSINITDATA, pszLanguageName);
HC_OFFSET(InitData, language_, DVPINITEXDATA, pszLanguageName);
HC_OFFSET(ViewerInfo<wchar_t>, extensions_, VIEWERPLUGININFOW, lpszHandleExts);
HC_OFFSET(ViewerInfo<wchar_t>, minFile_, VIEWERPLUGININFOW, dwlMinFileSize);
HC_OFFSET(ViewerInfo<wchar_t>, id_, VIEWERPLUGININFOW, idPlugin);
HC_OFFSET(ViewerInfo<wchar_t>, smallIcon_, VIEWERPLUGININFOW, hIconSmall);
HC_OFFSET(ViewerInfo<wchar_t>, largeIcon_, VIEWERPLUGININFOW, hIconLarge);
HC_OFFSET(ViewerInfo<wchar_t>, majorType_, VIEWERPLUGININFOW, uiMajorFileType);
HC_OFFSET(ViewerFileInfo<wchar_t>, description_, VIEWERPLUGINFILEINFOW, lpszInfo);
HC_OFFSET(ViewerFileInfo<wchar_t>, descriptionCapacity_, VIEWERPLUGINFILEINFOW, cchInfoMax);
HC_OFFSET(ViewerFileInfo<wchar_t>, privateData_, VIEWERPLUGINFILEINFOW, dwPrivateData);
HC_OFFSET(ViewerFileInfo<wchar_t>, fileSize_, VIEWERPLUGINFILEINFOW, dwlFileSize);
HC_OFFSET(ViewerFileInfo<wchar_t>, colorSpace_, VIEWERPLUGINFILEINFOW, iColorSpace);
HC_OFFSET(VfsInfo<wchar_t>, prefix_, VFSPLUGININFOW, lpszHandlePrefix);
HC_OFFSET(VfsInfo<wchar_t>, smallIcon_, VFSPLUGININFOW, hIconSmall);
HC_OFFSET(VfsFileData, columns_, VFSFILEDATAW, lpvfsColumnData);
HC_OFFSET(VfsReadDirectoryData, files_, VFSREADDIRDATAW, lpFileData);
HC_OFFSET(LoadTextData<wchar_t>, abort_, DVPLOADTEXTDATAW, hAbortEvent);
static_assert(VfsReadOnly == VFSCAPABILITY_READONLY);
static_assert(ViewerResize == DVPLUGINMSG_RESIZE && ViewerLoadW == DVPLUGINMSG_LOADW);
static_assert(ViewerPreview == DVPCVF_Preview && ViewerSetAbort == DVPLUGINMSG_SETABORTEVENT);
static_assert(std::is_same_v<VfsCreate, PFNVFSCREATE>);
static_assert(std::is_same_v<VfsOpenFile, PFNVFSCREATEFILEW>);
static_assert(std::is_same_v<VfsReadFile, PFNVFSREADFILE>);
static_assert(std::is_same_v<VfsSetTime, PFNVFSSETFILETIMEW>);
static_assert(std::is_same_v<CreateViewer, PFNDVPCREATEVIEWER>);
int main()
{
#ifdef VFSBATCHDATAW_V1_SIZE
    // MSVC cannot evaluate FIELD_OFFSET with an array subscript at compile time.
    if (VIEWERPLUGINFILEINFOW_V1_SIZE != 68 || VIEWERPLUGINFILEINFOA_V1_SIZE != 68) return 1;
#endif
    return 0;
}
