#include "stems/wav_writer.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <regex>
#include <unordered_set>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

#include "core/path_safety.hpp"

namespace cratebridge {

namespace fs = std::filesystem;

namespace {

void put_le16(std::uint8_t* dst, std::uint16_t v) {
  dst[0] = static_cast<std::uint8_t>(v & 0xFFu);
  dst[1] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
}

void put_le32(std::uint8_t* dst, std::uint32_t v) {
  dst[0] = static_cast<std::uint8_t>(v & 0xFFu);
  dst[1] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
  dst[2] = static_cast<std::uint8_t>((v >> 16) & 0xFFu);
  dst[3] = static_cast<std::uint8_t>((v >> 24) & 0xFFu);
}

void put_be32(std::uint8_t* dst, std::uint32_t v) {
  dst[0] = static_cast<std::uint8_t>((v >> 24) & 0xFFu);
  dst[1] = static_cast<std::uint8_t>((v >> 16) & 0xFFu);
  dst[2] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
  dst[3] = static_cast<std::uint8_t>(v & 0xFFu);
}

void put_syncsafe32(std::uint8_t* dst, std::uint32_t v) {
  dst[0] = static_cast<std::uint8_t>((v >> 21) & 0x7Fu);
  dst[1] = static_cast<std::uint8_t>((v >> 14) & 0x7Fu);
  dst[2] = static_cast<std::uint8_t>((v >> 7) & 0x7Fu);
  dst[3] = static_cast<std::uint8_t>(v & 0x7Fu);
}

void append_id3v23_frame(std::vector<std::uint8_t>& out,
                         const char id[4],
                         const std::vector<std::uint8_t>& payload) {
  if (payload.empty()) return;
  const std::size_t off = out.size();
  out.resize(off + 10u + payload.size());
  std::memcpy(out.data() + off, id, 4);
  put_be32(out.data() + off + 4, static_cast<std::uint32_t>(payload.size()));
  out[off + 8] = 0;
  out[off + 9] = 0;
  std::memcpy(out.data() + off + 10, payload.data(), payload.size());
}

std::vector<std::uint8_t> build_id3_subchunk_payload(const WavExportMetadata* meta) {
  if (!meta) return {};
  if (meta->tkey.empty() && meta->bpm <= 0.0) return {};
  std::vector<std::uint8_t> frames;
  if (!meta->tkey.empty()) {
    std::vector<std::uint8_t> tkey_pay;
    tkey_pay.push_back(0x03u);  // UTF-8
    tkey_pay.insert(tkey_pay.end(), meta->tkey.begin(), meta->tkey.end());
    append_id3v23_frame(frames, "TKEY", tkey_pay);

    std::vector<std::uint8_t> txxx_pay;
    txxx_pay.push_back(0x03u);  // UTF-8
    const std::string desc = "INITIALKEY";
    txxx_pay.insert(txxx_pay.end(), desc.begin(), desc.end());
    txxx_pay.push_back(0x00u);
    txxx_pay.insert(txxx_pay.end(), meta->tkey.begin(), meta->tkey.end());
    append_id3v23_frame(frames, "TXXX", txxx_pay);
  }
  if (meta->bpm > 0.0) {
    char bpm_buf[32];
    std::snprintf(bpm_buf, sizeof(bpm_buf), "%.2f", meta->bpm);
    std::string bpm_str(bpm_buf);
    std::vector<std::uint8_t> tbpm_pay;
    tbpm_pay.push_back(0x03u);
    tbpm_pay.insert(tbpm_pay.end(), bpm_str.begin(), bpm_str.end());
    append_id3v23_frame(frames, "TBPM", tbpm_pay);
  }
  if (frames.empty()) return {};
  std::vector<std::uint8_t> tag(10u + frames.size(), 0u);
  tag[0] = 'I';
  tag[1] = 'D';
  tag[2] = '3';
  tag[3] = 0x03u;  // ID3v2.3
  tag[4] = 0x00u;
  tag[5] = 0x00u;
  put_syncsafe32(tag.data() + 6, static_cast<std::uint32_t>(frames.size()));
  std::memcpy(tag.data() + 10, frames.data(), frames.size());
  return tag;
}

void pack_s24(std::uint8_t* dst, float sample) {
  const float clamped = std::clamp(std::isfinite(sample) ? sample : 0.0f, -1.0f, 1.0f);
  const double scaled = std::round(static_cast<double>(clamped) * 8388607.0);
  const std::int32_t v = static_cast<std::int32_t>(
      std::clamp(scaled, -8388608.0, 8388607.0));
  const std::uint32_t u = static_cast<std::uint32_t>(v);
  dst[0] = static_cast<std::uint8_t>(u & 0xFFu);
  dst[1] = static_cast<std::uint8_t>((u >> 8) & 0xFFu);
  dst[2] = static_cast<std::uint8_t>((u >> 16) & 0xFFu);
}

bool fsync_wav_path(const fs::path& p) {
#ifdef _WIN32
  int fd = ::_wopen(p.wstring().c_str(), _O_RDWR | _O_BINARY);
  if (fd < 0) return false;
  int rc = ::_commit(fd);
  ::_close(fd);
  return rc == 0;
#else
  int fd = ::open(p.c_str(), O_RDWR);
  if (fd < 0) fd = ::open(p.c_str(), O_RDONLY);
  if (fd < 0) return false;
  int rc = ::fsync(fd);
  ::close(fd);
  return rc == 0;
#endif
}

std::string lowercase_str(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

std::string strip_trailing_new_suffix(std::string stem) {
  // Repeatedly strip trailing "_new" or "_new_<digits>" (case-insensitive)
  // so re-saving a baked *_new.wav yields <base>_new_2.wav instead of *_new_new.wav.
  for (;;) {
    std::string low = lowercase_str(stem);
    static const std::regex re_new_tail(R"(_new(?:_[0-9]+)?$)");
    std::smatch m;
    if (std::regex_search(low, m, re_new_tail)) {
      stem.resize(stem.size() - static_cast<std::size_t>(m.length(0)));
    } else {
      break;
    }
  }
  return stem;
}

std::string build_stem_base(const std::string& base_name,
                            const std::string& stem_label) {
  fs::path bp(base_name);
  std::string orig_stem = sanitize_stem_filename_part(bp.stem().string());
  if (lowercase_str(stem_label) == "new") {
    orig_stem = strip_trailing_new_suffix(std::move(orig_stem));
  }
  if (orig_stem.empty()) orig_stem = "sample";
  std::string st = sanitize_stem_filename_part(stem_label);
  if (st.empty()) st = "stem";
  return orig_stem + "_" + st;
}

}  // namespace

std::string sanitize_stem_filename_part(const std::string& raw) {
  std::string out;
  out.reserve(raw.size());
  for (unsigned char ch : raw) {
    if (ch < 0x20 || ch == 0x7F || ch == '/' || ch == '\\' || ch == ':' ||
        ch == '*' || ch == '?' || ch == '"' || ch == '<' || ch == '>' || ch == '|') {
      out.push_back('_');
    } else {
      out.push_back(static_cast<char>(ch));
    }
  }
  while (!out.empty() && (out.front() == '.' || out.front() == ' ')) out.erase(out.begin());
  while (!out.empty() && (out.back() == '.' || out.back() == ' ')) out.pop_back();
  if (out.size() > 180) out.resize(180);
  return out;
}

std::string rewrite_filename_stem_for_key(const std::string& orig_filename,
                                          const std::string& target_key) {
  std::string stem = sanitize_stem_filename_part(fs::path(orig_filename).stem().string());
  if (stem.empty()) stem = "sample";
  if (target_key.empty()) return stem;

  // Match explicit standalone key tokens bounded by string ends or separators (_, -, space, (, [, .),
  // avoiding words like Amp_Loop.
  static const std::regex re_key(
      R"((^|[_\-\s(\[])(([A-G])([#b]?)(?:[ \t]*([Mm][Aa][Jj](?:[Oo][Rr])?|[Mm][Ii][Nn](?:[Oo][Rr])?|m|M)(?:[79])?)?|([a-g])(?:([#b])(?:[ \t]*([Mm][Aa][Jj](?:[Oo][Rr])?|[Mm][Ii][Nn](?:[Oo][Rr])?|m)(?:[79])?)?|[ \t]*([Mm][Aa][Jj](?:[Oo][Rr])?|[Mm][Ii][Nn](?:[Oo][Rr])?|m)(?:[79])?))(?=$|[_\-\s.)\]]))");

  std::string out;
  std::size_t last = 0;
  bool replaced = false;
  for (std::sregex_iterator it(stem.begin(), stem.end(), re_key), end; it != end; ++it) {
    const std::smatch& m = *it;
    const std::size_t m_pos = static_cast<std::size_t>(m.position(0));
    const std::size_t delim_len = static_cast<std::size_t>(m.length(1));
    const std::size_t m_end = m_pos + static_cast<std::size_t>(m.length(0));
    out.append(stem, last, m_pos + delim_len - last);
    out += target_key;
    last = m_end;
    replaced = true;
  }
  out.append(stem, last, stem.size() - last);
  return replaced ? out : stem;
}

std::string compute_unique_stem_filename(const std::string& local_dir,
                                         const std::string& base_name,
                                         const std::string& stem_label) {
  const std::string prefix = build_stem_base(base_name, stem_label);
  std::string cand = prefix + ".wav";
  std::error_code ec;
  if (!fs::exists(fs::path(local_dir) / cand, ec)) {
    return cand;
  }
  for (int i = 2; i < 10000; ++i) {
    cand = prefix + "_" + std::to_string(i) + ".wav";
    if (!fs::exists(fs::path(local_dir) / cand, ec)) {
      return cand;
    }
  }
  return prefix + "_export.wav";
}

std::string compute_unique_stem_filename_from_set(const std::vector<std::string>& existing_names,
                                                  const std::string& base_name,
                                                  const std::string& stem_label) {
  std::unordered_set<std::string> used;
  used.reserve(existing_names.size());
  for (const auto& n : existing_names) {
    used.insert(lowercase_str(n));
  }
  const std::string prefix = build_stem_base(base_name, stem_label);
  std::string cand = prefix + ".wav";
  if (used.count(lowercase_str(cand)) == 0) {
    return cand;
  }
  for (int i = 2; i < 10000; ++i) {
    cand = prefix + "_" + std::to_string(i) + ".wav";
    if (used.count(lowercase_str(cand)) == 0) {
      return cand;
    }
  }
  return prefix + "_export.wav";
}

std::string normalize_custom_wav_filename(const std::string& raw,
                                          const std::string& fallback_stem) {
  std::string trimmed = raw;
  while (!trimmed.empty() && std::isspace(static_cast<unsigned char>(trimmed.front()))) {
    trimmed.erase(trimmed.begin());
  }
  while (!trimmed.empty() && std::isspace(static_cast<unsigned char>(trimmed.back()))) {
    trimmed.pop_back();
  }
  if (trimmed.size() >= 4u) {
    std::string tail = lowercase_str(trimmed.substr(trimmed.size() - 4u));
    if (tail == ".wav") {
      trimmed.resize(trimmed.size() - 4u);
    }
  }
  std::string stem = sanitize_stem_filename_part(trimmed);
  if (stem.empty()) {
    stem = sanitize_stem_filename_part(fallback_stem);
  }
  if (stem.empty()) stem = "sample";
  return stem + ".wav";
}

std::string compute_unique_wav_filename(const std::string& local_dir,
                                        const std::string& normalized_wav_name) {
  std::string safe = normalize_custom_wav_filename(normalized_wav_name, "sample");
  std::string prefix = safe.substr(0, safe.size() - 4u);
  std::error_code ec;
  if (!fs::exists(fs::path(local_dir) / safe, ec)) {
    return safe;
  }
  for (int i = 2; i < 10000; ++i) {
    std::string cand = prefix + "_" + std::to_string(i) + ".wav";
    if (!fs::exists(fs::path(local_dir) / cand, ec)) {
      return cand;
    }
  }
  return prefix + "_export.wav";
}

std::string compute_unique_wav_filename_from_set(const std::vector<std::string>& existing_names,
                                                 const std::string& normalized_wav_name) {
  std::unordered_set<std::string> used;
  used.reserve(existing_names.size());
  for (const auto& n : existing_names) {
    used.insert(lowercase_str(n));
  }
  std::string safe = normalize_custom_wav_filename(normalized_wav_name, "sample");
  std::string prefix = safe.substr(0, safe.size() - 4u);
  if (used.count(lowercase_str(safe)) == 0) {
    return safe;
  }
  for (int i = 2; i < 10000; ++i) {
    std::string cand = prefix + "_" + std::to_string(i) + ".wav";
    if (used.count(lowercase_str(cand)) == 0) {
      return cand;
    }
  }
  return prefix + "_export.wav";
}

std::string compute_unique_baked_filename(const std::string& local_dir,
                                          const std::string& orig_filename) {
  return compute_unique_stem_filename(local_dir, orig_filename, "new");
}

std::string compute_unique_baked_filename_from_set(const std::vector<std::string>& existing_names,
                                                   const std::string& orig_filename) {
  return compute_unique_stem_filename_from_set(existing_names, orig_filename, "new");
}

Error encode_wav_24bit_pcm(const StereoFloatBuffer& buf,
                           std::vector<std::uint8_t>& out_bytes,
                           std::uint16_t out_channels,
                           const WavExportMetadata* meta) {
  out_bytes.clear();
  if (buf.empty() || buf.sample_rate == 0) {
    return Error::make(ErrorCode::InvalidPath, "Cannot encode empty audio buffer to WAV");
  }
  const std::size_t frames = buf.frames();
  const std::uint16_t channels = (out_channels == 1u) ? 1u : 2u;
  const std::uint16_t bits = 24u;
  const std::uint16_t block_align = static_cast<std::uint16_t>(channels * (bits / 8u));
  const std::uint64_t data_bytes_u64 =
      static_cast<std::uint64_t>(frames) * static_cast<std::uint64_t>(block_align);
  const std::vector<std::uint8_t> id3_payload = build_id3_subchunk_payload(meta);
  const std::size_t id3_chunk_bytes =
      id3_payload.empty() ? 0u : (8u + id3_payload.size() + (id3_payload.size() & 1u));
  if (data_bytes_u64 + id3_chunk_bytes > 0x7FFFFFF0ull) {
    return Error::make(ErrorCode::IoError, "WAV payload exceeds 2 GB RIFF limit");
  }
  const std::uint32_t data_bytes = static_cast<std::uint32_t>(data_bytes_u64);
  const std::uint32_t riff_size = static_cast<std::uint32_t>(36u + data_bytes + id3_chunk_bytes);

  out_bytes.resize(44u + static_cast<std::size_t>(data_bytes) + id3_chunk_bytes, 0u);
  std::uint8_t* h = out_bytes.data();
  std::memcpy(h + 0, "RIFF", 4);
  put_le32(h + 4, riff_size);
  std::memcpy(h + 8, "WAVE", 4);
  std::memcpy(h + 12, "fmt ", 4);
  put_le32(h + 16, 16u);
  put_le16(h + 20, 1u);  // PCM
  put_le16(h + 22, channels);
  put_le32(h + 24, buf.sample_rate);
  put_le32(h + 28, buf.sample_rate * static_cast<std::uint32_t>(block_align));
  put_le16(h + 32, block_align);
  put_le16(h + 34, bits);
  std::memcpy(h + 36, "data", 4);
  put_le32(h + 40, data_bytes);

  std::uint8_t* pcm = h + 44;
  if (channels == 1u) {
    for (std::size_t i = 0; i < frames; ++i) {
      float mono = 0.5f * (buf.left[i] + buf.right[i]);
      pack_s24(pcm + i * 3u, mono);
    }
  } else {
    for (std::size_t i = 0; i < frames; ++i) {
      pack_s24(pcm + i * 6u, buf.left[i]);
      pack_s24(pcm + i * 6u + 3u, buf.right[i]);
    }
  }

  if (!id3_payload.empty()) {
    std::uint8_t* id3_ptr = h + 44u + data_bytes;
    std::memcpy(id3_ptr, "id3 ", 4);
    put_le32(id3_ptr + 4, static_cast<std::uint32_t>(id3_payload.size()));
    std::memcpy(id3_ptr + 8, id3_payload.data(), id3_payload.size());
  }
  return Error::success();
}

Error write_wav_24bit_pcm_atomic(const std::string& final_path,
                                 const StereoFloatBuffer& buf,
                                 std::uint16_t out_channels,
                                 const WavExportMetadata* meta) {
  std::vector<std::uint8_t> bytes;
  Error enc = encode_wav_24bit_pcm(buf, bytes, out_channels, meta);
  if (!enc.ok()) return enc;

  fs::path target(final_path);
  std::string fname = target.filename().string();
  if (!validate_single_filename(fname).ok()) {
    return Error::make(ErrorCode::InvalidPath, "Invalid WAV filename");
  }
  std::error_code ec;
  if (target.has_parent_path()) {
    fs::create_directories(target.parent_path(), ec);
    if (ec) {
      return Error::make(ErrorCode::IoError, "Cannot create destination folder");
    }
  }

  fs::path part_path = target.string() + ".part";
  {
    std::ofstream ofs(part_path, std::ios::binary | std::ios::trunc);
    if (!ofs) {
      return Error::make(ErrorCode::IoError, "Cannot open temp .part file for WAV export");
    }
    ofs.write(reinterpret_cast<const char*>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
    ofs.flush();
    if (!ofs) {
      ofs.close();
      fs::remove(part_path, ec);
      return Error::make(ErrorCode::IoError, "Failed writing WAV data");
    }
  }

  if (!fsync_wav_path(part_path)) {
    fs::remove(part_path, ec);
    return Error::make(ErrorCode::IoError, "fsync failed writing WAV export");
  }

  const auto written_size = fs::file_size(part_path, ec);
  if (ec || written_size != bytes.size()) {
    fs::remove(part_path, ec);
    return Error::make(ErrorCode::IoError, "WAV size verification failed");
  }

  fs::rename(part_path, target, ec);
  if (ec) {
    fs::remove(part_path, ec);
    return Error::make(ErrorCode::IoError, "Failed finalizing WAV export");
  }
  return Error::success();
}

}  // namespace cratebridge
