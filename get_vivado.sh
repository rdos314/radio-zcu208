#!/usr/bin/env bash
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BIT_FILE="$REPO_ROOT/vivado/adc.runs/impl_1/ps_wrapper.bit"
XSA_FILE="$REPO_ROOT/vivado/ps_wrapper.xsa"

for req in "$BIT_FILE" "$XSA_FILE"; do
    if [ ! -f "$req" ]; then
        echo "ERROR: Missing Vivado output: $req"
        exit 1
    fi
done

mkdir -p "$REPO_ROOT/rel"
cp -f "$BIT_FILE" "$REPO_ROOT/rel/"
cp -f "$XSA_FILE" "$REPO_ROOT/rel/"
echo "SUCCESS: Staged ps_wrapper.bit and ps_wrapper.xsa into rel/."
