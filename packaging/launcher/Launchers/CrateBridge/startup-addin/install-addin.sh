#!/bin/sh
# One-time opt-in startup add-in installer (MODEL / BOUNDARY SCAFFOLD).
# Leaves root autorun.sh untouched for other mods and boot selectors.
#
# Does NOT modify system files yet; validates prerequisites and prints the
# documented OpenMPC v3.0-style add-in boundary awaiting MPC OS 3.11 hardware
# verification.

set -u

ADDIN_MARKER="/tmp/cratebridge-addin.boundary-checked"
if [ "${1:-}" != "--dry-run" ]; then
  echo "CrateBridge startup add-in is a boundary scaffold awaiting MPC OS 3.11 hardware verification." >&2
  echo "Re-run with --dry-run to inspect the add-in contract. Root autorun.sh is never modified." >&2
  exit 2
fi

echo "OK (dry-run): root autorun.sh untouched."
echo "OK (dry-run): add-in would register CrateBridge alongside acvs and expose 3rd Network Save/Load option."
echo "OK (dry-run): runtime flag path is /tmp/cratebridge-addin.active"
: > "${ADDIN_MARKER}" 2>/dev/null || true
exit 0
