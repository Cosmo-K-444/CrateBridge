#!/bin/sh
# POSIX sh smoke test verifying install-addin.sh and uninstall-addin.sh
# append-only 90-mpc-addins.conf behavior against isolated temp directories.

set -eu

SRC_ADDIN_DIR="$(cd "$(dirname "$0")" && pwd)"
TMP_ROOT="$(mktemp -d "${TMPDIR:-/tmp}/cb-addins-test.XXXXXX")"
trap 'rm -rf "${TMP_ROOT}"' EXIT

FAKE_BIN="${TMP_ROOT}/bin"
RUN_SD="${TMP_ROOT}/run-systemd"
ETC_SD="${TMP_ROOT}/etc-systemd"
ADDIN_DST="${TMP_ROOT}/data/mpc-addins/cratebridge"
FAKE_LAUNCHER="${TMP_ROOT}/Launchers/CrateBridge"
INSTALL_SH="${FAKE_LAUNCHER}/startup-addin/install-addin.sh"
UNINSTALL_SH="${FAKE_LAUNCHER}/startup-addin/uninstall-addin.sh"
AUTORUN="${TMP_ROOT}/autorun.sh"
mkdir -p "${FAKE_BIN}" "${RUN_SD}/acvs.service.d" "${ETC_SD}/acvs.service.d" \
  "${TMP_ROOT}/data/mpc-addins" "${FAKE_LAUNCHER}/lib" "${FAKE_LAUNCHER}/startup-addin"
cp "${SRC_ADDIN_DIR}/install-addin.sh" "${INSTALL_SH}"
cp "${SRC_ADDIN_DIR}/uninstall-addin.sh" "${UNINSTALL_SH}"
chmod +x "${INSTALL_SH}" "${UNINSTALL_SH}"

# Minimal mock systemctl so tests never touch host systemd state.
cat > "${FAKE_BIN}/systemctl" <<'EOF'
#!/bin/sh
if [ "${1:-}" = "list-unit-files" ]; then
  echo "acvs.service enabled"
  exit 0
fi
exit 0
EOF
chmod +x "${FAKE_BIN}/systemctl"

# Dummy launcher payload (includes dispswap and audio .so).
: > "${FAKE_LAUNCHER}/cratebridge-daemon"
: > "${FAKE_LAUNCHER}/lib/libcratebridge_vfs.so"
: > "${FAKE_LAUNCHER}/lib/libcratebridge_dispswap.so"
: > "${FAKE_LAUNCHER}/lib/libcratebridge_audio.so"
printf '#!/bin/sh\necho existing-mod\n' > "${AUTORUN}"

# Case 1: Existing 90-mpc-addins.conf with # base: and another # lib:.
ADDINS_CONF="${RUN_SD}/acvs.service.d/90-mpc-addins.conf"
cat > "${ADDINS_CONF}" <<EOF
[Service]
# base: ${ADDIN_DST}/cb_restore.so:/data/mpc-addins/dummy-a/a.so
# lib: /data/mpc-addins/dummy-b/b.so
Environment="LD_PRELOAD=${ADDIN_DST}/cb_restore.so:/data/mpc-addins/dummy-a/a.so:/data/mpc-addins/dummy-b/b.so"
Environment="DUMMY_KEEP=1"
EOF

PATH="${FAKE_BIN}:${PATH}" CB_RUN_SYSTEMD_DIR="${RUN_SD}" CB_ETC_SYSTEMD_DIR="${ETC_SD}" CB_ADDIN_DST="${ADDIN_DST}" \
  sh "${INSTALL_SH}" --install --no-device-script --autorun "${AUTORUN}" >/dev/null

# cratebridge.conf must NOT set LD_PRELOAD.
DROPIN_CONF="${RUN_SD}/acvs.service.d/cratebridge.conf"
test -s "${DROPIN_CONF}"
if grep -q 'LD_PRELOAD' "${DROPIN_CONF}"; then
  echo "FAIL: cratebridge.conf must not contain LD_PRELOAD" >&2
  exit 1
fi
grep -q 'CRATEBRIDGE_DBUS_DRIVE=1' "${DROPIN_CONF}"

# 90-mpc-addins.conf must preserve existing add-ins and append VFS, dispswap, and audio .so.
grep -q '/data/mpc-addins/dummy-a/a.so' "${ADDINS_CONF}"
grep -q '/data/mpc-addins/dummy-b/b.so' "${ADDINS_CONF}"
grep -q '^# lib: /tmp/cratebridge-vfs-runtime/lib/libcratebridge_vfs.so$' "${ADDINS_CONF}"
grep -q "^# lib: ${ADDIN_DST}/libcratebridge_dispswap.so$" "${ADDINS_CONF}"
grep -q "^# lib: ${ADDIN_DST}/libcratebridge_audio.so$" "${ADDINS_CONF}"
grep -q '^Environment="DUMMY_KEEP=1"$' "${ADDINS_CONF}"
grep -q '^Environment="LD_PRELOAD=.*dummy-a/a.so.*dummy-b/b.so.*libcratebridge_vfs.so.*libcratebridge_dispswap.so.*libcratebridge_audio.so"$' "${ADDINS_CONF}"

# Idempotency check: running install a second time must not duplicate entries.
SNAP1="${TMP_ROOT}/snap1.conf"
cp "${ADDINS_CONF}" "${SNAP1}"
PATH="${FAKE_BIN}:${PATH}" CB_RUN_SYSTEMD_DIR="${RUN_SD}" CB_ETC_SYSTEMD_DIR="${ETC_SD}" CB_ADDIN_DST="${ADDIN_DST}" \
  sh "${INSTALL_SH}" --install --no-device-script --autorun "${AUTORUN}" >/dev/null
cmp -s "${SNAP1}" "${ADDINS_CONF}"

# autorun.sh must preserve existing mod line and not write LD_PRELOAD into cratebridge.conf.
grep -q '^echo existing-mod$' "${AUTORUN}"
grep -q '90-mpc-addins.conf' "${AUTORUN}"

# Uninstall must keep dummy-a, dummy-b, and DUMMY_KEEP=1 while stripping all CrateBridge libs.
PATH="${FAKE_BIN}:${PATH}" CB_RUN_SYSTEMD_DIR="${RUN_SD}" CB_ADDIN_DST="${ADDIN_DST}" \
  sh "${UNINSTALL_SH}" --autorun "${AUTORUN}" >/dev/null
test -f "${ADDINS_CONF}"
grep -q '/data/mpc-addins/dummy-a/a.so' "${ADDINS_CONF}"
grep -q '/data/mpc-addins/dummy-b/b.so' "${ADDINS_CONF}"
grep -q '^Environment="DUMMY_KEEP=1"$' "${ADDINS_CONF}"
if grep -q 'libcratebridge_vfs.so' "${ADDINS_CONF}"; then
  echo "FAIL: uninstall left libcratebridge_vfs.so in 90-mpc-addins.conf" >&2
  exit 1
fi
if grep -q 'libcratebridge_dispswap.so' "${ADDINS_CONF}"; then
  echo "FAIL: uninstall left libcratebridge_dispswap.so in 90-mpc-addins.conf" >&2
  exit 1
fi
if grep -q 'libcratebridge_audio.so' "${ADDINS_CONF}"; then
  echo "FAIL: uninstall left libcratebridge_audio.so in 90-mpc-addins.conf" >&2
  exit 1
fi
if grep -q 'cb_restore.so' "${ADDINS_CONF}"; then
  echo "FAIL: uninstall left cb_restore.so in 90-mpc-addins.conf" >&2
  exit 1
fi
test ! -f "${DROPIN_CONF}"
grep -q '^echo existing-mod$' "${AUTORUN}"

# Case 2: Seed read-only /etc plain space-separated LD_PRELOAD when /run file absent.
rm -f "${ADDINS_CONF}"
cat > "${ETC_SD}/acvs.service.d/90-mpc-addins.conf" <<'EOF'
[Service]
Environment="LD_PRELOAD=/data/mpc-addins/seed-one/one.so /data/mpc-addins/seed-two/two.so"
EOF
PATH="${FAKE_BIN}:${PATH}" CB_RUN_SYSTEMD_DIR="${RUN_SD}" CB_ETC_SYSTEMD_DIR="${ETC_SD}" CB_ADDIN_DST="${ADDIN_DST}" \
  sh "${INSTALL_SH}" --install --no-device-script --autorun "${AUTORUN}" >/dev/null
grep -q '^# base: /data/mpc-addins/seed-one/one.so:/data/mpc-addins/seed-two/two.so$' "${ADDINS_CONF}"
grep -q '^# lib: /tmp/cratebridge-vfs-runtime/lib/libcratebridge_vfs.so$' "${ADDINS_CONF}"
grep -q "^# lib: ${ADDIN_DST}/libcratebridge_dispswap.so$" "${ADDINS_CONF}"
grep -q "^# lib: ${ADDIN_DST}/libcratebridge_audio.so$" "${ADDINS_CONF}"
# /etc seed file must remain untouched.
grep -q '^Environment="LD_PRELOAD=/data/mpc-addins/seed-one/one.so /data/mpc-addins/seed-two/two.so"$' \
  "${ETC_SD}/acvs.service.d/90-mpc-addins.conf"

# Case 3: CrateBridge sole entry -> uninstall deletes 90-mpc-addins.conf cleanly.
rm -f "${ADDINS_CONF}" "${ETC_SD}/acvs.service.d/90-mpc-addins.conf"
PATH="${FAKE_BIN}:${PATH}" CB_RUN_SYSTEMD_DIR="${RUN_SD}" CB_ETC_SYSTEMD_DIR="${ETC_SD}" CB_ADDIN_DST="${ADDIN_DST}" \
  sh "${INSTALL_SH}" --install --no-device-script --autorun "${AUTORUN}" >/dev/null
test -f "${ADDINS_CONF}"
PATH="${FAKE_BIN}:${PATH}" CB_RUN_SYSTEMD_DIR="${RUN_SD}" CB_ADDIN_DST="${ADDIN_DST}" \
  sh "${UNINSTALL_SH}" --autorun "${AUTORUN}" >/dev/null
test ! -f "${ADDINS_CONF}"

# Case 4: Re-install, verify generated autorun.sh block passes sh -n, runs cleanly, and preserves existing add-ins.
PATH="${FAKE_BIN}:${PATH}" CB_RUN_SYSTEMD_DIR="${RUN_SD}" CB_ETC_SYSTEMD_DIR="${ETC_SD}" CB_ADDIN_DST="${ADDIN_DST}" \
  sh "${INSTALL_SH}" --install --no-device-script --autorun "${AUTORUN}" >/dev/null
sh -n "${INSTALL_SH}"
sh -n "${UNINSTALL_SH}"
sh -n "${AUTORUN}"
mkdir -p "${RUN_SD}/acvs.service.d"
rm -f "${ADDINS_CONF}" "${DROPIN_CONF}"
cat > "${ADDINS_CONF}" <<'EOF'
[Service]
Environment="LD_PRELOAD=/data/mpc-addins/boot-keep/keep.so"
EOF
PATH="${FAKE_BIN}:${PATH}" sh "${AUTORUN}" >/dev/null
test -s "${DROPIN_CONF}"
if grep -q 'LD_PRELOAD' "${DROPIN_CONF}"; then
  echo "FAIL: autorun.sh wrote LD_PRELOAD into cratebridge.conf" >&2
  exit 1
fi
grep -q '/data/mpc-addins/boot-keep/keep.so' "${ADDINS_CONF}"
grep -q '^# lib: /tmp/cratebridge-vfs-runtime/lib/libcratebridge_vfs.so$' "${ADDINS_CONF}"
grep -q "^# lib: ${ADDIN_DST}/libcratebridge_dispswap.so$" "${ADDINS_CONF}"
grep -q "^# lib: ${ADDIN_DST}/libcratebridge_audio.so$" "${ADDINS_CONF}"

# Also verify dry-run output previews 90-mpc-addins.conf cleanly.
PATH="${FAKE_BIN}:${PATH}" CB_RUN_SYSTEMD_DIR="${RUN_SD}" CB_ETC_SYSTEMD_DIR="${ETC_SD}" CB_ADDIN_DST="${ADDIN_DST}" \
  sh "${INSTALL_SH}" --dry-run --no-device-script --autorun "${AUTORUN}" | grep -q '90-mpc-addins.conf'

# Case 5: Option B run.sh fallback guard smoke tests.
SRC_RUN_SH="${SRC_ADDIN_DIR}/../run.sh"
RUN_TEST_DIR="${TMP_ROOT}/run-guard"
RUN_SH="${RUN_TEST_DIR}/run.sh"
RUN_PROC="${TMP_ROOT}/proc"
RUN_STATUS="${TMP_ROOT}/run.status"
RUN_READY="${TMP_ROOT}/shim.ready"
RUN_SYS_LOG="${TMP_ROOT}/systemctl.log"
RUN_APP_LOG="${TMP_ROOT}/app.log"
MOCK_MPC_PID="$$"
mkdir -p "${RUN_TEST_DIR}" "${RUN_PROC}/${MOCK_MPC_PID}" "${RUN_SD}/acvs.service.d" "${ETC_SD}/acvs.service.d"
cp "${SRC_RUN_SH}" "${RUN_SH}"
chmod +x "${RUN_SH}"
sh -n "${RUN_SH}"

cat > "${FAKE_BIN}/systemctl" <<EOF
#!/bin/sh
if [ "\${1:-}" = "list-unit-files" ]; then
  echo "acvs.service enabled"
  exit 0
fi
if [ "\${1:-}" = "show" ]; then
  echo "${MOCK_MPC_PID}"
  exit 0
fi
echo "\$*" >> "${RUN_SYS_LOG}"
exit 0
EOF
chmod +x "${FAKE_BIN}/systemctl"

cat > "${RUN_TEST_DIR}/cratebridge" <<EOF
#!/bin/sh
echo "\$*" >> "${RUN_APP_LOG}"
exit 0
EOF
chmod +x "${RUN_TEST_DIR}/cratebridge"

cat > "${RUN_TEST_DIR}/watchdog.sh" <<'EOF'
#!/bin/sh
exit 0
EOF
chmod +x "${RUN_TEST_DIR}/watchdog.sh"

# 5a: Listed in 90-mpc-addins.conf with existing .so on disk, shim.ready missing -> refuses systemctl stop.
mkdir -p "${ADDIN_DST}"
: > "${ADDIN_DST}/libcratebridge_dispswap.so"
rm -f "${RUN_SYS_LOG}" "${RUN_APP_LOG}" "${RUN_STATUS}" "${RUN_READY}" "${RUN_PROC}/${MOCK_MPC_PID}/maps"
cat > "${RUN_SD}/acvs.service.d/90-mpc-addins.conf" <<EOF
[Service]
# lib: ${ADDIN_DST}/libcratebridge_dispswap.so
Environment="LD_PRELOAD=${ADDIN_DST}/libcratebridge_dispswap.so"
EOF
if PATH="${FAKE_BIN}:${PATH}" AZ0X_SCRIPT_SRCDIR="${RUN_TEST_DIR}" \
   CB_RUN_SYSTEMD_DIR="${RUN_SD}" CB_ETC_SYSTEMD_DIR="${ETC_SD}" \
   CB_PROC_ROOT="${RUN_PROC}" CB_SHIM_READY_FILE="${RUN_READY}" CB_STATUS_FILE="${RUN_STATUS}" \
   CB_SHIM_WAIT_RETRIES=1 sh "${RUN_SH}" >/dev/null 2>&1; then
  echo "FAIL: run.sh should refuse standalone fallback when dispswap is in 90-mpc-addins.conf" >&2
  exit 1
fi
grep -q '^reason=dispswap_not_ready$' "${RUN_STATUS}"
if [ -f "${RUN_SYS_LOG}" ] && grep -q '^stop ' "${RUN_SYS_LOG}"; then
  echo "FAIL: run.sh called systemctl stop when dispswap is in 90-mpc-addins.conf" >&2
  exit 1
fi

# 5a-missing: Listed in 90-mpc-addins.conf but .so missing on disk -> does not lock out standalone launch.
rm -f "${ADDIN_DST}/libcratebridge_dispswap.so" "${RUN_SYS_LOG}" "${RUN_APP_LOG}" "${RUN_STATUS}" "${RUN_READY}"
PATH="${FAKE_BIN}:${PATH}" AZ0X_SCRIPT_SRCDIR="${RUN_TEST_DIR}" \
  CB_RUN_SYSTEMD_DIR="${RUN_SD}" CB_ETC_SYSTEMD_DIR="${ETC_SD}" \
  CB_PROC_ROOT="${RUN_PROC}" CB_SHIM_READY_FILE="${RUN_READY}" CB_STATUS_FILE="${RUN_STATUS}" \
  CB_SHIM_WAIT_RETRIES=0 sh "${RUN_SH}" >/dev/null 2>&1
grep -q '^stop acvs$' "${RUN_SYS_LOG}"
grep -q -- '--mode takeover' "${RUN_APP_LOG}"

# 5b: Mapped in /proc/<pid>/maps (no 90-mpc-addins.conf), shim.ready missing -> refuses systemctl stop.
rm -f "${RUN_SD}/acvs.service.d/90-mpc-addins.conf" "${RUN_SYS_LOG}" "${RUN_APP_LOG}" "${RUN_STATUS}" "${RUN_READY}"
echo "7f000000-7f001000 r-xp 00000000 00:00 1 ${ADDIN_DST}/libcratebridge_dispswap.so" > "${RUN_PROC}/${MOCK_MPC_PID}/maps"
if PATH="${FAKE_BIN}:${PATH}" AZ0X_SCRIPT_SRCDIR="${RUN_TEST_DIR}" \
   CB_RUN_SYSTEMD_DIR="${RUN_SD}" CB_ETC_SYSTEMD_DIR="${ETC_SD}" \
   CB_PROC_ROOT="${RUN_PROC}" CB_SHIM_READY_FILE="${RUN_READY}" CB_STATUS_FILE="${RUN_STATUS}" \
   CB_SHIM_WAIT_RETRIES=1 sh "${RUN_SH}" >/dev/null 2>&1; then
  echo "FAIL: run.sh should refuse standalone fallback when dispswap is mapped in MPC" >&2
  exit 1
fi
grep -q '^reason=dispswap_not_ready$' "${RUN_STATUS}"
if [ -f "${RUN_SYS_LOG}" ] && grep -q '^stop ' "${RUN_SYS_LOG}"; then
  echo "FAIL: run.sh called systemctl stop when dispswap is mapped in MPC" >&2
  exit 1
fi

# 5c: Explicit CB_ALLOW_STANDALONE_FALLBACK=1 overrides guard and proceeds to standalone takeover.
rm -f "${RUN_SYS_LOG}" "${RUN_APP_LOG}" "${RUN_STATUS}" "${RUN_READY}"
PATH="${FAKE_BIN}:${PATH}" AZ0X_SCRIPT_SRCDIR="${RUN_TEST_DIR}" \
  CB_RUN_SYSTEMD_DIR="${RUN_SD}" CB_ETC_SYSTEMD_DIR="${ETC_SD}" \
  CB_PROC_ROOT="${RUN_PROC}" CB_SHIM_READY_FILE="${RUN_READY}" CB_STATUS_FILE="${RUN_STATUS}" \
  CB_SHIM_WAIT_RETRIES=0 CB_ALLOW_STANDALONE_FALLBACK=1 sh "${RUN_SH}" >/dev/null 2>&1
grep -q '^stop acvs$' "${RUN_SYS_LOG}"
grep -q -- '--mode takeover' "${RUN_APP_LOG}"

# 5d: Neither mapped nor listed, shim.ready missing -> normal standalone fallback works.
rm -f "${RUN_PROC}/${MOCK_MPC_PID}/maps" "${RUN_SD}/acvs.service.d/90-mpc-addins.conf" \
  "${RUN_SYS_LOG}" "${RUN_APP_LOG}" "${RUN_STATUS}" "${RUN_READY}"
PATH="${FAKE_BIN}:${PATH}" AZ0X_SCRIPT_SRCDIR="${RUN_TEST_DIR}" \
  CB_RUN_SYSTEMD_DIR="${RUN_SD}" CB_ETC_SYSTEMD_DIR="${ETC_SD}" \
  CB_PROC_ROOT="${RUN_PROC}" CB_SHIM_READY_FILE="${RUN_READY}" CB_STATUS_FILE="${RUN_STATUS}" \
  CB_SHIM_WAIT_RETRIES=0 sh "${RUN_SH}" >/dev/null 2>&1
grep -q '^stop acvs$' "${RUN_SYS_LOG}"
grep -q -- '--mode takeover' "${RUN_APP_LOG}"

# 5e: Valid shim.ready matching MainPID -> launches --mode overlay without stopping acvs.
rm -f "${RUN_SYS_LOG}" "${RUN_APP_LOG}" "${RUN_STATUS}"
printf 'abi=1\npid=%s\nw=800\nh=1280\nrot=270\n' "${MOCK_MPC_PID}" > "${RUN_READY}"
PATH="${FAKE_BIN}:${PATH}" AZ0X_SCRIPT_SRCDIR="${RUN_TEST_DIR}" \
  CB_RUN_SYSTEMD_DIR="${RUN_SD}" CB_ETC_SYSTEMD_DIR="${ETC_SD}" \
  CB_PROC_ROOT="${RUN_PROC}" CB_SHIM_READY_FILE="${RUN_READY}" CB_STATUS_FILE="${RUN_STATUS}" \
  sh "${RUN_SH}" >/dev/null 2>&1
grep -q -- '--mode overlay' "${RUN_APP_LOG}"
if [ -f "${RUN_SYS_LOG}" ] && grep -q '^stop ' "${RUN_SYS_LOG}"; then
  echo "FAIL: run.sh stopped acvs when shim.ready matched MPC" >&2
  exit 1
fi

# Case 6: run.sh 1-step update handoff (CB_POST_UPDATE=1) & crash rollback tests.
# 6a: Overlay RC=42 -> apply_staged_update() + CB_POST_UPDATE=1 preserves new VERSION and clears verify.pending.
rm -rf "${RUN_TEST_DIR}/.update" "${RUN_APP_LOG}" "${RUN_SYS_LOG}" /tmp/cratebridge.update-rolled-back
printf '0.1.1\n' > "${RUN_TEST_DIR}/VERSION"
mkdir -p "${RUN_TEST_DIR}/.update/stage"
printf '0.1.2\n' > "${RUN_TEST_DIR}/.update/stage/VERSION"
cp "${RUN_SH}" "${RUN_TEST_DIR}/.update/stage/run.sh"
cp "${RUN_TEST_DIR}/watchdog.sh" "${RUN_TEST_DIR}/.update/stage/watchdog.sh"
printf 'version=0.1.2\ntag=v0.1.2\nstage_dir=%s\n' "${RUN_TEST_DIR}/.update/stage" > "${RUN_TEST_DIR}/.update/apply.ready"
cat > "${RUN_TEST_DIR}/cratebridge" <<EOF
#!/bin/sh
echo "old \$*" >> "${RUN_APP_LOG}"
exit 42
EOF
cat > "${RUN_TEST_DIR}/.update/stage/cratebridge" <<EOF
#!/bin/sh
echo "new \$*" >> "${RUN_APP_LOG}"
rm -f "${RUN_TEST_DIR}/.update/verify.pending"
exit 0
EOF
chmod +x "${RUN_TEST_DIR}/cratebridge" "${RUN_TEST_DIR}/.update/stage/cratebridge"
printf 'abi=1\npid=%s\nw=800\nh=1280\nrot=270\n' "${MOCK_MPC_PID}" > "${RUN_READY}"
PATH="${FAKE_BIN}:${PATH}" AZ0X_SCRIPT_SRCDIR="${RUN_TEST_DIR}" \
  CB_RUN_SYSTEMD_DIR="${RUN_SD}" CB_ETC_SYSTEMD_DIR="${ETC_SD}" \
  CB_PROC_ROOT="${RUN_PROC}" CB_SHIM_READY_FILE="${RUN_READY}" CB_STATUS_FILE="${RUN_STATUS}" \
  CB_ADDIN_DST="${ADDIN_DST}" sh "${RUN_SH}" >/dev/null 2>&1
[ "$(cat "${RUN_TEST_DIR}/VERSION")" = "0.1.2" ]
[ ! -f "${RUN_TEST_DIR}/.update/apply.ready" ]
[ ! -f "${RUN_TEST_DIR}/.update/verify.pending" ]
grep -q '^old --mode overlay' "${RUN_APP_LOG}"
grep -q '^new --mode overlay' "${RUN_APP_LOG}"

# 6b: Stale verify.pending on non-post-update launch rolls back from .update/backup.
rm -rf "${RUN_APP_LOG}" /tmp/cratebridge.update-rolled-back
cat > "${RUN_TEST_DIR}/.update/backup/cratebridge" <<EOF
#!/bin/sh
echo "restored \$*" >> "${RUN_APP_LOG}"
exit 0
EOF
chmod +x "${RUN_TEST_DIR}/.update/backup/cratebridge"
: > "${RUN_TEST_DIR}/.update/verify.pending"
PATH="${FAKE_BIN}:${PATH}" AZ0X_SCRIPT_SRCDIR="${RUN_TEST_DIR}" \
  CB_RUN_SYSTEMD_DIR="${RUN_SD}" CB_ETC_SYSTEMD_DIR="${ETC_SD}" \
  CB_PROC_ROOT="${RUN_PROC}" CB_SHIM_READY_FILE="${RUN_READY}" CB_STATUS_FILE="${RUN_STATUS}" \
  sh "${RUN_SH}" >/dev/null 2>&1
[ "$(cat "${RUN_TEST_DIR}/VERSION")" = "0.1.1" ]
[ ! -f "${RUN_TEST_DIR}/.update/verify.pending" ]
[ -f /tmp/cratebridge.update-rolled-back ]
rm -f /tmp/cratebridge.update-rolled-back

# 6c: Standalone RC=42 -> apply_staged_update() + CB_POST_UPDATE=1 updates & relaunches cleanly.
rm -rf "${RUN_TEST_DIR}/.update" "${RUN_APP_LOG}" "${RUN_SYS_LOG}" "${RUN_READY}"
rm -f "${RUN_PROC}/${MOCK_MPC_PID}/maps" "${RUN_SD}/acvs.service.d/90-mpc-addins.conf"
printf '0.1.1\n' > "${RUN_TEST_DIR}/VERSION"
mkdir -p "${RUN_TEST_DIR}/.update/stage"
printf '0.1.2\n' > "${RUN_TEST_DIR}/.update/stage/VERSION"
cp "${RUN_SH}" "${RUN_TEST_DIR}/.update/stage/run.sh"
cp "${RUN_TEST_DIR}/watchdog.sh" "${RUN_TEST_DIR}/.update/stage/watchdog.sh"
printf 'version=0.1.2\ntag=v0.1.2\nstage_dir=%s\n' "${RUN_TEST_DIR}/.update/stage" > "${RUN_TEST_DIR}/.update/apply.ready"
cat > "${RUN_TEST_DIR}/cratebridge" <<EOF
#!/bin/sh
echo "old \$*" >> "${RUN_APP_LOG}"
exit 42
EOF
cat > "${RUN_TEST_DIR}/.update/stage/cratebridge" <<EOF
#!/bin/sh
echo "new \$*" >> "${RUN_APP_LOG}"
rm -f "${RUN_TEST_DIR}/.update/verify.pending"
exit 0
EOF
chmod +x "${RUN_TEST_DIR}/cratebridge" "${RUN_TEST_DIR}/.update/stage/cratebridge"
PATH="${FAKE_BIN}:${PATH}" AZ0X_SCRIPT_SRCDIR="${RUN_TEST_DIR}" \
  CB_RUN_SYSTEMD_DIR="${RUN_SD}" CB_ETC_SYSTEMD_DIR="${ETC_SD}" \
  CB_PROC_ROOT="${RUN_PROC}" CB_SHIM_READY_FILE="${RUN_READY}" CB_STATUS_FILE="${RUN_STATUS}" \
  CB_SHIM_WAIT_RETRIES=0 CB_ADDIN_DST="${ADDIN_DST}" sh "${RUN_SH}" >/dev/null 2>&1
[ "$(cat "${RUN_TEST_DIR}/VERSION")" = "0.1.2" ]
[ ! -f "${RUN_TEST_DIR}/.update/apply.ready" ]
[ ! -f "${RUN_TEST_DIR}/.update/verify.pending" ]
grep -q '^old --mode takeover' "${RUN_APP_LOG}"
grep -q '^new --mode takeover' "${RUN_APP_LOG}"

# 6d: SO_CHANGED=1 in overlay updates .so, writes mpc_pid=<pid> to reboot-mpc-required, never stops acvs.
rm -rf "${RUN_TEST_DIR}/.update" "${RUN_APP_LOG}" "${RUN_SYS_LOG}" /tmp/cratebridge.reboot-mpc-required
printf '0.1.2\n' > "${RUN_TEST_DIR}/VERSION"
mkdir -p "${RUN_TEST_DIR}/lib" "${RUN_TEST_DIR}/.update/stage/lib"
printf 'old-so\n' > "${ADDIN_DST}/libcratebridge_dispswap.so"
printf 'old-so\n' > "${RUN_TEST_DIR}/lib/libcratebridge_dispswap.so"
printf 'new-so\n' > "${RUN_TEST_DIR}/.update/stage/lib/libcratebridge_dispswap.so"
printf '0.1.3\n' > "${RUN_TEST_DIR}/.update/stage/VERSION"
cp "${RUN_SH}" "${RUN_TEST_DIR}/.update/stage/run.sh"
cp "${RUN_TEST_DIR}/watchdog.sh" "${RUN_TEST_DIR}/.update/stage/watchdog.sh"
printf 'version=0.1.3\ntag=v0.1.3\nstage_dir=%s\n' "${RUN_TEST_DIR}/.update/stage" > "${RUN_TEST_DIR}/.update/apply.ready"
cat > "${RUN_TEST_DIR}/cratebridge" <<EOF
#!/bin/sh
exit 42
EOF
cat > "${RUN_TEST_DIR}/.update/stage/cratebridge" <<EOF
#!/bin/sh
rm -f "${RUN_TEST_DIR}/.update/verify.pending"
exit 0
EOF
chmod +x "${RUN_TEST_DIR}/cratebridge" "${RUN_TEST_DIR}/.update/stage/cratebridge"
printf 'abi=1\npid=%s\nw=800\nh=1280\nrot=270\n' "${MOCK_MPC_PID}" > "${RUN_READY}"
PATH="${FAKE_BIN}:${PATH}" AZ0X_SCRIPT_SRCDIR="${RUN_TEST_DIR}" \
  CB_RUN_SYSTEMD_DIR="${RUN_SD}" CB_ETC_SYSTEMD_DIR="${ETC_SD}" \
  CB_PROC_ROOT="${RUN_PROC}" CB_SHIM_READY_FILE="${RUN_READY}" CB_STATUS_FILE="${RUN_STATUS}" \
  CB_ADDIN_DST="${ADDIN_DST}" sh "${RUN_SH}" >/dev/null 2>&1
[ "$(cat /tmp/cratebridge.reboot-mpc-required)" = "mpc_pid=${MOCK_MPC_PID}" ]
if [ -f "${RUN_SYS_LOG}" ] && grep -q '^stop ' "${RUN_SYS_LOG}"; then
  echo "FAIL: run.sh stopped acvs on SO_CHANGED=1 update" >&2
  exit 1
fi
rm -f /tmp/cratebridge.reboot-mpc-required

echo "PASS: 90-mpc-addins.conf append/idempotency/seed/autorun/uninstall + Option B + update handoff smoke tests"
