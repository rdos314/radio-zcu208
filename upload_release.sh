#!/usr/bin/env bash
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REL_DIR="$REPO_ROOT/rel"
RELEASE_DATE="$(date +%Y-%m-%d)"
TAG_NAME="fw-${RELEASE_DATE}"

if [ ! -d "$REL_DIR" ] || [ -z "$(ls -A "$REL_DIR")" ]; then
    echo "ERROR: $REL_DIR is missing or empty. Stage your build artifacts into rel/ first."
    exit 1
fi

# Verify core boot/hardware deliverables exist before uploading
for req in BOOT.BIN image.ub ps_wrapper.bit ps_wrapper.xsa system.dtb; do
    if [ ! -f "$REL_DIR/$req" ]; then
        echo "ERROR: Missing expected release file: $REL_DIR/$req"
        exit 1
    fi
done

if ! command -v gh >/dev/null 2>&1; then
    echo "ERROR: GitHub CLI (gh) is not installed. Install with: sudo apt install gh"
    exit 1
fi

if ! gh auth status >/dev/null 2>&1; then
    echo "ERROR: Not logged into GitHub CLI. Run 'gh auth login --with-token' first."
    exit 1
fi

cd "$REPO_ROOT"

# If a release with today's date already exists, append HHMM so the tag stays unique
if gh release view "$TAG_NAME" >/dev/null 2>&1; then
    TAG_NAME="fw-$(date +%Y-%m-%d-%H%M)"
fi

echo "=== Uploading release files from rel/ to GitHub Release: $TAG_NAME ==="
ls -lh "$REL_DIR"

gh release create "$TAG_NAME" "$REL_DIR"/* \
    --title "$TAG_NAME" \
    --notes "ZCU208 firmware, bitstream, XSA, and PetaLinux boot images built on ${RELEASE_DATE}."

echo "SUCCESS: Published GitHub Release '$TAG_NAME' with all files from rel/."
