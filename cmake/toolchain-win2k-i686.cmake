# CMake toolchain for cross-compiling NTcode to 32-bit Windows 2000 SP4 (NT 5.0)
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR i686)

set(MINGW_PREFIX i686-w64-mingw32)

set(CMAKE_C_COMPILER   ${MINGW_PREFIX}-gcc)
set(CMAKE_CXX_COMPILER ${MINGW_PREFIX}-g++)
set(CMAKE_RC_COMPILER  ${MINGW_PREFIX}-windres)
set(CMAKE_AR           ${MINGW_PREFIX}-ar)
set(CMAKE_RANLIB       ${MINGW_PREFIX}-ranlib)

# Target NT 5.0 (Windows 2000 SP4) with stock msvcrt.dll and Pentium Pro ISA (no SSE/SSE2).
# -mcrtdll=msvcrt-os avoids UCRT (api-ms-win-crt-*-l1-1-0.dll) when supported by GCC.
# -no-pthread avoids libwinpthread-1.dll when supported by GCC.
# -D_USE_32BIT_TIME_T avoids _time64/_gmtime64/_fstat64 missing in Win2K msvcrt.dll.
set(NT5_OPT_FLAGS "")
execute_process(
    COMMAND ${CMAKE_C_COMPILER} -dumpspecs
    OUTPUT_VARIABLE _MINGW_SPECS
    ERROR_QUIET
    RESULT_VARIABLE _SPECS_RC
)
if(_SPECS_RC EQUAL 0 AND _MINGW_SPECS MATCHES "mcrtdll")
    list(APPEND NT5_OPT_FLAGS "-mcrtdll=msvcrt-os")
endif()

execute_process(
    COMMAND ${CMAKE_C_COMPILER} -no-pthread -E -x c /dev/null
    OUTPUT_QUIET
    ERROR_QUIET
    RESULT_VARIABLE _NOPTHREAD_RC
)
if(_NOPTHREAD_RC EQUAL 0)
    list(APPEND NT5_OPT_FLAGS "-no-pthread")
endif()
string(REPLACE ";" " " NT5_OPT_FLAGS_STR "${NT5_OPT_FLAGS}")

set(NT5_COMMON_FLAGS "${NT5_OPT_FLAGS_STR} -march=pentiumpro -D_WIN32_WINNT=0x0500 -DWINVER=0x0500 -U__MSVCRT_VERSION__ -D__MSVCRT_VERSION__=0x0600 -D_USE_32BIT_TIME_T")

set(CMAKE_C_FLAGS_INIT   "${NT5_COMMON_FLAGS}")
set(CMAKE_CXX_FLAGS_INIT "${NT5_COMMON_FLAGS}")

set(NT5_LINK_FLAGS "${NT5_OPT_FLAGS_STR} -static-libgcc -static-libstdc++ -Wl,--subsystem,console:5.0")
set(CMAKE_EXE_LINKER_FLAGS_INIT "${NT5_LINK_FLAGS}")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "${NT5_LINK_FLAGS}")

if(NOT MINGW_SYSROOT AND DEFINED ENV{MINGW_SYSROOT} AND NOT "$ENV{MINGW_SYSROOT}" STREQUAL "")
    set(MINGW_SYSROOT "$ENV{MINGW_SYSROOT}")
endif()
if(NOT MINGW_SYSROOT)
    execute_process(
        COMMAND ${CMAKE_C_COMPILER} -print-sysroot
        OUTPUT_VARIABLE _MINGW_PRINT_SYSROOT
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET
        RESULT_VARIABLE _SYSROOT_RC
    )
    if(_SYSROOT_RC EQUAL 0 AND _MINGW_PRINT_SYSROOT AND NOT "${_MINGW_PRINT_SYSROOT}" STREQUAL "/")
        if(EXISTS "${_MINGW_PRINT_SYSROOT}/${MINGW_PREFIX}/include")
            set(MINGW_SYSROOT "${_MINGW_PRINT_SYSROOT}/${MINGW_PREFIX}")
        elseif(EXISTS "${_MINGW_PRINT_SYSROOT}/include")
            set(MINGW_SYSROOT "${_MINGW_PRINT_SYSROOT}")
        endif()
    endif()
endif()
if(NOT MINGW_SYSROOT)
    foreach(_cand
        /usr/i686-w64-mingw32
        /opt/homebrew/opt/mingw-w64/toolchain-i686/i686-w64-mingw32
        /usr/local/opt/mingw-w64/toolchain-i686/i686-w64-mingw32
    )
        if(EXISTS "${_cand}")
            set(MINGW_SYSROOT "${_cand}")
            break()
        endif()
    endforeach()
endif()
if(MINGW_SYSROOT)
    set(CMAKE_FIND_ROOT_PATH "${MINGW_SYSROOT}")
endif()
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
