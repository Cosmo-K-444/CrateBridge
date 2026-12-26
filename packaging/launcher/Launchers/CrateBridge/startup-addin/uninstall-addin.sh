#!/bin/sh
# One-time opt-in startup add-in uninstaller (MODEL / BOUNDARY SCAFFOLD).
# Leaves root autorun.sh untouched.

set -u

rm -f /tmp/cratebridge-addin.active /tmp/cratebridge-addin.boundary-checked 2>/dev/null || true
echo "CrateBridge startup add-in runtime flags removed. Root autorun.sh was not touched."
exit 0
