#include "ui/app_ui.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <sstream>

#include "core/logger.hpp"
#include "core/path_safety.hpp"
#include "core/source_registry.hpp"
#include "kit-builder/kit_builder.hpp"
#include "local/local_source.hpp"
#include "mpc-files/dependency_resolver.hpp"
#include "mpc-files/mpc_inspector.hpp"
#include "platform/drm_evdev.hpp"
#include "platform/rawmidi_input.hpp"
#include "platform/screenshot.hpp"
#include "platform/ssh_debug_info.hpp"
#include "platform/vault.hpp"
#include "platform/web_companion.hpp"
#include "preview/alsa_output.hpp"
#include "preview/audio_decoder.hpp"
#include "preview/bpm_key_analyzer.hpp"
#include "preview/preview_cache.hpp"
#include "preview/preview_player.hpp"
#include "preview/xpj_target_reader.hpp"
#include "transfer/transfer_queue.hpp"

#if CRATEBRIDGE_HAVE_LVGL
#include <lvgl.h>
#endif

namespace cratebridge {

namespace fs = std::filesystem;

namespace {

std::string format_size(std::uint64_t bytes) {
  char buf[32];
  if (bytes >= 1024ull * 1024ull) {
    std::snprintf(buf, sizeof(buf), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
  } else if (bytes >= 1024ull) {
    std::snprintf(buf, sizeof(buf), "%.0f KB", static_cast<double>(bytes) / 1024.0);
  } else {
    std::snprintf(buf, sizeof(buf), "%llu B", static_cast<unsigned long long>(bytes));
  }
  return std::string(buf);
}

std::string node_badge(const Node& n) {
  if (n.kind == NodeKind::Directory || n.kind == NodeKind::Root) return "[DIR]";
  if (n.kind == NodeKind::Symlink) return "[LNK]";
  std::string ext = lowercase_extension(n.name);
  if (ext == ".wav") return "[WAV]";
  if (ext == ".aif" || ext == ".aiff") return "[AIF]";
  if (ext == ".flac") return "[FLC]";
  if (ext == ".mp3") return "[MP3]";
  if (ext == ".ogg") return "[OGG]";
  if (ext == ".xpj") return "[XPJ]";
  if (ext == ".xpm") return "[XPM]";
  if (ext == ".xpn") return "[XPN]";
  if (ext == ".mid" || ext == ".midi") return "[MID]";
  return "[FIL]";
}

bool is_audio_node(const Node& n) {
  if (n.kind != NodeKind::File) return false;
  std::string ext = lowercase_extension(n.name);
  return ext == ".wav" || ext == ".aif" || ext == ".aiff" ||
         ext == ".flac" || ext == ".mp3" || ext == ".ogg";
}

bool is_mpc_node(const Node& n) {
  if (n.kind != NodeKind::File) return false;
  return detect_mpc_file_kind(n.name) != MpcFileKind::Unknown;
}

std::string choose_local_export_dir() {
  auto drives = LocalSource::discover_drives();
  for (const auto& d : drives) {
    if (d.present && !d.read_only) {
      return d.mount_path + "/CrateBridgeImports";
    }
  }
  return (fs::current_path() / "CrateBridgeImports").string();
}

#if CRATEBRIDGE_HAVE_LVGL
// Color palette (touch-first dark theme, crisp high contrast on 1280x800).
constexpr std::uint32_t kColBg = 0x12161C;
constexpr std::uint32_t kColPanel = 0x1A2029;
constexpr std::uint32_t kColBar = 0x161B23;
constexpr std::uint32_t kColCard = 0x222A36;
constexpr std::uint32_t kColBorder = 0x313C4C;
constexpr std::uint32_t kColText = 0xE6EDF3;
constexpr std::uint32_t kColMuted = 0x9BA6B2;
constexpr std::uint32_t kColAccent = 0x39B990;
constexpr std::uint32_t kColWarn = 0xEBB334;
constexpr std::uint32_t kColDanger = 0xB43C3C;
constexpr std::uint32_t kColBtn = 0x2A3443;

lv_obj_t* make_btn(lv_obj_t* parent, const char* text, int w, int h,
                   std::uint32_t bg, lv_event_cb_t cb, void* user_data) {
  lv_obj_t* b = lv_button_create(parent);
  if (w > 0 && h > 0) lv_obj_set_size(b, w, h);
  lv_obj_set_style_bg_color(b, lv_color_hex(bg), 0);
  lv_obj_set_style_border_width(b, 1, 0);
  lv_obj_set_style_border_color(b, lv_color_hex(kColBorder), 0);
  lv_obj_set_style_radius(b, 6, 0);
  lv_obj_set_style_pad_hor(b, 8, 0);
  lv_obj_set_style_pad_ver(b, 4, 0);
  if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, user_data);
  lv_obj_t* lbl = lv_label_create(b);
  lv_label_set_text(lbl, text);
  lv_obj_set_style_text_color(lbl, lv_color_hex(kColText), 0);
  lv_obj_center(lbl);
  return b;
}

void drm_flush_cb(lv_display_t* disp, const lv_area_t* area, std::uint8_t* px_map) {
  auto* backend = static_cast<DrmEvdevBackend*>(lv_display_get_user_data(disp));
  if (backend && backend->is_real_hardware_backend() && area && px_map) {
    int stride = area->x2 - area->x1 + 1;
    backend->flush_rect(area->x1, area->y1, area->x2, area->y2,
                        reinterpret_cast<const std::uint32_t*>(px_map), stride);
  }
  lv_display_flush_ready(disp);
}

void evdev_read_cb(lv_indev_t* indev, lv_indev_data_t* data) {
  if (!data) return;
  TouchState ts{};
  auto* backend = static_cast<DrmEvdevBackend*>(lv_indev_get_user_data(indev));
  if (backend) backend->poll_touch(ts);
  data->point.x = ts.x;
  data->point.y = ts.y;
  data->state = ts.pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

std::string ta_text(void* ptr) {
  if (!ptr) return {};
  const char* s = lv_textarea_get_text(static_cast<lv_obj_t*>(ptr));
  return s ? std::string(s) : std::string{};
}

#endif  // CRATEBRIDGE_HAVE_LVGL

}  // namespace

AppUi::AppUi(AppState& state, AppServices services)
    : state_(state), svc_(services) {}

AppUi::~AppUi() { shutdown(); }

void AppUi::attach_display(DrmEvdevBackend* backend) {
  svc_.display = backend;
}

void AppUi::set_services(AppServices services) {
  svc_ = services;
}

void AppUi::enqueue_worker_task(std::function<void()> fn) {
  if (worker_busy_.load()) {
    set_status_text("Busy — waiting for current operation to finish...");
    return;
  }
  if (worker_thread_.joinable()) {
    worker_thread_.join();
  }
  worker_busy_.store(true);
  worker_thread_ = std::thread([this, task = std::move(fn)]() {
    task();
    worker_busy_.store(false);
  });
}

void AppUi::post_ui_update(std::function<void()> fn) {
  std::lock_guard<std::mutex> lock(ui_queue_mutex_);
  ui_updates_.push_back(std::move(fn));
}

void AppUi::drain_ui_updates() {
  std::vector<std::function<void()>> batch;
  {
    std::lock_guard<std::mutex> lock(ui_queue_mutex_);
    if (ui_updates_.empty()) return;
    batch.swap(ui_updates_);
  }
  for (auto& fn : batch) {
    fn();
  }
}

void AppUi::stop_worker() {
  if (worker_thread_.joinable()) {
    worker_thread_.join();
  }
  worker_busy_.store(false);
}

bool AppUi::initialize(std::uint32_t width, std::uint32_t height) {
  if (initialized_) return true;
  exit_requested_ = false;
  std::uint32_t buf_rows = std::min<std::uint32_t>(height, 40u);
  framebuffer_.assign(static_cast<std::size_t>(width) * buf_rows * 4u, 0);

#if CRATEBRIDGE_HAVE_LVGL
  lv_init();
  lv_display_t* disp = lv_display_create(static_cast<std::int32_t>(width),
                                         static_cast<std::int32_t>(height));
  lv_display_set_user_data(disp, svc_.display);
  lv_display_set_flush_cb(disp, drm_flush_cb);
  lv_display_set_buffers(disp, framebuffer_.data(), nullptr,
                         static_cast<std::uint32_t>(framebuffer_.size()),
                         LV_DISPLAY_RENDER_MODE_PARTIAL);

  if (svc_.display && svc_.display->is_real_hardware_backend()) {
    lv_indev_t* indev = lv_indev_create();
    lv_indev_set_user_data(indev, svc_.display);
    lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(indev, evdev_read_cb);
    ind_ctx_ = indev;
  }

  build_layout(width, height);
  update_top_bar();
  update_transport_labels();
  rebuild_kit_grid();
  rebuild_mount_list();
  refresh_diagnostics();
  lv_timer_handler();
#endif

  initialized_ = true;
  if (svc_.registry) {
    select_source(SourceKind::Local);
  }
  return true;
}

void AppUi::build_layout(std::uint32_t width, std::uint32_t height) {
#if CRATEBRIDGE_HAVE_LVGL
  const int W = static_cast<int>(width);
  const int H = static_cast<int>(height);
  const int kTopH = 64;
  const int kBotH = 108;
  const int kSideW = 190;
  const int kMidH = H - kTopH - kBotH;
  const int kMainW = W - kSideW;

  lv_obj_t* scr = lv_screen_active();
  lv_obj_set_style_bg_color(scr, lv_color_hex(kColBg), 0);
  lv_obj_set_style_text_color(scr, lv_color_hex(kColText), 0);
  lv_obj_set_scrollable(scr, false);

  // ---------------- TOP BAR (64 px) ----------------
  lv_obj_t* top = lv_obj_create(scr);
  lv_obj_set_size(top, W, kTopH);
  lv_obj_align(top, LV_ALIGN_TOP_LEFT, 0, 0);
  lv_obj_set_style_bg_color(top, lv_color_hex(kColBar), 0);
  lv_obj_set_style_border_width(top, 1, 0);
  lv_obj_set_style_border_color(top, lv_color_hex(kColBorder), 0);
  lv_obj_set_style_radius(top, 0, 0);
  lv_obj_set_style_pad_all(top, 0, 0);
  lv_obj_set_scrollable(top, false);

  lv_obj_t* title = lv_label_create(top);
  lv_label_set_text(title, "CrateBridge");
  lv_obj_set_style_text_font(title, &lv_font_montserrat_20, 0);
  lv_obj_set_style_text_color(title, lv_color_hex(kColAccent), 0);
  lv_obj_align(title, LV_ALIGN_LEFT_MID, 16, -10);

  lv_obj_t* bc = lv_label_create(top);
  lv_label_set_text(bc, "Local /");
  lv_obj_set_style_text_color(bc, lv_color_hex(kColMuted), 0);
  lv_obj_set_width(bc, 360);
  lv_label_set_long_mode(bc, LV_LABEL_LONG_MODE_DOTS);
  lv_obj_align(bc, LV_ALIGN_LEFT_MID, 16, 15);
  breadcrumb_label_ = bc;

  // Top-bar layout (1280px wide, 12px gaps, zero overlap):
  //   Warp pill:      x=552..728  (w=176, right offset=-552)
  //   Vault | Web:    x=740..970  (w=230, right offset=-310)
  //   Shot button:    x=982..1066 (w=84,  right offset=-214)
  //   Exit / MPC:     x=1078..1268 (w=190, right offset=-12)
  lv_obj_t* pill = make_btn(
      top, "Warp: R3", 176, 40, kColCard,
      [](lv_event_t* e) {
        auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
        if (!self) return;
        if (self->state_.settings.warp.engine == "rubberband_r3") {
          self->state_.settings.warp.engine = "signalsmith";
          self->offer_signalsmith_switch_ = false;
          self->show_warp_indicator("Engine: Signalsmith (manual)", false);
        } else {
          self->state_.settings.warp.engine = "rubberband_r3";
          self->show_warp_indicator("Engine: Rubber Band R3", false);
        }
        self->update_top_bar();
      },
      this);
  lv_obj_align(pill, LV_ALIGN_RIGHT_MID, -552, 0);
  warp_pill_btn_ = pill;
  warp_pill_label_ = lv_obj_get_child(pill, 0);

  lv_obj_t* vwl = lv_label_create(top);
  lv_label_set_text(vwl, "Vault: Locked | Web: off");
  lv_obj_set_style_text_color(vwl, lv_color_hex(kColMuted), 0);
  lv_obj_set_width(vwl, 230);
  lv_label_set_long_mode(vwl, LV_LABEL_LONG_MODE_DOTS);
  lv_obj_align(vwl, LV_ALIGN_RIGHT_MID, -310, 0);
  vault_web_label_ = vwl;

  lv_obj_t* shot_btn = make_btn(
      top, "Shot", 84, 44, kColBtn,
      [](lv_event_t* e) {
        auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
        if (self) self->trigger_screenshot();
      },
      this);
  lv_obj_align(shot_btn, LV_ALIGN_RIGHT_MID, -214, 0);

  lv_obj_t* exit_btn = make_btn(
      top, "Exit / Return to MPC", 190, 44, kColDanger,
      [](lv_event_t* e) {
        auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
        if (self) self->request_exit();
      },
      this);
  lv_obj_align(exit_btn, LV_ALIGN_RIGHT_MID, -12, 0);

  // ---------------- LEFT SIDEBAR (190 px) ----------------
  lv_obj_t* side = lv_obj_create(scr);
  lv_obj_set_size(side, kSideW, kMidH);
  lv_obj_align(side, LV_ALIGN_TOP_LEFT, 0, kTopH);
  lv_obj_set_style_bg_color(side, lv_color_hex(kColPanel), 0);
  lv_obj_set_style_border_width(side, 1, 0);
  lv_obj_set_style_border_color(side, lv_color_hex(kColBorder), 0);
  lv_obj_set_style_radius(side, 0, 0);
  lv_obj_set_style_pad_all(side, 10, 0);
  lv_obj_set_flex_flow(side, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(side, 10, 0);
  lv_obj_set_scrollable(side, false);

  auto add_side = [&](const char* label, std::uint32_t col, lv_event_cb_t cb) {
    make_btn(side, label, kSideW - 22, 54, col, cb, this);
  };
  add_side("Local Storage", kColBtn, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->select_source(SourceKind::Local);
  });
  add_side("SMB2/3 Share", kColBtn, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->select_source(SourceKind::Smb);
  });
  add_side("AFP Helper", kColBtn, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->select_source(SourceKind::Afp);
  });
  add_side("Kit Builder", kColCard, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->set_screen(UiScreen::KitBuilder);
  });
  add_side("Mounts / Vault", kColCard, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->set_screen(UiScreen::MountsVault);
  });
  add_side("Diagnostics", kColCard, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    self->refresh_diagnostics();
    self->set_screen(UiScreen::Diagnostics);
  });

  // ---------------- CENTER CONTAINERS ----------------
  auto make_center = [&]() {
    lv_obj_t* p = lv_obj_create(scr);
    lv_obj_set_size(p, kMainW, kMidH);
    lv_obj_align(p, LV_ALIGN_TOP_LEFT, kSideW, kTopH);
    lv_obj_set_style_bg_color(p, lv_color_hex(kColBg), 0);
    lv_obj_set_style_border_width(p, 0, 0);
    lv_obj_set_style_radius(p, 0, 0);
    lv_obj_set_style_pad_all(p, 12, 0);
    return p;
  };

  // 1) BROWSE PANEL
  lv_obj_t* pb = make_center();
  panel_browse_ = pb;
  lv_obj_set_scrollable(pb, false);

  lv_obj_t* brow_bar = lv_obj_create(pb);
  lv_obj_set_size(brow_bar, kMainW - 24, 48);
  lv_obj_align(brow_bar, LV_ALIGN_TOP_LEFT, 0, 0);
  lv_obj_set_style_bg_opa(brow_bar, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(brow_bar, 0, 0);
  lv_obj_set_style_pad_all(brow_bar, 0, 0);
  lv_obj_set_flex_flow(brow_bar, LV_FLEX_FLOW_ROW);
  lv_obj_set_style_pad_column(brow_bar, 8, 0);
  lv_obj_set_scrollable(brow_bar, false);

  make_btn(brow_bar, "< Up", 88, 44, kColBtn, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->navigate_up();
  }, this);
  make_btn(brow_bar, "Open", 92, 44, kColBtn, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->open_selected();
  }, this);
  make_btn(brow_bar, "Import / Copy", 150, 44, kColAccent, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->trigger_copy_selected();
  }, this);
  make_btn(brow_bar, "Save / Overwrite", 170, 44, kColCard, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->trigger_network_save_selected(false);
  }, this);
  make_btn(brow_bar, "Inspect", 104, 44, kColBtn, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->trigger_inspect_selected();
  }, this);
  lv_obj_t* xpj_btn = make_btn(brow_bar, "Use .xpj Target", 155, 44, kColCard, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->trigger_inspect_selected();
  }, this);
  xpj_target_btn_ = xpj_btn;

  lv_obj_t* fl = lv_obj_create(pb);
  lv_obj_set_size(fl, kMainW - 360, kMidH - 110);
  lv_obj_align(fl, LV_ALIGN_TOP_LEFT, 0, 56);
  lv_obj_set_style_bg_color(fl, lv_color_hex(kColPanel), 0);
  lv_obj_set_style_border_color(fl, lv_color_hex(kColBorder), 0);
  lv_obj_set_style_pad_all(fl, 6, 0);
  lv_obj_set_style_pad_row(fl, 4, 0);
  lv_obj_set_flex_flow(fl, LV_FLEX_FLOW_COLUMN);
  file_list_ = fl;

  lv_obj_t* detail_card = lv_obj_create(pb);
  lv_obj_set_size(detail_card, 326, kMidH - 110);
  lv_obj_align(detail_card, LV_ALIGN_TOP_RIGHT, 0, 56);
  lv_obj_set_style_bg_color(detail_card, lv_color_hex(kColPanel), 0);
  lv_obj_set_style_border_color(detail_card, lv_color_hex(kColBorder), 0);
  lv_obj_set_style_pad_all(detail_card, 12, 0);

  lv_obj_t* detail_lbl = lv_label_create(detail_card);
  lv_label_set_text(detail_lbl, "Select a file or folder.\n\nNo delete, rename, move,\nor sync in CrateBridge.");
  lv_obj_set_width(detail_lbl, 298);
  lv_label_set_long_mode(detail_lbl, LV_LABEL_LONG_MODE_WRAP);
  lv_obj_set_style_text_color(detail_lbl, lv_color_hex(kColText), 0);
  file_detail_label_ = detail_lbl;

  lv_obj_t* st_lbl = lv_label_create(pb);
  lv_label_set_text(st_lbl, status_text_.empty() ? "Ready." : status_text_.c_str());
  lv_obj_set_style_text_color(st_lbl, lv_color_hex(kColAccent), 0);
  lv_obj_set_width(st_lbl, kMainW - 24);
  lv_label_set_long_mode(st_lbl, LV_LABEL_LONG_MODE_DOTS);
  lv_obj_align(st_lbl, LV_ALIGN_BOTTOM_LEFT, 0, -2);
  status_label_ = st_lbl;

  // 2) KIT BUILDER PANEL
  lv_obj_t* pk = make_center();
  panel_kit_ = pk;
  lv_obj_set_hidden(pk, true);
  lv_obj_set_scrollable(pk, false);

  lv_obj_t* khdr = lv_label_create(pk);
  lv_label_set_text(khdr, "Kit Builder — Standalone .xpm + _[ProgramData] only (full Expansions deferred)");
  lv_obj_set_style_text_font(khdr, &lv_font_montserrat_16, 0);
  lv_obj_set_style_text_color(khdr, lv_color_hex(kColText), 0);
  lv_obj_align(khdr, LV_ALIGN_TOP_LEFT, 0, 0);

  lv_obj_t* kn_ta = lv_textarea_create(pk);
  lv_textarea_set_one_line(kn_ta, true);
  lv_textarea_set_text(kn_ta, svc_.kit ? svc_.kit->kit_name().c_str() : "CrateBridgeKit");
  lv_obj_set_size(kn_ta, 280, 44);
  lv_obj_align(kn_ta, LV_ALIGN_TOP_LEFT, 0, 32);
  lv_obj_add_event_cb(kn_ta, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    if (lv_event_get_code(e) == LV_EVENT_FOCUSED) {
      self->show_keyboard_for(lv_event_get_target(e));
    }
  }, LV_EVENT_FOCUSED, this);
  kit_name_ta_ = kn_ta;

  lv_obj_t* clr_btn = make_btn(pk, "Clear Selected Pad", 180, 44, kColBtn, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    if (self->svc_.kit) self->svc_.kit->clear_pad(self->selected_kit_pad_);
    self->rebuild_kit_grid();
  }, this);
  lv_obj_align_to(clr_btn, kn_ta, LV_ALIGN_OUT_RIGHT_MID, 12, 0);

  lv_obj_t* exp_btn = make_btn(pk, "Export Standalone .xpm Kit", 260, 44, kColAccent, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    if (!self->svc_.kit || !self->active_source_) {
      self->set_status_text("Select a source and assign samples first.");
      return;
    }
    std::string kname = ta_text(self->kit_name_ta_);
    if (!kname.empty()) self->svc_.kit->set_kit_name(kname);
    std::string out_dir = choose_local_export_dir() + "/Kits";
    self->enqueue_worker_task([self, out_dir]() {
      Error err = self->svc_.kit->export_standalone_kit(*self->active_source_, out_dir);
      self->post_ui_update([self, err, out_dir]() {
        std::string msg = err.ok() ? ("Exported kit to " + out_dir)
                                   : ("Kit export failed: " + err.message);
        self->set_status_text(msg);
        if (self->kit_status_label_) {
          lv_label_set_text(static_cast<lv_obj_t*>(self->kit_status_label_), msg.c_str());
        }
      });
    });
  }, this);
  lv_obj_align(exp_btn, LV_ALIGN_TOP_RIGHT, 0, 32);

  lv_obj_t* kg = lv_obj_create(pk);
  lv_obj_set_size(kg, kMainW - 24, 410);
  lv_obj_align(kg, LV_ALIGN_TOP_LEFT, 0, 88);
  lv_obj_set_style_bg_color(kg, lv_color_hex(kColPanel), 0);
  lv_obj_set_style_border_color(kg, lv_color_hex(kColBorder), 0);
  lv_obj_set_flex_flow(kg, LV_FLEX_FLOW_ROW_WRAP);
  lv_obj_set_style_pad_all(kg, 10, 0);
  lv_obj_set_style_pad_column(kg, 10, 0);
  lv_obj_set_style_pad_row(kg, 10, 0);
  kit_grid_ = kg;

  lv_obj_t* ks = lv_label_create(pk);
  lv_label_set_text(ks, "Tap a pad to audition / select.");
  lv_obj_set_style_text_color(ks, lv_color_hex(kColMuted), 0);
  lv_obj_align(ks, LV_ALIGN_BOTTOM_LEFT, 0, -4);
  kit_status_label_ = ks;

  // 3) MOUNTS / VAULT PANEL
  lv_obj_t* pm = make_center();
  panel_mounts_ = pm;
  lv_obj_set_hidden(pm, true);

  lv_obj_t* mhdr = lv_label_create(pm);
  lv_label_set_text(mhdr, "Mounts (SMB2/3 & AFP), Vault & Local Web Companion");
  lv_obj_set_style_text_font(mhdr, &lv_font_montserrat_16, 0);
  lv_obj_set_style_text_color(mhdr, lv_color_hex(kColText), 0);

  lv_obj_t* mform = lv_obj_create(pm);
  lv_obj_set_size(mform, 520, 380);
  lv_obj_align(mform, LV_ALIGN_TOP_LEFT, 0, 34);
  lv_obj_set_style_bg_color(mform, lv_color_hex(kColPanel), 0);
  lv_obj_set_style_border_color(mform, lv_color_hex(kColBorder), 0);
  lv_obj_set_style_text_color(mform, lv_color_hex(kColText), 0);
  lv_obj_set_style_pad_all(mform, 12, 0);
  lv_obj_set_scrollable(mform, false);

  auto make_field_lbl = [&](lv_obj_t* parent, const char* txt, int x, int y) {
    lv_obj_t* l = lv_label_create(parent);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_color(l, lv_color_hex(kColMuted), 0);
    lv_obj_align(l, LV_ALIGN_TOP_LEFT, x, y);
    return l;
  };

  make_field_lbl(mform, "Protocol", 0, 0);
  lv_obj_t* dd = lv_dropdown_create(mform);
  lv_dropdown_set_options(dd, "SMB2/3 (no SMB1)\nAFP (GPL-2.0 Helper)");
  lv_obj_set_size(dd, 230, 38);
  lv_obj_align(dd, LV_ALIGN_TOP_LEFT, 0, 20);
  mount_kind_dd_ = dd;

  lv_obj_t* guest_lbl = lv_label_create(mform);
  lv_label_set_text(guest_lbl, "Guest (no login)");
  lv_obj_set_style_text_color(guest_lbl, lv_color_hex(kColText), 0);
  lv_obj_align(guest_lbl, LV_ALIGN_TOP_LEFT, 250, 29);

  lv_obj_t* gsw = lv_switch_create(mform);
  lv_obj_remove_state(gsw, LV_STATE_CHECKED);  // Always default Guest OFF.
  lv_obj_align(gsw, LV_ALIGN_TOP_LEFT, 412, 24);
  lv_obj_add_event_cb(gsw, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    bool is_guest = lv_obj_has_state(static_cast<lv_obj_t*>(self->mount_guest_sw_), LV_STATE_CHECKED);
    if (self->mount_user_ta_) {
      lv_obj_set_disabled(static_cast<lv_obj_t*>(self->mount_user_ta_), is_guest);
      lv_obj_set_style_opa(static_cast<lv_obj_t*>(self->mount_user_ta_),
                           is_guest ? LV_OPA_40 : LV_OPA_COVER, 0);
    }
    if (self->mount_pass_ta_) {
      lv_obj_set_disabled(static_cast<lv_obj_t*>(self->mount_pass_ta_), is_guest);
      lv_obj_set_style_opa(static_cast<lv_obj_t*>(self->mount_pass_ta_),
                           is_guest ? LV_OPA_40 : LV_OPA_COVER, 0);
    }
  }, LV_EVENT_VALUE_CHANGED, this);
  mount_guest_sw_ = gsw;

  auto make_ta = [&](const char* lbl, const char* ph, int y, bool pass) {
    make_field_lbl(mform, lbl, 0, y);
    lv_obj_t* ta = lv_textarea_create(mform);
    lv_textarea_set_one_line(ta, true);
    lv_textarea_set_placeholder_text(ta, ph);
    if (pass) lv_textarea_set_password_mode(ta, true);
    lv_obj_set_size(ta, 492, 38);
    lv_obj_align(ta, LV_ALIGN_TOP_LEFT, 0, y + 18);
    lv_obj_add_event_cb(ta, [](lv_event_t* e) {
      if (lv_event_get_code(e) == LV_EVENT_FOCUSED) {
        static_cast<AppUi*>(lv_event_get_user_data(e))
            ->show_keyboard_for(lv_event_get_target(e));
      }
    }, LV_EVENT_FOCUSED, this);
    return ta;
  };
  mount_host_ta_ = make_ta("Host / IP", "e.g. 192.168.1.10", 66, false);
  mount_share_ta_ = make_ta("Share / Volume", "e.g. Samples", 128, false);
  mount_user_ta_ = make_ta("Username", "Required unless Guest is ON", 190, false);
  mount_pass_ta_ = make_ta("Password", "Stored in libsodium vault", 252, true);

  lv_obj_t* add_conn_btn = make_btn(mform, "Add & Connect", 230, 44, kColAccent, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    self->hide_keyboard();
    SourceProfile p;
    int sel = static_cast<int>(lv_dropdown_get_selected(static_cast<lv_obj_t*>(self->mount_kind_dd_)));
    p.kind = (sel == 1) ? SourceKind::Afp : SourceKind::Smb;
    p.host = ta_text(self->mount_host_ta_);
    p.share = ta_text(self->mount_share_ta_);
    if (p.host.empty() || p.share.empty()) {
      if (self->mount_status_label_) {
        lv_label_set_text(static_cast<lv_obj_t*>(self->mount_status_label_),
                          "Enter both Host / IP and Share / Volume.");
      }
      return;
    }
    p.guest = lv_obj_has_state(static_cast<lv_obj_t*>(self->mount_guest_sw_), LV_STATE_CHECKED);
    p.username = p.guest ? std::string{} : ta_text(self->mount_user_ta_);
    std::string pass = p.guest ? std::string{} : ta_text(self->mount_pass_ta_);
    p.id = to_string(p.kind) + "-" + std::to_string(self->state_.settings.profiles.size() + 1);
    p.label = p.host + "/" + p.share;
    if (!pass.empty() && self->svc_.vault && self->svc_.vault->is_unlocked()) {
      p.secret_vault_key = "cred:" + p.id;
      self->svc_.vault->set_secret(p.secret_vault_key, pass);
    }
    ConnectionCredentials creds{p.username, pass, p.guest};
    self->state_.settings.profiles.push_back(p);
    self->rebuild_mount_list();
    if (!self->svc_.registry) return;
    auto src = self->svc_.registry->create(p.kind);
    if (!src) {
      if (self->mount_status_label_) {
        lv_label_set_text(static_cast<lv_obj_t*>(self->mount_status_label_),
                          "Source backend not compiled in.");
      }
      return;
    }
    auto* raw_src = src.release();
    self->enqueue_worker_task([self, raw_src, p, creds]() {
      Error err = raw_src->connect(p, creds);
      self->post_ui_update([self, raw_src, p, err]() {
        if (!err.ok()) {
          delete raw_src;
          std::string msg = (err.code == ErrorCode::Smb1Refused)
                                ? "REFUSED: SMB1-only server. SMB2/3 required."
                                : ("Connect failed: " + err.message);
          if (self->mount_status_label_) {
            lv_label_set_text(static_cast<lv_obj_t*>(self->mount_status_label_), msg.c_str());
          }
          self->set_status_text(msg);
          return;
        }
        self->active_source_.reset(raw_src);
        self->active_kind_ = p.kind;
        self->current_source_label_ = p.label;
        self->current_dir_id_.clear();
        self->update_top_bar();
        self->set_status_text("Connected: " + p.label);
        self->set_screen(UiScreen::Browse);
        Node root{};
        auto lr = self->active_source_->list(root, ListOptions{self->state_.settings.show_hidden, 0, 200});
        if (lr.ok()) {
          self->entries_ = std::move(lr.value.entries);
          self->selected_index_ = -1;
          self->rebuild_file_list();
        }
      });
    });
  }, this);
  lv_obj_align_to(add_conn_btn, mform, LV_ALIGN_BOTTOM_LEFT, 0, 0);

  lv_obj_t* mlist = lv_obj_create(pm);
  lv_obj_set_size(mlist, 520, 146);
  lv_obj_align(mlist, LV_ALIGN_TOP_LEFT, 0, 422);
  lv_obj_set_style_bg_color(mlist, lv_color_hex(kColPanel), 0);
  lv_obj_set_style_border_color(mlist, lv_color_hex(kColBorder), 0);
  lv_obj_set_style_text_color(mlist, lv_color_hex(kColText), 0);
  lv_obj_set_style_pad_all(mlist, 6, 0);
  lv_obj_set_style_pad_row(mlist, 4, 0);
  lv_obj_set_flex_flow(mlist, LV_FLEX_FLOW_COLUMN);
  mount_list_ = mlist;

  // Vault & Web Companion card on right half of Mounts panel.
  lv_obj_t* vcard = lv_obj_create(pm);
  lv_obj_set_size(vcard, kMainW - 564, 534);
  lv_obj_align(vcard, LV_ALIGN_TOP_RIGHT, 0, 34);
  lv_obj_set_style_bg_color(vcard, lv_color_hex(kColPanel), 0);
  lv_obj_set_style_border_color(vcard, lv_color_hex(kColBorder), 0);
  lv_obj_set_style_text_color(vcard, lv_color_hex(kColText), 0);
  lv_obj_set_style_pad_all(vcard, 14, 0);
  lv_obj_set_scrollable(vcard, false);

  lv_obj_t* vhdr = lv_label_create(vcard);
  lv_label_set_text(vhdr, "Encrypted Credential Vault (libsodium)");
  lv_obj_set_style_text_font(vhdr, &lv_font_montserrat_16, 0);
  lv_obj_set_style_text_color(vhdr, lv_color_hex(kColText), 0);

  make_field_lbl(vcard, "Vault PIN / passphrase", 0, 30);
  lv_obj_t* pin_ta = lv_textarea_create(vcard);
  lv_textarea_set_one_line(pin_ta, true);
  lv_textarea_set_password_mode(pin_ta, true);
  lv_textarea_set_placeholder_text(pin_ta, "Enter PIN / passphrase");
  lv_obj_set_size(pin_ta, 290, 40);
  lv_obj_align(pin_ta, LV_ALIGN_TOP_LEFT, 0, 50);
  lv_obj_add_event_cb(pin_ta, [](lv_event_t* e) {
    if (lv_event_get_code(e) == LV_EVENT_FOCUSED) {
      static_cast<AppUi*>(lv_event_get_user_data(e))
          ->show_keyboard_for(lv_event_get_target(e));
    }
  }, LV_EVENT_FOCUSED, this);
  vault_pin_ta_ = pin_ta;

  lv_obj_t* unl_btn = make_btn(vcard, "Unlock", 94, 40, kColAccent, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    self->hide_keyboard();
    if (!self->svc_.vault) return;
    Error err = self->svc_.vault->create_or_unlock(ta_text(self->vault_pin_ta_));
    if (self->vault_status_label_) {
      lv_label_set_text(static_cast<lv_obj_t*>(self->vault_status_label_),
                        err.ok() ? "Vault: UNLOCKED" : ("Vault error: " + err.message).c_str());
    }
    self->update_top_bar();
  }, this);
  lv_obj_align_to(unl_btn, pin_ta, LV_ALIGN_OUT_RIGHT_MID, 8, 0);

  lv_obj_t* lck_btn = make_btn(vcard, "Lock", 76, 40, kColBtn, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    if (self->svc_.vault) self->svc_.vault->lock();
    if (self->vault_status_label_) {
      lv_label_set_text(static_cast<lv_obj_t*>(self->vault_status_label_), "Vault: LOCKED");
    }
    self->update_top_bar();
  }, this);
  lv_obj_align_to(lck_btn, pin_ta, LV_ALIGN_OUT_RIGHT_MID, 110, 0);

  lv_obj_t* da_lbl = lv_label_create(vcard);
  lv_label_set_text(da_lbl, "Don't ask again (convenience-only)");
  lv_obj_set_style_text_color(da_lbl, lv_color_hex(kColText), 0);
  lv_obj_align(da_lbl, LV_ALIGN_TOP_LEFT, 0, 108);

  lv_obj_t* da_sw = lv_switch_create(vcard);
  lv_obj_remove_state(da_sw, LV_STATE_CHECKED);
  lv_obj_align(da_sw, LV_ALIGN_TOP_LEFT, 330, 102);
  lv_obj_add_event_cb(da_sw, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    if (!self->svc_.vault) return;
    bool on = lv_obj_has_state(static_cast<lv_obj_t*>(self->vault_auto_sw_), LV_STATE_CHECKED);
    self->svc_.vault->set_dont_ask_again(on, ta_text(self->vault_pin_ta_));
    self->update_top_bar();
  }, LV_EVENT_VALUE_CHANGED, this);
  vault_auto_sw_ = da_sw;

  lv_obj_t* tm_lbl = lv_label_create(vcard);
  lv_label_set_text(tm_lbl, CredentialVault::kThreatModelNotice);
  lv_obj_set_width(tm_lbl, kMainW - 600);
  lv_label_set_long_mode(tm_lbl, LV_LABEL_LONG_MODE_WRAP);
  lv_obj_set_style_text_color(tm_lbl, lv_color_hex(kColWarn), 0);
  lv_obj_align(tm_lbl, LV_ALIGN_TOP_LEFT, 0, 144);

  lv_obj_t* vs_lbl = lv_label_create(vcard);
  lv_label_set_text(vs_lbl, "Vault: LOCKED");
  lv_obj_set_style_text_color(vs_lbl, lv_color_hex(kColMuted), 0);
  lv_obj_align(vs_lbl, LV_ALIGN_TOP_LEFT, 0, 224);
  vault_status_label_ = vs_lbl;

  lv_obj_t* ms_lbl = lv_label_create(vcard);
  lv_label_set_text(ms_lbl, "");
  lv_obj_set_width(ms_lbl, kMainW - 600);
  lv_label_set_long_mode(ms_lbl, LV_LABEL_LONG_MODE_WRAP);
  lv_obj_set_style_text_color(ms_lbl, lv_color_hex(kColWarn), 0);
  lv_obj_align(ms_lbl, LV_ALIGN_TOP_LEFT, 0, 254);
  mount_status_label_ = ms_lbl;

  // Web Companion controls
  lv_obj_t* whdr = lv_label_create(vcard);
  lv_label_set_text(whdr, "Local Web Companion Page");
  lv_obj_set_style_text_font(whdr, &lv_font_montserrat_16, 0);
  lv_obj_set_style_text_color(whdr, lv_color_hex(kColText), 0);
  lv_obj_align(whdr, LV_ALIGN_TOP_LEFT, 0, 340);

  lv_obj_t* wlbl = lv_label_create(vcard);
  lv_label_set_text(wlbl, "Web: stopped");
  lv_obj_set_style_text_color(wlbl, lv_color_hex(kColMuted), 0);
  lv_obj_align(wlbl, LV_ALIGN_TOP_LEFT, 0, 372);
  web_status_label_ = wlbl;

  lv_obj_t* lan_lbl = lv_label_create(vcard);
  std::string lan_text = "Allow LAN Web Companion (0.0.0.0:" +
                         std::to_string(state_.settings.web_companion_port) + ")";
  lv_label_set_text(lan_lbl, lan_text.c_str());
  lv_obj_set_style_text_color(lan_lbl, lv_color_hex(kColText), 0);
  lv_obj_align(lan_lbl, LV_ALIGN_TOP_LEFT, 0, 412);

  lv_obj_t* lan_sw = lv_switch_create(vcard);
  lv_obj_remove_state(lan_sw, LV_STATE_CHECKED);
  lv_obj_align(lan_sw, LV_ALIGN_TOP_LEFT, 360, 406);
  lv_obj_add_event_cb(lan_sw, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    if (!self->svc_.web) return;
    self->web_bind_lan_ =
        lv_obj_has_state(static_cast<lv_obj_t*>(self->web_lan_sw_), LV_STATE_CHECKED);
    std::string host = self->web_bind_lan_ ? "0.0.0.0" : "127.0.0.1";
    self->svc_.web->stop();
    self->svc_.web->start(host, self->state_.settings.web_companion_port);
    self->update_top_bar();
    self->refresh_diagnostics();
  }, LV_EVENT_VALUE_CHANGED, this);
  web_lan_sw_ = lan_sw;

  // 4) DIAGNOSTICS PANEL
  lv_obj_t* pd = make_center();
  panel_diag_ = pd;
  lv_obj_set_hidden(pd, true);

  lv_obj_t* dhdr = lv_label_create(pd);
  lv_label_set_text(dhdr, "Settings & Hardware Diagnostics");
  lv_obj_set_style_text_font(dhdr, &lv_font_montserrat_20, 0);

  lv_obj_t* ref_btn = make_btn(pd, "Refresh", 120, 40, kColBtn, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->refresh_diagnostics();
  }, this);
  lv_obj_align_to(ref_btn, pd, LV_ALIGN_TOP_RIGHT, -12, 0);

  lv_obj_t* dtxt = lv_label_create(pd);
  lv_label_set_text(dtxt, "");
  lv_obj_set_width(dtxt, kMainW - 48);
  lv_label_set_long_mode(dtxt, LV_LABEL_LONG_MODE_WRAP);
  lv_obj_align(dtxt, LV_ALIGN_TOP_LEFT, 0, 48);
  diag_text_label_ = dtxt;

  lv_obj_t* dmidi_hdr = lv_label_create(pd);
  lv_label_set_text(dmidi_hdr, "Recent unmapped RawMIDI messages (verify MPC button/encoder IDs):");
  lv_obj_set_style_text_color(dmidi_hdr, lv_color_hex(kColWarn), 0);
  lv_obj_align(dmidi_hdr, LV_ALIGN_TOP_LEFT, 0, 290);

  lv_obj_t* dmidi = lv_label_create(pd);
  lv_label_set_text(dmidi, "(none yet)");
  lv_obj_set_width(dmidi, kMainW - 48);
  lv_label_set_long_mode(dmidi, LV_LABEL_LONG_MODE_WRAP);
  lv_obj_align(dmidi, LV_ALIGN_TOP_LEFT, 0, 320);
  diag_midi_label_ = dmidi;

  // ---------------- BOTTOM TRANSPORT / PREVIEW BAR (108 px) ----------------
  lv_obj_t* bot = lv_obj_create(scr);
  lv_obj_set_size(bot, W, kBotH);
  lv_obj_align(bot, LV_ALIGN_BOTTOM_LEFT, 0, 0);
  lv_obj_set_style_bg_color(bot, lv_color_hex(kColBar), 0);
  lv_obj_set_style_border_width(bot, 1, 0);
  lv_obj_set_style_border_color(bot, lv_color_hex(kColBorder), 0);
  lv_obj_set_style_radius(bot, 0, 0);
  lv_obj_set_style_pad_all(bot, 10, 0);
  lv_obj_set_scrollable(bot, false);

  lv_obj_t* play_b = make_btn(bot, "Play / Stop", 136, 48, kColAccent, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->trigger_preview_play_stop();
  }, this);
  lv_obj_align(play_b, LV_ALIGN_TOP_LEFT, 6, 4);
  play_btn_label_ = lv_obj_get_child(play_b, 0);

  lv_obj_t* wb = make_btn(bot, "Warp: OFF", 136, 48, kColBtn, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    bool next = !(self->state_.settings.warp.bpm_warp_enabled ||
                  self->state_.settings.warp.pitch_warp_enabled);
    self->state_.settings.warp.bpm_warp_enabled = next;
    self->state_.settings.warp.pitch_warp_enabled = next;
    self->update_transport_labels();
  }, this);
  lv_obj_align(wb, LV_ALIGN_TOP_LEFT, 154, 4);
  warp_btn_ = wb;
  warp_btn_label_ = lv_obj_get_child(wb, 0);

  lv_obj_t* bl = lv_label_create(bot);
  lv_label_set_text(bl, "BPM: 120");
  lv_obj_align(bl, LV_ALIGN_TOP_LEFT, 310, 18);
  bpm_label_ = bl;
  lv_obj_t* bpm_m = make_btn(bot, "-", 42, 40, kColBtn, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    self->state_.settings.warp.target_bpm = std::max(40.0, self->state_.settings.warp.target_bpm - 1.0);
    self->update_transport_labels();
  }, this);
  lv_obj_align_to(bpm_m, bl, LV_ALIGN_OUT_RIGHT_MID, 8, 0);
  lv_obj_t* bpm_p = make_btn(bot, "+", 42, 40, kColBtn, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    self->state_.settings.warp.target_bpm = std::min(220.0, self->state_.settings.warp.target_bpm + 1.0);
    self->update_transport_labels();
  }, this);
  lv_obj_align_to(bpm_p, bl, LV_ALIGN_OUT_RIGHT_MID, 54, 0);

  lv_obj_t* pl = lv_label_create(bot);
  lv_label_set_text(pl, "Pitch: 0 st");
  lv_obj_align(pl, LV_ALIGN_TOP_LEFT, 520, 18);
  pitch_label_ = pl;
  lv_obj_t* pit_m = make_btn(bot, "-", 42, 40, kColBtn, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    self->pitch_override_semitones_ = std::max(-12, self->pitch_override_semitones_ - 1);
    self->update_transport_labels();
  }, this);
  lv_obj_align_to(pit_m, pl, LV_ALIGN_OUT_RIGHT_MID, 8, 0);
  lv_obj_t* pit_p = make_btn(bot, "+", 42, 40, kColBtn, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    self->pitch_override_semitones_ = std::min(12, self->pitch_override_semitones_ + 1);
    self->update_transport_labels();
  }, this);
  lv_obj_align_to(pit_p, pl, LV_ALIGN_OUT_RIGHT_MID, 54, 0);

  lv_obj_t* vl = lv_label_create(bot);
  lv_label_set_text(vl, "Vol");
  lv_obj_align(vl, LV_ALIGN_TOP_LEFT, 735, 18);
  lv_obj_t* vs = lv_slider_create(bot);
  lv_obj_set_size(vs, 140, 16);
  lv_slider_set_range(vs, 0, 100);
  lv_slider_set_value(vs, 80, LV_ANIM_OFF);
  lv_obj_align(vs, LV_ALIGN_TOP_LEFT, 770, 20);
  lv_obj_add_event_cb(vs, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    self->preview_volume_ = static_cast<float>(lv_slider_get_value(static_cast<lv_obj_t*>(self->vol_slider_))) / 100.0f;
    if (self->svc_.player) self->svc_.player->set_volume(self->preview_volume_);
  }, LV_EVENT_VALUE_CHANGED, this);
  vol_slider_ = vs;

  lv_obj_t* sl = lv_label_create(bot);
  lv_label_set_text(sl, "Seek");
  lv_obj_align(sl, LV_ALIGN_TOP_LEFT, 930, 18);
  lv_obj_t* ss = lv_slider_create(bot);
  lv_obj_set_size(ss, 130, 16);
  lv_slider_set_range(ss, 0, 100);
  lv_slider_set_value(ss, 0, LV_ANIM_OFF);
  lv_obj_align(ss, LV_ALIGN_TOP_LEFT, 975, 20);
  lv_obj_add_event_cb(ss, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    self->seek_ratio_ = static_cast<float>(lv_slider_get_value(static_cast<lv_obj_t*>(self->seek_slider_))) / 100.0f;
    if (self->svc_.player) {
      self->svc_.player->seek(self->seek_ratio_ * self->svc_.player->metadata().duration_sec);
    }
  }, LV_EVENT_VALUE_CHANGED, this);
  seek_slider_ = ss;

  lv_obj_t* add_kit_btn = make_btn(bot, "Add to Kit", 136, 48, kColCard, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->trigger_add_selected_to_kit();
  }, this);
  lv_obj_align_to(add_kit_btn, bot, LV_ALIGN_TOP_RIGHT, -6, 4);

  lv_obj_t* warp_bot_lbl = lv_label_create(bot);
  lv_label_set_text(warp_bot_lbl, warp_indicator_.c_str());
  lv_obj_set_style_text_color(warp_bot_lbl, lv_color_hex(kColWarn), 0);
  lv_obj_set_width(warp_bot_lbl, W - 32);
  lv_label_set_long_mode(warp_bot_lbl, LV_LABEL_LONG_MODE_DOTS);
  lv_obj_align(warp_bot_lbl, LV_ALIGN_BOTTOM_LEFT, 6, -4);
  warp_label_ = warp_bot_lbl;

  // ---------------- OVERWRITE CONFIRMATION MODAL ----------------
  lv_obj_t* mod = lv_obj_create(scr);
  lv_obj_set_size(mod, 480, 190);
  lv_obj_center(mod);
  lv_obj_set_style_bg_color(mod, lv_color_hex(kColCard), 0);
  lv_obj_set_style_border_width(mod, 2, 0);
  lv_obj_set_style_border_color(mod, lv_color_hex(kColWarn), 0);
  lv_obj_set_hidden(mod, true);
  modal_overwrite_ = mod;

  lv_obj_t* mlbl = lv_label_create(mod);
  lv_label_set_text(mlbl, "Overwrite remote file?");
  lv_obj_set_width(mlbl, 440);
  lv_label_set_long_mode(mlbl, LV_LABEL_LONG_MODE_WRAP);
  lv_obj_align(mlbl, LV_ALIGN_TOP_LEFT, 10, 10);
  modal_overwrite_label_ = mlbl;

  lv_obj_t* mcancel_btn = make_btn(mod, "Cancel", 140, 46, kColBtn, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->hide_overwrite_modal();
  }, this);
  lv_obj_align_to(mcancel_btn, mod, LV_ALIGN_BOTTOM_LEFT, 16, -12);

  lv_obj_t* movw_btn = make_btn(mod, "Overwrite", 160, 46, kColDanger, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    self->hide_overwrite_modal();
    self->trigger_network_save_selected(true);
  }, this);
  lv_obj_align_to(movw_btn, mod, LV_ALIGN_BOTTOM_RIGHT, -16, -12);

  // ---------------- ON-SCREEN KEYBOARD ----------------
  lv_obj_t* kb = lv_keyboard_create(scr);
  lv_obj_set_size(kb, W, 260);
  lv_obj_align(kb, LV_ALIGN_BOTTOM_MID, 0, 0);
  lv_obj_set_hidden(kb, true);
  lv_obj_add_event_cb(kb, [](lv_event_t* e) {
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_READY || code == LV_EVENT_CANCEL) {
      static_cast<AppUi*>(lv_event_get_user_data(e))->hide_keyboard();
    }
  }, LV_EVENT_ALL, this);
  keyboard_ = kb;
#else
  (void)width;
  (void)height;
#endif
}

void AppUi::show_keyboard_for(void* textarea) {
#if CRATEBRIDGE_HAVE_LVGL
  if (!keyboard_ || !textarea) return;
  lv_keyboard_set_textarea(static_cast<lv_obj_t*>(keyboard_),
                           static_cast<lv_obj_t*>(textarea));
  lv_obj_set_hidden(static_cast<lv_obj_t*>(keyboard_), false);
  lv_obj_move_foreground(static_cast<lv_obj_t*>(keyboard_));
#else
  (void)textarea;
#endif
}

void AppUi::hide_keyboard() {
#if CRATEBRIDGE_HAVE_LVGL
  if (keyboard_) {
    lv_obj_set_hidden(static_cast<lv_obj_t*>(keyboard_), true);
  }
#endif
}

void AppUi::show_overwrite_modal(const std::string& filename) {
  overwrite_modal_visible_ = true;
#if CRATEBRIDGE_HAVE_LVGL
  if (modal_overwrite_label_) {
    std::string txt = "Network Save: '" + filename +
                      "' already exists.\nOverwrite it? (No delete, rename, or move.)";
    lv_label_set_text(static_cast<lv_obj_t*>(modal_overwrite_label_), txt.c_str());
  }
  if (modal_overwrite_) {
    lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_overwrite_), false);
    lv_obj_move_foreground(static_cast<lv_obj_t*>(modal_overwrite_));
  }
#else
  (void)filename;
#endif
}

void AppUi::hide_overwrite_modal() {
  overwrite_modal_visible_ = false;
#if CRATEBRIDGE_HAVE_LVGL
  if (modal_overwrite_) {
    lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_overwrite_), true);
  }
#endif
}

void AppUi::switch_center_panel(UiScreen screen) {
  active_screen_ = screen;
#if CRATEBRIDGE_HAVE_LVGL
  auto toggle = [&](void* p, bool show) {
    if (!p) return;
    lv_obj_set_hidden(static_cast<lv_obj_t*>(p), !show);
  };
  toggle(panel_browse_, screen == UiScreen::Browse);
  toggle(panel_kit_, screen == UiScreen::KitBuilder);
  toggle(panel_mounts_, screen == UiScreen::MountsVault);
  toggle(panel_diag_, screen == UiScreen::Diagnostics);
#endif
}

void AppUi::set_screen(UiScreen screen) {
  hide_keyboard();
  switch_center_panel(screen);
}

void AppUi::update_top_bar() {
#if CRATEBRIDGE_HAVE_LVGL
  if (breadcrumb_label_) {
    std::string bc = current_source_label_ + " / " + current_dir_id_;
    lv_label_set_text(static_cast<lv_obj_t*>(breadcrumb_label_), bc.c_str());
  }
  if (warp_pill_label_) {
    bool is_r3 = (state_.settings.warp.engine == "rubberband_r3");
    lv_label_set_text(static_cast<lv_obj_t*>(warp_pill_label_),
                      is_r3 ? "Warp: R3" : "Warp: Signalsmith");
  }
  if (vault_web_label_) {
    std::string v = (svc_.vault && svc_.vault->is_unlocked()) ? "Vault: Open" : "Vault: Locked";
    std::string w = (svc_.web && svc_.web->is_running())
                        ? ("Web :" + std::to_string(svc_.web->port()))
                        : "Web: off";
    lv_label_set_text(static_cast<lv_obj_t*>(vault_web_label_), (v + " | " + w).c_str());
  }
#endif
}

void AppUi::update_transport_labels() {
#if CRATEBRIDGE_HAVE_LVGL
  if (warp_btn_label_) {
    bool on = state_.settings.warp.bpm_warp_enabled ||
              state_.settings.warp.pitch_warp_enabled;
    lv_label_set_text(static_cast<lv_obj_t*>(warp_btn_label_), on ? "Warp: ON" : "Warp: OFF");
    if (warp_btn_) {
      lv_obj_set_style_bg_color(static_cast<lv_obj_t*>(warp_btn_),
                                lv_color_hex(on ? kColAccent : kColBtn), 0);
    }
  }
  if (bpm_label_) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "BPM: %.0f", state_.settings.warp.target_bpm);
    lv_label_set_text(static_cast<lv_obj_t*>(bpm_label_), buf);
  }
  if (pitch_label_) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "Pitch: %+d st", pitch_override_semitones_);
    lv_label_set_text(static_cast<lv_obj_t*>(pitch_label_), buf);
  }
  if (play_btn_label_) {
    bool playing = svc_.player && svc_.player->is_playing();
    lv_label_set_text(static_cast<lv_obj_t*>(play_btn_label_),
                      playing ? "Stop" : "Play / Stop");
  }
#endif
}

std::string AppUi::format_selected_badge() const {
  if (selected_index_ < 0 || static_cast<std::size_t>(selected_index_) >= entries_.size()) {
    return "Select a file or folder.\n\nNo delete, rename, move,\nor sync in CrateBridge.";
  }
  const Node& n = entries_[static_cast<std::size_t>(selected_index_)];
  std::ostringstream os;
  os << node_badge(n) << " " << n.name << "\n";
  if (n.kind == NodeKind::File) os << "Size: " << format_size(n.size) << "\n";
  if (svc_.player && is_audio_node(n) && svc_.player->warp_readout().orig_bpm > 0.0) {
    const auto& wr = svc_.player->warp_readout();
    os << "BPM: " << wr.orig_bpm << " (" << to_string(wr.bpm_source)
       << " " << static_cast<int>(wr.bpm_confidence * 100.0f) << "%)\n";
    if (!wr.orig_key.empty()) {
      os << "Key: " << wr.orig_key << " (" << to_string(wr.key_source) << ")\n";
    }
    if (wr.skipped_low_confidence) {
      os << "Low confidence: kept unwarped.\n";
    }
  }
  if (!inspect_text_.empty()) {
    os << "\n" << inspect_text_;
  }
  return os.str();
}

void AppUi::rebuild_file_list() {
#if CRATEBRIDGE_HAVE_LVGL
  if (!file_list_) return;
  lv_obj_t* list = static_cast<lv_obj_t*>(file_list_);
  lv_obj_clean(list);
  for (std::size_t i = 0; i < entries_.size(); ++i) {
    const Node& n = entries_[i];
    std::string row_txt = node_badge(n) + "  " + n.name;
    if (n.kind == NodeKind::File && n.size > 0) {
      row_txt += "   (" + format_size(n.size) + ")";
    }
    lv_obj_t* btn = lv_button_create(list);
    lv_obj_set_size(btn, lv_pct(100), 44);
    lv_obj_set_style_radius(btn, 4, 0);
    lv_obj_set_style_border_width(btn, 0, 0);
    lv_obj_set_style_pad_hor(btn, 10, 0);
    bool is_sel = (static_cast<int>(i) == selected_index_);
    lv_obj_set_style_bg_color(btn, lv_color_hex(is_sel ? 0x264B42 : kColPanel), 0);
    lv_obj_t* rlbl = lv_label_create(btn);
    lv_label_set_text(rlbl, row_txt.c_str());
    lv_obj_set_style_text_color(rlbl, lv_color_hex(kColText), 0);
    lv_obj_align(rlbl, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_set_user_data(btn, reinterpret_cast<void*>(static_cast<std::uintptr_t>(i)));
    lv_obj_add_event_cb(
        btn,
        [](lv_event_t* e) {
          auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
          auto* target = static_cast<lv_obj_t*>(lv_event_get_target(e));
          std::size_t idx = static_cast<std::size_t>(
              reinterpret_cast<std::uintptr_t>(lv_obj_get_user_data(target)));
          bool dbl = (self->last_tap_index_ == idx &&
                      (self->ui_clock_ms_ - self->last_tap_tick_ms_) < 450u);
          self->last_tap_index_ = static_cast<std::uint32_t>(idx);
          self->last_tap_tick_ms_ = self->ui_clock_ms_;
          self->selected_index_ = static_cast<int>(idx);
          self->inspect_text_.clear();
          self->rebuild_file_list();
          if (dbl && idx < self->entries_.size() &&
              (self->entries_[idx].kind == NodeKind::Directory ||
               self->entries_[idx].kind == NodeKind::Root)) {
            self->open_selected();
          }
        },
        LV_EVENT_CLICKED, this);
  }
  if (file_detail_label_) {
    std::string b = format_selected_badge();
    lv_label_set_text(static_cast<lv_obj_t*>(file_detail_label_), b.c_str());
  }
#endif
}

void AppUi::rebuild_kit_grid() {
#if CRATEBRIDGE_HAVE_LVGL
  if (!kit_grid_) return;
  lv_obj_t* grid = static_cast<lv_obj_t*>(kit_grid_);
  lv_obj_clean(grid);
  for (int pad = 0; pad < 16; ++pad) {
    std::string label = "A" + std::to_string(pad + 1) + "\n(empty)";
    bool assigned = false;
    if (svc_.kit) {
      for (const auto& pa : svc_.kit->pads()) {
        if (pa.pad_index == pad) {
          assigned = true;
          label = "A" + std::to_string(pad + 1) + "\n" + pa.sample_name;
          if (pa.mute_group > 0) label += "\nM" + std::to_string(pa.mute_group);
          break;
        }
      }
    }
    std::uint32_t col = (pad == selected_kit_pad_)
                            ? 0x264B42
                            : (assigned ? kColCard : kColBg);
    lv_obj_t* b = make_btn(
        grid, label.c_str(), 248, 86, col,
        [](lv_event_t* e) {
          auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
          auto* target = static_cast<lv_obj_t*>(lv_event_get_target(e));
          int p = static_cast<int>(reinterpret_cast<std::uintptr_t>(lv_obj_get_user_data(target)));
          self->selected_kit_pad_ = p;
          self->rebuild_kit_grid();
          if (self->svc_.kit && self->active_source_ && self->svc_.audio) {
            self->enqueue_worker_task([self, p]() {
              Error err = self->svc_.kit->audition_pad(p, *self->active_source_, *self->svc_.audio);
              self->post_ui_update([self, err, p]() {
                if (self->kit_status_label_) {
                  std::string msg = err.ok() ? ("Auditioned pad A" + std::to_string(p + 1))
                                             : err.message;
                  lv_label_set_text(static_cast<lv_obj_t*>(self->kit_status_label_), msg.c_str());
                }
              });
            });
          }
        },
        this);
    lv_obj_set_user_data(b, reinterpret_cast<void*>(static_cast<std::uintptr_t>(pad)));
  }
#endif
}

void AppUi::rebuild_mount_list() {
#if CRATEBRIDGE_HAVE_LVGL
  if (!mount_list_) return;
  lv_obj_t* list = static_cast<lv_obj_t*>(mount_list_);
  lv_obj_clean(list);
  for (std::size_t i = 0; i < state_.settings.profiles.size(); ++i) {
    const auto& p = state_.settings.profiles[i];
    std::string txt = "[" + to_string(p.kind) + "] " + p.label +
                      (p.guest ? " (guest)" : (" user=" + p.username));
    lv_obj_t* mb = lv_button_create(list);
    lv_obj_set_size(mb, lv_pct(100), 38);
    lv_obj_set_style_bg_color(mb, lv_color_hex(kColCard), 0);
    lv_obj_t* ml = lv_label_create(mb);
    lv_label_set_text(ml, txt.c_str());
    lv_obj_align(ml, LV_ALIGN_LEFT_MID, 6, 0);
  }
#endif
}

void AppUi::select_source(SourceKind kind) {
  set_screen(UiScreen::Browse);
  active_kind_ = kind;
  selected_index_ = -1;
  inspect_text_.clear();
  current_dir_id_.clear();
  entries_.clear();

  if (kind == SourceKind::Local) {
    auto drives = LocalSource::discover_drives();
    if (!drives.empty()) {
      std::string chosen;
      std::string chosen_lbl = "Local";
      for (const auto& d : drives) {
        if (d.present) {
          chosen = d.mount_path;
          chosen_lbl = "Local: " + d.label;
          break;
        }
      }
      if (!chosen.empty()) {
        open_local_drive(chosen, chosen_lbl);
        return;
      }
    }
    set_status_text("No local drives discovered.");
    update_top_bar();
    rebuild_file_list();
    return;
  }

  // SMB / AFP: if active_source_ already matches, refresh listing; else guide to Mounts.
  if (active_source_ && active_source_->kind() == kind &&
      active_source_->auth_state() == AuthState::Ready) {
    Node root{};
    enqueue_worker_task([this, root]() {
      auto lr = active_source_->list(root, ListOptions{state_.settings.show_hidden, 0, 200});
      post_ui_update([this, lr]() {
        if (!lr.ok()) {
          set_status_text("List error: " + lr.error.message);
          return;
        }
        entries_ = std::move(lr.value.entries);
        rebuild_file_list();
      });
    });
    return;
  }
  current_source_label_ = to_string(kind) + " (not connected)";
  update_top_bar();
  rebuild_file_list();
  set_status_text("Open 'Mounts / Vault' to connect " + to_string(kind) + " share.");
}

void AppUi::open_local_drive(const std::string& mount_path, const std::string& label) {
  local_root_path_ = mount_path;
  current_source_label_ = label;
  current_dir_id_.clear();
  auto local = std::make_unique<LocalSource>(mount_path, label);
  SourceProfile prof;
  prof.kind = SourceKind::Local;
  prof.share = mount_path;
  prof.label = label;
  Error ce = local->connect(prof, {});
  if (!ce.ok()) {
    set_status_text("Local open failed: " + ce.message);
    return;
  }
  active_source_ = std::move(local);
  active_kind_ = SourceKind::Local;
  update_top_bar();

  enqueue_worker_task([this]() {
    Node root{};
    auto lr = active_source_->list(root, ListOptions{state_.settings.show_hidden, 0, 200});
    post_ui_update([this, lr]() {
      if (!lr.ok()) {
        set_status_text("Local list error: " + lr.error.message);
        return;
      }
      entries_ = std::move(lr.value.entries);
      selected_index_ = -1;
      rebuild_file_list();
      set_status_text("Browsing " + current_source_label_ + " (" +
                      std::to_string(entries_.size()) + " items)");
    });
  });
}

void AppUi::navigate_up() {
  if (!active_source_ || current_dir_id_.empty()) return;
  auto slash = current_dir_id_.find_last_of('/');
  current_dir_id_ = (slash == std::string::npos) ? "" : current_dir_id_.substr(0, slash);
  update_top_bar();
  Node target{current_dir_id_, current_dir_id_, "", NodeKind::Directory};
  enqueue_worker_task([this, target]() {
    auto lr = active_source_->list(target, ListOptions{state_.settings.show_hidden, 0, 200});
    post_ui_update([this, lr]() {
      if (!lr.ok()) {
        set_status_text("List error: " + lr.error.message);
        return;
      }
      entries_ = std::move(lr.value.entries);
      selected_index_ = -1;
      rebuild_file_list();
    });
  });
}

void AppUi::open_selected() {
  if (!active_source_ || selected_index_ < 0 ||
      static_cast<std::size_t>(selected_index_) >= entries_.size()) {
    return;
  }
  Node n = entries_[static_cast<std::size_t>(selected_index_)];
  if (n.kind == NodeKind::Directory || n.kind == NodeKind::Root) {
    current_dir_id_ = n.id;
    update_top_bar();
    enqueue_worker_task([this, n]() {
      auto lr = active_source_->list(n, ListOptions{state_.settings.show_hidden, 0, 200});
      post_ui_update([this, lr]() {
        if (!lr.ok()) {
          set_status_text("Open folder error: " + lr.error.message);
          return;
        }
        entries_ = std::move(lr.value.entries);
        selected_index_ = -1;
        rebuild_file_list();
      });
    });
  } else if (is_audio_node(n)) {
    trigger_preview_play_stop();
  } else if (is_mpc_node(n)) {
    trigger_inspect_selected();
  }
}

void AppUi::trigger_preview_play_stop() {
  if (!svc_.player || !active_source_) return;
  if (svc_.player->is_playing()) {
    svc_.player->stop();
    update_transport_labels();
    return;
  }
  if (selected_index_ < 0 || static_cast<std::size_t>(selected_index_) >= entries_.size()) {
    set_status_text("Select an audio sample to preview.");
    return;
  }
  Node n = entries_[static_cast<std::size_t>(selected_index_)];
  if (!is_audio_node(n)) {
    set_status_text("Selected file is not audio.");
    return;
  }
  WarpSettings ws = state_.settings.warp;
  enqueue_worker_task([this, n, ws]() {
    Error err = svc_.player->load_and_prepare(
        *active_source_, n, ws, 0.0, {},
        [this](const std::string& st) {
          post_ui_update([this, st]() { show_warp_indicator(st, false); });
        });
    if (err.ok()) {
      svc_.player->set_volume(preview_volume_);
      svc_.player->play();
    }
    post_ui_update([this, err, n]() {
      if (!err.ok()) {
        set_status_text("Preview failed: " + err.message);
      } else {
        const auto& wr = svc_.player->warp_readout();
        if (wr.offer_manual_switch_to_signalsmith) {
          show_warp_indicator("Rendering Warp... (tap Warp pill to switch to Signalsmith)", true);
        } else if (wr.skipped_low_confidence) {
          show_warp_indicator("Low confidence — kept unwarped until set manually.", false);
        } else {
          show_warp_indicator("", false);
        }
        set_status_text("Playing: " + n.name);
      }
      update_transport_labels();
      rebuild_file_list();
    });
  });
}

void AppUi::trigger_copy_selected() {
  if (!svc_.transfers || !active_source_ || selected_index_ < 0 ||
      static_cast<std::size_t>(selected_index_) >= entries_.size()) {
    set_status_text("Select a file to copy/import.");
    return;
  }
  Node n = entries_[static_cast<std::size_t>(selected_index_)];
  std::string dst = choose_local_export_dir();
  svc_.transfers->enqueue_copy(n, dst);
  enqueue_worker_task([this, dst]() {
    svc_.transfers->run_all_copies(*active_source_, ClashPolicy::RenameIncoming);
    post_ui_update([this, dst]() {
      set_status_text("Copy/Import finished to " + dst);
    });
  });
}

void AppUi::trigger_network_save_selected(bool confirmed_overwrite) {
  if (!active_source_ ||
      !has_capability(active_source_->capabilities(), CapabilityFlags::SaveWithOverwrite)) {
    set_status_text("Network Save requires an SMB2/3 or AFP mount.");
    return;
  }
  if (!confirmed_overwrite) {
    if (selected_index_ < 0 || static_cast<std::size_t>(selected_index_) >= entries_.size()) {
      set_status_text("Select a file to re-save/overwrite on Network mount.");
      return;
    }
    const Node& n = entries_[static_cast<std::size_t>(selected_index_)];
    pending_save_filename_ = n.name;
    pending_save_bytes_.clear();
    if (n.kind == NodeKind::File && n.size > 0 && n.size <= 16ull * 1024ull * 1024ull) {
      auto r = active_source_->read_range(n, 0, static_cast<std::size_t>(n.size));
      if (r.ok()) pending_save_bytes_ = std::move(r.value);
    }
    show_overwrite_modal(pending_save_filename_);
    return;
  }
  Node dir{current_dir_id_, current_dir_id_, "", NodeKind::Directory};
  std::string fname = pending_save_filename_;
  auto bytes = pending_save_bytes_;
  enqueue_worker_task([this, dir, fname, bytes]() {
    Error err = TransferQueue::network_save(*active_source_, dir, fname, bytes, true);
    post_ui_update([this, err, fname]() {
      set_status_text(err.ok() ? ("Saved (overwrite): " + fname)
                               : ("Network Save failed: " + err.message));
    });
  });
}

void AppUi::trigger_inspect_selected() {
  if (!active_source_ || selected_index_ < 0 ||
      static_cast<std::size_t>(selected_index_) >= entries_.size()) {
    return;
  }
  Node n = entries_[static_cast<std::size_t>(selected_index_)];
  enqueue_worker_task([this, n]() {
    auto insp = MpcInspector::inspect(*active_source_, n);
    if (!insp.ok()) {
      post_ui_update([this, insp]() {
        set_status_text("Inspect failed: " + insp.error.message);
      });
      return;
    }
    auto dep = DependencyResolver::resolve(*active_source_, n, insp.value);
    std::ostringstream os;
    os << "Type: " << to_string(insp.value.kind) << "\n";
    if (!insp.value.title.empty()) os << "Title: " << insp.value.title << "\n";
    if (insp.value.bpm > 0.0) os << "BPM: " << insp.value.bpm << "\n";
    if (!insp.value.key.empty()) os << "Key: " << insp.value.key << "\n";
    os << "Found: " << dep.found_count << "  Missing: " << dep.missing_count
       << "  Issues: " << dep.issue_count;

    // Use saved .xpj project BPM/key as Warp target (D15).
    bool updated_target = false;
    if (insp.value.kind == MpcFileKind::Project) {
      auto raw = active_source_->read_range(n, 0, static_cast<std::size_t>(
          std::min<std::uint64_t>(n.size > 0 ? n.size : 65536, 262144)));
      if (raw.ok()) {
        std::string txt(raw.value.begin(), raw.value.end());
        auto t = read_target_from_xpj_text(txt, state_.settings.warp);
        if (t.from_xpj) {
          state_.settings.warp.target_bpm = t.bpm;
          state_.settings.warp.target_key = t.key;
          state_.settings.warp.target_from_xpj = true;
          updated_target = true;
        }
      }
    }
    std::string summary = os.str();
    post_ui_update([this, summary, updated_target]() {
      inspect_text_ = summary;
      update_transport_labels();
      rebuild_file_list();
      set_status_text(updated_target ? "Inspected .xpj & updated Warp target."
                                     : "Inspection complete.");
    });
  });
}

void AppUi::trigger_add_selected_to_kit() {
  if (!svc_.kit || selected_index_ < 0 ||
      static_cast<std::size_t>(selected_index_) >= entries_.size()) {
    set_status_text("Select an audio sample to add to Kit Builder.");
    return;
  }
  const Node& n = entries_[static_cast<std::size_t>(selected_index_)];
  if (!is_audio_node(n)) {
    set_status_text("Only audio files can be assigned to pads.");
    return;
  }
  Error err = svc_.kit->assign_pad(selected_kit_pad_, n, 0);
  if (err.ok()) {
    set_status_text("Assigned " + n.name + " to pad A" + std::to_string(selected_kit_pad_ + 1));
    selected_kit_pad_ = (selected_kit_pad_ + 1) % 16;
    rebuild_kit_grid();
  } else {
    set_status_text(err.message);
  }
}

void AppUi::trigger_screenshot() {
  if (!svc_.display) {
    set_status_text("Screenshot failed: no display backend attached.");
    return;
  }
  // Runs on main/UI thread and capture_logical_rgb() guards map_ptr_ with fb_mutex_.
  auto res = capture_drm_screenshot(*svc_.display, state_.settings.screenshot_dir);
  if (res.ok()) {
    set_status_text("Saved screenshot: " + res.value);
    show_warp_indicator("Screenshot saved: " + res.value, offer_signalsmith_switch_);
  } else {
    set_status_text("Screenshot failed: " + res.error.message);
  }
}

void AppUi::refresh_diagnostics() {
#if CRATEBRIDGE_HAVE_LVGL
  if (diag_text_label_) {
    std::ostringstream os;
    if (svc_.display) {
      auto dm = svc_.display->mode();
      os << "DRM: " << (dm.real_drm ? "hardware" : "headless")
         << "  card=" << dm.device_path
         << "  phys=" << dm.physical_width << "x" << dm.physical_height
         << "  logical=" << dm.width << "x" << dm.height
         << "  rot90ccw=" << (dm.rotated_90_cw ? "yes" : "no")
         << "  fmt=" << to_string(dm.format) << "\n";
      os << "Evdev touch: "
         << (svc_.display->has_touch_device() ? svc_.display->touch_device_path() : "none") << "\n";
    }
    if (svc_.audio) {
      os << "ALSA audio: " << (svc_.audio->is_real_hardware_backend() ? "hardware" : "NullAudioOutput")
         << "  active=" << svc_.audio->active_device().device_id << "\n";
    }
    if (svc_.rawmidi) {
      os << "ALSA RawMIDI: "
         << (svc_.rawmidi->is_open() ? svc_.rawmidi->active_port_name() : "closed/unavailable") << "\n";
    }
    if (svc_.web) {
      std::string url = svc_.web->is_running()
                            ? ("http://" + std::string(web_bind_lan_ ? "<mpc-ip>" : "127.0.0.1") +
                               ":" + std::to_string(svc_.web->port()))
                            : "stopped";
      os << "Web Companion: " << url << "\n";
    }
    os << "\n" << ssh_debug_guidance() << "\n"
       << CredentialVault::kThreatModelNotice;
    lv_label_set_text(static_cast<lv_obj_t*>(diag_text_label_), os.str().c_str());
  }
  if (web_status_label_ && svc_.web) {
    std::string w = svc_.web->is_running()
                        ? ("Web URL: http://" +
                           std::string(web_bind_lan_ ? "<mpc-ip>" : "127.0.0.1") +
                           ":" + std::to_string(svc_.web->port()) +
                           (web_bind_lan_ ? " (LAN)" : " (localhost)"))
                        : "Web: stopped";
    lv_label_set_text(static_cast<lv_obj_t*>(web_status_label_), w.c_str());
  }
  if (diag_midi_label_ && svc_.rawmidi) {
    auto msgs = svc_.rawmidi->recent_unmapped(12);
    if (msgs.empty()) {
      lv_label_set_text(static_cast<lv_obj_t*>(diag_midi_label_), "(none captured yet)");
    } else {
      std::ostringstream os;
      for (const auto& m : msgs) os << m << "\n";
      lv_label_set_text(static_cast<lv_obj_t*>(diag_midi_label_), os.str().c_str());
    }
  }
#endif
}

void AppUi::tick(std::uint32_t elapsed_ms) {
  ui_clock_ms_ += elapsed_ms;
  drain_ui_updates();
  if (!initialized_) return;
#if CRATEBRIDGE_HAVE_LVGL
  lv_tick_inc(elapsed_ms);
  lv_timer_handler();
#endif
}

void AppUi::shutdown() {
  stop_worker();
  status_label_ = nullptr;
  warp_label_ = nullptr;
  breadcrumb_label_ = nullptr;
  warp_pill_btn_ = nullptr;
  warp_pill_label_ = nullptr;
  vault_web_label_ = nullptr;
  panel_browse_ = nullptr;
  panel_kit_ = nullptr;
  panel_mounts_ = nullptr;
  panel_diag_ = nullptr;
  file_list_ = nullptr;
  file_detail_label_ = nullptr;
  kit_grid_ = nullptr;
  kit_name_ta_ = nullptr;
  kit_status_label_ = nullptr;
  mount_list_ = nullptr;
  mount_host_ta_ = nullptr;
  mount_share_ta_ = nullptr;
  mount_user_ta_ = nullptr;
  mount_pass_ta_ = nullptr;
  mount_kind_dd_ = nullptr;
  mount_guest_sw_ = nullptr;
  mount_status_label_ = nullptr;
  vault_pin_ta_ = nullptr;
  vault_auto_sw_ = nullptr;
  vault_status_label_ = nullptr;
  web_status_label_ = nullptr;
  web_lan_sw_ = nullptr;
  diag_text_label_ = nullptr;
  diag_midi_label_ = nullptr;
  play_btn_label_ = nullptr;
  warp_btn_ = nullptr;
  warp_btn_label_ = nullptr;
  bpm_label_ = nullptr;
  pitch_label_ = nullptr;
  vol_slider_ = nullptr;
  seek_slider_ = nullptr;
  keyboard_ = nullptr;
  modal_overwrite_ = nullptr;
  modal_overwrite_label_ = nullptr;
  xpj_target_btn_ = nullptr;
  initialized_ = false;
  framebuffer_.clear();
}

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
  update_top_bar();
#if CRATEBRIDGE_HAVE_LVGL
  if (warp_label_) {
    lv_label_set_text(static_cast<lv_obj_t*>(warp_label_), warp_indicator_.c_str());
  }
#endif
}

void AppUi::handle_control_event(const MappedEvent& ev) {
  switch (ev.action) {
    case ControlAction::ScrollList:
    case ControlAction::MoveSelection: {
      if (entries_.empty()) break;
      int next = selected_index_ + (ev.value >= 0 ? 1 : -1);
      selected_index_ = std::clamp(next, 0, static_cast<int>(entries_.size()) - 1);
      rebuild_file_list();
      break;
    }
    case ControlAction::OpenOrSelect:
      open_selected();
      break;
    case ControlAction::StepFolder:
      if (ev.value < 0) navigate_up();
      else open_selected();
      break;
    case ControlAction::PlayStopAudition:
      trigger_preview_play_stop();
      break;
    case ControlAction::ToggleWarp:
      state_.settings.warp.bpm_warp_enabled = !state_.settings.warp.bpm_warp_enabled;
      state_.settings.warp.pitch_warp_enabled = !state_.settings.warp.pitch_warp_enabled;
      update_transport_labels();
      break;
    case ControlAction::TriggerPad:
      if (active_screen_ == UiScreen::KitBuilder && svc_.kit && active_source_ && svc_.audio) {
        int p = ev.value;
        selected_kit_pad_ = p;
        enqueue_worker_task([this, p]() {
          (void)svc_.kit->audition_pad(p, *active_source_, *svc_.audio);
        });
      } else if (ev.value >= 0 && static_cast<std::size_t>(ev.value) < entries_.size()) {
        selected_index_ = ev.value;
        trigger_preview_play_stop();
      }
      break;
    case ControlAction::AdjustPreviewVol:
      preview_volume_ = std::clamp(preview_volume_ + static_cast<float>(ev.value) * 0.05f, 0.0f, 1.0f);
      if (svc_.player) svc_.player->set_volume(preview_volume_);
#if CRATEBRIDGE_HAVE_LVGL
      if (vol_slider_) lv_slider_set_value(static_cast<lv_obj_t*>(vol_slider_), static_cast<int>(preview_volume_ * 100.0f), LV_ANIM_OFF);
#endif
      break;
    case ControlAction::AdjustSeekOffset:
      seek_ratio_ = std::clamp(seek_ratio_ + static_cast<float>(ev.value) * 0.02f, 0.0f, 1.0f);
      if (svc_.player) svc_.player->seek(seek_ratio_ * svc_.player->metadata().duration_sec);
#if CRATEBRIDGE_HAVE_LVGL
      if (seek_slider_) lv_slider_set_value(static_cast<lv_obj_t*>(seek_slider_), static_cast<int>(seek_ratio_ * 100.0f), LV_ANIM_OFF);
#endif
      break;
    case ControlAction::AdjustTargetBpm:
      state_.settings.warp.target_bpm =
          std::clamp(state_.settings.warp.target_bpm + ev.value, 40.0, 220.0);
      update_transport_labels();
      break;
    case ControlAction::AdjustPitchSemi:
      pitch_override_semitones_ = std::clamp(pitch_override_semitones_ + ev.value, -12, 12);
      update_transport_labels();
      break;
    default:
      break;
  }
}

std::string AppUi::vault_notice() const {
  return CredentialVault::kThreatModelNotice;
}

}  // namespace cratebridge
