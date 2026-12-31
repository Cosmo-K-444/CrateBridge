#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#ifndef _WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "core/app_state.hpp"
#include "core/app_updater.hpp"
#include "core/logger.hpp"
#include "core/settings_bundle.hpp"
#include "core/source_registry.hpp"
#include "kit-builder/kit_builder.hpp"
#include "local/local_source.hpp"
#include "platform/drm_evdev.hpp"
#include "platform/overlay_backend.hpp"
#include "platform/rawmidi_input.hpp"
#include "platform/ssh_debug_info.hpp"
#include "platform/vault.hpp"
#include "platform/web_companion.hpp"
#include "preview/alsa_output.hpp"
#include "preview/preview_cache.hpp"
#include "preview/preview_player.hpp"
#include "preview/shm_audio_output.hpp"
#include "transfer/transfer_queue.hpp"
#include "ui/app_ui.hpp"

namespace {
volatile std::sig_atomic_t g_stop_requested = 0;
volatile std::sig_atomic_t g_show_requested = 0;
void handle_signal(int) { g_stop_requested = 1; }
#ifndef _WIN32
void handle_usr1(int) { g_show_requested = 1; }
#endif

void write_heartbeat(const char* path) {
  std::ofstream ofs(path, std::ios::trunc);
  if (ofs) {
    ofs << static_cast<long long>(std::time(nullptr)) << '\n';
  }
}

std::string choose_persistent_dir(const std::string& explicit_settings_path,
                                  const std::string& log_file_path) {
  namespace fs = std::filesystem;
  if (!explicit_settings_path.empty()) {
    fs::path sp(explicit_settings_path);
    if (sp.has_parent_path()) return sp.parent_path().string();
  }
  if (!log_file_path.empty()) {
    fs::path lp(log_file_path);
    if (lp.has_parent_path()) return lp.parent_path().string();
  }
  return "/tmp";
}

#ifndef _WIN32
std::int64_t mono_ms_now() {
  struct timespec ts{};
  if (::clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
  return static_cast<std::int64_t>(ts.tv_sec) * 1000 +
         static_cast<std::int64_t>(ts.tv_nsec / 1000000L);
}

void log_tmp_stall(const char* fmt, ...) {
  static constexpr std::size_t kMaxStallBytes = 256u * 1024u;
  static std::size_t bytes_written = 0;
  static bool size_checked = false;
  static constexpr const char* kStallLogPath = "/tmp/cb-stall.log";
  if (!size_checked) {
    size_checked = true;
    struct stat st{};
    if (::stat(kStallLogPath, &st) == 0 && st.st_size > 0) {
      bytes_written = static_cast<std::size_t>(st.st_size);
    }
  }
  if (bytes_written >= kMaxStallBytes) return;
  int fd = ::open(kStallLogPath, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC | O_NONBLOCK, 0644);
  if (fd < 0) return;
  char line[320];
  int pos = std::snprintf(line, sizeof(line), "t=%lld ",
                          static_cast<long long>(mono_ms_now()));
  if (pos > 0 && static_cast<std::size_t>(pos) + 2u < sizeof(line)) {
    va_list ap;
    va_start(ap, fmt);
    int n = std::vsnprintf(line + pos, sizeof(line) - static_cast<std::size_t>(pos) - 1u, fmt, ap);
    va_end(ap);
    if (n > 0) {
      std::size_t avail = sizeof(line) - static_cast<std::size_t>(pos) - 1u;
      pos += (static_cast<std::size_t>(n) < avail) ? n : static_cast<int>(avail);
    }
    line[pos++] = '\n';
    ssize_t wr = ::write(fd, line, static_cast<std::size_t>(pos));
    if (wr > 0) bytes_written += static_cast<std::size_t>(wr);
  }
  ::close(fd);
}
#endif
}  // namespace

int main(int argc, char** argv) {
  std::signal(SIGINT, handle_signal);
  std::signal(SIGTERM, handle_signal);
#ifndef _WIN32
  std::signal(SIGUSR1, handle_usr1);
#endif

  const char* kHeartbeatPath = "/tmp/cratebridge.heartbeat";

  cratebridge::AppState state;
  bool self_check = false;
  bool allow_headless = false;
  std::string log_file_path;
  std::string explicit_shot_dir;
  std::string explicit_settings_path;
  for (int i = 1; i < argc; ++i) {
    std::string arg = argv[i];
    if (arg == "--version") {
      std::cout << cratebridge::AppUpdater::current_version() << '\n';
      return 0;
    }
    if (arg == "--self-check") self_check = true;
    else if (arg == "--headless") allow_headless = true;
    else if (arg == "--mode" && i + 1 < argc) {
      std::string m = argv[++i];
      state.health.mode = (m == "overlay") ? cratebridge::RunMode::OverlayAddIn
                                           : cratebridge::RunMode::StandaloneTakeover;
    } else if (arg == "--log" && i + 1 < argc) {
      log_file_path = argv[++i];
      cratebridge::Logger::instance().set_log_file(log_file_path);
    } else if (arg == "--screenshot-dir" && i + 1 < argc) {
      explicit_shot_dir = argv[++i];
    } else if (arg == "--settings" && i + 1 < argc) {
      explicit_settings_path = argv[++i];
    }
  }

  const std::string persist_dir = choose_persistent_dir(explicit_settings_path, log_file_path);
  state.launcher_dir = persist_dir;
  state.settings_path = explicit_settings_path.empty()
                            ? (std::filesystem::path(persist_dir) / "cratebridge-settings.json").string()
                            : explicit_settings_path;
  const std::filesystem::path settings_parent = std::filesystem::path(state.settings_path).parent_path();
  state.tags_path = (settings_parent.empty() ? std::filesystem::path("cratebridge-tags.json")
                                             : (settings_parent / "cratebridge-tags.json")).string();
  const std::string vault_path =
      (std::filesystem::path(persist_dir) / "cratebridge.vault").string();
  state.vault_path = vault_path;
  const std::string autounlock_path =
      (std::filesystem::path(persist_dir) / "cratebridge.autounlock").string();

  // Load persisted settings (profiles contain opaque vault keys only, never passwords).
  auto loaded = cratebridge::AppSettings::load_from_file(state.settings_path);
  std::error_code v_ec;
  const bool need_rescue =
      explicit_settings_path.empty() &&
      !std::filesystem::is_regular_file(vault_path, v_ec) &&
      (!loaded.ok() || loaded.value.profiles.empty());
  if (need_rescue) {
    std::vector<std::string> rescue_cands;
    for (const auto& drv : cratebridge::LocalSource::discover_drives()) {
      if (drv.present && !drv.mount_path.empty()) {
        rescue_cands.push_back(
            (std::filesystem::path(drv.mount_path) / "Launchers" / "CrateBridge").string());
      }
    }
    if (cratebridge::rescue_preserved_launcher_data(persist_dir, rescue_cands)) {
      cratebridge::Logger::instance().log(
          cratebridge::LogLevel::Info, "settings",
          "rescued preserved user data into " + persist_dir);
      loaded = cratebridge::AppSettings::load_from_file(state.settings_path);
    }
  }
  if (loaded.ok()) {
    state.settings = std::move(loaded.value);
    cratebridge::Logger::instance().log(
        cratebridge::LogLevel::Info, "settings",
        "loaded settings from " + state.settings_path +
            " profiles=" + std::to_string(state.settings.profiles.size()));
  } else if (loaded.error.code != cratebridge::ErrorCode::NotFound) {
    cratebridge::Logger::instance().log(
        cratebridge::LogLevel::Warn, "settings",
        "could not load " + state.settings_path + ": " + loaded.error.message);
  }
  auto loaded_tags = cratebridge::TagStore::load_from_file(state.tags_path);
  if (loaded_tags.ok()) {
    state.tags = std::move(loaded_tags.value);
  }

  if (!explicit_shot_dir.empty()) {
    state.settings.screenshot_dir = explicit_shot_dir;
  }

  auto reg = cratebridge::SourceRegistry::create_default();
  const bool overlay_mode = (state.health.mode == cratebridge::RunMode::OverlayAddIn);
  cratebridge::ShmAudioOutput* overlay_audio = nullptr;
  std::unique_ptr<cratebridge::AudioOutput> audio;
  if (overlay_mode) {
    auto shm_out = std::make_unique<cratebridge::ShmAudioOutput>(CB_AUD_SHM_PATH, allow_headless);
    overlay_audio = shm_out.get();
    audio = std::move(shm_out);
  } else {
    audio = cratebridge::create_audio_output();
  }
  cratebridge::PreviewCache cache(state.settings.cache_max_bytes);
  cratebridge::PreviewPlayer player(cache, *audio);
  cratebridge::TransferQueue transfers;
  cratebridge::KitBuilder kit("CrateBridgeKit");
  cratebridge::DrmEvdevBackend drm_display;
  cratebridge::OverlayBackend overlay_display;
  cratebridge::DisplayBackend* active_display = &drm_display;
  cratebridge::RawMidiInput rawmidi;
  cratebridge::CredentialVault vault(vault_path, autounlock_path);
  if (state.settings.vault_dont_ask_again && vault.is_dont_ask_again_enabled()) {
    cratebridge::Error auto_err = vault.try_auto_unlock();
    if (auto_err.ok()) {
      std::cout << "Vault auto-unlocked from saved local token.\n";
    } else {
      std::cout << "Vault auto-unlock skipped: " << auto_err.message << "\n";
    }
  }
  cratebridge::WebCompanionServer web(state, vault);

  if (overlay_mode) {
    // Co-resident overlay mode: never touch DRM, evdev, direct RawMIDI, or hardware ALSA.
    // Audio preview streams lock-free S32_LE stereo via /run/cratebridge-page/audio.shm,
    // falling back to visual silent clock automatically if consumer_active == 0.
    if (overlay_audio) {
      cratebridge::Error shm_err = overlay_audio->initialize_shm();
      if (!shm_err.ok()) {
        cratebridge::Logger::instance().log(
            cratebridge::LogLevel::Warn, "main",
            "Overlay audio SHM init skipped (visual fallback): " + shm_err.message);
      }
    }
    cratebridge::Error ov_err = overlay_display.initialize(CB_DS_DIR, 1280, 800, allow_headless);
    if (!ov_err.ok()) {
      std::cerr << "Overlay initialize error: " << ov_err.message << "\n";
      cratebridge::Logger::instance().log(
          cratebridge::LogLevel::Error, "main",
          "Overlay init failed: " + ov_err.message);
      return 1;
    }
    active_display = &overlay_display;
  } else {
    // Initialize DRM display BEFORE printing backend status.
    cratebridge::Error disp_err = drm_display.initialize();
    if (!disp_err.ok()) {
      std::cerr << "DRM initialize error: " << disp_err.message << "\n";
      if (self_check || allow_headless) {
        std::cout << "Explicit headless fallback requested: "
                  << (self_check ? "--self-check" : "--headless") << "\n";
        drm_display.initialize_headless(1280, 800, disp_err.message);
      } else {
        cratebridge::Logger::instance().log(
            cratebridge::LogLevel::Error, "main",
            "DRM init failed in live mode: " + disp_err.message);
        return 1;
      }
    }
  }

  const auto dm = active_display->mode();
  std::cout << "CrateBridge v" << state.health.version << "\n"
            << cratebridge::ssh_debug_guidance() << "\n"
            << "Vault notice: " << cratebridge::CredentialVault::kThreatModelNotice << "\n"
            << "Settings file: " << state.settings_path << "\n"
            << "Sources registered: " << reg.list().size() << "\n"
            << "Mode: " << (overlay_mode ? "overlay (shm-audio)" : "standalone takeover") << "\n"
            << "ALSA real hardware backend: " << (audio->is_real_hardware_backend() ? "yes" : "no (NullAudioOutput)") << "\n"
            << "Display backend: "
            << (overlay_mode ? "OverlayBackend (SHM)"
                             : (drm_display.is_real_hardware_backend() ? "DRM hardware" : "headless framebuffer"))
            << " card=" << dm.device_path
            << " phys=" << dm.physical_width << "x" << dm.physical_height
            << " logical=" << dm.width << "x" << dm.height
            << " rot90ccw=" << (dm.rotated_90_cw ? "yes" : "no")
            << " fmt=" << cratebridge::to_string(dm.format) << "\n"
            << "Touch input: " << (active_display->has_touch_device() ? active_display->touch_device_path() : "none") << "\n";

  if (!overlay_mode) {
    cratebridge::Error midi_err = rawmidi.open_preferred();
    std::cout << "ALSA RawMIDI: "
              << (midi_err.ok() ? rawmidi.active_port_name() : ("unavailable (" + midi_err.message + ")"))
              << "\n";
  } else {
    std::cout << "ALSA RawMIDI: forwarded via libcratebridge_dispswap.so\n";
  }

  cratebridge::AppServices services;
  services.registry = &reg;
  services.audio = audio.get();
  services.cache = &cache;
  services.player = &player;
  services.transfers = &transfers;
  services.kit = &kit;
  services.vault = &vault;
  services.web = &web;
  services.display = active_display;
  services.rawmidi = &rawmidi;

  cratebridge::AppUi ui(state, services);
  ui.set_overlay_mode(overlay_mode);

  // Guardrail: Web Companion HTTP handlers never touch LVGL widgets directly;
  // every callback queues work onto AppUi's main/UI thread queue.
  cratebridge::WebCallbacks web_cbs;
  web_cbs.on_profiles_changed = [&ui]() { ui.enqueue_web_refresh_ui(); };
  web_cbs.on_connect_profile = [&ui](const std::string& id) {
    ui.enqueue_web_connect_profile(id);
  };
  web_cbs.on_disconnect_profile = [&ui]() { ui.enqueue_web_disconnect_profile(); };
  web_cbs.on_disconnect_profile_id = [&ui](const std::string& id) {
    ui.enqueue_web_disconnect_profile_id(id);
  };
  web_cbs.on_vault_changed = [&ui]() { ui.enqueue_web_refresh_ui(); };
  web_cbs.on_tags_changed = [&ui]() { ui.enqueue_web_tags_changed(); };
  web.set_callbacks(std::move(web_cbs));

  if (!self_check && state.settings.web_companion_enabled) {
    const char* bind_host = state.settings.web_allow_lan ? "0.0.0.0" : "127.0.0.1";
    web.start(bind_host, state.settings.web_companion_port);
  }

  ui.initialize(dm.width, dm.height);

  if (self_check) {
    if (!overlay_mode) {
      cratebridge::Error ae = audio->open_preferred();
      std::cout << "ALSA open check: " << (ae.ok() ? audio->active_device().device_id : ae.message) << "\n";
    } else {
      const auto* hdr = overlay_audio ? overlay_audio->header() : nullptr;
      const std::uint32_t active_consumer = hdr ? cb_aud_atomic_load_u32(&hdr->consumer_active) : 0u;
      std::cout << "Overlay audio check: shm=" << CB_AUD_SHM_PATH
                << " consumer_active=" << active_consumer << "\n";
    }
    ui.shutdown();
    rawmidi.close();
    if (overlay_audio) overlay_audio->shutdown_shm();
    audio->close();
    active_display->shutdown();
    return 0;
  }

  // Healthy launch past self-check: clear pending update-verification marker and check releases.
  cratebridge::AppUpdater::clear_pending_verify(state.launcher_dir);
  ui.start_background_update_check();

  using clock = std::chrono::steady_clock;
  auto last_tick = clock::now();
  auto last_hb = last_tick;
  bool overlay_visible = overlay_mode;
  if (overlay_mode) {
    overlay_display.set_visible(true);
    if (overlay_audio) overlay_audio->set_overlay_visible(true);
  }
  write_heartbeat(kHeartbeatPath);

  while (!g_stop_requested && !ui.exit_requested() &&
         !ui.update_exit_requested() && !ui.uninstall_exit_requested()) {
    if (g_show_requested) {
      g_show_requested = 0;
      if (overlay_mode) {
        overlay_visible = !overlay_visible;
        rawmidi.reset_forwarded_state();
        overlay_display.set_visible(overlay_visible);
        if (overlay_audio) overlay_audio->set_overlay_visible(overlay_visible);
        if (!overlay_visible) {
          ui.release_idle_preview_memory();
        } else {
          ui.on_overlay_reentered();
        }
      }
    }
    if (overlay_mode && ui.hide_requested()) {
      ui.clear_hide_request();
      overlay_visible = false;
      rawmidi.reset_forwarded_state();
      overlay_display.set_visible(false);
      if (overlay_audio) overlay_audio->set_overlay_visible(false);
      ui.release_idle_preview_memory();
    }

    auto now = clock::now();
    auto elapsed_ms = static_cast<std::uint32_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(now - last_tick).count());
    if (elapsed_ms == 0) elapsed_ms = 1;
    last_tick = now;

    if (overlay_mode && !overlay_visible) {
      // Low-CPU hidden idle loop: no <dir>/open keep-alive, no LVGL redraws.
      ui.tick_hidden();
      if (std::chrono::duration_cast<std::chrono::milliseconds>(now - last_hb).count() >= 2000) {
        write_heartbeat(kHeartbeatPath);
        last_hb = now;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
      continue;
    }

#ifndef _WIN32
    const std::int64_t loop_t0 = mono_ms_now();
    std::int64_t drain_ms = 0, midi_ms = 0, ctrl_ms = 0;
    std::size_t chunk_cnt = 0, ev_cnt = 0;
#endif
    if (overlay_mode) {
      // Background keepalive thread refreshes <dir>/open while UI stays alive.
      overlay_display.note_ui_alive();
      if (overlay_audio) overlay_audio->beat_heartbeat();
      if (overlay_display.take_exit_request()) {
        ui.request_exit();
      }
#ifndef _WIN32
      const std::int64_t d0 = mono_ms_now();
#endif
      auto chunks = overlay_display.drain_midi_packets();
#ifndef _WIN32
      const std::int64_t d1 = mono_ms_now();
      drain_ms = d1 - d0;
      chunk_cnt = chunks.size();
#endif
      std::vector<cratebridge::MappedEvent> all_evs;
      for (const auto& chunk : chunks) {
        auto evs = rawmidi.feed_bytes_from(chunk.port_id, chunk.bytes.data(), chunk.bytes.size());
        all_evs.insert(all_evs.end(), evs.begin(), evs.end());
      }
      cratebridge::RawMidiInput::coalesce_qlink_events(all_evs);
#ifndef _WIN32
      const std::int64_t c0 = mono_ms_now();
      midi_ms = c0 - d1;
      ev_cnt = all_evs.size();
#endif
      for (const auto& ev : all_evs) {
        ui.handle_control_event(ev);
      }
#ifndef _WIN32
      ctrl_ms = mono_ms_now() - c0;
#endif
      overlay_display.note_ui_alive();
    } else {
      for (const auto& ev : rawmidi.poll_events()) {
        ui.handle_control_event(ev);
      }
    }
#ifndef _WIN32
    const std::int64_t t0 = mono_ms_now();
#endif
    ui.tick(elapsed_ms);
#ifndef _WIN32
    const std::int64_t t1 = mono_ms_now();
    const std::int64_t tick_ms = t1 - t0;
#endif

    if (std::chrono::duration_cast<std::chrono::milliseconds>(now - last_hb).count() >= 2000) {
      write_heartbeat(kHeartbeatPath);
      last_hb = now;
    }

    std::this_thread::sleep_for(std::chrono::milliseconds(16));
#ifndef _WIN32
    const std::int64_t sleep_ms = mono_ms_now() - t1;
    const std::int64_t work_ms = t1 - loop_t0;
    if (work_ms > 25 || drain_ms > 25 || midi_ms > 25 || ctrl_ms > 25 ||
        tick_ms > 25 || sleep_ms > 41) {
      const auto tp = ui.last_tick_profile();
      log_tmp_stall("stall work=%lld drain=%lld midi=%lld ctrl=%lld tick=%lld sleep=%lld "
                    "tp_d=%lld tp_q=%lld tp_s=%lld tp_p=%lld tp_lv=%lld chunks=%zu evs=%zu",
                    static_cast<long long>(work_ms), static_cast<long long>(drain_ms),
                    static_cast<long long>(midi_ms), static_cast<long long>(ctrl_ms),
                    static_cast<long long>(tick_ms), static_cast<long long>(sleep_ms),
                    static_cast<long long>(tp.drain_ms), static_cast<long long>(tp.qlink_ms),
                    static_cast<long long>(tp.seek_ms), static_cast<long long>(tp.playhead_ms),
                    static_cast<long long>(tp.lvgl_ms),
                    chunk_cnt, ev_cnt);
    }
#endif
  }

  const bool restart_for_update = ui.update_exit_requested();
  const bool uninstall_exit = ui.uninstall_exit_requested();
  ui.shutdown();
  web.stop();
  rawmidi.close();
  if (overlay_audio) overlay_audio->shutdown_shm();
  audio->close();
  active_display->shutdown();
  if (uninstall_exit) return 43;
  return restart_for_update ? 42 : 0;
}
