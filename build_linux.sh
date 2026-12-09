#!/usr/bin/env bash
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
LINUX_DIR="$REPO_ROOT/linux"
SDT_DIR="$REPO_ROOT/vitis/platform/hw/sdt"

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

if [ ! -d "$SDT_DIR" ]; then
    echo "ERROR: Vitis SDT directory not found at: $SDT_DIR"
    exit 1
fi

cd "$LINUX_DIR"

echo "=== 1. Updating PetaLinux hardware description from Vitis SDT ==="
petalinux-config --get-hw-description="$SDT_DIR" --silentconfig

echo "=== 2. Building PetaLinux images ==="
if ! petalinux-build; then
    echo "ERROR: petalinux-build failed! Aborting without copying any artifacts."
    exit 1
fi

for req in images/linux/bl31.elf images/linux/u-boot.elf images/linux/system.dtb images/linux/image.ub; do
    if [ ! -f "$req" ]; then
        echo "ERROR: Expected build artifact missing: $req. Aborting copy."
        exit 1
    fi
done

echo "=== 3. Staging Linux boot components & deliverables in rel/ ==="
mkdir -p "$REPO_ROOT/rel"
cp -f images/linux/bl31.elf "$REPO_ROOT/rel/"
cp -f images/linux/u-boot.elf "$REPO_ROOT/rel/"
cp -f images/linux/system.dtb "$REPO_ROOT/rel/"
cp -f images/linux/image.ub "$REPO_ROOT/rel/"
[ -f images/linux/boot.scr ] && cp -f images/linux/boot.scr "$REPO_ROOT/rel/"

echo "SUCCESS: PetaLinux build finished and all components staged in rel/."
