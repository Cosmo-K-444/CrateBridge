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
WATCHDOG="${SCRIPT_DIR}/watchdog.sh"
SHIM_READY_FILE="${CB_SHIM_READY_FILE:-/run/cratebridge-page/shim.ready}"
RUN_SYSTEMD_DIR="${CB_RUN_SYSTEMD_DIR:-/run/systemd/system}"
ETC_SYSTEMD_DIR="${CB_ETC_SYSTEMD_DIR:-/etc/systemd/system}"
PROC_ROOT="${CB_PROC_ROOT:-/proc}"
ALLOW_STANDALONE_FALLBACK="${CB_ALLOW_STANDALONE_FALLBACK:-0}"
SHIM_WAIT_RETRIES="${CB_SHIM_WAIT_RETRIES:-2}"
PID_FILE="/tmp/cratebridge.pid"
BIN_STAMP_FILE="/tmp/cratebridge.bin-stamp"
HEARTBEAT_FILE="/tmp/cratebridge.heartbeat"
WD_STOP_FLAG="/tmp/cratebridge.wd-stop"
STATUS_FILE="${CB_STATUS_FILE:-/tmp/cratebridge.status}"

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

resolve_active_mpc_pid() {
  UNIT_NAME="$(detect_mpc_unit)"
  if command -v systemctl >/dev/null 2>&1 && [ -n "${UNIT_NAME}" ]; then
    MAIN_PID="$(systemctl show -p MainPID --value "${UNIT_NAME}" 2>/dev/null || true)"
    case "${MAIN_PID}" in
      ''|0|*[!0-9]*) ;;
      *)
        echo "${MAIN_PID}"
        return 0
        ;;
    esac
  fi
  detect_orphaned_mpc | tr '\n' ' ' | sed 's/[[:space:]]*$//'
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
  if [ -d "${SCRIPT_DIR}/lib" ]; then
    cp "${SCRIPT_DIR}/lib/"* "${RUNTIME_DIR}/lib/" 2>/dev/null || true
  fi
  chmod +x "${RUNTIME_DIR}/cratebridge" 2>/dev/null || true
  APP_BIN="${RUNTIME_DIR}/cratebridge"
  export LD_LIBRARY_PATH="${RUNTIME_DIR}/lib${LD_LIBRARY_PATH:+:${LD_LIBRARY_PATH}}"
  return 0
}

bin_stamp_for() {
  TARGET_FILE="$1"
  [ -f "${TARGET_FILE}" ] || { echo ""; return 0; }
  S="$(stat -c '%s:%Y' "${TARGET_FILE}" 2>/dev/null || true)"
  if [ -n "${S}" ]; then
    echo "${S}"
    return 0
  fi
  BYTES="$(wc -c < "${TARGET_FILE}" 2>/dev/null | tr -d '[:space:]' || echo 0)"
  echo "${BYTES}"
}

APP_VERSION="$(cat "${SCRIPT_DIR}/VERSION" 2>/dev/null | tr -d '\r\n' || true)"
[ -n "${APP_VERSION}" ] || APP_VERSION="0.1.0"
log "start version=${APP_VERSION} srcdir=${SCRIPT_DIR} args=$*"

sha256_of() {
  [ -f "$1" ] || { echo ""; return 0; }
  sha256sum "$1" 2>/dev/null | awk '{print $1}' || true
}

preserve_copy_tree() {
  SRC_TREE="$1"
  DST_TREE="$2"
  [ -d "${SRC_TREE}" ] || return 1
  mkdir -p "${DST_TREE}" 2>/dev/null || return 1
  for ENTRY in "${SRC_TREE}"/*; do
    [ -e "${ENTRY}" ] || continue
    BASE="$(basename "${ENTRY}")"
    case "${BASE}" in
      .update|cratebridge-settings.json|cratebridge.log|cratebridge-tags.json|cratebridge.vault|cratebridge.autounlock|models|screenshots)
        continue
        ;;
    esac
    if [ -d "${ENTRY}" ]; then
      cp -rf "${ENTRY}" "${DST_TREE}/" 2>/dev/null || return 1
    else
      cp -f "${ENTRY}" "${DST_TREE}/${BASE}" 2>/dev/null || return 1
    fi
  done
  return 0
}

rollback_update_if_pending() {
  UPD_DIR="${SCRIPT_DIR}/.update"
  if [ -f "${UPD_DIR}/verify.pending" ] && [ -d "${UPD_DIR}/backup" ]; then
    log "WARN: previous update did not verify cleanly; rolling back from .update/backup"
    preserve_copy_tree "${UPD_DIR}/backup" "${SCRIPT_DIR}" || true
    rm -f "${UPD_DIR}/verify.pending" "${UPD_DIR}/apply.ready" 2>/dev/null || true
    : > /tmp/cratebridge.update-rolled-back 2>/dev/null || true
  fi
}

apply_staged_update() {
  UPD_DIR="${SCRIPT_DIR}/.update"
  READY_FILE="${UPD_DIR}/apply.ready"
  [ -f "${READY_FILE}" ] || return 1
  STAGE_DIR="$(sed -n 's/^stage_dir=//p' "${READY_FILE}" 2>/dev/null | head -n 1 || true)"
  [ -n "${STAGE_DIR}" ] || STAGE_DIR="${UPD_DIR}/stage"
  if [ ! -f "${STAGE_DIR}/cratebridge" ] || [ ! -f "${STAGE_DIR}/run.sh" ]; then
    log "ERROR: staged update missing cratebridge or run.sh in ${STAGE_DIR}"
    return 1
  fi

  log "applying staged update from ${STAGE_DIR}"
  rm -rf "${UPD_DIR}/backup" 2>/dev/null || true
  preserve_copy_tree "${SCRIPT_DIR}" "${UPD_DIR}/backup" || {
    log "ERROR: failed creating .update/backup"
    return 1
  }

  ADDIN_DST="${CB_ADDIN_DST:-}"
  VFS_RT_LIB="/tmp/cratebridge-vfs-runtime/lib"
  if [ -z "${ADDIN_DST}" ]; then
    if [ -d /data/mpc-addins ] && [ -w /data/mpc-addins ]; then
      ADDIN_DST="/data/mpc-addins/cratebridge"
    elif [ -d /data ] && [ -w /data ]; then
      ADDIN_DST="/data/mpc-addins/cratebridge"
    else
      ADDIN_DST="${VFS_RT_LIB}"
    fi
  fi
  SO_CHANGED=0
  DAEMON_CHANGED=0

  if [ -f "${STAGE_DIR}/cratebridge-daemon" ]; then
    OLD_D="$(sha256_of "${SCRIPT_DIR}/cratebridge-daemon")"
    NEW_D="$(sha256_of "${STAGE_DIR}/cratebridge-daemon")"
    if [ -n "${NEW_D}" ] && [ "${OLD_D}" != "${NEW_D}" ]; then
      DAEMON_CHANGED=1
    fi
  fi

  for SO_REL in \
    "lib/libcratebridge_vfs.so" \
    "lib/libcratebridge_dispswap.so" \
    "lib/libcratebridge_audio.so" \
    "startup-addin/device-restore/cb_restore.so"; do
    NEW_SO="${STAGE_DIR}/${SO_REL}"
    [ -f "${NEW_SO}" ] || continue
    SO_NAME="$(basename "${SO_REL}")"
    NEW_H="$(sha256_of "${NEW_SO}")"
    CUR_H=""
    if [ -f "${ADDIN_DST}/${SO_NAME}" ]; then
      CUR_H="$(sha256_of "${ADDIN_DST}/${SO_NAME}")"
    elif [ "${SO_NAME}" = "libcratebridge_vfs.so" ] && [ -f "${VFS_RT_LIB}/libcratebridge_vfs.so" ]; then
      CUR_H="$(sha256_of "${VFS_RT_LIB}/libcratebridge_vfs.so")"
    elif [ -f "${SCRIPT_DIR}/${SO_REL}" ]; then
      CUR_H="$(sha256_of "${SCRIPT_DIR}/${SO_REL}")"
    fi
    if [ -n "${NEW_H}" ] && [ "${NEW_H}" != "${CUR_H}" ]; then
      SO_CHANGED=1
    fi
  done

  preserve_copy_tree "${STAGE_DIR}" "${SCRIPT_DIR}" || {
    log "ERROR: failed copying staged update; rolling back"
    preserve_copy_tree "${UPD_DIR}/backup" "${SCRIPT_DIR}" || true
    return 1
  }
  chmod +x "${SCRIPT_DIR}/cratebridge" "${SCRIPT_DIR}/cratebridge-daemon" \
    "${SCRIPT_DIR}/run.sh" "${SCRIPT_DIR}/watchdog.sh" 2>/dev/null || true

  if [ "${DAEMON_CHANGED}" -eq 1 ] && command -v systemctl >/dev/null 2>&1; then
    if systemctl is-active --quiet cratebridge-daemon.service 2>/dev/null; then
      log "cratebridge-daemon updated; restarting cratebridge-daemon.service"
      systemctl restart cratebridge-daemon.service >> "${LOG_FILE}" 2>&1 || true
    fi
  fi

  if [ "${SO_CHANGED}" -eq 1 ]; then
    log "add-in .so changed; staging .so files safely without stopping acvs (Restart MPC required)"
    mkdir -p "${ADDIN_DST}" 2>/dev/null || true
    if [ -d "${ADDIN_DST}" ] && [ -w "${ADDIN_DST}" ]; then
      [ -f "${SCRIPT_DIR}/lib/libcratebridge_dispswap.so" ] && cp -f "${SCRIPT_DIR}/lib/libcratebridge_dispswap.so" "${ADDIN_DST}/" 2>/dev/null || true
      [ -f "${SCRIPT_DIR}/lib/libcratebridge_audio.so" ] && cp -f "${SCRIPT_DIR}/lib/libcratebridge_audio.so" "${ADDIN_DST}/" 2>/dev/null || true
      [ -f "${SCRIPT_DIR}/startup-addin/device-restore/cb_restore.so" ] && cp -f "${SCRIPT_DIR}/startup-addin/device-restore/cb_restore.so" "${ADDIN_DST}/" 2>/dev/null || true
    fi
    if [ -d "${VFS_RT_LIB}" ] && [ -w "${VFS_RT_LIB}" ]; then
      [ -f "${SCRIPT_DIR}/lib/libcratebridge_vfs.so" ] && cp -f "${SCRIPT_DIR}/lib/libcratebridge_vfs.so" "${VFS_RT_LIB}/" 2>/dev/null || true
      [ -f "${SCRIPT_DIR}/lib/libcratebridge_dispswap.so" ] && cp -f "${SCRIPT_DIR}/lib/libcratebridge_dispswap.so" "${VFS_RT_LIB}/" 2>/dev/null || true
      [ -f "${SCRIPT_DIR}/lib/libcratebridge_audio.so" ] && cp -f "${SCRIPT_DIR}/lib/libcratebridge_audio.so" "${VFS_RT_LIB}/" 2>/dev/null || true
    fi
    DEV_SRC="${SCRIPT_DIR}/startup-addin/device-restore"
    for S_ROOT in /nvme /sdcard /storage; do
      [ -d "${S_ROOT}/MPC Documents" ] && [ -w "${S_ROOT}" ] || continue
      DEV_DST="${S_ROOT}/MPC Documents/Devices/CrateBridge Restore"
      if [ ! -f /data/cratebridge-places.disabled ] && mkdir -p "${DEV_DST}" 2>/dev/null; then
        rm -f "${DEV_DST}/cb_restore.ini" "${DEV_DST}/cb_restore.lua" "${DEV_DST}/cb_restore.so" 2>/dev/null || true
        [ -f "${DEV_SRC}/addin_restore.ini.txt" ] && cp -f "${DEV_SRC}/addin_restore.ini.txt" "${DEV_DST}/addin_restore.ini" 2>/dev/null || true
        [ -f "${DEV_SRC}/addin_restore.lua" ] && cp -f "${DEV_SRC}/addin_restore.lua" "${DEV_DST}/addin_restore.lua" 2>/dev/null || true
        [ -f "${DEV_SRC}/cb_restore.so" ] && cp -f "${DEV_SRC}/cb_restore.so" "${DEV_DST}/addin_restore.so" 2>/dev/null || true
        chmod 755 "${DEV_DST}/addin_restore.so" 2>/dev/null || true
      fi
      break
    done
    CUR_MPC_PID=""
    if [ -f "${SHIM_READY_FILE}" ]; then
      CUR_MPC_PID="$(awk -F= '$1=="pid"{print $2; exit}' "${SHIM_READY_FILE}" 2>/dev/null || true)"
    fi
    if [ -z "${CUR_MPC_PID}" ]; then
      CUR_MPC_PID="$(resolve_active_mpc_pid)"
    fi
    CUR_MPC_PID="$(printf '%s' "${CUR_MPC_PID}" | awk '{print $1}')"
    if [ -n "${CUR_MPC_PID}" ]; then
      printf 'mpc_pid=%s\n' "${CUR_MPC_PID}" > /tmp/cratebridge.reboot-mpc-required 2>/dev/null || true
    else
      rm -f /tmp/cratebridge.reboot-mpc-required 2>/dev/null || true
    fi
  else
    log "add-in .so unchanged; skipping install-addin and keeping acvs untouched"
  fi

  : > "${UPD_DIR}/verify.pending" 2>/dev/null || true
  rm -f "${READY_FILE}" 2>/dev/null || true
  rm -rf "${UPD_DIR}/stage" 2>/dev/null || true
  return 0
}

perform_uninstall() {
  REQ_FILE="/tmp/cratebridge.uninstall-request"
  UN_MODE="keep"
  SHOT_DIR=""
  if [ -f "${REQ_FILE}" ]; then
    UN_MODE="$(sed -n 's/^mode=//p' "${REQ_FILE}" 2>/dev/null | head -n 1 || true)"
    SHOT_DIR="$(sed -n 's/^shot_dir=//p' "${REQ_FILE}" 2>/dev/null | head -n 1 || true)"
    rm -f "${REQ_FILE}" 2>/dev/null || true
  fi
  [ "${UN_MODE}" = "purge" ] || UN_MODE="keep"

  DRIVE_ROOT="$(cd "${SCRIPT_DIR}/../.." && pwd)"
  TMP_UNINSTALL="/tmp/cb-uninstall.sh"
  LOG_FILE="/dev/null"
  cd /tmp 2>/dev/null || true

  if [ -f "${SCRIPT_DIR}/startup-addin/uninstall-addin.sh" ]; then
    cp -f "${SCRIPT_DIR}/startup-addin/uninstall-addin.sh" "${TMP_UNINSTALL}" 2>/dev/null || true
    chmod +x "${TMP_UNINSTALL}" 2>/dev/null || true
    if [ "${UN_MODE}" = "purge" ]; then
      sh "${TMP_UNINSTALL}" --autorun "${DRIVE_ROOT}/autorun.sh" --purge-data >/dev/null 2>&1 || true
    else
      sh "${TMP_UNINSTALL}" --autorun "${DRIVE_ROOT}/autorun.sh" >/dev/null 2>&1 || true
    fi
    rm -f "${TMP_UNINSTALL}" 2>/dev/null || true
  fi

  if [ "${UN_MODE}" = "purge" ]; then
    if [ -n "${SHOT_DIR}" ] && [ "$(basename "${SHOT_DIR}" 2>/dev/null || true)" = "screenshots" ] && [ -d "${SHOT_DIR}" ]; then
      rm -rf "${SHOT_DIR}" 2>/dev/null || true
    fi
    rm -rf "${SCRIPT_DIR}" 2>/dev/null || true
  else
    rm -rf "${SCRIPT_DIR}/lib" "${SCRIPT_DIR}/startup-addin" "${SCRIPT_DIR}/.update" 2>/dev/null || true
    rm -f "${SCRIPT_DIR}/cratebridge" "${SCRIPT_DIR}/cratebridge-daemon" \
          "${SCRIPT_DIR}/run.sh" "${SCRIPT_DIR}/watchdog.sh" \
          "${SCRIPT_DIR}/VERSION" "${SCRIPT_DIR}/button.png" \
          "${SCRIPT_DIR}/launcher.json" "${SCRIPT_DIR}/cratebridge.log" 2>/dev/null || true
  fi
  return 0
}

if [ "${1:-}" = "--apply-update" ]; then
  apply_staged_update
  exit $?
fi

POST_UPDATE="${CB_POST_UPDATE:-0}"
export CB_POST_UPDATE=0
if [ "${POST_UPDATE}" != "1" ]; then
  rollback_update_if_pending
fi

CUR_BIN_STAMP="$(bin_stamp_for "${SCRIPT_DIR}/cratebridge")"

# Single-instance guard (restart if on-disk launcher binary changed).
if [ -f "${PID_FILE}" ]; then
  OLD_PID="$(cat "${PID_FILE}" 2>/dev/null || true)"
  if [ -n "${OLD_PID}" ] && kill -0 "${OLD_PID}" 2>/dev/null; then
    OLD_BIN_STAMP="$(cat "${BIN_STAMP_FILE}" 2>/dev/null || true)"
    if [ -n "${CUR_BIN_STAMP}" ] && [ "${CUR_BIN_STAMP}" = "${OLD_BIN_STAMP}" ]; then
      log "already running pid=${OLD_PID}; sending USR1 to focus"
      kill -USR1 "${OLD_PID}" 2>/dev/null || true
      exit 0
    fi
    log "binary updated (${OLD_BIN_STAMP:-none} -> ${CUR_BIN_STAMP:-none}); restarting pid=${OLD_PID}"
    kill -TERM "${OLD_PID}" 2>/dev/null || true
    WAIT_STOP=0
    while [ "${WAIT_STOP}" -lt 25 ] && kill -0 "${OLD_PID}" 2>/dev/null; do
      sleep 0.1 2>/dev/null || sleep 1
      WAIT_STOP=$((WAIT_STOP + 1))
    done
    if kill -0 "${OLD_PID}" 2>/dev/null; then
      kill -KILL "${OLD_PID}" 2>/dev/null || true
      WAIT_STOP=0
      while [ "${WAIT_STOP}" -lt 10 ] && kill -0 "${OLD_PID}" 2>/dev/null; do
        sleep 0.1 2>/dev/null || break
        WAIT_STOP=$((WAIT_STOP + 1))
      done
    fi
  fi
  rm -f "${PID_FILE}" "${BIN_STAMP_FILE}" 2>/dev/null || true
fi

if ! stage_runtime || [ ! -x "${APP_BIN}" ]; then
  log "ERROR: failed to prepare executable binary: ${APP_BIN}"
  printf 'state=error\nreason=missing_or_noexec_binary\n' > "${STATUS_FILE}" 2>/dev/null || true
  exit 1
fi

# Verify /run/cratebridge-page/shim.ready matches ABI=1 and the live MPC PID.
shim_ready_matches_mpc() {
  [ -f "${SHIM_READY_FILE}" ] || return 1
  READY_ABI="$(sed -n 's/^abi=//p' "${SHIM_READY_FILE}" 2>/dev/null | head -n 1 || true)"
  READY_PID="$(sed -n 's/^pid=//p' "${SHIM_READY_FILE}" 2>/dev/null | head -n 1 || true)"
  [ "${READY_ABI}" = "1" ] || return 1
  case "${READY_PID}" in
    ''|*[!0-9]*) return 1 ;;
  esac
  kill -0 "${READY_PID}" 2>/dev/null || return 1
  ACTIVE_PIDS="$(resolve_active_mpc_pid)"
  for P in ${ACTIVE_PIDS}; do
    if [ "${P}" = "${READY_PID}" ]; then
      return 0
    fi
  done
  return 1
}

dispswap_mapped_in_mpc() {
  ACTIVE_PIDS="$(resolve_active_mpc_pid)"
  for P in ${ACTIVE_PIDS}; do
    MAPS_FILE="${PROC_ROOT}/${P}/maps"
    if [ -r "${MAPS_FILE}" ] && grep -q 'libcratebridge_dispswap' "${MAPS_FILE}" 2>/dev/null; then
      return 0
    fi
  done
  return 1
}

dispswap_listed_in_addins_conf() {
  UNIT_NAME="$(detect_mpc_unit)"
  CONF_UNIT="${UNIT_NAME:-acvs}"
  for CONF in \
    "${RUN_SYSTEMD_DIR}/${CONF_UNIT}.service.d/90-mpc-addins.conf" \
    "${ETC_SYSTEMD_DIR}/${CONF_UNIT}.service.d/90-mpc-addins.conf"; do
    [ -f "${CONF}" ] || continue
    PATHS="$(awk '
      /^[[:space:]]*(#[[:space:]]*lib:|Environment=.*LD_PRELOAD=)/ {
        line = $0
        sub(/^[^=]*=/, "", line)
        sub(/^#[[:space:]]*lib:[[:space:]]*/, "", line)
        gsub(/"/, "", line)
        n = split(line, a, /[:[:space:]]+/)
        for (i = 1; i <= n; i++) {
          if (a[i] ~ /libcratebridge_dispswap\.so$/) print a[i]
        }
      }
    ' "${CONF}" 2>/dev/null || true)"
    for SO_P in ${PATHS}; do
      if [ -f "${SO_P}" ]; then
        return 0
      fi
    done
  done
  return 1
}

dispswap_guard_active() {
  if dispswap_mapped_in_mpc || dispswap_listed_in_addins_conf; then
    return 0
  fi
  return 1
}

# Hybrid overlay mode: libcratebridge_dispswap.so is live inside MPC.
# Option B safety guard: if dispswap is mapped in MPC or listed in
# 90-mpc-addins.conf, retry shim.ready briefly (~2s) and refuse to stop acvs
# unless CB_ALLOW_STANDALONE_FALLBACK=1 is explicitly set.
SHIM_OK=0
if shim_ready_matches_mpc; then
  SHIM_OK=1
elif dispswap_guard_active; then
  WAIT_LIMIT="${SHIM_WAIT_RETRIES}"
  if [ "${POST_UPDATE}" = "1" ] && [ "${WAIT_LIMIT}" -lt 8 ]; then
    WAIT_LIMIT=8
  fi
  WAIT_I=0
  while [ "${WAIT_I}" -lt "${WAIT_LIMIT}" ]; do
    sleep 1
    WAIT_I=$((WAIT_I + 1))
    if shim_ready_matches_mpc; then
      SHIM_OK=1
      break
    fi
  done
fi

if [ "${SHIM_OK}" -eq 1 ]; then
  log "mode=overlay_dispswap (acvs not stopped)"
  printf 'state=running\nmode=addin\n' > "${STATUS_FILE}" 2>/dev/null || true
  if command -v renice >/dev/null 2>&1; then renice -n 0 -p $$ >/dev/null 2>&1 || true; fi
  "${APP_BIN}" --mode overlay --log "${LOG_FILE}" >> "${LOG_FILE}" 2>&1 &
  APP_PID=$!
  echo "${APP_PID}" > "${PID_FILE}" 2>/dev/null || true
  printf '%s' "${CUR_BIN_STAMP}" > "${BIN_STAMP_FILE}" 2>/dev/null || true
  wait "${APP_PID}"
  RC=$?
  rm -f "${PID_FILE}" "${BIN_STAMP_FILE}" "${HEARTBEAT_FILE}" 2>/dev/null || true
  log "addin session exited rc=${RC}"
  if [ "${RC}" -eq 42 ] && [ -f "${SCRIPT_DIR}/.update/apply.ready" ]; then
    if apply_staged_update; then
      exec env CB_POST_UPDATE=1 sh "${SCRIPT_DIR}/run.sh"
    fi
  fi
  if [ "${RC}" -eq 43 ]; then
    perform_uninstall
    exit 0
  fi
  printf 'state=stopped\nmode=addin\nrc=%s\n' "${RC}" > "${STATUS_FILE}" 2>/dev/null || true
  exit "${RC}"
fi

if dispswap_guard_active; then
  MPC_UNIT="$(detect_mpc_unit)"
  if [ "${ALLOW_STANDALONE_FALLBACK}" != "1" ]; then
    log "ERROR: dispswap_loaded_but_not_ready; refusing to stop ${MPC_UNIT:-acvs} (set CB_ALLOW_STANDALONE_FALLBACK=1 to override)"
    printf 'state=error\nreason=dispswap_not_ready\n' > "${STATUS_FILE}" 2>/dev/null || true
    exit 1
  fi
  log "WARN: CB_ALLOW_STANDALONE_FALLBACK=1 set; proceeding to standalone takeover despite dispswap"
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

# Fresh install / post-uninstall: auto-install startup add-ins unless user opted out,
# so watchdog restore starts acvs with overlay + VFS + audio loaded for all next launches.
PLACES_DISABLED_FILE="/data/cratebridge-places.disabled"
OVERLAY_TOAST_FLAG="/tmp/cratebridge.overlay-installed-toast"
if [ ! -f "${PLACES_DISABLED_FILE}" ] && [ -f "${SCRIPT_DIR}/startup-addin/install-addin.sh" ]; then
  if sh "${SCRIPT_DIR}/startup-addin/install-addin.sh" --install >> "${LOG_FILE}" 2>&1; then
    : > "${OVERLAY_TOAST_FLAG}" 2>/dev/null || true
    log "auto-installed startup add-in (overlay active on MPC restore)"
  else
    log "WARN: auto-install of startup add-in returned nonzero"
  fi
fi

ORPHAN_PIDS="$(detect_orphaned_mpc | tr '\n' ' ' | sed 's/[[:space:]]*$//')"
if [ -n "${ORPHAN_PIDS}" ]; then
  log "ERROR: orphaned MPC process still running (pids=${ORPHAN_PIDS}); aborting standalone takeover to avoid killing it or DRM Permission denied"
  printf 'state=error\nreason=orphaned_mpc_running\npids=%s\n' "${ORPHAN_PIDS}" > "${STATUS_FILE}" 2>/dev/null || true
  exit 1
fi

rm -f "${WD_STOP_FLAG}" "${HEARTBEAT_FILE}" 2>/dev/null || true
date +%s > "${HEARTBEAT_FILE}" 2>/dev/null || true

"${APP_BIN}" --mode takeover --log "${LOG_FILE}" >> "${LOG_FILE}" 2>&1 &
APP_PID=$!
echo "${APP_PID}" > "${PID_FILE}" 2>/dev/null || true

sh "${WATCHDOG}" --arm "${LOG_FILE}" "${STATUS_FILE}" "${MPC_UNIT}" &
WD_PID=$!

wait "${APP_PID}"
RC=$?
UPDATE_APPLIED=0
if [ "${RC}" -eq 42 ] && [ -f "${SCRIPT_DIR}/.update/apply.ready" ]; then
  if apply_staged_update; then
    UPDATE_APPLIED=1
  fi
fi
cleanup_standalone "${RC}"
trap - INT TERM HUP
if [ "${UPDATE_APPLIED}" -eq 1 ]; then
  exec env CB_POST_UPDATE=1 sh "${SCRIPT_DIR}/run.sh"
fi
if [ "${RC}" -eq 43 ]; then
  perform_uninstall
  exit 0
fi
exit "${RC}"
