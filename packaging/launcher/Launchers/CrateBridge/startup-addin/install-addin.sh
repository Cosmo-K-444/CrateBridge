#!/bin/sh
# Opt-in boot persistence installer for CrateBridge VFS (read-only / and /etc safe).
# Writes runtime systemd units into /run/systemd/system/ (tmpfs) via a marked
# "# BEGIN CrateBridge" / "# END CrateBridge" block appended to the attached
# drive's Developer Mode autorun.sh (never clobbers other mods' lines and never
# modifies the repository's root autorun.sh).
# Isolates VFS staging in /tmp/cratebridge-vfs-runtime (separate from Launcher UI).

set -eu

SCRIPT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
DAEMON_BIN="${SCRIPT_DIR}/cratebridge-daemon"
PRELOAD_SO="${SCRIPT_DIR}/lib/libcratebridge_vfs.so"
SETTINGS_FILE="${SCRIPT_DIR}/cratebridge-settings.json"
VFS_RUNTIME_DIR="/tmp/cratebridge-vfs-runtime"
VFS_SO_RUNTIME="${VFS_RUNTIME_DIR}/lib/libcratebridge_vfs.so"
DEFAULT_ADDIN_DST="/data/mpc-addins/cratebridge"
ADDIN_DST="${CB_ADDIN_DST:-}"
if [ -z "${ADDIN_DST}" ]; then
  if [ -d /data/mpc-addins ] && [ -w /data/mpc-addins ]; then
    ADDIN_DST="${DEFAULT_ADDIN_DST}"
  elif [ -d /data ] && [ -w /data ]; then
    ADDIN_DST="${DEFAULT_ADDIN_DST}"
  else
    ADDIN_DST="${VFS_RUNTIME_DIR}/lib"
  fi
fi
DISPSWAP_SO_SRC="${SCRIPT_DIR}/lib/libcratebridge_dispswap.so"
DISPSWAP_SO_DST="${ADDIN_DST}/libcratebridge_dispswap.so"
DISPSWAP_SO_ACTIVE=""
AUDIO_SO_SRC="${SCRIPT_DIR}/lib/libcratebridge_audio.so"
AUDIO_SO_DST="${ADDIN_DST}/libcratebridge_audio.so"
AUDIO_SO_ACTIVE=""
if [ "${MODE:-}" != "install" ]; then
  if [ -f "${DISPSWAP_SO_SRC}" ] || [ -f "${DISPSWAP_SO_DST}" ]; then
    DISPSWAP_SO_ACTIVE="${DISPSWAP_SO_DST}"
  fi
  if [ -f "${AUDIO_SO_SRC}" ] || [ -f "${AUDIO_SO_DST}" ]; then
    AUDIO_SO_ACTIVE="${AUDIO_SO_DST}"
  fi
fi
VFS_CACHE_DIR="/tmp/cratebridge-vfs-cache"
DAEMON_SOCK="/tmp/cratebridge-daemon.sock"
VFS_ROOT="/media/CrateBridge"
RUN_SYSTEMD_DIR="${CB_RUN_SYSTEMD_DIR:-/run/systemd/system}"
ETC_SYSTEMD_DIR="${CB_ETC_SYSTEMD_DIR:-/etc/systemd/system}"
DAEMON_UNIT_PATH="${RUN_SYSTEMD_DIR}/cratebridge-daemon.service"
ADDIN_MARKER="/tmp/cratebridge-addin.boundary-checked"
BEGIN_MARK="# BEGIN CrateBridge"
END_MARK="# END CrateBridge"
AUTORUN_PATH=""

MODE=""
ALLOW_SAVE=1
DEBUG_LOG=0
EXIT_NOTES="${CRATEBRIDGE_EXIT_NOTES:-}"
INSTALL_DEVICE_SCRIPT=1

usage() {
  echo "Usage: $0 (--install | --dry-run) [--read-only] [--debug-log] [--exit-notes <n1,n2>] [--no-device-script] [--settings <path>] [--autorun <path>]" >&2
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
    --exit-notes)
      if [ "$#" -lt 2 ]; then
        usage
        exit 2
      fi
      EXIT_NOTES="$2"
      shift
      ;;
    --no-device-script)
      INSTALL_DEVICE_SCRIPT=0
      ;;
    --settings)
      if [ "$#" -lt 2 ]; then
        usage
        exit 2
      fi
      SETTINGS_FILE="$2"
      shift
      ;;
    --autorun)
      if [ "$#" -lt 2 ]; then
        usage
        exit 2
      fi
      AUTORUN_PATH="$2"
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
  echo "CrateBridge VFS boot persistence is opt-in." >&2
  usage
  exit 2
fi

if [ -z "${AUTORUN_PATH}" ]; then
  DRIVE_ROOT="$(cd "${SCRIPT_DIR}/../.." && pwd)"
  AUTORUN_PATH="${DRIVE_ROOT}/autorun.sh"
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
DROPIN_DIR="${RUN_SYSTEMD_DIR}/${MPC_UNIT}.service.d"
DROPIN_PATH="${DROPIN_DIR}/cratebridge.conf"
ADDINS_CONF_PATH="${DROPIN_DIR}/90-mpc-addins.conf"
ETC_ADDINS_CONF_PATH="${ETC_SYSTEMD_DIR}/${MPC_UNIT}.service.d/90-mpc-addins.conf"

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
Environment="CRATEBRIDGE_DBUS_DRIVE=1"
Environment="CRATEBRIDGE_VFS_ROOT=${VFS_ROOT}"
EOF
  if [ "${ALLOW_SAVE}" -eq 1 ]; then
    echo 'Environment="CRATEBRIDGE_ALLOW_SAVE=1"'
  fi
  if [ "${DEBUG_LOG}" -eq 1 ]; then
    echo 'Environment="CRATEBRIDGE_VFS_LOG=/tmp/cb-vfs.log"'
    echo 'Environment="CRATEBRIDGE_DISPSWAP_LOG=/tmp/cb-dispswap.log"'
    echo 'Environment="CRATEBRIDGE_AUDIO_LOG=/tmp/cb-audio.log"'
  fi
  if [ -n "${EXIT_NOTES}" ]; then
    echo "Environment=\"CRATEBRIDGE_EXIT_NOTES=${EXIT_NOTES}\""
  fi
}

# Build an updated 90-mpc-addins.conf on stdout using append-only "# base:" / "# lib:"
# tracking (never overwrites other OpenMPC add-ins; never writes to /etc).
render_addins_conf() {
  SRC_FILE=""
  if [ -f "${ADDINS_CONF_PATH}" ]; then
    SRC_FILE="${ADDINS_CONF_PATH}"
  elif [ -f "${ETC_ADDINS_CONF_PATH}" ]; then
    SRC_FILE="${ETC_ADDINS_CONF_PATH}"
  fi
  if [ -n "${SRC_FILE}" ]; then
    awk -v target="${VFS_SO_RUNTIME}" -v target2="${DISPSWAP_SO_ACTIVE}" -v target3="${AUDIO_SO_ACTIVE}" '
      function trim(s) {
        sub(/^[ \t\r]+/, "", s)
        sub(/[ \t\r]+$/, "", s)
        return s
      }
      function is_managed(tok) {
        return (tok == target || (target2 != "" && tok == target2) || (target3 != "" && tok == target3))
      }
      function add_base(tok) {
        if (tok == "" || is_managed(tok) || seen_base[tok]) return
        seen_base[tok] = 1
        base_items[++n_base] = tok
      }
      function add_lib(tok) {
        if (tok == "" || is_managed(tok) || seen_base[tok] || seen_lib[tok]) return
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
        lib_items[++n_lib] = target
        if (target2 != "") {
          lib_items[++n_lib] = target2
        }
        if (target3 != "") {
          lib_items[++n_lib] = target3
        }

        print "[Service]"
        base_out = ""
        for (i = 1; i <= n_base; i++) {
          base_out = (base_out == "" ? base_items[i] : base_out ":" base_items[i])
        }
        print (base_out == "" ? "# base:" : "# base: " base_out)
        preload = base_out
        for (i = 1; i <= n_lib; i++) {
          print "# lib: " lib_items[i]
          preload = (preload == "" ? lib_items[i] : preload ":" lib_items[i])
        }
        for (i = 1; i <= n_extras; i++) {
          print extras[i]
        }
        print "Environment=\"LD_PRELOAD=" preload "\""
      }
    ' "${SRC_FILE}"
  else
    echo "[Service]"
    echo "# base:"
    echo "# lib: ${VFS_SO_RUNTIME}"
    SEED_PRELOAD="${VFS_SO_RUNTIME}"
    if [ -n "${DISPSWAP_SO_ACTIVE}" ]; then
      echo "# lib: ${DISPSWAP_SO_ACTIVE}"
      SEED_PRELOAD="${SEED_PRELOAD}:${DISPSWAP_SO_ACTIVE}"
    fi
    if [ -n "${AUDIO_SO_ACTIVE}" ]; then
      echo "# lib: ${AUDIO_SO_ACTIVE}"
      SEED_PRELOAD="${SEED_PRELOAD}:${AUDIO_SO_ACTIVE}"
    fi
    echo "Environment=\"LD_PRELOAD=${SEED_PRELOAD}\""
  fi
}

update_addins_conf() {
  TMP_ADDINS="${ADDINS_CONF_PATH}.cb.tmp.$$"
  render_addins_conf > "${TMP_ADDINS}"
  mv -f "${TMP_ADDINS}" "${ADDINS_CONF_PATH}"
}

render_autorun_block() {
  cat <<EOF
${BEGIN_MARK}
(
  CB_DIR="${SCRIPT_DIR}"
  CB_DAEMON="\${CB_DIR}/cratebridge-daemon"
  CB_SO="\${CB_DIR}/lib/libcratebridge_vfs.so"
  CB_SETTINGS="${SETTINGS_FILE}"
  CB_RT="${VFS_RUNTIME_DIR}"
  CB_SO_RT="\${CB_RT}/lib/libcratebridge_vfs.so"
  CB_DS_RT="${DISPSWAP_SO_ACTIVE}"
  CB_AUD_RT="${AUDIO_SO_ACTIVE}"
  CB_RUN="${RUN_SYSTEMD_DIR}"
  CB_ETC="${ETC_SYSTEMD_DIR}"
  CB_UNIT="${MPC_UNIT}"
  CB_BOOT_MARK="/tmp/cratebridge-boot-restarted"
  if [ -f "\${CB_DAEMON}" ] && [ -f "\${CB_SO}" ]; then
    mkdir -p "\${CB_RUN}/\${CB_UNIT}.service.d"
    cat > "\${CB_RUN}/cratebridge-daemon.service" <<'CB_UNIT_EOF'
EOF
  render_daemon_unit
  cat <<EOF
CB_UNIT_EOF
    cat > "\${CB_RUN}/\${CB_UNIT}.service.d/cratebridge.conf" <<'CB_DROPIN_EOF'
EOF
  render_dropin
  cat <<'CB_ADDIN_EOF'
CB_DROPIN_EOF
    CB_ADDINS="${CB_RUN}/${CB_UNIT}.service.d/90-mpc-addins.conf"
    CB_ETC_ADDINS="${CB_ETC}/${CB_UNIT}.service.d/90-mpc-addins.conf"
    CB_ADDINS_SRC=""
    if [ -f "${CB_ADDINS}" ]; then
      CB_ADDINS_SRC="${CB_ADDINS}"
    elif [ -f "${CB_ETC_ADDINS}" ]; then
      CB_ADDINS_SRC="${CB_ETC_ADDINS}"
    fi
    CB_ADDINS_TMP="${CB_ADDINS}.cb.tmp.$$"
    if [ -n "${CB_ADDINS_SRC}" ]; then
      awk -v target="${CB_SO_RT}" -v target2="${CB_DS_RT}" -v target3="${CB_AUD_RT}" '
        function trim(s) { sub(/^[ \t\r]+/, "", s); sub(/[ \t\r]+$/, "", s); return s }
        function is_managed(tok) { return (tok == target || (target2 != "" && tok == target2) || (target3 != "" && tok == target3)) }
        function add_base(tok) { if (tok == "" || is_managed(tok) || seen_base[tok]) return; seen_base[tok] = 1; base_items[++n_base] = tok }
        function add_lib(tok) { if (tok == "" || is_managed(tok) || seen_base[tok] || seen_lib[tok]) return; seen_lib[tok] = 1; lib_items[++n_lib] = tok }
        {
          line = $0; sub(/\r$/, "", line)
          if (line == "[Service]") next
          if (line ~ /^# base:[ \t]*/) { has_base = 1; val = line; sub(/^# base:[ \t]*/, "", val); base_raw = (base_raw == "" ? trim(val) : base_raw ":" trim(val)); next }
          if (line ~ /^# lib:[ \t]*/) { val = line; sub(/^# lib:[ \t]*/, "", val); raw_libs[++n_raw_libs] = trim(val); next }
          if (line ~ /^Environment="?LD_PRELOAD=/) { val = line; sub(/^Environment="?LD_PRELOAD=/, "", val); sub(/"$/, "", val); env_raw = (env_raw == "" ? trim(val) : env_raw ":" trim(val)); next }
          if (trim(line) != "") extras[++n_extras] = line
        }
        END {
          if (!has_base && env_raw != "") base_raw = env_raw
          if (base_raw != "") { nb = split(base_raw, bp, /[: \t]+/); for (i = 1; i <= nb; i++) add_base(bp[i]) }
          for (i = 1; i <= n_raw_libs; i++) { nl = split(raw_libs[i], lp, /[: \t]+/); for (j = 1; j <= nl; j++) add_lib(lp[j]) }
          lib_items[++n_lib] = target
          if (target2 != "") lib_items[++n_lib] = target2
          if (target3 != "") lib_items[++n_lib] = target3
          print "[Service]"
          base_out = ""
          for (i = 1; i <= n_base; i++) base_out = (base_out == "" ? base_items[i] : base_out ":" base_items[i])
          print (base_out == "" ? "# base:" : "# base: " base_out)
          preload = base_out
          for (i = 1; i <= n_lib; i++) { print "# lib: " lib_items[i]; preload = (preload == "" ? lib_items[i] : preload ":" lib_items[i]) }
          for (i = 1; i <= n_extras; i++) print extras[i]
          print "Environment=\"LD_PRELOAD=" preload "\""
        }
      ' "${CB_ADDINS_SRC}" > "${CB_ADDINS_TMP}"
    else
      CB_SEED_PRELOAD="${CB_SO_RT}"
      {
        printf '[Service]\n# base:\n# lib: %s\n' "${CB_SO_RT}"
        if [ -n "${CB_DS_RT}" ]; then
          printf '# lib: %s\n' "${CB_DS_RT}"
          CB_SEED_PRELOAD="${CB_SEED_PRELOAD}:${CB_DS_RT}"
        fi
        if [ -n "${CB_AUD_RT}" ]; then
          printf '# lib: %s\n' "${CB_AUD_RT}"
          CB_SEED_PRELOAD="${CB_SEED_PRELOAD}:${CB_AUD_RT}"
        fi
        printf 'Environment="LD_PRELOAD=%s"\n' "${CB_SEED_PRELOAD}"
      } > "${CB_ADDINS_TMP}"
    fi
    mv -f "${CB_ADDINS_TMP}" "${CB_ADDINS}"
    if command -v systemctl >/dev/null 2>&1; then
      systemctl daemon-reload
      systemctl start cratebridge-daemon.service || true
      if [ ! -f "${CB_BOOT_MARK}" ]; then
        CB_MPC_PID="$(pidof MPC 2>/dev/null | awk '{print $1}' || true)"
        if [ -n "${CB_MPC_PID}" ] && [ -r "/proc/${CB_MPC_PID}/environ" ]; then
          if ! tr '\0' '\n' < "/proc/${CB_MPC_PID}/environ" | grep -q '^CRATEBRIDGE_DBUS_DRIVE=1$'; then
            : > "${CB_BOOT_MARK}"
            systemctl restart "${CB_UNIT}" || true
          fi
        fi
      fi
    fi
  fi
)
CB_ADDIN_EOF
  cat <<EOF
${END_MARK}
EOF
}

update_autorun_file() {
  TARGET="$1"
  TARGET_DIR="$(dirname "${TARGET}")"
  if [ ! -d "${TARGET_DIR}" ] || [ ! -w "${TARGET_DIR}" ]; then
    echo "ERROR: autorun directory is not writable: ${TARGET_DIR}" >&2
    exit 1
  fi
  TMP_OUT="${TARGET}.cb.tmp.$$"
  if [ -f "${TARGET}" ]; then
    if [ ! -w "${TARGET}" ]; then
      echo "ERROR: autorun.sh is not writable: ${TARGET}" >&2
      exit 1
    fi
    awk -v b="${BEGIN_MARK}" -v e="${END_MARK}" '
      $0 == b { skip = 1; next }
      $0 == e { skip = 0; next }
      !skip { print }
    ' "${TARGET}" > "${TMP_OUT}"
  else
    printf '#!/bin/sh\n\n' > "${TMP_OUT}"
  fi
  printf '\n' >> "${TMP_OUT}"
  render_autorun_block >> "${TMP_OUT}"
  mv -f "${TMP_OUT}" "${TARGET}"
  chmod +x "${TARGET}" 2>/dev/null || true
}

if [ "${MODE}" = "dry-run" ]; then
  echo "OK (dry-run): autorun_target=${AUTORUN_PATH}"
  echo "OK (dry-run): runtime_unit=${DAEMON_UNIT_PATH}"
  echo "OK (dry-run): runtime_dropin=${DROPIN_PATH}"
  echo "OK (dry-run): addins_conf=${ADDINS_CONF_PATH}"
  echo "OK (dry-run): vfs_runtime=${VFS_RUNTIME_DIR} (isolated from /tmp/cratebridge-runtime)"
  echo "OK (dry-run): allow_save=${ALLOW_SAVE} debug_log=${DEBUG_LOG}"
  echo "--- 90-mpc-addins.conf preview ---"
  render_addins_conf
  echo "--- marked block for ${AUTORUN_PATH} ---"
  render_autorun_block
  : > "${ADDIN_MARKER}" 2>/dev/null || true
  exit 0
fi

if ! command -v systemctl >/dev/null 2>&1; then
  echo "ERROR: systemctl not found; cannot enable runtime systemd units." >&2
  exit 1
fi

if [ ! -f "${DAEMON_BIN}" ] || [ ! -f "${PRELOAD_SO}" ]; then
  echo "ERROR: missing daemon or preload library under ${SCRIPT_DIR}" >&2
  exit 1
fi

if [ ! -d "${RUN_SYSTEMD_DIR}" ]; then
  mkdir -p "${RUN_SYSTEMD_DIR}"
fi
if [ ! -w "${RUN_SYSTEMD_DIR}" ]; then
  echo "ERROR: ${RUN_SYSTEMD_DIR} is not writable." >&2
  exit 1
fi

# Stage add-in shared libraries before writing 90-mpc-addins.conf so
# DISPSWAP_SO_ACTIVE / AUDIO_SO_ACTIVE only reference .so files actually on disk.
install_addin_libs() {
  TARGET_DIR="$1"
  mkdir -p "${TARGET_DIR}" 2>/dev/null || return 1
  [ -w "${TARGET_DIR}" ] || return 1
  if [ "${INSTALL_DEVICE_SCRIPT}" -eq 1 ] && [ -f "${DEVICE_SRC}/cb_restore.so" ]; then
    rm -f "${TARGET_DIR}/boot.sh"
    cp -f "${DEVICE_SRC}/cb_restore.so" "${TARGET_DIR}/cb_restore.so"
    chmod 755 "${TARGET_DIR}/cb_restore.so"
    echo "  Addin:   ${TARGET_DIR}/cb_restore.so"
  fi
  if [ -f "${DISPSWAP_SO_SRC}" ]; then
    cp -f "${DISPSWAP_SO_SRC}" "${TARGET_DIR}/libcratebridge_dispswap.so"
    chmod 755 "${TARGET_DIR}/libcratebridge_dispswap.so"
    echo "  DispSwp: ${TARGET_DIR}/libcratebridge_dispswap.so"
  fi
  if [ -f "${AUDIO_SO_SRC}" ]; then
    cp -f "${AUDIO_SO_SRC}" "${TARGET_DIR}/libcratebridge_audio.so"
    chmod 755 "${TARGET_DIR}/libcratebridge_audio.so"
    echo "  Audio:   ${TARGET_DIR}/libcratebridge_audio.so"
  fi
  return 0
}

DEVICE_SRC="${SCRIPT_DIR}/startup-addin/device-restore"
if [ -z "${CB_ADDIN_DST:-}" ]; then
  if ! install_addin_libs "${ADDIN_DST}"; then
    ADDIN_DST="${VFS_RUNTIME_DIR}/lib"
    DISPSWAP_SO_DST="${ADDIN_DST}/libcratebridge_dispswap.so"
    AUDIO_SO_DST="${ADDIN_DST}/libcratebridge_audio.so"
    install_addin_libs "${ADDIN_DST}" || true
  fi
else
  ADDIN_PARENT="$(dirname "${ADDIN_DST}")"
  if [ -d "${ADDIN_PARENT}" ] && [ -w "${ADDIN_PARENT}" ]; then
    install_addin_libs "${ADDIN_DST}" || true
  fi
fi

if [ -f "${DISPSWAP_SO_DST}" ]; then
  DISPSWAP_SO_ACTIVE="${DISPSWAP_SO_DST}"
fi
if [ -f "${AUDIO_SO_DST}" ]; then
  AUDIO_SO_ACTIVE="${AUDIO_SO_DST}"
fi

# 1. Persist marked block in the attached drive's Developer Mode autorun.sh.
update_autorun_file "${AUTORUN_PATH}"

# 2. Apply runtime systemd units immediately into writable /run/systemd/system/ (never /etc).
mkdir -p "${DROPIN_DIR}"
render_daemon_unit > "${DAEMON_UNIT_PATH}"
render_dropin > "${DROPIN_PATH}"
update_addins_conf

# Verify files were written cleanly and non-empty.
if [ ! -s "${DAEMON_UNIT_PATH}" ] || [ ! -s "${DROPIN_PATH}" ] || [ ! -s "${ADDINS_CONF_PATH}" ]; then
  echo "ERROR: failed writing runtime systemd unit or drop-ins under ${RUN_SYSTEMD_DIR}" >&2
  exit 1
fi

systemctl daemon-reload
systemctl start cratebridge-daemon.service

# 3. Record Launcher path and install cold-boot Lua Device Script on writable /nvme or /storage.
if [ -d /data ] && [ -w /data ]; then
  printf '%s\n' "${SCRIPT_DIR}" > /data/cratebridge-launcher.path
  if [ "${ALLOW_SAVE}" -eq 0 ]; then
    : > /data/cratebridge-places.readonly
  else
    rm -f /data/cratebridge-places.readonly
  fi
fi

if [ "${INSTALL_DEVICE_SCRIPT}" -eq 1 ] && [ -d "${DEVICE_SRC}" ]; then
  DEVICE_ROOT=""
  for STORAGE_ROOT in /nvme /sdcard /storage; do
    [ -d "${STORAGE_ROOT}/MPC Documents" ] && [ -w "${STORAGE_ROOT}" ] && { DEVICE_ROOT="${STORAGE_ROOT}"; break; }
  done
  if [ -z "${DEVICE_ROOT}" ]; then
    for STORAGE_ROOT in /nvme /storage; do
      [ -d "${STORAGE_ROOT}" ] && [ -w "${STORAGE_ROOT}" ] && { DEVICE_ROOT="${STORAGE_ROOT}"; break; }
    done
  fi
  if [ -n "${DEVICE_ROOT}" ]; then
    DEVICE_DST="${DEVICE_ROOT}/MPC Documents/Devices/CrateBridge Restore"
    if mkdir -p "${DEVICE_DST}" 2>/dev/null; then
      rm -f "${DEVICE_DST}/cb_restore.ini" "${DEVICE_DST}/cb_restore.lua" "${DEVICE_DST}/cb_restore.so"
      if [ -f "${DEVICE_SRC}/addin_restore.ini" ]; then
        cp -f "${DEVICE_SRC}/addin_restore.ini" "${DEVICE_DST}/addin_restore.ini"
      elif [ -f "${DEVICE_SRC}/addin_restore.ini.txt" ]; then
        cp -f "${DEVICE_SRC}/addin_restore.ini.txt" "${DEVICE_DST}/addin_restore.ini"
      fi
      [ -f "${DEVICE_SRC}/addin_restore.lua" ] && cp -f "${DEVICE_SRC}/addin_restore.lua" "${DEVICE_DST}/addin_restore.lua"
      if [ -f "${DEVICE_SRC}/cb_restore.so" ]; then
        cp -f "${DEVICE_SRC}/cb_restore.so" "${DEVICE_DST}/addin_restore.so"
        chmod 755 "${DEVICE_DST}/addin_restore.so"
      fi
      echo "  Device:  ${DEVICE_DST}"
    fi
  fi
fi

echo "Installed Cratebridge Places (via /run/systemd/system/ and cold-boot Device Script)."
echo "  Autorun: ${AUTORUN_PATH}"
echo "  Unit:    ${DAEMON_UNIT_PATH}"
echo "  Dropin:  ${DROPIN_PATH}"
echo "  Addins:  ${ADDINS_CONF_PATH}"
echo "  Save:    $( [ "${ALLOW_SAVE}" -eq 1 ] && echo enabled || echo read-only )"
echo "  Log:     $( [ "${DEBUG_LOG}" -eq 1 ] && echo /tmp/cb-vfs.log || echo off )"
exit 0
