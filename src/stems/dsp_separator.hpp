#pragma once

#include "core/error.hpp"
#include "preview/audio_buffer.hpp"
#include "stems/stem_types.hpp"

namespace cratebridge {

// Built-in offline Fast DSP 2-stem separator (Mid/Side vocal isolation +
// STFT Harmonic-Percussive Source Separation). Requires zero external model
// files and preserves exact phase-coherent complement (Vocals + Inst == input).
Result<SeparationOutput> separate_fast_dsp(const StereoFloatBuffer& input,
                                           StemProgressCallback progress = nullptr);

}  // namespace cratebridge
