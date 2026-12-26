#!/bin/sh
# Idempotent watchdog and MPC (acvs / inmusic-mpc) restore script for standalone fallback.
# Always invoked via `sh watchdog.sh` from run.sh so vfat/noexec drives work.
# Must NEVER leave a stranded black screen.

set -u

RESTORE_LOCK_DIR="/tmp/cratebridge.restored.lock"
RESTORE_DONE_FLAG="/tmp/cratebridge.restored"
PID_FILE="/tmp/cratebridge.pid"
HEARTBEAT_FILE="/tmp/cratebridge.heartbeat"
WD_STOP_FLAG="/tmp/cratebridge.wd-stop"
TIMEOUT_SEC=30

log() {
  LOG_TARGET="${1:-/dev/null}"
  shift || true
  printf '%s [watchdog.sh] %s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ 2>/dev/null || echo unknown)" "$*" >> "${LOG_TARGET}" 2>/dev/null || true
}

resolve_mpc_unit() {
  REQ_UNIT="${1:-}"
  if [ -n "${REQ_UNIT}" ]; then
    echo "${REQ_UNIT}"
    return 0
  fi
  if ! command -v systemctl >/dev/null 2>&1; then
    echo ""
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

do_restore() {
  LOG_TARGET="${1:-/dev/null}"
  STATUS_TARGET="${2:-/tmp/cratebridge.status}"
  EXIT_RC="${3:-unknown}"
  UNIT_ARG="${4:-}"

  if [ -f "${RESTORE_DONE_FLAG}" ]; then
    log "${LOG_TARGET}" "restore already completed (idempotent skip)"
    return 0
  fi

  # Atomic mkdir prevents concurrent run.sh/watchdog restores from double-running.
  if ! mkdir "${RESTORE_LOCK_DIR}" 2>/dev/null; then
    log "${LOG_TARGET}" "restore already in progress (waiting briefly)"
    TRIES=0
    while [ -d "${RESTORE_LOCK_DIR}" ] && [ "${TRIES}" -lt 20 ]; do
      sleep 1
      TRIES=$((TRIES + 1))
    done
    return 0
  fi

  MPC_UNIT="$(resolve_mpc_unit "${UNIT_ARG}")"
  log "${LOG_TARGET}" "restoring unit=${MPC_UNIT:-none} after exit rc=${EXIT_RC}"

  RESTORE_OK=0
  if [ -n "${MPC_UNIT}" ]; then
    if systemctl start "${MPC_UNIT}" >> "${LOG_TARGET}" 2>&1; then
      RESTORE_OK=1
    else
      log "${LOG_TARGET}" "WARN: systemctl start ${MPC_UNIT} returned nonzero"
      if [ "${MPC_UNIT}" = "acvs" ] && systemctl list-unit-files inmusic-mpc.service 2>/dev/null | grep -q '^inmusic-mpc\.service'; then
        log "${LOG_TARGET}" "fallback: starting inmusic-mpc"
        if systemctl start inmusic-mpc >> "${LOG_TARGET}" 2>&1; then
          MPC_UNIT="inmusic-mpc"
          RESTORE_OK=1
        else
          log "${LOG_TARGET}" "ERROR: systemctl start inmusic-mpc also returned nonzero"
        fi
      fi
    fi
  else
    log "${LOG_TARGET}" "WARN: systemctl not found; restore unverified on this host"
  fi

  if [ "${RESTORE_OK}" -eq 1 ]; then
    : > "${RESTORE_DONE_FLAG}" 2>/dev/null || true
    printf 'state=restored\nunit=%s\nrc=%s\n' "${MPC_UNIT}" "${EXIT_RC}" > "${STATUS_TARGET}" 2>/dev/null || true
  else
    printf 'state=restore_failed\nunit=%s\nrc=%s\n' "${MPC_UNIT:-none}" "${EXIT_RC}" > "${STATUS_TARGET}" 2>/dev/null || true
  fi
  rm -f "${PID_FILE}" "${HEARTBEAT_FILE}" 2>/dev/null || true
  rmdir "${RESTORE_LOCK_DIR}" 2>/dev/null || true
}

case "${1:-}" in
  --arm)
    LOG_TARGET="${2:-/dev/null}"
    STATUS_TARGET="${3:-/tmp/cratebridge.status}"
    UNIT_ARG="${4:-}"
    rm -f "${RESTORE_DONE_FLAG}" 2>/dev/null || true
    rmdir "${RESTORE_LOCK_DIR}" 2>/dev/null || true
    log "${LOG_TARGET}" "watchdog armed timeout=${TIMEOUT_SEC}s unit=${UNIT_ARG:-auto}"
    sleep 2
    while [ -f "${PID_FILE}" ] && [ ! -f "${WD_STOP_FLAG}" ]; do
      PID="$(cat "${PID_FILE}" 2>/dev/null || true)"
      if [ -z "${PID}" ] || ! kill -0 "${PID}" 2>/dev/null; then
        if [ -f "${WD_STOP_FLAG}" ]; then
          exit 0
        fi
        do_restore "${LOG_TARGET}" "${STATUS_TARGET}" "crash" "${UNIT_ARG}"
        exit 0
      fi
      if [ -f "${HEARTBEAT_FILE}" ]; then
        NOW="$(date +%s 2>/dev/null || echo 0)"
        HB="$(cat "${HEARTBEAT_FILE}" 2>/dev/null || echo 0)"
        if [ "${NOW}" -gt 0 ] && [ "${HB}" -gt 0 ] && [ $((NOW - HB)) -gt "${TIMEOUT_SEC}" ]; then
          log "${LOG_TARGET}" "hang detected (no heartbeat > ${TIMEOUT_SEC}s); killing pid=${PID}"
          kill -TERM "${PID}" 2>/dev/null || true
          sleep 2
          kill -KILL "${PID}" 2>/dev/null || true
          do_restore "${LOG_TARGET}" "${STATUS_TARGET}" "hang" "${UNIT_ARG}"
          exit 0
        fi
      fi
      sleep 2
    done
    ;;
  --restore)
    do_restore "${2:-/dev/null}" "${3:-/tmp/cratebridge.status}" "${4:-0}" "${5:-}"
    ;;
  *)
    echo "usage: watchdog.sh --arm <log> <status> [unit] | --restore <log> <status> [rc] [unit]" >&2
    exit 2
    ;;
esac
