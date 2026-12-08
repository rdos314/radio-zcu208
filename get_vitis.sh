#!/usr/bin/env bash
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
VITIS_DIR="$REPO_ROOT/vitis"
REL_DIR="$REPO_ROOT/rel"
BIF_FILE="$VITIS_DIR/boot.bif"

if ! command -v bootgen >/dev/null 2>&1; then
    VITIS_SETTINGS="${VITIS_SETTINGS:-$(find /tools /opt "$HOME" -maxdepth 5 -name "settings64.sh" -path "*Vitis*" 2>/dev/null | head -n 1 || true)}"
    if [ -z "$VITIS_SETTINGS" ] || [ ! -f "$VITIS_SETTINGS" ]; then
        echo "ERROR: bootgen not found. Source Vitis settings64.sh or set VITIS_SETTINGS=/path/to/settings64.sh."
        exit 1
    fi
    set +u
    source "$VITIS_SETTINGS"
    set -u
fi

mkdir -p "$REL_DIR"

VITIS_ELFS=(
    "$VITIS_DIR/zynqmp_fsbl/build/zynqmp_fsbl.elf"
    "$VITIS_DIR/zynqmp_pmufw/build/zynqmp_pmufw.elf"
    "$VITIS_DIR/control/build/control.elf"
)

for elf in "${VITIS_ELFS[@]}"; do
    if [ -f "$elf" ]; then
        cp -f "$elf" "$REL_DIR/"
        echo "Staged: $(basename "$elf") -> rel/"
    fi
done

for part in zynqmp_fsbl.elf zynqmp_pmufw.elf ps_wrapper.bit control.elf bl31.elf system.dtb u-boot.elf; do
    if [ ! -f "$REL_DIR/$part" ]; then
        echo "ERROR: Missing $part in rel/. Build it locally or download it from a GitHub Release into rel/."
        exit 1
    fi
done

cd "$VITIS_DIR"
echo "=== Packaging $REL_DIR/BOOT.BIN ==="
bootgen -arch zynqmp -image "$BIF_FILE" -o "$REL_DIR/BOOT.BIN" -w on
echo "SUCCESS: Created $REL_DIR/BOOT.BIN ($(du -h "$REL_DIR/BOOT.BIN" | cut -f1))"
