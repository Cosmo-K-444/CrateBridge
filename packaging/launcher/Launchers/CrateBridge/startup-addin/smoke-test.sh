#!/bin/sh
# Standalone manual smoke test for Option B runtime staging (vfat/noexec safe).
# Uses cratebridge-daemon --smoke-check (zero external tools required on MPC).
# Leaves autorun.sh, acvs, and preload_vfs.cpp's MPC-only guard untouched.

set -eu

SCRIPT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
RUNTIME_DIR="/tmp/cratebridge-vfs-runtime"
SETTINGS_FILE="${1:-${SCRIPT_DIR}/cratebridge-settings.json}"
CACHE_DIR="/tmp/cratebridge-vfs-smoke-cache"

mkdir -p "${RUNTIME_DIR}/lib" "${CACHE_DIR}"
cp "${SCRIPT_DIR}/cratebridge-daemon" "${RUNTIME_DIR}/cratebridge-daemon"
cp "${SCRIPT_DIR}/lib/libcratebridge_vfs.so" "${RUNTIME_DIR}/lib/libcratebridge_vfs.so"
chmod +x "${RUNTIME_DIR}/cratebridge-daemon" "${RUNTIME_DIR}/lib/libcratebridge_vfs.so"

"${RUNTIME_DIR}/cratebridge-daemon" \
  --smoke-check \
  --settings "${SETTINGS_FILE}" \
  --cache-dir "${CACHE_DIR}"
