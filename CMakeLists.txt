cmake_minimum_required(VERSION 3.16)
project(ntcode VERSION 1.12.1 LANGUAGES C CXX)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)

# NT 5.0 target defines (_WIN32_WINNT, WINVER, __MSVCRT_VERSION__, _USE_32BIT_TIME_T)
# are set in cmake/toolchain-win2k-i686.cmake to avoid duplicate macro warnings under -Werror.
add_compile_definitions(
    WIN32_LEAN_AND_MEAN
)

set(TP_DIR "${CMAKE_SOURCE_DIR}/third_party")

# --- Verify vendored dependencies exist ---
foreach(req
    "${TP_DIR}/yyjson/yyjson.c"
    "${TP_DIR}/sqlite3/sqlite3.c"
    "${TP_DIR}/pcre2/CMakeLists.txt"
    "${TP_DIR}/mbedtls/CMakeLists.txt"
    "${TP_DIR}/stb/stb_image_write.h"
    "${TP_DIR}/stb/stb_image.h"
    "${TP_DIR}/fonts/DejaVuSans.ttf"
    "${CMAKE_SOURCE_DIR}/src/net/ca_bundle_data.c"
)
    if(NOT EXISTS "${req}")
        message(FATAL_ERROR "Missing ${req}. Run 'make deps && make ca-bundle' first.")
    endif()
endforeach()

# --- yyjson (static) ---
add_library(yyjson STATIC
    "${TP_DIR}/yyjson/yyjson.c"
)
target_include_directories(yyjson PUBLIC "${TP_DIR}/yyjson")

# --- sqlite3 (static amalgamation, Win2K-safe) ---
add_library(sqlite3_static STATIC
    "${TP_DIR}/sqlite3/sqlite3.c"
)
target_include_directories(sqlite3_static PUBLIC "${TP_DIR}/sqlite3")
target_compile_definitions(sqlite3_static PRIVATE
    SQLITE_THREADSAFE=1
    SQLITE_OMIT_LOAD_EXTENSION=1
    SQLITE_OMIT_SHARED_CACHE=1
    SQLITE_WIN32_MALLOC=0
    SQLITE_DEFAULT_MEMSTATUS=0
    SQLITE_ENABLE_FTS5=1
    SQLITE_DQS=0
)

# --- PCRE2 (static 8-bit, no JIT) ---
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(PCRE2_BUILD_PCRE2_8 ON CACHE BOOL "" FORCE)
set(PCRE2_BUILD_PCRE2_16 OFF CACHE BOOL "" FORCE)
set(PCRE2_BUILD_PCRE2_32 OFF CACHE BOOL "" FORCE)
set(PCRE2_SUPPORT_JIT OFF CACHE BOOL "" FORCE)
set(PCRE2_SUPPORT_UNICODE ON CACHE BOOL "" FORCE)
set(PCRE2_BUILD_PCRE2GREP OFF CACHE BOOL "" FORCE)
set(PCRE2_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(PCRE2_INSTALL_C_TARGETS OFF CACHE BOOL "" FORCE)
set(PCRE2_STATIC_PIC OFF CACHE BOOL "" FORCE)
add_subdirectory("${TP_DIR}/pcre2" "${CMAKE_BINARY_DIR}/pcre2" EXCLUDE_FROM_ALL)

# --- mbedTLS 3.6 LTS (static, custom Win2K-safe config) ---
set(ENABLE_TESTING OFF CACHE BOOL "" FORCE)
set(ENABLE_PROGRAMS OFF CACHE BOOL "" FORCE)
set(MBEDTLS_FATAL_WARNINGS OFF CACHE BOOL "" FORCE)
set(USE_STATIC_MBEDTLS_LIBRARY ON CACHE BOOL "" FORCE)
set(USE_SHARED_MBEDTLS_LIBRARY OFF CACHE BOOL "" FORCE)
set(DISABLE_PACKAGE_CONFIG_AND_INSTALL ON CACHE BOOL "" FORCE)
set(MBEDTLS_CONFIG_FILE "${CMAKE_SOURCE_DIR}/src/net/mbedtls_config_ntcode.h")
add_compile_definitions(MBEDTLS_CONFIG_FILE="${MBEDTLS_CONFIG_FILE}")
add_subdirectory("${TP_DIR}/mbedtls" "${CMAKE_BINARY_DIR}/mbedtls" EXCLUDE_FROM_ALL)
remove_definitions(-DMBEDTLS_CONFIG_FILE="${MBEDTLS_CONFIG_FILE}")

# --- ntcode executable ---
add_executable(ntcode
    src/main.c
    src/platform/utf.c
    src/platform/os_caps.c
    src/platform/console_ui.c
    src/platform/win32_gui.c
    src/platform/win32_help.c
    src/platform/win32_imgview.c
    src/platform/win32_riched_img.cpp
    src/platform/install_helper.cpp
    assets/ntcode.rc
    src/net/tls_sock.c
    src/net/tls_proxy.c
    src/net/http_sse.c
    src/net/llm_client.c
    src/net/mcp_client.c
    src/net/ca_bundle_data.c
    src/core/strbuf.c
    src/core/sec.c
    src/core/config.c
    src/core/diff.c
    src/core/md_lite.c
    src/core/skills.c
    src/core/store.c
    src/core/embed.c
    src/core/memory.c
    src/core/policy.c
    src/core/judge.c
    src/core/bg_tasks.c
    src/core/zip_util.c
    src/core/subagent.c
    src/core/tools_dispatch.c
    src/core/agent_loop.c
    src/tools/fs_tools.c
    src/tools/proc_tools.c
    src/tools/os_tools.c
    src/tools/wmi_query.cpp
    src/tools/win32_ui.c
    src/tools/com_tools.cpp
    src/tools/a11y_tools.cpp
    src/tools/vision_tools.c
    src/applets/applets.c
)

set_source_files_properties(src/tools/wmi_query.cpp src/tools/com_tools.cpp src/tools/a11y_tools.cpp src/platform/install_helper.cpp src/platform/win32_riched_img.cpp PROPERTIES
    COMPILE_OPTIONS "-fno-exceptions;-fno-rtti;-nostdinc++"
)

find_package(Python3 COMPONENTS Interpreter REQUIRED)

# Build embedded compiled HTML Help (.chm) before compiling assets/ntcode.rc
set(NTCODE_CHM "${CMAKE_BINARY_DIR}/ntcode.chm")
file(GLOB NTCODE_HELP_FILES "${CMAKE_SOURCE_DIR}/docs/help/*")
add_custom_command(OUTPUT "${NTCODE_CHM}"
    COMMAND ${Python3_EXECUTABLE} "${CMAKE_SOURCE_DIR}/scripts/gen_chm.py"
            --src "${CMAKE_SOURCE_DIR}/docs/help"
            --out "${NTCODE_CHM}"
            --verify
    DEPENDS "${CMAKE_SOURCE_DIR}/scripts/gen_chm.py" ${NTCODE_HELP_FILES}
    COMMENT "Generating and verifying embedded ntcode.chm..."
)
set_source_files_properties(assets/ntcode.rc PROPERTIES
    OBJECT_DEPENDS "${NTCODE_CHM}"
)

target_include_directories(ntcode PRIVATE
    src
    "${TP_DIR}/pcre2/src"
    "${TP_DIR}/stb"
    "${TP_DIR}/fonts"
    "${CMAKE_BINARY_DIR}"
    "${CMAKE_BINARY_DIR}/pcre2"
)

target_compile_definitions(ntcode PRIVATE
    PCRE2_STATIC
    PCRE2_CODE_UNIT_WIDTH=8
    MBEDTLS_CONFIG_FILE="${MBEDTLS_CONFIG_FILE}"
)

target_compile_options(ntcode PRIVATE
    -Wall -Wextra $<$<COMPILE_LANGUAGE:C>:-Werror=implicit-function-declaration>
)

target_link_libraries(ntcode PRIVATE
    mbedtls
    mbedx509
    mbedcrypto
    pcre2-8-static
    yyjson
    sqlite3_static
    ws2_32
    advapi32
    user32
    shell32
    ole32
    oleaut32
    wbemuuid
    uuid
    gdi32
    comctl32
)

target_link_options(ntcode PRIVATE
    -static-libgcc
    -Wl,--subsystem,console:5.0
    -s
)

# Ensure post-build PE Win2K import gate runs on every build
add_custom_command(TARGET ntcode POST_BUILD
    COMMAND ${Python3_EXECUTABLE} "${CMAKE_SOURCE_DIR}/scripts/check_win2k_imports.py" "$<TARGET_FILE:ntcode>"
    COMMENT "Checking NT 5.0 (Windows 2000 SP4) PE import table gate..."
    VERBATIM
)
