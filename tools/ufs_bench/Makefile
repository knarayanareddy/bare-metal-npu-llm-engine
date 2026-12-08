CC ?= gcc
CFLAGS ?= -O2 -Wall -Wextra -Wpedantic -Werror

all: ufs_bench

ufs_bench: ufs_bench.c
	$(CC) $(CFLAGS) -pthread -o $@ $<

# Android NDK cross-build (used by run_ufs_bench.sh):
#   make android NDK=/path/to/android-ndk-r28b
android:
	$(NDK)/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android31-clang \
		-O2 -Wall -Wextra -pthread -o ufs_bench.android ufs_bench.c

clean:
	rm -f ufs_bench ufs_bench.android

.PHONY: android clean
