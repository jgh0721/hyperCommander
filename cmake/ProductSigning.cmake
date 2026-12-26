# Also included by package scripts. Signing happens before their hashes become native pins.
# A second argument names the file inside the product, for the vendor files the signing policy lets us sign again.
function(hc_sign_packaged_file Path)
    if(NOT HC_SIGNING_SCRIPT OR NOT CONFIG STREQUAL "Release")
        return()
    endif()
    set(Relative "")
    if(ARGC GREATER 1)
        set(Relative -RelativePath "${ARGV1}")
    endif()
    execute_process(COMMAND powershell -NoProfile -ExecutionPolicy Bypass
        -File "${HC_SIGNING_SCRIPT}" -Path "${Path}" ${Relative} -CacheRoot "${HC_SIGNING_CACHE}"
        RESULT_VARIABLE RESULT)
    if(NOT RESULT EQUAL 0)
        message(FATAL_ERROR "Product code signing failed: ${Path}")
    endif()
endfunction()
