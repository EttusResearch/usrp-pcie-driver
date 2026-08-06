#!/bin/bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
OUT_DIR="${SCRIPT_DIR}/out"

rm -rf "${OUT_DIR}"

echo "Removed installer build artifacts from ${OUT_DIR}"
