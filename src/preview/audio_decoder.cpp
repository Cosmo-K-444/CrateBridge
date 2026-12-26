#include "preview/audio_decoder.hpp"

#include <algorithm>
#include <cmath>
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
    }
    return Result<StereoFloatBuffer>::success(std::move(out));
  }
#endif

  return Result<StereoFloatBuffer>::failure(
      Error::make(ErrorCode::Unsupported, "Decoder unavailable for format: " + fmt));
}

}  // namespace cratebridge
