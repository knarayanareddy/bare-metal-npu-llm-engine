#!/usr/bin/env python3
"""Fail if any tracked file is an ELF binary (repo hygiene; runs in CI and reproduce.sh).

Checked-in build artifacts break platforms and reviews: the P1 review caught a tracked
x86 ufs_bench binary. Binaries are built locally and stay gitignored.
"""
import subprocess
import sys


def main() -> int:
    files = subprocess.run(["git", "ls-files", "-z"], capture_output=True, text=True, check=True).stdout.split("\0")
    bad = []
    for f in files:
        if not f:
            continue
        try:
            with open(f, "rb") as fh:
                if fh.read(4) == b"\x7fELF":
                    bad.append(f)
        except (OSError, IsADirectoryError):
            continue
    if bad:
        print("error: tracked ELF binaries found (untrack + gitignore them):", file=sys.stderr)
        for f in bad:
            print(f"  {f}", file=sys.stderr)
        return 1
    print(f"ok: no tracked ELF binaries among {len([f for f in files if f])} files")
    return 0


if __name__ == "__main__":
    sys.exit(main())
