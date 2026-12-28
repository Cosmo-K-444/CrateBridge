#!/bin/sh
# CrateBridge MPC 3.11 Launcher entry script (POSIX sh).
# Environment contract from mpc-sdk:
#   - HOME and USER are unset.
#   - Working directory is the launcher folder.
#   - AZ0X_SCRIPT_SRCDIR points to this launcher directory.
#
# Hybrid Launcher + one-time opt-in startup add-in:
#   - If the startup add-in is installed and CrateBridge is already running
#     alongside acvs, this script signals it to open without stopping acvs.
#   - Standalone fallback (if the add-in was skipped): tapping this Launcher
#     tile is the save-first commitment (no fake pre-takeover Cancel popup).
#     MPC service (acvs, or inmusic-mpc fallback if acvs unit is absent) is
#     stopped cleanly and restored idempotently on exit/crash/hang via
#     `sh "${WATCHDOG}"` so vfat/noexec SD/USB drives never strand a blank screen.

set -u

SCRIPT_DIR="${AZ0X_SCRIPT_SRCDIR:-$(pwd)}"
# Launcher UI runtime dir only; VFS daemon/preload uses /tmp/cratebridge-vfs-runtime.
RUNTIME_DIR="/tmp/cratebridge-runtime"
APP_BIN="${SCRIPT_DIR}/cratebridge"
AFP_HELPER_BIN="${SCRIPT_DIR}/cratebridge-afp-helper"
AFP_SOCK="/tmp/cratebridge-afp-helper.sock"
WATCHDOG="${SCRIPT_DIR}/watchdog.sh"
ADDIN_RUNTIME_FLAG="/tmp/cratebridge-addin.active"
PID_FILE="/tmp/cratebridge.pid"
HEARTBEAT_FILE="/tmp/cratebridge.heartbeat"
WD_STOP_FLAG="/tmp/cratebridge.wd-stop"
STATUS_FILE="/tmp/cratebridge.status"

# Choose writable log path (fallback if launcher drive is read-only).
LOG_FILE="${SCRIPT_DIR}/cratebridge.log"
if ! ( : >> "${LOG_FILE}" ) 2>/dev/null; then
  LOG_FILE="/tmp/cratebridge.log"
  if ! ( : >> "${LOG_FILE}" ) 2>/dev/null; then
    LOG_FILE="/dev/null"
  fi
fi

log() {
  printf '%s [run.sh] %s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ 2>/dev/null || echo unknown)" "$*" >> "${LOG_FILE}" 2>/dev/null || true
}

# Detect MPC systemd service unit: prefer acvs, fall back to inmusic-mpc if absent.
detect_mpc_unit() {
  if ! command -v systemctl >/dev/null 2>&1; then
    echo ""
    return 0
  fi
  if systemctl list-unit-files acvs.service >/dev/null 2>&1 && systemctl status acvs >/dev/null 2>&1; then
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
  # Default to acvs if systemctl cannot enumerate unit files clearly.
  echo "acvs"
}

# Detect any orphaned MPC binary still running outside systemd (would hold DRM master).
detect_orphaned_mpc() {
  if command -v pidof >/dev/null 2>&1; then
    pidof MPC 2>/dev/null || true
    return 0
  fi
  if command -v pgrep >/dev/null 2>&1; then
    pgrep -x MPC 2>/dev/null || true
    return 0
  fi
  if command -v ps >/dev/null 2>&1; then
    ps -eo pid=,comm= 2>/dev/null | awk '$2 == "MPC" { print $1 }' || true
    return 0
  fi
  echo ""
}

# Stage binaries and bundled libs into /tmp when the launcher drive is vfat/exfat/noexec.
stage_runtime() {
  if [ -x "${APP_BIN}" ]; then
    if [ -d "${SCRIPT_DIR}/lib" ]; then
      export LD_LIBRARY_PATH="${SCRIPT_DIR}/lib${LD_LIBRARY_PATH:+:${LD_LIBRARY_PATH}}"
    fi
    return 0
  fi
  if [ ! -f "${SCRIPT_DIR}/cratebridge" ]; then
    log "ERROR: binary missing: ${SCRIPT_DIR}/cratebridge"
    printf 'state=error\nreason=missing_binary\n' > "${STATUS_FILE}" 2>/dev/null || true
    return 1
  fi
  log "staging runtime to ${RUNTIME_DIR} (launcher drive is non-exec/vfat)"
  rm -rf "${RUNTIME_DIR}" 2>/dev/null || true
  mkdir -p "${RUNTIME_DIR}/lib" 2>/dev/null || true
  cp "${SCRIPT_DIR}/cratebridge" "${RUNTIME_DIR}/cratebridge" 2>/dev/null || return 1
  if [ -f "${SCRIPT_DIR}/cratebridge-afp-helper" ]; then
    cp "${SCRIPT_DIR}/cratebridge-afp-helper" "${RUNTIME_DIR}/cratebridge-afp-helper" 2>/dev/null || true
  fi
  if [ -d "${SCRIPT_DIR}/lib" ]; then
    cp "${SCRIPT_DIR}/lib/"* "${RUNTIME_DIR}/lib/" 2>/dev/null || true
  fi
  chmod +x "${RUNTIME_DIR}/cratebridge" 2>/dev/null || true
  if [ -f "${RUNTIME_DIR}/cratebridge-afp-helper" ]; then
    chmod +x "${RUNTIME_DIR}/cratebridge-afp-helper" 2>/dev/null || true
  fi
  APP_BIN="${RUNTIME_DIR}/cratebridge"
  AFP_HELPER_BIN="${RUNTIME_DIR}/cratebridge-afp-helper"
  export LD_LIBRARY_PATH="${RUNTIME_DIR}/lib${LD_LIBRARY_PATH:+:${LD_LIBRARY_PATH}}"
  return 0
}

AFP_PID=""
start_afp_helper() {
  if [ -x "${AFP_HELPER_BIN}" ]; then
    rm -f "${AFP_SOCK}" 2>/dev/null || true
    "${AFP_HELPER_BIN}" "${AFP_SOCK}" >> "${LOG_FILE}" 2>&1 &
    AFP_PID=$!
    log "started afp helper pid=${AFP_PID} sock=${AFP_SOCK}"
  else
    log "WARN: afp helper missing or not executable: ${AFP_HELPER_BIN}"
  fi
}

stop_afp_helper() {
  if [ -n "${AFP_PID}" ] && kill -0 "${AFP_PID}" 2>/dev/null; then
    kill "${AFP_PID}" 2>/dev/null || true
    wait "${AFP_PID}" 2>/dev/null || true
    log "stopped afp helper pid=${AFP_PID}"
  fi
  AFP_PID=""
  rm -f "${AFP_SOCK}" 2>/dev/null || true
}

log "start version=0.1.0 srcdir=${SCRIPT_DIR} args=$*"

# Single-instance guard.
if [ -f "${PID_FILE}" ]; then
  OLD_PID="$(cat "${PID_FILE}" 2>/dev/null || true)"
  if [ -n "${OLD_PID}" ] && kill -0 "${OLD_PID}" 2>/dev/null; then
    log "already running pid=${OLD_PID}; sending USR1 to focus"
    kill -USR1 "${OLD_PID}" 2>/dev/null || true
    exit 0
  fi
  rm -f "${PID_FILE}" 2>/dev/null || true
fi

if ! stage_runtime || [ ! -x "${APP_BIN}" ]; then
  log "ERROR: failed to prepare executable binary: ${APP_BIN}"
  printf 'state=error\nreason=missing_or_noexec_binary\n' > "${STATUS_FILE}" 2>/dev/null || true
  exit 1
fi

# Hybrid mode: add-in already running alongside acvs.
if [ -f "${ADDIN_RUNTIME_FLAG}" ]; then
  log "mode=addin_alongside_acvs (acvs not stopped)"
  printf 'state=running\nmode=addin\n' > "${STATUS_FILE}" 2>/dev/null || true
  start_afp_helper
  "${APP_BIN}" --mode overlay --log "${LOG_FILE}" >> "${LOG_FILE}" 2>&1 &
  APP_PID=$!
  echo "${APP_PID}" > "${PID_FILE}" 2>/dev/null || true
  wait "${APP_PID}"
  RC=$?
  rm -f "${PID_FILE}" "${HEARTBEAT_FILE}" 2>/dev/null || true
  stop_afp_helper
  log "addin session exited rc=${RC}"
  printf 'state=stopped\nmode=addin\nrc=%s\n' "${RC}" > "${STATUS_FILE}" 2>/dev/null || true
  exit "${RC}"
fi

# Standalone fallback: Launcher tap is the save-first commitment.
# No fake pre-takeover Cancel popup. Watchdog guarantees idempotent restore.
MPC_UNIT="$(detect_mpc_unit)"
WD_PID=""
CLEANED_UP=0

cleanup_standalone() {
  EXIT_RC="${1:-1}"
  if [ "${CLEANED_UP}" -eq 1 ]; then
    return 0
  fi
  CLEANED_UP=1
  rm -f "${PID_FILE}" "${HEARTBEAT_FILE}" 2>/dev/null || true
  # Signal watchdog loop to stop gracefully without killing an in-flight restore.
  : > "${WD_STOP_FLAG}" 2>/dev/null || true
  if [ -n "${WD_PID}" ]; then
    wait "${WD_PID}" 2>/dev/null || true
  fi
  rm -f "${WD_STOP_FLAG}" 2>/dev/null || true
  stop_afp_helper
  # Always run watchdog restore via `sh` so vfat/noexec SD/USB drives work.
  sh "${WATCHDOG}" --restore "${LOG_FILE}" "${STATUS_FILE}" "${EXIT_RC}" "${MPC_UNIT}"
}

trap 'cleanup_standalone 130; exit 130' INT TERM HUP

log "mode=standalone_takeover (stopping unit=${MPC_UNIT:-none} via systemctl)"
printf 'state=starting\nmode=standalone\nunit=%s\n' "${MPC_UNIT:-none}" > "${STATUS_FILE}" 2>/dev/null || true

if [ -n "${MPC_UNIT}" ]; then
  systemctl stop "${MPC_UNIT}" >> "${LOG_FILE}" 2>&1 || log "WARN: systemctl stop ${MPC_UNIT} returned nonzero"
else
  log "WARN: systemctl not found; standalone MPC stop unverified on this host"
fi

ORPHAN_PIDS="$(detect_orphaned_mpc | tr '\n' ' ' | sed 's/[[:space:]]*$//')"
if [ -n "${ORPHAN_PIDS}" ]; then
  log "ERROR: orphaned MPC process still running (pids=${ORPHAN_PIDS}); aborting standalone takeover to avoid killing it or DRM Permission denied"
  printf 'state=error\nreason=orphaned_mpc_running\npids=%s\n' "${ORPHAN_PIDS}" > "${STATUS_FILE}" 2>/dev/null || true
  exit 1
fi

rm -f "${WD_STOP_FLAG}" "${HEARTBEAT_FILE}" 2>/dev/null || true
date +%s > "${HEARTBEAT_FILE}" 2>/dev/null || true

start_afp_helper
"${APP_BIN}" --mode takeover --log "${LOG_FILE}" >> "${LOG_FILE}" 2>&1 &
APP_PID=$!
echo "${APP_PID}" > "${PID_FILE}" 2>/dev/null || true

sh "${WATCHDOG}" --arm "${LOG_FILE}" "${STATUS_FILE}" "${MPC_UNIT}" &
WD_PID=$!

wait "${APP_PID}"
RC=$?
cleanup_standalone "${RC}"
trap - INT TERM HUP
exit "${RC}"
