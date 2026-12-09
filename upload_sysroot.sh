#!/usr/bin/env bash
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ARCHIVE_FILE="$REPO_ROOT/sysroot.tar.gz"
RELEASE_DATE="$(date +%Y-%m-%d)"
TAG_NAME="sysroot-${RELEASE_DATE}"

if [ ! -f "$ARCHIVE_FILE" ]; then
    echo "ERROR: $ARCHIVE_FILE not found. Run ./build_sysroot.sh first."
    exit 1
fi

if ! command -v gh >/dev/null 2>&1; then
    echo "ERROR: GitHub CLI (gh) is not installed. Install with: sudo apt install gh"
    exit 1
fi

if ! gh auth status >/dev/null 2>&1; then
    echo "ERROR: Not logged into GitHub CLI. Run 'gh auth login' first."
    exit 1
fi

cd "$REPO_ROOT"

# If a release with today's date already exists, append HHMM so the tag stays unique
if gh release view "$TAG_NAME" >/dev/null 2>&1; then
    TAG_NAME="sysroot-$(date +%Y-%m-%d-%H%M)"
fi

echo "=== Uploading $ARCHIVE_FILE ($(du -h "$ARCHIVE_FILE" | cut -f1)) to GitHub Release: $TAG_NAME ==="
gh release create "$TAG_NAME" "$ARCHIVE_FILE" \
    --title "$TAG_NAME" \
    --notes "ZCU208 ARM64 target sysroot (usr/include + usr/lib with SQLite) built on ${RELEASE_DATE}."

echo "SUCCESS: Published GitHub Release '$TAG_NAME' with sysroot.tar.gz attached."
