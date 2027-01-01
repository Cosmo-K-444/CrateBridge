#pragma once

#include <string>

#include "core/error.hpp"

namespace cratebridge {

// Normalizes relative source paths using '/' separators and refuses '..',
// leading NUL bytes, and root escapes.
Result<std::string> normalize_relative_path(const std::string& raw);

// Joins a base folder and relative path safely. Returns InvalidPath if the
// resulting path would escape above root.
Result<std::string> join_safe_path(const std::string& base,
                                   const std::string& rel);

// Validates a single file name (no '/' or '\', no '..', no NUL, non-empty).
Result<std::string> validate_single_filename(const std::string& name);

// Validates and trims a new directory name for local FAT/exFAT and SMB mounts.
Result<std::string> validate_directory_name(const std::string& raw);

// Checks whether a filesystem path resides strictly within canonical root.
bool is_within_root(const std::string& canonical_root,
                    const std::string& canonical_candidate);

// Case-insensitive extension check helper (e.g. ".wav").
std::string lowercase_extension(const std::string& path);

}  // namespace cratebridge
