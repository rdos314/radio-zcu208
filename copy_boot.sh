#!/usr/bin/env bash
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REL_DIR="$REPO_ROOT/rel"

# Auto-detect mounted SD card BOOT partition (or pass path as first argument: ./deploy_boot.sh /media/$USER/BOOT)
BOOT_MOUNT="${1:-$(find /media/"$USER" /run/media/"$USER" -maxdepth 1 -type d \( -iname "boot*" -o -iname "zcu*" \) 2>/dev/null | head -n 1 || true)}"

if [ -z "$BOOT_MOUNT" ] || [ ! -d "$BOOT_MOUNT" ]; then
    echo "ERROR: Could not find mounted SD card BOOT partition."
    echo "Usage: $0 /media/$USER/<BOOT_PARTITION_NAME>"
    exit 1
fi

# Verify required files exist in rel/ before touching the SD card
for req in BOOT.BIN image.ub; do
    if [ ! -f "$REL_DIR/$req" ]; then
        echo "ERROR: Missing $REL_DIR/$req. Build/stage release files first."
        exit 1
    fi
done

echo "=== Copying boot files to $BOOT_MOUNT ==="
cp -v "$REL_DIR/BOOT.BIN" "$BOOT_MOUNT/"
cp -v "$REL_DIR/image.ub" "$BOOT_MOUNT/"
[ -f "$REL_DIR/boot.scr" ] && cp -v "$REL_DIR/boot.scr" "$BOOT_MOUNT/"
[ -f "$REL_DIR/system.dtb" ] && cp -v "$REL_DIR/system.dtb" "$BOOT_MOUNT/"

echo "Flushing disk caches (sync)..."
sync
echo "SUCCESS: SD card updated and safe to eject!"
