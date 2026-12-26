#include <csignal>
#include <iostream>
#include <string>

#include "core/app_state.hpp"
#include "core/logger.hpp"
#include "core/source_registry.hpp"
#include "platform/drm_evdev.hpp"
#include "platform/ssh_debug_info.hpp"
#include "platform/vault.hpp"
#include "platform/web_companion.hpp"
#include "preview/alsa_output.hpp"
#include "ui/app_ui.hpp"

namespace {
volatile std::sig_atomic_t g_stop_requested = 0;
void handle_signal(int) { g_stop_requested = 1; }
}  // namespace

int main(int argc, char** argv) {
  std::signal(SIGINT, handle_signal);
  std::signal(SIGTERM, handle_signal);

  cratebridge::AppState state;
  bool self_check = false;
  for (int i = 1; i < argc; ++i) {
    std::string arg = argv[i];
    if (arg == "--self-check") self_check = true;
    else if (arg == "--mode" && i + 1 < argc) {
      std::string m = argv[++i];
      state.health.mode = (m == "overlay") ? cratebridge::RunMode::OverlayAddIn
                                           : cratebridge::RunMode::StandaloneTakeover;
    } else if (arg == "--log" && i + 1 < argc) {
      cratebridge::Logger::instance().set_log_file(argv[++i]);
    }
  }

  auto reg = cratebridge::SourceRegistry::create_default();
  auto audio = cratebridge::create_audio_output();
  cratebridge::DrmEvdevBackend display;
  cratebridge::CredentialVault vault("cratebridge.vault", "cratebridge.autounlock");
  cratebridge::AppUi ui(state);

  std::cout << "CrateBridge v" << state.health.version << "\n"
            << cratebridge::ssh_debug_guidance() << "\n"
            << "Vault notice: " << cratebridge::CredentialVault::kThreatModelNotice << "\n"
            << "Sources registered: " << reg.list().size() << "\n"
            << "ALSA real hardware backend: " << (audio->is_real_hardware_backend() ? "yes" : "no (NullAudioOutput)") << "\n"
            << "DRM real hardware backend: " << (display.is_real_hardware_backend() ? "yes" : "no (headless framebuffer)") << "\n";

  if (self_check) {
    display.initialize();
    ui.initialize(display.mode().width, display.mode().height);
    audio->open_preferred();
    // Always close ALSA before exit / MPC restore.
    audio->close();
    ui.shutdown();
    display.shutdown();
    return 0;
  }

  cratebridge::WebCompanionServer web(state, vault);
  if (state.settings.web_companion_enabled) {
    web.start("127.0.0.1", state.settings.web_companion_port);
  }
  display.initialize();
  ui.initialize(display.mode().width, display.mode().height);

  while (!g_stop_requested) {
    // Headless event loop exit for non-interactive hosts.
    break;
  }

  web.stop();
  audio->close();
  ui.shutdown();
  display.shutdown();
  return 0;
}
