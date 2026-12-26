#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/app_state.hpp"
#include "platform/control_map.hpp"

namespace cratebridge {

class DrmEvdevBackend;

enum class UiScreen {
  Sources,
  Browse,
  PreviewWarp,
  Inspect,
  ImportQueue,
  KitBuilder,
  SettingsVault,
};

// LVGL full-screen/overlay UI (software rendering, touchscreen primary).
// Wires display flush + evdev touch callbacks when attached to a live
// DrmEvdevBackend, and also works headless for unit tests.
class AppUi {
 public:
  explicit AppUi(AppState& state);
  ~AppUi();

  void attach_display(DrmEvdevBackend* backend);

  bool initialize(std::uint32_t width = 1280, std::uint32_t height = 800);
  void shutdown();
  void tick(std::uint32_t elapsed_ms);

  void set_screen(UiScreen screen);
  UiScreen active_screen() const { return active_screen_; }

  void request_exit() { exit_requested_ = true; }
  bool exit_requested() const { return exit_requested_; }

  void set_status_text(const std::string& text);
  void show_warp_indicator(const std::string& text, bool offer_signalsmith_switch);
  void apply_manual_switch_to_signalsmith();
  void handle_control_event(const MappedEvent& ev);

  bool is_initialized() const { return initialized_; }
  std::string last_warp_indicator() const { return warp_indicator_; }
  bool signalsmith_switch_offered() const { return offer_signalsmith_switch_; }
  std::string vault_notice() const;

 private:
  AppState& state_;
  DrmEvdevBackend* display_backend_ = nullptr;
  void* status_label_ = nullptr;  // lv_obj_t* when CRATEBRIDGE_HAVE_LVGL == 1
  void* warp_label_ = nullptr;    // lv_obj_t* when CRATEBRIDGE_HAVE_LVGL == 1
  UiScreen active_screen_ = UiScreen::Sources;
  bool initialized_ = false;
  bool exit_requested_ = false;
  std::string status_text_;
  std::string warp_indicator_;
  bool offer_signalsmith_switch_ = false;
  std::vector<std::uint8_t> framebuffer_;
};

}  // namespace cratebridge
