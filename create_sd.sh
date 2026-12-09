#!/usr/bin/env bash
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REL_DIR="$REPO_ROOT/rel"
ROOTFS_TAR="$REPO_ROOT/linux/images/linux/rootfs.tar.gz"

if [ $# -ne 1 ]; then
    echo "Usage: sudo $0 /dev/sdX   (e.g., /dev/sdb or /dev/mmcblk0)"
    lsblk -d -o NAME,SIZE,RM,TRAN,MODEL
    exit 1
fi

DEV="$1"
DEV_NAME="$(basename "$DEV")"

# Safety checks: must be a block device and MUST be removable (RM=1) or USB/MMC
if [ ! -b "$DEV" ]; then
    echo "ERROR: $DEV is not a valid block device."
    exit 1
fi

IS_REMOVABLE="$(cat "/sys/block/$DEV_NAME/removable" 2>/dev/null || echo 0)"
if [ "$IS_REMOVABLE" != "1" ] && [[ "$DEV_NAME" != mmcblk* ]]; then
    echo "SAFETY ABORT: $DEV is not marked as a removable drive! Refusing to format."
    exit 1
fi

for req in "$REL_DIR/BOOT.BIN" "$REL_DIR/image.ub" "$ROOTFS_TAR"; do
    if [ ! -f "$req" ]; then
        echo "ERROR: Missing required file: $req"
        exit 1
    fi
done

echo "WARNING: This will ERASE ALL DATA on $DEV ($(lsblk -no SIZE,MODEL "$DEV" | head -n 1))."
read -rp "Type 'YES' to continue: " CONFIRM
[ "$CONFIRM" = "YES" ] || { echo "Aborted."; exit 1; }

# Unmount any existing partitions
umount "${DEV}"* 2>/dev/null || true

# Partition: 1 GB FAT32 (BOOT) + remaining space Ext4 (rootfs)
parted -s "$DEV" mklabel msdos
parted -s "$DEV" mkpart primary fat32 4MiB 1028MiB
parted -s "$DEV" set 1 boot on
parted -s "$DEV" mkpart primary ext4 1028MiB 100%
partprobe "$DEV"
sleep 1

# Handle partition naming (/dev/sdb1 vs /dev/mmcblk0p1)
if [[ "$DEV_NAME" == mmcblk* ]]; then
    PART1="${DEV}p1"
    PART2="${DEV}p2"
else
    PART1="${DEV}1"
    PART2="${DEV}2"
fi

mkfs.vfat -F 32 -n BOOT "$PART1"
mkfs.ext4 -F -L rootfs "$PART2"

MNT_BOOT="/tmp/zcu208_sd_boot"
MNT_ROOT="/tmp/zcu208_sd_root"
mkdir -p "$MNT_BOOT" "$MNT_ROOT"

mount "$PART1" "$MNT_BOOT"
cp -v "$REL_DIR/BOOT.BIN" "$REL_DIR/image.ub" "$MNT_BOOT/"
[ -f "$REL_DIR/boot.scr" ] && cp -v "$REL_DIR/boot.scr" "$MNT_BOOT/"
[ -f "$REL_DIR/system.dtb" ] && cp -v "$REL_DIR/system.dtb" "$MNT_BOOT/"
sync
umount "$MNT_BOOT"

mount "$PART2" "$MNT_ROOT"
echo "Extracting rootfs.tar.gz to $PART2..."
tar -xzf "$ROOTFS_TAR" -C "$MNT_ROOT"
sync
umount "$MNT_ROOT"

rmdir "$MNT_BOOT" "$MNT_ROOT"
echo "SUCCESS: SD card $DEV provisioned and ready for ZCU208!"
