#pragma once

#include <string>

#include "core/error.hpp"

namespace cratebridge {

// Writes payload atomically to path using a temp file in the same directory,
// flushing/fsyncing (_commit on Windows) before closing and renaming.
Error atomic_write_text_file(const std::string& path, const std::string& payload);

}  // namespace cratebridge
