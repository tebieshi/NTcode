BUILD_DIR ?= build
CMAKE_BUILD_TYPE ?= Release
TOOLCHAIN := cmake/toolchain-win2k-i686.cmake
JOBS ?= $(shell sysctl -n hw.ncpu 2>/dev/null || nproc 2>/dev/null || echo 4)

.PHONY: all deps ca-bundle configure build check clean

all: build check

deps:
	./scripts/fetch_deps.sh

ca-bundle:
	python3 scripts/gen_ca_bundle.py

configure: src/net/ca_bundle_data.c
	cmake -S . -B $(BUILD_DIR) \
		-DCMAKE_TOOLCHAIN_FILE=$(TOOLCHAIN) \
		-DCMAKE_BUILD_TYPE=$(CMAKE_BUILD_TYPE)

build: configure
	cmake --build $(BUILD_DIR) -j$(JOBS)

check:
	python3 scripts/check_win2k_imports.py $(BUILD_DIR)/ntcode.exe

clean:
	rm -rf $(BUILD_DIR)
