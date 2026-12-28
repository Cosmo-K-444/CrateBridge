#!/bin/sh
# Clean rollback uninstaller for CrateBridge VFS boot persistence and runtime staging.
# Strips only the marked "# BEGIN CrateBridge" .. "# END CrateBridge" block from the
# attached drive's autorun.sh (never clobbers other mods' lines) and removes runtime
# systemd units under /run/systemd/system/ and /tmp/cratebridge-vfs-runtime.

set -eu

SCRIPT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
VFS_RUNTIME_DIR="/tmp/cratebridge-vfs-runtime"
RUN_SYSTEMD_DIR="/run/systemd/system"
DAEMON_UNIT_PATH="${RUN_SYSTEMD_DIR}/cratebridge-daemon.service"
DROPIN_ACVS="${RUN_SYSTEMD_DIR}/acvs.service.d/cratebridge.conf"
DROPIN_INMUSIC="${RUN_SYSTEMD_DIR}/inmusic-mpc.service.d/cratebridge.conf"
BEGIN_MARK="# BEGIN CrateBridge"
END_MARK="# END CrateBridge"
AUTORUN_PATH=""

while [ "$#" -gt 0 ]; do
  case "$1" in
    --autorun)
      if [ "$#" -lt 2 ]; then
        echo "Usage: $0 [--autorun <path>]" >&2
        exit 2
      fi
      AUTORUN_PATH="$2"
      shift
      ;;
    -h|--help)
      echo "Usage: $0 [--autorun <path>]" >&2
      exit 0
      ;;
    *)
      echo "Unknown option: $1" >&2
      exit 2
      ;;
  esac
  shift
done

strip_marked_block() {
  TARGET="$1"
  [ -f "${TARGET}" ] || return 0
  if ! grep -qF "${BEGIN_MARK}" "${TARGET}"; then
    return 0
  fi
  if [ ! -w "${TARGET}" ]; then
    echo "ERROR: autorun.sh is not writable: ${TARGET}" >&2
    exit 1
  fi
  TMP_OUT="${TARGET}.cb.rm.$$"
  awk -v b="${BEGIN_MARK}" -v e="${END_MARK}" '
    $0 == b { skip = 1; next }
    $0 == e { skip = 0; next }
    !skip { print }
  ' "${TARGET}" > "${TMP_OUT}"
  mv -f "${TMP_OUT}" "${TARGET}"
  chmod +x "${TARGET}" 2>/dev/null || true
  echo "Removed CrateBridge block from ${TARGET}"
}

if [ -n "${AUTORUN_PATH}" ]; then
  strip_marked_block "${AUTORUN_PATH}"
else
  DRIVE_ROOT="$(cd "${SCRIPT_DIR}/../.." && pwd)"
  strip_marked_block "${DRIVE_ROOT}/autorun.sh"
fi

if command -v systemctl >/dev/null 2>&1; then
  systemctl stop cratebridge-daemon.service 2>/dev/null || true
  systemctl disable cratebridge-daemon.service 2>/dev/null || true
fi

rm -f "${DAEMON_UNIT_PATH}" "${DROPIN_ACVS}" "${DROPIN_INMUSIC}"
rmdir "${RUN_SYSTEMD_DIR}/acvs.service.d" 2>/dev/null || true
rmdir "${RUN_SYSTEMD_DIR}/inmusic-mpc.service.d" 2>/dev/null || true

if command -v systemctl >/dev/null 2>&1; then
  systemctl daemon-reload
fi

if [ -f /tmp/cratebridge-daemon.pid ]; then
  DPID="$(cat /tmp/cratebridge-daemon.pid 2>/dev/null || true)"
  if [ -n "${DPID}" ] && kill -0 "${DPID}" 2>/dev/null; then
    kill "${DPID}" 2>/dev/null || true
  fi
  rm -f /tmp/cratebridge-daemon.pid
fi

rm -rf "${VFS_RUNTIME_DIR}"
rm -rf "/data/mpc-addins/cratebridge"
rm -rf "/storage/MPC Documents/Devices/CrateBridge Restore"
rm -f /data/cratebridge-launcher.path /data/cratebridge-places.readonly
rm -f /tmp/cratebridge-addin.active /tmp/cratebridge-addin.boundary-checked \
      /tmp/cratebridge-daemon.sock /tmp/cratebridge-boot-restarted

echo "Cratebridge Places removed (runtime units, add-in, Device Script, and ${VFS_RUNTIME_DIR})."
exit 0
