#pragma once

#include <map>
#include <string>

#include "core/error.hpp"

namespace cratebridge {

// Encrypted credential vault backed by libsodium (Argon2id + XChaCha20-Poly1305).
//
// THREAT MODEL (D9, 26 Dec 2026):
//   The optional "don't ask again" auto-unlock toggle stores a local wrapped
//   unlock token so later starts avoid re-entering the PIN/passphrase.
//   It is STRICTLY CONVENIENCE-ONLY: it prevents casual plaintext exposure in
//   logs, configs, and screenshots, and does NOT protect against root, SSH, or
//   SD-card access. Users can toggle it off at any time.
class CredentialVault {
 public:
  static constexpr const char* kThreatModelNotice =
      "\"Don't ask again\" is convenience-only: prevents casual plaintext "
      "exposure in logs/configs/screenshots; does NOT protect against root, "
      "SSH, or SD-card access.";

  CredentialVault(std::string vault_file_path, std::string auto_unlock_file_path);

  bool is_unlocked() const { return unlocked_; }
  bool has_vault_file() const;
  bool is_dont_ask_again_enabled() const;

  Error create_or_unlock(const std::string& passphrase);
  Error try_auto_unlock();
  void lock();

  Error set_secret(const std::string& key, const std::string& secret_value);
  Result<std::string> get_secret(const std::string& key) const;
  Error remove_secret(const std::string& key);

  Error set_dont_ask_again(bool enabled, const std::string& passphrase);
  Error save();

 private:
  Error save_with_key(const std::string& passphrase);
  Error load_with_key(const std::string& passphrase);

  std::string vault_path_;
  std::string auto_unlock_path_;
  std::string active_passphrase_;
  bool unlocked_ = false;
  std::map<std::string, std::string> secrets_;
};

}  // namespace cratebridge
