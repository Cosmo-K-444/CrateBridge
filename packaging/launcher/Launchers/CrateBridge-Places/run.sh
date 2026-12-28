#!/bin/sh
# One-tap MPC 3.11 Launcher shortcut to enable CrateBridge Places VFS.
# Never stops acvs upfront when Places VFS is already live.
# If Places VFS is inactive, requires explicit Proceed / Cancel confirmation
# before running install-addin.sh --install and a detached `setsid` restart
# of MPC (acvs / inmusic-mpc), because restarting MPC closes any unsaved project.

set -eu

SCRIPT_DIR="${AZ0X_SCRIPT_SRCDIR:-$(pwd)}"
CB_DIR="$(cd "${SCRIPT_DIR}/../CrateBridge" 2>/dev/null && pwd || true)"
INSTALL_SH="${CB_DIR}/startup-addin/install-addin.sh"
LOG_FILE="/tmp/cratebridge-places.log"

log() {
  printf '%s [places-shortcut] %s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ 2>/dev/null || echo unknown)" "$*" >> "${LOG_FILE}" 2>/dev/null || true
}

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

places_vfs_active() {
  [ -f /run/systemd/system/cratebridge-daemon.service ] || return 1
  command -v systemctl >/dev/null 2>&1 || return 1
  systemctl is-active --quiet cratebridge-daemon.service || return 1

  MPC_PID=""
  if command -v pidof >/dev/null 2>&1; then
    MPC_PID="$(pidof MPC 2>/dev/null | awk '{print $1}' || true)"
  fi
  if [ -z "${MPC_PID}" ] && command -v pgrep >/dev/null 2>&1; then
    MPC_PID="$(pgrep -x MPC 2>/dev/null | head -n 1 || true)"
  fi
  [ -n "${MPC_PID}" ] || return 1
  [ -r "/proc/${MPC_PID}/environ" ] || return 1
  tr '\0' '\n' < "/proc/${MPC_PID}/environ" | grep -q '^CRATEBRIDGE_DBUS_DRIVE=1$'
}

if places_vfs_active; then
  log "Places VFS already active; exiting cleanly without restart."
  exit 0
fi

if [ ! -f "${INSTALL_SH}" ]; then
  log "ERROR: install-addin.sh not found at ${INSTALL_SH}"
  exit 1
fi

WARN_MSG="Enabling Places VFS restarts MPC once and closes any unsaved project. Proceed?"
CONFIRMED=0

for arg in "$@"; do
  case "${arg}" in
    --yes|--proceed)
      CONFIRMED=1
      ;;
  esac
done

if [ "${CRATEBRIDGE_PLACES_CONFIRM:-0}" = "1" ]; then
  CONFIRMED=1
fi

if [ "${CONFIRMED}" -eq 0 ]; then
  if command -v zenity >/dev/null 2>&1; then
    if zenity --question --title="CrateBridge Places VFS" \
         --ok-label="Proceed" --cancel-label="Cancel" \
         --text="${WARN_MSG}"; then
      CONFIRMED=1
    else
      log "User cancelled via zenity; no changes made."
      exit 0
    fi
  elif command -v kdialog >/dev/null 2>&1; then
    if kdialog --title "CrateBridge Places VFS" \
         --yes-label "Proceed" --no-label "Cancel" \
         --yesno "${WARN_MSG}"; then
      CONFIRMED=1
    else
      log "User cancelled via kdialog; no changes made."
      exit 0
    fi
  elif [ -t 0 ]; then
    printf '%s [Proceed=y / Cancel=n]: ' "${WARN_MSG}"
    IFS= read -r ANS || ANS=""
    case "${ANS}" in
      y|Y|yes|YES|Proceed|proceed)
        CONFIRMED=1
        ;;
      *)
        log "User cancelled via tty; no changes made."
        exit 0
        ;;
    esac
  else
    # Headless MPC Launcher context: do NOT silently restart MPC while an
    # unsaved project may be open. Log explicit guidance and exit cleanly.
    log "CANCELLED: no interactive prompt surface available while MPC owns DRM master. Re-run with --yes / CRATEBRIDGE_PLACES_CONFIRM=1 or enable Places VFS inside CrateBridge."
    exit 0
  fi
fi

MPC_UNIT="$(detect_mpc_unit)"
log "Proceed confirmed: installing Places VFS runtime units and scheduling detached restart of ${MPC_UNIT}."

sh "${INSTALL_SH}" --install >> "${LOG_FILE}" 2>&1

# Detach the restart so this Launcher exiting cannot interrupt systemctl restart.
if command -v setsid >/dev/null 2>&1; then
  setsid sh -c "sleep 1; systemctl restart '${MPC_UNIT}'" >/dev/null 2>&1 < /dev/null &
else
  nohup sh -c "sleep 1; systemctl restart '${MPC_UNIT}'" >/dev/null 2>&1 < /dev/null &
fi

exit 0
