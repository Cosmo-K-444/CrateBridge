#!/bin/sh
# Standalone manual smoke test for Option B runtime staging (vfat/noexec safe).
# Does NOT touch autorun.sh, acvs, or any boot hook.

set -eu

SCRIPT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
RUNTIME_DIR="/tmp/cratebridge-runtime"
SETTINGS_FILE="${1:-${SCRIPT_DIR}/cratebridge-settings.json}"
SOCK_PATH="/tmp/cratebridge-vfs-smoke.sock"
CACHE_DIR="/tmp/cratebridge-vfs-smoke-cache"

mkdir -p "${RUNTIME_DIR}/lib" "${CACHE_DIR}"
cp "${SCRIPT_DIR}/cratebridge-daemon" "${RUNTIME_DIR}/cratebridge-daemon"
cp "${SCRIPT_DIR}/lib/libcratebridge_vfs.so" "${RUNTIME_DIR}/lib/libcratebridge_vfs.so"
chmod +x "${RUNTIME_DIR}/cratebridge-daemon" "${RUNTIME_DIR}/lib/libcratebridge_vfs.so"

"${RUNTIME_DIR}/cratebridge-daemon" \
  --socket "${SOCK_PATH}" \
  --settings "${SETTINGS_FILE}" \
  --cache-dir "${CACHE_DIR}" &
DAEMON_PID=$!

cleanup() {
  kill "${DAEMON_PID}" 2>/dev/null || true
  wait "${DAEMON_PID}" 2>/dev/null || true
  rm -f "${SOCK_PATH}"
}
trap cleanup EXIT INT TERM

sleep 1
echo "Running LD_PRELOAD listing smoke check on /tmp/cratebridge-vfs..."
LD_PRELOAD="${RUNTIME_DIR}/lib/libcratebridge_vfs.so" \
CRATEBRIDGE_VFS_SOCKET="${SOCK_PATH}" \
  ls -la /tmp/cratebridge-vfs
echo "Smoke test finished cleanly."
