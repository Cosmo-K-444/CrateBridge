#!/bin/sh
# Clean rollback uninstaller for CrateBridge VFS boot persistence and runtime staging.
# Leaves root autorun.sh untouched.

set -u

VFS_RUNTIME_DIR="/tmp/cratebridge-vfs-runtime"
DAEMON_UNIT_PATH="/etc/systemd/system/cratebridge-daemon.service"
DROPIN_ACVS="/etc/systemd/system/acvs.service.d/cratebridge.conf"
DROPIN_INMUSIC="/etc/systemd/system/inmusic-mpc.service.d/cratebridge.conf"

if command -v systemctl >/dev/null 2>&1; then
  systemctl stop cratebridge-daemon.service 2>/dev/null || true
  systemctl disable cratebridge-daemon.service 2>/dev/null || true
fi

rm -f "${DAEMON_UNIT_PATH}" "${DROPIN_ACVS}" "${DROPIN_INMUSIC}" 2>/dev/null || true
rmdir /etc/systemd/system/acvs.service.d 2>/dev/null || true
rmdir /etc/systemd/system/inmusic-mpc.service.d 2>/dev/null || true

if command -v systemctl >/dev/null 2>&1; then
  systemctl daemon-reload 2>/dev/null || true
fi

if [ -f /tmp/cratebridge-daemon.pid ]; then
  DPID="$(cat /tmp/cratebridge-daemon.pid 2>/dev/null || true)"
  if [ -n "${DPID}" ] && kill -0 "${DPID}" 2>/dev/null; then
    kill "${DPID}" 2>/dev/null || true
  fi
  rm -f /tmp/cratebridge-daemon.pid 2>/dev/null || true
fi

rm -rf "${VFS_RUNTIME_DIR}" 2>/dev/null || true
rm -f /tmp/cratebridge-addin.active /tmp/cratebridge-addin.boundary-checked /tmp/cratebridge-daemon.sock 2>/dev/null || true

echo "CrateBridge VFS boot units, drop-ins, and ${VFS_RUNTIME_DIR} removed. Root autorun.sh was not touched."
echo "Restart acvs (or reboot) if MPC is currently running with LD_PRELOAD."
exit 0
