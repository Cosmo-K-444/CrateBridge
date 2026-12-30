#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/error.hpp"
#include "preview/audio_buffer.hpp"

namespace cratebridge {

// Sanitizes a file/stem component and returns "<base>_<stem>.wav", or
// "<base>_<stem>_2.wav", "<base>_<stem>_3.wav", ... on existing-file collisions
// inside local_dir (strictly non-clobbering).
std::string sanitize_stem_filename_part(const std::string& raw);
std::string compute_unique_stem_filename(const std::string& local_dir,
                                         const std::string& base_name,
                                         const std::string& stem_label);
std::string compute_unique_stem_filename_from_set(const std::vector<std::string>& existing_names,
                                                  const std::string& base_name,
                                                  const std::string& stem_label);

// Non-clobbering baked filename helpers: "<name>_baked.wav", "<name>_baked_2.wav", ...
std::string compute_unique_baked_filename(const std::string& local_dir,
                                          const std::string& orig_filename);
std::string compute_unique_baked_filename_from_set(const std::vector<std::string>& existing_names,
                                                   const std::string& orig_filename);

// Encodes mono (1ch) or stereo (2ch) float [-1, 1] PCM into a 24-bit PCM RIFF/WAVE byte buffer.
Error encode_wav_24bit_pcm(const StereoFloatBuffer& buf,
                           std::vector<std::uint8_t>& out_bytes,
                           std::uint16_t out_channels = 2u);

// Atomically writes a 24-bit PCM WAV file (<path>.part -> fflush/fsync -> rename).
Error write_wav_24bit_pcm_atomic(const std::string& final_path,
                                 const StereoFloatBuffer& buf,
                                 std::uint16_t out_channels = 2u);

}  // namespace cratebridge
