include_guard(GLOBAL)
# AI upscaling of the image viewer: Anime4K runs as Direct3D 11 compute shaders built into the program,
# waifu2x runs on ONNX Runtime with DirectML. Both archives are pinned by hash.
set(HC_IMAGE_UPSCALE_DEPS "${PROJECT_SOURCE_DIR}/_build/image-upscale-deps" CACHE PATH "ONNX Runtime and DirectML archive cache")
option(HC_IMAGE_UPSCALE_OFFLINE "Require cached ONNX Runtime and DirectML archives" OFF)
set(HC_IMAGE_UPSCALE_SOURCE "${PROJECT_SOURCE_DIR}/externalLibs/imageUpscale")

function(hc_image_upscale_archive Name Version Hash Result)
    string(TOLOWER "${Name}.${Version}" File)
    string(TOLOWER "${Name}" Id)
    set(Archive "${HC_IMAGE_UPSCALE_DEPS}/${File}.nupkg")
    file(MAKE_DIRECTORY "${HC_IMAGE_UPSCALE_DEPS}")
    file(LOCK "${Archive}.lock" GUARD FUNCTION TIMEOUT 300)
    if(NOT EXISTS "${Archive}")
        if(HC_IMAGE_UPSCALE_OFFLINE)
            message(FATAL_ERROR "Missing ${Archive}")
        endif()
        file(DOWNLOAD "https://api.nuget.org/v3-flatcontainer/${Id}/${Version}/${File}.nupkg"
            "${Archive}.part" EXPECTED_HASH "SHA256=${Hash}" TLS_VERIFY ON)
        file(RENAME "${Archive}.part" "${Archive}")
    endif()
    file(SHA256 "${Archive}" Actual)
    if(NOT Actual STREQUAL Hash)
        message(FATAL_ERROR "${File} archive checksum mismatch")
    endif()
    set(Root "${CMAKE_BINARY_DIR}/image-upscale/${File}")
    if(NOT EXISTS "${Root}/${Hash}.stamp")
        file(ARCHIVE_EXTRACT INPUT "${Archive}" DESTINATION "${Root}" PATTERNS ${ARGN})
        file(TOUCH "${Root}/${Hash}.stamp")
    endif()
    set(${Result} "${Root}" PARENT_SCOPE)
endfunction()

hc_image_upscale_archive(Microsoft.ML.OnnxRuntime.DirectML 1.24.4
    57e9f11b73437bef7a309496135d4c1f96b1a8e9ddba60013fa27bfc1d788681 HC_ONNXRUNTIME_ROOT
    "build/native/include/*" "runtimes/win-x64/native/onnxruntime.dll" "LICENSE" "ThirdPartyNotices.txt")
hc_image_upscale_archive(Microsoft.AI.DirectML 1.15.4
    4e7cb7ddce8cf837a7a75dc029209b520ca0101470fcdf275c1f49736a3615b9 HC_DIRECTML_ROOT
    "include/*" "bin/x64-win/DirectML.dll" "LICENSE.txt" "LICENSE-CODE.txt" "ThirdPartyNotices.txt")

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

function(hc_add_image_upscale Target)
    target_sources(${Target} PRIVATE
        "${PROJECT_SOURCE_DIR}/UniqueLibs/document/imageUpscaler.cpp" "${PROJECT_SOURCE_DIR}/UniqueLibs/document/imageUpscaler.hpp"
        "${PROJECT_SOURCE_DIR}/UniqueLibs/document/imageUpscaleEngine.hpp"
        "${PROJECT_SOURCE_DIR}/UniqueLibs/document/imageUpscaleAnime4k.cpp" "${PROJECT_SOURCE_DIR}/UniqueLibs/document/imageUpscaleWaifu2x.cpp"
        ${HC_UPSCALE_HEADERS})
    set_property(SOURCE "${PROJECT_SOURCE_DIR}/UniqueLibs/document/imageUpscaleAnime4k.cpp" TARGET_DIRECTORY ${Target}
        APPEND PROPERTY OBJECT_DEPENDS "${HC_UPSCALE_HEADERS}")
    target_include_directories(${Target} PRIVATE "${HC_UPSCALE_GENERATED}")
    target_include_directories(${Target} SYSTEM PRIVATE "${HC_ONNXRUNTIME_ROOT}/build/native/include" "${HC_DIRECTML_ROOT}/include")
    target_link_libraries(${Target} PRIVATE d3d11 dxgi)
endfunction()

# Libs/onnxruntime and its notices beside the program. Tests that render with waifu2x depend on it too.
add_custom_target(hc_image_upscale_package
    COMMAND "${CMAKE_COMMAND}" "-DROOT=${CMAKE_BINARY_DIR}/$<CONFIG>" "-DSOURCE=${HC_IMAGE_UPSCALE_SOURCE}"
        "-DONNXRUNTIME=${HC_ONNXRUNTIME_ROOT}" "-DDIRECTML=${HC_DIRECTML_ROOT}" ${HC_PACKAGE_SIGN_ARGS}
        -P "${CMAKE_CURRENT_LIST_DIR}/DeployImageUpscale.cmake"
    VERBATIM)
