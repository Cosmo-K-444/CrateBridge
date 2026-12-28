#!/bin/sh
# Opt-in installer for CrateBridge VFS boot persistence (Option 2A).
# Leaves root autorun.sh untouched.
# Uses /tmp/cratebridge-vfs-runtime (separate from Launcher UI /tmp/cratebridge-runtime).

set -u

SCRIPT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
DAEMON_BIN="${SCRIPT_DIR}/cratebridge-daemon"
PRELOAD_SO="${SCRIPT_DIR}/lib/libcratebridge_vfs.so"
SETTINGS_FILE="${SCRIPT_DIR}/cratebridge-settings.json"
VFS_RUNTIME_DIR="/tmp/cratebridge-vfs-runtime"
VFS_CACHE_DIR="/tmp/cratebridge-vfs-cache"
DAEMON_SOCK="/tmp/cratebridge-daemon.sock"
VFS_ROOT="/media/CrateBridge"
DAEMON_UNIT_PATH="/etc/systemd/system/cratebridge-daemon.service"
ADDIN_MARKER="/tmp/cratebridge-addin.boundary-checked"

MODE=""
ALLOW_SAVE=1
DEBUG_LOG=0

usage() {
  echo "Usage: $0 (--install | --dry-run) [--read-only] [--debug-log] [--settings <path>]" >&2
}

while [ "$#" -gt 0 ]; do
  case "$1" in
    --install)
      MODE="install"
      ;;
    --dry-run)
      MODE="dry-run"
      ;;
    --read-only)
      ALLOW_SAVE=0
      ;;
    --debug-log)
      DEBUG_LOG=1
      ;;
    --settings)
      if [ "$#" -lt 2 ]; then
        usage
        exit 2
      fi
      SETTINGS_FILE="$2"
      shift
      ;;
    -h|--help)
      usage
      exit 0
      ;;
    *)
      echo "Unknown option: $1" >&2
      usage
      exit 2
      ;;
  esac
  shift
done

if [ -z "${MODE}" ]; then
  echo "CrateBridge VFS boot persistence is opt-in and never modifies root autorun.sh." >&2
  usage
  exit 2
fi

detect_mpc_unit() {
  if ! command -v systemctl >/dev/null 2>&1; then
    echo "acvs"
    return 0
  fi
  if systemctl list-unit-files acvs.service 2>/dev/null | grep -q '^acvs\.service'; then
    echo "acvs"
    return 0
  fi
  if systemctl list-unit-files inmusic-mpc.service 2>/dev/null | grep -q '^inmusic-mpc\.service'; then
    echo "inmusic-mpc"
    return 0
  fi
  echo "acvs"
}

MPC_UNIT="$(detect_mpc_unit)"
DROPIN_DIR="/etc/systemd/system/${MPC_UNIT}.service.d"
DROPIN_PATH="${DROPIN_DIR}/cratebridge.conf"

render_daemon_unit() {
  cat <<EOF
[Unit]
Description=CrateBridge VFS Daemon
After=local-fs.target network.target
ConditionPathExists=${DAEMON_BIN}
ConditionPathExists=${PRELOAD_SO}

[Service]
Type=simple
Nice=10
Restart=on-failure
RestartSec=3
Environment="LD_LIBRARY_PATH=${VFS_RUNTIME_DIR}/lib"
ExecStartPre=/bin/sh -c 'mkdir -p ${VFS_RUNTIME_DIR}/lib && cp -f "${DAEMON_BIN}" ${VFS_RUNTIME_DIR}/cratebridge-daemon && cp -f "${PRELOAD_SO}" ${VFS_RUNTIME_DIR}/lib/libcratebridge_vfs.so && for s in "${SCRIPT_DIR}/lib/"*; do [ -f "\$\$s" ] && cp -f "\$\$s" ${VFS_RUNTIME_DIR}/lib/ || true; done && chmod +x ${VFS_RUNTIME_DIR}/cratebridge-daemon ${VFS_RUNTIME_DIR}/lib/libcratebridge_vfs.so'
ExecStart=${VFS_RUNTIME_DIR}/cratebridge-daemon --settings "${SETTINGS_FILE}" --socket ${DAEMON_SOCK} --cache-dir ${VFS_CACHE_DIR}
ExecStopPost=/bin/sh -c 'rm -f ${DAEMON_SOCK}'

[Install]
WantedBy=multi-user.target
EOF
}

render_dropin() {
  cat <<EOF
[Unit]
Wants=cratebridge-daemon.service
After=cratebridge-daemon.service

[Service]
Environment="LD_PRELOAD=${VFS_RUNTIME_DIR}/lib/libcratebridge_vfs.so"
Environment="CRATEBRIDGE_DBUS_DRIVE=1"
Environment="CRATEBRIDGE_VFS_ROOT=${VFS_ROOT}"
EOF
  if [ "${ALLOW_SAVE}" -eq 1 ]; then
    echo 'Environment="CRATEBRIDGE_ALLOW_SAVE=1"'
  fi
  if [ "${DEBUG_LOG}" -eq 1 ]; then
    echo 'Environment="CRATEBRIDGE_VFS_LOG=/tmp/cb-vfs.log"'
  fi
}

if [ "${MODE}" = "dry-run" ]; then
  echo "OK (dry-run): root autorun.sh untouched."
  echo "OK (dry-run): daemon_unit=${DAEMON_UNIT_PATH}"
  echo "OK (dry-run): mpc_dropin=${DROPIN_PATH}"
  echo "OK (dry-run): vfs_runtime=${VFS_RUNTIME_DIR} (isolated from /tmp/cratebridge-runtime)"
  echo "OK (dry-run): allow_save=${ALLOW_SAVE} debug_log=${DEBUG_LOG}"
  echo "--- ${DAEMON_UNIT_PATH} ---"
  render_daemon_unit
  echo "--- ${DROPIN_PATH} ---"
  render_dropin
  : > "${ADDIN_MARKER}" 2>/dev/null || true
  exit 0
fi

if ! command -v systemctl >/dev/null 2>&1; then
  echo "ERROR: systemctl not found; cannot install boot persistence units." >&2
  exit 1
fi

if [ ! -f "${DAEMON_BIN}" ] || [ ! -f "${PRELOAD_SO}" ]; then
  echo "ERROR: missing daemon or preload library under ${SCRIPT_DIR}" >&2
  exit 1
fi

mkdir -p "${DROPIN_DIR}"
render_daemon_unit > "${DAEMON_UNIT_PATH}"
render_dropin > "${DROPIN_PATH}"

systemctl daemon-reload
systemctl enable cratebridge-daemon.service
systemctl restart cratebridge-daemon.service || true

echo "Installed CrateBridge VFS boot persistence (root autorun.sh untouched)."
echo "  Unit:   ${DAEMON_UNIT_PATH}"
echo "  Dropin: ${DROPIN_PATH}"
echo "  Save:   $( [ "${ALLOW_SAVE}" -eq 1 ] && echo enabled || echo read-only )"
echo "  Log:    $( [ "${DEBUG_LOG}" -eq 1 ] && echo /tmp/cb-vfs.log || echo off )"
echo "Restart ${MPC_UNIT} or reboot when ready so ${MPC_UNIT} loads the drop-in."
exit 0
