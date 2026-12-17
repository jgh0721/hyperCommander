# Shared by deployment, inventory and the negative inventory test.
set(HC_TAG_NOTICES
    Licenses/TagLib/COPYING.MPL Licenses/TagLib/AUTHORS Licenses/TagLib/source.tar.gz
    Licenses/utfcpp/LICENSE Licenses/LibRaw/LICENSE.CDDL Licenses/LibRaw/COPYRIGHT
    Licenses/LibRaw/source.tar.gz Licenses/LibRaw/ThirdParty.txt
    Licenses/TinyEXIF/LICENSE Licenses/TinyEXIF/LICENSE.easyexif
    Licenses/MediaInfoLib/LICENSE Licenses/MediaInfoLib/ThirdParty.txt
    Licenses/ZenLib/License.txt Licenses/TagZlib/copyright
    Licenses/HyperTag/source-lock.json Licenses/HyperTag/NOTICE.txt
    Licenses/ExifTool/LICENSE Licenses/ExifTool/Licenses_Strawberry_Perl.zip
    Licenses/ExifTool/COPYING3 Licenses/ExifTool/COPYING.RUNTIME Licenses/ExifTool/COPYING.winpthreads
    Licenses/XMPToolkit/LICENSE Licenses/XMPToolkit/RSA-MD5.txt
    Licenses/Expat/expat/COPYING Licenses/HyperTag/TagXmp.cmake
    Licenses/Chromaprint/LICENSE.md Licenses/Chromaprint/source.tar.gz Licenses/HyperTag/TagChromaprint.cmake
    Licenses/KissFFT/COPYING Licenses/KissFFT/BSD-3-Clause.txt Licenses/KissFFT/source.tar.gz
    Licenses/libheif/COPYING Licenses/libheif/source.tar.gz Licenses/HyperTag/TagHeif.cmake
    Licenses/HyperTag/TagDependencies.cmake Licenses/HyperTag/TagNotices.cmake)
if(CMAKE_SCRIPT_MODE_FILE)
    foreach(Required IN LISTS HC_TAG_NOTICES)
        if(NOT EXISTS "${SOURCE}/${Required}" OR IS_DIRECTORY "${SOURCE}/${Required}")
            message(FATAL_ERROR "Required HyperTag notice is absent: ${Required}")
        endif()
        file(SIZE "${SOURCE}/${Required}" Size)
        if(NOT Size)
            message(FATAL_ERROR "Required HyperTag notice is empty: ${Required}")
        endif()
    endforeach()
endif()
