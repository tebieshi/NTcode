#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
TP_DIR="$ROOT_DIR/third_party"
DL_DIR="$TP_DIR/_downloads"

mkdir -p "$TP_DIR" "$DL_DIR"

# Pinned dependency versions
YYJSON_VER="0.10.0"
SQLITE_AMALG="sqlite-amalgamation-3490100"
SQLITE_YEAR="2025"
PCRE2_VER="10.45"
MBEDTLS_VER="3.6.8"
DEJAVU_VER="2.37"

fetch() {
    local url="$1"
    local out="$2"
    if [[ ! -f "$out" ]]; then
        echo "Downloading $(basename "$out")..."
        curl -fL --retry 3 --retry-delay 2 -o "$out.part" "$url"
        mv "$out.part" "$out"
    else
        echo "Cached $(basename "$out")"
    fi
}

# 1. yyjson (only yyjson.h and yyjson.c needed)
if [[ ! -f "$TP_DIR/yyjson/yyjson.c" ]]; then
    TAR="$DL_DIR/yyjson-${YYJSON_VER}.tar.gz"
    fetch "https://github.com/ibireme/yyjson/archive/refs/tags/${YYJSON_VER}.tar.gz" "$TAR"
    mkdir -p "$TP_DIR/yyjson"
    tar -xzf "$TAR" -C "$TP_DIR/yyjson" --strip-components=2 \
        "yyjson-${YYJSON_VER}/src/yyjson.h" "yyjson-${YYJSON_VER}/src/yyjson.c"
    echo "Extracted yyjson ${YYJSON_VER}"
else
    echo "yyjson already present"
fi

# 2. SQLite3 amalgamation
if [[ ! -f "$TP_DIR/sqlite3/sqlite3.c" ]]; then
    ZIP="$DL_DIR/${SQLITE_AMALG}.zip"
    fetch "https://www.sqlite.org/${SQLITE_YEAR}/${SQLITE_AMALG}.zip" "$ZIP"
    rm -rf "$TP_DIR/sqlite3"
    mkdir -p "$TP_DIR/sqlite3"
    unzip -q -j "$ZIP" "${SQLITE_AMALG}/sqlite3.c" "${SQLITE_AMALG}/sqlite3.h" -d "$TP_DIR/sqlite3"
    echo "Extracted ${SQLITE_AMALG}"
else
    echo "sqlite3 already present"
fi

# 3. PCRE2
if [[ ! -f "$TP_DIR/pcre2/CMakeLists.txt" ]]; then
    TAR="$DL_DIR/pcre2-${PCRE2_VER}.tar.gz"
    fetch "https://github.com/PCRE2Project/pcre2/releases/download/pcre2-${PCRE2_VER}/pcre2-${PCRE2_VER}.tar.gz" "$TAR"
    rm -rf "$TP_DIR/pcre2"
    mkdir -p "$TP_DIR/pcre2"
    tar -xzf "$TAR" -C "$TP_DIR/pcre2" --strip-components=1
    echo "Extracted PCRE2 ${PCRE2_VER}"
else
    echo "pcre2 already present"
fi

# 4. mbedTLS 3.6 LTS (official release tarball with pre-generated files)
if [[ ! -f "$TP_DIR/mbedtls/CMakeLists.txt" ]] || [[ "$(cat "$TP_DIR/mbedtls/.ntcode-version" 2>/dev/null || true)" != "$MBEDTLS_VER" ]]; then
    TAR="$DL_DIR/mbedtls-${MBEDTLS_VER}.tar.bz2"
    fetch "https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-${MBEDTLS_VER}/mbedtls-${MBEDTLS_VER}.tar.bz2" "$TAR"
    rm -rf "$TP_DIR/mbedtls"
    mkdir -p "$TP_DIR/mbedtls"
    tar -xjf "$TAR" -C "$TP_DIR/mbedtls" --strip-components=1
    printf '%s\n' "$MBEDTLS_VER" > "$TP_DIR/mbedtls/.ntcode-version"
    echo "Extracted mbedTLS ${MBEDTLS_VER}"
else
    echo "mbedtls ${MBEDTLS_VER} already present"
fi

# 5. stb_image_write.h & stb_image.h (public-domain single-header PNG/BMP/JPEG codec)
if [[ ! -f "$TP_DIR/stb/stb_image_write.h" ]]; then
    mkdir -p "$TP_DIR/stb"
    fetch "https://raw.githubusercontent.com/nothings/stb/master/stb_image_write.h" "$TP_DIR/stb/stb_image_write.h"
    echo "Fetched stb_image_write.h"
else
    echo "stb_image_write.h already present"
fi
if [[ ! -f "$TP_DIR/stb/stb_image.h" ]]; then
    mkdir -p "$TP_DIR/stb"
    fetch "https://raw.githubusercontent.com/nothings/stb/master/stb_image.h" "$TP_DIR/stb/stb_image.h"
    echo "Fetched stb_image.h"
else
    echo "stb_image.h already present"
fi

# 6. DejaVu Sans (hinted BMP symbol fallback font for Win2K/XP RichEdit)
if [[ ! -f "$TP_DIR/fonts/DejaVuSans.ttf" ]]; then
    TAR="$DL_DIR/dejavu-fonts-ttf-${DEJAVU_VER}.tar.bz2"
    fetch "https://github.com/dejavu-fonts/dejavu-fonts/releases/download/version_2_37/dejavu-fonts-ttf-${DEJAVU_VER}.tar.bz2" "$TAR"
    mkdir -p "$TP_DIR/fonts"
    tar -xjf "$TAR" -C "$TP_DIR/fonts" --strip-components=2 \
        "dejavu-fonts-ttf-${DEJAVU_VER}/ttf/DejaVuSans.ttf"
    tar -xjf "$TAR" -C "$TP_DIR/fonts" --strip-components=1 \
        "dejavu-fonts-ttf-${DEJAVU_VER}/LICENSE"
    echo "Extracted DejaVuSans.ttf (${DEJAVU_VER})"
else
    echo "DejaVuSans.ttf already present"
fi

echo "All dependencies ready in $TP_DIR"
