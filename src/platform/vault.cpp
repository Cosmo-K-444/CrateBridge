#include "platform/vault.hpp"

#include <cstring>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <vector>

#if CRATEBRIDGE_HAVE_LIBSODIUM
#include <sodium.h>
#endif

#include "core/logger.hpp"

namespace cratebridge {

namespace fs = std::filesystem;

namespace {
constexpr std::uint8_t kMagic[8] = {'C', 'B', 'V', 'A', 'U', 'L', 'T', '1'};
}  // namespace

CredentialVault::CredentialVault(std::string vault_file_path,
                                 std::string auto_unlock_file_path)
    : vault_path_(std::move(vault_file_path)),
      auto_unlock_path_(std::move(auto_unlock_file_path)) {}

bool CredentialVault::has_vault_file() const {
  std::error_code ec;
  return fs::exists(vault_path_, ec);
}

bool CredentialVault::is_dont_ask_again_enabled() const {
  std::error_code ec;
  return fs::exists(auto_unlock_path_, ec);
}

Error CredentialVault::create_or_unlock(const std::string& passphrase) {
#if !CRATEBRIDGE_HAVE_LIBSODIUM
  (void)passphrase;
  return Error::make(ErrorCode::Unsupported, "Built without libsodium");
#else
  if (sodium_init() < 0) {
    return Error::make(ErrorCode::IoError, "sodium_init failed");
  }
  if (passphrase.empty()) {
    return Error::make(ErrorCode::AuthFailed, "PIN or passphrase cannot be empty");
  }
  Logger::instance().register_secret(passphrase);

  if (!has_vault_file()) {
    secrets_.clear();
    active_passphrase_ = passphrase;
    unlocked_ = true;
    return save_with_key(passphrase);
  }
  Error e = load_with_key(passphrase);
  if (e.ok()) {
    active_passphrase_ = passphrase;
    unlocked_ = true;
  }
  return e;
#endif
}

Error CredentialVault::try_auto_unlock() {
#if !CRATEBRIDGE_HAVE_LIBSODIUM
  return Error::make(ErrorCode::Unsupported, "Built without libsodium");
#else
  if (!is_dont_ask_again_enabled()) {
    return Error::make(ErrorCode::AuthFailed, "Auto-unlock is disabled");
  }
  std::ifstream ifs(auto_unlock_path_, std::ios::binary);
  if (!ifs) return Error::make(ErrorCode::NotFound, "Auto-unlock token missing");
  std::string hex((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
  if (hex.size() < 4) return Error::make(ErrorCode::AuthFailed, "Invalid auto-unlock token");
  std::vector<std::uint8_t> decoded(hex.size() / 2);
  std::size_t out_len = 0;
  if (sodium_hex2bin(decoded.data(), decoded.size(), hex.c_str(), hex.size(),
                     nullptr, &out_len, nullptr) != 0) {
    return Error::make(ErrorCode::AuthFailed, "Corrupt auto-unlock token");
  }
  // Reversible local obfuscation ONLY - explicitly convenience-only per D9 threat model.
  std::string passphrase;
  passphrase.resize(out_len);
  for (std::size_t i = 0; i < out_len; ++i) {
    passphrase[i] = static_cast<char>(decoded[i] ^ 0x5Au);
  }
  return create_or_unlock(passphrase);
#endif
}

void CredentialVault::lock() {
#if CRATEBRIDGE_HAVE_LIBSODIUM
  if (!active_passphrase_.empty()) {
    sodium_memzero(&active_passphrase_[0], active_passphrase_.size());
  }
  for (auto& kv : secrets_) {
    if (!kv.second.empty()) sodium_memzero(&kv.second[0], kv.second.size());
  }
#endif
  active_passphrase_.clear();
  secrets_.clear();
  unlocked_ = false;
}

Error CredentialVault::set_secret(const std::string& key,
                                  const std::string& secret_value) {
  if (!unlocked_) return Error::make(ErrorCode::AuthFailed, "Vault is locked");
  secrets_[key] = secret_value;
  Logger::instance().register_secret(secret_value);
  return save();
}

Result<std::string> CredentialVault::get_secret(const std::string& key) const {
  if (!unlocked_) {
    return Result<std::string>::failure(
        Error::make(ErrorCode::AuthFailed, "Vault is locked"));
  }
  auto it = secrets_.find(key);
  if (it == secrets_.end()) {
    return Result<std::string>::failure(
        Error::make(ErrorCode::NotFound, "Secret key not found in vault"));
  }
  return Result<std::string>::success(it->second);
}

Error CredentialVault::remove_secret(const std::string& key) {
  if (!unlocked_) return Error::make(ErrorCode::AuthFailed, "Vault is locked");
  secrets_.erase(key);
  return save();
}

Error CredentialVault::set_dont_ask_again(bool enabled,
                                          const std::string& passphrase) {
#if !CRATEBRIDGE_HAVE_LIBSODIUM
  (void)enabled;
  (void)passphrase;
  return Error::make(ErrorCode::Unsupported, "Built without libsodium");
#else
  std::error_code ec;
  if (!enabled) {
    fs::remove(auto_unlock_path_, ec);
    return Error::success();
  }
  const std::string& effective_passphrase =
      (!passphrase.empty()) ? passphrase : (unlocked_ ? active_passphrase_ : passphrase);
  if (effective_passphrase.empty()) {
    return Error::make(ErrorCode::AuthFailed, "Passphrase required to enable auto-unlock");
  }
  std::vector<std::uint8_t> masked(effective_passphrase.size());
  for (std::size_t i = 0; i < effective_passphrase.size(); ++i) {
    masked[i] = static_cast<std::uint8_t>(effective_passphrase[i]) ^ 0x5Au;
  }
  std::string hex(masked.size() * 2 + 1, '\0');
  sodium_bin2hex(&hex[0], hex.size(), masked.data(), masked.size());
  hex.resize(masked.size() * 2);

  std::ofstream ofs(auto_unlock_path_, std::ios::binary | std::ios::trunc);
  if (!ofs) return Error::make(ErrorCode::IoError, "Cannot write auto-unlock file");
  ofs << hex;
  return ofs.good() ? Error::success()
                    : Error::make(ErrorCode::IoError, "Failed writing auto-unlock file");
#endif
}

Error CredentialVault::save() {
  if (!unlocked_) return Error::make(ErrorCode::AuthFailed, "Vault is locked");
  return save_with_key(active_passphrase_);
}

Error CredentialVault::save_with_key(const std::string& passphrase) {
#if !CRATEBRIDGE_HAVE_LIBSODIUM
  (void)passphrase;
  return Error::make(ErrorCode::Unsupported, "Built without libsodium");
#else
  nlohmann::json j = secrets_;
  std::string plain = j.dump();

  unsigned char salt[crypto_pwhash_SALTBYTES];
  unsigned char nonce[crypto_aead_xchacha20poly1305_ietf_NPUBBYTES];
  unsigned char key[crypto_aead_xchacha20poly1305_ietf_KEYBYTES];
  randombytes_buf(salt, sizeof(salt));
  randombytes_buf(nonce, sizeof(nonce));

  if (crypto_pwhash(key, sizeof(key), passphrase.c_str(), passphrase.size(), salt,
                    crypto_pwhash_OPSLIMIT_INTERACTIVE,
                    crypto_pwhash_MEMLIMIT_INTERACTIVE,
                    crypto_pwhash_ALG_ARGON2ID13) != 0) {
    sodium_memzero(key, sizeof(key));
    return Error::make(ErrorCode::IoError, "Vault key derivation failed");
  }

  std::vector<unsigned char> cipher(plain.size() + crypto_aead_xchacha20poly1305_ietf_ABYTES);
  unsigned long long cipher_len = 0;
  crypto_aead_xchacha20poly1305_ietf_encrypt(
      cipher.data(), &cipher_len,
      reinterpret_cast<const unsigned char*>(plain.data()), plain.size(),
      kMagic, sizeof(kMagic), nullptr, nonce, key);
  sodium_memzero(key, sizeof(key));
  sodium_memzero(&plain[0], plain.size());

  std::ofstream ofs(vault_path_, std::ios::binary | std::ios::trunc);
  if (!ofs) return Error::make(ErrorCode::IoError, "Cannot open vault file for writing");
  ofs.write(reinterpret_cast<const char*>(kMagic), sizeof(kMagic));
  ofs.write(reinterpret_cast<const char*>(salt), sizeof(salt));
  ofs.write(reinterpret_cast<const char*>(nonce), sizeof(nonce));
  ofs.write(reinterpret_cast<const char*>(cipher.data()),
            static_cast<std::streamsize>(cipher_len));
  return ofs.good() ? Error::success()
                    : Error::make(ErrorCode::IoError, "Failed writing vault file");
#endif
}

Error CredentialVault::load_with_key(const std::string& passphrase) {
#if !CRATEBRIDGE_HAVE_LIBSODIUM
  (void)passphrase;
  return Error::make(ErrorCode::Unsupported, "Built without libsodium");
#else
  std::ifstream ifs(vault_path_, std::ios::binary);
  if (!ifs) return Error::make(ErrorCode::NotFound, "Vault file not found");
  std::vector<unsigned char> blob((std::istreambuf_iterator<char>(ifs)),
                                  std::istreambuf_iterator<char>());
  const std::size_t hdr = sizeof(kMagic) + crypto_pwhash_SALTBYTES +
                          crypto_aead_xchacha20poly1305_ietf_NPUBBYTES;
  if (blob.size() < hdr + crypto_aead_xchacha20poly1305_ietf_ABYTES ||
      std::memcmp(blob.data(), kMagic, sizeof(kMagic)) != 0) {
    return Error::make(ErrorCode::ProtocolError, "Invalid vault file format");
  }
  const unsigned char* salt = blob.data() + sizeof(kMagic);
  const unsigned char* nonce = salt + crypto_pwhash_SALTBYTES;
  const unsigned char* cipher = nonce + crypto_aead_xchacha20poly1305_ietf_NPUBBYTES;
  std::size_t cipher_len = blob.size() - hdr;

  unsigned char key[crypto_aead_xchacha20poly1305_ietf_KEYBYTES];
  if (crypto_pwhash(key, sizeof(key), passphrase.c_str(), passphrase.size(), salt,
                    crypto_pwhash_OPSLIMIT_INTERACTIVE,
                    crypto_pwhash_MEMLIMIT_INTERACTIVE,
                    crypto_pwhash_ALG_ARGON2ID13) != 0) {
    sodium_memzero(key, sizeof(key));
    return Error::make(ErrorCode::IoError, "Vault key derivation failed");
  }

  std::vector<unsigned char> plain(cipher_len - crypto_aead_xchacha20poly1305_ietf_ABYTES);
  unsigned long long plain_len = 0;
  int ok = crypto_aead_xchacha20poly1305_ietf_decrypt(
      plain.data(), &plain_len, nullptr, cipher, cipher_len,
      kMagic, sizeof(kMagic), nonce, key);
  sodium_memzero(key, sizeof(key));
  if (ok != 0) {
    return Error::make(ErrorCode::AuthFailed, "Wrong PIN or passphrase");
  }

  std::string text(reinterpret_cast<const char*>(plain.data()), plain_len);
  sodium_memzero(plain.data(), plain.size());
  auto j = nlohmann::json::parse(text, nullptr, false);
  if (j.is_discarded() || !j.is_object()) {
    return Error::make(ErrorCode::ProtocolError, "Corrupt vault contents");
  }
  secrets_.clear();
  for (auto it = j.begin(); it != j.end(); ++it) {
    if (it.value().is_string()) {
      secrets_[it.key()] = it.value().get<std::string>();
      Logger::instance().register_secret(it.value().get<std::string>());
    }
  }
  return Error::success();
#endif
}

}  // namespace cratebridge
