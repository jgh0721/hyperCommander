include_guard(GLOBAL)
block()
    foreach(Name IN ITEMS XMPToolkit Expat)
        string(JSON Hash GET "${TagLock}" sources ${Name} sha256)
        string(JSON Notice GET "${TagLock}" sources ${Name} notice)
        string(SUBSTRING "${Hash}" 0 12 Revision)
        set(TagSources "${CMAKE_BINARY_DIR}/tags/xmp-${Revision}")
        # Leave out the macOS framework symlinks and the Expat README alias.
        if(Name STREQUAL XMPToolkit)
            hc_tag_source(XMPToolkit PATTERNS "*/LICENSE" "*/build/XMP_BuildInfo.h" "*/public/*" "*/source/*" "*/third-party/zuid/*"
                "*/XMPCommon/*" "*/XMPCore/*")
        else()
            hc_tag_source(Expat PATTERNS "*/expat/*")
        endif()
        set(${Name}Source "${TagSources}/${Name}")
        configure_file("${TagSources}/${Name}/${Notice}" "${TagStage}/${Name}/${Notice}" COPYONLY)
        # Drop archives staged by older configurations, keeping the verified cache intact.
        file(REMOVE "${TagStage}/${Name}/source.tar.gz")
    endforeach()
    configure_file("${CMAKE_CURRENT_LIST_FILE}" "${TagStage}/HyperTag/TagXmp.cmake" COPYONLY)
    set(X "${XMPToolkitSource}")
    file(READ "${X}/third-party/zuid/interfaces/MD5.cpp" Md5)
    string(REGEX MATCH "MD5C[.]C[^*]+" Attribution "${Md5}")
    if(NOT Attribution MATCHES "RSA Data Security")
        message(FATAL_ERROR "Missing XMP Toolkit MD5 attribution")
    endif()
    file(CONFIGURE OUTPUT "${TagStage}/XMPToolkit/RSA-MD5.txt" CONTENT "${Attribution}" @ONLY NEWLINE_STYLE CRLF)

    set(CMAKE_AUTOMOC OFF)
    set(CMAKE_AUTOUIC OFF)
    set(CMAKE_AUTORCC OFF)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    set(EXPAT_MSVC_STATIC_CRT ON CACHE BOOL "" FORCE)
    set(EXPAT_SHARED_LIBS OFF CACHE BOOL "" FORCE)
    foreach(Flag IN ITEMS TOOLS EXAMPLES TESTS DOCS FUZZERS)
        set(EXPAT_BUILD_${Flag} OFF CACHE BOOL "" FORCE)
    endforeach()
    add_subdirectory("${ExpatSource}/expat" "${CMAKE_BINARY_DIR}/tags/expat-build" EXCLUDE_FROM_ALL)
    file(COPY "${ExpatSource}/expat/lib" DESTINATION "${X}/third-party/expat")
    # Only the SDK's WXMP API, without file handlers or plugins.
    file(GLOB Core "${X}/XMPCore/source/XMP*.cpp" "${X}/XMPCore/source/WXMP*.cpp"
        "${X}/XMPCore/source/*_I.cpp" "${X}/XMPCore/source/*Impl.cpp")
    file(GLOB_RECURSE Common "${X}/XMPCommon/source/*.cpp" "${X}/public/include/XMPCommon/source/*.cpp"
        "${X}/public/include/XMPCore/source/*.cpp")
    # Keep the SDK export ordinals and let the linker use our DLL name.
    file(READ "${X}/XMPCore/resource/win/XMPCore.def" Exports)
    string(REGEX REPLACE "LIBRARY[ \t]+XMPCore" "" Exports "${Exports}")
    file(CONFIGURE OUTPUT "${CMAKE_BINARY_DIR}/tags/hc-xmp.def" CONTENT "${Exports}" @ONLY NEWLINE_STYLE CRLF)
    add_library(hc-xmp SHARED tools/tag/xmp/hcXmp.cpp ${Core} ${Common} "${X}/XMPCore/source/ExpatAdapter.cpp"
        "${X}/XMPCore/source/ParseRDF.cpp" "${X}/source/UnicodeConversions.cpp" "${X}/source/XML_Node.cpp"
        "${X}/source/XMP_LibUtils.cpp" "${X}/third-party/zuid/interfaces/MD5.cpp"
        "${CMAKE_BINARY_DIR}/tags/hc-xmp.def")
    target_include_directories(hc-xmp PRIVATE "${X}" "${X}/public/include" "${X}/XMPCore/resource/win")
    target_compile_definitions(hc-xmp PRIVATE WIN_ENV=1 XMP_64=1 ENABLE_CPP_DOM_MODEL=1
        BUILDING_XMPCORE_LIB=1 BUILDING_XMPCORE_AS_DYNAMIC=1 XMP_COMPONENT_INT_NAMESPACE=AdobeXMPCore_Int
        XML_STATIC _CRT_SECURE_NO_WARNINGS)
    target_compile_options(hc-xmp PRIVATE /J /utf-8 /bigobj)
    target_link_libraries(hc-xmp PRIVATE expat rpcrt4)
    set_target_properties(hc-xmp PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tags/xmp/$<CONFIG>")
    target_link_options(hc-xmp PRIVATE "LINKER:/DEFAULTLIB:ucrt$<$<CONFIG:Debug>:d>.lib"
        "LINKER:/NODEFAULTLIB:libucrt$<$<CONFIG:Debug>:d>.lib")
endblock()
