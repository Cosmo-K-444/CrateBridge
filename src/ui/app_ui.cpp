#include "ui/app_ui.hpp"

#include <algorithm>
#include <cstring>

#include "platform/vault.hpp"

#if CRATEBRIDGE_HAVE_LVGL
#include <lvgl.h>
#endif

namespace cratebridge {

namespace {
#if CRATEBRIDGE_HAVE_LVGL
void headless_flush_cb(lv_display_t* disp, const lv_area_t*, std::uint8_t*) {
  lv_display_flush_ready(disp);
}
#endif
}  // namespace

AppUi::AppUi(AppState& state) : state_(state) {}

AppUi::~AppUi() { shutdown(); }

bool AppUi::initialize(std::uint32_t width, std::uint32_t height) {
  if (initialized_) return true;
  framebuffer_.assign(static_cast<std::size_t>(width) * height * 4u, 0);
#if CRATEBRIDGE_HAVE_LVGL
  lv_init();
  lv_display_t* disp = lv_display_create(static_cast<std::int32_t>(width),
                                         static_cast<std::int32_t>(height));
  lv_display_set_flush_cb(disp, headless_flush_cb);
  lv_display_set_buffers(disp, framebuffer_.data(), nullptr,
                         static_cast<std::uint32_t>(framebuffer_.size()),
                         LV_DISPLAY_RENDER_MODE_PARTIAL);

  lv_obj_t* scr = lv_screen_active();
  lv_obj_t* title = lv_label_create(scr);
  lv_label_set_text(title, "CrateBridge — Local | SMB2/3 | AFP");
  lv_obj_align(title, LV_ALIGN_TOP_LEFT, 16, 12);

  lv_obj_t* notice = lv_label_create(scr);
  lv_label_set_text(notice, CredentialVault::kThreatModelNotice);
  lv_obj_align(notice, LV_ALIGN_BOTTOM_LEFT, 16, -12);

  lv_timer_handler();
#endif
  initialized_ = true;
  return true;
}

void AppUi::shutdown() {
  initialized_ = false;
  framebuffer_.clear();
}

void AppUi::set_screen(UiScreen screen) { active_screen_ = screen; }

void AppUi::show_warp_indicator(const std::string& text,
                                bool offer_signalsmith_switch) {
  warp_indicator_ = text;
  offer_signalsmith_switch_ = offer_signalsmith_switch;
}

void AppUi::apply_manual_switch_to_signalsmith() {
  if (!offer_signalsmith_switch_) return;
  state_.settings.warp.engine = "signalsmith";
  offer_signalsmith_switch_ = false;
  warp_indicator_ = "Switched to Signalsmith Stretch (manual)";
}

void AppUi::handle_control_event(const MappedEvent& ev) {
  switch (ev.action) {
    case ControlAction::ToggleWarp:
      state_.settings.warp.bpm_warp_enabled = !state_.settings.warp.bpm_warp_enabled;
      state_.settings.warp.pitch_warp_enabled = !state_.settings.warp.pitch_warp_enabled;
      break;
    case ControlAction::AdjustTargetBpm:
      state_.settings.warp.target_bpm =
          std::clamp(state_.settings.warp.target_bpm + ev.value, 40.0, 220.0);
      break;
    default:
      break;
  }
}

std::string AppUi::vault_notice() const {
  return CredentialVault::kThreatModelNotice;
}

}  // namespace cratebridge
