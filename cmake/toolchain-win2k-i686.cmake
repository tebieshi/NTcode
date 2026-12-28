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
# -mcrtdll=msvcrt-os avoids UCRT (api-ms-win-crt-*-l1-1-0.dll).
# -no-pthread avoids libwinpthread-1.dll.
# -D_USE_32BIT_TIME_T avoids _time64/_gmtime64/_fstat64 missing in Win2K msvcrt.dll.
set(NT5_COMMON_FLAGS "-mcrtdll=msvcrt-os -no-pthread -march=pentiumpro -D_WIN32_WINNT=0x0500 -DWINVER=0x0500 -U__MSVCRT_VERSION__ -D__MSVCRT_VERSION__=0x0600 -D_USE_32BIT_TIME_T")

set(CMAKE_C_FLAGS_INIT   "${NT5_COMMON_FLAGS}")
set(CMAKE_CXX_FLAGS_INIT "${NT5_COMMON_FLAGS}")

set(NT5_LINK_FLAGS "-mcrtdll=msvcrt-os -no-pthread -static-libgcc -static-libstdc++ -Wl,--subsystem,console:5.0")
set(CMAKE_EXE_LINKER_FLAGS_INIT "${NT5_LINK_FLAGS}")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "${NT5_LINK_FLAGS}")

set(CMAKE_FIND_ROOT_PATH /opt/homebrew/opt/mingw-w64/toolchain-i686/i686-w64-mingw32)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
