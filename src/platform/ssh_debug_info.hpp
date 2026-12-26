#pragma once

namespace cratebridge {

// Secondary debug is built-in key-only SSH (D6).
// CrateBridge never spawns, alters, or assumes password auth for sshd.
inline const char* ssh_debug_guidance() {
  return "Secondary debug: built-in key-only SSH. Password auth is never assumed; "
         "no credentials or tokens are written to logs.";
}

}  // namespace cratebridge
