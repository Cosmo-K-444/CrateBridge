#!/bin/sh
# Opt-in manual-test installer scaffold for Option B (cratebridge-daemon + libcratebridge_vfs.so).
# Leaves root autorun.sh untouched and does NOT auto-enable on boot.

set -u

SCRIPT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
DAEMON_BIN="${SCRIPT_DIR}/cratebridge-daemon"
PRELOAD_SO="${SCRIPT_DIR}/lib/libcratebridge_vfs.so"
ADDIN_MARKER="/tmp/cratebridge-addin.boundary-checked"

if [ "${1:-}" != "--dry-run" ]; then
  echo "CrateBridge Option B VFS is opt-in and manual-test-first (not auto-enabled on boot)." >&2
  echo "Root autorun.sh is never modified. Re-run with --dry-run to inspect manual test command." >&2
  exit 2
fi

echo "OK (dry-run): root autorun.sh untouched."
echo "OK (dry-run): no boot hook installed."
echo "OK (dry-run): daemon=${DAEMON_BIN} preload=${PRELOAD_SO}"
echo "Manual test (on target only):"
echo "  ${DAEMON_BIN} --settings ${SCRIPT_DIR}/cratebridge-settings.json &"
echo "  LD_PRELOAD=${PRELOAD_SO} <mpc-binary>"
: > "${ADDIN_MARKER}" 2>/dev/null || true
exit 0
