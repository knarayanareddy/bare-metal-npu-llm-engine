# ufs_bench -- host build (default) and Android ARM64 cross-build.
#
#   make                                  # host binary: ./ufs_bench
#   make android NDK=$ANDROID_NDK_HOME    # Android ARM64 binary: ./ufs_bench.android
#   make clean                            # remove both
#
# The Android target requires an Android NDK (r25+; r28b recommended). The NDK host tag is
# auto-detected (linux-x86_64 / darwin-x86_64 / darwin-arm64 / windows-x86_64); override with
# HOST_TAG=... if needed.

CC ?= gcc
CFLAGS ?= -O2 -Wall -Wextra -Wpedantic -Werror
ANDROID_API ?= 24

all: ufs_bench

ufs_bench: ufs_bench.c
	$(CC) $(CFLAGS) -pthread -o $@ $<

# --- Android ARM64 cross-build -------------------------------------------------
NDK ?= $(ANDROID_NDK_HOME)

# NDK host toolchain directory (linux-x86_64 / darwin-x86_64 / darwin-arm64 / windows-x86_64).
# Written without parentheses: make's $(shell ...) stops at the first ')'.
HOST_TAG ?= $(shell uname -s | awk '{ if ($$1 == "Linux") print "linux-x86_64"; else if ($$1 == "Darwin") print "darwin-x86_64"; else print "windows-x86_64" }')

ANDROID_CC := $(NDK)/toolchains/llvm/prebuilt/$(HOST_TAG)/bin/aarch64-linux-android$(ANDROID_API)-clang

android: check-ndk
	$(ANDROID_CC) -O2 -Wall -Wextra -pthread -o ufs_bench.android ufs_bench.c
	@echo "built ufs_bench.android (Android ARM64, API $(ANDROID_API))"

check-ndk:
	@if [ -z "$(NDK)" ]; then \
	  echo "error: NDK not set. Use: make android NDK=/path/to/android-ndk (or export ANDROID_NDK_HOME)"; exit 1; \
	fi
	@if [ ! -d "$(NDK)/toolchains/llvm/prebuilt/$(HOST_TAG)" ]; then \
	  echo "error: NDK host toolchain not found at $(NDK)/toolchains/llvm/prebuilt/$(HOST_TAG)"; \
	  echo "       (NDK='$(NDK)', host tag '$(HOST_TAG)'; override with HOST_TAG=...)"; exit 1; \
	fi

clean:
	rm -f ufs_bench ufs_bench.android

.PHONY: all android check-ndk clean
