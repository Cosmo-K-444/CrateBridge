#include "ui/app_ui.hpp"

#include <algorithm>
#include <cstring>

#include "platform/drm_evdev.hpp"
#include "platform/vault.hpp"

#if CRATEBRIDGE_HAVE_LVGL
#include <lvgl.h>
#endif

namespace cratebridge {

namespace {
#if CRATEBRIDGE_HAVE_LVGL
DrmEvdevBackend* g_active_backend = nullptr;
AppUi* g_active_ui = nullptr;

void drm_flush_cb(lv_display_t* disp, const lv_area_t* area, std::uint8_t* px_map) {
  if (g_active_backend && g_active_backend->is_real_hardware_backend() && area && px_map) {
    int stride = area->x2 - area->x1 + 1;
    g_active_backend->flush_rect(area->x1, area->y1, area->x2, area->y2,
                                 reinterpret_cast<const std::uint32_t*>(px_map), stride);
  }
  lv_display_flush_ready(disp);
}

void evdev_read_cb(lv_indev_t*, lv_indev_data_t* data) {
  if (!data) return;
  TouchState ts{};
  if (g_active_backend) {
    g_active_backend->poll_touch(ts);
  }
  data->point.x = ts.x;
  data->point.y = ts.y;
  data->state = ts.pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

void exit_btn_event_cb(lv_event_t* e) {
  if (lv_event_get_code(e) == LV_EVENT_CLICKED && g_active_ui) {
    g_active_ui->request_exit();
  }
}
#endif
}  // namespace

AppUi::AppUi(AppState& state) : state_(state) {}

AppUi::~AppUi() { shutdown(); }

void AppUi::attach_display(DrmEvdevBackend* backend) {
  display_backend_ = backend;
}

bool AppUi::initialize(std::uint32_t width, std::uint32_t height) {
  if (initialized_) return true;
  exit_requested_ = false;
  // Partial draw buffer (40 rows) keeps memory modest on embedded targets.
  std::uint32_t buf_rows = std::min<std::uint32_t>(height, 40u);
  framebuffer_.assign(static_cast<std::size_t>(width) * buf_rows * 4u, 0);

#if CRATEBRIDGE_HAVE_LVGL
  g_active_backend = display_backend_;
  g_active_ui = this;

  lv_init();
  lv_display_t* disp = lv_display_create(static_cast<std::int32_t>(width),
                                         static_cast<std::int32_t>(height));
  lv_display_set_flush_cb(disp, drm_flush_cb);
  lv_display_set_buffers(disp, framebuffer_.data(), nullptr,
                         static_cast<std::uint32_t>(framebuffer_.size()),
                         LV_DISPLAY_RENDER_MODE_PARTIAL);

  if (display_backend_ && display_backend_->is_real_hardware_backend()) {
    lv_indev_t* indev = lv_indev_create();
    lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(indev, evdev_read_cb);
  }

  lv_obj_t* scr = lv_screen_active();
  lv_obj_set_style_bg_color(scr, lv_color_hex(0x14181F), 0);

  lv_obj_t* title = lv_label_create(scr);
  lv_label_set_text(title, "CrateBridge v0.1.0 — Local | SMB2/3 | AFP");
  lv_obj_set_style_text_color(title, lv_color_hex(0xE6EDF3), 0);
  lv_obj_align(title, LV_ALIGN_TOP_LEFT, 20, 18);

  // Prominent touch-friendly Exit / Return to MPC button (top-right).
  lv_obj_t* exit_btn = lv_button_create(scr);
  lv_obj_set_size(exit_btn, 210, 48);
  lv_obj_align(exit_btn, LV_ALIGN_TOP_RIGHT, -20, 10);
  lv_obj_set_style_bg_color(exit_btn, lv_color_hex(0xB43C3C), 0);
  lv_obj_add_event_cb(exit_btn, exit_btn_event_cb, LV_EVENT_CLICKED, nullptr);
  lv_obj_t* exit_lbl = lv_label_create(exit_btn);
  lv_label_set_text(exit_lbl, "Exit / Return to MPC");
  lv_obj_center(exit_lbl);

  lv_obj_t* status = lv_label_create(scr);
  lv_label_set_text(status, status_text_.empty()
                                ? "Core sources ready: Local | SMB2/3 | AFP helper"
                                : status_text_.c_str());
  lv_obj_set_style_text_color(status, lv_color_hex(0x4AD4A8), 0);
  lv_obj_align(status, LV_ALIGN_TOP_LEFT, 20, 66);
  status_label_ = status;

  lv_obj_t* warp_lbl = lv_label_create(scr);
  lv_label_set_text(warp_lbl, warp_indicator_.c_str());
  lv_obj_set_style_text_color(warp_lbl, lv_color_hex(0xEBB334), 0);
  lv_obj_align(warp_lbl, LV_ALIGN_TOP_LEFT, 20, 96);
  warp_label_ = warp_lbl;

  lv_obj_t* notice = lv_label_create(scr);
  lv_label_set_text(notice, CredentialVault::kThreatModelNotice);
  lv_obj_set_style_text_color(notice, lv_color_hex(0x9BA6B2), 0);
  lv_obj_align(notice, LV_ALIGN_BOTTOM_LEFT, 20, -14);

  lv_timer_handler();
#endif
  initialized_ = true;
  return true;
}

void AppUi::tick(std::uint32_t elapsed_ms) {
  if (!initialized_) return;
#if CRATEBRIDGE_HAVE_LVGL
  lv_tick_inc(elapsed_ms);
  lv_timer_handler();
#else
  (void)elapsed_ms;
#endif
}

void AppUi::shutdown() {
#if CRATEBRIDGE_HAVE_LVGL
  if (g_active_ui == this) g_active_ui = nullptr;
  if (g_active_backend == display_backend_) g_active_backend = nullptr;
#endif
  status_label_ = nullptr;
  warp_label_ = nullptr;
  initialized_ = false;
  framebuffer_.clear();
}

void AppUi::set_screen(UiScreen screen) { active_screen_ = screen; }

void AppUi::set_status_text(const std::string& text) {
  status_text_ = text;
#if CRATEBRIDGE_HAVE_LVGL
  if (status_label_) {
    lv_label_set_text(static_cast<lv_obj_t*>(status_label_), status_text_.c_str());
  }
#endif
}

void AppUi::show_warp_indicator(const std::string& text,
                                bool offer_signalsmith_switch) {
  warp_indicator_ = text;
  offer_signalsmith_switch_ = offer_signalsmith_switch;
#if CRATEBRIDGE_HAVE_LVGL
  if (warp_label_) {
    lv_label_set_text(static_cast<lv_obj_t*>(warp_label_), warp_indicator_.c_str());
  }
#endif
}

void AppUi::apply_manual_switch_to_signalsmith() {
  if (!offer_signalsmith_switch_) return;
  state_.settings.warp.engine = "signalsmith";
  offer_signalsmith_switch_ = false;
  warp_indicator_ = "Switched to Signalsmith Stretch (manual)";
#if CRATEBRIDGE_HAVE_LVGL
  if (warp_label_) {
    lv_label_set_text(static_cast<lv_obj_t*>(warp_label_), warp_indicator_.c_str());
  }
#endif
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
