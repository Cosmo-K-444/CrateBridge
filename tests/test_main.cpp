#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#include "afp/afp_source.hpp"
#include "afp/ipc_protocol.hpp"
#include "core/app_state.hpp"
#include "core/app_updater.hpp"
#include "core/fake_source.hpp"
#include "core/logger.hpp"
#include "core/path_safety.hpp"
#include "core/settings_bundle.hpp"
#include "core/source_registry.hpp"
#include "core/tag_store.hpp"
#include "kit-builder/kit_builder.hpp"
#include "local/local_source.hpp"
#include "mpc-files/dependency_resolver.hpp"
#include "mpc-files/mpc_inspector.hpp"
#include "platform/audio_shm_proto.h"
#include "platform/control_map.hpp"
#include "platform/dispswap_midi.h"
#include "platform/dispswap_proto.h"
#include "platform/drm_evdev.hpp"
#include "platform/overlay_backend.hpp"
#include "platform/rawmidi_input.hpp"
#include "platform/screenshot.hpp"
#include "platform/vault.hpp"
#include "platform/web_companion.hpp"
#include "preview/alsa_output.hpp"
#include "preview/audio_decoder.hpp"
#include "preview/bpm_key_analyzer.hpp"
#include "preview/preview_cache.hpp"
#include "preview/preview_player.hpp"
#include "preview/resampler.hpp"
#include "preview/shm_audio_output.hpp"
#include "preview/warp_engine.hpp"
#include "preview/waveform.hpp"
#include "preview/xpj_target_reader.hpp"
#include "stems/dsp_separator.hpp"
#include "stems/model_manager.hpp"
#include "stems/onnx_separator.hpp"
#include "stems/stem_pipeline.hpp"
#include "stems/stem_types.hpp"
#include "stems/wav_writer.hpp"
#include "transfer/transfer_queue.hpp"
#include "ui/app_ui.hpp"
#include "vfs/staging_cache.hpp"
#include "vfs/vfs_protocol.hpp"

#if CRATEBRIDGE_HAVE_LIBSMB2
#include "smb/smb_source.hpp"
#endif

namespace fs = std::filesystem;
using namespace cratebridge;

namespace {

int g_failures = 0;
int g_checks = 0;

void check(bool cond, const char* expr, int line) {
  ++g_checks;
  if (!cond) {
    std::cerr << "FAIL [line " << line << "]: " << expr << "\n";
    ++g_failures;
  }
}

#define CHECK(expr) check((expr), #expr, __LINE__)

std::vector<std::uint8_t> read_file_bytes(const fs::path& p) {
  std::ifstream ifs(p, std::ios::binary);
  return std::vector<std::uint8_t>((std::istreambuf_iterator<char>(ifs)),
                                   std::istreambuf_iterator<char>());
}

std::string read_file_text(const fs::path& p) {
  auto b = read_file_bytes(p);
  return std::string(b.begin(), b.end());
}

void test_path_safety_and_redaction() {
  CHECK(normalize_relative_path("a/b/../c").value == "a/c");
  CHECK(!normalize_relative_path("../../etc/passwd").ok());
  CHECK(join_safe_path("kits", "../sibling.wav").value == "sibling.wav");
  CHECK(!join_safe_path("kits", "../../escape.wav").ok());
  CHECK(!join_safe_path("kits", "/abs/path.wav").ok());
  CHECK(!join_safe_path("kits", "C:\\Windows\\a.wav").ok());
  CHECK(!validate_single_filename("bad/name.wav").ok());
  CHECK(!validate_single_filename("..").ok());
  CHECK(validate_single_filename("kick.wav").ok());

  auto& log = Logger::instance();
  log.clear_secrets();
  log.register_secret("UltraSecretPass99!");
  std::string r = log.redact("conn failed user=bob password=foo secret=UltraSecretPass99! token=xyz123");
  CHECK(r.find("UltraSecretPass99!") == std::string::npos);
  CHECK(r.find("foo") == std::string::npos);
  CHECK(r.find("xyz123") == std::string::npos);
  CHECK(r.find("[REDACTED]") != std::string::npos);
}

void test_fake_source_and_network_save() {
  FakeSource fake("TestNAS");
  CHECK(!fake.connect({}, {}).ok() == false);
  fake.add_file("drums/kick.wav", {'R', 'I', 'F', 'F', 1, 2, 3, 4});
  fake.add_file("drums/.hidden.wav", {9, 9}, true);

  Node root;
  auto lst = fake.list(root, {false, 0, 50});
  CHECK(lst.ok() && lst.value.entries.size() == 1);

  Node drums{"drums", "drums", "", NodeKind::Directory};
  auto dlist = fake.list(drums, {false, 0, 50});
  CHECK(dlist.ok() && dlist.value.entries.size() == 1);
  auto dlist_h = fake.list(drums, {true, 0, 50});
  CHECK(dlist_h.ok() && dlist_h.value.entries.size() == 2);

  Node kick{"drums/kick.wav", "kick.wav", "drums", NodeKind::File, 8};
  auto rng = fake.read_range(kick, 2, 4);
  CHECK(rng.ok() && rng.value.size() == 4 && rng.value[0] == 'F');

  // Network Save allows overwrite; refuses when overwrite=false if file exists.
  std::vector<std::uint8_t> v1 = {1, 2, 3};
  std::vector<std::uint8_t> v2 = {4, 5, 6, 7};
  CHECK(TransferQueue::network_save(fake, drums, "proj.xpj", v1, false).ok());
  CHECK(!TransferQueue::network_save(fake, drums, "proj.xpj", v2, false).ok());
  CHECK(TransferQueue::network_save(fake, drums, "proj.xpj", v2, true).ok());
  auto st = fake.stat({"drums/proj.xpj", "proj.xpj", "drums", NodeKind::File});
  CHECK(st.ok() && st.value.node.size == 4);

  // SMB1 refusal policy.
  fake.set_smb1_refused(true);
  CHECK(fake.connect({}, {}).code == ErrorCode::Smb1Refused);
#if CRATEBRIDGE_HAVE_LIBSMB2
  CHECK(SmbSource::is_smb1_error_message("Server only supports SMB1 NT LM 0.12"));
  std::string msg111 = SmbSource::format_errno_message(-111, "Unknown error -111");
  CHECK(msg111.find("Unknown error -111") == std::string::npos);
  CHECK(msg111.find("111") != std::string::npos);
#endif
}

void test_source_registry_core_only() {
  auto reg = SourceRegistry::create_default();
  CHECK(reg.has(SourceKind::Local));
  CHECK(reg.has(SourceKind::Smb));
  CHECK(!reg.has(SourceKind::Afp));  // AFP dormant for now (docs/ and src/afp/ kept)
  CHECK(reg.list().size() == 2);
}

void test_local_source_and_transfer_clash() {
  fs::path tmp = fs::temp_directory_path() / "cratebridge_local_test";
  fs::remove_all(tmp);
  fs::create_directories(tmp / "src");
  fs::create_directories(tmp / "dst");
  {
    std::ofstream o(tmp / "src" / "sample.wav", std::ios::binary);
    o << "HELLO_AUDIO_1234";
  }
  LocalSource local((tmp / "src").string(), "TestLocal");
  CHECK(local.connect({}, {}).ok());
  auto lst = local.list({}, {});
  CHECK(lst.ok() && lst.value.entries.size() == 1);
  // Save-in-place rejected on LocalSource.
  CHECK(local.upload_save({}, "x.wav", {1}, true).code == ErrorCode::Unsupported);

  // Copy/Import clash policy: skip, rename-incoming, or explicit confirmed overwrite.
  Node s = lst.value.entries[0];
  TransferQueue q;
  q.enqueue_copy(s, (tmp / "dst").string());
  q.run_all_copies(local, ClashPolicy::Skip);
  CHECK(q.items()[0].state == TransferState::Completed);

  q.enqueue_copy(s, (tmp / "dst").string());
  q.run_all_copies(local, ClashPolicy::Skip);
  CHECK(q.items()[1].state == TransferState::Skipped);

  q.enqueue_copy(s, (tmp / "dst").string());
  q.run_all_copies(local, ClashPolicy::RenameIncoming);
  CHECK(q.items()[2].state == TransferState::Completed);
  CHECK(fs::exists(tmp / "dst" / "sample (1).wav"));

  // Confirmed Overwrite helpers (local->local and remote->local) + ProgressCallback & cancel.
  CHECK(!TransferQueue::copy_to_local(local, s, (tmp / "dst").string(), s.name, false).ok());
  int cb_calls = 0;
  std::uint64_t last_done = 0;
  std::uint64_t last_total = 0;
  auto track_cb = [&](const ProgressInfo& info) {
    ++cb_calls;
    last_done = info.bytes_done;
    last_total = info.bytes_total;
    return true;
  };
  CHECK(TransferQueue::copy_to_local(local, s, (tmp / "dst").string(), s.name, true, track_cb).ok());
  CHECK(cb_calls > 0 && last_done == last_total && last_total == 16);
  CHECK(!fs::exists(tmp / "dst" / (s.name + ".part")));

  CHECK(!TransferQueue::copy_local_to_local((tmp / "src" / "sample.wav").string(),
                                            (tmp / "dst").string(), s.name, false).ok());
  cb_calls = 0;
  CHECK(TransferQueue::copy_local_to_local((tmp / "src" / "sample.wav").string(),
                                           (tmp / "dst").string(), s.name, true, track_cb).ok());
  CHECK(cb_calls > 0 && last_done == last_total && last_total == 16);
  CHECK(!fs::exists(tmp / "dst" / (s.name + ".part")));

  auto cancel_cb = [](const ProgressInfo&) { return false; };
  CHECK(TransferQueue::copy_local_to_local((tmp / "src" / "sample.wav").string(),
                                           (tmp / "dst").string(), "cancelled.wav",
                                           true, cancel_cb).code == ErrorCode::Cancelled);
  CHECK(!fs::exists(tmp / "dst" / "cancelled.wav"));
  CHECK(!fs::exists(tmp / "dst" / "cancelled.wav.part"));

  fs::remove_all(tmp);
}

void test_afp_ipc_framing() {
  afp_ipc::Frame req{R"({"op":"read_range","path":"a.wav"})", {10, 20, 30, 40}};
  auto wire = afp_ipc::encode_frame(req);
  auto dec = afp_ipc::decode_frame(wire);
  CHECK(dec.ok());
  CHECK(dec.value.json_control == req.json_control);
  CHECK(dec.value.binary_data == req.binary_data);

  // Truncated frame must fail cleanly.
  CHECK(!afp_ipc::decode_frame({0, 1, 2}).ok());

  // On Windows host, Unix socket send_and_receive returns HelperUnavailable honestly.
#ifndef __unix__
  AfpSource afp;
  CHECK(afp.connect({}, {}).code == ErrorCode::HelperUnavailable);
#endif
}

void test_audio_decode_resample_waveform_cache() {
  fs::path fix(CRATEBRIDGE_FIXTURES_DIR);
  auto wav_bytes = read_file_bytes(fix / "test_kick_120bpm_C.wav");
  CHECK(AudioDecoder::detect_format(wav_bytes) == "WAV");
  AudioMetadata wm{};
  auto wav = AudioDecoder::decode(wav_bytes, &wm);
  CHECK(wav.ok());
  CHECK(wm.format == "WAV" && wm.sample_rate == 44100 && wm.channels == 2);
  CHECK(wav.value.frames() == 44100);

  auto aiff_bytes = read_file_bytes(fix / "test_snare_A.aiff");
  CHECK(AudioDecoder::detect_format(aiff_bytes) == "AIFF");
  AudioMetadata am{};
  auto aiff = AudioDecoder::decode(aiff_bytes, &am);
  CHECK(aiff.ok());
  CHECK(am.format == "AIFF" && am.sample_rate == 44100 && am.channels == 1);

  auto resamp = resample_stereo(wav.value, 48000);
  CHECK(resamp.sample_rate == 48000 && resamp.frames() == 48000);

  auto peaks = compute_waveform_peaks(wav.value, 64);
  CHECK(peaks.size() == 64);

  PreviewCache cache(16);
  cache.put("a", {1, 2, 3, 4, 5, 6, 7, 8, 9, 10});
  cache.put("b", {1, 2, 3, 4, 5, 6, 7, 8, 9, 10});  // evicts "a"
  CHECK(!cache.contains("a"));
  CHECK(cache.contains("b"));
}

void test_warp_and_setting_sources() {
  fs::path fix(CRATEBRIDGE_FIXTURES_DIR);
  auto wav_bytes = read_file_bytes(fix / "test_kick_120bpm_C.wav");
  AudioMetadata meta{};
  auto wav = AudioDecoder::decode(wav_bytes, &meta);
  CHECK(wav.ok());

  // Target from .xpj + fallback remembering last values.
  WarpSettings fallback;
  fallback.target_bpm = 98.0;
  fallback.target_key = "F#";
  auto xpj_target = read_target_from_xpj_text(read_file_text(fix / "sample_project.xpj"), fallback);
  CHECK(xpj_target.from_xpj && xpj_target.bpm == 132.0 && xpj_target.key == "D");
  auto missing_target = read_target_from_xpj_text("", fallback);
  CHECK(!missing_target.from_xpj && missing_target.bpm == 98.0 && missing_target.key == "F#");

  // Priority: manual > metadata > filename > detection.
  auto from_fn = BpmKeyAnalyzer::analyze("test_kick_120bpm_C.wav", meta, wav.value);
  CHECK(from_fn.bpm == 120.0 && from_fn.bpm_source == ValueSource::Filename);
  CHECK(from_fn.key == "C" && from_fn.key_source == ValueSource::Filename);

  auto manual = BpmKeyAnalyzer::analyze("test_kick_120bpm_C.wav", meta, wav.value, 140.0, "G");
  CHECK(manual.bpm == 140.0 && manual.bpm_source == ValueSource::ManualOverride);
  CHECK(manual.key == "G" && manual.key_source == ValueSource::ManualOverride);

  // Low-confidence sample stays unwarped until set manually.
  SampleMusicalInfo low;
  low.bpm = 115.0;
  low.bpm_confidence = 0.2f;
  low.bpm_source = ValueSource::Detection;
  WarpRequest low_req;
  low_req.bpm_warp_enabled = true;
  low_req.sample_info = low;
  low_req.target_bpm = 132.0;
  auto low_res = WarpEngine::process(wav.value, low_req);
  CHECK(low_res.ok() && !low_res.value.readout.warp_applied && low_res.value.readout.skipped_low_confidence);

  // Wired manual pitch override is tied to Warp: bypassed when Warp is OFF, active when ON.
  LiveWarpParams lp_off = compute_live_warp_params(low, false, false, 132.0, "C", 5.0);
  CHECK(!lp_off.do_bpm && !lp_off.do_pitch && std::fabs(lp_off.semitone_shift) < 0.001);
  LiveWarpParams lp_pitch = compute_live_warp_params(low, true, false, 132.0, "C", 5.0);
  CHECK(lp_pitch.skipped_low_confidence_bpm);
  CHECK(!lp_pitch.do_bpm && lp_pitch.do_pitch);
  CHECK(std::fabs(lp_pitch.time_ratio - 1.0) < 0.001);
  CHECK(std::fabs(lp_pitch.semitone_shift - 5.0) < 0.001);

  // Peak cache key includes source, id, size, and mtime.
  Node pk_node{"drums/kick.wav", "kick.wav", "drums", NodeKind::File, 44100, 123456};
  std::string pk1 = AppUi::make_peak_cache_key("smb:1", pk_node);
  CHECK(pk1 == "smb:1|drums/kick.wav|44100|123456");

  // Signalsmith Stretch is the sole active Warp engine (Rubber Band R3 removed).
  CHECK(to_string(warp_engine_from_string("rubberband_r3")) == "signalsmith");

  // Key detection Layer 1: embedded metadata (WAV smpl MIDI unity note + ID3v2 TKEY).
  {
    auto append_wav_chunk = [](std::vector<std::uint8_t>& bytes, const char id[4],
                               const std::vector<std::uint8_t>& body) {
      bytes.insert(bytes.end(), id, id + 4);
      std::uint32_t sz = static_cast<std::uint32_t>(body.size());
      bytes.push_back(static_cast<std::uint8_t>(sz & 0xFF));
      bytes.push_back(static_cast<std::uint8_t>((sz >> 8) & 0xFF));
      bytes.push_back(static_cast<std::uint8_t>((sz >> 16) & 0xFF));
      bytes.push_back(static_cast<std::uint8_t>((sz >> 24) & 0xFF));
      bytes.insert(bytes.end(), body.begin(), body.end());
      if (body.size() & 1u) bytes.push_back(0);
      std::uint32_t riff_sz = static_cast<std::uint32_t>(bytes.size() - 8);
      bytes[4] = static_cast<std::uint8_t>(riff_sz & 0xFF);
      bytes[5] = static_cast<std::uint8_t>((riff_sz >> 8) & 0xFF);
      bytes[6] = static_cast<std::uint8_t>((riff_sz >> 16) & 0xFF);
      bytes[7] = static_cast<std::uint8_t>((riff_sz >> 24) & 0xFF);
    };

    std::vector<std::uint8_t> smpl_wav = wav_bytes;
    std::vector<std::uint8_t> smpl_body(36, 0);
    smpl_body[12] = 69;  // MIDI 69 = A4
    append_wav_chunk(smpl_wav, "smpl", smpl_body);
    AudioMetadata smeta{};
    CHECK(AudioDecoder::decode(smpl_wav, &smeta).ok());
    // Numeric MIDI root note in smpl chunk must be ignored unless a text key tag exists.
    CHECK(!smeta.has_key_tag);

    std::vector<std::uint8_t> id3_wav = wav_bytes;
    // ID3v2.3 header (10) + TKEY frame (10 + 1 enc + 3 "F#m") = 24 bytes total, tag size = 14
    std::vector<std::uint8_t> id3_body = {
        'I', 'D', '3', 3, 0, 0, 0, 0, 0, 14,
        'T', 'K', 'E', 'Y', 0, 0, 0, 4, 0, 0, 3, 'F', '#', 'm',
    };
    append_wav_chunk(id3_wav, "id3 ", id3_body);
    AudioMetadata tmeta{};
    CHECK(AudioDecoder::decode(id3_wav, &tmeta).ok());
    CHECK(tmeta.has_key_tag && tmeta.key_tag == "F#m");
    auto id3_info = BpmKeyAnalyzer::analyze("Untagged.wav", tmeta, wav.value);
    CHECK(id3_info.key == "F#m" && id3_info.key_source == ValueSource::Metadata);

    // Consecutive AudioDecoder::decode() calls must reset out_meta (no stale key/bpm leak).
    AudioMetadata reused_meta = tmeta;
    reused_meta.has_bpm_tag = true;
    reused_meta.bpm_tag = 128.0;
    CHECK(AudioDecoder::decode(wav_bytes, &reused_meta).ok());
    CHECK(!reused_meta.has_key_tag && reused_meta.key_tag.empty());
    CHECK(!reused_meta.has_bpm_tag && reused_meta.bpm_tag == 0.0);

    // Default/unflagged MIDI 60 (C4) in WAV smpl or unflagged acid chunk must not override filename key.
    std::vector<std::uint8_t> def_smpl_wav = wav_bytes;
    std::vector<std::uint8_t> def_smpl_body(36, 0);
    def_smpl_body[12] = 60;  // Default C4 unity note
    append_wav_chunk(def_smpl_wav, "smpl", def_smpl_body);
    AudioMetadata def_meta{};
    CHECK(AudioDecoder::decode(def_smpl_wav, &def_meta).ok());
    CHECK(!def_meta.has_key_tag);
    CHECK(BpmKeyAnalyzer::analyze("Synth_F#m_120.wav", def_meta, wav.value).key == "F#m");

    std::vector<std::uint8_t> unflagged_acid = wav_bytes;
    std::vector<std::uint8_t> acid_body(24, 0);
    acid_body[4] = 60;  // root_note=60 with properties=0 (root-note flag bit 0x02 unset)
    append_wav_chunk(unflagged_acid, "acid", acid_body);
    AudioMetadata acid_meta{};
    CHECK(AudioDecoder::decode(unflagged_acid, &acid_meta).ok());
    CHECK(!acid_meta.has_key_tag);
  }

  // Key detection Layer 2: filename parser (start-of-name, Amin/Cmaj, explicit key beats prefix letter, no Amp match).
  {
    AudioMetadata empty_meta{};
    CHECK(BpmKeyAnalyzer::analyze("Am_Synth_Loop.wav", empty_meta, wav.value).key == "Am");
    CHECK(BpmKeyAnalyzer::analyze("Amin_Pad.wav", empty_meta, wav.value).key == "Am");
    CHECK(BpmKeyAnalyzer::analyze("Synth_Cmaj_120.wav", empty_meta, wav.value).key == "C");
    CHECK(BpmKeyAnalyzer::analyze("F#min-Bass.wav", empty_meta, wav.value).key == "F#m");
    CHECK(BpmKeyAnalyzer::analyze("E-Piano_F#m_120.wav", empty_meta, wav.value).key == "F#m");
    CHECK(BpmKeyAnalyzer::analyze("Pad_Fm7_124.wav", empty_meta, wav.value).key == "Fm");
    CHECK(BpmKeyAnalyzer::analyze("C# minor_Pad.wav", empty_meta, wav.value).key == "C#m");
    CHECK(BpmKeyAnalyzer::analyze("Amp_Loop.wav", empty_meta, StereoFloatBuffer{}).key.empty());
    CHECK(BpmKeyAnalyzer::analyze("Amp_Loop.wav", empty_meta, wav.value).key_source !=
          ValueSource::Filename);
  }

  // Key detection Layer 3: chromagram fallback transposes tonal/polyphonic audio to C and skips noise.
  {
    StereoFloatBuffer e_maj;
    e_maj.sample_rate = 44100;
    const std::size_t n = 44100;  // 1.0 s E major triad (E4 + G#4 + B4)
    e_maj.left.resize(n);
    e_maj.right.resize(n);
    for (std::size_t i = 0; i < n; ++i) {
      double t = static_cast<double>(i) / 44100.0;
      float s = static_cast<float>(
          0.35 * std::sin(2.0 * 3.141592653589793 * 329.63 * t) +
          0.25 * std::sin(2.0 * 3.141592653589793 * 415.30 * t) +
          0.25 * std::sin(2.0 * 3.141592653589793 * 493.88 * t));
      e_maj.left[i] = s;
      e_maj.right[i] = s;
    }
    auto det = BpmKeyAnalyzer::analyze("Untagged_Synth.wav", AudioMetadata{}, e_maj);
    CHECK(det.key == "E" && det.key_source == ValueSource::Detection && det.key_confidence >= 0.50f);
    LiveWarpParams kp = compute_live_warp_params(det, true, true, 120.0, "C", 0.0);
    CHECK(kp.do_pitch && std::fabs(kp.semitone_shift - (-4.0)) < 0.001);

    // Rich polyphonic G major seventh + octave harmonics loop must pass >= 0.50 confidence.
    StereoFloatBuffer poly_g;
    poly_g.sample_rate = 44100;
    poly_g.left.resize(n * 2);
    poly_g.right.resize(n * 2);
    for (std::size_t i = 0; i < poly_g.left.size(); ++i) {
      double t = static_cast<double>(i) / 44100.0;
      float s = static_cast<float>(
          0.30 * std::sin(2.0 * 3.141592653589793 * 196.00 * t) +   // G3
          0.22 * std::sin(2.0 * 3.141592653589793 * 246.94 * t) +   // B3
          0.22 * std::sin(2.0 * 3.141592653589793 * 293.66 * t) +   // D4
          0.14 * std::sin(2.0 * 3.141592653589793 * 369.99 * t) +   // F#4
          0.10 * std::sin(2.0 * 3.141592653589793 * 392.00 * t));   // G4
      poly_g.left[i] = s;
      poly_g.right[i] = s;
    }
    auto pdet = BpmKeyAnalyzer::analyze("Untagged_PolyChord.wav", AudioMetadata{}, poly_g);
    CHECK(pdet.key == "G" && pdet.key_source == ValueSource::Detection && pdet.key_confidence >= 0.50f);
    LiveWarpParams gkp = compute_live_warp_params(pdet, true, true, 120.0, "C", 0.0);
    CHECK(gkp.do_pitch && std::fabs(gkp.semitone_shift - 5.0) < 0.001);

    StereoFloatBuffer noise;
    noise.sample_rate = 44100;
    noise.left.resize(44100);
    noise.right.resize(44100);
    std::uint32_t rng = 0x12345678u;
    for (std::size_t i = 0; i < noise.left.size(); ++i) {
      rng = rng * 1664525u + 1013904223u;
      float v = (static_cast<float>((rng >> 16) & 0xFFFFu) / 32768.0f) - 1.0f;
      noise.left[i] = v * 0.4f;
      noise.right[i] = v * 0.4f;
    }
    auto noise_det = BpmKeyAnalyzer::analyze("Perc_Hit.wav", AudioMetadata{}, noise);
    CHECK(noise_det.key.empty());
  }
#if CRATEBRIDGE_HAVE_SIGNALSMITH
  WarpRequest mp_req;
  mp_req.bpm_warp_enabled = true;
  mp_req.pitch_warp_enabled = false;
  mp_req.engine = WarpEngineKind::Signalsmith;
  mp_req.sample_info = low;
  mp_req.manual_pitch_semitones = 3.0;
  auto mp_res = WarpEngine::process(wav.value, mp_req);
  CHECK(mp_res.ok() && mp_res.value.readout.warp_applied);
  CHECK(std::fabs(mp_res.value.readout.semitone_shift - 3.0) < 0.001);

  WarpRequest sm_req;
  sm_req.bpm_warp_enabled = true;
  sm_req.pitch_warp_enabled = true;
  sm_req.engine = WarpEngineKind::Signalsmith;
  sm_req.sample_info = from_fn;
  sm_req.target_bpm = 132.0;
  sm_req.target_key = "D";
  auto sm_res = WarpEngine::process(wav.value, sm_req);
  CHECK(sm_res.ok());
  CHECK(sm_res.value.readout.warp_applied);
  CHECK(sm_res.value.readout.single_pass);
  CHECK(sm_res.value.readout.engine_used == "signalsmith");
#endif
}

void test_mpc_inspector_and_deps() {
  fs::path fix(CRATEBRIDGE_FIXTURES_DIR);
  FakeSource src;
  src.connect({}, {});
  src.add_file("kits/sample_kit.xpm", read_file_bytes(fix / "sample_kit.xpm"));
  src.add_file("kits/test_kick_120bpm_C.wav", read_file_bytes(fix / "test_kick_120bpm_C.wav"));

  Node xpm{"kits/sample_kit.xpm", "sample_kit.xpm", "kits", NodeKind::File};
  auto insp = MpcInspector::inspect(src, xpm);
  CHECK(insp.ok());
  CHECK(insp.value.kind == MpcFileKind::Program);
  CHECK(insp.value.title == "FixtureKit");
  CHECK(insp.value.referenced_samples.size() == 2);

  auto report = DependencyResolver::resolve(src, xpm, insp.value);
  CHECK(report.found_count == 1);
  CHECK(report.missing_count == 1);

  // Plain nested JSON .xpj + DependencyResolver _[ProjectData] lookup.
  const std::string nested_xpj =
      R"({"project":{"name":"NeonBeat","masterTempo":96.5,"key":"Fm","tracks":[{"samples":[{"path":"kick_96.wav"},{"sampleFile":"snare_96.wav"}]}]}})";
  std::vector<std::uint8_t> plain_bytes(nested_xpj.begin(), nested_xpj.end());
  src.add_file("songs/NeonBeat.xpj", plain_bytes);
  src.add_file("songs/NeonBeat_[ProjectData]/kick_96.wav",
               read_file_bytes(fix / "test_kick_120bpm_C.wav"));
  Node xpj_node{"songs/NeonBeat.xpj", "NeonBeat.xpj", "songs", NodeKind::File};
  auto xpj_insp = MpcInspector::inspect(src, xpj_node);
  CHECK(xpj_insp.ok());
  CHECK(xpj_insp.value.kind == MpcFileKind::Project);
  CHECK(xpj_insp.value.title == "NeonBeat");
  CHECK(std::fabs(xpj_insp.value.bpm - 96.5) < 0.01);
  CHECK(xpj_insp.value.key == "Fm");
  CHECK(xpj_insp.value.referenced_samples.size() == 2);
  auto xpj_dep = DependencyResolver::resolve(src, xpj_node, xpj_insp.value);
  CHECK(xpj_dep.found_count == 1);
  CHECK(xpj_dep.missing_count == 1);
  WarpSettings ws_fb;
  ws_fb.target_bpm = 120.0;
  ws_fb.target_key = "C";
  auto xpj_tgt = read_target_from_xpj_text(nested_xpj, ws_fb);
  CHECK(xpj_tgt.from_xpj && std::fabs(xpj_tgt.bpm - 96.5) < 0.01 && xpj_tgt.key == "Fm");

  // Gzipped .xpj and ACVS-wrapped gzipped .xpj parsing.
  const std::vector<std::uint8_t> gz_xpj = {
      0x1F, 0x8B, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xFF, 0x3D, 0xCD, 0x3D, 0x0B,
      0xC2, 0x30, 0x14, 0x85, 0xE1, 0xBF, 0x72, 0x39, 0x73, 0xE8, 0x66, 0xA1, 0x19, 0x3B,
      0x74, 0x74, 0x72, 0x93, 0x22, 0x97, 0x70, 0xA1, 0x35, 0xCD, 0x07, 0x49, 0x50, 0x24,
      0xE4, 0xBF, 0x4B, 0x44, 0x1D, 0x0F, 0xEF, 0x03, 0xA7, 0x22, 0xA6, 0x70, 0x17, 0x53,
      0xA0, 0xA9, 0xC2, 0xB3, 0x13, 0x68, 0xC2, 0x59, 0x82, 0x9F, 0x85, 0x0B, 0x14, 0xC1,
      0x71, 0x2E, 0x92, 0x2E, 0xE2, 0x62, 0x80, 0xA6, 0x69, 0x1C, 0x4E, 0x8A, 0x60, 0xE5,
      0xD5, 0xDD, 0xE2, 0xBA, 0x28, 0x89, 0x8D, 0xCD, 0xD0, 0x74, 0xAD, 0xC8, 0xEC, 0xE2,
      0x21, 0xDF, 0x11, 0xB9, 0x6C, 0x9D, 0xD9, 0xDD, 0xD8, 0xDB, 0x34, 0x0E, 0x4F, 0x7E,
      0xA0, 0x29, 0xFA, 0xA9, 0x65, 0x3F, 0x3E, 0x6F, 0xD9, 0x73, 0x92, 0x7F, 0x5F, 0xDB,
      0xDA, 0xDA, 0x1B, 0xCA, 0x2A, 0xF1, 0x06, 0x97, 0x00, 0x00, 0x00
  };
  auto gz_info = MpcInspector::parse_bytes("NeonBeat.xpj", gz_xpj);
  CHECK(gz_info.kind == MpcFileKind::Project);
  CHECK(gz_info.title == "NeonBeat");
  CHECK(std::fabs(gz_info.bpm - 96.5) < 0.01);
  CHECK(gz_info.key == "Fm");
  CHECK(gz_info.referenced_samples.size() == 2);

  std::vector<std::uint8_t> acvs_gz = {'A', 'C', 'V', 'S', 0x01, 0x00, 0x00, 0x00};
  acvs_gz.insert(acvs_gz.end(), gz_xpj.begin(), gz_xpj.end());
  auto acvs_info = MpcInspector::parse_bytes("NeonBeat.xpj", acvs_gz);
  CHECK(acvs_info.title == "NeonBeat");
  CHECK(std::fabs(acvs_info.bpm - 96.5) < 0.01);
  CHECK(acvs_info.key == "Fm");
  std::string acvs_str(acvs_gz.begin(), acvs_gz.end());
  auto acvs_tgt = read_target_from_xpj_text(acvs_str, ws_fb);
  CHECK(acvs_tgt.from_xpj && std::fabs(acvs_tgt.bpm - 96.5) < 0.01 && acvs_tgt.key == "Fm");
}

void test_vault_controls_ui_web_and_kit_builder() {
  fs::path tmp = fs::temp_directory_path() / "cratebridge_vault_kit_test";
  fs::remove_all(tmp);
  fs::create_directories(tmp);

#if CRATEBRIDGE_HAVE_LIBSODIUM
  CredentialVault vault((tmp / "v.bin").string(), (tmp / "auto.tok").string());
  CHECK(vault.create_or_unlock("MyPin42!").ok());
  CHECK(vault.set_secret("smb:nas1", "SuperSecret123").ok());
  CHECK(vault.set_dont_ask_again(true, "MyPin42!").ok());
  vault.lock();
  CHECK(!vault.get_secret("smb:nas1").ok());
  CHECK(vault.try_auto_unlock().ok());
  CHECK(vault.get_secret("smb:nas1").value == "SuperSecret123");
  CHECK(vault.set_dont_ask_again(false, "").ok());
  CHECK(!vault.is_dont_ask_again_enabled());
  vault.lock();
  CHECK(!vault.create_or_unlock("WrongPin").ok());
#endif

  // Baseline control map (shared One G2 / Live III).
  CHECK(ControlMap::map(HardwareControlId::DataEncoderTurn, 1, false).action == ControlAction::ScrollList);
  CHECK(ControlMap::map(HardwareControlId::DataEncoderPush, 0, false).action == ControlAction::OpenOrSelect);
  CHECK(ControlMap::map(HardwareControlId::Plus, 0, false).action == ControlAction::StepFolder);
  CHECK(ControlMap::map(HardwareControlId::PlayStop, 0, false).action == ControlAction::PlayStopAudition);
  CHECK(ControlMap::map(HardwareControlId::PlayStop, 0, true).action == ControlAction::ToggleWarp);
  CHECK(ControlMap::map(HardwareControlId::Pad, 5, false).action == ControlAction::TriggerPad);
  CHECK(ControlMap::map(HardwareControlId::QLink1, 1, false).action == ControlAction::AdjustSeekOffset);
  CHECK(ControlMap::map(HardwareControlId::QLink2, 1, false).action == ControlAction::AdjustTargetBpm);
  CHECK(ControlMap::map(HardwareControlId::QLink3, 1, false).action == ControlAction::AdjustPitchSemi);
  CHECK(ControlMap::map(HardwareControlId::QLink4, 1, false).action == ControlAction::AdjustPreviewVol);
  CHECK(ControlMap::map(HardwareControlId::QLinkTouch, (2 << 1) | 1, false).action == ControlAction::QLinkTouch);
  CHECK(ControlMap::map(HardwareControlId::QLinkTouch, (2 << 1) | 1, false).value == 5);
  CHECK(ControlMap::mpc_one_g2_profile().ram_gb == 4);
  CHECK(ControlMap::mpc_live_iii_profile().ram_gb == 8);

  // LVGL UI, tick/lv_tick_inc, Q-Link overlay, Exit button & manual Signalsmith switch.
  AppState state;
  AppUi ui(state);
  CHECK(ui.initialize(1280, 800));
  ui.tick(16);
  CHECK(!ui.qlink_overlay_visible());
  // Capacitive touch Notes 84-87: multi-touch holds overlay open, 2s grace after last release.
  ui.handle_control_event(MappedEvent{ControlAction::QLinkTouch, (0 << 1) | 1, false});
  ui.handle_control_event(MappedEvent{ControlAction::QLinkTouch, (1 << 1) | 1, false});
  CHECK(ui.qlink_overlay_visible());
  ui.handle_control_event(MappedEvent{ControlAction::QLinkTouch, (0 << 1) | 0, false});
  ui.tick(2500);
  CHECK(ui.qlink_overlay_visible());  // knob 1 still held
  ui.handle_control_event(MappedEvent{ControlAction::QLinkTouch, (1 << 1) | 0, false});
  ui.tick(1500);
  CHECK(ui.qlink_overlay_visible());  // inside 2s hold window
  ui.tick(600);
  CHECK(!ui.qlink_overlay_visible());  // hidden after 2s
  // Endless relative seek/vol deltas update state immediately (LVGL flushes on tick).
  float seek_before = ui.seek_ratio();
  ui.handle_control_event(MappedEvent{ControlAction::AdjustSeekOffset, 10, false});
  CHECK(std::fabs((ui.seek_ratio() - seek_before) - (10.0f / 127.0f)) < 0.002f);
  // Rapid sub-50ms Q-Link bursts coalesce/throttle UI flushes while converging on final state.
  state.settings.warp.bpm_warp_enabled = true;
  state.settings.warp.target_bpm = 120.0;
  ui.tick(16);   // flush initial Seek immediately if not yet flushed
  ui.tick(50);   // advance past kQlinkUiMinIntervalMs idle cooldown
  const std::uint64_t flush_base = ui.qlink_ui_flush_count();
  ui.handle_control_event(MappedEvent{ControlAction::AdjustTargetBpm, 2, false});
  ui.tick(16);   // >= 50 ms since last flush -> flushes immediately
  CHECK(ui.qlink_ui_flush_count() == flush_base + 1u);
  CHECK(!ui.qlink_ui_flush_pending());
  ui.handle_control_event(MappedEvent{ControlAction::AdjustTargetBpm, 3, false});
  ui.handle_control_event(MappedEvent{ControlAction::AdjustPitchSemi, 4, false});
  ui.handle_control_event(MappedEvent{ControlAction::AdjustSeekOffset, 5, false});
  ui.tick(16);   // inside 50 ms cooldown -> deferred
  CHECK(ui.qlink_ui_flush_count() == flush_base + 1u);
  CHECK(ui.qlink_ui_flush_pending());
  ui.tick(16);   // still < 50 ms (32 ms)
  CHECK(ui.qlink_ui_flush_count() == flush_base + 1u);
  ui.tick(20);   // 52 ms elapsed -> flushes settled state once
  CHECK(ui.qlink_ui_flush_count() == flush_base + 2u);
  CHECK(!ui.qlink_ui_flush_pending());
  CHECK(std::fabs(state.settings.warp.target_bpm - 125.0) < 0.001);
  CHECK(ui.pitch_override_semitones() == 4);
  CHECK(std::fabs((ui.seek_ratio() - seek_before) - (15.0f / 127.0f)) < 0.002f);
  // Zero bottom-bar encoder focus hijack: ScrollList never alters BPM/Pitch/Vol/Warp.
  {
    const double bpm_before = state.settings.warp.target_bpm;
    const float vol_before = ui.preview_volume();
    const int pitch_before = ui.pitch_override_semitones();
    ui.handle_control_event(MappedEvent{ControlAction::ScrollList, 1, false});
    ui.handle_control_event(MappedEvent{ControlAction::ScrollList, -1, false});
    CHECK(state.settings.warp.target_bpm == bpm_before);
    CHECK(ui.preview_volume() == vol_before);
    CHECK(ui.pitch_override_semitones() == pitch_before);
  }
  state.settings.warp.bpm_warp_enabled = false;
  CHECK(!ui.key_button_enabled() && !ui.key_button_checked());
  CHECK(ui.transport_button_text("loop") == "Loop");
  CHECK(ui.transport_button_text("warp") == "Warp");
  CHECK(ui.transport_button_text("key") == "Key to C");
  state.settings.preview_loop = true;
  state.settings.warp.bpm_warp_enabled = true;
  state.settings.warp.pitch_warp_enabled = true;
  ui.tick(16);
  CHECK(ui.key_button_enabled() && ui.key_button_checked());
  CHECK(ui.transport_button_text("loop") == "Loop");
  CHECK(ui.transport_button_text("warp") == "Warp");
  CHECK(ui.transport_button_text("key") == "Key to C");
  state.settings.preview_loop = false;
  state.settings.warp.pitch_warp_enabled = false;
  state.settings.warp.bpm_warp_enabled = false;
  ui.set_qlink_overlay_visible(false);
  // Transient status auto-clears after ~3s; error persists until cleared by next success.
  ui.show_transient_status("Screenshot saved: test.png", 3000);
  CHECK(ui.status_text() == "Screenshot saved: test.png");
  ui.tick(2900);
  CHECK(!ui.status_text().empty());
  ui.tick(200);
  CHECK(ui.status_text().empty());
  ui.show_error_status("List error: timeout");
  ui.tick(5000);
  CHECK(ui.status_text() == "List error: timeout");
  ui.clear_stale_error_status();
  CHECK(ui.status_text().empty());
  CHECK(!ui.preview_loop());
  CHECK(!ui.has_active_or_queued_copies());
  CHECK(!ui.exit_requested());
  ui.request_exit();
  CHECK(ui.exit_requested());
  ui.show_warp_indicator("Rendering Warp...", true);
  CHECK(ui.signalsmith_switch_offered());
  ui.apply_manual_switch_to_signalsmith();
  CHECK(state.settings.warp.engine == "signalsmith");
  CHECK(!ui.signalsmith_switch_offered());

  // DRM pixel format conversion, 90-degree portrait rotation, and touch mapping.
  std::uint8_t px[4]{};
  convert_xrgb8888_pixel(0x00FF8040u, DrmPixelFormat::Xrgb8888, px);
  CHECK(px[0] == 0x40 && px[1] == 0x80 && px[2] == 0xFF && px[3] == 0xFF);
  convert_xrgb8888_pixel(0x00FF8040u, DrmPixelFormat::Xbgr8888, px);
  CHECK(px[0] == 0xFF && px[1] == 0x80 && px[2] == 0x40 && px[3] == 0xFF);
  convert_xrgb8888_pixel(0x00F80000u, DrmPixelFormat::Rgb565, px);
  std::uint16_t rgb565 = static_cast<std::uint16_t>(px[0] | (px[1] << 8));
  CHECK(rgb565 == 0xF800u);

  std::uint32_t rx = 0, ry = 0;
  map_logical_to_physical(10, 20, 800, 1280, true, rx, ry);
  CHECK(rx == 20 && ry == 1269);
  int tx = 0, ty = 0;
  map_touch_to_logical(0, 4095, 0, 4095, 0, 4095, 800, 1280, true, tx, ty);
  CHECK(tx == 0 && ty == 0);
  map_touch_to_logical(0, 4095, 0, 4095, 0, 4095, 800, 1280, false, tx, ty);
  CHECK(tx == 0 && ty == 1279);

  // ALSA RawMIDI parser (pads 36..51, Q-Links CC 16..19).
  RawMidiInput midi;
  const std::uint8_t pad_msg[] = {0x90, 38, 100};
  auto midi_evs = midi.feed_bytes(pad_msg, sizeof(pad_msg));
  CHECK(midi_evs.size() == 1 && midi_evs[0].action == ControlAction::TriggerPad &&
        midi_evs[0].value == 2);
  // Q-Link capacitive touch Notes 84-87 + delta-from-last-CC tracking (zero jump on pickup).
  const std::uint8_t ql_touch_0[] = {0x90, 84, 127};
  auto t0 = midi.feed_bytes(ql_touch_0, sizeof(ql_touch_0));
  CHECK(t0.size() == 1 && t0[0].action == ControlAction::QLinkTouch && t0[0].value == 1);
  const std::uint8_t cc_s_seed[] = {0xB0, 16, 40};  // first CC seeds -> no jump event
  CHECK(midi.feed_bytes(cc_s_seed, sizeof(cc_s_seed)).empty());
  const std::uint8_t cc_s_up[] = {0xB0, 16, 43};  // +3 delta
  auto s_up = midi.feed_bytes(cc_s_up, sizeof(cc_s_up));
  CHECK(s_up.size() == 1 && s_up[0].action == ControlAction::AdjustSeekOffset && s_up[0].value == 3);
  const std::uint8_t cc_s_dn[] = {0xB0, 16, 41};  // -2 delta
  auto s_dn = midi.feed_bytes(cc_s_dn, sizeof(cc_s_dn));
  CHECK(s_dn.size() == 1 && s_dn[0].action == ControlAction::AdjustSeekOffset && s_dn[0].value == -2);
  const std::uint8_t ql_rel_0[] = {0x80, 84, 0};  // Note Off release resets seed
  auto r0 = midi.feed_bytes(ql_rel_0, sizeof(ql_rel_0));
  CHECK(r0.size() == 1 && r0[0].action == ControlAction::QLinkTouch && r0[0].value == 0);
  const std::uint8_t ql_rel_1[] = {0x90, 85, 0};  // Note On vel 0 = release
  auto r1 = midi.feed_bytes(ql_rel_1, sizeof(ql_rel_1));
  CHECK(r1.size() == 1 && r1[0].action == ControlAction::QLinkTouch && r1[0].value == ((1 << 1) | 0));
  const std::uint8_t cc_bpm_seed[] = {0xB0, 17, 10};
  CHECK(midi.feed_bytes(cc_bpm_seed, sizeof(cc_bpm_seed)).empty());
  const std::uint8_t cc_bpm[] = {0xB0, 17, 11};
  auto cc_bpm_evs = midi.feed_bytes(cc_bpm, sizeof(cc_bpm));
  CHECK(cc_bpm_evs.size() == 1 && cc_bpm_evs[0].action == ControlAction::AdjustTargetBpm &&
        cc_bpm_evs[0].value == 1);
  const std::uint8_t cc_pitch_seed[] = {0xB0, 18, 20};
  CHECK(midi.feed_bytes(cc_pitch_seed, sizeof(cc_pitch_seed)).empty());
  const std::uint8_t cc_msg[] = {0xB0, 18, 19};
  auto cc_evs = midi.feed_bytes(cc_msg, sizeof(cc_msg));
  CHECK(cc_evs.size() == 1 && cc_evs[0].action == ControlAction::AdjustPitchSemi &&
        cc_evs[0].value == -1);
  const std::uint8_t cc_vol_seed[] = {0xB0, 19, 30};
  CHECK(midi.feed_bytes(cc_vol_seed, sizeof(cc_vol_seed)).empty());
  const std::uint8_t cc_vol[] = {0xB0, 19, 31};
  auto cc_vol_evs = midi.feed_bytes(cc_vol, sizeof(cc_vol));
  CHECK(cc_vol_evs.size() == 1 && cc_vol_evs[0].action == ControlAction::AdjustPreviewVol &&
        cc_vol_evs[0].value == 1);
  // Coalescing merges consecutive deltas for the same knob and drops zero-sum events.
  {
    std::vector<MappedEvent> batch = {
        {ControlAction::AdjustSeekOffset, 2, false},
        {ControlAction::AdjustSeekOffset, 5, false},
        {ControlAction::AdjustPreviewVol, 1, false},
        {ControlAction::AdjustPreviewVol, -1, false},
    };
    RawMidiInput::coalesce_qlink_events(batch);
    CHECK(batch.size() == 1 && batch[0].action == ControlAction::AdjustSeekOffset && batch[0].value == 7);
  }
  const std::uint8_t unmapped_msg[] = {0xB0, 99, 42};
  CHECK(midi.feed_bytes(unmapped_msg, sizeof(unmapped_msg)).empty());
  CHECK(!midi.recent_unmapped(4).empty());
  CHECK(midi.recent_unmapped(4).back().find("CC99 val=42") != std::string::npos);
  // Logging isolation & unmapped button/CC logging: mapped CC 16-19 never emit
  // Logger::log() entries without CRATEBRIDGE_MIDI_LOG, while "private" / "hw:0,0,1"
  // decode relative Q-Links and unmapped Note/CC (e.g. Live III Note 123) log cleanly.
  {
    RawMidiInput isolated;
    Logger::instance().log(LogLevel::Debug, "test", "rawmidi_isolation_sentinel");
    const std::uint8_t q1_cc[] = {0xB0, 16, 1};
    auto qevs = isolated.feed_bytes_from("private", q1_cc, sizeof(q1_cc));
    CHECK(qevs.size() == 1u && qevs[0].action == ControlAction::AdjustSeekOffset && qevs[0].value == 1);
    auto qevs0 = isolated.feed_bytes_from("hw:0,0,1", q1_cc, sizeof(q1_cc));
    CHECK(qevs0.size() == 1u && qevs0[0].action == ControlAction::AdjustSeekOffset && qevs0[0].value == 1);
    const std::uint8_t w58[] = {0x90, 58, 127};
    auto wevs = isolated.feed_bytes_from("hw:0,0,1", w58, sizeof(w58));
    CHECK(wevs.size() == 1u && wevs[0].action == ControlAction::OpenOrSelect);
    auto logs_mapped = Logger::instance().recent_lines(8);
    bool mapped_cc_logged = false;
    for (const auto& s : logs_mapped) {
      if (s.find("CC16") != std::string::npos) mapped_cc_logged = true;
    }
    CHECK(!mapped_cc_logged);
    const std::uint8_t priv_unmapped[] = {0xB0, 70, 5};
    CHECK(isolated.feed_bytes_from("hw:1,0,1", priv_unmapped, sizeof(priv_unmapped)).empty());
    const std::uint8_t note_124[] = {0x90, 124, 127};
    CHECK(isolated.feed_bytes_from("hw:0,0,1", note_124, sizeof(note_124)).empty());
    CHECK(isolated.feed_bytes(unmapped_msg, sizeof(unmapped_msg)).empty());
    auto ring = isolated.recent_unmapped(8);
    bool saw_priv_cc70 = false, saw_cc99 = false, saw_mapped_cc16 = false, saw_note124 = false;
    for (const auto& s : ring) {
      if (s.find("priv CC70") != std::string::npos) saw_priv_cc70 = true;
      if (s.find("CC99 val=42") != std::string::npos) saw_cc99 = true;
      if (s.find("CC16") != std::string::npos) saw_mapped_cc16 = true;
      if (s.find("note=124 (0x7C)") != std::string::npos) saw_note124 = true;
    }
    CHECK(saw_priv_cc70 && saw_cc99 && saw_note124 && !saw_mapped_cc16);
    auto logs_after = Logger::instance().recent_lines(8);
    bool saw_logged_note124 = false;
    for (const auto& s : logs_after) {
      if (s.find("unmapped [hw:0,0,1] note=124 (0x7C)") != std::string::npos) saw_logged_note124 = true;
    }
    CHECK(saw_logged_note124);
  }
  // /nvme internal drive preference for screenshots/stems helpers.
  {
    std::vector<LocalDriveInfo> nvme_drives = {
        {"Internal", "/nvme", "user", true, false, true, true, 1000ULL * 1024ULL * 1024ULL, 5000ULL * 1024ULL * 1024ULL},
    };
    CHECK(std::filesystem::path(resolve_default_screenshots_dir(nvme_drives)).generic_string().find("/nvme/CrateBridge/screenshots") != std::string::npos);
    CHECK(std::filesystem::path(StemModelManager::choose_writable_models_dir(nvme_drives)).generic_string().find("/nvme/CrateBridge/models") != std::string::npos);
    CHECK(std::filesystem::path(StemPipeline::choose_temp_root(nvme_drives)).generic_string().find("/nvme/CrateBridge/tmp-stems") != std::string::npos);
  }
  const std::uint8_t sysex_msg[] = {0xF0, 0x47, 0x7F, 0x2A, 0xF7};
  CHECK(midi.feed_bytes_from("hw:1,0,1", sysex_msg, sizeof(sysex_msg)).empty());
  CHECK(midi.recent_unmapped(1).back().find("[hw:1,0,1] sysex=F0 47 7F 2A F7") != std::string::npos);
  const std::uint8_t pgm_msg[] = {0xC0, 7};
  CHECK(midi.feed_bytes_from("hw:1,0,0", pgm_msg, sizeof(pgm_msg)).empty());
  CHECK(midi.recent_unmapped(1).back().find("[hw:1,0,0] PC=7") != std::string::npos);
  // MPC Studio Live port matching + Identity Reply redaction (no serial leakage).
  CHECK(RawMidiInput::is_matching_mpc_port_name("MPC Studio Live"));
  CHECK(RawMidiInput::is_matching_mpc_port_name("MPC Studio Live Private"));
  const std::uint8_t id_reply[] = {0xF0, 0x7E, 0x7F, 0x06, 0x02, 0x47, 0x3A, 0x01, 0x02, 0xF7};
  CHECK(midi.feed_bytes_from("hw:1,0,0", id_reply, sizeof(id_reply)).empty());
  std::string last_midi = midi.recent_unmapped(1).back();
  CHECK(last_midi.find("[redacted]") != std::string::npos);
  CHECK(last_midi.find("3A") == std::string::npos);
  CHECK(midi.bytes_rx() > 0 && midi.msgs_rx() >= 6);

  // Full UI screen switching with AppServices (no hardware needed).
  CHECK(std::fabs(ui.preview_volume() - 0.28f) < 0.001f);
  CHECK(!ui.grid_view_enabled());
  ui.set_screen(UiScreen::KitBuilder);
  CHECK(ui.active_screen() == UiScreen::KitBuilder);
  ui.set_screen(UiScreen::MountsVault);
  CHECK(ui.active_screen() == UiScreen::MountsVault);
  ui.set_screen(UiScreen::WebCompanion);
  CHECK(ui.active_screen() == UiScreen::WebCompanion);
  ui.set_screen(UiScreen::Diagnostics);
  CHECK(ui.active_screen() == UiScreen::Diagnostics);

  // Password preservation on blank edit via session cache.
  SourceProfile pw_prof;
  pw_prof.id = "smb-pw-1";
  pw_prof.kind = SourceKind::Smb;
  pw_prof.host = "192.168.1.250";
  pw_prof.share = "milhouse";
  pw_prof.subpath = "mpc";
  pw_prof.username = "admin";
  ui.remember_session_password("smb-pw-1", "KeepMe!");
  CHECK(ui.resolve_profile_password(pw_prof, "") == "KeepMe!");
  CHECK(ui.resolve_profile_password(pw_prof, "NewPass") == "NewPass");

  // Local switch clears stale SMB/AFP breadcrumb.
  ui.select_source(SourceKind::Smb);
  CHECK(ui.current_source_label().find("smb") != std::string::npos);
  ui.select_source(SourceKind::Local);
  CHECK(ui.current_source_label().find("Local") != std::string::npos);
  CHECK(ui.current_dir_id().empty());

  // Touch quick-tap latch queue (DOWN -> UP inside a single poll interval).
  {
    TouchTapQueue tq;
    tq.push(100, 200, true);
    tq.push(102, 201, false);
    CHECK(tq.pending_count() == 2);
    TouchSample s1 = tq.pop_or(102, 201, false);
    TouchSample s2 = tq.pop_or(102, 201, false);
    TouchSample s3 = tq.pop_or(102, 201, false);
    CHECK(s1.pressed && s1.raw_x == 100 && s1.raw_y == 200);
    CHECK(!s2.pressed);
    CHECK(!s3.pressed);
  }

  // Breadcrumb deduplication (no "milhouse/mpc / mpc").
  CHECK(AppUi::format_breadcrumb_text("milhouse/mpc", "mpc") == "milhouse/mpc");
  CHECK(AppUi::format_breadcrumb_text("milhouse/mpc", "mpc/Drums") == "milhouse/mpc / Drums");
  CHECK(AppUi::format_breadcrumb_text("milhouse", "mpc") == "milhouse / mpc");
  CHECK(AppUi::format_breadcrumb_text("Local", "") == "Local /");

  // Browser sorting: folders first, then Audio -> MPC -> MIDI -> Other, case-insensitive.
  {
    std::vector<Node> entries = {
        {"notes.txt", "notes.txt", "", NodeKind::File},
        {"beat.mid", "beat.mid", "", NodeKind::File},
        {"Song.xpj", "Song.xpj", "", NodeKind::File},
        {"snare.wav", "snare.wav", "", NodeKind::File},
        {"kick.WAV", "kick.WAV", "", NodeKind::File},
        {"Drums", "Drums", "", NodeKind::Directory},
        {"ambient", "ambient", "", NodeKind::Directory},
    };
    AppUi::sort_browser_entries(entries);
    CHECK(entries[0].name == "ambient");
    CHECK(entries[1].name == "Drums");
    CHECK(entries[2].name == "kick.WAV");
    CHECK(entries[3].name == "snare.wav");
    CHECK(entries[4].name == "Song.xpj");
    CHECK(entries[5].name == "beat.mid");
    CHECK(entries[6].name == "notes.txt");
  }

  // Settings persistence round-trip including subpath, favorites, and browse_spots (never passwords).
  {
    AppSettings saved;
    saved.profiles.push_back(pw_prof);
    saved.favorites.push_back(FavoriteEntry{
        false, "smb:smb-pw-1", "smb-pw-1", "", "drums/kick.wav", "kick.wav", false});
    saved.favorites.push_back(FavoriteEntry{
        true, "local:/storage", "", "/storage", "MPC Documents/Projects", "Projects", true});
    saved.browse_spots["smb:smb-pw-1"] = BrowseSpot{"drums/kicks", 3, 240};
    saved.browse_spots["local:/storage"] = BrowseSpot{"MPC Documents", 1, 96};
    saved.preview_loop = true;
    std::string spath = (tmp / "settings.json").string();
    CHECK(saved.save_to_file(spath).ok());
    auto loaded = AppSettings::load_from_file(spath);
    CHECK(loaded.ok() && loaded.value.profiles.size() == 1);
    CHECK(loaded.value.preview_loop);
    CHECK(loaded.value.profiles[0].share == "milhouse");
    CHECK(loaded.value.profiles[0].subpath == "mpc");
    CHECK(loaded.value.favorites.size() == 2);
    CHECK(!loaded.value.favorites[0].is_local && !loaded.value.favorites[0].is_dir &&
          loaded.value.favorites[0].node_id == "drums/kick.wav");
    CHECK(loaded.value.favorites[1].is_local && loaded.value.favorites[1].is_dir &&
          loaded.value.favorites[1].local_root == "/storage");
    CHECK(loaded.value.browse_spots.size() == 2);
    CHECK(loaded.value.browse_spots["smb:smb-pw-1"].dir_id == "drums/kicks");
    CHECK(loaded.value.browse_spots["smb:smb-pw-1"].selected_index == 3);
    CHECK(loaded.value.browse_spots["smb:smb-pw-1"].scroll_y == 240);
    CHECK(loaded.value.browse_spots["local:/storage"].dir_id == "MPC Documents");
    CHECK(loaded.value.browse_spots["local:/storage"].selected_index == 1);
    CHECK(loaded.value.browse_spots["local:/storage"].scroll_y == 96);
  }

  // Perceptual gain curve, safe S32_LE clamping (no 2^31 overflow), and immediate stop flag.
  CHECK(std::fabs(perceptual_gain(0.5f) - 0.25f) < 0.001f);
  CHECK(float_sample_to_s32(1.0f, 1.0f) == 2147483647);
  CHECK(float_sample_to_s32(-1.0f, 1.0f) == -2147483647);
  CHECK(float_sample_to_s16(1.0f, 1.0f) == 32767);
  CHECK(std::fabs(PreviewPlayer::kDefaultVolume - 0.28f) < 0.001f);

  // Connection history ring cap.
  for (int i = 0; i < 40; ++i) {
    state.health.record_connection_event("ev-" + std::to_string(i));
  }
  CHECK(state.health.connection_history.size() == 32);

  // Local web companion status JSON, HTML, LAN IP helper, and profile CRUD/lock routes.
  CHECK(!WebCompanionServer::detect_lan_ipv4().empty());
  CHECK(WebCompanionServer::format_url(false, 8765) == "http://127.0.0.1:8765");
  CredentialVault web_vault((tmp / "wv.bin").string(), (tmp / "wauto.tok").string());
  SourceProfile sp;
  sp.id = "nas1";
  sp.kind = SourceKind::Smb;
  sp.label = "StudioNAS";
  sp.host = "192.168.1.10";
  sp.share = "Samples";
  sp.username = "music";
  sp.secret_vault_key = "cred:nas1";
  state.settings.profiles.push_back(sp);
  std::string status_json = WebCompanionServer::build_safe_status_json(state, web_vault);
  CHECK(status_json.find("StudioNAS") != std::string::npos);
  CHECK(status_json.find("convenience-only") != std::string::npos);
  CHECK(status_json.find("\"mode\"") != std::string::npos);
  CHECK(status_json.find("\"lan_ip\"") != std::string::npos);
  CHECK(status_json.find("\"connection_history\"") != std::string::npos);
  std::string html = WebCompanionServer::render_html_page(state);
  CHECK(html.find("libsodium") == std::string::npos);
  CHECK(html.find("Save Profile") != std::string::npos);
  CHECK(html.find("subpath") != std::string::npos);
  CHECK(html.find("#16171b") != std::string::npos);
  CHECK(html.find("#1e2026") != std::string::npos);
  CHECK(html.find("#a11f26") != std::string::npos);
  CHECK(html.find("#f2ead8") != std::string::npos);
  CHECK(html.find("NAS IP / hostname") != std::string::npos);
  CHECK(html.find("Samples") != std::string::npos);
  CHECK(html.find("192.168.1.250") == std::string::npos);
  CHECK(html.find("milhouse") == std::string::npos);
  CHECK(html.find("passwordEye") != std::string::npos);
  CHECK(html.find("vaultPinEye") != std::string::npos);
  CHECK(html.find("tabMounts") != std::string::npos);
  CHECK(html.find("tabTags") != std::string::npos);
  CHECK(html.find("tabSystem") != std::string::npos);
  CHECK(html.find("tabBrowse") != std::string::npos);
  CHECK(html.find("sidebarNav") != std::string::npos);
  CHECK(html.find("driveNavList") != std::string::npos);
  CHECK(html.find("data:image/png;base64,") != std::string::npos);
  CHECK(html.find("labelInput") != std::string::npos);
  CHECK(html.find("portInput") != std::string::npos);
  CHECK(html.find("connHistory") != std::string::npos);
  CHECK(html.find("syncPeerBtn") != std::string::npos);
  CHECK(html.find("__CB_VERSION__") == std::string::npos);
  CHECK(html.find("__CB_LOGO__") == std::string::npos);
  CHECK(html.find("onclick=\"") == std::string::npos);
  // HTML escaping on version.
  {
    AppState xss_state = state;
    xss_state.health.version = "0.1.0<script>alert(1)</script>";
    std::string xhtml = WebCompanionServer::render_html_page(xss_state);
    CHECK(xhtml.find("<script>alert(1)</script>") == std::string::npos);
    CHECK(xhtml.find("&lt;script&gt;alert(1)&lt;/script&gt;") != std::string::npos);
  }
  // Origin / CSRF checks (LAN-compatible).
  CHECK(WebCompanionServer::is_same_origin_headers("192.168.1.50:8765", "http://192.168.1.50:8765", "", ""));
  CHECK(WebCompanionServer::is_same_origin_headers("mpc.local:8765", "http://mpc.local:8765", "", ""));
  CHECK(!WebCompanionServer::is_same_origin_headers("192.168.1.50:8765", "http://evil.example", "", ""));
  CHECK(!WebCompanionServer::is_same_origin_headers("192.168.1.50:8765", "null", "", ""));
  CHECK(!WebCompanionServer::is_same_origin_headers("192.168.1.50:8765", "", "", "cross-site"));
  CHECK(!WebCompanionServer::is_same_origin_headers("192.168.1.50:8765", "", "http://evil.example/a", ""));
  CHECK(WebCompanionServer::is_same_origin_headers("127.0.0.1:8765", "", "", ""));

  // web_allow_lan persists across save/load (defaults false).
  {
    AppSettings defaults;
    CHECK(!defaults.web_allow_lan);
    defaults.web_allow_lan = true;
    std::string spath = (tmp / "lan_settings.json").string();
    CHECK(defaults.save_to_file(spath).ok());
    auto loaded = AppSettings::load_from_file(spath);
    CHECK(loaded.ok() && loaded.value.web_allow_lan);
  }

  // Option B VFS protocol, exec guard, disallowed ops, and bounded staging cache.
  {
    CHECK(vfs::is_vfs_path("/tmp/cratebridge-vfs/smb-1/kick.wav"));
    CHECK(!vfs::is_vfs_path("/tmp/cratebridge-vfs-other/a.wav"));
    CHECK(vfs::strip_vfs_prefix("/tmp/cratebridge-vfs/smb-1/kick.wav").value == "smb-1/kick.wav");
    CHECK(!vfs::strip_vfs_prefix("/tmp/cratebridge-vfs/../etc/passwd").ok());
    CHECK(!vfs::is_disallowed_remote_op("rename"));
    CHECK(vfs::is_disallowed_remote_op("move"));
    CHECK(!vfs::is_disallowed_remote_op("unlink"));
    CHECK(vfs::is_disallowed_remote_op("delete"));
    CHECK(!vfs::is_disallowed_remote_op("rmdir"));
    CHECK(!vfs::is_disallowed_remote_op("open"));
    CHECK(!vfs::is_disallowed_remote_op("mkdir"));
    CHECK(!vfs::is_disallowed_remote_op("upload_file"));
    CHECK(!vfs::is_disallowed_remote_op("eject"));
    CHECK(vfs::is_mpc_process_name("/usr/bin/acvs"));
    CHECK(vfs::is_mpc_process_name("/opt/mpc/MPC"));
    CHECK(!vfs::is_mpc_process_name("/usr/bin/cratebridge"));
    CHECK(!vfs::is_mpc_process_name("/bin/sh"));

    // Option A edisksd D-Bus matchers (GetManagedObjects + prefix Unmount guard).
    CHECK(vfs::is_edisksd_get_managed_objects_call(
        vfs::kEdisksdBusName, "/", "org.freedesktop.DBus.ObjectManager", "GetManagedObjects"));
    CHECK(!vfs::is_edisksd_get_managed_objects_call(
        "org.freedesktop.UDisks2", "/", "org.freedesktop.DBus.ObjectManager", "GetManagedObjects"));
    CHECK(!vfs::is_edisksd_get_managed_objects_call(
        vfs::kEdisksdBusName, "/io/github/inmusicdev/edisksd", "org.freedesktop.DBus.ObjectManager", "GetManagedObjects"));
    CHECK(vfs::is_synthetic_drive_object_path(vfs::kSyntheticDriveObjectPath));
    CHECK(vfs::is_synthetic_drive_object_path("/io/github/inmusicdev/edisksd/dev/cratebridge_1"));
    CHECK(vfs::is_synthetic_drive_object_path("/io/github/inmusicdev/edisksd/dev/cratebridge_12"));
    CHECK(!vfs::is_synthetic_drive_object_path("/io/github/inmusicdev/edisksd/dev/cratebridge_foo"));
    CHECK(!vfs::is_synthetic_drive_object_path("/io/github/inmusicdev/edisksd/dev/cratebridge2"));
    CHECK(!vfs::is_synthetic_drive_object_path("/io/github/inmusicdev/edisksd/dev/mmcblk1p1"));
    CHECK(vfs::is_synthetic_drive_unmount_call(
        vfs::kEdisksdBusName, vfs::kSyntheticDriveObjectPath, vfs::kEdisksdFsIface, "Unmount"));
    CHECK(vfs::is_synthetic_drive_unmount_call(
        vfs::kEdisksdBusName, "/io/github/inmusicdev/edisksd/dev/cratebridge_1", vfs::kEdisksdFsIface, "Unmount"));
    CHECK(vfs::is_synthetic_drive_unmount_call(
        vfs::kEdisksdBusName, "/io/github/inmusicdev/edisksd/dev/cratebridge_12", vfs::kEdisksdFsIface, "Unmount"));
    CHECK(vfs::is_synthetic_drive_unmount_call(
        nullptr, vfs::kSyntheticDriveObjectPath, vfs::kEdisksdFsIface, "Unmount"));
    CHECK(!vfs::is_synthetic_drive_unmount_call(
        vfs::kEdisksdBusName, "/io/github/inmusicdev/edisksd/dev/cratebridge_foo", vfs::kEdisksdFsIface, "Unmount"));
    CHECK(!vfs::is_synthetic_drive_unmount_call(
        vfs::kEdisksdBusName, "/io/github/inmusicdev/edisksd/dev/mmcblk1p1", vfs::kEdisksdFsIface, "Unmount"));
    CHECK(!vfs::is_synthetic_drive_unmount_call(
        vfs::kEdisksdBusName, vfs::kSyntheticDriveObjectPath, vfs::kEdisksdFsIface, "Mount"));

    // Save helpers (same-dir temp commit scoping).
    CHECK(vfs::is_same_parent_dir("share/proj/.proj.xpj.tmp", "share/proj/proj.xpj"));
    CHECK(vfs::is_same_parent_dir(".a.tmp", "a.wav"));
    CHECK(!vfs::is_same_parent_dir("share/a/.x.tmp", "share/b/x.xpj"));
    CHECK(!vfs::is_same_parent_dir(".x.tmp", "sub/x.xpj"));
    CHECK(vfs::is_likely_temp_filename("share/.save.tmp"));
    CHECK(vfs::is_likely_temp_filename("share/proj.xpj.tmp"));
    CHECK(vfs::is_likely_temp_filename("share/proj.xpj~"));
    CHECK(vfs::is_likely_temp_filename("share/audio.wav.part"));
    CHECK(!vfs::is_likely_temp_filename("share/proj.xpj"));
    CHECK(!vfs::is_likely_temp_filename("share/kick.wav"));

    // Display label formatting (share/subpath preference + IPv4 prefix stripping).
    CHECK(vfs::format_display_label("192.0.2.10_old", "Samples", "") == "Samples");
    CHECK(vfs::format_display_label("192.0.2.10_old", "Samples", "Drums/Kicks") == "Samples/Drums/Kicks");
    CHECK(vfs::format_display_label("192.0.2.10_old", "/Samples/", "/MPC/") == "Samples/MPC");
    CHECK(vfs::format_display_label("192.0.2.10_Samples") == "Samples");
    CHECK(vfs::format_display_label("192.0.2.10-Samples") == "Samples");
    CHECK(vfs::format_display_label("192.0.2.10 Samples") == "Samples");
    CHECK(vfs::format_display_label("192.0.2.10:Samples") == "Samples");
    CHECK(vfs::format_display_label("192.0.2.10__--: Samples") == "Samples");
    CHECK(vfs::format_display_label("999.1.1.1_foo") == "999.1.1.1_foo");
    CHECK(vfs::format_display_label("192.0.2.10_") == "192.0.2.10_");
    CHECK(vfs::format_display_label("StudioNAS") == "StudioNAS");

    // Mount folder name formatting (single-segment underscore-separated, IP-free).
    CHECK(vfs::format_mount_folder_name("192.0.2.10/Samples/Drums", "Samples", "Drums") == "Samples_Drums");
    CHECK(vfs::format_mount_folder_name("192.0.2.10_old", "/Samples/", "/MPC/") == "Samples_MPC");
    CHECK(vfs::format_mount_folder_name("192.0.2.10_old", "Samples", "") == "Samples");
    CHECK(vfs::format_mount_folder_name("192.0.2.10_Samples") == "Samples");
    CHECK(vfs::format_mount_folder_name("192.0.2.10__foo//bar") == "foo_bar");
    CHECK(vfs::format_mount_folder_name("192.0.2.10:Samples/Drums") == "Samples_Drums");
    CHECK(vfs::format_mount_folder_name("  ...__  ") == "");
    CHECK(vfs::format_mount_folder_name("..") == "");
    CHECK(vfs::format_mount_folder_name("StudioNAS") == "StudioNAS");

    // Favorites & synthetic mounts-table VFS helpers.
    CHECK(vfs::is_favorites_path("Favorites"));
    CHECK(vfs::is_favorites_path("Favorites/StudioNAS/kick.wav"));
    CHECK(!vfs::is_favorites_path("Favorites2/a"));
    CHECK(!vfs::is_favorites_path("StudioNAS/Favorites"));
    CHECK(vfs::is_favorites_root_write_blocked("Favorites"));
    CHECK(!vfs::is_favorites_root_write_blocked("Favorites/StudioNAS"));
    CHECK(!vfs::is_favorites_root_write_blocked("Favorites/kick.wav"));
    CHECK(!vfs::is_favorites_root_write_blocked("Favorites/StudioNAS/kick.wav"));
    CHECK(!vfs::is_favorites_root_write_blocked("Favorites/StudioNAS/Drums/new.wav"));
    CHECK(vfs::normalize_favorites_mount_label("storage") == "User");
    CHECK(vfs::normalize_favorites_mount_label("Storage") == "User");
    CHECK(vfs::normalize_favorites_mount_label("nvme") == "User");
    CHECK(vfs::normalize_favorites_mount_label("StudioNAS") == "StudioNAS");
    CHECK(vfs::sanitize_favorites_segment("  ../Bad:Name*  ") == "_Bad_Name_");
    CHECK(vfs::sanitize_favorites_segment("..") == "");
    {
      std::vector<std::string> seen;
      std::string g1 = vfs::make_unique_favorites_name("NAS", seen, false);
      seen.push_back(g1);
      std::string g2 = vfs::make_unique_favorites_name("NAS", seen, false);
      seen.push_back(g2);
      std::string g3 = vfs::make_unique_favorites_name("NAS", seen, false);
      CHECK(g1 == "NAS" && g2 == "NAS_2" && g3 == "NAS_3");

      std::vector<std::string> fseen;
      std::string f1 = vfs::make_unique_favorites_name("kick.wav", fseen, true);
      fseen.push_back(f1);
      std::string f2 = vfs::make_unique_favorites_name("kick.wav", fseen, true);
      CHECK(f1 == "kick.wav" && f2 == "kick_2.wav");
    }
    CHECK(vfs::is_mounts_table_path("/proc/mounts"));
    CHECK(vfs::is_mounts_table_path("/proc/self/mounts"));
    CHECK(vfs::is_mounts_table_path("/etc/mtab"));
    CHECK(!vfs::is_mounts_table_path("/etc/fstab"));
    CHECK(!vfs::is_mounts_table_path(nullptr));
    std::string mtab_rw = vfs::format_mtab_entry("/dev/cratebridge_1", "/media/CrateBridge/My Mount", true);
    CHECK(mtab_rw.find("/media/CrateBridge/My\\040Mount exfat rw,nosuid,nodev,noexec,relatime,nosymfollow,fmask=0022,dmask=0022,iocharset=utf8,errors=remount-ro 0 0") != std::string::npos);
    std::string mtab_ro = vfs::format_mtab_entry("/dev/cratebridge_1", "/media/CrateBridge/NAS", false);
    CHECK(mtab_ro.find("/media/CrateBridge/NAS exfat ro,nosuid,nodev,noexec,relatime,nosymfollow,fmask=0022,dmask=0022,iocharset=utf8,errors=remount-ro 0 0") != std::string::npos);

    vfs::VfsFrame f{R"({"op":"write_stage"})", {1, 2, 3, 4}};
    auto wire = vfs::encode_vfs_frame(f);
    auto dec = vfs::decode_vfs_frame(wire);
    CHECK(dec.ok() && dec.value.json_control == f.json_control &&
          dec.value.binary_data == f.binary_data);

    vfs::StagingCache sc((tmp / "stage_cache").string(), 16);
    CHECK(sc.put("smb-1/a.bin", std::vector<std::uint8_t>(10, 0x11)).ok());
    CHECK(sc.put("smb-1/b.bin", std::vector<std::uint8_t>(10, 0x22)).ok());
    CHECK(!sc.lookup("smb-1/a.bin").ok());  // evicted to stay within 16 bytes
    CHECK(sc.lookup("smb-1/b.bin").ok());
    sc.invalidate("smb-1/b.bin");
    CHECK(!sc.lookup("smb-1/b.bin").ok());
    CHECK(sc.used_bytes() == 0);
    // Orphaned .part.<seq> files must be swept by clear().
    fs::path orphan_part = tmp / "stage_cache" / "stage_deadbeefdeadbeef.bin.part.1";
    {
      std::ofstream ofs(orphan_part, std::ios::binary);
      ofs << "partial";
    }
    CHECK(fs::exists(orphan_part));
    sc.clear();
    CHECK(sc.used_bytes() == 0);
    CHECK(!fs::exists(orphan_part));
  }

  WebCompanionServer web_srv(state, web_vault);
  int connect_calls = 0;
  int disconnect_calls = 0;
  web_srv.set_callbacks({
      nullptr,
      [&](const std::string&) { ++connect_calls; },
      [&]() { ++disconnect_calls; },
      nullptr,
  });
  auto cr_dup = web_srv.handle_create_profile(
      R"({"kind":"smb","host":"192.168.1.10","share":"Samples","username":"music","guest":false})");
  CHECK(cr_dup.status == 409);  // exact duplicate rejected
  // Locked vault refuses silent password drop on create & update.
  const std::size_t prof_cnt_before_pw = state.settings.profiles.size();
  auto cr_locked_pw = web_srv.handle_create_profile(
      R"({"kind":"smb","host":"192.168.1.15","share":"Audio","username":"u","password":"secret","guest":false})");
  CHECK(cr_locked_pw.status == 409);
  CHECK(state.settings.profiles.size() == prof_cnt_before_pw);
  auto up_locked_pw = web_srv.handle_update_profile("nas1", R"({"password":"secret"})");
  CHECK(up_locked_pw.status == 409);
  // Distinct non-default port is allowed; default 0 and 445 match as duplicate.
  auto cr_port_445 = web_srv.handle_create_profile(
      R"({"kind":"smb","host":"192.168.1.10","port":445,"share":"Samples","username":"music","guest":false})");
  CHECK(cr_port_445.status == 409);
  auto cr_port_alt = web_srv.handle_create_profile(
      R"({"kind":"smb","label":"AltPort","host":"192.168.1.10","port":1445,"share":"Samples","username":"music","guest":false})");
  CHECK(cr_port_alt.status == 201);
  auto cr_sub = web_srv.handle_create_profile(
      R"({"kind":"smb","host":"192.168.1.10","share":"Samples","subpath":"Drums","username":"music","guest":false})");
  CHECK(cr_sub.status == 201);  // different subpath allowed
  auto cr_ok = web_srv.handle_create_profile(
      R"({"kind":"smb","host":"192.168.1.251","share":"Beats","username":"admin","guest":false})");
  CHECK(cr_ok.status == 201);
  auto dup_res = web_srv.handle_duplicate_profile("nas1");
  CHECK(dup_res.status == 201);
  {
    auto pos = dup_res.json.find("\"id\":\"");
    CHECK(pos != std::string::npos);
    std::size_t start = pos + 6;
    std::size_t end = dup_res.json.find('"', start);
    CHECK(end != std::string::npos);
    std::string dup_id = dup_res.json.substr(start, end - start);
    // Editing the duplicated profile (e.g. changing only Label or Port) must NOT fail with 409.
    auto dup_edit = web_srv.handle_update_profile(dup_id, R"({"label":"StudioNAS Clone"})");
    CHECK(dup_edit.status == 200);
    // Partial PUT omitting label keeps existing label intact.
    auto keep_lbl = web_srv.handle_update_profile(dup_id, R"({"port":2445})");
    CHECK(keep_lbl.status == 200);
    auto pit = std::find_if(state.settings.profiles.begin(), state.settings.profiles.end(),
                            [&](const SourceProfile& sp) { return sp.id == dup_id; });
    CHECK(pit != state.settings.profiles.end() && pit->label == "StudioNAS Clone" && pit->port == 2445);
  }
  state.health.mark_profile_connected("nas1");
  CHECK(state.health.is_profile_connected("nas1"));
  state.health.mark_profile_connected("nas2");
  CHECK(state.health.is_profile_connected("nas1"));
  CHECK(state.health.is_profile_connected("nas2"));
  CHECK(state.health.connected_profile_ids.size() == 2);
  CHECK(web_srv.handle_update_profile("nas1", R"({"share":"Other"})").status == 409);
  CHECK(web_srv.handle_delete_profile("nas1").status == 409);
  CHECK(web_srv.handle_connect_profile("nas1").status == 202 && connect_calls == 1);
  CHECK(web_srv.handle_disconnect_profile("nas1").status == 202 && disconnect_calls == 1);
  state.health.mark_profile_disconnected("nas1");
  CHECK(!state.health.is_profile_connected("nas1"));
  CHECK(state.health.is_profile_connected("nas2"));
  state.health.mark_profile_disconnected("nas2");
  CHECK(web_srv.handle_update_profile("nas1", R"({"share":"Samples2"})").status == 200);
  CHECK(web_srv.handle_delete_profile("nas1").status == 200);

  // Kit Builder: standalone .xpm + _[ProgramData] sample folder only.
  fs::path fix(CRATEBRIDGE_FIXTURES_DIR);
  FakeSource fake;
  fake.connect({}, {});
  fake.add_file("test_kick_120bpm_C.wav", read_file_bytes(fix / "test_kick_120bpm_C.wav"));
  KitBuilder kb("MyTestKit");
  CHECK(kb.assign_pad(0, {"test_kick_120bpm_C.wav", "test_kick_120bpm_C.wav", "", NodeKind::File}, 1).ok());
  struct HeadlessAudioOutput final : AudioOutput {
    bool open_ = false;
    bool is_real_hardware_backend() const override { return false; }
    std::vector<AudioDeviceInfo> enumerate_devices() const override { return {}; }
    Error open_preferred() override { open_ = true; return {}; }
    Error write_stereo_float(const StereoFloatBuffer&, float) override { return {}; }
    void close() override { open_ = false; }
    bool is_open() const override { return open_; }
    AudioDeviceInfo active_device() const override { return {}; }
  };
  auto audio = std::make_unique<HeadlessAudioOutput>();
  PreviewCache pcache(1024 * 1024);
  PreviewPlayer pp(pcache, *audio);
  pp.stop();
  CHECK(pp.stop_requested());
  CHECK(kb.audition_pad(0, fake, *audio).ok());
  audio->close();
  CHECK(kb.export_standalone_kit(fake, (tmp / "kit_out").string()).ok());
  CHECK(fs::exists(tmp / "kit_out" / "MyTestKit.xpm"));
  CHECK(fs::exists(tmp / "kit_out" / "MyTestKit_[ProgramData]" / "test_kick_120bpm_C.wav"));
  CHECK(!fs::exists(tmp / "kit_out" / "Expansion.xml"));  // Full expansions deferred!

  // Synthetic RGB888 PNG screenshot export via stb_image_write.h (no DRM needed).
  {
    std::vector<std::uint8_t> rgb(4 * 4 * 3, 0x7Fu);
    fs::path shot_path = tmp / "shot-test.png";
    Error se = save_rgb_png(shot_path.string(), rgb, 4, 4);
    CHECK(se.ok());
    auto png = read_file_bytes(shot_path);
    CHECK(png.size() > 24 && png[0] == 0x89 && png[1] == 'P' &&
          png[2] == 'N' && png[3] == 'G');
  }

  // Phase 1 tests: atomic settings write/replace, logger rotation, ALSA write
  // recovery error helper, Signalsmith no-dup buffer, and silent playhead fallback.
  {
    fs::path p1_dir = tmp / "phase1";
    fs::create_directories(p1_dir);
    fs::path sp = p1_dir / "settings.json";
    AppSettings s1;
    s1.preview_loop = true;
    s1.warp.target_bpm = 128.0;
    CHECK(s1.save_to_file(sp.string()).ok());
    s1.warp.target_bpm = 135.0;
    CHECK(s1.save_to_file(sp.string()).ok());  // atomic replace-existing
    auto sl = AppSettings::load_from_file(sp.string());
    CHECK(sl.ok() && sl.value.preview_loop && std::abs(sl.value.warp.target_bpm - 135.0) < 0.01);
    bool leftover_tmp = false;
    for (const auto& ent : fs::directory_iterator(p1_dir)) {
      if (ent.path().filename().string().find(".tmp.") != std::string::npos) {
        leftover_tmp = true;
      }
    }
    CHECK(!leftover_tmp);

    // Logger size cap + single-backup (.1) rotation.
    fs::path lp = p1_dir / "cratebridge.log";
    auto& log = Logger::instance();
    log.set_log_file(lp.string());
    log.set_max_file_bytes(160);
    for (int i = 0; i < 8; ++i) {
      log.log(LogLevel::Info, "rot", "line " + std::to_string(i) + " payload_0123456789abcdef");
    }
    log.set_log_file("");
    log.set_max_file_bytes(0);
    CHECK(log.max_file_bytes() == Logger::kDefaultMaxFileBytes);
    CHECK(fs::exists(lp));
    CHECK(fs::exists(p1_dir / "cratebridge.log.1"));
    std::error_code sz_ec;
    CHECK(fs::file_size(lp, sz_ec) <= 160);
    CHECK(!sz_ec);

    // ALSA write recovery propagation helper.
    CHECK(evaluate_alsa_write_result(512, 0, "").ok());
    CHECK(evaluate_alsa_write_result(-32, 0, "").ok());
    Error rec_err = evaluate_alsa_write_result(-32, -19, "No such device");
    CHECK(rec_err.code == ErrorCode::IoError);
    CHECK(rec_err.message.find("No such device") != std::string::npos);

    // Busy/failing audio output triggers silent visual playhead fallback + no prepared_ dup.
    struct BusyAudioOutput final : AudioOutput {
      bool is_real_hardware_backend() const override { return true; }
      std::vector<AudioDeviceInfo> enumerate_devices() const override { return {}; }
      Error open_preferred() override {
        return Error::make(ErrorCode::IoError, "Device or resource busy");
      }
      Error write_stereo_float(const StereoFloatBuffer&, float) override {
        return Error::make(ErrorCode::IoError, "Device or resource busy");
      }
      void close() override {}
      bool is_open() const override { return false; }
      AudioDeviceInfo active_device() const override { return {}; }
    };
    BusyAudioOutput busy_audio;
    PreviewCache busy_cache(1024 * 1024);
    PreviewPlayer busy_pp(busy_cache, busy_audio);
    WarpSettings ws;
    ws.engine = "signalsmith";
    Node kick_node{"test_kick_120bpm_C.wav", "test_kick_120bpm_C.wav", "", NodeKind::File};
    CHECK(busy_pp.load_and_prepare(fake, kick_node, ws).ok());
    CHECK(busy_pp.has_loaded_audio());
    CHECK(busy_pp.prepared_audio().empty());  // Signalsmith skips raw_decoded_ copy
    busy_pp.clear_stop_request();
    busy_pp.set_loop(true);
    std::thread play_thr([&busy_pp]() { busy_pp.play(); });
    bool saw_playing = false;
    bool saw_advance = false;
    for (int i = 0; i < 20; ++i) {
      std::this_thread::sleep_for(std::chrono::milliseconds(15));
      if (busy_pp.is_playing()) saw_playing = true;
      if (busy_pp.position_sec() > 0.01) {
        saw_advance = true;
        break;
      }
    }
    busy_pp.seek(0.25);
    std::this_thread::sleep_for(std::chrono::milliseconds(25));
    double after_seek = busy_pp.position_sec();
    busy_pp.stop();
    play_thr.join();
    CHECK(saw_playing);
    CHECK(saw_advance);
    CHECK(after_seek >= 0.20 || busy_pp.metadata().duration_sec < 0.25);
    CHECK(!busy_pp.is_playing());
  }

  // Phase 2 tests: dispswap_proto rotation & dirty-cell grid, OverlayBackend
  // flush + screenshot capture, RawMIDI stripper state machine, and overlay
  // audio-silent + release_loaded_audio() lifecycle.
  {
    CHECK(CB_DS_MAGIC == 0x31524243u);
    CHECK(cb_ds_frame_bytes(1280, 800) == CB_DS_PIXEL_OFFSET + 1280u * 800u * 4u);

    // 0/90/180/270 rotation bijection round-trip across corners and interior pixels.
    const std::uint32_t lw = 1280u, lh = 800u;
    const std::uint32_t rots[4] = {0u, 90u, 180u, 270u};
    const std::pair<std::uint32_t, std::uint32_t> pts[5] = {
        {0u, 0u}, {lw - 1u, 0u}, {0u, lh - 1u}, {lw - 1u, lh - 1u}, {321u, 456u}};
    for (std::uint32_t rot : rots) {
      for (const auto& pt : pts) {
        std::uint32_t px = 0u, py = 0u, rx = 0u, ry = 0u;
        cb_ds_logical_to_physical(pt.first, pt.second, lw, lh, rot, &px, &py);
        cb_ds_physical_to_logical(px, py, lw, lh, rot, &rx, &ry);
        CHECK(rx == pt.first && ry == pt.second);
      }
    }

    // OverlayBackend flush_rect(), dirty-cell seq updates, and screenshot capture.
    OverlayBackend ov;
    fs::path p2_dir = tmp / "phase2";
    fs::create_directories(p2_dir);
    CHECK(ov.initialize(p2_dir.string(), 128, 64, true).ok());
    CHECK(ov.header() != nullptr && ov.header()->magic == CB_DS_MAGIC);
    CHECK(ov.header()->grid_cols == 2u && ov.header()->grid_rows == 4u);
    std::vector<std::uint32_t> patch(16u * 12u, 0x00112233u);
    ov.flush_rect(10, 8, 25, 19, patch.data(), 16);
    CHECK(ov.header()->frame_seq == 1u);
    CHECK(ov.header()->cell_seq[0] == 1u);  // (0,0) hit
    CHECK(ov.header()->cell_seq[2] == 1u);  // (0,1) hit (y=16..19)
    CHECK(ov.header()->cell_seq[1] == 0u);  // (1,0) untouched
    CHECK(ov.header()->cell_seq[7] == 0u);  // (1,3) untouched

    // Batched non-final bands mark dirty cells without bumping frame_seq until commit_frame=true.
    ov.flush_rect(64, 0, 79, 11, patch.data(), 16, false);
    ov.flush_rect(64, 16, 79, 27, patch.data(), 16, false);
    CHECK(ov.header()->frame_seq == 1u);
    CHECK(ov.header()->cell_seq[1] == 1u);  // (1,0) updated
    CHECK(ov.header()->cell_seq[3] == 1u);  // (1,1) updated
    ov.flush_rect(64, 16, 79, 27, patch.data(), 16, true);
    CHECK(ov.header()->frame_seq == 2u);
    CHECK(ov.header()->cell_seq[3] == 2u);

    std::vector<std::uint8_t> rgb;
    std::uint32_t cw = 0u, ch = 0u;
    CHECK(ov.capture_logical_rgb(rgb, cw, ch));
    CHECK(cw == 128u && ch == 64u);
    const std::size_t pix_off = (8u * 128u + 10u) * 3u;
    CHECK(rgb[pix_off] == 0x11u && rgb[pix_off + 1u] == 0x22u && rgb[pix_off + 2u] == 0x33u);
    auto ov_shot = capture_drm_screenshot(ov, (p2_dir / "shots").string());
    CHECK(ov_shot.ok() && fs::exists(ov_shot.value));
    ov.shutdown();

    // RawMIDI stripper state machine: CC 16-19, Note On/Off 84-87, running status,
    // split reads, wheel CC 100 & press note 58->111, exit note, synthetic release.
    CbDsMidiState ms;
    cb_ds_midi_init(&ms);
    CbDsExitNotes ex{};
    ex.notes[0] = 52u;
    ex.count = 1u;
    std::uint8_t pass[128]{}, fwd[128]{};
    std::size_t plen = 0u, flen = 0u;
    int exit_req = 0;

    // 1) Active Q-Link CC 16 (stripped) + running-status CC 7 (passed with restored 0xB0!).
    const std::uint8_t seq1[] = {0xB0, 16, 64, 7, 100};
    cb_ds_midi_filter(&ms, 1, &ex, seq1, sizeof(seq1), pass, sizeof(pass), &plen,
                      fwd, sizeof(fwd), &flen, &exit_req);
    CHECK(flen == 6u && fwd[0] == 0xB0 && fwd[1] == 16 && fwd[2] == 64 &&
          fwd[3] == 0xB0 && fwd[4] == 7 && fwd[5] == 100);
    CHECK(plen == 3u && pass[0] == 0xB0 && pass[1] == 7 && pass[2] == 100);
    CHECK(exit_req == 0);

    // 2) Split read across 3 calls (all stripped -> plen == 0 == -EAGAIN condition).
    const std::uint8_t s_a[] = {0xB0}, s_b[] = {17}, s_c[] = {42};
    cb_ds_midi_filter(&ms, 1, &ex, s_a, 1, pass, sizeof(pass), &plen, fwd, sizeof(fwd), &flen, &exit_req);
    CHECK(plen == 0u && flen == 0u);
    cb_ds_midi_filter(&ms, 1, &ex, s_b, 1, pass, sizeof(pass), &plen, fwd, sizeof(fwd), &flen, &exit_req);
    CHECK(plen == 0u && flen == 0u);
    cb_ds_midi_filter(&ms, 1, &ex, s_c, 1, pass, sizeof(pass), &plen, fwd, sizeof(fwd), &flen, &exit_req);
    CHECK(plen == 0u && flen == 3u && fwd[1] == 17 && fwd[2] == 42);

    // 3) Capacitive touch Note On stripped, Note Off passed + forwarded, held Note On synthesized.
    const std::uint8_t t_on1[] = {0x90, 84, 127, 85, 127};
    cb_ds_midi_filter(&ms, 1, &ex, t_on1, sizeof(t_on1), pass, sizeof(pass), &plen,
                      fwd, sizeof(fwd), &flen, &exit_req);
    CHECK(plen == 0u && flen == 6u && ms.qlink_held_mask == 0x03u);
    const std::uint8_t t_off0[] = {0x80, 84, 0};
    cb_ds_midi_filter(&ms, 1, &ex, t_off0, sizeof(t_off0), pass, sizeof(pass), &plen,
                      fwd, sizeof(fwd), &flen, &exit_req);
    CHECK(plen == 3u && pass[0] == 0x80 && pass[1] == 84 && pass[2] == 0);
    CHECK(flen == 3u && ms.qlink_held_mask == 0x02u);
    plen = 0u;
    cb_ds_midi_release_held_qlinks(&ms, pass, sizeof(pass), &plen);
    CHECK(plen == 3u && pass[0] == 0x80 && pass[1] == 85 && pass[2] == 0);
    CHECK(ms.qlink_held_mask == 0u);

    // 4) Wheel CC 100, press note 58 normalized to 111, and exit note request.
    const std::uint8_t wb[] = {0xB0, 100, 1, 0x90, 58, 127, 52, 127};
    cb_ds_midi_filter(&ms, 1, &ex, wb, sizeof(wb), pass, sizeof(pass), &plen,
                      fwd, sizeof(fwd), &flen, &exit_req);
    CHECK(plen == 0u && exit_req == 1);
    CHECK(flen == 6u && fwd[0] == 0xB0 && fwd[1] == 100 && fwd[3] == 0x90 && fwd[4] == 111 && fwd[5] == 127);

    // 5) Inactive mode passes Q-Link CC 16 straight through.
    const std::uint8_t thru[] = {0xB0, 16, 55};
    cb_ds_midi_filter(&ms, 0, &ex, thru, sizeof(thru), pass, sizeof(pass), &plen,
                      fwd, sizeof(fwd), &flen, &exit_req);
    CHECK(flen == 0u && plen == 3u && pass[0] == 0xB0 && pass[1] == 16 && pass[2] == 55);

    // Audio-disabled overlay mode never calls open_preferred(); release_loaded_audio() frees RAM.
    struct CountingAudioOutput final : AudioOutput {
      int open_calls = 0;
      bool is_real_hardware_backend() const override { return true; }
      std::vector<AudioDeviceInfo> enumerate_devices() const override { return {}; }
      Error open_preferred() override { ++open_calls; return Error::make(ErrorCode::IoError, "busy"); }
      Error write_stereo_float(const StereoFloatBuffer&, float) override { return Error::success(); }
      void close() override {}
      bool is_open() const override { return false; }
      AudioDeviceInfo active_device() const override { return {}; }
    };
    CountingAudioOutput cnt_audio;
    PreviewCache cnt_cache(1024 * 1024);
    PreviewPlayer ov_pp(cnt_cache, cnt_audio);
    ov_pp.set_audio_disabled(true);
    WarpSettings ws;
    ws.engine = "signalsmith";
    Node kick_node{"test_kick_120bpm_C.wav", "test_kick_120bpm_C.wav", "", NodeKind::File};
    CHECK(ov_pp.load_and_prepare(fake, kick_node, ws).ok());
    CHECK(ov_pp.has_loaded_audio());
    ov_pp.clear_stop_request();
    std::thread ov_thr([&ov_pp]() { ov_pp.play(); });
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
    CHECK(ov_pp.is_playing());
    CHECK(cnt_audio.open_calls == 0);
    ov_pp.stop();
    ov_thr.join();
    ov_pp.release_loaded_audio();
    CHECK(!ov_pp.has_loaded_audio());
    CHECK(ov_pp.prepared_audio().empty());
    CHECK(ov_pp.waveform().empty());
    CHECK(ov_pp.position_sec() == 0.0);
  }

  // Phase 2.2 fixes: relative two's-complement CC 16-19 on Private, Public dedup
  // + fallback, cb_ds_copy_cell_rotated equivalence across 0/90/180/270, touch-flicker
  // preservation + leap guard, fractional Pitch/BPM + live Seek seeding, mountinfo
  // formatting, and per-mount VFS dev_t / Favorites exclusion helpers.
  {
    // 1) cb_ds_copy_cell_rotated equivalence against cb_ds_logical_to_physical().
    const std::uint32_t lw2 = 64u, lh2 = 32u;
    std::vector<std::uint32_t> src(lw2 * lh2);
    for (std::uint32_t y = 0u; y < lh2; ++y) {
      for (std::uint32_t x = 0u; x < lw2; ++x) {
        src[y * lw2 + x] = 0x10000000u | (y << 8) | x;
      }
    }
    const std::uint32_t rots2[4] = {0u, 90u, 180u, 270u};
    for (std::uint32_t rot : rots2) {
      const std::uint32_t pw = (rot == 90u || rot == 270u) ? lh2 : lw2;
      const std::uint32_t ph = (rot == 90u || rot == 270u) ? lw2 : lh2;
      std::vector<std::uint32_t> dst_fast(pw * ph, 0u);
      std::vector<std::uint32_t> dst_ref(pw * ph, 0u);
      cb_ds_copy_cell_rotated(src.data(), lw2, lw2, lh2, 7u, 5u, 49u, 21u, rot,
                              dst_fast.data(), pw, pw, ph, dst_fast.size());
      for (std::uint32_t ly = 5u; ly < 21u; ++ly) {
        for (std::uint32_t lx = 7u; lx < 49u; ++lx) {
          std::uint32_t px = 0u, py = 0u;
          cb_ds_logical_to_physical(lx, ly, lw2, lh2, rot, &px, &py);
          dst_ref[py * pw + px] = src[ly * lw2 + lx];
        }
      }
      CHECK(dst_fast == dst_ref);
    }

    // 2) Public-only fallback (before Private emits Q-Link traffic).
    RawMidiInput rm;
    const std::uint8_t p0_seed[] = {0xB0, 16, 10};
    const std::uint8_t p0_step[] = {16, 12};   // running status -> delta +2
    CHECK(rm.feed_bytes_from("hw:1,0,0", p0_seed, sizeof(p0_seed)).empty());
    auto e0 = rm.feed_bytes_from("hw:1,0,0", p0_step, sizeof(p0_step));
    CHECK(e0.size() == 1u && e0[0].action == ControlAction::AdjustSeekOffset && e0[0].value == 2);

    // Capacitive touch flicker MUST NOT swallow next CC tick on Public fallback.
    const std::uint8_t flicker[] = {0x80, 84, 0, 0x90, 84, 127, 0xB0, 16, 13};
    auto ef = rm.feed_bytes_from("hw:1,0,0", flicker, sizeof(flicker));
    CHECK(ef.size() == 3u && ef[2].action == ControlAction::AdjustSeekOffset && ef[2].value == 1);

    // Large single-tick leap (>16) reseeds silently on Public fallback.
    const std::uint8_t leap[] = {0xB0, 16, 90};
    CHECK(rm.feed_bytes_from("hw:1,0,0", leap, sizeof(leap)).empty());
    const std::uint8_t after_leap[] = {0xB0, 16, 91};
    auto eal = rm.feed_bytes_from("hw:1,0,0", after_leap, sizeof(after_leap));
    CHECK(eal.size() == 1u && eal[0].value == 1);

    // 3) Private (hw:1,0,1) emits relative two's-complement CC 16-19:
    //    no swallowed first tick, instant wrap reversal (1 <-> 127), 0/64 ignored.
    const std::uint8_t priv_rel[] = {0xB0, 16, 1, 16, 2, 16, 127, 16, 126, 16, 0, 16, 64, 17, 125};
    auto ep = rm.feed_bytes_from("hw:1,0,1", priv_rel, sizeof(priv_rel));
    CHECK(ep.size() == 5u);
    CHECK(ep[0].action == ControlAction::AdjustSeekOffset && ep[0].value == 1);
    CHECK(ep[1].action == ControlAction::AdjustSeekOffset && ep[1].value == 2);
    CHECK(ep[2].action == ControlAction::AdjustSeekOffset && ep[2].value == -1);
    CHECK(ep[3].action == ControlAction::AdjustSeekOffset && ep[3].value == -2);
    CHECK(ep[4].action == ControlAction::AdjustTargetBpm && ep[4].value == -3);

    // Once Private has emitted Q-Link CC traffic, Public CC 16-19 is suppressed (no double-fire).
    const std::uint8_t pub_dup[] = {0xB0, 16, 92};
    CHECK(rm.feed_bytes_from("hw:1,0,0", pub_dup, sizeof(pub_dup)).empty());

    // reset_forwarded_state() clears both per-port tracking and Private suppression.
    rm.reset_forwarded_state();
    const std::uint8_t reseed[] = {0xB0, 16, 50};
    const std::uint8_t after_reseed[] = {16, 52};
    CHECK(rm.feed_bytes_from("hw:1,0,0", reseed, sizeof(reseed)).empty());
    auto ear = rm.feed_bytes_from("hw:1,0,0", after_reseed, sizeof(after_reseed));
    CHECK(ear.size() == 1u && ear[0].value == 2);

    // Wheel CC 100 full relative two's-complement decoding (1..63 -> +n, 65..127 -> -(128-n)).
    const std::uint8_t wh_raw[] = {0xB0, 100, 3, 100, 124, 100, 63, 100, 65, 100, 0, 100, 64};
    auto ew = rm.feed_bytes_from("hw:1,0,1", wh_raw, sizeof(wh_raw));
    CHECK(ew.size() == 4u);
    CHECK(ew[0].action == ControlAction::ScrollList && ew[0].value == 3);
    CHECK(ew[1].action == ControlAction::ScrollList && ew[1].value == -4);
    CHECK(ew[2].action == ControlAction::ScrollList && ew[2].value == 63);
    CHECK(ew[3].action == ControlAction::ScrollList && ew[3].value == -63);
    CHECK(RawMidiInput::decode_relative_cc(0) == 0);
    CHECK(RawMidiInput::decode_relative_cc(64) == 0);
    CHECK(RawMidiInput::decode_relative_cc(127) == -1);
    CHECK(RawMidiInput::decode_relative_cc(1) == 1);

    // dispswap_midi.h strips multi-step CC 100 and reports true stripped wire bytes
    // (NOT raw_len - pass_len, which miscounts running-status compression).
    CbDsMidiState ms2;
    cb_ds_midi_init(&ms2);
    CbDsExitNotes no_ex{};
    std::uint8_t pass2[64]{}, fwd2[64]{};
    std::size_t p2 = 0u, f2 = 0u, stripped2 = 0u;
    int er2 = 0;
    const std::uint8_t wh_fast[] = {0xB0, 100, 4, 100, 125};
    cb_ds_midi_filter_ex(&ms2, 1, &no_ex, wh_fast, sizeof(wh_fast),
                         pass2, sizeof(pass2), &p2, fwd2, sizeof(fwd2), &f2,
                         &er2, &stripped2);
    CHECK(p2 == 0u && f2 == 6u && fwd2[2] == 4 && fwd2[5] == 125 && stripped2 == 5u);

    // Running-status-compressed passed-through Note Offs must report stripped2 == 0.
    const std::uint8_t noff1[] = {0x80, 85, 0};
    cb_ds_midi_filter_ex(&ms2, 1, &no_ex, noff1, sizeof(noff1),
                         pass2, sizeof(pass2), &p2, fwd2, sizeof(fwd2), &f2,
                         &er2, &stripped2);
    CHECK(p2 == 3u && f2 == 3u && stripped2 == 0u);
    const std::uint8_t noff2[] = {0x80, 87, 0};
    cb_ds_midi_filter_ex(&ms2, 1, &no_ex, noff2, sizeof(noff2),
                         pass2, sizeof(pass2), &p2, fwd2, sizeof(fwd2), &f2,
                         &er2, &stripped2);
    CHECK(p2 == 2u && f2 == 3u && stripped2 == 0u);

    // Mixed stripped CC 16 (3 bytes) + running-status CC 17 (2 bytes) + passed CC 7 (3 bytes).
    const std::uint8_t mix[] = {0xB0, 16, 1, 17, 127, 7, 64};
    cb_ds_midi_filter_ex(&ms2, 1, &no_ex, mix, sizeof(mix),
                         pass2, sizeof(pass2), &p2, fwd2, sizeof(fwd2), &f2,
                         &er2, &stripped2);
    CHECK(p2 == 3u && f2 == 9u && stripped2 == 5u);

    // Split 3-call stripped CC reports exact wire bytes (3) on completion.
    CbDsMidiState ms_split;
    cb_ds_midi_init(&ms_split);
    const std::uint8_t sp1[] = {0xB0}, sp2[] = {17}, sp3[] = {42};
    cb_ds_midi_filter_ex(&ms_split, 1, &no_ex, sp1, 1, pass2, sizeof(pass2), &p2,
                         fwd2, sizeof(fwd2), &f2, &er2, &stripped2);
    CHECK(stripped2 == 0u);
    cb_ds_midi_filter_ex(&ms_split, 1, &no_ex, sp2, 1, pass2, sizeof(pass2), &p2,
                         fwd2, sizeof(fwd2), &f2, &er2, &stripped2);
    CHECK(stripped2 == 0u);
    cb_ds_midi_filter_ex(&ms_split, 1, &no_ex, sp3, 1, pass2, sizeof(pass2), &p2,
                         fwd2, sizeof(fwd2), &f2, &er2, &stripped2);
    CHECK(stripped2 == 3u && f2 == 3u);

    // Live-playback Seek seeding prevents jump-back from stale seek_ratio_.
    float sr = 0.0f;
    AppUi::apply_qlink_seek_delta(sr, true, 0.60, 1);
    CHECK(std::abs(sr - (0.60f + 1.0f / 127.0f)) < 0.001f);
    AppUi::apply_qlink_seek_delta(sr, false, 0.10, -2);
    CHECK(std::abs(sr - (0.60f - 1.0f / 127.0f)) < 0.001f);

    // 1:1 integer Pitch step (1 tick/st) and integer BPM (1.0 BPM/tick).
    int p_acc = 0, p_semi = 0;
    AppUi::apply_qlink_pitch_delta(p_acc, p_semi, 3);
    CHECK(p_semi == 3 && p_acc == 0);
    AppUi::apply_qlink_pitch_delta(p_acc, p_semi, 1);
    CHECK(p_semi == 4 && p_acc == 0);
    AppUi::apply_qlink_pitch_delta(p_acc, p_semi, -4);
    CHECK(p_semi == 0 && p_acc == 0);
    AppUi::apply_qlink_pitch_delta(p_acc, p_semi, -50);
    CHECK(p_semi == -12 && p_acc == 0);

    double bpm = 120.0;
    AppUi::apply_qlink_bpm_delta(bpm, 1);
    CHECK(std::abs(bpm - 121.0) < 0.001);
    AppUi::apply_qlink_bpm_delta(bpm, -3);
    CHECK(std::abs(bpm - 118.0) < 0.001);

    // mountinfo path recognition, column formatting, and per-mount dev_t helpers.
    CHECK(vfs::is_mountinfo_path("/proc/self/mountinfo"));
    CHECK(vfs::is_mountinfo_path("/proc/mountinfo"));
    CHECK(!vfs::is_mountinfo_path("/proc/mounts"));
    std::string mi_rw = vfs::format_mountinfo_entry(
        900, 1, 100, 200, "/dev/cratebridge_1", "/media/CrateBridge/Test Share", true);
    CHECK(mi_rw.find("900 1 100:200 / /media/CrateBridge/Test\\040Share rw,") == 0);
    CHECK(mi_rw.find(" - exfat /dev/cratebridge_1 rw,fmask=0022,dmask=0022") != std::string::npos);
    std::string mi_ro = vfs::format_mountinfo_entry(
        901, 1, 100, 200, "/dev/cratebridge_1", "/media/CrateBridge/Share", false);
    CHECK(mi_ro.find(" ro,nosuid,") != std::string::npos);
    CHECK(mi_ro.find(" - exfat /dev/cratebridge_1 ro,") != std::string::npos);

    CHECK(!vfs::should_expose_as_edisksd_drive(""));
    CHECK(vfs::should_expose_as_edisksd_drive("Favorites"));
    CHECK(vfs::should_expose_as_edisksd_drive("ShareA"));
    CHECK(vfs::extract_mount_folder("").empty());
    CHECK(vfs::extract_mount_folder("Favorites") == "Favorites");
    CHECK(vfs::extract_mount_folder("Favorites/Drums") == "Favorites");
    CHECK(vfs::extract_mount_folder("ShareA") == "ShareA");
    CHECK(vfs::extract_mount_folder("ShareA/Drums/Kick.wav") == "ShareA");
    CHECK(vfs::is_mount_root_rel("ShareA"));
    CHECK(!vfs::is_mount_root_rel("ShareA/Drums"));
    CHECK(vfs::is_mount_root_rel("Favorites"));
    CHECK(vfs::is_favorites_root_write_blocked("Favorites"));
    CHECK(!vfs::is_favorites_root_write_blocked("Favorites/Drums"));
    CHECK(vfs::vfs_root_basename("/media/CrateBridge") == "CrateBridge");
    CHECK(vfs::vfs_root_basename("/media/CrateBridge/") == "CrateBridge");
    CHECK(vfs::vfs_root_basename("/CrateBridge") == "CrateBridge");
    CHECK(vfs::vfs_root_basename(std::string("/custom/root/")) == "root");
    CHECK(vfs::vfs_root_basename("/").empty());
    CHECK(vfs::vfs_root_basename("").empty());
    CHECK(vfs::vfs_root_basename(nullptr).empty());
    CHECK(vfs::is_vfs_parent_dir_path("/media", "/media/CrateBridge"));
    CHECK(vfs::is_vfs_parent_dir_path("/media/", "/media/CrateBridge"));
    CHECK(vfs::is_vfs_parent_dir_path("/media///", "/media/CrateBridge/"));
    CHECK(vfs::is_vfs_parent_dir_path("/", "/CrateBridge"));
    CHECK(vfs::is_vfs_parent_dir_path("/tmp"));
    CHECK(!vfs::is_vfs_parent_dir_path("/media/CrateBridge", "/media/CrateBridge"));
    CHECK(!vfs::is_vfs_parent_dir_path("/media/other", "/media/CrateBridge"));
    CHECK(!vfs::is_vfs_parent_dir_path("/", "/media/CrateBridge"));
    CHECK(!vfs::is_vfs_parent_dir_path("/", "/"));
    CHECK(!vfs::is_vfs_parent_dir_path("", "/media/CrateBridge"));
    CHECK(!vfs::is_vfs_parent_dir_path(nullptr, "/media/CrateBridge"));
    CHECK(!vfs::is_vfs_parent_dir_path("/media", nullptr));
    const std::uint32_t min_a = vfs::compute_mount_minor("ShareA");
    const std::uint32_t min_b = vfs::compute_mount_minor("ShareB");
    const std::uint32_t min_fav = vfs::compute_mount_minor("Favorites");
    CHECK(min_a >= 1u && min_b >= 1u && min_a != min_b);
    CHECK(min_fav >= 1u && min_fav != min_a && min_fav != min_b);
    CHECK(vfs::encode_linux_dev_t(240u, 1u) == ((240ULL << 8) | 1ULL));
    CHECK(vfs::encode_linux_dev_t(240u, 300u) == (((300ULL & 0xFFFFFF00ULL) << 12) | (300ULL & 0xFFULL) | (240ULL << 8)));

    // Display-swap plane candidate filter (accepts type=0, type=1, type=-1; rejects cursor/tiny)
    // and latch stability guard (no flapping between equal-size full-screen planes).
    CHECK(cb_ds_plane_is_candidate(0, 800u, 1280u) == 1);
    CHECK(cb_ds_plane_is_candidate(1, 800u, 1280u) == 1);
    CHECK(cb_ds_plane_is_candidate(-1, 800u, 1280u) == 1);
    CHECK(cb_ds_plane_is_candidate(2, 800u, 1280u) == 0);
    CHECK(cb_ds_plane_is_candidate(2, 64u, 64u) == 0);
    CHECK(cb_ds_plane_is_candidate(1, 64u, 64u) == 0);
    CHECK(cb_ds_plane_is_candidate(0, 319u, 240u) == 0);
    CHECK(cb_ds_plane_is_candidate(1, 320u, 240u) == 1);
    CHECK(cb_ds_should_latch_plane(0u, 0u, 0u, 34u, 800u, 1280u) == 1);
    CHECK(cb_ds_should_latch_plane(34u, 800u, 1280u, 34u, 800u, 1280u) == 1);
    CHECK(cb_ds_should_latch_plane(34u, 800u, 1280u, 35u, 800u, 1280u) == 0);
    CHECK(cb_ds_should_latch_plane(34u, 800u, 1280u, 35u, 1280u, 1024u) == 1);

    // Overlay audio SHM handle filter (ACVA3 card0/dev0 playback 44100 Hz S32_LE 2ch only).
    CHECK(cb_aud_handle_matches_target(0, 0, CB_AUD_ALSA_STREAM_PLAYBACK,
                                       CB_AUD_ALSA_ACCESS_RW_INTER,
                                       CB_AUD_ALSA_FORMAT_S32_LE, 44100u, 2u) == 1);
    CHECK(cb_aud_handle_matches_target(0, 0, CB_AUD_ALSA_STREAM_PLAYBACK,
                                       CB_AUD_ALSA_ACCESS_RW_NONINTER,
                                       CB_AUD_ALSA_FORMAT_S32_LE, 44100u, 2u) == 1);
    CHECK(cb_aud_handle_matches_target(1, 0, CB_AUD_ALSA_STREAM_PLAYBACK,
                                       CB_AUD_ALSA_ACCESS_RW_INTER,
                                       CB_AUD_ALSA_FORMAT_S32_LE, 44100u, 2u) == 0);
    CHECK(cb_aud_handle_matches_target(0, 1, CB_AUD_ALSA_STREAM_PLAYBACK,
                                       CB_AUD_ALSA_ACCESS_RW_INTER,
                                       CB_AUD_ALSA_FORMAT_S32_LE, 44100u, 2u) == 0);
    CHECK(cb_aud_handle_matches_target(0, 0, CB_AUD_ALSA_STREAM_PLAYBACK,
                                       CB_AUD_ALSA_ACCESS_RW_INTER,
                                       CB_AUD_ALSA_FORMAT_S32_LE, 44100u, 30u) == 1);
    CHECK(cb_aud_handle_matches_target(0, 0, CB_AUD_ALSA_STREAM_PLAYBACK,
                                       CB_AUD_ALSA_ACCESS_RW_INTER,
                                       CB_AUD_ALSA_FORMAT_S32_LE, 44100u, 33u) == 0);
    CHECK(cb_aud_handle_matches_target(0, 0, CB_AUD_ALSA_STREAM_PLAYBACK,
                                       CB_AUD_ALSA_ACCESS_RW_INTER,
                                       CB_AUD_ALSA_FORMAT_S32_LE, 44100u, 1u) == 0);
    CHECK(cb_aud_handle_matches_target(0, 0, 1 /* CAPTURE */,
                                       CB_AUD_ALSA_ACCESS_RW_INTER,
                                       CB_AUD_ALSA_FORMAT_S32_LE, 44100u, 2u) == 0);
    CHECK(cb_aud_handle_matches_target(0, 0, CB_AUD_ALSA_STREAM_PLAYBACK,
                                       CB_AUD_ALSA_ACCESS_RW_INTER,
                                       2 /* S16_LE */, 44100u, 2u) == 0);
    CHECK(cb_aud_handle_matches_target(0, 0, CB_AUD_ALSA_STREAM_PLAYBACK,
                                       CB_AUD_ALSA_ACCESS_RW_INTER,
                                       CB_AUD_ALSA_FORMAT_S32_LE, 48000u, 2u) == 0);

    // Multi-channel interleaved mixing (30ch Live III USB-Audio): ch 0..1 mix, ch 2..29 intact.
    {
      ShmAudioOutput mc_shm(CB_AUD_SHM_PATH, true);
      mc_shm.initialize_shm();
      mc_shm.set_overlay_visible(true);
      CbAudioShmHeader* mh = mc_shm.header();
      std::int32_t* mring = mc_shm.ring_samples();
      mh->producer_hb_seq = 1u;
      mring[0] = 10000;
      mring[1] = 20000;
      mh->write_idx = 1u;
      CbAudConsumerState mdsp{};
      mdsp.env_q15 = CB_AUD_ENV_MAX;
      std::int32_t mc_in[30]{};
      std::int32_t mc_out[30]{};
      for (int c = 0; c < 30; ++c) mc_in[c] = (c + 1) * 100;
      CbAudCtrlSnap mctrl = cb_aud_capture_ctrl(mh);
      cb_aud_mix_and_step_ch(mring, &mctrl, &mdsp, &mh->read_idx,
                             mc_in, nullptr, nullptr, 1u, 30u,
                             mc_out, nullptr, nullptr, 1);
      CHECK(mc_out[0] == 10100 && mc_out[1] == 20200);
      bool rest_intact = true;
      for (int c = 2; c < 30; ++c) {
        if (mc_out[c] != (c + 1) * 100) rest_intact = false;
      }
      CHECK(rest_intact);
    }

    // Saturation clipping in int64_t mixer (zero signed overflow wraparound).
    CHECK(cb_aud_mix_sample_s32(INT32_MAX - 10, 100000, CB_AUD_ENV_MAX) == INT32_MAX);
    CHECK(cb_aud_mix_sample_s32(INT32_MIN + 10, -100000, CB_AUD_ENV_MAX) == INT32_MIN);
    CHECK(cb_aud_mix_sample_s32(1000, 2000, CB_AUD_ENV_MAX) == 3000);
    CHECK(cb_aud_mix_sample_s32(1000, 2000, 0u) == 1000);

    // ShmAudioOutput memory-mode lifecycle, wraparound, partial write, fade, underrun, heartbeat, and flush.
    ShmAudioOutput shm_audio(CB_AUD_SHM_PATH, true);
    CHECK(!shm_audio.open_preferred().ok());  // consumer_active == 0 must fail cleanly for silent fallback
    CbAudioShmHeader* ahdr = shm_audio.header();
    std::int32_t* aring = shm_audio.ring_samples();
    CHECK(ahdr != nullptr && aring != nullptr);
    ahdr->consumer_active = 1u;
    CHECK(shm_audio.open_preferred().ok());
    CHECK(shm_audio.active_device().sample_rate == 44100u);
    CHECK(shm_audio.active_device().channels == 2u);
    CHECK(shm_audio.active_device().format == "S32_LE");

    // uint32_t wraparound across UINT32_MAX and partial-write exact replay.
    const std::uint32_t wrap_base = UINT32_MAX - 10u;
    ahdr->read_idx = wrap_base;
    ahdr->write_idx = wrap_base;
    for (std::uint32_t i = 0; i < 64u; ++i) {
      const std::uint32_t idx = (wrap_base + i) & CB_AUD_RING_MASK;
      aring[idx * 2u] = 100000;
      aring[idx * 2u + 1u] = -100000;
    }
    ahdr->write_idx = wrap_base + 64u;
    CHECK(cb_aud_ring_used(ahdr->write_idx, ahdr->read_idx) == 64u);

    std::vector<std::int32_t> host_in(64u * 2u, 5000);
    std::vector<std::int32_t> mix_out(64u * 2u, 0);
    CbAudConsumerState dsp{};
    std::uint32_t sim_r = ahdr->read_idx;
    CbAudConsumerState sim = dsp;
    CbAudCtrlSnap ctrl = cb_aud_capture_ctrl(ahdr);
    cb_aud_mix_and_step(aring, &ctrl, &sim, &sim_r,
                        host_in.data(), nullptr, nullptr, 64u,
                        mix_out.data(), nullptr, nullptr, 1);
    CHECK(sim.env_q15 == CB_AUD_ENV_MAX);
    // Partial write of 19 frames must advance only 19 ring frames and matching env_q15.
    sim = dsp;
    sim_r = ahdr->read_idx;
    cb_aud_mix_and_step(aring, &ctrl, &sim, &sim_r,
                        nullptr, nullptr, nullptr, 19u,
                        nullptr, nullptr, nullptr, 0);
    dsp = sim;
    ahdr->read_idx = sim_r;
    CHECK(cb_aud_ring_used(ahdr->write_idx, ahdr->read_idx) == 45u);
    CHECK(dsp.env_q15 == 19u * CB_AUD_ENV_STEP);

    // Finish ramping to unity and trigger overlay_visible=0 fade-out (<= 64 frames).
    ctrl = cb_aud_capture_ctrl(ahdr);
    cb_aud_mix_and_step(aring, &ctrl, &dsp, &ahdr->read_idx,
                        host_in.data(), nullptr, nullptr, 45u,
                        mix_out.data(), nullptr, nullptr, 1);
    CHECK(dsp.env_q15 == CB_AUD_ENV_MAX);
    CHECK(cb_aud_ring_used(ahdr->write_idx, ahdr->read_idx) == 0u);
    // Push 100 queued frames, hide overlay -> fades smoothly to 0 without popping new ring frames.
    for (std::uint32_t i = 0; i < 100u; ++i) {
      const std::uint32_t idx = (ahdr->write_idx + i) & CB_AUD_RING_MASK;
      aring[idx * 2u] = 200000;
      aring[idx * 2u + 1u] = 200000;
    }
    ahdr->write_idx += 100u;
    ahdr->overlay_visible = 0u;
    ctrl = cb_aud_capture_ctrl(ahdr);
    cb_aud_mix_and_step(aring, &ctrl, &dsp, &ahdr->read_idx,
                        host_in.data(), nullptr, nullptr, 64u,
                        mix_out.data(), nullptr, nullptr, 1);
    CHECK(dsp.env_q15 == 0u);
    CHECK(cb_aud_ring_used(ahdr->write_idx, ahdr->read_idx) == 100u);

    // Seek flush clears queued frames immediately once env reaches 0.
    ahdr->overlay_visible = 1u;
    ahdr->flush_req_gen += 1u;
    ctrl = cb_aud_capture_ctrl(ahdr);
    int acked = cb_aud_mix_and_step(aring, &ctrl, &dsp, &ahdr->read_idx,
                                    host_in.data(), nullptr, nullptr, 32u,
                                    mix_out.data(), nullptr, nullptr, 1);
    CHECK(acked == 1);
    CHECK(ahdr->read_idx == ahdr->write_idx);

    // Mid-stream underrun requires >= CB_AUD_REARM_FRAMES (256) before unmuting.
    for (std::uint32_t i = 0; i < 64u; ++i) {
      const std::uint32_t idx = (ahdr->write_idx + i) & CB_AUD_RING_MASK;
      aring[idx * 2u] = 50000;
      aring[idx * 2u + 1u] = 50000;
    }
    ahdr->write_idx += 64u;
    ahdr->stream_active = 1u;
    ctrl = cb_aud_capture_ctrl(ahdr);
    std::vector<std::int32_t> host128(128u * 2u, 0), mix128(128u * 2u, 0);
    cb_aud_mix_and_step(aring, &ctrl, &dsp, &ahdr->read_idx,
                        host128.data(), nullptr, nullptr, 128u,
                        mix128.data(), nullptr, nullptr, 1);
    CHECK(dsp.in_underrun == 1u);
    CHECK(dsp.underrun_events == 1u);
    CHECK(dsp.env_q15 == 0u);
    for (std::uint32_t i = 0; i < 128u; ++i) {
      const std::uint32_t idx = (ahdr->write_idx + i) & CB_AUD_RING_MASK;
      aring[idx * 2u] = 50000;
      aring[idx * 2u + 1u] = 50000;
    }
    ahdr->write_idx += 128u;
    ctrl = cb_aud_capture_ctrl(ahdr);
    cb_aud_mix_and_step(aring, &ctrl, &dsp, &ahdr->read_idx,
                        host_in.data(), nullptr, nullptr, 64u,
                        mix_out.data(), nullptr, nullptr, 1);
    CHECK(dsp.env_q15 == 0u);  // Still < 256 queued -> holds mute cleanly
    ahdr->write_idx += 128u;   // Total >= 256 -> re-arms smoothly
    ctrl = cb_aud_capture_ctrl(ahdr);
    cb_aud_mix_and_step(aring, &ctrl, &dsp, &ahdr->read_idx,
                        host_in.data(), nullptr, nullptr, 64u,
                        mix_out.data(), nullptr, nullptr, 1);
    CHECK(dsp.in_underrun == 0u && dsp.env_q15 == CB_AUD_ENV_MAX);

    // Heartbeat expiry mutes cleanly even with buffered audio waiting.
    const std::uint32_t steps_hb = (CB_AUD_HB_TIMEOUT_FRAMES / 128u) + 2u;
    for (std::uint32_t s = 0; s < steps_hb; ++s) {
      ctrl = cb_aud_capture_ctrl(ahdr);
      cb_aud_mix_and_step(aring, &ctrl, &dsp, &ahdr->read_idx,
                          host128.data(), nullptr, nullptr, 128u,
                          mix128.data(), nullptr, nullptr, 1);
    }
    CHECK(dsp.hb_stale_frames >= CB_AUD_HB_TIMEOUT_FRAMES);
    CHECK(dsp.env_q15 == 0u);

    // ShmAudioOutput write_stereo_float + cancel_pending_write fast exit.
    ahdr->read_idx = ahdr->write_idx;
    StereoFloatBuffer sf;
    sf.sample_rate = 44100u;
    sf.left.assign(512u, 0.5f);
    sf.right.assign(512u, -0.5f);
    CHECK(shm_audio.write_stereo_float(sf, 1.0f).ok());
    CHECK(cb_aud_ring_used(ahdr->write_idx, ahdr->read_idx) == 512u);
    shm_audio.cancel_pending_write();
    CHECK(!shm_audio.write_stereo_float(sf, 1.0f).ok());
    shm_audio.close();
    shm_audio.shutdown_shm();

    // Warp / Key-Match decoupling & fractional BPM preservation.
    AudioMetadata fmeta;
    StereoFloatBuffer fbuf;
    fbuf.sample_rate = 44100u;
    fbuf.left.assign(44100u * 2u, 0.0f);
    fbuf.right.assign(44100u * 2u, 0.0f);
    SampleMusicalInfo minfo = BpmKeyAnalyzer::analyze("Loop_124.5bpm_Dm.wav", fmeta, fbuf);
    CHECK(std::abs(minfo.bpm - 124.5) < 0.001);
    SampleMusicalInfo fast_info = BpmKeyAnalyzer::analyze("Fast_215bpm.wav", fmeta, fbuf);
    CHECK(std::abs(fast_info.bpm - 215.0) < 0.001);

    LiveWarpParams lp_warp_off = compute_live_warp_params(minfo, false, true, 124.5, "C", 0.0);
    CHECK(!lp_warp_off.do_bpm && !lp_warp_off.do_pitch && lp_warp_off.semitone_shift == 0.0);

    LiveWarpParams lp_key_off = compute_live_warp_params(minfo, true, false, 124.5, "C", 0.0);
    CHECK(lp_key_off.do_bpm && !lp_key_off.do_pitch);
    CHECK(std::abs(lp_key_off.time_ratio - 1.0) < 0.0001 && lp_key_off.semitone_shift == 0.0);

    LiveWarpParams lp_key_on = compute_live_warp_params(minfo, true, true, 124.5, "C", 0.0);
    CHECK(lp_key_on.do_bpm && lp_key_on.do_pitch && std::abs(lp_key_on.semitone_shift - (-2.0)) < 0.001);

    // Signalsmith fractional in_pos & bypass->!bypass transition check.
    {
      auto out_null = create_audio_output();
      PreviewCache pcache(1024ull * 1024ull);
      PreviewPlayer pplayer(pcache, *out_null);
      FakeSource fsrc;
      fsrc.connect(SourceProfile{}, ConnectionCredentials{});
      Node wnode{"warp_loop_120bpm.wav", "warp_loop_120bpm.wav", "", NodeKind::File};
      // Use existing WAV fixture if present via LocalSource.
      fs::path fix_wav = fs::path(CRATEBRIDGE_FIXTURES_DIR) / "test_loop.wav";
      if (fs::exists(fix_wav)) {
        LocalSource lfix(fs::path(CRATEBRIDGE_FIXTURES_DIR).string(), "Fixtures");
        lfix.connect(SourceProfile{}, ConnectionCredentials{});
        WarpSettings ws;
        ws.bpm_warp_enabled = true;
        ws.pitch_warp_enabled = false;
        ws.target_bpm = 127.0;  // Non-integer ratio vs detected/default BPM
        ws.target_key = "C";
        Node fn{"test_loop.wav", "test_loop.wav", "", NodeKind::File};
        if (pplayer.load_and_prepare(lfix, fn, ws, 120.0, "C").ok()) {
          pplayer.play();
          CHECK(!pplayer.is_playing());
        }
      }
    }

    // TagStore: zero built-in starter presets; Favorites empty-tag hiding & '#' prefix; search; multi-MPC sync.
    TagStore tstore;
    CHECK(tstore.list_all_tags().empty());
    CHECK(tstore.list_non_empty_tag_folders().empty());

    // Loading legacy bundle with saved tags preserves them untouched while ignoring legacy presets_seeded.
    const std::string legacy_bundle = R"({
      "version": 1,
      "presets_seeded": true,
      "catalog": {
        "drums": { "name": "Drums", "active": true, "updated_ms": 100 }
      },
      "sources": {}
    })";
    auto leg_imp = tstore.import_bundle_json(legacy_bundle);
    CHECK(leg_imp.ok());
    CHECK(tstore.list_all_tags().size() == 1);
    CHECK(tstore.delete_tag("Drums", 200).ok());

    CHECK(tstore.create_tag("Synthwave", 400).ok());
    auto all_tags = tstore.list_all_tags();
    CHECK(std::any_of(all_tags.begin(), all_tags.end(),
                      [](const TagSummary& s) { return s.name == "Synthwave" && s.sample_count == 0; }));
    // Favorites VFS view hides empty tags and prefixes non-empty tag folders with single '#'.
    CHECK(tstore.list_non_empty_tag_folders().empty());
    {
      std::vector<std::string> used_fav;
      CHECK(cratebridge::vfs::make_unique_favorites_tag_folder("Kick", used_fav) == "#Kick");
      CHECK(cratebridge::vfs::make_unique_favorites_tag_folder("#808", used_fav) == "#808");
      CHECK(cratebridge::vfs::make_unique_favorites_tag_folder("##808", used_fav) == "#808");
      CHECK(cratebridge::vfs::make_unique_favorites_tag_folder("Deep House", used_fav) == "#Deep House");
      used_fav.push_back(cratebridge::vfs::make_unique_favorites_tag_folder("Trap/Bass", used_fav));
      CHECK(used_fav.back() == "#Trap_Bass");
      used_fav.push_back(cratebridge::vfs::make_unique_favorites_tag_folder("Trap:Bass", used_fav));
      CHECK(used_fav.back() == "#Trap_Bass_2");
    }

    const std::string src_a = tstore.resolve_or_register_source(
        TagStore::make_smb_source_key("nas-host", "Samples"), false,
        "nas-host", "Samples", "Samples", "", "store-1");
    CHECK(tstore.set_sample_tag(src_a, "Kicks/Kick01.wav", "Synthwave", true,
                                "Kick01.wav", false, 1024, 1700000000, 500).ok());
    CHECK(tstore.set_sample_tag(src_a, "Bass/Sub01.wav", "Bass", true,
                                "Sub01.wav", false, 2048, 1700000000, 501).ok());
    CHECK(tstore.set_sample_tag(src_a, "Bass/Bassline.wav", "FX", true,
                                "Bassline.wav", false, 2048, 1700000000, 502).ok());
    auto fav_folders = tstore.list_non_empty_tag_folders();
    CHECK(std::any_of(fav_folders.begin(), fav_folders.end(),
                      [](const TagFavoriteFolder& f) { return f.folder_name == "Synthwave" && f.samples.size() == 1; }));

    // Search: plain text matches filename + tags; #tag matches strictly assigned tag.
    CHECK(tstore.matches_search(src_a, "Bass/Sub01.wav", "Sub01.wav", "bass"));
    CHECK(tstore.matches_search(src_a, "Bass/Bassline.wav", "Bassline.wav", "bass"));
    CHECK(tstore.matches_search(src_a, "Bass/Sub01.wav", "Sub01.wav", "#bass"));
    CHECK(!tstore.matches_search(src_a, "Bass/Bassline.wav", "Bassline.wav", "#bass"));

    // Rename & delete preserve separate FavoriteEntry records.
    std::vector<FavoriteEntry> keep_favs;
    FavoriteEntry fav_keep;
    fav_keep.source_key = "smb:p1";
    fav_keep.node_id = "Kicks/Kick01.wav";
    fav_keep.name = "Kick01.wav";
    keep_favs.push_back(fav_keep);
    CHECK(tstore.rename_tag("Synthwave", "Retro", 600).ok());
    CHECK(tstore.sample_has_tag(src_a, "Kicks/Kick01.wav", "Retro"));
    CHECK(!tstore.sample_has_tag(src_a, "Kicks/Kick01.wav", "Synthwave"));
    CHECK(tstore.delete_tag("Retro", 700).ok());
    CHECK(!tstore.sample_has_tag(src_a, "Kicks/Kick01.wav", "Retro"));
    CHECK(keep_favs.size() == 1 && keep_favs[0].node_id == "Kicks/Kick01.wav");

    // Multi-MPC timestamp LWW & tombstone protection against stale offline sidecar + traversal guard.
    const std::string sidecar_stale = R"({
      "version": 1,
      "store_id": "store-1",
      "catalog": {
        "retro": { "name": "Retro", "active": true, "updated_ms": 650 }
      },
      "entries": {
        "Kicks/Kick01.wav": {
          "name": "Kick01.wav",
          "tags": {
            "retro": { "active": true, "updated_ms": 650 },
            "loops": { "active": true, "updated_ms": 900 }
          }
        },
        "../escape.wav": {
          "name": "escape.wav",
          "tags": { "loops": { "active": true, "updated_ms": 999 } }
        }
      }
    })";
    bool local_changed = false;
    auto mres = tstore.merge_sidecar_json(src_a, sidecar_stale, &local_changed);
    CHECK(mres.ok() && mres.value);  // Local deleted Retro @700 beats stale @650 -> remote needs update
    CHECK(local_changed);
    CHECK(!tstore.sample_has_tag(src_a, "Kicks/Kick01.wav", "Retro"));
    CHECK(tstore.sample_has_tag(src_a, "Kicks/Kick01.wav", "Loops"));

    // Web Companion tag CRUD, export / import (with paths_rejected), and peer sync.
    AppState w_src_state;
    w_src_state.tags = tstore;
    CredentialVault w_vault((tmp / "tvault").string(), (tmp / "tauto").string());
    WebCompanionServer w_src_srv(w_src_state, w_vault);
    WebApiResponse exp_resp = w_src_srv.handle_tags_export();
    CHECK(exp_resp.status == 200 && exp_resp.json.find("\"sources\"") != std::string::npos);

    AppState w_dst_state;
    w_dst_state.tags_path = (tmp / "dst-tags.json").string();
    WebCompanionServer w_dst_srv(w_dst_state, w_vault);
    bool web_tag_cb_fired = false;
    WebCallbacks wcbs;
    wcbs.on_tags_changed = [&]() { web_tag_cb_fired = true; };
    w_dst_srv.set_callbacks(std::move(wcbs));
    WebApiResponse imp_resp = w_dst_srv.handle_tags_import(exp_resp.json);
    CHECK(imp_resp.status == 200 && web_tag_cb_fired);
    CHECK(w_dst_state.tags.sample_has_tag(src_a, "Kicks/Kick01.wav", "Loops"));
    CHECK(w_dst_srv.handle_tags_import("{not json").status == 400);

    // Import paths_rejected + Web tag CRUD + peer sync.
    auto rej_imp = w_dst_srv.handle_tags_import(R"({
      "version": 1,
      "catalog": {},
      "sources": {
        "local:/tmp/d": {
          "is_local": true,
          "entries": { "../bad.wav": { "name": "bad.wav", "tags": {} } }
        }
      }
    })");
    CHECK(rej_imp.status == 200);
    CHECK(rej_imp.json.find("\"paths_rejected\":1") != std::string::npos);

    CHECK(w_dst_srv.handle_tags_create(R"({"name":"Ambient"})").status == 201);
    auto list_r = w_dst_srv.handle_tags_list();
    CHECK(list_r.status == 200 && list_r.json.find("\"Ambient\"") != std::string::npos);
    CHECK(w_dst_srv.handle_tags_rename(R"({"old_key":"ambient","new_name":"Pads"})").status == 200);
    CHECK(w_dst_srv.handle_tags_list().json.find("\"Pads\"") != std::string::npos);
    CHECK(w_dst_srv.handle_tags_delete(R"({"key":"pads"})").status == 200);
    CHECK(w_dst_srv.handle_tags_list().json.find("\"Pads\"") == std::string::npos);

    // Peer sync with injected fetcher & error cases.
    CHECK(w_dst_srv.handle_tags_sync_peer(R"({"peer":"bad host/etc"})").status == 400);
    w_dst_srv.set_peer_fetcher([&](const std::string& host, std::uint16_t port) {
      CHECK(host == "192.168.1.99" && port == 8765);
      return Result<std::string>::success(R"({
        "version": 1,
        "catalog": { "perc": { "name": "Perc", "active": true, "updated_ms": 1000 } },
        "sources": {}
      })");
    });
    auto peer_ok = w_dst_srv.handle_tags_sync_peer(R"({"peer":"http://192.168.1.99/"})");
    CHECK(peer_ok.status == 200);
    CHECK(w_dst_srv.handle_tags_list().json.find("\"Perc\"") != std::string::npos);
    w_dst_srv.set_peer_fetcher([](const std::string&, std::uint16_t) {
      return Result<std::string>::failure(Error::make(ErrorCode::Unreachable, "timeout"));
    });
    CHECK(w_dst_srv.handle_tags_sync_peer(R"({"peer":"192.168.1.99"})").status == 502);

    // Web Companion drives: list, browse, download, upload, traversal/read-only guards.
    {
      fs::path drv_rw = tmp / "drv_rw";
      fs::path drv_ro = tmp / "drv_ro";
      fs::create_directories(drv_rw / "Kicks");
      fs::create_directories(drv_ro);
      {
        std::ofstream f((drv_rw / "Kicks" / "Kick01.wav").string(), std::ios::binary);
        f << "RIFFTEST";
      }
      w_dst_srv.set_drive_discoverer([&]() {
        LocalDriveInfo u;
        u.label = "User";
        u.mount_path = drv_rw.string();
        u.volume_id = "user";
        u.present = true;
        u.read_only = false;
        u.has_space_info = true;
        u.free_bytes = 1024ull * 1024ull;
        u.total_bytes = 2048ull * 1024ull;

        LocalDriveInfo ro;
        ro.label = "BackupSD";
        ro.mount_path = drv_ro.string();
        ro.volume_id = "backupsd";
        ro.present = true;
        ro.read_only = true;
        return std::vector<LocalDriveInfo>{u, ro};
      });

      auto dlist = w_dst_srv.handle_list_drives();
      CHECK(dlist.status == 200);
      CHECK(dlist.json.find("\"id\":\"user\"") != std::string::npos);
      CHECK(dlist.json.find("\"BackupSD\"") != std::string::npos);
      CHECK(dlist.json.find(drv_rw.string()) == std::string::npos);  // Never leak raw mount path

      // Find opaque BackupSD id
      std::string ro_id;
      {
        auto bpos = dlist.json.find("\"BackupSD\"");
        CHECK(bpos != std::string::npos);
        auto ipos = dlist.json.rfind("\"id\":\"", bpos);
        CHECK(ipos != std::string::npos);
        auto s = ipos + 6;
        auto e = dlist.json.find('"', s);
        ro_id = dlist.json.substr(s, e - s);
        CHECK(!ro_id.empty());
      }

      auto br_root = w_dst_srv.handle_browse_drive("user", "");
      CHECK(br_root.status == 200 && br_root.json.find("\"Kicks\"") != std::string::npos);
      auto br_sub = w_dst_srv.handle_browse_drive("user", "Kicks");
      CHECK(br_sub.status == 200 && br_sub.json.find("\"Kick01.wav\"") != std::string::npos);
      CHECK(w_dst_srv.handle_browse_drive("user", "../outside").status == 400);
      CHECK(w_dst_srv.handle_browse_drive("nonexistent", "").status == 404);

      auto dl_ok = w_dst_srv.handle_download_drive_file("user", "Kicks/Kick01.wav");
      CHECK(dl_ok.status == 200 && dl_ok.body == "RIFFTEST" && dl_ok.filename == "Kick01.wav");
      CHECK(w_dst_srv.handle_download_drive_file("user", "Kicks").status == 400);
      CHECK(w_dst_srv.handle_download_drive_file("user", "../secret.txt").status == 400);
      CHECK(w_dst_srv.handle_download_drive_file("missing", "a.wav").status == 404);
      {
        fs::path outside_secret = tmp / "outside_secret.wav";
        {
          std::ofstream sf(outside_secret.string(), std::ios::binary);
          sf << "SECRET";
        }
        std::error_code sym_ec;
        fs::create_symlink(outside_secret, drv_rw / "escape.wav", sym_ec);
        if (!sym_ec) {
          auto br_sym = w_dst_srv.handle_browse_drive("user", "");
          CHECK(br_sym.json.find("escape.wav") == std::string::npos);
          CHECK(w_dst_srv.handle_download_drive_file("user", "escape.wav").status == 403);
        }
      }

      auto up_ok = w_dst_srv.handle_upload_drive_file("user", "Kicks", "Snare01.wav", "SNARE_BYTES");
      CHECK(up_ok.status == 201);
      CHECK(fs::exists(drv_rw / "Kicks" / "Snare01.wav"));
      CHECK(w_dst_srv.handle_upload_drive_file("user", "Kicks", "Snare01.wav", "DUP").status == 409);
      CHECK(w_dst_srv.handle_upload_drive_file(ro_id, "", "Test.wav", "DATA").status == 403);
      CHECK(w_dst_srv.handle_upload_drive_file("user", "Kicks", "../evil.wav", "X").status == 400);
      CHECK(w_dst_srv.handle_upload_drive_file("user", "Kicks", "bad/name.wav", "X").status == 400);
      CHECK(w_dst_srv.handle_upload_drive_file("user", "Kicks", "CON.wav", "X").status == 400);
      CHECK(w_dst_srv.handle_upload_drive_file("user", "Kicks", ".hidden", "X").status == 400);
      CHECK(w_dst_srv.handle_upload_drive_file("user", "../esc", "ok.wav", "X").status == 400);
      CHECK(w_dst_srv.handle_upload_drive_file("missing", "", "ok.wav", "X").status == 404);

      // Web Companion drives: move endpoint happy path + all safety guards.
      fs::create_directories(drv_rw / "Sorted");
      fs::create_directories(drv_rw / "ToMove");
      fs::create_directories(drv_rw / "Trash");
      fs::create_directories(drv_rw / "System Volume Information");
      {
        std::ofstream f1((drv_rw / "Kicks" / "Existing.wav").string(), std::ios::binary);
        f1 << "SRC_NEW";
        std::ofstream f2((drv_rw / "Sorted" / "Existing.wav").string(), std::ios::binary);
        f2 << "DST_OLD";
      }
      auto mv_ok = w_dst_srv.handle_move_drive_items(
          R"({"drive":"user","sources":["Kicks/Snare01.wav","ToMove"],"dest_dir":"Sorted"})");
      CHECK(mv_ok.status == 200);
      CHECK(fs::exists(drv_rw / "Sorted" / "Snare01.wav"));
      CHECK(!fs::exists(drv_rw / "Kicks" / "Snare01.wav"));
      CHECK(fs::exists(drv_rw / "Sorted" / "ToMove"));
      CHECK(!fs::exists(drv_rw / "ToMove"));

      CHECK(w_dst_srv.handle_move_drive_items(
                R"({"drive":"user","sources":["Kicks/Existing.wav"],"dest_dir":"Sorted"})")
                .status == 409);
      CHECK(w_dst_srv.handle_move_drive_items(
                R"({"drive":"user","sources":["Kicks/Existing.wav"],"dest_dir":"Sorted","overwrite":true})")
                .status == 200);
      CHECK(w_dst_srv.handle_move_drive_items(
                R"({"drive":"user","sources":["Sorted"],"dest_dir":"Sorted/ToMove"})")
                .status == 400);
      CHECK(w_dst_srv.handle_move_drive_items(
                R"({"drive":"user","sources":["Sorted/Snare01.wav"],"dest_dir":"Sorted"})")
                .status == 400);
      CHECK(w_dst_srv.handle_move_drive_items(
                R"({"drive":"user","sources":["../outside"],"dest_dir":"Sorted"})")
                .status == 400);
      CHECK(w_dst_srv.handle_move_drive_items(
                R"({"drive":")" + ro_id + R"(","sources":["a.wav"],"dest_dir":""})")
                .status == 403);
      CHECK(w_dst_srv.handle_move_drive_items(
                R"({"drive":"user","sources":["Trash"],"dest_dir":"Sorted"})")
                .status == 403);
      CHECK(w_dst_srv.handle_move_drive_items(
                R"({"drive":"user","sources":["System Volume Information"],"dest_dir":"Sorted"})")
                .status == 403);
      CHECK(w_dst_srv.handle_move_drive_items(
                R"({"drive":"user","sources":["Sorted/Snare01.wav"],"dest_dir":"Trash"})")
                .status == 403);

      // Screenshots virtual drive ("__screenshots__") & delete API checks.
      {
        AppState sh_state;
        CredentialVault sh_vault((tmp / "sh_vault.enc").string(), (tmp / "sh_auto").string());
        fs::path shots_root = tmp / "user_shots_root";
        fs::path sh_ro_drv = tmp / "sh_ro_drv";
        fs::create_directories(shots_root);
        fs::create_directories(sh_ro_drv);
        sh_state.settings.screenshot_dir = (shots_root / "CrateBridge" / "screenshots").string();
        WebCompanionServer sh_srv(sh_state, sh_vault);
        sh_srv.set_drive_discoverer([&]() -> std::vector<LocalDriveInfo> {
          return std::vector<LocalDriveInfo>{
              LocalDriveInfo{"User", shots_root.string(), "user", true, false, true, false, 0, 0},
              LocalDriveInfo{"SDCard", sh_ro_drv.string(), "sd", true, true, false, false, 0, 0},
          };
        });

        // Resolve helper checks: User drive preferred -> other writable -> /tmp fallback.
        CHECK(resolve_default_screenshots_dir({
                  LocalDriveInfo{"SD", sh_ro_drv.string(), "sd", true, false, false, false, 0, 0},
                  LocalDriveInfo{"User", shots_root.string(), "user", true, false, true, false, 0, 0},
              }) == (shots_root / "CrateBridge" / "screenshots").string());
        CHECK(resolve_default_screenshots_dir({
                  LocalDriveInfo{"RO", sh_ro_drv.string(), "ro", true, true, false, false, 0, 0},
              }) == "/tmp/cratebridge-screenshots");

        // Before first screenshot exists, __screenshots__ still lists cleanly with 0 entries.
        auto empty_sh = sh_srv.handle_browse_drive("__screenshots__", "");
        CHECK(empty_sh.status == 200);
        CHECK(empty_sh.json.find("\"entries\":[]") != std::string::npos);

        fs::create_directories(sh_state.settings.screenshot_dir);
        fs::create_directories(fs::path(sh_state.settings.screenshot_dir) / "SubNonEmpty");
        {
          std::ofstream p1((fs::path(sh_state.settings.screenshot_dir) / "shot-20261231-010203.png").string(),
                           std::ios::binary);
          p1 << "PNGDATA";
          std::ofstream p2((fs::path(sh_state.settings.screenshot_dir) / "SubNonEmpty" / "keep.png").string(),
                           std::ios::binary);
          p2 << "KEEP";
        }
        auto list_sh = sh_srv.handle_browse_drive("__screenshots__", "");
        CHECK(list_sh.status == 200 && list_sh.json.find("shot-20261231-010203.png") != std::string::npos);
        auto dl_sh = sh_srv.handle_download_drive_file("__screenshots__", "shot-20261231-010203.png");
        CHECK(dl_sh.status == 200 && dl_sh.body == "PNGDATA");

        // Delete safety guards + valid deletion on __screenshots__.
        CHECK(sh_srv.handle_delete_drive_items(R"({"drive":"__screenshots__","sources":["../escape"]})").status == 400);
        CHECK(sh_srv.handle_delete_drive_items(R"({"drive":"__screenshots__","sources":["SubNonEmpty"]})").status == 409);

        // Multi-file ZIP download endpoint for multi-select drag-out.
        auto zip_res = sh_srv.handle_download_drive_zip(
            "__screenshots__", {"shot-20261231-010203.png", "SubNonEmpty/keep.png"});
        CHECK(zip_res.status == 200);
        CHECK(zip_res.content_type == "application/zip");
        CHECK(zip_res.body.size() > 30 && zip_res.body[0] == 'P' && zip_res.body[1] == 'K');
        CHECK(zip_res.body.find("shot-20261231-010203.png") != std::string::npos);
        CHECK(zip_res.body.find("keep.png") != std::string::npos);
        CHECK(sh_srv.handle_download_drive_zip("__screenshots__", {"../escape"}).status == 400);

        auto del_ok = sh_srv.handle_delete_drive_items(
            R"({"drive":"__screenshots__","sources":["shot-20261231-010203.png"]})");
        CHECK(del_ok.status == 200);
        CHECK(!fs::exists(fs::path(sh_state.settings.screenshot_dir) / "shot-20261231-010203.png"));
      }

      // HTML verification: Drives appear above Mounts, move/delete/zip APIs wired, zero inline onclick=", zero inline <audio>.
      std::string html = WebCompanionServer::render_html_page(w_dst_state);
      auto p_drv = html.find("id:\"driveNavList\"");
      auto p_mnt = html.find("\"data-tab\":\"mounts\"");
      CHECK(p_drv != std::string::npos && p_mnt != std::string::npos && p_drv < p_mnt);
      CHECK(html.find("/api/drives/move") != std::string::npos);
      CHECK(html.find("/api/drives/delete") != std::string::npos);
      CHECK(html.find("/api/drives/download-zip") != std::string::npos);
      CHECK(html.find("\"data-tab\":\"screenshots\"") != std::string::npos);
      CHECK(html.find("browseBreadcrumbs") != std::string::npos);
      CHECK(html.find("browseDropzone") != std::string::npos);
      CHECK(html.find("entry-ico") != std::string::npos);
      CHECK(html.find("DownloadURL") != std::string::npos);
      CHECK(html.find("Back") != std::string::npos);
      CHECK(html.find("check-col") == std::string::npos);
      CHECK(html.find("dir-pill") == std::string::npos);
      CHECK(html.find("onclick=\"") == std::string::npos);
      CHECK(html.find("<audio") == std::string::npos);
    }

    // preview_volume & screenshot_dir persistence round-trip + AppUi navigation stopping active preview.
    {
      AppSettings vs;
      vs.preview_volume = 0.64f;
      vs.screenshot_dir = "/storage/CrateBridge/screenshots";
      vs.warp.target_key = "";
      std::string vp = (tmp / "vol-settings.json").string();
      CHECK(vs.save_to_file(vp).ok());
      auto loaded_vs = AppSettings::load_from_file(vp);
      CHECK(loaded_vs.ok());
      CHECK(std::fabs(loaded_vs.value.preview_volume - 0.64f) < 0.001f);
      CHECK(loaded_vs.value.screenshot_dir == "/storage/CrateBridge/screenshots");
      CHECK(loaded_vs.value.warp.target_key == "C");

      AppState vstate;
      vstate.settings = loaded_vs.value;
      vstate.settings_path = vp;
      vstate.tags_path = (tmp / "vol-tags.json").string();
      fs::path vdrv = tmp / "vol_drv";
      fs::create_directories(vdrv / "Sub");
      fs::path fix_wav = fs::path(CRATEBRIDGE_FIXTURES_DIR) / "test_loop.wav";
      if (fs::exists(fix_wav)) {
        fs::copy_file(fix_wav, vdrv / "test_loop.wav");
      } else {
        std::ofstream wf((vdrv / "test_loop.wav").string(), std::ios::binary);
        wf << "RIFF";
        wf << std::string(40, '\0');
      }
      PreviewCache vcache(256 * 1024);
      auto vout = create_audio_output();
      PreviewPlayer vplayer(vcache, *vout);
      AppServices vsvc;
      vsvc.player = &vplayer;
      AppUi vui(vstate, vsvc);
      CHECK(vui.initialize(1280, 800));
      CHECK(std::fabs(vui.preview_volume() - 0.64f) < 0.001f);
      vui.open_local_drive(vdrv.string(), "Local: VolTest");
      for (int i = 0; i < 20; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        vui.tick(10);
      }
      vui.handle_control_event(MappedEvent{ControlAction::AdjustPreviewVol, 10, false});
      float modified_vol = vui.preview_volume();
      CHECK(modified_vol > 0.65f);
      vui.handle_control_event(MappedEvent{ControlAction::ScrollList, 1, false});
      vui.handle_control_event(MappedEvent{ControlAction::ScrollList, 1, false});
      vui.trigger_preview_play_stop();
      CHECK(vui.is_playback_or_loading());
      vui.navigate_to_dir("Sub");
      CHECK(!vui.is_playback_or_loading());
      CHECK(vui.loaded_waveform_node_id().empty());
      vui.shutdown();

      auto reloaded_vs = AppSettings::load_from_file(vp);
      CHECK(reloaded_vs.ok() &&
            std::fabs(reloaded_vs.value.preview_volume - modified_vol) < 0.002f);
    }

    // AppUi: mount browse folder position survives switching to Tags tab and back.
    AppState nav_state;
    nav_state.settings_path = (tmp / "nav-settings.json").string();
    nav_state.tags_path = (tmp / "nav-tags.json").string();
    fs::path nav_drv = tmp / "nav_drive";
    fs::create_directories(nav_drv / "Drums" / "Kicks");
    AppUi nav_ui(nav_state);
    CHECK(nav_ui.initialize(1280, 800));
    nav_ui.open_local_drive(nav_drv.string(), "Local: Test");
    nav_ui.navigate_to_dir("Drums/Kicks");
    CHECK(nav_ui.current_dir_id() == "Drums/Kicks");
    nav_ui.select_tags_view();
    CHECK(nav_ui.current_dir_id().empty());
    nav_ui.open_local_drive(nav_drv.string(), "Local: Test");
    CHECK(nav_ui.current_dir_id() == "Drums/Kicks");
    nav_ui.shutdown();

    // Detected key readout formatting ("--" when missing or low confidence).
    {
      SampleMusicalInfo empty_info{};
      CHECK(AppUi::format_detected_key_readout(empty_info, false) == "--");
      CHECK(AppUi::format_detected_key_readout(empty_info, true) == "--");
      SampleMusicalInfo low_info{};
      low_info.key = "F#m";
      low_info.key_confidence = 0.25f;
      CHECK(AppUi::format_detected_key_readout(low_info, true) == "--");
      SampleMusicalInfo good_info{};
      good_info.key = "F#m";
      good_info.key_confidence = 0.85f;
      CHECK(AppUi::format_detected_key_readout(good_info, true) == "F#m");
      CHECK(AppUi::format_detected_key_readout(good_info, false) == "--");
    }

    // Vol persistence flushes immediately on overlay force_exit() and tick_hidden().
    {
      AppState ov_state;
      ov_state.settings_path = (tmp / "ov-vol-settings.json").string();
      ov_state.tags_path = (tmp / "ov-vol-tags.json").string();
      AppUi ov_ui(ov_state);
      CHECK(ov_ui.initialize(1280, 800));
      ov_ui.set_overlay_mode(true);
      CHECK(ov_ui.detected_key_readout() == "--");
      ov_ui.handle_control_event(MappedEvent{ControlAction::AdjustPreviewVol, 12, false});
      float expected_vol = ov_ui.preview_volume();
      ov_ui.force_exit();
      CHECK(ov_ui.hide_requested());
      auto loaded_ov = AppSettings::load_from_file(ov_state.settings_path);
      CHECK(loaded_ov.ok());
      CHECK(std::fabs(loaded_ov.value.preview_volume - expected_vol) < 0.002f);

      ov_ui.clear_hide_request();
      ov_ui.handle_control_event(MappedEvent{ControlAction::AdjustPreviewVol, -10, false});
      float expected_vol2 = ov_ui.preview_volume();
      ov_ui.tick_hidden();
      auto loaded_ov2 = AppSettings::load_from_file(ov_state.settings_path);
      CHECK(loaded_ov2.ok());
      CHECK(std::fabs(loaded_ov2.value.preview_volume - expected_vol2) < 0.002f);
      ov_ui.shutdown();
    }

    // Full Level (116) intercept/strip, passive non-pad monitoring, and CRATEBRIDGE_EXIT_NOTES.
    {
      CbDsMidiState ds{};
      CbDsExitNotes exit_notes{};
      exit_notes.notes[0] = 66u;
      exit_notes.count = 1u;
      std::uint8_t pass[64]{};
      std::uint8_t fwd[64]{};
      std::size_t pass_len = 0, fwd_len = 0, stripped = 0;
      int exit_req = 0;

      // Full Level note 39 (0x27, inside 36..51 pad range) MUST be intercepted before pads,
      // and BOTH press & release swallowed from MPC while forwarding press to CrateBridge.
      const std::uint8_t full_level[3] = {0x90u, 39u, 127u};
      cb_ds_midi_filter_ex(&ds, 1, &exit_notes, full_level, sizeof(full_level),
                           pass, sizeof(pass), &pass_len,
                           fwd, sizeof(fwd), &fwd_len,
                           &exit_req, &stripped);
      CHECK(pass_len == 0);
      CHECK(stripped == 3);
      CHECK(fwd_len == 3 && fwd[1] == 39u);
      CHECK(exit_req == 0);

      pass_len = fwd_len = stripped = 0;
      const std::uint8_t full_level_rel[3] = {0x80u, 39u, 0u};
      cb_ds_midi_filter_ex(&ds, 1, &exit_notes, full_level_rel, sizeof(full_level_rel),
                           pass, sizeof(pass), &pass_len,
                           fwd, sizeof(fwd), &fwd_len,
                           &exit_req, &stripped);
      CHECK(pass_len == 0 && stripped == 3);

      // Hardware Play (82), Stop (81), and Q-Link/Edit (0): press+release swallowed, press forwarded.
      for (std::uint8_t mapped_n : {std::uint8_t(82u), std::uint8_t(81u), std::uint8_t(0u)}) {
        pass_len = fwd_len = stripped = 0;
        const std::uint8_t p_msg[3] = {0x90u, mapped_n, 127u};
        cb_ds_midi_filter_ex(&ds, 1, &exit_notes, p_msg, sizeof(p_msg),
                             pass, sizeof(pass), &pass_len,
                             fwd, sizeof(fwd), &fwd_len,
                             &exit_req, &stripped);
        CHECK(pass_len == 0 && stripped == 3 && fwd_len == 3 && fwd[1] == mapped_n);
        pass_len = fwd_len = stripped = 0;
        const std::uint8_t r_msg[3] = {0x90u, mapped_n, 0u};
        cb_ds_midi_filter_ex(&ds, 1, &exit_notes, r_msg, sizeof(r_msg),
                             pass, sizeof(pass), &pass_len,
                             fwd, sizeof(fwd), &fwd_len,
                             &exit_req, &stripped);
        CHECK(pass_len == 0 && stripped == 3);
      }

      // Unmapped non-pad Note On passed to MPC AND passively mirrored to CrateBridge.
      pass_len = fwd_len = stripped = 0;
      const std::uint8_t non_pad[3] = {0x90u, 77u, 127u};
      cb_ds_midi_filter_ex(&ds, 1, &exit_notes, non_pad, sizeof(non_pad),
                           pass, sizeof(pass), &pass_len,
                           fwd, sizeof(fwd), &fwd_len,
                           &exit_req, &stripped);
      CHECK(pass_len == 3 && pass[1] == 77u);
      CHECK(stripped == 0);
      CHECK(fwd_len == 3 && fwd[1] == 77u);

      // Pad Note On passed to MPC and NOT mirrored to CrateBridge.
      pass_len = fwd_len = stripped = 0;
      const std::uint8_t pad_hit[3] = {0x90u, 36u, 127u};
      cb_ds_midi_filter_ex(&ds, 1, &exit_notes, pad_hit, sizeof(pad_hit),
                           pass, sizeof(pass), &pass_len,
                           fwd, sizeof(fwd), &fwd_len,
                           &exit_req, &stripped);
      CHECK(pass_len == 2 && pass[0] == 36u && pass[1] == 127u);
      CHECK(fwd_len == 0);

      // Configured exit note (e.g. 66) sets exit_requested=1 and is stripped (press & release).
      pass_len = fwd_len = stripped = 0;
      exit_req = 0;
      const std::uint8_t exit_hit[3] = {0x90u, 66u, 127u};
      cb_ds_midi_filter_ex(&ds, 1, &exit_notes, exit_hit, sizeof(exit_hit),
                           pass, sizeof(pass), &pass_len,
                           fwd, sizeof(fwd), &fwd_len,
                           &exit_req, &stripped);
      CHECK(pass_len == 0 && stripped == 3 && exit_req == 1);
      pass_len = fwd_len = stripped = 0;
      exit_req = 0;
      const std::uint8_t exit_rel[3] = {0x80u, 66u, 0u};
      cb_ds_midi_filter_ex(&ds, 1, &exit_notes, exit_rel, sizeof(exit_rel),
                           pass, sizeof(pass), &pass_len,
                           fwd, sizeof(fwd), &fwd_len,
                           &exit_req, &stripped);
      CHECK(pass_len == 0 && stripped == 3 && exit_req == 0);

      RawMidiInput midi;
      auto fl_evs = midi.feed_bytes_from("hw:1,0,1", full_level, sizeof(full_level));
      CHECK(fl_evs.size() == 1 && fl_evs[0].action == ControlAction::TakeScreenshot);
      const std::uint8_t play_msg[3] = {0x90u, 82u, 127u};
      const std::uint8_t stop_msg[3] = {0x90u, 81u, 127u};
      const std::uint8_t qlink_msg[3] = {0x90u, 0u, 127u};
      auto pl_evs = midi.feed_bytes_from("hw:1,0,1", play_msg, sizeof(play_msg));
      auto st_evs = midi.feed_bytes_from("hw:1,0,1", stop_msg, sizeof(stop_msg));
      auto ql_evs = midi.feed_bytes_from("hw:1,0,1", qlink_msg, sizeof(qlink_msg));
      CHECK(pl_evs.size() == 1 && pl_evs[0].action == ControlAction::PlayAudition);
      CHECK(st_evs.size() == 1 && st_evs[0].action == ControlAction::StopAudition);
      CHECK(ql_evs.size() == 1 && ql_evs[0].action == ControlAction::ToggleQLinkBank);
      auto np_evs = midi.feed_bytes_from("hw:1,0,1", non_pad, sizeof(non_pad));
      CHECK(np_evs.empty());
      auto unmapped = midi.recent_unmapped(4);
      CHECK(!unmapped.empty() && unmapped.back().find("note=77 (0x4D) vel=127") != std::string::npos);
      CHECK(ControlMap::map(HardwareControlId::MenuButton, 1, false).action ==
            ControlAction::ExitOverlay);
    }

    // Part 1 extra checks: exit-note defaults, passive CC/PC/noteOff/SysEx, key chroma (Dm/Em),
    // time formatting, and Tags session persistence.
    {
      CbDsExitNotes ex_def{};
      cb_ds_parse_exit_notes(nullptr, &ex_def);
      CHECK(ex_def.count == 2 && ex_def.notes[0] == 52u && ex_def.notes[1] == 123u);
      {
        CbDsMidiState ds_l3{};
        std::uint8_t p[16]{}, f[16]{};
        std::size_t plen = 0, flen = 0, strp = 0;
        int exr = 0;
        const std::uint8_t menu_l3[6] = {0x90u, 123u, 127u, 0x80u, 123u, 0u};
        cb_ds_midi_filter_ex(&ds_l3, 1, &ex_def, menu_l3, sizeof(menu_l3),
                             p, sizeof(p), &plen, f, sizeof(f), &flen, &exr, &strp);
        CHECK(exr == 1 && plen == 0 && strp == 6);
        RawMidiInput r_l3;
        auto mevs = r_l3.feed_bytes_from("private", menu_l3, 3u);
        CHECK(mevs.size() == 1 && mevs[0].action == ControlAction::ExitOverlay);
        const std::uint8_t rel_111[3] = {0x80u, 111u, 0u};
        CHECK(r_l3.feed_bytes_from("private", rel_111, sizeof(rel_111)).empty());
        CHECK(r_l3.recent_unmapped(4).empty());
      }
      CbDsExitNotes ex_none{};
      cb_ds_parse_exit_notes("none", &ex_none);
      CHECK(ex_none.count == 0);
      CbDsExitNotes ex_custom{};
      cb_ds_parse_exit_notes("70,88", &ex_custom);
      CHECK(ex_custom.count == 2 && ex_custom.notes[0] == 70u && ex_custom.notes[1] == 88u);

      CbDsMidiState ds2{};
      std::uint8_t pass[64]{};
      std::uint8_t fwd[64]{};
      std::size_t pass_len = 0, fwd_len = 0, stripped = 0;
      int exit_req = 0;
      const std::uint8_t msgs[] = {
          0x80u, 77u, 0u,             // Note Off (non-pad)
          0xB0u, 55u, 42u,            // Unmapped CC
          0xC0u, 12u,                 // Program Change
          0xF0u, 0x7Eu, 0x7Fu, 0x06u, 0x01u, 0xF7u,  // Short SysEx
      };
      cb_ds_midi_filter_ex(&ds2, 1, &ex_none, msgs, sizeof(msgs),
                           pass, sizeof(pass), &pass_len,
                           fwd, sizeof(fwd), &fwd_len,
                           &exit_req, &stripped);
      CHECK(pass_len == sizeof(msgs));
      CHECK(stripped == 0);
      CHECK(fwd_len == sizeof(msgs));

      RawMidiInput midi2;
      auto r1 = midi2.feed_bytes_from("hw:1,0,1", msgs, sizeof(msgs));
      CHECK(r1.empty());
      auto logs2 = midi2.recent_unmapped(8);
      CHECK(logs2.size() >= 3);

      // Synthesized D-minor & E-minor loops detect cleanly as Dm and Em.
      auto synth_chord = [](double f1, double f2, double f3, double dur_s) {
        StereoFloatBuffer b;
        b.sample_rate = 44100;
        std::size_t n = static_cast<std::size_t>(dur_s * 44100.0);
        b.left.resize(n);
        b.right.resize(n);
        const double two_pi = 6.283185307179586;
        for (std::size_t i = 0; i < n; ++i) {
          double t = static_cast<double>(i) / 44100.0;
          float s = static_cast<float>(
              0.25 * std::sin(two_pi * f1 * t) +
              0.22 * std::sin(two_pi * f2 * t) +
              0.20 * std::sin(two_pi * f3 * t));
          b.left[i] = s;
          b.right[i] = s;
        }
        return b;
      };
      AudioMetadata dm_meta{};
      dm_meta.sample_rate = 44100;
      dm_meta.duration_sec = 4.0;
      auto dm_buf = synth_chord(146.83, 174.61, 220.00, 4.0);  // D3, F3, A3
      auto dm_info = BpmKeyAnalyzer::analyze("chord_loop_01.wav", dm_meta, dm_buf);
      CHECK(dm_info.key == "Dm");

      auto em_buf = synth_chord(164.81, 196.00, 246.94, 4.0);  // E3, G3, B3
      auto em_info = BpmKeyAnalyzer::analyze("chord_loop_02.wav", dm_meta, em_buf);
      CHECK(em_info.key == "Em");

      CHECK(AppUi::format_time_ms(65.0) == "1:05");
      CHECK(AppUi::format_time_msd(4.24) == "0:04.2");

      // Post-BPM & ALL-CAPS filename key parser checks via BpmKeyAnalyzer::analyze().
      {
        auto fname_key = [](const char* fname) -> std::string {
          return BpmKeyAnalyzer::analyze(fname, AudioMetadata{}, StereoFloatBuffer{}).key;
        };
        CHECK(fname_key("01_BBL_MELODY_PIANO_76 BPM_C#_VINTAGE_WAV.wav") == "C#");
        CHECK(fname_key("01_BBL_SYNTH_76 BPM_EM_LOOP.wav") == "Em");
        CHECK(fname_key("76 BPM_FM_CHORD.wav") == "Fm");
        CHECK(fname_key("83_BPM_DM_ARP.wav") == "Dm");
        CHECK(fname_key("83 BPM_CM_BASS.wav") == "Cm");
        CHECK(fname_key("91_BPM_AM_KEYS.wav") == "Am");
        CHECK(fname_key("VINTAGE_AM_CHORD.wav") == "Am");
        CHECK(fname_key("DARK_C#M_PAD.wav") == "C#m");
        CHECK(fname_key("Amp_Loop.wav").empty());
        CHECK(fname_key("AMP_LOOP.wav").empty());
      }

      // Tags session restore: remembers open tag folder and selected row across restart.
      AppState ts_state;
      ts_state.settings_path = (tmp / "tag-sess-settings.json").string();
      ts_state.tags_path = (tmp / "tag-sess-tags.json").string();
      CHECK(ts_state.tags.create_tag("Break").ok());
      CHECK(ts_state.tags.set_sample_tag("local:u", "a.wav", "Break", true, "a.wav", false, 100, 1).ok());
      CHECK(ts_state.tags.set_sample_tag("local:u", "b.wav", "Break", true, "b.wav", false, 100, 1).ok());
      AppUi ts_ui(ts_state);
      CHECK(ts_ui.initialize(1280, 800));
      ts_ui.select_tags_view();
      ts_ui.handle_control_event(MappedEvent{ControlAction::ScrollList, 1, false});
      ts_ui.open_selected();  // opens Break folder
      CHECK(ts_ui.current_dir_id() == "Break");
      ts_ui.handle_control_event(MappedEvent{ControlAction::ScrollList, 1, false});
      ts_ui.handle_control_event(MappedEvent{ControlAction::ScrollList, 1, false});
      ts_ui.shutdown();

      auto reloaded_ts = AppSettings::load_from_file(ts_state.settings_path);
      CHECK(reloaded_ts.ok());
      AppState ts_state2;
      ts_state2.settings = reloaded_ts.value;
      ts_state2.settings_path = ts_state.settings_path;
      ts_state2.tags = ts_state.tags;
      ts_state2.tags_path = ts_state.tags_path;
      AppUi ts_ui2(ts_state2);
      CHECK(ts_ui2.initialize(1280, 800));
      ts_ui2.select_tags_view();
      CHECK(ts_ui2.current_dir_id() == "Break");
      ts_ui2.shutdown();
    }

    // Part 2 Stem Separation backend + pipeline + model manager + Bank 2 UI tests.
    {
      // 1) 24-bit WAV encoding, atomic write, and non-clobbering _2.wav suffix.
      StereoFloatBuffer wav_buf;
      wav_buf.sample_rate = 44100;
      wav_buf.left.resize(4410, 0.25f);
      wav_buf.right.resize(4410, -0.25f);
      fs::path exp_dir = tmp / "stems_export";
      fs::create_directories(exp_dir);
      std::string fn1 = compute_unique_stem_filename(exp_dir.string(), "My Loop", "Vocals");
      CHECK(fn1 == "My Loop_Vocals.wav");
      CHECK(write_wav_24bit_pcm_atomic((exp_dir / fn1).string(), wav_buf).ok());
      std::string fn2 = compute_unique_stem_filename(exp_dir.string(), "My Loop", "Vocals");
      CHECK(fn2 == "My Loop_Vocals_2.wav");

      std::ifstream wifs((exp_dir / fn1).string(), std::ios::binary);
      std::vector<std::uint8_t> wbytes((std::istreambuf_iterator<char>(wifs)),
                                       std::istreambuf_iterator<char>());
      AudioMetadata dec_meta{};
      auto dec_back = AudioDecoder::decode(wbytes, &dec_meta);
      CHECK(dec_back.ok());
      CHECK(dec_meta.sample_rate == 44100);
      CHECK(dec_meta.bit_depth == 24);
      CHECK(dec_back.value.frames() == 4410);

      // 2) Fast DSP separator preserves exact complement & supports cancellation.
      StereoFloatBuffer mix;
      mix.sample_rate = 44100;
      mix.left.resize(22050);
      mix.right.resize(22050);
      for (std::size_t i = 0; i < 22050; ++i) {
        double t = static_cast<double>(i) / 44100.0;
        float center = static_cast<float>(0.4 * std::sin(2.0 * 3.14159265 * 440.0 * t));
        float side = static_cast<float>(0.3 * std::sin(2.0 * 3.14159265 * 220.0 * t));
        mix.left[i] = center + side;
        mix.right[i] = center - side;
      }
      auto dsp_res = separate_fast_dsp(mix);
      CHECK(dsp_res.ok() && dsp_res.value.stems.size() == 2);
      CHECK(dsp_res.value.stems[0].label == "Vocals");
      CHECK(dsp_res.value.stems[1].label == "Inst");
      double max_err = 0.0;
      for (std::size_t i = 0; i < mix.frames(); ++i) {
        double dl = std::abs((dsp_res.value.stems[0].audio.left[i] +
                              dsp_res.value.stems[1].audio.left[i]) - mix.left[i]);
        max_err = std::max(max_err, dl);
      }
      CHECK(max_err < 1e-4);

      auto dsp_cancel = separate_fast_dsp(mix, [](float, const std::string&) { return false; });
      CHECK(!dsp_cancel.ok() && dsp_cancel.error.code == ErrorCode::Cancelled);

      // 3) Waveform range helper + StemPipeline trim/cache/bake/sweep.
      auto range_peaks = compute_waveform_peaks_range(mix, 2000, 8000, 32);
      CHECK(range_peaks.size() == 32);

      auto trimmed = StemPipeline::trim_stereo_range(mix, 0.2, 0.8, 0.003);
      CHECK(trimmed.ok() && trimmed.value.frames() < mix.frames());
      CHECK(std::abs(trimmed.value.left.front()) < 0.05f);

      StemBakeSettings bake_cfg;
      bake_cfg.warp.bpm_warp_enabled = true;
      bake_cfg.warp.target_bpm = 132.0;
      bake_cfg.source_info.bpm = 120.0;
      bake_cfg.source_info.bpm_confidence = 0.9f;
      bake_cfg.source_info.key = "Dm";
      bake_cfg.source_info.key_confidence = 0.9f;
      bake_cfg.warp.pitch_warp_enabled = true;
      bake_cfg.warp.target_key = "C";

      auto cat = StemModelManager::builtin_catalog();
      const auto* dsp_spec = StemModelManager::find_spec(cat, "fast_dsp");
      CHECK(dsp_spec != nullptr);
      fs::path tmp_stems_root = tmp / "stems_tmp_root";
      auto pipe_res = StemPipeline::run_separation(
          mix, 0.1, 0.9, *dsp_spec, "", bake_cfg, tmp_stems_root.string());
      CHECK(pipe_res.ok() && pipe_res.value.stems.size() == 2);
      CHECK(!pipe_res.value.stems[0].peaks.empty());
      pipe_res.value.stems[0].saved = true;

      bake_cfg.warp.target_bpm = 140.0;
      CHECK(StemPipeline::rebake_staged(pipe_res.value.stems, bake_cfg).ok());
      CHECK(!pipe_res.value.stems[0].saved);
      StemPipeline::cleanup_session_dir(pipe_res.value.session_dir);
      CHECK(!fs::exists(pipe_res.value.session_dir));

      // 4) PreviewPlayer [S, E] region clamp + memory buffer playback.
      PreviewCache pcache(1024 * 1024);
      auto pout = create_audio_output();
      PreviewPlayer pplayer(pcache, *pout);
      CHECK(pplayer.load_memory_buffer("stem_mem", mix, bake_cfg.source_info, WarpSettings{}).ok());
      pplayer.set_playback_region_ratios(0.25, 0.75);
      auto reg = pplayer.playback_region_ratios();
      CHECK(std::abs(reg.first - 0.25) < 0.001 && std::abs(reg.second - 0.75) < 0.001);

      // 5) ModelManager offline scan + SHA-256 verified mock download + mismatch + delete.
      fs::path drv_a = tmp / "drv_models";
      fs::create_directories(drv_a / "CrateBridge" / "models");
      LocalDriveInfo drv_info{"USB", drv_a.string(), "", true, false, false, true,
                              1024ull * 1024ull * 1024ull, 2ull * 1024ull * 1024ull * 1024ull};
      {
        std::ofstream mf((drv_a / "CrateBridge" / "models" / "2stem.onnx").string(), std::ios::binary);
        mf << "dummy-onnx-weights";
      }
      auto scanned = StemModelManager::scan_models(cat, {drv_info});
      bool found_2stem = false;
      for (const auto& s : scanned) {
        if (s.spec.id == "2stem") {
          found_2stem = s.installed && s.disk_bytes == 18u;
        }
      }
      CHECK(found_2stem);

      StemModelSpec dl_spec{};
      dl_spec.id = "htdemucs";
      dl_spec.filename = "htdemucs.onnx";
      dl_spec.download_url =
          "https://github.com/Cosmo-K-444/CrateBridge/releases/download/models-v1/htdemucs.onnx";
      dl_spec.backend = StemBackendKind::Onnx;
      dl_spec.approx_bytes = 12;
      const std::string payload = "hello-weights";
      dl_spec.expected_sha256 = sha256_bytes_hex(payload.data(), payload.size());
      std::atomic<bool> dl_cancel{false};
      std::string inst_path;
      auto mock_ok = StemModelManager::download_model(
          dl_spec, {drv_info}, dl_cancel, nullptr, &inst_path,
          [&](const std::string&, const std::string& part, std::atomic<bool>&,
              ModelDownloadProgressCb cb) {
            std::ofstream ofs(part, std::ios::binary);
            ofs << payload;
            if (cb) cb(payload.size(), payload.size());
            return Error::success();
          });
      CHECK(mock_ok.ok() && fs::exists(inst_path));
      CHECK(StemModelManager::delete_model(dl_spec, {drv_info}).ok());
      CHECK(!fs::exists(inst_path));

      // Untrusted download URL outside Cosmo-K-444/CrateBridge/releases/download/ must be rejected.
      StemModelSpec bad_url_spec = dl_spec;
      bad_url_spec.download_url = "https://example.invalid/htdemucs.onnx";
      CHECK(!StemModelManager::download_model(
                 bad_url_spec, {drv_info}, dl_cancel, nullptr, nullptr,
                 [&](const std::string&, const std::string&, std::atomic<bool>&,
                     ModelDownloadProgressCb) { return Error::success(); })
                 .ok());

      dl_spec.expected_sha256 = std::string(64, '0');
      auto mock_bad = StemModelManager::download_model(
          dl_spec, {drv_info}, dl_cancel, nullptr, nullptr,
          [&](const std::string&, const std::string& part, std::atomic<bool>&,
              ModelDownloadProgressCb) {
            std::ofstream ofs(part, std::ios::binary);
            ofs << payload;
            return Error::success();
          });
      CHECK(!mock_bad.ok());
      CHECK(!fs::exists(drv_a / "CrateBridge" / "models" / "htdemucs.onnx.part"));

      // 6) ONNX meminfo parser + clean absent-runtime fallback.
      std::uint64_t avail_ram = 0, tot_ram = 0;
      CHECK(parse_proc_meminfo_bytes("MemTotal: 4000000 kB\nMemAvailable: 2500000 kB\n",
                                     avail_ram, &tot_ram));
      CHECK(avail_ram == 2500000ull * 1024ull && tot_ram == 4000000ull * 1024ull);

      // 7) Q-Link Bank 2 marker/zoom math + screen scoping + settings persistence.
      float ms = 0.20f, me = 0.80f;
      AppUi::apply_stems_start_delta(ms, me, 0.01f, 1.0f, 5);
      CHECK(ms > 0.20f && ms < me);
      AppUi::apply_stems_end_delta(ms, me, 0.01f, 1.0f, -5);
      CHECK(me < 0.80f && me > ms);
      float vs = 0.0f, ve = 1.0f;
      AppUi::apply_stems_zoom_delta(vs, ve, 0.5f, 0.05f, 3);
      CHECK(vs > 0.0f && ve < 1.0f && (ve - vs) < 1.0f);

      AppState st_ui_state;
      st_ui_state.settings.stems_algorithm = "htdemucs";
      std::string st_sp = (tmp / "stems-settings.json").string();
      CHECK(st_ui_state.settings.save_to_file(st_sp).ok());
      auto st_loaded = AppSettings::load_from_file(st_sp);
      CHECK(st_loaded.ok() && st_loaded.value.stems_algorithm == "htdemucs");

      AppUi st_ui(st_ui_state);
      CHECK(st_ui.initialize(1280, 800));
      st_ui.open_stems_screen();
      CHECK(st_ui.active_screen() == UiScreen::Stems);
      st_ui.set_qlink_bank(QLinkBank::Bank2);
      CHECK(st_ui.qlink_bank() == QLinkBank::Bank2);
      st_ui.handle_control_event(MappedEvent{ControlAction::ToggleQLinkBank, 1, false});
      CHECK(st_ui.qlink_bank() == QLinkBank::Bank3);
      st_ui.handle_control_event(MappedEvent{ControlAction::ToggleQLinkBank, 1, false});
      CHECK(st_ui.qlink_bank() == QLinkBank::Bank1);
      // Scroll on Stems must not start playback or hijack selection into Browse.
      st_ui.handle_control_event(MappedEvent{ControlAction::ScrollList, 1, false});
      CHECK(!st_ui.is_playback_or_loading());
      // Bank 1 / Bank 2 also toggles in Browse, resets to Bank 1 outside Browse/Stems.
      st_ui.set_screen(UiScreen::Browse);
      CHECK(st_ui.qlink_bank() == QLinkBank::Bank1);
      st_ui.handle_control_event(MappedEvent{ControlAction::ToggleQLinkBank, 1, false});
      CHECK(st_ui.qlink_bank() == QLinkBank::Bank2);
      st_ui.set_screen(UiScreen::MountsVault);
      CHECK(st_ui.qlink_bank() == QLinkBank::Bank1);
      st_ui.handle_control_event(MappedEvent{ControlAction::ToggleQLinkBank, 1, false});
      CHECK(st_ui.qlink_bank() == QLinkBank::Bank1);
      st_ui.shutdown();

      // 8) Saved WAV filename (<name>_new.wav) auto-suffix + Key-to-C metadata & stem rewrite
      //    + mono/stereo 24-bit encoding + sample_trims persistence.
      fs::path bake_dir = tmp / "bake_out";
      fs::create_directories(bake_dir);
      CHECK(compute_unique_baked_filename(bake_dir.string(), "Kick01.wav") == "Kick01_new.wav");
      {
        std::ofstream bf((bake_dir / "Kick01_new.wav").string(), std::ios::binary);
        bf << "x";
      }
      CHECK(compute_unique_baked_filename(bake_dir.string(), "Kick01.wav") == "Kick01_new_2.wav");
      CHECK(compute_unique_baked_filename_from_set(
                {"Bass.wav", "Bass_new.wav", "Bass_new_2.wav"}, "Bass.wav") == "Bass_new_3.wav");
      CHECK(rewrite_filename_stem_for_key("Piano_Dm_120.wav", "C") == "Piano_C_120");
      CHECK(rewrite_filename_stem_for_key("F#m_Lead.wav", "C") == "C_Lead");
      CHECK(rewrite_filename_stem_for_key("Amp_Loop.wav", "C") == "Amp_Loop");

      StereoFloatBuffer mono_src;
      mono_src.sample_rate = 48000;
      mono_src.left.assign(480, 0.25f);
      mono_src.right.assign(480, 0.25f);
      std::vector<std::uint8_t> mono_wav;
      CHECK(encode_wav_24bit_pcm(mono_src, mono_wav, 1u).ok());
      CHECK(mono_wav.size() == 44u + 480u * 3u);
      CHECK(mono_wav[22] == 1u && mono_wav[23] == 0u);  // 1 channel preserved

      WavExportMetadata key_meta;
      key_meta.tkey = "C";
      key_meta.bpm = 124.0;
      std::vector<std::uint8_t> tagged_wav;
      CHECK(encode_wav_24bit_pcm(mono_src, tagged_wav, 2u, &key_meta).ok());
      AudioMetadata key_dec_meta{};
      auto dec_res = AudioDecoder::decode(tagged_wav, &key_dec_meta);
      CHECK(dec_res.ok());
      CHECK(key_dec_meta.has_key_tag && key_dec_meta.key_tag == "C");
      CHECK(key_dec_meta.has_bpm_tag && std::fabs(key_dec_meta.bpm_tag - 124.0) < 0.1);

      AppSettings trim_s;
      trim_s.sample_trims["local:/drv|A.wav"] = SampleTrimSpot{0.12f, 0.84f};
      trim_s.sample_trims["local:/drv|Default.wav"] = SampleTrimSpot{0.0f, 1.0f};
      std::string trim_sp = (tmp / "trim-settings.json").string();
      CHECK(trim_s.save_to_file(trim_sp).ok());
      auto loaded_trim = AppSettings::load_from_file(trim_sp);
      CHECK(loaded_trim.ok() && loaded_trim.value.sample_trims.size() == 1);
      CHECK(std::fabs(loaded_trim.value.sample_trims["local:/drv|A.wav"].start_ratio - 0.12f) < 0.001f);
      CHECK(std::fabs(loaded_trim.value.sample_trims["local:/drv|A.wav"].end_ratio - 0.84f) < 0.001f);

      // 9) Browser Save enable/disable, per-sample [S, E] restore, and overlay re-entry refresh.
      fs::path br_drv = tmp / "br_save_drv";
      fs::create_directories(br_drv);
      StereoFloatBuffer br_audio;
      br_audio.sample_rate = 44100;
      br_audio.left.assign(4410, 0.3f);
      br_audio.right.assign(4410, 0.3f);
      CHECK(write_wav_24bit_pcm_atomic((br_drv / "A_Loop.wav").string(), br_audio, 2u).ok());
      CHECK(write_wav_24bit_pcm_atomic((br_drv / "B_Loop.wav").string(), br_audio, 2u).ok());

      AppState br_state;
      br_state.settings_path = (tmp / "br-settings.json").string();
      br_state.tags_path = (tmp / "br-tags.json").string();
      PreviewCache br_cache(256 * 1024);
      auto br_out = create_audio_output();
      PreviewPlayer br_player(br_cache, *br_out);
      AppServices br_svc;
      br_svc.player = &br_player;
      AppUi br_ui(br_state, br_svc);
      br_ui.set_overlay_mode(true);
      CHECK(br_ui.initialize(1280, 800));
      br_ui.open_local_drive(br_drv.string(), "Local: Test");
      for (int i = 0; i < 20; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        br_ui.tick(10);
      }
      br_ui.handle_control_event(MappedEvent{ControlAction::ScrollList, 1, false});  // A_Loop.wav
      CHECK(!br_ui.is_browser_save_enabled());
      br_ui.set_browse_trim_markers(0.20f, 0.80f);
      CHECK(br_ui.is_browser_save_enabled());
      br_ui.handle_control_event(MappedEvent{ControlAction::ScrollList, 1, false});  // B_Loop.wav
      CHECK(std::fabs(br_ui.browse_trim_markers().first - 0.0f) < 0.001f);
      CHECK(std::fabs(br_ui.browse_trim_markers().second - 1.0f) < 0.001f);
      CHECK(!br_ui.is_browser_save_enabled());
      br_ui.handle_control_event(MappedEvent{ControlAction::ScrollList, -1, false});  // Back to A_Loop.wav
      CHECK(std::fabs(br_ui.browse_trim_markers().first - 0.20f) < 0.005f);
      CHECK(std::fabs(br_ui.browse_trim_markers().second - 0.80f) < 0.005f);
      CHECK(br_ui.is_browser_save_enabled());

      fs::path baked_dest = tmp / "baked_dest";
      fs::create_directories(baked_dest);
      br_ui.save_baked_sample_to_dest(true, baked_dest.string(), "Local: Dest");
      for (int i = 0; i < 40; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
        br_ui.tick(16);
        if (fs::exists(baked_dest / "A_Loop_new.wav")) break;
      }
      CHECK(fs::exists(baked_dest / "A_Loop_new.wav"));
      // Trims/settings stay intact after Save so user can tweak & save another variation.
      CHECK(std::fabs(br_ui.browse_trim_markers().first - 0.20f) < 0.005f);

      // Larger S/E touch marker hit-test box (~48 px).
      CHECK(AppUi::hit_test_trim_marker(120, 100, 300, 24) == 1);
      CHECK(AppUi::hit_test_trim_marker(278, 100, 300, 24) == 2);
      CHECK(AppUi::hit_test_trim_marker(200, 100, 300, 24) == 0);

      // Overlay re-entry recovery refreshes when browser entries are empty.
      br_ui.open_stems_screen();
      br_ui.set_screen(UiScreen::Browse);
      br_ui.select_source(SourceKind::Local);
      br_ui.on_overlay_reentered();
      for (int i = 0; i < 20; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        br_ui.tick(10);
      }
      CHECK(br_ui.active_screen() == UiScreen::Browse);
      CHECK(br_ui.current_source_label().find("Local") != std::string::npos);

      // Stems Seek scrubs source and Stop halts playback.
      br_ui.set_screen(UiScreen::Stems);
      br_ui.handle_control_event(MappedEvent{ControlAction::AdjustSeekOffset, 10, false});
      br_ui.handle_control_event(MappedEvent{ControlAction::StopAudition, 1, false});
      CHECK(!br_ui.is_playback_or_loading());

      // Dynamic Model Manifest parsing, trust boundaries, multi-file download, update & cache fallback.
      {
        const std::string p1 = "stem-part-1";
        const std::string p2 = "stem-part-2";
        const std::string h1 = sha256_bytes_hex(p1.data(), p1.size());
        const std::string h2 = sha256_bytes_hex(p2.data(), p2.size());
        const std::string base_u = "https://github.com/Cosmo-K-444/CrateBridge/releases/download/models-v1/";
        const std::string man_json =
            std::string("{\"schema_version\":1,\"runtime\":{\"id\":\"onnxruntime\",\"name\":\"ORT\",\"version\":\"1.32.0\",") +
            "\"files\":[{\"filename\":\"libonnxruntime.so\",\"url\":\"" + base_u + "libonnxruntime.so\",\"size\":10,\"sha256\":\"" + h1 + "\"}]}," +
            "\"models\":[" +
            "{\"id\":\"m_multi\",\"name\":\"Multi Test\",\"version\":\"1.0.0\",\"adapter\":\"spleeter4_multi\",\"stems\":[\"vocals\",\"drums\"]," +
            "\"files\":[{\"filename\":\"m_v.onnx\",\"url\":\"" + base_u + "m_v.onnx\",\"size\":11,\"sha256\":\"" + h1 + "\"}," +
            "{\"filename\":\"m_d.onnx\",\"url\":\"" + base_u + "m_d.onnx\",\"size\":11,\"sha256\":\"" + h2 + "\"}]}," +
            "{\"id\":\"m_future\",\"name\":\"Future Adapter\",\"version\":\"2.0.0\",\"adapter\":\"demucs_v9\",\"stems\":[\"drums\"]," +
            "\"files\":[{\"filename\":\"fut.onnx\",\"url\":\"" + base_u + "fut.onnx\",\"size\":10,\"sha256\":\"" + h1 + "\"}]}," +
            "{\"id\":\"m_minrt\",\"name\":\"Newer RT\",\"version\":\"1.0.0\",\"adapter\":\"htdemucs\",\"min_runtime_version\":\"2.0.0\",\"stems\":[\"drums\"]," +
            "\"files\":[{\"filename\":\"mrt.onnx\",\"url\":\"" + base_u + "mrt.onnx\",\"size\":10,\"sha256\":\"" + h1 + "\"}]}" +
            "]}";
        auto mp = StemModelManager::parse_manifest_json(man_json);
        CHECK(mp.ok());
        CHECK(StemModelManager::save_manifest_cache(man_json, {drv_info}).ok());
        auto cached_cat = StemModelManager::load_best_cached_catalog({drv_info});
        CHECK(StemModelManager::find_spec(cached_cat.models, "m_multi") != nullptr);

        const auto* ms_multi = StemModelManager::find_spec(mp.value.models, "m_multi");
        CHECK(ms_multi != nullptr && ms_multi->files.size() == 2);
        std::atomic<bool> mc{false};
        std::string mpath;
        Error m_ok = StemModelManager::download_model(
            *ms_multi, {drv_info}, mc, nullptr, &mpath,
            [&](const std::string& url, const std::string& part, std::atomic<bool>&,
                ModelDownloadProgressCb) {
              std::ofstream ofs(part, std::ios::binary);
              ofs << (url.find("m_v.onnx") != std::string::npos ? p1 : p2);
              return Error::success();
            });
        CHECK(m_ok.ok());
        auto st1 = StemModelManager::scan_models(mp.value.models, {drv_info}, mp.value.runtime);
        bool saw_installed = false, saw_future_incompat = false, saw_minrt_incompat = false;
        for (const auto& s : st1) {
          if (s.spec.id == "m_multi") saw_installed = s.installed && !s.update_available && s.compatible;
          if (s.spec.id == "m_future") saw_future_incompat = !s.compatible && s.compat == ModelCompatibility::UnsupportedAdapter;
          if (s.spec.id == "m_minrt") saw_minrt_incompat = !s.compatible && s.compat == ModelCompatibility::RuntimeTooOld;
        }
        CHECK(saw_installed && saw_future_incompat && saw_minrt_incompat);

        // Version bump surfaces update_available without deleting installed files.
        auto updated_models = mp.value.models;
        for (auto& s : updated_models) {
          if (s.id == "m_multi") s.version = "1.1.0";
        }
        auto st_upd = StemModelManager::scan_models(updated_models, {drv_info}, mp.value.runtime);
        bool saw_upd = false;
        for (const auto& s : st_upd) {
          if (s.spec.id == "m_multi") saw_upd = s.installed && s.update_available;
        }
        CHECK(saw_upd);

        // Removed model from catalog remains usable + deletable via installed receipt.
        auto st_rem = StemModelManager::scan_models({mp.value.models.front()}, {drv_info}, mp.value.runtime);
        bool saw_orphan = false;
        for (const auto& s : st_rem) {
          if (s.spec.id == "m_multi") saw_orphan = s.installed && s.removed_from_catalog;
        }
        CHECK(saw_orphan);
        CHECK(StemModelManager::delete_model(*ms_multi, {drv_info}).ok());

        // Reject untrusted manifest URL.
        const std::string bad_man =
            "{\"schema_version\":1,\"models\":[{\"id\":\"x\",\"name\":\"X\",\"version\":\"1.0.0\",\"adapter\":\"htdemucs\",\"stems\":[\"drums\"],\"files\":[{\"filename\":\"x.onnx\",\"url\":\"https://evil.example/x.onnx\",\"size\":1,\"sha256\":\"" + h1 + "\"}]}]}";
        CHECK(!StemModelManager::parse_manifest_json(bad_man).ok());
      }

      // ONNX tensor adapter pure math: mixed-radix STFT/iSTFT round-trip (4096 & 6144), MDX pack/unpack, Wiener.
      {
        StereoFloatBuffer sine;
        sine.sample_rate = 44100;
        sine.left.resize(8192);
        sine.right.resize(8192);
        for (std::size_t i = 0; i < 8192; ++i) {
          sine.left[i] = 0.4f * std::sin(2.0f * 3.14159265f * 440.0f * static_cast<float>(i) / 44100.0f);
          sine.right[i] = 0.3f * std::sin(2.0f * 3.14159265f * 660.0f * static_cast<float>(i) / 44100.0f);
        }
        for (std::size_t nfft : {std::size_t{4096}, std::size_t{6144}}) {
          auto stft = compute_stft_stereo(sine, nfft, 1024, true, false);
          auto rec = reconstruct_istft_stereo(stft, 44100);
          double max_err = 0.0;
          for (std::size_t i = 512; i + 512 < 8192; ++i) {
            max_err = std::max(max_err, static_cast<double>(std::fabs(sine.left[i] - rec.left[i])));
            max_err = std::max(max_err, static_cast<double>(std::fabs(sine.right[i] - rec.right[i])));
          }
          CHECK(max_err < 1e-4);
        }
        auto mdx_stft = compute_stft_stereo(sine, 4096, 1024, true, false);
        std::vector<float> mdx_pack;
        pack_mdx_stft_chunk(mdx_stft, 0, 2048, mdx_stft.n_frames, mdx_pack);
        StftComplexGrid mdx_unpacked;
        unpack_mdx_stft_chunk(mdx_pack, 2048, mdx_stft.n_frames, 4096, 1024, mdx_stft.n_frames, mdx_unpacked);
        CHECK(mdx_unpacked.n_frames == mdx_stft.n_frames);
        CHECK(std::fabs(mdx_unpacked.left[10].real() - mdx_stft.left[10].real()) < 1e-5f);

        std::vector<std::vector<float>> ml(2, std::vector<float>(mdx_stft.n_frames * 1024, 0.5f));
        std::vector<std::vector<float>> mr(2, std::vector<float>(mdx_stft.n_frames * 1024, 0.5f));
        std::vector<StftComplexGrid> wgrids;
        apply_wiener_masks(mdx_stft, ml, mr, 1024, wgrids);
        CHECK(wgrids.size() == 2 && wgrids[0].left.size() == mdx_stft.left.size());

        // Spleeter 5-stem tensor layout [2, windows, 512, 1024] + legacy variants & L/R pack/accumulate.
        {
          auto sp5 = resolve_spleeter_tensor_spec({2, -1, 512, 1024}, mdx_stft.n_frames);
          CHECK(sp5.layout == SpleeterTensorLayout::ChanWindowsTF);
          CHECK(sp5.shape[0] == 2 && sp5.shape[1] == 1 && sp5.shape[2] == 512 && sp5.shape[3] == 1024);
          std::vector<float> seg_in;
          pack_spleeter_stft_segment(mdx_stft, sp5, 0, seg_in);
          CHECK(seg_in.size() == 2u * 512u * 1024u);
          const std::size_t f_bin = 12;
          const std::size_t t_idx = std::min<std::size_t>(2, mdx_stft.n_frames - 1);
          CHECK(std::fabs(seg_in[t_idx * 1024u + f_bin] -
                          std::abs(mdx_stft.left[t_idx * mdx_stft.n_bins + f_bin])) < 1e-5f);
          CHECK(std::fabs(seg_in[512u * 1024u + t_idx * 1024u + f_bin] -
                          std::abs(mdx_stft.right[t_idx * mdx_stft.n_bins + f_bin])) < 1e-5f);
          std::vector<float> acc_l(mdx_stft.n_frames * 1024u, 0.0f);
          std::vector<float> acc_r(mdx_stft.n_frames * 1024u, 0.0f);
          accumulate_spleeter_stem_output(seg_in.data(), sp5, 0, mdx_stft.n_frames, acc_l, acc_r);
          CHECK(std::fabs(acc_l[t_idx * 1024u + f_bin] -
                          std::abs(mdx_stft.left[t_idx * mdx_stft.n_bins + f_bin])) < 1e-5f);
          CHECK(std::fabs(acc_r[t_idx * 1024u + f_bin] -
                          std::abs(mdx_stft.right[t_idx * mdx_stft.n_bins + f_bin])) < 1e-5f);

          auto sp_bcf = resolve_spleeter_tensor_spec({1, 2, 1024, 512}, mdx_stft.n_frames);
          CHECK(sp_bcf.layout == SpleeterTensorLayout::BatchChanFT);
          CHECK(sp_bcf.shape[0] == 1 && sp_bcf.shape[1] == 2 && sp_bcf.shape[2] == 1024 && sp_bcf.shape[3] == 512);
          auto sp_btf = resolve_spleeter_tensor_spec({1, 512, 1024, 2}, mdx_stft.n_frames);
          CHECK(sp_btf.layout == SpleeterTensorLayout::BatchTFC);
          CHECK(sp_btf.shape[0] == 1 && sp_btf.shape[1] == 512 && sp_btf.shape[2] == 1024 && sp_btf.shape[3] == 2);
        }
      }

      // Missing saved folder walks up cleanly to nearest parent; missing drive falls back cleanly.
      {
        fs::path keep_sub = br_drv / "SubKeep";
        fs::create_directories(keep_sub);
        br_ui.open_local_drive(br_drv.string(), "Local: Test");
        br_ui.navigate_to_dir("SubKeep/MissingDeep/NoFolder");
        for (int i = 0; i < 25; ++i) {
          std::this_thread::sleep_for(std::chrono::milliseconds(5));
          br_ui.tick(10);
        }
        // Should have walked up to existing "SubKeep" rather than leaving blank error.
        CHECK(br_ui.status_text().find("List error") == std::string::npos);

        br_ui.open_local_drive((tmp / "nonexistent_drive_xyz").string(), "Local: Ghost");
        for (int i = 0; i < 25; ++i) {
          std::this_thread::sleep_for(std::chrono::milliseconds(5));
          br_ui.tick(10);
        }
        CHECK(br_ui.status_text().find("Local open failed") == std::string::npos);

        // Unconnected/missing profile connect with fallback_on_fail=true must fall back cleanly.
        br_ui.connect_profile_by_id("missing_profile_xyz", true);
        for (int i = 0; i < 15; ++i) {
          std::this_thread::sleep_for(std::chrono::milliseconds(5));
          br_ui.tick(10);
        }
        CHECK(br_ui.status_text().find("Saved profile") == std::string::npos);
        CHECK(br_ui.status_text().find("Connect failed") == std::string::npos);
      }

      // OverlayBackend Q-Link Bank LED SHM protocol (1 <-> 2 cycling).
      {
        OverlayBackend qov;
        CHECK(qov.initialize((tmp / "ov_qlink").string(), 1280, 800, true).ok());
        CHECK(qov.header() != nullptr);
        const std::uint32_t s0 = qov.header()->qlink_bank_seq;
        qov.set_qlink_bank_led(2);
        CHECK(qov.header()->qlink_bank_led == 2u);
        CHECK(qov.header()->qlink_bank_seq == s0 + 1u);
        qov.set_qlink_bank_led(1);
        CHECK(qov.header()->qlink_bank_led == 1u);
        CHECK(qov.header()->qlink_bank_seq == s0 + 2u);
        qov.shutdown();
      }

      // 512-bin waveforms, public parse_key_from_filename, and _new suffix deduplication.
      {
        StereoFloatBuffer b512;
        b512.sample_rate = 44100;
        b512.left.assign(44100, 0.25f);
        b512.right.assign(44100, -0.25f);
        SampleMusicalInfo dm_info;
        dm_info.bpm = 120.0;
        dm_info.bpm_confidence = 0.9f;
        dm_info.key = "Dm";
        dm_info.key_confidence = 0.9f;
        CHECK(br_player.load_memory_buffer("B_Loop.wav", b512, dm_info, WarpSettings{}, 0.0).ok());
        CHECK(br_player.waveform().size() == 512u);

        // Save button enables when Key to C transposes a loaded non-C sample (S=0, E=1, Pitch=0).
        br_ui.open_local_drive(br_drv.string(), "Local: Test");
        br_ui.navigate_to_dir("");
        for (int i = 0; i < 20; ++i) {
          std::this_thread::sleep_for(std::chrono::milliseconds(5));
          br_ui.tick(10);
        }
        br_ui.handle_control_event(MappedEvent{ControlAction::ScrollList, 1, false});  // SubKeep
        br_ui.handle_control_event(MappedEvent{ControlAction::ScrollList, 1, false});  // A_Loop.wav
        br_ui.handle_control_event(MappedEvent{ControlAction::ScrollList, 1, false});  // B_Loop.wav
        CHECK(!br_ui.is_browser_save_enabled());
        CHECK(br_player.load_memory_buffer("B_Loop.wav", b512, dm_info, WarpSettings{}, 0.0).ok());
        br_state.settings.warp.bpm_warp_enabled = true;
        br_state.settings.warp.target_bpm = 120.0;
        br_state.settings.warp.pitch_warp_enabled = true;
        br_state.settings.warp.target_key = "C";
        CHECK(br_ui.is_browser_save_enabled());

        std::string pk;
        CHECK(BpmKeyAnalyzer::parse_key_from_filename("Piano_Dm_120.wav", pk));
        CHECK(pk == "Dm");

        fs::path bake_dir = tmp / "bake_dedup";
        fs::create_directories(bake_dir);
        CHECK(compute_unique_baked_filename(bake_dir.string(), "Kick.wav") == "Kick_new.wav");
        {
          std::ofstream f(bake_dir / "Kick_new.wav", std::ios::binary);
          f << "x";
        }
        CHECK(compute_unique_baked_filename(bake_dir.string(), "Kick_new.wav") == "Kick_new_2.wav");

        // Zoomed waveform UX: seek delta scales by view_span and ensure_ratio_visible_in_view keeps playhead inside window.
        float seek_full = 0.50f;
        AppUi::apply_qlink_seek_delta(seek_full, false, 0.0, 2, 1.0f);
        CHECK(std::abs(seek_full - (0.50f + 2.0f / 127.0f)) < 1e-4f);
        float seek_zoomed = 0.50f;
        AppUi::apply_qlink_seek_delta(seek_zoomed, false, 0.0, 2, 0.10f);
        CHECK(std::abs(seek_zoomed - (0.50f + 2.0f * 0.10f / 127.0f)) < 1e-4f);
        float vs = 0.20f;
        float ve = 0.40f;
        AppUi::ensure_ratio_visible_in_view(vs, ve, 0.45f);
        CHECK(vs > 0.20f && ve > 0.45f && ve <= 1.0f);
        CHECK(std::abs((ve - vs) - 0.20f) < 1e-4f);
        AppUi::ensure_ratio_visible_in_view(vs, ve, 0.02f);
        CHECK(vs >= 0.0f && vs <= 0.02f);
        CHECK(std::abs((ve - vs) - 0.20f) < 1e-4f);

        // Center-if-offscreen mode centers zoomed window when S/E/Seek lies outside visible range.
        float cvs = 0.10f;
        float cve = 0.30f;
        AppUi::ensure_ratio_visible_in_view(cvs, cve, 0.70f, true);
        CHECK(std::abs(cvs - 0.60f) < 1e-4f && std::abs(cve - 0.80f) < 1e-4f);
        // Inside-window adjustment keeps smooth margin behavior without snapping center.
        AppUi::ensure_ratio_visible_in_view(cvs, cve, 0.65f, true);
        CHECK(std::abs(cvs - 0.60f) < 1e-4f && std::abs(cve - 0.80f) < 1e-4f);

        // AdjustPitchSemi 1 tick/semitone step + clamping.
        br_state.settings.warp.bpm_warp_enabled = true;
        CHECK(br_ui.pitch_override_semitones() == 0);
        br_ui.handle_control_event(MappedEvent{ControlAction::AdjustPitchSemi, 1, false});
        CHECK(br_ui.pitch_override_semitones() == 1);
        br_ui.handle_control_event(MappedEvent{ControlAction::AdjustPitchSemi, 3, false});
        CHECK(br_ui.pitch_override_semitones() == 4);

        // Save dialog double-click subfolder selection helper (first tap selects, second <=500ms opens, <80ms bounce ignored).
        std::string dt_last;
        std::uint32_t dt_ms = 0;
        CHECK(!AppUi::evaluate_double_tap("Drums/Kicks", dt_last, dt_ms, 1000u, 500u));
        CHECK(dt_last == "Drums/Kicks" && dt_ms == 1000u);
        CHECK(!AppUi::evaluate_double_tap("Drums/Kicks", dt_last, dt_ms, 1000u, 500u));  // same-tick bounce
        CHECK(!AppUi::evaluate_double_tap("Drums/Kicks", dt_last, dt_ms, 1030u, 500u));  // <80ms bounce
        CHECK(dt_last == "Drums/Kicks" && dt_ms == 1000u);
        CHECK(AppUi::evaluate_double_tap("Drums/Kicks", dt_last, dt_ms, 1300u, 500u));
        CHECK(dt_last.empty());
        CHECK(!AppUi::evaluate_double_tap("Drums/Kicks", dt_last, dt_ms, 1900u, 500u));
        CHECK(!AppUi::evaluate_double_tap("Drums/Snares", dt_last, dt_ms, 2000u, 500u));

        // Drive hotplug signature helper detects added/removed external drives.
        {
          LocalDriveInfo d_user{"User", "/storage", "user", true, false, false, 0, 0, true};
          LocalDriveInfo d_usb{"USB1", "/media/USB1", "USB1", true, false, false, 0, 0, true};
          auto sig1 = AppUi::compute_drive_signature({d_user});
          auto sig2 = AppUi::compute_drive_signature({d_user, d_usb});
          CHECK(sig1.size() == 1u && sig2.size() == 2u && sig1 != sig2);
        }

        // Per-stem StagedStem playheads isolate cleanly from source and each other.
        {
          StagedStem s1;
          s1.id = "kick";
          s1.playhead_ratio = 0.25f;
          StagedStem s2;
          s2.id = "snare";
          s2.playhead_ratio = 0.65f;
          CHECK(std::abs(s1.playhead_ratio - 0.25f) < 1e-4f);
          CHECK(std::abs(s2.playhead_ratio - 0.65f) < 1e-4f);
        }

        // Download URL trust allowlist accepts GitHub & HuggingFace HTTPS links, rejects arbitrary hosts.
        CHECK(StemModelManager::is_trusted_download_url(
            "https://github.com/Cosmo-K-444/CrateBridge/releases/download/models-v1/drumsep_v2_w10_f16w.onnx"));
        CHECK(StemModelManager::is_trusted_download_url(
            "https://huggingface.co/scragnog/HOT-Step-CPP-SuperSep/resolve/main/mdx23c_drumsep.onnx"));
        CHECK(StemModelManager::is_trusted_download_url(
            "https://cdn-lfs-us-1.huggingface.co/repos/foo/bar.onnx"));
        CHECK(!StemModelManager::is_trusted_download_url(
            "http://huggingface.co/scragnog/HOT-Step-CPP-SuperSep/resolve/main/mdx23c_drumsep.onnx"));
        CHECK(!StemModelManager::is_trusted_download_url(
            "https://evil.example.com/mdx23c_drumsep.onnx"));
        CHECK(!StemModelManager::is_trusted_download_url(
            "https://github.com@evil.example.com/foo.onnx"));
        CHECK(!StemModelManager::is_trusted_download_url(
            "https://huggingface.co/../evil.onnx"));

        // Repo manifest parser accepts both DrumSep v2 (htdemucs) & external MDX23C 6-stem entries and enforces SHA-256.
        {
          const std::string sample_manifest = R"json({
            "schema_version": 1,
            "models": [
              {
                "id": "drumsep_v2",
                "name": "DrumSep v2 (4-Stem)",
                "version": "2.0.0",
                "adapter": "htdemucs",
                "stems": ["kick", "snare", "cymbals", "toms"],
                "files": [{
                  "filename": "drumsep_v2_w10_f16w.onnx",
                  "url": "https://github.com/Cosmo-K-444/CrateBridge/releases/download/models-v1/drumsep_v2_w10_f16w.onnx",
                  "size": 168050967,
                  "sha256": "b05779ea756870f3fe359c63ac501dd12caf3b24d66237b1404bb4dd5b32839a"
                }]
              },
              {
                "id": "drumsep_6stems",
                "name": "DrumSep (MDX23C 6-Stem)",
                "version": "1.0.0",
                "adapter": "mdx23c",
                "stems": ["kick", "snare", "toms", "hh", "ride", "crash"],
                "files": [{
                  "filename": "mdx23c_drumsep.onnx",
                  "url": "https://huggingface.co/scragnog/HOT-Step-CPP-SuperSep/resolve/main/mdx23c_drumsep.onnx",
                  "size": 437702626,
                  "sha256": "dd94f6605e1ff42b11b6d7232117fb25ae24870613d25d8a6d083e2fd868b01d"
                }]
              }
            ]
          })json";
          auto parsed = StemModelManager::parse_manifest_json(sample_manifest);
          CHECK(parsed.ok());
          const StemModelSpec* ds4 = StemModelManager::find_spec(parsed.value.models, "drumsep_v2");
          const StemModelSpec* ds6 = StemModelManager::find_spec(parsed.value.models, "drumsep_6stems");
          CHECK(ds4 != nullptr && ds4->adapter == "htdemucs" && ds4->stem_ids.size() == 4u);
          CHECK(ds6 != nullptr && ds6->adapter == "mdx23c" && ds6->stem_ids.size() == 6u);
          CHECK(StemModelManager::is_supported_adapter("mdx23c"));

          const std::string bad_sha_manifest = R"({
            "schema_version": 1,
            "models": [{
              "id": "drumsep_6stems",
              "name": "Bad",
              "adapter": "mdx23c",
              "stems": ["kick"],
              "files": [{
                "filename": "x.onnx",
                "url": "https://huggingface.co/foo/bar/resolve/main/x.onnx",
                "size": 123,
                "sha256": "not-valid-sha"
              }]
            }]
          })";
          CHECK(!StemModelManager::parse_manifest_json(bad_sha_manifest).ok());
        }

        // AppSettings stems_quality & stems_onnx_threads round-trip & clamping.
        {
          AppSettings qset;
          qset.stems_quality = "hq";
          qset.stems_onnx_threads = 3;
          auto qpath = (tmp / "stems_q_settings.json").string();
          CHECK(qset.save_to_file(qpath).ok());
          auto qloaded = AppSettings::load_from_file(qpath);
          CHECK(qloaded.ok() && qloaded.value.stems_quality == "hq" &&
                qloaded.value.stems_onnx_threads == 3);
        }

        // Stem output rows compute 256 peak bins for hi-res normalized drawing.
        {
          StereoFloatBuffer sp_in;
          sp_in.sample_rate = 44100;
          sp_in.left.assign(4410, 0.12f);
          sp_in.right.assign(4410, -0.12f);
          StemModelSpec dsp_spec;
          dsp_spec.id = "fast_dsp";
          dsp_spec.display_name = "Fast DSP";
          dsp_spec.backend = StemBackendKind::FastDsp;
          StemBakeSettings sp_bake{};
          auto sp_res = StemPipeline::run_separation(
              sp_in, 0.0, 1.0, dsp_spec, "", sp_bake, (tmp / "sp256").string());
          CHECK(sp_res.ok() && sp_res.value.stems.size() == 2);
          CHECK(sp_res.value.stems[0].peaks.size() == 256u);
          StemPipeline::cleanup_session_dir(sp_res.value.session_dir);
        }

        // ONNX Runtime availability check captures explicit error / resolved path without crash.
        std::string ort_path;
        std::string ort_err;
        bool ort_ok = onnx_runtime_available(&ort_path, &ort_err);
        if (ort_ok) {
          CHECK(!ort_path.empty());
        } else {
#ifdef _WIN32
          CHECK(ort_err.empty());
#else
          CHECK(!ort_err.empty());
#endif
        }

        // StemModelManager & StemPipeline prefer internal User space over larger external drives.
        fs::create_directories(tmp / "rt_ext");
        fs::create_directories(tmp / "rt_user");
        std::vector<LocalDriveInfo> rt_drives;
        {
          LocalDriveInfo d1;
          d1.label = "USBFlash";
          d1.mount_path = (tmp / "rt_ext").string();
          d1.present = true;
          d1.read_only = false;
          d1.free_bytes = 20000000000ULL;
          LocalDriveInfo d2;
          d2.label = "User";
          d2.mount_path = (tmp / "rt_user").string();
          d2.volume_id = "user";
          d2.present = true;
          d2.read_only = false;
          d2.free_bytes = 10000000000ULL;
          rt_drives.push_back(d1);
          rt_drives.push_back(d2);
        }
        std::string chosen_m = StemModelManager::choose_writable_models_dir(rt_drives);
        std::string chosen_rt = StemModelManager::choose_writable_runtime_dir(rt_drives);
        std::string chosen_tmp = StemPipeline::choose_temp_root(rt_drives);
        CHECK(chosen_m.find("rt_user") != std::string::npos);
        CHECK(chosen_rt.find("rt_user") != std::string::npos);
        CHECK(chosen_tmp.find("rt_user") != std::string::npos);

        // Item 1: drumsep_v2 OOM / ORT policy hardening.
        {
          StemModelSpec ds2{};
          ds2.id = "drumsep_v2";
          ds2.filename = "drumsep_v2_w10_f16w.onnx";
          ds2.approx_bytes = 168050967ull;
          ds2.stem_count = 4;
          const std::uint64_t ds2_ram = recommended_min_ram_bytes(ds2);
          CHECK(ds2_ram >= 1800ull * 1024ull * 1024ull);
          const OrtSessionPolicy ds2_pol = compute_ort_session_policy(ds2, 4);
          CHECK(ds2_pol.disable_cpu_mem_arena);
          CHECK(ds2_pol.disable_mem_pattern);
          CHECK(ds2_pol.intra_op_threads == 1);

          StemModelSpec mdx{};
          mdx.id = "drumsep_6stems";
          mdx.filename = "mdx23c_drumsep.onnx";
          mdx.approx_bytes = 437702626ull;
          mdx.stem_count = 6;
          CHECK(recommended_min_ram_bytes(mdx) == 512ull * 1024ull * 1024ull);
          const OrtSessionPolicy mdx_pol = compute_ort_session_policy(mdx, 3);
          CHECK(mdx_pol.disable_cpu_mem_arena);
          CHECK(mdx_pol.disable_mem_pattern);
          CHECK(mdx_pol.intra_op_threads == 3);

          StemModelSpec ft{};
          ft.id = "htdemucs_ft";
          ft.filename = "htdemucs_ft.onnx";
          ft.approx_bytes = 810972210ull;
          ft.stem_count = 4;
          CHECK(recommended_min_ram_bytes(ft) == 2800ull * 1024ull * 1024ull);
          const OrtSessionPolicy ft_pol = compute_ort_session_policy(ft, 4);
          CHECK(ft_pol.disable_cpu_mem_arena);
          CHECK(ft_pol.disable_mem_pattern);
          CHECK(ft_pol.intra_op_threads == 1);
        }

        // Item 3: AppUpdater semver, release JSON filter, fail-closed digest, settings & staging.
        {
          CHECK(AppUpdater::is_strict_semver_tag("v0.1.0"));
          CHECK(AppUpdater::is_strict_semver_tag("v1.12.3"));
          CHECK(!AppUpdater::is_strict_semver_tag("models-v1"));
          CHECK(!AppUpdater::is_strict_semver_tag("v0.2.0-rc1"));
          CHECK(!AppUpdater::is_strict_semver_tag("0.2.0"));
          CHECK(AppUpdater::compare_semver("v0.2.0", "0.1.9") > 0);
          CHECK(AppUpdater::compare_semver("v1.0.0", "1.0.0") == 0);
          CHECK(AppUpdater::compare_semver("0.1.0", "v0.1.1") < 0);

          CHECK(AppUpdater::is_trusted_release_url(
              "https://github.com/Cosmo-K-444/CrateBridge/releases/download/v0.2.0/CrateBridge-mpc-arm64.zip"));
          CHECK(AppUpdater::is_trusted_release_url("https://objects.githubusercontent.com/foo/bar"));
          CHECK(AppUpdater::is_trusted_release_url("https://release-assets.githubusercontent.com/foo/bar"));
          CHECK(!AppUpdater::is_trusted_release_url("http://github.com/Cosmo-K-444/CrateBridge/releases/download/v0.2.0/x.zip"));
          CHECK(!AppUpdater::is_trusted_release_url("https://evil.example.com/CrateBridge-mpc-arm64.zip"));

          std::string hx;
          const std::string valid_sha(64, 'a');
          CHECK(AppUpdater::extract_sha256_digest("sha256:" + valid_sha, hx) && hx == valid_sha);
          CHECK(!AppUpdater::extract_sha256_digest("sha256:short", hx));
          CHECK(!AppUpdater::extract_sha256_digest(valid_sha, hx));
          CHECK(!AppUpdater::extract_sha256_digest("", hx));

          const std::string rel_json = R"([
            {
              "tag_name": "models-v1",
              "draft": false,
              "prerelease": false,
              "assets": []
            },
            {
              "tag_name": "v0.3.0",
              "draft": true,
              "prerelease": false,
              "assets": [{
                "name": "CrateBridge-mpc-arm64.zip",
                "size": 1000,
                "browser_download_url": "https://github.com/Cosmo-K-444/CrateBridge/releases/download/v0.3.0/CrateBridge-mpc-arm64.zip",
                "digest": "sha256:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
              }]
            },
            {
              "tag_name": "v0.2.1",
              "draft": false,
              "prerelease": true,
              "assets": [{
                "name": "CrateBridge-mpc-arm64.zip",
                "size": 1000,
                "browser_download_url": "https://github.com/Cosmo-K-444/CrateBridge/releases/download/v0.2.1/CrateBridge-mpc-arm64.zip",
                "digest": "sha256:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
              }]
            },
            {
              "tag_name": "v0.2.0",
              "draft": false,
              "prerelease": false,
              "html_url": "https://github.com/Cosmo-K-444/CrateBridge/releases/tag/v0.2.0",
              "assets": [{
                "name": "CrateBridge-mpc-arm64.zip",
                "size": 2048,
                "browser_download_url": "https://github.com/Cosmo-K-444/CrateBridge/releases/download/v0.2.0/CrateBridge-mpc-arm64.zip",
                "digest": "sha256:BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB"
              }]
            }
          ])";
          auto parsed_rel = AppUpdater::parse_latest_stable_release_json(rel_json);
          CHECK(parsed_rel.ok() && parsed_rel.value.has_value());
          CHECK(parsed_rel.value->tag == "v0.2.0" && parsed_rel.value->version == "0.2.0");
          CHECK(parsed_rel.value->size == 2048u);
          CHECK(parsed_rel.value->sha256 == std::string(64, 'b'));

          // Missing digest MUST fail closed.
          const std::string no_digest_json = R"([{
            "tag_name": "v0.2.0",
            "draft": false,
            "prerelease": false,
            "assets": [{
              "name": "CrateBridge-mpc-arm64.zip",
              "size": 2048,
              "browser_download_url": "https://github.com/Cosmo-K-444/CrateBridge/releases/download/v0.2.0/CrateBridge-mpc-arm64.zip"
            }]
          }])";
          CHECK(!AppUpdater::parse_latest_stable_release_json(no_digest_json).ok());

          // Untrusted URL MUST fail closed.
          const std::string bad_url_json = R"([{
            "tag_name": "v0.2.0",
            "draft": false,
            "prerelease": false,
            "assets": [{
              "name": "CrateBridge-mpc-arm64.zip",
              "size": 2048,
              "browser_download_url": "https://bad.host.invalid/CrateBridge-mpc-arm64.zip",
              "digest": "sha256:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
            }]
          }])";
          CHECK(!AppUpdater::parse_latest_stable_release_json(bad_url_json).ok());

          // Updater settings defaults & persistence.
          AppSettings uset;
          CHECK(uset.update_notifications == true);
          CHECK(uset.auto_update == false);
          CHECK(uset.show_system_drive == false);
          uset.update_notifications = false;
          uset.auto_update = true;
          uset.show_system_drive = true;
          auto upath = (tmp / "updater_settings.json").string();
          CHECK(uset.save_to_file(upath).ok());
          auto uloaded = AppSettings::load_from_file(upath);
          CHECK(uloaded.ok() && !uloaded.value.update_notifications &&
                uloaded.value.auto_update && uloaded.value.show_system_drive);

          // Stage verification with injected download + extract runners.
          fs::path ldir = tmp / "upd_launcher";
          fs::create_directories(ldir);
          const std::string fake_zip = "PKTESTPAYLOAD";
          ReleaseInfo rel;
          rel.tag = "v0.9.0";
          rel.version = "0.9.0";
          rel.asset_name = "CrateBridge-mpc-arm64.zip";
          rel.url = "https://github.com/Cosmo-K-444/CrateBridge/releases/download/v0.9.0/CrateBridge-mpc-arm64.zip";
          rel.size = fake_zip.size();
          rel.sha256 = sha256_bytes_hex(fake_zip.data(), fake_zip.size());
          std::atomic<bool> cancel_upd{false};
          auto dl_run = [&](const std::string&, const std::string& part, std::atomic<bool>&,
                            std::uint64_t, UpdateProgressCb) -> Error {
            std::ofstream ofs(part, std::ios::binary | std::ios::trunc);
            ofs << fake_zip;
            return Error::success();
          };
          auto ex_run = [&](const std::string&, const std::string& stg) -> Error {
            fs::create_directories(stg);
            std::ofstream(fs::path(stg) / "cratebridge") << "bin";
            std::ofstream(fs::path(stg) / "run.sh") << "#!/bin/sh\n";
            return Error::success();
          };
          Error stage_e = AppUpdater::download_and_stage_update(
              rel, ldir.string(), cancel_upd, nullptr, dl_run, ex_run);
          CHECK(stage_e.ok());
          auto st_info = AppUpdater::read_staged_update(ldir.string());
          CHECK(st_info.ready && st_info.version == "0.9.0" && st_info.tag == "v0.9.0");
          {
            std::ofstream(ldir / ".update" / "verify.pending") << "1\n";
            CHECK(AppUpdater::has_pending_verify(ldir.string()));
            AppUpdater::clear_pending_verify(ldir.string());
            CHECK(!AppUpdater::has_pending_verify(ldir.string()));
          }
        }

        // Item 5: Custom Save filename normalization & collision handling.
        {
          CHECK(normalize_custom_wav_filename("  My/Custom:Beat?.wav  ", "fallback") ==
                "My_Custom_Beat_.wav");
          CHECK(normalize_custom_wav_filename("CustomStem", "fallback") == "CustomStem.wav");
          CHECK(normalize_custom_wav_filename("   ...  ", "Piano_new") == "Piano_new.wav");
          CHECK(compute_unique_wav_filename_from_set(
                    {"Take.wav", "take_2.wav"}, "Take.wav") == "Take_3.wav");
        }

        // Save dialog polish: keyboard shift/restore, encoder routing, and state restore on Cancel.
        {
          // Seed deterministic destination profiles so Linux CI containers without /storage have rows.
          SourceProfile sp_dest1;
          sp_dest1.id = "smb-test-1";
          sp_dest1.kind = SourceKind::Smb;
          sp_dest1.host = "nas.local";
          sp_dest1.share = "DestA";
          SourceProfile sp_dest2 = sp_dest1;
          sp_dest2.id = "smb-test-2";
          sp_dest2.share = "DestB";
          br_state.settings.profiles.push_back(sp_dest1);
          br_state.settings.profiles.push_back(sp_dest2);

          br_ui.set_screen(UiScreen::Browse);
          br_ui.set_browse_trim_markers(0.15f, 0.85f);
          br_ui.set_stems_markers_for_test(0.20f, 0.70f);
          br_ui.open_save_baked_destination_picker();
          CHECK(br_ui.is_copy_dest_modal_open());

          auto lay0 = br_ui.copy_dest_modal_layout_for_test();
          CHECK(lay0[1] == 444 && lay0[2] == 240 && lay0[3] == 310);

          // Hardware encoder moves selection cleanly inside Save dialog.
          br_ui.handle_control_event(MappedEvent{ControlAction::ScrollList, 1, false});
          CHECK(br_ui.copy_dest_focus_index() == 0);
          br_ui.handle_control_event(MappedEvent{ControlAction::ScrollList, 1, false});
          const int focus_before_kb = br_ui.copy_dest_focus_index();
          CHECK(focus_before_kb == 1);

          // Virtual keyboard shifts Save dialog to top (y=16, h=368, list_h=164, ta_y=234).
          br_ui.open_copy_name_keyboard_for_test();
          CHECK(br_ui.is_virtual_keyboard_open());
          auto lay_kb = br_ui.copy_dest_modal_layout_for_test();
          CHECK(lay_kb[0] == 16 && lay_kb[1] == 368 && lay_kb[2] == 164 && lay_kb[3] == 234);

          // Encoder does not steal selection behind active virtual keyboard.
          br_ui.handle_control_event(MappedEvent{ControlAction::ScrollList, 1, false});
          CHECK(br_ui.copy_dest_focus_index() == focus_before_kb);

          br_ui.hide_keyboard_for_test();
          CHECK(!br_ui.is_virtual_keyboard_open());
          auto lay_restored = br_ui.copy_dest_modal_layout_for_test();
          CHECK(lay_restored[1] == 444 && lay_restored[2] == 240 && lay_restored[3] == 310);

          // Single encoder click keeps dialog in Step 1 (selected) without opening folder prematurely.
          br_ui.handle_control_event(MappedEvent{ControlAction::OpenOrSelect, 1, false});
          CHECK(br_ui.is_copy_dest_modal_open());

          // Cancelling restores prior screen, trim S/E markers, and focus cleanly.
          br_ui.cancel_copy_dest_modal();
          CHECK(!br_ui.is_copy_dest_modal_open());
          CHECK(br_ui.active_screen() == UiScreen::Browse);
          auto bt = br_ui.browse_trim_markers();
          auto st = br_ui.stems_trim_markers();
          CHECK(std::abs(bt.first - 0.15f) < 0.001f && std::abs(bt.second - 0.85f) < 0.001f);
          CHECK(std::abs(st.first - 0.20f) < 0.001f && std::abs(st.second - 0.70f) < 0.001f);
        }
      }

      br_ui.shutdown();
    }
  }

  fs::remove_all(tmp);
}

void test_settings_bundle_export_import() {
  namespace fs = std::filesystem;
  const fs::path tmp = fs::temp_directory_path() / "cratebridge_test_settings_bundle";
  fs::remove_all(tmp);
  fs::create_directories(tmp);

  // 1. Filename normalization & extension preservation.
  CHECK(normalize_custom_json_filename("") == "cratebridge-backup.json");
  CHECK(normalize_custom_json_filename("my_backup") == "my_backup.json");
  CHECK(normalize_custom_json_filename("my_backup.JSON") == "my_backup.json");
  CHECK(normalize_custom_json_filename("foo/bar:baz?.wav") == "foo_bar_baz_.wav.json");
  CHECK(normalize_custom_json_filename("..") == "cratebridge-backup.json");

  // 2. Wrapped bundle export/parse round-trip (settings + tags, no vault).
  AppSettings src_settings;
  src_settings.preview_volume = 0.42f;
  src_settings.cache_max_bytes = 192ull * 1024ull * 1024ull;
  src_settings.browse_spots["src_a"] = BrowseSpot{"dir_x", 3, 120};
  TagStore src_tags;
  src_tags.resolve_or_register_source("src_a", true, "", "", "DriveA", "", "");
  CHECK(src_tags.set_sample_tag("src_a", "a/kick.wav", "Kick", true, "kick.wav", false, 1234, 0, 100)
            .ok());

  auto exp_no_vault = export_settings_bundle_json(src_settings, src_tags, "", false);
  CHECK(exp_no_vault.ok());
  auto parsed_no_vault = parse_settings_bundle_json(exp_no_vault.value);
  CHECK(parsed_no_vault.ok());
  CHECK(parsed_no_vault.value.has_tags);
  CHECK(!parsed_no_vault.value.has_vault);
  CHECK(std::abs(parsed_no_vault.value.settings.preview_volume - 0.42f) < 0.001f);
  CHECK(parsed_no_vault.value.settings.cache_max_bytes == 192ull * 1024ull * 1024ull);
  CHECK(parsed_no_vault.value.settings.browse_spots["src_a"].dir_id == "dir_x");
  CHECK(parsed_no_vault.value.tags.sample_has_tag("src_a", "a/kick.wav", "Kick"));

  // 3. Optional vault_cbv1_b64 round-trip & strict autounlock exclusion.
  const fs::path src_vault_path = tmp / "src.vault";
  const fs::path src_auto_path = tmp / "src.autounlock";
  {
    CredentialVault vault(src_vault_path.string(), src_auto_path.string());
    CHECK(vault.create_or_unlock("pin-9876").ok());
    CHECK(vault.set_secret("smb_pw", "s3cr3t").ok());
    CHECK(vault.set_dont_ask_again(true, "pin-9876").ok());
    CHECK(fs::exists(src_vault_path));
    CHECK(fs::exists(src_auto_path));
  }
  std::string auto_hex;
  {
    std::ifstream ifs(src_auto_path);
    std::getline(ifs, auto_hex);
  }
  CHECK(!auto_hex.empty());

  auto exp_with_vault =
      export_settings_bundle_json(src_settings, src_tags, src_vault_path.string(), true);
  CHECK(exp_with_vault.ok());
  CHECK(exp_with_vault.value.find("vault_cbv1_b64") != std::string::npos);
  CHECK(exp_with_vault.value.find("autounlock") == std::string::npos);
  CHECK(exp_with_vault.value.find(auto_hex) == std::string::npos);

  auto parsed_with_vault = parse_settings_bundle_json(exp_with_vault.value);
  CHECK(parsed_with_vault.ok());
  CHECK(parsed_with_vault.value.has_vault);
  CHECK(is_valid_cbvault_blob(parsed_with_vault.value.vault_bytes));

  // Wrong header / truncated base64 inside vault_cbv1_b64 must fail validation.
  CHECK(!parse_settings_bundle_json(
             "{\"cratebridge_backup_version\":1,\"settings\":{},\"vault_cbv1_b64\":\"bm90YXZhdWx0\"}")
             .ok());

  // 4. Standalone cratebridge-settings.json fallback & invalid JSON rejection.
  AppSettings standalone_s;
  standalone_s.preview_volume = 0.77f;
  standalone_s.cache_max_bytes = 64ull * 1024ull * 1024ull;
  auto parsed_standalone = parse_settings_bundle_json(standalone_s.to_json_string());
  CHECK(parsed_standalone.ok());
  CHECK(!parsed_standalone.value.has_tags);
  CHECK(!parsed_standalone.value.has_vault);
  CHECK(std::abs(parsed_standalone.value.settings.preview_volume - 0.77f) < 0.001f);
  CHECK(!parse_settings_bundle_json("not json").ok());
  CHECK(!parse_settings_bundle_json("{\"unrelated\": 123}").ok());
  CHECK(!parse_settings_bundle_json("{\"cratebridge_backup_version\": 99, \"settings\": {}}").ok());

  // 5. apply_settings_bundle_to_disk creates .bak backups & leaves tags intact on standalone import.
  const fs::path dst_settings = tmp / "cratebridge-settings.json";
  const fs::path dst_tags = tmp / "cratebridge-tags.json";
  const fs::path dst_vault = tmp / "cratebridge.vault";
  {
    AppSettings old_s;
    old_s.preview_volume = 0.15f;
    CHECK(old_s.save_to_file(dst_settings.string()).ok());
    TagStore old_tags;
    old_tags.resolve_or_register_source("src_old", true, "", "", "OldDrive", "", "");
    CHECK(old_tags.set_sample_tag("src_old", "old.wav", "OldTag", true, "old.wav", false, 10, 0, 50)
              .ok());
    CHECK(old_tags.save_to_file(dst_tags.string()).ok());
    std::ofstream vfs(dst_vault, std::ios::binary);
    vfs << "OLDVAULT";
  }

  // Standalone import must not touch dst_tags, while still backing up & updating dst_settings.
  CHECK(apply_settings_bundle_to_disk(parsed_standalone.value,
                                      dst_settings.string(),
                                      dst_tags.string(),
                                      dst_vault.string())
            .ok());
  CHECK(fs::exists(dst_settings.string() + ".bak"));
  {
    auto check_tags = TagStore::load_from_file(dst_tags.string());
    CHECK(check_tags.ok());
    CHECK(check_tags.value.sample_has_tag("src_old", "old.wav", "OldTag"));
  }

  // Full wrapped bundle with vault creates .bak for settings/tags/vault and imports unlocked vault.
  CHECK(apply_settings_bundle_to_disk(parsed_with_vault.value,
                                      dst_settings.string(),
                                      dst_tags.string(),
                                      dst_vault.string())
            .ok());
  CHECK(fs::exists(dst_tags.string() + ".bak"));
  CHECK(fs::exists(dst_vault.string() + ".bak"));

  auto reloaded_s = AppSettings::load_from_file(dst_settings.string());
  CHECK(reloaded_s.ok());
  CHECK(std::abs(reloaded_s.value.preview_volume - 0.42f) < 0.001f);
  {
    auto check_tags = TagStore::load_from_file(dst_tags.string());
    CHECK(check_tags.ok());
    CHECK(check_tags.value.sample_has_tag("src_a", "a/kick.wav", "Kick"));
  }
  {
    CredentialVault check_vault(dst_vault.string(), (tmp / "unused.autounlock").string());
    CHECK(check_vault.create_or_unlock("pin-9876").ok());
    auto sec = check_vault.get_secret("smb_pw");
    CHECK(sec.ok() && sec.value == "s3cr3t");
  }

  // 6. rescue_preserved_launcher_data rescues vault/profiles/tags from another drive.
  {
    const fs::path usb_launcher = tmp / "usb" / "Launchers" / "CrateBridge";
    const fs::path int_launcher = tmp / "internal" / "Launchers" / "CrateBridge";
    fs::create_directories(usb_launcher);
    fs::create_directories(int_launcher);

    AppSettings usb_s;
    SourceProfile sp;
    sp.id = "smb-1";
    sp.kind = SourceKind::Smb;
    sp.host = "192.168.1.50";
    sp.share = "Samples";
    usb_s.profiles.push_back(sp);
    usb_s.favorites.push_back(FavoriteEntry{false, "smb:smb-1", "smb-1", "", "Drums", "Drums", true});
    CHECK(usb_s.save_to_file((usb_launcher / "cratebridge-settings.json").string()).ok());
    CHECK(src_tags.save_to_file((usb_launcher / "cratebridge-tags.json").string()).ok());
    std::error_code cec;
    fs::copy_file(src_vault_path, usb_launcher / "cratebridge.vault", cec);
    CHECK(!cec);
    fs::copy_file(src_auto_path, usb_launcher / "cratebridge.autounlock", cec);
    CHECK(!cec);

    // Internal launcher has a stale settings file (profiles empty) and no vault.
    AppSettings stale_s;
    stale_s.preview_volume = 0.28f;
    CHECK(stale_s.save_to_file((int_launcher / "cratebridge-settings.json").string()).ok());

    CHECK(rescue_preserved_launcher_data(int_launcher.string(), {usb_launcher.string()}));
    CHECK(fs::exists(int_launcher / "cratebridge-settings.json.bak"));
    CHECK(fs::exists(int_launcher / "cratebridge.vault"));
    CHECK(fs::exists(int_launcher / "cratebridge.autounlock"));
    auto rescued_s = AppSettings::load_from_file((int_launcher / "cratebridge-settings.json").string());
    CHECK(rescued_s.ok() && rescued_s.value.profiles.size() == 1);
    // Already-populated target must NOT be overwritten on subsequent launches.
    CHECK(!rescue_preserved_launcher_data(int_launcher.string(), {usb_launcher.string()}));
  }

  // 7. AppUi::import_settings_from_node with LocalSource relative Node::id + browse_spots + vault reload.
  {
    const fs::path imp_drive = tmp / "imp_drive";
    const fs::path exp_dir = imp_drive / "ExportSettings";
    fs::create_directories(exp_dir);
    AppSettings exp_s;
    exp_s.preview_volume = 0.63f;
    exp_s.browse_spots["src_b"] = BrowseSpot{"sub_folder", 4, 88};
    SourceProfile imp_p;
    imp_p.id = "smb-9";
    imp_p.kind = SourceKind::Smb;
    imp_p.host = "192.168.1.51";
    imp_p.share = "BackupShare";
    exp_s.profiles.push_back(imp_p);
    auto bundle_res =
        export_settings_bundle_json(exp_s, src_tags, src_vault_path.string(), true);
    CHECK(bundle_res.ok());
    const fs::path bundle_file = exp_dir / "cratebridge-backup2.json";
    {
      std::ofstream bofs(bundle_file, std::ios::binary | std::ios::trunc);
      bofs << bundle_res.value;
      CHECK(static_cast<bool>(bofs));
    }

    AppState imp_state;
    imp_state.launcher_dir = (tmp / "imp_app").string();
    imp_state.settings_path = (tmp / "imp_app" / "cratebridge-settings.json").string();
    imp_state.tags_path = (tmp / "imp_app" / "cratebridge-tags.json").string();
    imp_state.vault_path = (tmp / "imp_app" / "cratebridge.vault").string();
    fs::create_directories(imp_state.launcher_dir);
    CredentialVault imp_vault(imp_state.vault_path,
                              (tmp / "imp_app" / "cratebridge.autounlock").string());
    CHECK(imp_vault.create_or_unlock("old-empty").ok());
    CHECK(imp_vault.is_unlocked());

    auto imp_audio = create_audio_output();
    PreviewCache imp_cache(8 * 1024 * 1024);
    PreviewPlayer imp_player(imp_cache, *imp_audio);
    DrmEvdevBackend imp_drm;
    imp_drm.initialize_headless(1280, 800, "test");
    RawMidiInput imp_midi;
    TransferQueue imp_tq;
    KitBuilder imp_kit("imp");
    auto imp_reg = SourceRegistry::create_default();
    AppServices imp_svc{&imp_reg, imp_audio.get(), &imp_cache, &imp_player, &imp_tq,
                        &imp_kit, &imp_vault, nullptr, &imp_drm, &imp_midi};
    AppUi imp_ui(imp_state, imp_svc);
    imp_ui.attach_display(&imp_drm);
    CHECK(imp_ui.initialize());

    auto ls = std::make_shared<LocalSource>(imp_drive.string(), "DriveImp");
    SourceProfile lpr;
    lpr.kind = SourceKind::Local;
    lpr.share = imp_drive.string();
    CHECK(ls->connect(lpr, {}).ok());
    Node rel_node{"ExportSettings/cratebridge-backup2.json",
                  "cratebridge-backup2.json",
                  "ExportSettings",
                  NodeKind::File,
                  fs::file_size(bundle_file)};
    imp_ui.import_settings_from_node(ls, true, imp_drive.string(), imp_drive.string(), rel_node);
    for (int i = 0; i < 60 && imp_state.settings.profiles.empty(); ++i) {
      std::this_thread::sleep_for(std::chrono::milliseconds(15));
      imp_ui.tick(16);
    }
    CHECK(imp_state.settings.profiles.size() == 1);
    CHECK(imp_state.settings.browse_spots["src_b"].dir_id == "sub_folder");
    CHECK(!imp_vault.is_unlocked());  // Vault locked after importing new CBVAULT1 blob.
    imp_ui.shutdown();
    auto saved_after_shutdown = AppSettings::load_from_file(imp_state.settings_path);
    CHECK(saved_after_shutdown.ok());
    CHECK(saved_after_shutdown.value.browse_spots["src_b"].dir_id == "sub_folder");
    imp_drm.shutdown();
  }

  // Reboot MPC marker persistence: keep on matching MPC pid, clear only when pid changes.
  {
    const fs::path rb_marker = tmp / "cratebridge.reboot-mpc-required";
    const fs::path rb_ready = tmp / "shim.ready";
    {
      std::ofstream(rb_marker) << "mpc_pid=4321\n";
      std::ofstream(rb_ready) << "abi=1\npid=4321\nw=800\nh=1280\n";
    }
    CHECK(AppUi::sync_reboot_mpc_marker(rb_marker.string(), rb_ready.string()));
    CHECK(fs::is_regular_file(rb_marker));
    {
      std::ofstream(rb_ready, std::ios::trunc) << "abi=1\npid=9876\nw=800\nh=1280\n";
    }
    CHECK(!AppUi::sync_reboot_mpc_marker(rb_marker.string(), rb_ready.string()));
    CHECK(!fs::is_regular_file(rb_marker));
  }

  fs::remove_all(tmp);
}

void test_new_folder_stem_trim_and_bank3() {
  const fs::path tmp = fs::temp_directory_path() / "cratebridge_test_f1_f3";
  fs::remove_all(tmp);
  fs::create_directories(tmp / "drv");

  // 1. validate_directory_name + LocalSource::create_directory
  {
    CHECK(!validate_directory_name("").ok());
    CHECK(!validate_directory_name("   ").ok());
    CHECK(!validate_directory_name(".").ok());
    CHECK(!validate_directory_name("..").ok());
    CHECK(!validate_directory_name("a/b").ok());
    CHECK(!validate_directory_name("a\\b").ok());
    CHECK(!validate_directory_name("bad:name").ok());
    CHECK(!validate_directory_name("trail.").ok());
    auto trim_ok = validate_directory_name("  MyStems  ");
    CHECK(trim_ok.ok() && trim_ok.value == "MyStems");

    LocalSource ls((tmp / "drv").string(), "User");
    SourceProfile prof;
    prof.kind = SourceKind::Local;
    prof.share = (tmp / "drv").string();
    CHECK(ls.connect(prof, {}).ok());
    CHECK(ls.create_directory(Node{"", "", "", NodeKind::Directory}, "Exports").ok());
    CHECK(fs::is_directory(tmp / "drv" / "Exports"));
    Error dup = ls.create_directory(Node{"", "", "", NodeKind::Directory}, "Exports");
    CHECK(!dup.ok() && dup.code == ErrorCode::AlreadyExists);
    Error bad = ls.create_directory(Node{"", "", "", NodeKind::Directory}, "bad*name");
    CHECK(!bad.ok() && bad.code == ErrorCode::InvalidPath);
    CHECK(ls.create_directory(Node{"Exports", "Exports", "", NodeKind::Directory}, "Nested").ok());
    CHECK(fs::is_directory(tmp / "drv" / "Exports" / "Nested"));
  }

  // 2 & 3. Modal New Folder + Per-stem S/E + Stems-only Bank 3 + discard fallback
  {
    AppState st;
    st.settings_path = (tmp / "settings.json").string();
    st.tags_path = (tmp / "tags.json").string();
    auto audio = create_audio_output();
    PreviewCache cache(1024 * 1024);
    PreviewPlayer player(cache, *audio);
    DrmEvdevBackend drm;
    drm.initialize_headless(1280, 800, "test");
    RawMidiInput midi;
    auto reg = SourceRegistry::create_default();
    AppServices svc;
    svc.registry = &reg;
    svc.audio = audio.get();
    svc.cache = &cache;
    svc.player = &player;
    svc.display = &drm;
    svc.rawmidi = &midi;
    AppUi ui(st, svc);
    ui.attach_display(&drm);
    CHECK(ui.initialize(1280, 800));

    // Modal New Folder: success auto-enters folder; empty/invalid/duplicate stay open in place.
    ui.open_copy_dest_folder_for_test((tmp / "drv").string(), "User", "");
    CHECK(!ui.create_copy_dest_folder_for_test("   "));
    CHECK(!ui.copy_dest_error_for_test().empty());
    CHECK(ui.copy_dest_cur_dir_for_test().empty());
    CHECK(!ui.create_copy_dest_folder_for_test("Bad?Dir"));
    CHECK(!ui.copy_dest_error_for_test().empty());
    CHECK(ui.copy_dest_cur_dir_for_test().empty());
    CHECK(!ui.create_copy_dest_folder_for_test("exports"));  // case-insensitive duplicate
    CHECK(!ui.copy_dest_error_for_test().empty());
    CHECK(ui.create_copy_dest_folder_for_test("  NewKit  "));
    CHECK(ui.copy_dest_error_for_test().empty());
    CHECK(ui.copy_dest_cur_dir_for_test() == "NewKit");
    CHECK(fs::is_directory(tmp / "drv" / "NewKit"));

    // Browse screen stays strictly Bank 1 <-> Bank 2.
    ui.select_source(SourceKind::Local);
    CHECK(ui.qlink_bank() == QLinkBank::Bank1);
    ui.toggle_qlink_bank();
    CHECK(ui.qlink_bank() == QLinkBank::Bank2);
    ui.toggle_qlink_bank();
    CHECK(ui.qlink_bank() == QLinkBank::Bank1);

    // Build two 0.5 s stereo stems for Stems screen.
    auto make_stem = [](const std::string& id, const std::string& lbl, bool already_saved) {
      StagedStem s;
      s.id = id;
      s.label = lbl;
      s.baked.sample_rate = 44100;
      s.baked.left.assign(22050, 0.25f);
      s.baked.right.assign(22050, 0.25f);
      s.baked_meta.sample_rate = 44100;
      s.baked_meta.channels = 2;
      s.baked_meta.frame_count = 22050;
      s.baked_meta.duration_sec = 0.5;
      s.saved = already_saved;
      return s;
    };
    ui.open_stems_screen();
    ui.set_stems_staged_outputs_for_test({
        make_stem("drums", "Drums", true),
        make_stem("bass", "Bass", true),
    });
    CHECK(ui.stems_selected_index() == 0);

    // Stems cycles Bank 1 -> Bank 2 -> Bank 3 -> Bank 1.
    ui.set_qlink_bank(QLinkBank::Bank1);
    ui.toggle_qlink_bank();
    CHECK(ui.qlink_bank() == QLinkBank::Bank2);
    ui.toggle_qlink_bank();
    CHECK(ui.qlink_bank() == QLinkBank::Bank3);

    // Bank 3 Q2/Q3/Q1/Q4 edit only selected stem [0], reset saved ONLY on [0], keep baked uncropped.
    CHECK(ui.adjust_selected_stem_start(20));
    CHECK(ui.adjust_selected_stem_end(-20));
    CHECK(ui.adjust_selected_stem_seek(50));
    CHECK(ui.adjust_selected_stem_zoom(4));
    const auto& outs = ui.stems_staged_outputs();
    CHECK(outs[0].start_ratio > 0.05f && outs[0].end_ratio < 0.95f);
    CHECK(outs[0].playhead_ratio >= outs[0].start_ratio &&
          outs[0].playhead_ratio <= outs[0].end_ratio);
    CHECK(outs[0].view_start > 0.0f || outs[0].view_end < 1.0f);
    CHECK(!outs[0].saved);
    CHECK(outs[1].saved);  // untouched saved stem stays saved
    CHECK(outs[0].baked.frames() == 22050u);  // non-destructive

    // Export slicing returns trimmed copy while keeping in-memory baked buffer full-length.
    auto exp_buf = AppUi::trim_stem_for_export(outs[0]);
    CHECK(exp_buf.ok());
    CHECK(exp_buf.value.frames() > 0u && exp_buf.value.frames() < outs[0].baked.frames());
    CHECK(outs[0].baked.frames() == 22050u);

    // Leaving Stems auto-resets Bank 3 -> Bank 1.
    ui.select_source(SourceKind::Local);
    CHECK(ui.qlink_bank() == QLinkBank::Bank1);

    // Discarding selected stem [0] advances selection to [1]; discarding [1] yields -1 + clean no-op.
    ui.open_stems_screen();
    ui.set_qlink_bank(QLinkBank::Bank3);
    ui.toggle_stem_discard(0);
    CHECK(ui.stems_selected_index() == 1);
    ui.toggle_stem_discard(1);
    CHECK(ui.stems_selected_index() == -1);
    CHECK(!ui.adjust_selected_stem_seek(1));
    CHECK(!ui.adjust_selected_stem_start(1));
    CHECK(!ui.adjust_selected_stem_end(-1));
    CHECK(!ui.adjust_selected_stem_zoom(1));

    // BpmKeyAnalyzer::transpose_key_name (minor preservation, sharp naming, 0-shift passthrough).
    CHECK(BpmKeyAnalyzer::transpose_key_name("Am", 3.0) == "Cm");
    CHECK(BpmKeyAnalyzer::transpose_key_name("Dm", -2.0) == "Cm");
    CHECK(BpmKeyAnalyzer::transpose_key_name("C", 1.0) == "C#");
    CHECK(BpmKeyAnalyzer::transpose_key_name("Bb", 0.0) == "Bb");
    CHECK(BpmKeyAnalyzer::transpose_key_name("F#m", -3.0) == "D#m");
    CHECK(BpmKeyAnalyzer::transpose_key_name("", 2.0).empty());

    // Toggle Next bank wraps Bank 3 -> Bank 1.
    ui.toggle_qlink_bank();
    CHECK(ui.qlink_bank() == QLinkBank::Bank1);
    ui.open_qlink_overlay_for_test();
    CHECK(ui.qlink_bank_label_text_for_test() == "Bank 1");
    ui.toggle_qlink_bank();
    ui.open_qlink_overlay_for_test();
    CHECK(ui.qlink_bank_label_text_for_test() == "Bank 2");
    ui.toggle_qlink_bank();
    ui.open_qlink_overlay_for_test();
    CHECK(ui.qlink_bank_label_text_for_test() == "Bank 3");
    ui.toggle_qlink_bank();

    // Live transposed key readout reflects Warp / Key to C / Pitch independently of BPM.
    SampleMusicalInfo ki;
    ki.bpm = 120.0;
    ki.bpm_confidence = 0.9f;
    ki.bpm_source = ValueSource::Metadata;
    ki.key = "Am";
    ki.key_confidence = 0.9f;
    ki.key_source = ValueSource::Metadata;
    ui.set_stems_source_info_for_test(ki);
    CHECK(ui.detected_key_readout_for_test() == "Am");
    st.settings.warp.bpm_warp_enabled = true;
    st.settings.warp.pitch_warp_enabled = true;
    st.settings.warp.target_key = "C";
    CHECK(ui.detected_key_readout_for_test() == "Cm");
    ui.handle_control_event(MappedEvent{ControlAction::AdjustPitchSemi, 2, false});
    CHECK(ui.detected_key_readout_for_test() == "Dm");
    st.settings.warp.target_bpm = 140.0;  // BPM must not affect transposed key
    CHECK(ui.detected_key_readout_for_test() == "Dm");
    st.settings.warp.bpm_warp_enabled = false;
    CHECK(ui.detected_key_readout_for_test() == "Am");

    // Modal New Folder "Create" label + Cancel back + remembered last folder + kb select/clear.
    ui.open_copy_dest_folder_for_test((tmp / "drv").string(), "User", "Exports");
    ui.begin_copy_dest_new_folder();
    CHECK(ui.copy_here_btn_text_for_test() == "Create");
    ui.cancel_copy_dest_new_folder();
    CHECK(ui.copy_here_btn_text_for_test() == "Copy here");
    ui.open_copy_name_keyboard_for_test();
    ui.click_kb_clear_for_test();
    CHECK(!ui.kb_select_all_pending_for_test());
    CHECK(ui.kb_input_bar_text_for_test().empty());
    ui.hide_keyboard_for_test();

    // Remembered last folder restores into "User / Exports" across modal reopen.
    st.settings.favorites.clear();
    ui.cancel_copy_dest_modal();
    ui.open_copy_dest_folder_for_test((tmp / "drv").string(), "User", "Exports");
    ui.record_last_save_dest_for_test();
    CHECK(st.settings.browse_spots.count("save_dest:__last__") == 1);
    CHECK(st.settings.browse_spots.at("save_dest:__last__").dir_id.find("Exports") !=
          std::string::npos);

    ui.shutdown();
    drm.shutdown();
  }

  fs::remove_all(tmp);
}

}  // namespace

int main() {
  test_path_safety_and_redaction();
  test_fake_source_and_network_save();
  test_source_registry_core_only();
  test_local_source_and_transfer_clash();
  test_afp_ipc_framing();
  test_audio_decode_resample_waveform_cache();
  test_warp_and_setting_sources();
  test_mpc_inspector_and_deps();
  test_vault_controls_ui_web_and_kit_builder();
  test_settings_bundle_export_import();
  test_new_folder_stem_trim_and_bank3();

  std::cout << "CrateBridge tests: " << g_checks << " checks, "
            << g_failures << " failures\n";
  return g_failures == 0 ? 0 : 1;
}
