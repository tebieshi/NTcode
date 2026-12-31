CC ?= cc
BUILD_DIR ?= build
CMAKE_BUILD_TYPE ?= Release
TOOLCHAIN := cmake/toolchain-win2k-i686.cmake
JOBS ?= $(shell sysctl -n hw.ncpu 2>/dev/null || nproc 2>/dev/null || echo 4)

.PHONY: all deps ca-bundle chm configure build check test-host clean

all: build check

deps:
	./scripts/fetch_deps.sh

ca-bundle: src/net/ca_bundle_data.c

chm:
	python3 scripts/gen_chm.py --src docs/help --out $(BUILD_DIR)/ntcode.chm --verify

src/net/ca_bundle_data.c: scripts/gen_ca_bundle.py
	python3 scripts/gen_ca_bundle.py

configure: src/net/ca_bundle_data.c
	cmake -S . -B $(BUILD_DIR) \
		-DCMAKE_TOOLCHAIN_FILE=$(TOOLCHAIN) \
		-DCMAKE_BUILD_TYPE=$(CMAKE_BUILD_TYPE)

build: configure
	cmake --build $(BUILD_DIR) -j$(JOBS)

check:
	python3 scripts/check_win2k_imports.py $(BUILD_DIR)/ntcode.exe

test-host:
	mkdir -p $(BUILD_DIR)
	$(CC) -std=c99 -O2 -Wall -Wextra -Werror=implicit-function-declaration \
		-Isrc -Ithird_party/yyjson -Ithird_party/sqlite3 -Ithird_party/stb \
		-DSQLITE_THREADSAFE=1 -DSQLITE_OMIT_LOAD_EXTENSION=1 -DSQLITE_ENABLE_FTS5=1 \
		tests/test_m1_host.c tests/stb_zlib_host.c \
		src/core/strbuf.c src/core/sec.c src/core/config.c src/core/diff.c src/core/md_lite.c src/core/skills.c src/core/store.c src/core/embed.c src/core/memory.c src/core/policy.c src/core/judge.c src/core/bg_tasks.c src/core/zip_util.c \
		src/net/http_sse.c src/net/llm_client.c src/net/mcp_client.c src/net/tls_proxy.c \
		third_party/yyjson/yyjson.c third_party/sqlite3/sqlite3.c \
		-o $(BUILD_DIR)/test_m1_host -lm
	./$(BUILD_DIR)/test_m1_host

clean:
	rm -rf $(BUILD_DIR)
