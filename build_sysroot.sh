#!/usr/bin/env bash
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
LINUX_DIR="$REPO_ROOT/linux"
SDK_TMP_DIR="$LINUX_DIR/build/sdk-install"
SYSROOT_OUT="$REPO_ROOT/sysroot"
ARCHIVE_FILE="$REPO_ROOT/sysroot.tar.gz"

if ! command -v petalinux-build >/dev/null 2>&1; then
    PETALINUX_SETTINGS="${PETALINUX_SETTINGS:-/opt/pkg/petalinux/settings.sh}"
    if [ ! -f "$PETALINUX_SETTINGS" ]; then
        PETALINUX_SETTINGS="$(find /opt /tools "$HOME" -maxdepth 4 -name "settings.sh" -path "*petalinux*" 2>/dev/null | head -n 1 || true)"
    fi
    if [ -z "$PETALINUX_SETTINGS" ] || [ ! -f "$PETALINUX_SETTINGS" ]; then
        echo "ERROR: Could not find PetaLinux settings.sh. Set PETALINUX_SETTINGS=/path/to/settings.sh and retry."
        exit 1
    fi
    echo "Sourcing PetaLinux from: $PETALINUX_SETTINGS"
    set +u
    source "$PETALINUX_SETTINGS"
    set -u
fi

cd "$LINUX_DIR"

echo "=== 1. Building PetaLinux SDK ==="
if ! petalinux-build --sdk; then
    echo "ERROR: petalinux-build --sdk failed! Aborting without modifying sysroot/."
    exit 1
fi

if [ ! -f "images/linux/sdk.sh" ]; then
    echo "ERROR: images/linux/sdk.sh was not generated. Aborting."
    exit 1
fi

echo "=== 2. Installing SDK to temporary directory ==="
if [ -d "$SDK_TMP_DIR" ]; then
    chmod -R u+w "$SDK_TMP_DIR" 2>/dev/null || true
    rm -rf "$SDK_TMP_DIR"
fi
./images/linux/sdk.sh -d "$SDK_TMP_DIR" -y
chmod -R u+w "$SDK_TMP_DIR"

TARGET_SYSROOT="$(find "$SDK_TMP_DIR/sysroots" -maxdepth 1 -type d -name "cortexa*" | head -n 1 || true)"
if [ -z "$TARGET_SYSROOT" ] || [ ! -d "$TARGET_SYSROOT" ]; then
    echo "ERROR: Could not locate target ARM64 sysroot inside $SDK_TMP_DIR/sysroots. Aborting."
    rm -rf "$SDK_TMP_DIR"
    exit 1
fi

echo "=== 3. Updating $SYSROOT_OUT ==="
if [ -d "$SYSROOT_OUT" ]; then
    chmod -R u+w "$SYSROOT_OUT" 2>/dev/null || true
    rm -rf "$SYSROOT_OUT"
fi
mkdir -p "$SYSROOT_OUT"
cp -a "$TARGET_SYSROOT"/. "$SYSROOT_OUT"/
chmod -R u+w "$SYSROOT_OUT"

echo "=== 4. Creating Windows-safe archive at $ARCHIVE_FILE ==="
rm -f "$ARCHIVE_FILE"
tar -czhf "$ARCHIVE_FILE" -C "$REPO_ROOT" sysroot

rm -rf "$SDK_TMP_DIR"
echo "SUCCESS: Sysroot updated at $SYSROOT_OUT and archived at $ARCHIVE_FILE"
