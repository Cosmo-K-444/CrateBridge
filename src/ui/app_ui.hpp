#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/app_state.hpp"
#include "platform/control_map.hpp"

namespace cratebridge {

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
// Works with real LVGL widgets on both Linux DRM/evdev and headless host buffer.
class AppUi {
 public:
  explicit AppUi(AppState& state);
  ~AppUi();

  bool initialize(std::uint32_t width = 1280, std::uint32_t height = 800);
  void shutdown();

  void set_screen(UiScreen screen);
  UiScreen active_screen() const { return active_screen_; }

  void show_warp_indicator(const std::string& text, bool offer_signalsmith_switch);
  void apply_manual_switch_to_signalsmith();
  void handle_control_event(const MappedEvent& ev);

  bool is_initialized() const { return initialized_; }
  std::string last_warp_indicator() const { return warp_indicator_; }
  bool signalsmith_switch_offered() const { return offer_signalsmith_switch_; }
  std::string vault_notice() const;

 private:
  AppState& state_;
  UiScreen active_screen_ = UiScreen::Sources;
  bool initialized_ = false;
  std::string warp_indicator_;
  bool offer_signalsmith_switch_ = false;
  std::vector<std::uint8_t> framebuffer_;
};

}  // namespace cratebridge
