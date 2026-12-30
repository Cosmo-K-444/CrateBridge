#include "preview/audio_decoder.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>

#if CRATEBRIDGE_HAVE_DR_LIBS
#define DR_WAV_IMPLEMENTATION
#include <dr_wav.h>
#define DR_FLAC_IMPLEMENTATION
#include <dr_flac.h>
#define DR_MP3_IMPLEMENTATION
#include <dr_mp3.h>
#endif

#if CRATEBRIDGE_HAVE_STB_VORBIS
#include <stb_vorbis.c>
#endif

namespace cratebridge {

namespace {

std::uint16_t read_be16(const std::uint8_t* p) {
  return static_cast<std::uint16_t>((static_cast<std::uint16_t>(p[0]) << 8) | p[1]);
}

std::uint32_t read_be32(const std::uint8_t* p) {
  return (static_cast<std::uint32_t>(p[0]) << 24) |
         (static_cast<std::uint32_t>(p[1]) << 16) |
         (static_cast<std::uint32_t>(p[2]) << 8) | p[3];
}

std::uint16_t read_le16(const std::uint8_t* p) {
  return static_cast<std::uint16_t>(p[0] | (static_cast<std::uint16_t>(p[1]) << 8));
}

std::uint32_t read_le32(const std::uint8_t* p) {
  return static_cast<std::uint32_t>(p[0]) |
         (static_cast<std::uint32_t>(p[1]) << 8) |
         (static_cast<std::uint32_t>(p[2]) << 16) |
         (static_cast<std::uint32_t>(p[3]) << 24);
}

std::string trim_meta_copy(const std::string& s) {
  std::size_t a = 0;
  while (a < s.size() && (std::isspace(static_cast<unsigned char>(s[a])) || s[a] == '\0')) ++a;
  std::size_t b = s.size();
  while (b > a && (std::isspace(static_cast<unsigned char>(s[b - 1])) || s[b - 1] == '\0')) --b;
  return s.substr(a, b - a);
}

std::string to_lower_meta(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

std::string midi_note_to_key(int midi_note) {
  if (midi_note < 0 || midi_note > 127) return {};
  static const char* const kNotes[12] = {
      "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
  return kNotes[midi_note % 12];
}

std::string normalize_meta_key(const std::string& raw) {
  std::string s = trim_meta_copy(raw);
  if (s.empty()) return {};
  std::string low = to_lower_meta(s);
  if (low == "none" || low == "o" || low == "n/a") return {};
  // Numeric MIDI note stored in tag string (e.g. "60").
  bool all_digits = std::all_of(s.begin(), s.end(),
                                [](unsigned char c) { return std::isdigit(c) != 0; });
  if (all_digits) {
    int midi = std::atoi(s.c_str());
    if (midi >= 0 && midi <= 127) return midi_note_to_key(midi);
    return {};
  }
  char letter = static_cast<char>(std::toupper(static_cast<unsigned char>(s[0])));
  if (letter < 'A' || letter > 'G') return {};
  std::string out(1, letter);
  std::size_t pos = 1;
  if (pos < s.size() && (s[pos] == '#' || s[pos] == 'b' || s[pos] == 'B')) {
    out.push_back(s[pos] == '#' ? '#' : 'b');
    ++pos;
  }
  std::string rest = to_lower_meta(s.substr(pos));
  if (rest == "m" || rest == "min" || rest == "minor") {
    out.push_back('m');
  } else if (!rest.empty() && rest != "maj" && rest != "major") {
    return {};
  }
  return out;
}

void maybe_set_key_tag(AudioMetadata* meta, const std::string& raw_key) {
  if (!meta || meta->has_key_tag) return;
  std::string k = normalize_meta_key(raw_key);
  if (!k.empty()) {
    meta->has_key_tag = true;
    meta->key_tag = std::move(k);
  }
}

void maybe_set_bpm_tag(AudioMetadata* meta, double bpm) {
  if (!meta || meta->has_bpm_tag) return;
  if (std::isfinite(bpm) && bpm >= 40.0 && bpm <= 220.0) {
    meta->has_bpm_tag = true;
    meta->bpm_tag = bpm;
  }
}

void maybe_set_bpm_str(AudioMetadata* meta, const std::string& raw_bpm) {
  std::string s = trim_meta_copy(raw_bpm);
  if (s.empty()) return;
  char* endp = nullptr;
  double val = std::strtod(s.c_str(), &endp);
  if (endp != s.c_str()) maybe_set_bpm_tag(meta, val);
}

std::string decode_id3_text_payload(const std::uint8_t* p, std::size_t n) {
  if (!p || n == 0) return {};
  const std::uint8_t enc = p[0];
  const std::uint8_t* data = p + 1;
  std::size_t dlen = n - 1;
  if (enc == 0 || enc == 3) {
    return std::string(reinterpret_cast<const char*>(data), dlen);
  }
  if (enc == 1 || enc == 2) {
    bool le = (enc == 1);
    if (dlen >= 2 && enc == 1) {
      if (data[0] == 0xFF && data[1] == 0xFE) {
        le = true;
        data += 2;
        dlen -= 2;
      } else if (data[0] == 0xFE && data[1] == 0xFF) {
        le = false;
        data += 2;
        dlen -= 2;
      }
    }
    std::string out;
    out.reserve(dlen / 2);
    for (std::size_t i = 0; i + 1 < dlen; i += 2) {
      std::uint16_t u = le ? static_cast<std::uint16_t>(data[i] | (data[i + 1] << 8))
                           : static_cast<std::uint16_t>((data[i] << 8) | data[i + 1]);
      if (u == 0) break;
      if (u < 0x80) out.push_back(static_cast<char>(u));
    }
    return out;
  }
  return {};
}

void parse_id3v2_tags(const std::uint8_t* p, std::size_t len, AudioMetadata* out_meta) {
  if (!out_meta || !p || len < 10) return;
  if (std::memcmp(p, "ID3", 3) != 0) return;
  const std::uint8_t ver = p[3];
  if (ver < 3 || ver > 4) return;
  const std::uint8_t flags = p[5];
  const std::uint32_t tag_size =
      ((static_cast<std::uint32_t>(p[6] & 0x7Fu)) << 21) |
      ((static_cast<std::uint32_t>(p[7] & 0x7Fu)) << 14) |
      ((static_cast<std::uint32_t>(p[8] & 0x7Fu)) << 7) |
      static_cast<std::uint32_t>(p[9] & 0x7Fu);
  const std::size_t end = std::min<std::size_t>(len, 10 + static_cast<std::size_t>(tag_size));
  std::size_t pos = 10;
  if ((flags & 0x40u) != 0 && pos + 4 <= end) {
    std::uint32_t ext_sz = (ver == 4)
        ? (((static_cast<std::uint32_t>(p[pos] & 0x7Fu)) << 21) |
           ((static_cast<std::uint32_t>(p[pos + 1] & 0x7Fu)) << 14) |
           ((static_cast<std::uint32_t>(p[pos + 2] & 0x7Fu)) << 7) |
           static_cast<std::uint32_t>(p[pos + 3] & 0x7Fu))
        : (read_be32(p + pos) + 4);
    pos += ext_sz;
  }
  while (pos + 10 <= end) {
    if (p[pos] == 0) break;
    std::uint32_t fsz = (ver == 4)
        ? (((static_cast<std::uint32_t>(p[pos + 4] & 0x7Fu)) << 21) |
           ((static_cast<std::uint32_t>(p[pos + 5] & 0x7Fu)) << 14) |
           ((static_cast<std::uint32_t>(p[pos + 6] & 0x7Fu)) << 7) |
           static_cast<std::uint32_t>(p[pos + 7] & 0x7Fu))
        : read_be32(p + pos + 4);
    if (fsz == 0 || pos + 10 + fsz > end) break;
    if (std::memcmp(p + pos, "TKEY", 4) == 0) {
      maybe_set_key_tag(out_meta, decode_id3_text_payload(p + pos + 10, fsz));
    } else if (std::memcmp(p + pos, "TBPM", 4) == 0) {
      maybe_set_bpm_str(out_meta, decode_id3_text_payload(p + pos + 10, fsz));
    }
    pos += 10 + fsz;
  }
}

void parse_vorbis_comments(const std::uint8_t* p, std::size_t len, AudioMetadata* out_meta) {
  if (!out_meta || !p || len < 8) return;
  std::uint32_t vendor_len = read_le32(p);
  std::size_t pos = 4;
  if (vendor_len > len - pos) return;
  pos += vendor_len;
  if (pos + 4 > len) return;
  std::uint32_t count = read_le32(p + pos);
  pos += 4;
  for (std::uint32_t i = 0; i < count && pos + 4 <= len; ++i) {
    std::uint32_t clen = read_le32(p + pos);
    pos += 4;
    if (clen > len - pos) break;
    std::string entry(reinterpret_cast<const char*>(p + pos), clen);
    pos += clen;
    auto eq = entry.find('=');
    if (eq == std::string::npos) continue;
    std::string k = to_lower_meta(trim_meta_copy(entry.substr(0, eq)));
    std::string v = entry.substr(eq + 1);
    if (k == "initialkey" || k == "key") {
      maybe_set_key_tag(out_meta, v);
    } else if (k == "bpm" || k == "tempo") {
      maybe_set_bpm_str(out_meta, v);
    }
  }
}

#if CRATEBRIDGE_HAVE_DR_LIBS
void parse_wav_metadata_chunks(const std::uint8_t* p, std::size_t len, AudioMetadata* out_meta) {
  if (!out_meta || !p || len < 12) return;
  std::size_t pos = 12;
  int smpl_note = -1;
  int acid_note = -1;
  double acid_bpm = 0.0;
  while (pos + 8 <= len) {
    const std::uint8_t* ch = p + pos;
    std::uint32_t csize = read_le32(ch + 4);
    std::size_t body = pos + 8;
    if (csize > len - body) break;
    if ((std::memcmp(ch, "id3 ", 4) == 0 || std::memcmp(ch, "ID3 ", 4) == 0) && csize >= 10) {
      parse_id3v2_tags(p + body, csize, out_meta);
    } else if (std::memcmp(ch, "acid", 4) == 0 && csize >= 24) {
      const std::uint32_t props = read_le32(p + body);
      const std::uint16_t root_note = read_le16(p + body + 4);
      // Ignore unflagged/default MIDI note 60 (C4); many exporters write 60 as a generic root.
      if ((props & 0x02u) != 0 && root_note >= 12 && root_note <= 127 && root_note != 60) {
        acid_note = static_cast<int>(root_note);
      }
      std::uint32_t tempo_bits = read_le32(p + body + 20);
      float tempo = 0.0f;
      std::memcpy(&tempo, &tempo_bits, sizeof(float));
      acid_bpm = static_cast<double>(tempo);
    } else if (std::memcmp(ch, "smpl", 4) == 0 && csize >= 20) {
      const std::uint32_t unity = read_le32(p + body + 12);
      if (unity >= 12 && unity <= 127 && unity != 60) smpl_note = static_cast<int>(unity);
    }
    pos = body + csize + (csize & 1u);
  }
  if (!out_meta->has_key_tag) {
    int chosen = (acid_note >= 0) ? acid_note : smpl_note;
    if (chosen >= 0) maybe_set_key_tag(out_meta, midi_note_to_key(chosen));
  }
  if (acid_bpm > 0.0) maybe_set_bpm_tag(out_meta, acid_bpm);
}

void parse_flac_metadata_blocks(const std::uint8_t* p, std::size_t len, AudioMetadata* out_meta) {
  if (!out_meta || !p || len < 8 || std::memcmp(p, "fLaC", 4) != 0) return;
  std::size_t pos = 4;
  while (pos + 4 <= len) {
    const std::uint8_t hdr = p[pos];
    const bool is_last = (hdr & 0x80u) != 0;
    const std::uint8_t btype = hdr & 0x7Fu;
    const std::uint32_t bsize =
        (static_cast<std::uint32_t>(p[pos + 1]) << 16) |
        (static_cast<std::uint32_t>(p[pos + 2]) << 8) |
        static_cast<std::uint32_t>(p[pos + 3]);
    pos += 4;
    if (bsize > len - pos) break;
    if (btype == 4) {
      parse_vorbis_comments(p + pos, bsize, out_meta);
    }
    pos += bsize;
    if (is_last) break;
  }
}
#endif

#if CRATEBRIDGE_HAVE_STB_VORBIS
void parse_ogg_vorbis_comments(const std::uint8_t* p, std::size_t len, AudioMetadata* out_meta) {
  if (!out_meta || !p || len < 16) return;
  const std::size_t scan_lim = std::min<std::size_t>(len, 32768);
  static constexpr std::uint8_t kMagic[7] = {0x03, 'v', 'o', 'r', 'b', 'i', 's'};
  for (std::size_t i = 0; i + 15 <= scan_lim; ++i) {
    if (std::memcmp(p + i, kMagic, 7) == 0) {
      parse_vorbis_comments(p + i + 7, scan_lim - (i + 7), out_meta);
      break;
    }
  }
}
#endif

// IEEE 754 80-bit extended float decoder for AIFF COMM sample rate.
double read_ieee_extended80(const std::uint8_t* bytes) {
  int expon = ((bytes[0] & 0x7F) << 8) | bytes[1];
  std::uint32_t hi = read_be32(bytes + 2);
  std::uint32_t lo = read_be32(bytes + 6);
  if (expon == 0 && hi == 0 && lo == 0) return 0.0;
  if (expon == 0x7FFF) return 0.0;
  expon -= 16383;
  double f = std::ldexp(static_cast<double>(hi), expon - 31) +
             std::ldexp(static_cast<double>(lo), expon - 63);
  return (bytes[0] & 0x80) ? -f : f;
}

void deinterleave_to_stereo(const float* interleaved, std::size_t frames,
                            std::uint16_t ch, StereoFloatBuffer& out) {
  out.left.resize(frames);
  out.right.resize(frames);
  for (std::size_t i = 0; i < frames; ++i) {
    if (ch == 1) {
      out.left[i] = interleaved[i];
      out.right[i] = interleaved[i];
    } else {
      out.left[i] = interleaved[i * ch];
      out.right[i] = interleaved[i * ch + 1];
    }
  }
}

Result<StereoFloatBuffer> decode_aiff(const std::vector<std::uint8_t>& bytes,
                                      AudioMetadata* out_meta) {
  if (out_meta) *out_meta = AudioMetadata{};
  if (bytes.size() < 12) {
    return Result<StereoFloatBuffer>::failure(
        Error::make(ErrorCode::ProtocolError, "Truncated AIFF header"));
  }
  std::uint16_t channels = 0;
  std::uint32_t num_frames = 0;
  std::uint16_t bit_depth = 0;
  std::uint32_t sample_rate = 0;
  bool is_sowt = false;
  std::size_t ssnd_off = 0;
  std::size_t ssnd_size = 0;

  std::size_t pos = 12;
  while (pos + 8 <= bytes.size()) {
    const std::uint8_t* ch = bytes.data() + pos;
    std::uint32_t csize = read_be32(ch + 4);
    std::size_t body = pos + 8;
    if (body + csize > bytes.size()) break;

    if (std::memcmp(ch, "COMM", 4) == 0 && csize >= 18) {
      channels = read_be16(bytes.data() + body);
      num_frames = read_be32(bytes.data() + body + 2);
      bit_depth = read_be16(bytes.data() + body + 6);
      sample_rate = static_cast<std::uint32_t>(std::llround(read_ieee_extended80(bytes.data() + body + 8)));
      if (csize >= 22 && std::memcmp(bytes.data() + body + 18, "sowt", 4) == 0) {
        is_sowt = true;
      }
    } else if (std::memcmp(ch, "SSND", 4) == 0 && csize >= 8) {
      std::uint32_t offset = read_be32(bytes.data() + body);
      ssnd_off = body + 8 + offset;
      ssnd_size = (csize > 8 + offset) ? (csize - 8 - offset) : 0;
    } else if (out_meta && std::memcmp(ch, "INST", 4) == 0 && csize >= 1) {
      int base_note = static_cast<int>(bytes[body]);
      if (base_note >= 12 && base_note <= 127 && base_note != 60) {
        maybe_set_key_tag(out_meta, midi_note_to_key(base_note));
      }
    } else if (out_meta &&
               (std::memcmp(ch, "ID3 ", 4) == 0 || std::memcmp(ch, "id3 ", 4) == 0) &&
               csize >= 10) {
      parse_id3v2_tags(bytes.data() + body, csize, out_meta);
    }
    pos = body + csize + (csize & 1u);
  }

  if (channels == 0 || sample_rate == 0 || (bit_depth != 16 && bit_depth != 24 && bit_depth != 32) ||
      ssnd_off == 0 || ssnd_off + ssnd_size > bytes.size()) {
    return Result<StereoFloatBuffer>::failure(
        Error::make(ErrorCode::Unsupported, "Unsupported or malformed AIFF data"));
  }

  std::size_t bps = bit_depth / 8;
  std::size_t max_frames = ssnd_size / (bps * channels);
  std::size_t frames = std::min<std::size_t>(num_frames, max_frames);

  StereoFloatBuffer out;
  out.sample_rate = sample_rate;
  out.left.resize(frames);
  out.right.resize(frames);

  const std::uint8_t* p = bytes.data() + ssnd_off;
  auto read_sample = [&](std::size_t idx) -> float {
    const std::uint8_t* s = p + idx * bps;
    if (bit_depth == 16) {
      std::int16_t v = is_sowt
                           ? static_cast<std::int16_t>(s[0] | (s[1] << 8))
                           : static_cast<std::int16_t>((s[0] << 8) | s[1]);
      return static_cast<float>(v) / 32768.0f;
    }
    if (bit_depth == 24) {
      std::int32_t v = is_sowt
                           ? static_cast<std::int32_t>(s[0] | (s[1] << 8) | (s[2] << 16))
                           : static_cast<std::int32_t>((s[0] << 16) | (s[1] << 8) | s[2]);
      if (v & 0x00800000) v |= ~0x00FFFFFF;
      return static_cast<float>(v) / 8388608.0f;
    }
    std::int32_t v = is_sowt
                         ? static_cast<std::int32_t>(s[0] | (s[1] << 8) | (s[2] << 16) | (s[3] << 24))
                         : static_cast<std::int32_t>((s[0] << 24) | (s[1] << 16) | (s[2] << 8) | s[3]);
    return static_cast<float>(static_cast<double>(v) / 2147483648.0);
  };

  for (std::size_t i = 0; i < frames; ++i) {
    float l = read_sample(i * channels);
    float r = (channels > 1) ? read_sample(i * channels + 1) : l;
    out.left[i] = l;
    out.right[i] = r;
  }

  if (out_meta) {
    out_meta->format = "AIFF";
    out_meta->sample_rate = sample_rate;
    out_meta->channels = channels;
    out_meta->bit_depth = bit_depth;
    out_meta->frame_count = frames;
    out_meta->duration_sec = static_cast<double>(frames) / static_cast<double>(sample_rate);
  }
  return Result<StereoFloatBuffer>::success(std::move(out));
}

}  // namespace

std::string AudioDecoder::detect_format(const std::vector<std::uint8_t>& bytes) {
  if (bytes.size() >= 12 &&
      std::memcmp(bytes.data(), "RIFF", 4) == 0 &&
      std::memcmp(bytes.data() + 8, "WAVE", 4) == 0) {
    return "WAV";
  }
  if (bytes.size() >= 12 &&
      std::memcmp(bytes.data(), "FORM", 4) == 0 &&
      (std::memcmp(bytes.data() + 8, "AIFF", 4) == 0 ||
       std::memcmp(bytes.data() + 8, "AIFC", 4) == 0)) {
    return "AIFF";
  }
  if (bytes.size() >= 4 && std::memcmp(bytes.data(), "fLaC", 4) == 0) {
    return "FLAC";
  }
  if (bytes.size() >= 4 && std::memcmp(bytes.data(), "OggS", 4) == 0) {
    return "OGG";
  }
  if (bytes.size() >= 3 && std::memcmp(bytes.data(), "ID3", 3) == 0) {
    return "MP3";
  }
  if (bytes.size() >= 2 && bytes[0] == 0xFF && (bytes[1] & 0xE0) == 0xE0) {
    return "MP3";
  }
  return {};
}

Result<StereoFloatBuffer> AudioDecoder::decode(
    const std::vector<std::uint8_t>& bytes, AudioMetadata* out_meta) {
  if (out_meta) *out_meta = AudioMetadata{};
  std::string fmt = detect_format(bytes);
  if (fmt.empty()) {
    return Result<StereoFloatBuffer>::failure(
        Error::make(ErrorCode::Unsupported, "Unrecognized audio format"));
  }
  if (fmt == "AIFF") {
    return decode_aiff(bytes, out_meta);
  }

#if CRATEBRIDGE_HAVE_DR_LIBS
  if (fmt == "WAV") {
    drwav wav{};
    if (!drwav_init_memory(&wav, bytes.data(), bytes.size(), nullptr)) {
      return Result<StereoFloatBuffer>::failure(
          Error::make(ErrorCode::ProtocolError, "Failed to parse WAV"));
    }
    std::vector<float> pcm(wav.totalPCMFrameCount * wav.channels);
    std::uint64_t got = drwav_read_pcm_frames_f32(&wav, wav.totalPCMFrameCount, pcm.data());
    StereoFloatBuffer out;
    out.sample_rate = wav.sampleRate;
    deinterleave_to_stereo(pcm.data(), static_cast<std::size_t>(got),
                           static_cast<std::uint16_t>(wav.channels), out);
    if (out_meta) {
      out_meta->format = "WAV";
      out_meta->sample_rate = wav.sampleRate;
      out_meta->channels = static_cast<std::uint16_t>(wav.channels);
      out_meta->bit_depth = static_cast<std::uint16_t>(wav.bitsPerSample);
      out_meta->frame_count = got;
      out_meta->duration_sec = wav.sampleRate ? static_cast<double>(got) / wav.sampleRate : 0.0;
      parse_wav_metadata_chunks(bytes.data(), bytes.size(), out_meta);
    }
    drwav_uninit(&wav);
    return Result<StereoFloatBuffer>::success(std::move(out));
  }
  if (fmt == "FLAC") {
    unsigned int ch = 0, sr = 0;
    drflac_uint64 frames = 0;
    float* pcm = drflac_open_memory_and_read_pcm_frames_f32(
        bytes.data(), bytes.size(), &ch, &sr, &frames, nullptr);
    if (!pcm) {
      return Result<StereoFloatBuffer>::failure(
          Error::make(ErrorCode::ProtocolError, "Failed to decode FLAC"));
    }
    StereoFloatBuffer out;
    out.sample_rate = sr;
    deinterleave_to_stereo(pcm, static_cast<std::size_t>(frames),
                           static_cast<std::uint16_t>(ch), out);
    drflac_free(pcm, nullptr);
    if (out_meta) {
      out_meta->format = "FLAC";
      out_meta->sample_rate = sr;
      out_meta->channels = static_cast<std::uint16_t>(ch);
      out_meta->frame_count = frames;
      out_meta->duration_sec = sr ? static_cast<double>(frames) / sr : 0.0;
      parse_flac_metadata_blocks(bytes.data(), bytes.size(), out_meta);
    }
    return Result<StereoFloatBuffer>::success(std::move(out));
  }
  if (fmt == "MP3") {
    drmp3_config cfg{};
    drmp3_uint64 frames = 0;
    float* pcm = drmp3_open_memory_and_read_pcm_frames_f32(
        bytes.data(), bytes.size(), &cfg, &frames, nullptr);
    if (!pcm) {
      return Result<StereoFloatBuffer>::failure(
          Error::make(ErrorCode::ProtocolError, "Failed to decode MP3"));
    }
    StereoFloatBuffer out;
    out.sample_rate = cfg.sampleRate;
    deinterleave_to_stereo(pcm, static_cast<std::size_t>(frames),
                           static_cast<std::uint16_t>(cfg.channels), out);
    drmp3_free(pcm, nullptr);
    if (out_meta) {
      out_meta->format = "MP3";
      out_meta->sample_rate = cfg.sampleRate;
      out_meta->channels = static_cast<std::uint16_t>(cfg.channels);
      out_meta->frame_count = frames;
      out_meta->duration_sec = cfg.sampleRate ? static_cast<double>(frames) / cfg.sampleRate : 0.0;
      parse_id3v2_tags(bytes.data(), bytes.size(), out_meta);
    }
    return Result<StereoFloatBuffer>::success(std::move(out));
  }
#endif

#if CRATEBRIDGE_HAVE_STB_VORBIS
  if (fmt == "OGG") {
    int ch = 0, sr = 0;
    short* pcm16 = nullptr;
    int frames = stb_vorbis_decode_memory(
        bytes.data(), static_cast<int>(bytes.size()), &ch, &sr, &pcm16);
    if (frames < 0 || !pcm16 || ch <= 0 || sr <= 0) {
      return Result<StereoFloatBuffer>::failure(
          Error::make(ErrorCode::ProtocolError, "Failed to decode OGG Vorbis"));
    }
    StereoFloatBuffer out;
    out.sample_rate = static_cast<std::uint32_t>(sr);
    out.left.resize(static_cast<std::size_t>(frames));
    out.right.resize(static_cast<std::size_t>(frames));
    for (int i = 0; i < frames; ++i) {
      float l = static_cast<float>(pcm16[i * ch]) / 32768.0f;
      float r = (ch > 1) ? static_cast<float>(pcm16[i * ch + 1]) / 32768.0f : l;
      out.left[static_cast<std::size_t>(i)] = l;
      out.right[static_cast<std::size_t>(i)] = r;
    }
    std::free(pcm16);
    if (out_meta) {
      out_meta->format = "OGG";
      out_meta->sample_rate = static_cast<std::uint32_t>(sr);
      out_meta->channels = static_cast<std::uint16_t>(ch);
      out_meta->frame_count = static_cast<std::uint64_t>(frames);
      out_meta->duration_sec = static_cast<double>(frames) / static_cast<double>(sr);
      parse_ogg_vorbis_comments(bytes.data(), bytes.size(), out_meta);
    }
    return Result<StereoFloatBuffer>::success(std::move(out));
  }
#endif

  return Result<StereoFloatBuffer>::failure(
      Error::make(ErrorCode::Unsupported, "Decoder unavailable for format: " + fmt));
}

}  // namespace cratebridge
