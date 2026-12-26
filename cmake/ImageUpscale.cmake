include_guard(GLOBAL)
# AI upscaling of the image viewer: Anime4K runs as Direct3D 11 compute shaders built into the program,
# waifu2x runs on ONNX Runtime with DirectML. The archives are pinned by hash. The build uses their headers and
# notices, the tests their DLLs. The product downloads the DLLs itself: a new version also changes imageUpscaleRuntime.cpp.
set(HC_IMAGE_UPSCALE_DEPS "${PROJECT_SOURCE_DIR}/_build/image-upscale-deps" CACHE PATH "ONNX Runtime and DirectML archive cache")
option(HC_IMAGE_UPSCALE_OFFLINE "Require cached ONNX Runtime and DirectML archives" OFF)
set(HC_IMAGE_UPSCALE_SOURCE "${PROJECT_SOURCE_DIR}/externalLibs/imageUpscale")

function(hc_image_upscale_archive Url Hash Result)
    cmake_path(GET Url FILENAME File)
    cmake_path(GET Url STEM LAST_ONLY Folder)
    set(Archive "${HC_IMAGE_UPSCALE_DEPS}/${File}")
    file(MAKE_DIRECTORY "${HC_IMAGE_UPSCALE_DEPS}")
    file(LOCK "${Archive}.lock" GUARD FUNCTION TIMEOUT 300)
    if(NOT EXISTS "${Archive}")
        if(HC_IMAGE_UPSCALE_OFFLINE)
            message(FATAL_ERROR "Missing ${Archive}")
        endif()
        file(DOWNLOAD "${Url}" "${Archive}.part" EXPECTED_HASH "SHA256=${Hash}" TLS_VERIFY ON)
        file(RENAME "${Archive}.part" "${Archive}")
    endif()
    file(SHA256 "${Archive}" Actual)
    if(NOT Actual STREQUAL Hash)
        message(FATAL_ERROR "${File} archive checksum mismatch")
    endif()
    set(Root "${CMAKE_BINARY_DIR}/image-upscale/${Folder}")
    if(NOT EXISTS "${Root}/${Hash}.stamp")
        file(ARCHIVE_EXTRACT INPUT "${Archive}" DESTINATION "${Root}" PATTERNS ${ARGN})
        file(TOUCH "${Root}/${Hash}.stamp")
    endif()
    set(${Result} "${Root}" PARENT_SCOPE)
endfunction()

hc_image_upscale_archive("https://api.nuget.org/v3-flatcontainer/microsoft.ml.onnxruntime.directml/1.24.4/microsoft.ml.onnxruntime.directml.1.24.4.nupkg"
    57e9f11b73437bef7a309496135d4c1f96b1a8e9ddba60013fa27bfc1d788681 HC_ONNXRUNTIME_ROOT
    "build/native/include/*" "runtimes/win-x64/native/onnxruntime.dll" "LICENSE" "ThirdPartyNotices.txt")
hc_image_upscale_archive("https://api.nuget.org/v3-flatcontainer/microsoft.ai.directml/1.15.4/microsoft.ai.directml.1.15.4.nupkg"
    4e7cb7ddce8cf837a7a75dc029209b520ca0101470fcdf275c1f49736a3615b9 HC_DIRECTML_ROOT
    "include/*" "bin/x64-win/DirectML.dll" "LICENSE.txt" "LICENSE-CODE.txt" "ThirdPartyNotices.txt")
# onnxruntime.dll needs the Visual C++ runtime as DLLs. The product itself links it statically.
hc_image_upscale_archive("https://download.visualstudio.microsoft.com/download/pr/45d3b8dd-bced-4b37-9974-142f748d710c/4aaf54db0bfc9435f7c3660e1a00237a4b556042bfeea64bde44c2e0194e6ee5/Microsoft.VC.14.44.17.14.CRT.Redist.X64.base.vsix"
    4aaf54db0bfc9435f7c3660e1a00237a4b556042bfeea64bde44c2e0194e6ee5 HC_ONNXRUNTIME_CRT_ROOT "Contents/VC/Redist/MSVC/14.44.35112/x64/Microsoft.VC143.CRT/*140*.dll")

# One shader per network layer, embedded as byte arrays.
set(HC_FXC_HINTS "$ENV{ProgramFiles\(x86\)}/Windows Kits/10/bin")
file(GLOB HC_FXC_FOLDERS "${HC_FXC_HINTS}/10.*/x64")
list(SORT HC_FXC_FOLDERS COMPARE NATURAL ORDER DESCENDING)
find_program(HC_FXC fxc HINTS "${HC_FXC_HINTS}/${CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION}/x64" ${HC_FXC_FOLDERS} REQUIRED)
set(HC_UPSCALE_GENERATED "${CMAKE_BINARY_DIR}/image-upscale/shaders")
file(MAKE_DIRECTORY "${HC_UPSCALE_GENERATED}")
set(HC_UPSCALE_HEADERS "")
set(HC_UPSCALE_TABLE "#pragma once\n#include <cstddef>\n#include <Windows.h>\n")
set(HC_UPSCALE_ITEMS "")
foreach(Layer RANGE 0 7)
    set(Header "${HC_UPSCALE_GENERATED}/anime4kX2Layer${Layer}.hpp")
    add_custom_command(OUTPUT "${Header}"
        COMMAND "${HC_FXC}" /nologo /T cs_5_0 /E main /O3 /D LAYER${Layer}=1 /Vn Anime4kX2Layer${Layer} /Fh "${Header}"
            "${HC_IMAGE_UPSCALE_SOURCE}/anime4kX2.hlsl"
        DEPENDS "${HC_IMAGE_UPSCALE_SOURCE}/anime4kX2.hlsl" COMMENT "Compiling Anime4K layer ${Layer}" VERBATIM)
    list(APPEND HC_UPSCALE_HEADERS "${Header}")
    string(APPEND HC_UPSCALE_TABLE "#include \"anime4kX2Layer${Layer}.hpp\"\n")
    string(APPEND HC_UPSCALE_ITEMS "    {Anime4kX2Layer${Layer}, sizeof(Anime4kX2Layer${Layer})},\n")
endforeach()
string(APPEND HC_UPSCALE_TABLE "struct Anime4kLayer { const void* bytes_; std::size_t size_; };\ninline const Anime4kLayer Anime4kLayers[] = {\n${HC_UPSCALE_ITEMS}};\n")
file(CONFIGURE OUTPUT "${HC_UPSCALE_GENERATED}/anime4kX2Layers.hpp" CONTENT "${HC_UPSCALE_TABLE}" @ONLY)

# Downloads the engine. HyperCommander links only this part.
qt_add_library(hc_image_upscale_runtime STATIC
    "${PROJECT_SOURCE_DIR}/UniqueLibs/document/imageUpscaleRuntime.cpp" "${PROJECT_SOURCE_DIR}/UniqueLibs/document/imageUpscaleRuntime.hpp")
target_include_directories(hc_image_upscale_runtime PRIVATE "${PROJECT_SOURCE_DIR}/HyperEditor")
target_link_libraries(hc_image_upscale_runtime PUBLIC Qt6::Core Qt6::Network PRIVATE Qt6::Concurrent Qt6::ZlibPrivate)
target_compile_definitions(hc_image_upscale_runtime PRIVATE NOMINMAX)
target_compile_options(hc_image_upscale_runtime PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
# Where the tests find the same DLLs without the network.
set_property(TARGET hc_image_upscale_runtime PROPERTY HC_LIBRARY_FOLDERS "${HC_DIRECTML_ROOT}/bin/x64-win/|${HC_ONNXRUNTIME_ROOT}/runtimes/win-x64/native/|${HC_ONNXRUNTIME_CRT_ROOT}/Contents/VC/Redist/MSVC/14.44.35112/x64/Microsoft.VC143.CRT/")

function(hc_add_image_upscale Target)
    target_sources(${Target} PRIVATE
        "${PROJECT_SOURCE_DIR}/UniqueLibs/document/imageUpscaler.cpp" "${PROJECT_SOURCE_DIR}/UniqueLibs/document/imageUpscaler.hpp"
        "${PROJECT_SOURCE_DIR}/UniqueLibs/document/imageOnnx.cpp" "${PROJECT_SOURCE_DIR}/UniqueLibs/document/imageOnnx.hpp"
        "${PROJECT_SOURCE_DIR}/UniqueLibs/document/imageFill.cpp" "${PROJECT_SOURCE_DIR}/UniqueLibs/document/imageFill.hpp"
        "${PROJECT_SOURCE_DIR}/UniqueLibs/document/imageUpscaleEngine.hpp"
        "${PROJECT_SOURCE_DIR}/UniqueLibs/document/imageUpscaleAnime4k.cpp" "${PROJECT_SOURCE_DIR}/UniqueLibs/document/imageUpscaleWaifu2x.cpp"
        ${HC_UPSCALE_HEADERS})
    set_property(SOURCE "${PROJECT_SOURCE_DIR}/UniqueLibs/document/imageUpscaleAnime4k.cpp" TARGET_DIRECTORY ${Target}
        APPEND PROPERTY OBJECT_DEPENDS "${HC_UPSCALE_HEADERS}")
    target_include_directories(${Target} PRIVATE "${HC_UPSCALE_GENERATED}")
    target_include_directories(${Target} SYSTEM PRIVATE "${HC_ONNXRUNTIME_ROOT}/build/native/include" "${HC_DIRECTML_ROOT}/include")
    target_link_libraries(${Target} PUBLIC hc_image_upscale_runtime PRIVATE d3d11 dxgi)
endfunction()

# The models and the notices beside the program. Tests that render with waifu2x depend on it too.
add_custom_target(hc_image_upscale_package
    COMMAND "${CMAKE_COMMAND}" "-DROOT=${CMAKE_BINARY_DIR}/$<CONFIG>" "-DSOURCE=${HC_IMAGE_UPSCALE_SOURCE}"
        "-DONNXRUNTIME=${HC_ONNXRUNTIME_ROOT}" "-DDIRECTML=${HC_DIRECTML_ROOT}"
        -P "${CMAKE_CURRENT_LIST_DIR}/DeployImageUpscale.cmake"
    VERBATIM)
