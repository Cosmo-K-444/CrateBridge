#!/bin/sh
# Clean rollback uninstaller for CrateBridge VFS boot persistence and runtime staging.
# Strips only the marked "# BEGIN CrateBridge" .. "# END CrateBridge" block from the
# attached drive's autorun.sh (never clobbers other mods' lines) and removes runtime
# systemd units under /run/systemd/system/ and /tmp/cratebridge-vfs-runtime.

set -eu

SCRIPT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
VFS_RUNTIME_DIR="/tmp/cratebridge-vfs-runtime"
VFS_SO_RUNTIME="${VFS_RUNTIME_DIR}/lib/libcratebridge_vfs.so"
ADDIN_DST="${CB_ADDIN_DST:-/data/mpc-addins/cratebridge}"
CB_RESTORE_SO="${ADDIN_DST}/cb_restore.so"
DISPSWAP_SO_DST="${ADDIN_DST}/libcratebridge_dispswap.so"
AUDIO_SO_DST="${ADDIN_DST}/libcratebridge_audio.so"
RUN_SYSTEMD_DIR="${CB_RUN_SYSTEMD_DIR:-/run/systemd/system}"
DAEMON_UNIT_PATH="${RUN_SYSTEMD_DIR}/cratebridge-daemon.service"
DROPIN_ACVS="${RUN_SYSTEMD_DIR}/acvs.service.d/cratebridge.conf"
DROPIN_INMUSIC="${RUN_SYSTEMD_DIR}/inmusic-mpc.service.d/cratebridge.conf"
ADDINS_ACVS="${RUN_SYSTEMD_DIR}/acvs.service.d/90-mpc-addins.conf"
ADDINS_INMUSIC="${RUN_SYSTEMD_DIR}/inmusic-mpc.service.d/90-mpc-addins.conf"
BEGIN_MARK="# BEGIN CrateBridge"
END_MARK="# END CrateBridge"
AUTORUN_PATH=""
PURGE_DATA=0

while [ "$#" -gt 0 ]; do
  case "$1" in
    --autorun)
      if [ "$#" -lt 2 ]; then
        echo "Usage: $0 [--autorun <path>] [--purge-data]" >&2
        exit 2
      fi
      AUTORUN_PATH="$2"
      shift
      ;;
    --purge-data)
      PURGE_DATA=1
      ;;
    -h|--help)
      echo "Usage: $0 [--autorun <path>] [--purge-data]" >&2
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

# Remove only CrateBridge entries from 90-mpc-addins.conf; preserve all other add-ins.
strip_from_addins_conf() {
  TARGET="$1"
  [ -f "${TARGET}" ] || return 0
  TMP_OUT="${TARGET}.cb.rm.$$"
  AWK_RC=0
  awk -v rm1="${VFS_SO_RUNTIME}" -v rm2="${CB_RESTORE_SO}" -v rm3="${DISPSWAP_SO_DST}" -v rm4="${AUDIO_SO_DST}" \
      -v rm5="${VFS_RUNTIME_DIR}/lib/libcratebridge_dispswap.so" -v rm6="${VFS_RUNTIME_DIR}/lib/libcratebridge_audio.so" \
      -v rm7="${VFS_RUNTIME_DIR}/lib/cb_restore.so" '
    function trim(s) {
      sub(/^[ \t\r]+/, "", s)
      sub(/[ \t\r]+$/, "", s)
      return s
    }
    function is_removed(tok) {
      return (tok == "" || tok == rm1 || tok == rm2 || tok == rm3 || tok == rm4 || tok == rm5 || tok == rm6 || tok == rm7)
    }
    function add_base(tok) {
      if (is_removed(tok) || seen_base[tok]) return
      seen_base[tok] = 1
      base_items[++n_base] = tok
    }
    function add_lib(tok) {
      if (is_removed(tok) || seen_base[tok] || seen_lib[tok]) return
      seen_lib[tok] = 1
      lib_items[++n_lib] = tok
    }
    {
      line = $0
      sub(/\r$/, "", line)
      if (line == "[Service]") next
      if (line ~ /^# base:[ \t]*/) {
        has_base = 1
        val = line
        sub(/^# base:[ \t]*/, "", val)
        base_raw = (base_raw == "" ? trim(val) : base_raw ":" trim(val))
        next
      }
      if (line ~ /^# lib:[ \t]*/) {
        val = line
        sub(/^# lib:[ \t]*/, "", val)
        raw_libs[++n_raw_libs] = trim(val)
        next
      }
      if (line ~ /^Environment="?LD_PRELOAD=/) {
        val = line
        sub(/^Environment="?LD_PRELOAD=/, "", val)
        sub(/"$/, "", val)
        env_raw = (env_raw == "" ? trim(val) : env_raw ":" trim(val))
        next
      }
      if (trim(line) != "") {
        extras[++n_extras] = line
      }
    }
    END {
      if (!has_base && env_raw != "") {
        base_raw = env_raw
      }
      if (base_raw != "") {
        nb = split(base_raw, bp, /[: \t]+/)
        for (i = 1; i <= nb; i++) add_base(bp[i])
      }
      for (i = 1; i <= n_raw_libs; i++) {
        nl = split(raw_libs[i], lp, /[: \t]+/)
        for (j = 1; j <= nl; j++) add_lib(lp[j])
      }
      if (n_base == 0 && n_lib == 0 && n_extras == 0) {
        exit 3
      }
      print "[Service]"
      base_out = ""
      for (i = 1; i <= n_base; i++) {
        base_out = (base_out == "" ? base_items[i] : base_out ":" base_items[i])
      }
      if (has_base || base_out != "") {
        print (base_out == "" ? "# base:" : "# base: " base_out)
      }
      preload = base_out
      for (i = 1; i <= n_lib; i++) {
        print "# lib: " lib_items[i]
        preload = (preload == "" ? lib_items[i] : preload ":" lib_items[i])
      }
      for (i = 1; i <= n_extras; i++) {
        print extras[i]
      }
      if (preload != "") {
        print "Environment=\"LD_PRELOAD=" preload "\""
      }
    }
  ' "${TARGET}" > "${TMP_OUT}" || AWK_RC=$?
  if [ "${AWK_RC}" -eq 3 ]; then
    rm -f "${TMP_OUT}" "${TARGET}"
  elif [ "${AWK_RC}" -eq 0 ]; then
    mv -f "${TMP_OUT}" "${TARGET}"
  else
    rm -f "${TMP_OUT}"
    exit "${AWK_RC}"
  fi
}

if command -v systemctl >/dev/null 2>&1; then
  systemctl stop cratebridge-daemon.service 2>/dev/null || true
  systemctl disable cratebridge-daemon.service 2>/dev/null || true
fi

strip_from_addins_conf "${ADDINS_ACVS}"
strip_from_addins_conf "${ADDINS_INMUSIC}"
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
rm -rf "${ADDIN_DST}"
rm -rf "/run/cratebridge-page" 2>/dev/null || true
rm -rf "/storage/MPC Documents/Devices/CrateBridge Restore" "/nvme/MPC Documents/Devices/CrateBridge Restore" "/sdcard/MPC Documents/Devices/CrateBridge Restore"
rm -f /tmp/cratebridge-launcher.path /data/cratebridge-launcher.path /data/cratebridge-places.readonly /data/cratebridge-places.disabled
rm -f /tmp/cratebridge-addin.active /tmp/cratebridge-addin.boundary-checked \
      /tmp/cratebridge-daemon.sock /tmp/cratebridge-boot-restarted
rm -rf /tmp/cratebridge-runtime /tmp/cratebridge-vfs-cache /tmp/cratebridge-ort /tmp/cratebridge-stems*
rm -f /tmp/cratebridge.pid /tmp/cratebridge.bin-stamp /tmp/cratebridge.heartbeat \
      /tmp/cratebridge.status /tmp/cratebridge.wd-stop /tmp/cratebridge.restored* \
      /tmp/cratebridge.reboot-mpc-required /tmp/cratebridge.update-rolled-back \
      /tmp/cratebridge.overlay-installed-toast /tmp/cratebridge.uninstall-request \
      /tmp/cb-vfs.log /tmp/cb-dispswap.log /tmp/cb-stall.log

if [ "${PURGE_DATA}" -eq 1 ]; then
  rm -rf /storage/CrateBridge/models /storage/CrateBridge/screenshots 2>/dev/null || true
  rmdir /storage/CrateBridge 2>/dev/null || true
  rm -rf /nvme/CrateBridge/models /nvme/CrateBridge/screenshots 2>/dev/null || true
  rmdir /nvme/CrateBridge 2>/dev/null || true
  for ROOT_BASE in /media /mnt; do
    [ -d "${ROOT_BASE}" ] || continue
    for DRV in "${ROOT_BASE}"/*; do
      [ -d "${DRV}" ] || continue
      rm -rf "${DRV}/CrateBridge/models" "${DRV}/CrateBridge/screenshots" 2>/dev/null || true
      rmdir "${DRV}/CrateBridge" 2>/dev/null || true
    done
  done
fi

echo "Cratebridge Places removed (runtime units, add-in, Device Script, and ${VFS_RUNTIME_DIR})."
exit 0
