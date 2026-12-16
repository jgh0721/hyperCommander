cmake_minimum_required(VERSION 4.2)
project(HyperTagOptional LANGUAGES C CXX)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
add_link_options(/NODEFAULTLIB:libucrt.lib /DEFAULTLIB:ucrt.lib)
if(COMPONENT STREQUAL "Chromaprint")
    set(FFT_LIB kissfft CACHE STRING "" FORCE)
    set(KISSFFT_SOURCE_DIR "${SOURCES}/KissFFT" CACHE PATH "" FORCE)
    set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(BUILD_TOOLS OFF CACHE BOOL "" FORCE)
    set(BUILD_SHARED_LIBS ON CACHE BOOL "" FORCE)
    set(CMAKE_DISABLE_FIND_PACKAGE_FFmpeg ON)
    add_subdirectory("${SOURCES}/Chromaprint" chroma)
    if(NOT FFT_LIB STREQUAL "kissfft")
        message(FATAL_ERROR "Only the locked KissFFT backend is supported")
    endif()
elseif(COMPONENT STREQUAL "XMPToolkit")
    set(EXPAT_MSVC_STATIC_CRT ON CACHE BOOL "" FORCE)
    set(EXPAT_SHARED_LIBS OFF CACHE BOOL "" FORCE)
    foreach(Flag IN ITEMS TOOLS EXAMPLES TESTS DOCS FUZZERS)
        set(EXPAT_BUILD_${Flag} OFF CACHE BOOL "" FORCE)
    endforeach()
    add_subdirectory("${SOURCES}/Expat/expat" xml EXCLUDE_FROM_ALL)
    set(X "${SOURCES}/XMPToolkit")
    file(COPY "${SOURCES}/Expat/expat/lib" DESTINATION "${X}/third-party/expat")
    # Build the SDK's own WXMP C entry points. No file handlers or plugins.
    file(GLOB Core "${X}/XMPCore/source/XMP*.cpp" "${X}/XMPCore/source/WXMP*.cpp"
        "${X}/XMPCore/source/*_I.cpp" "${X}/XMPCore/source/*Impl.cpp")
    file(GLOB_RECURSE Common "${X}/XMPCommon/source/*.cpp" "${X}/public/include/XMPCommon/source/*.cpp"
        "${X}/public/include/XMPCore/source/*.cpp")
    add_library(hc-xmp SHARED hcXmp.cpp ${Core} ${Common} "${X}/XMPCore/source/ExpatAdapter.cpp"
        "${X}/XMPCore/source/ParseRDF.cpp" "${X}/source/UnicodeConversions.cpp" "${X}/source/XML_Node.cpp"
        "${X}/source/XMP_LibUtils.cpp" "${X}/third-party/zuid/interfaces/MD5.cpp"
        "${X}/XMPCore/resource/win/XMPCore.def")
    target_include_directories(hc-xmp PRIVATE "${X}" "${X}/public/include" "${X}/XMPCore/resource/win")
    target_compile_definitions(hc-xmp PRIVATE WIN_ENV=1 XMP_64=1 ENABLE_CPP_DOM_MODEL=1
        BUILDING_XMPCORE_LIB=1 BUILDING_XMPCORE_AS_DYNAMIC=1 XMP_COMPONENT_INT_NAMESPACE=AdobeXMPCore_Int
        XML_STATIC _CRT_SECURE_NO_WARNINGS)
    target_compile_options(hc-xmp PRIVATE /J /utf-8 /bigobj)
    target_link_libraries(hc-xmp PRIVATE expat rpcrt4)
else()
    message(FATAL_ERROR "Unknown optional component")
endif()
