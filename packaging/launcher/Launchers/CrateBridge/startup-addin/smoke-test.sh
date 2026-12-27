#!/bin/sh
# Standalone manual smoke test for Option B runtime staging (vfat/noexec safe).
# Verifies cratebridge-daemon directly over its Unix socket (ping + list).
# Leaves autorun.sh, acvs, and preload_vfs.cpp's MPC-only guard untouched.

set -eu

SCRIPT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
RUNTIME_DIR="/tmp/cratebridge-runtime"
SETTINGS_FILE="${1:-${SCRIPT_DIR}/cratebridge-settings.json}"
SOCK_PATH="/tmp/cratebridge-vfs-smoke.sock"
CACHE_DIR="/tmp/cratebridge-vfs-smoke-cache"

mkdir -p "${RUNTIME_DIR}/lib" "${CACHE_DIR}"
cp "${SCRIPT_DIR}/cratebridge-daemon" "${RUNTIME_DIR}/cratebridge-daemon"
cp "${SCRIPT_DIR}/lib/libcratebridge_vfs.so" "${RUNTIME_DIR}/lib/libcratebridge_vfs.so"
chmod +x "${RUNTIME_DIR}/cratebridge-daemon" "${RUNTIME_DIR}/lib/libcratebridge_vfs.so"

"${RUNTIME_DIR}/cratebridge-daemon" \
  --socket "${SOCK_PATH}" \
  --settings "${SETTINGS_FILE}" \
  --cache-dir "${CACHE_DIR}" &
DAEMON_PID=$!

cleanup() {
  kill "${DAEMON_PID}" 2>/dev/null || true
  wait "${DAEMON_PID}" 2>/dev/null || true
  rm -f "${SOCK_PATH}"
}
trap cleanup EXIT INT TERM

sleep 1
echo "Checking daemon socket ${SOCK_PATH} (ping + list)..."
echo "Hint: libcratebridge_vfs.so uses CRATEBRIDGE_DAEMON_SOCK=${SOCK_PATH} (MPC-only guard)."
python3 - "${SOCK_PATH}" << 'PYEOF'
import json, socket, struct, sys

sock_path = sys.argv[1]

def call(payload):
    j = json.dumps(payload).encode("utf-8")
    frame = struct.pack(">II", len(j), 0) + j
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as s:
        s.settimeout(5.0)
        s.connect(sock_path)
        s.sendall(frame)
        hdr = b""
        while len(hdr) < 8:
            chunk = s.recv(8 - len(hdr))
            if not chunk:
                raise RuntimeError("EOF reading header")
            hdr += chunk
        jlen, blen = struct.unpack(">II", hdr)
        body = b""
        while len(body) < jlen:
            chunk = s.recv(jlen - len(body))
            if not chunk:
                raise RuntimeError("EOF reading body")
            body += chunk
        if blen:
            s.recv(blen)
        return json.loads(body.decode("utf-8"))

ping = call({"op": "ping", "path": ""})
print("ping:", json.dumps(ping))
assert ping.get("ok") is True, ping

listing = call({"op": "list", "path": ""})
print("list /:", json.dumps(listing))
assert listing.get("ok") is True, listing
PYEOF
echo "Smoke test finished cleanly."
