#!/bin/sh
# Clean rollback uninstaller for Option B runtime flags / manual daemon.
# Leaves root autorun.sh untouched.

set -u

if [ -f /tmp/cratebridge-daemon.pid ]; then
  DPID="$(cat /tmp/cratebridge-daemon.pid 2>/dev/null || true)"
  if [ -n "${DPID}" ] && kill -0 "${DPID}" 2>/dev/null; then
    kill "${DPID}" 2>/dev/null || true
  fi
  rm -f /tmp/cratebridge-daemon.pid 2>/dev/null || true
fi
rm -f /tmp/cratebridge-addin.active /tmp/cratebridge-addin.boundary-checked /tmp/cratebridge-daemon.sock 2>/dev/null || true
echo "CrateBridge Option B runtime flags and socket removed. Root autorun.sh was not touched."
exit 0
