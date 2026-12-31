#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/app_state.hpp"
#include "core/error.hpp"
#include "core/tag_store.hpp"

namespace cratebridge {

struct SettingsBundle {
  AppSettings settings;
  TagStore tags;
  bool has_tags = false;
  bool has_vault = false;
  std::vector<std::uint8_t> vault_bytes;
};

// Sanitizes a user-supplied filename for settings export, guaranteeing "<stem>.json".
std::string normalize_custom_json_filename(const std::string& raw,
                                           const std::string& fallback_stem = "cratebridge-backup");

// Validates strict "CBVAULT1" vault ciphertext format & minimum AEAD frame size.
bool is_valid_cbvault_blob(const std::vector<std::uint8_t>& bytes);

// Serializes { cratebridge_backup_version, settings, tags } plus optional raw CBVAULT1 blob.
// Never exports cratebridge.autounlock.
Result<std::string> export_settings_bundle_json(const AppSettings& settings,
                                                const TagStore& tags,
                                                const std::string& vault_path = {},
                                                bool include_vault = false);

// Validates either a wrapped backup bundle or a standalone cratebridge-settings.json object.
Result<SettingsBundle> parse_settings_bundle_json(const std::string& json_text);

// Creates .bak copies of existing files before atomically writing settings, tags, and optional vault.
Error apply_settings_bundle_to_disk(const SettingsBundle& bundle,
                                    const std::string& settings_path,
                                    const std::string& tags_path,
                                    const std::string& vault_path = {});

// When target_dir lacks a vault and has no profiles, rescues preserved settings/tags/vault/autounlock
// from another drive's Launchers/CrateBridge folder (backing up replaced files to .bak).
bool rescue_preserved_launcher_data(const std::string& target_dir,
                                    const std::vector<std::string>& candidate_dirs);

}  // namespace cratebridge
