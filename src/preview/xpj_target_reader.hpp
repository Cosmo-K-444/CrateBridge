#pragma once

#include <string>

#include "core/app_state.hpp"

namespace cratebridge {

struct TargetMusicalSettings {
  double bpm = 120.0;
  std::string key = "C";
  bool from_xpj = false;
};

// Reads target BPM/key from a saved .xpj project text/JSON payload.
// Falls back to last remembered manual values if absent or invalid (D15).
TargetMusicalSettings read_target_from_xpj_text(const std::string& xpj_text,
                                                const WarpSettings& remembered_fallback);

}  // namespace cratebridge
