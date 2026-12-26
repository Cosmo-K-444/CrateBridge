#!/bin/sh
# Idempotent watchdog and MPC (acvs) restore script for standalone fallback.
# Must NEVER leave a stranded black screen.

set -u

RESTORE_LOCK="/tmp/cratebridge.restored"
PID_FILE="/tmp/cratebridge.pid"
HEARTBEAT_FILE="/tmp/cratebridge.heartbeat"
TIMEOUT_SEC=30

log() {
  LOG_TARGET="${1:-/dev/null}"
  shift || true
  printf '%s [watchdog.sh] %s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ 2>/dev/null || echo unknown)" "$*" >> "${LOG_TARGET}" 2>/dev/null || true
}

do_restore() {
  LOG_TARGET="${1:-/dev/null}"
  STATUS_TARGET="${2:-/tmp/cratebridge.status}"
  EXIT_RC="${3:-unknown}"

  if [ -f "${RESTORE_LOCK}" ]; then
    log "${LOG_TARGET}" "restore already completed (idempotent skip)"
    return 0
  fi
  : > "${RESTORE_LOCK}" 2>/dev/null || true

  log "${LOG_TARGET}" "restoring acvs after exit rc=${EXIT_RC}"
  if command -v systemctl >/dev/null 2>&1; then
    systemctl start acvs >> "${LOG_TARGET}" 2>&1 || log "${LOG_TARGET}" "WARN: systemctl start acvs returned nonzero"
  else
    log "${LOG_TARGET}" "WARN: systemctl not found; restore unverified on this host"
  fi
  printf 'state=restored\nrc=%s\n' "${EXIT_RC}" > "${STATUS_TARGET}" 2>/dev/null || true
  rm -f "${PID_FILE}" "${HEARTBEAT_FILE}" 2>/dev/null || true
}

case "${1:-}" in
  --arm)
    LOG_TARGET="${2:-/dev/null}"
    STATUS_TARGET="${3:-/tmp/cratebridge.status}"
    rm -f "${RESTORE_LOCK}" 2>/dev/null || true
    log "${LOG_TARGET}" "watchdog armed timeout=${TIMEOUT_SEC}s"
    sleep 2
    while [ -f "${PID_FILE}" ]; do
      PID="$(cat "${PID_FILE}" 2>/dev/null || true)"
      if [ -z "${PID}" ] || ! kill -0 "${PID}" 2>/dev/null; then
        do_restore "${LOG_TARGET}" "${STATUS_TARGET}" "crash"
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
          do_restore "${LOG_TARGET}" "${STATUS_TARGET}" "hang"
          exit 0
        fi
      fi
      sleep 2
    done
    ;;
  --restore)
    do_restore "${2:-/dev/null}" "${3:-/tmp/cratebridge.status}" "${4:-0}"
    ;;
  *)
    echo "usage: watchdog.sh --arm <log> <status> | --restore <log> <status> [rc]" >&2
    exit 2
    ;;
esac
