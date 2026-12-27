#!/usr/bin/env bash
#
# fix-crt1.sh — build a clang-18 `crt1.o` and drop it into an installed
# PS5 Payload SDK.
#
# Why: the pre-built `crt1.o` in the SDK release ZIP was compiled with a
# newer clang (e.g. clang-22). On firmware 14.x its `__kernel_init` fails to
# discover the kernel offsets, so `__rtld_init` cannot resolve the GOT and the
# payload crashes before `main()` — the classic "I load the ELF and nothing
# happens" symptom on 14.20+/14.40/14.42. Building `crt1.o` from SDK source
# with clang-18 produces a much larger `__kernel_init` (≈3.8 KB) that works on
# 14.x. See ps5-payload-dev/sdk issue #96 and 0iy/ps5-14.23-build-guide.
#
# Usage:
#   ./scripts/fix-crt1.sh            # uses $PS5_PAYLOAD_SDK (or ~/ps5-payload-sdk)
#   ./scripts/fix-crt1.sh /path/to/ps5-payload-sdk
#
set -euo pipefail

# --- locate the installed SDK -------------------------------------------------
if [ "${1:-}" != "" ]; then
    PS5_PAYLOAD_SDK="$1"
else
    PS5_PAYLOAD_SDK="${PS5_PAYLOAD_SDK:-$HOME/ps5-payload-sdk}"
fi

if [ ! -d "$PS5_PAYLOAD_SDK" ]; then
    echo "error: SDK not found at '$PS5_PAYLOAD_SDK'." >&2
    echo "       Install it first, or pass the path as the first argument." >&2
    exit 1
fi
PS5_PAYLOAD_SDK="$(cd "$PS5_PAYLOAD_SDK" && pwd)"

# --- make sure a clang-18 toolchain is available ------------------------------
# We only need clang/ld.lld/llvm-ar from *some* llvm-18 installation.
if [ -z "${LLVM_CONFIG:-}" ]; then
    for cand in llvm-config-18 /opt/homebrew/opt/llvm@18/bin/llvm-config \
                /usr/lib/llvm-18/bin/llvm-config; do
        if command -v "$cand" >/dev/null 2>&1 || [ -x "$cand" ]; then
            LLVM_CONFIG="$cand"
            break
        fi
    done
fi
if [ -z "${LLVM_CONFIG:-}" ]; then
    echo "error: llvm-18 not found. Install it and/or export LLVM_CONFIG." >&2
    echo "  Debian/Ubuntu: sudo apt-get install clang-18 lld-18" >&2
    echo "  macOS (brew):  brew install llvm@18" >&2
    echo "                 export LLVM_CONFIG=/opt/homebrew/opt/llvm@18/bin/llvm-config" >&2
    exit 1
fi
export LLVM_CONFIG

echo "Using LLVM: $("$LLVM_CONFIG" --version 2>/dev/null || echo unknown) ($LLVM_CONFIG)"

# --- build crt1.o from SDK source ---------------------------------------------
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

echo "Cloning ps5-payload-dev/sdk ..."
git clone --depth 1 https://github.com/ps5-payload-dev/sdk.git "$WORK/sdk" >/dev/null 2>&1

echo "Building crt1.o ..."
make -C "$WORK/sdk/crt" install DESTDIR="$WORK/out" >/dev/null 2>&1 || true

NEW_CRT="$WORK/out/target/lib/crt1.o"
if [ ! -f "$NEW_CRT" ]; then
    echo "error: failed to build crt1.o" >&2
    exit 1
fi

# --- verify __kernel_init size ------------------------------------------------
# Good (source, clang-18) is ~3.8 KB (0xef6 = 3830). The broken release-ZIP
# crt1.o is ~2.9 KB (clang-22). Anything >= 3500 bytes is treated as good.
SIZE_DEC=""
if command -v readelf >/dev/null 2>&1; then
    hex="$(readelf -s "$NEW_CRT" 2>/dev/null | awk '$NF=="__kernel_init"{print $3}')"
    [ -n "$hex" ] && SIZE_DEC=$((16#$hex))
fi
if [ -z "$SIZE_DEC" ]; then
    # llvm-nm may not be on PATH (macOS); look it up via the LLVM bindir.
    NM="$(command -v llvm-nm 2>/dev/null || true)"
    if [ -z "$NM" ] && [ -n "${LLVM_CONFIG:-}" ]; then
        bindir="$("$LLVM_CONFIG" --bindir 2>/dev/null || true)"
        [ -x "$bindir/llvm-nm" ] && NM="$bindir/llvm-nm"
    fi
    if [ -n "$NM" ]; then
        hex="$("$NM" -S "$NEW_CRT" 2>/dev/null | awk '$NF=="__kernel_init"{print $2}')"
        [ -n "$hex" ] && SIZE_DEC=$((16#$hex))
    fi
fi

if [ -n "$SIZE_DEC" ]; then
    echo "__kernel_init size: $SIZE_DEC bytes"
    if [ "$SIZE_DEC" -lt 3500 ]; then
        echo "error: __kernel_init is too small ($SIZE_DEC bytes); this is the" >&2
        echo "       broken crt1.o that fails on firmware 14.x." >&2
        exit 1
    fi
else
    echo "warning: could not read __kernel_init size; skipping check" >&2
fi

# --- install into the SDK -----------------------------------------------------
TARGET="$PS5_PAYLOAD_SDK/target/lib/crt1.o"
echo "Installing crt1.o -> $TARGET"
cp "$NEW_CRT" "$TARGET"

echo "Done. Rebuild your payload with: make clean && make"
