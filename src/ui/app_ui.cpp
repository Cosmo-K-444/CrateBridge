#include "ui/app_ui.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sstream>
#ifndef _WIN32
#include <sys/wait.h>
#endif

#include "core/file_atomic.hpp"
#include "core/logger.hpp"
#include "core/path_safety.hpp"
#include "core/source_registry.hpp"
#include "core/tag_store.hpp"
#include "kit-builder/kit_builder.hpp"
#include "local/local_source.hpp"
#include "platform/display_backend.hpp"
#include "platform/rawmidi_input.hpp"
#include "platform/screenshot.hpp"
#include "platform/vault.hpp"
#include "platform/web_companion.hpp"
#include "preview/alsa_output.hpp"
#include "preview/audio_decoder.hpp"
#include "preview/bpm_key_analyzer.hpp"
#include "preview/preview_cache.hpp"
#include "preview/preview_player.hpp"
#include "transfer/transfer_queue.hpp"
#include "vfs/vfs_protocol.hpp"

#if CRATEBRIDGE_HAVE_LVGL
#include <lvgl.h>
extern "C" {
LV_FONT_DECLARE(wingman_display_44);
}
#endif

namespace cratebridge {

namespace fs = std::filesystem;

namespace {

std::string timestamp_hms() {
  std::time_t now = std::time(nullptr);
  std::tm tm{};
#ifdef _WIN32
  localtime_s(&tm, &now);
#else
  localtime_r(&now, &tm);
#endif
  char buf[16];
  std::strftime(buf, sizeof(buf), "%H:%M:%S", &tm);
  return std::string(buf);
}

std::string clean_subpath(std::string s) {
  std::replace(s.begin(), s.end(), '\\', '/');
  while (!s.empty() && s.front() == '/') s.erase(s.begin());
  while (!s.empty() && s.back() == '/') s.pop_back();
  return s;
}

std::string format_profile_display(const SourceProfile& p) {
  std::string d = vfs::format_display_label(p.label, p.share, p.subpath);
  return d.empty() ? (p.share.empty() ? p.id : p.share) : d;
}

std::string format_profile_sidebar(const SourceProfile& p) {
  std::string d = vfs::format_mount_folder_name(p.label, p.share, p.subpath);
  return d.empty() ? (p.share.empty() ? p.id : p.share) : d;
}

std::string shell_quote_single(const std::string& s) {
  std::string out = "'";
  for (char c : s) {
    if (c == '\'') out += "'\\''";
    else out.push_back(c);
  }
  out.push_back('\'');
  return out;
}

#ifndef _WIN32
bool file_contains_text(const fs::path& path, const std::string& needle) {
  std::ifstream ifs(path);
  if (!ifs) return false;
  std::string line;
  while (std::getline(ifs, line)) {
    if (line.find(needle) != std::string::npos) return true;
  }
  return false;
}
#endif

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

std::string node_type_tag(const Node& n) {
  if (n.kind == NodeKind::Directory || n.kind == NodeKind::Root) return "DIR";
  if (n.kind == NodeKind::Symlink) return "LNK";
  std::string ext = lowercase_extension(n.name);
  if (ext == ".wav") return "WAV";
  if (ext == ".aif" || ext == ".aiff") return "AIF";
  if (ext == ".flac") return "FLC";
  if (ext == ".mp3") return "MP3";
  if (ext == ".ogg") return "OGG";
  if (ext == ".xpj") return "XPJ";
  if (ext == ".xpm") return "XPM";
  if (ext == ".xpn") return "XPN";
  if (ext == ".mid" || ext == ".midi") return "MID";
  return "FILE";
}

std::string lowercase_ascii(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

int file_group_rank(const Node& n) {
  if (n.kind == NodeKind::Directory || n.kind == NodeKind::Root) return 0;
  std::string ext = lowercase_ascii(lowercase_extension(n.name));
  if (ext == ".wav" || ext == ".aif" || ext == ".aiff" ||
      ext == ".flac" || ext == ".mp3" || ext == ".ogg") {
    return 1;
  }
  if (ext == ".xpj" || ext == ".xpm" || ext == ".xpn") {
    return 2;
  }
  if (ext == ".mid" || ext == ".midi") {
    return 3;
  }
  return 4;
}

bool is_audio_node(const Node& n) {
  if (n.kind != NodeKind::File) return false;
  std::string ext = lowercase_extension(n.name);
  return ext == ".wav" || ext == ".aif" || ext == ".aiff" ||
         ext == ".flac" || ext == ".mp3" || ext == ".ogg";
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
// Matte Black + Crimson (#E11D48) retro hardware palette.
constexpr std::uint32_t kColBg = 0x000000;
constexpr std::uint32_t kColPanel = 0x0C0C0D;
constexpr std::uint32_t kColBar = 0x0C0C0D;
constexpr std::uint32_t kColBarHi = 0x131316;
constexpr std::uint32_t kColSideHi = 0x101012;
constexpr std::uint32_t kColCard = 0x181818;
constexpr std::uint32_t kColCardHi = 0x1D1D20;
constexpr std::uint32_t kColBtnHi = 0x1E1E21;
constexpr std::uint32_t kColPressed = 0x262629;
constexpr std::uint32_t kColBorder = 0x2A2E35;
constexpr std::uint32_t kColText = 0xF8FAFC;
constexpr std::uint32_t kColMuted = 0x94A3B8;
constexpr std::uint32_t kColAccent = 0xE11D48;
constexpr std::uint32_t kColAccentHi = 0xF02753;
constexpr std::uint32_t kColPlay = 0x15803D;
constexpr std::uint32_t kColPlayHi = 0x16A34A;
constexpr std::uint32_t kColPlayBorder = 0x22C55E;
constexpr std::uint32_t kColSelBg = 0x240912;
constexpr std::uint32_t kColSelEnd = 0x17080E;
constexpr std::uint32_t kColFolder = 0xF8FAFC;
constexpr std::uint32_t kColWarn = 0xF59E0B;
constexpr std::uint32_t kColDanger = 0x991B1B;
constexpr std::uint32_t kColDangerHi = 0xA91F1F;
constexpr std::uint32_t kColBtn = 0x181818;
constexpr int kPoolRows = 16;
constexpr int kRowHCompact = 48;
constexpr int kRowHAudio = 94;
constexpr int kRowGap = 6;
constexpr int kWaveStripH = 34;

std::string format_audio_meta_short(const AudioMetadata& m) {
  if (m.sample_rate == 0) return {};
  char buf[64];
  std::snprintf(buf, sizeof(buf), "%.1fk %ub %uch %.1fs",
                static_cast<double>(m.sample_rate) / 1000.0,
                static_cast<unsigned>(m.bit_depth),
                static_cast<unsigned>(m.channels),
                m.duration_sec);
  return std::string(buf);
}

// Custom numeric / IP keyboard map (includes '.' directly for IPv4 entry).
const char* const kIpNumberMap[] = {
    "1", "2", "3", LV_SYMBOL_BACKSPACE, "\n",
    "4", "5", "6", "abc", "\n",
    "7", "8", "9", "-", "\n",
    LV_SYMBOL_CLOSE, "0", ".", LV_SYMBOL_OK, ""
};
const lv_buttonmatrix_ctrl_t kIpNumberCtrl[] = {
    static_cast<lv_buttonmatrix_ctrl_t>(1), static_cast<lv_buttonmatrix_ctrl_t>(1),
    static_cast<lv_buttonmatrix_ctrl_t>(1), static_cast<lv_buttonmatrix_ctrl_t>(2),
    static_cast<lv_buttonmatrix_ctrl_t>(1), static_cast<lv_buttonmatrix_ctrl_t>(1),
    static_cast<lv_buttonmatrix_ctrl_t>(1), static_cast<lv_buttonmatrix_ctrl_t>(2),
    static_cast<lv_buttonmatrix_ctrl_t>(1), static_cast<lv_buttonmatrix_ctrl_t>(1),
    static_cast<lv_buttonmatrix_ctrl_t>(1), static_cast<lv_buttonmatrix_ctrl_t>(2),
    static_cast<lv_buttonmatrix_ctrl_t>(1), static_cast<lv_buttonmatrix_ctrl_t>(1),
    static_cast<lv_buttonmatrix_ctrl_t>(1), static_cast<lv_buttonmatrix_ctrl_t>(2),
};

const char* node_symbol(const Node& n, bool is_playing_here) {
  if (n.kind == NodeKind::Directory || n.kind == NodeKind::Root) return LV_SYMBOL_DIRECTORY;
  if (is_audio_node(n)) return is_playing_here ? LV_SYMBOL_PLAY : LV_SYMBOL_AUDIO;
  return LV_SYMBOL_FILE;
}

lv_obj_t* make_btn(lv_obj_t* parent, const char* text, int w, int h,
                   std::uint32_t bg, lv_event_cb_t cb, void* user_data) {
  lv_obj_t* b = lv_button_create(parent);
  if (w > 0 && h > 0) lv_obj_set_size(b, w, h);
  const std::uint32_t grad_top =
      (bg == kColAccent) ? kColAccentHi
      : (bg == kColPlay) ? kColPlayHi
      : (bg == kColDanger) ? kColDangerHi
      : (bg == kColBtn || bg == kColCard) ? kColBtnHi
      : bg;
  lv_obj_set_style_bg_color(b, lv_color_hex(grad_top), 0);
  lv_obj_set_style_bg_grad_color(b, lv_color_hex(bg), 0);
  lv_obj_set_style_bg_grad_dir(b, LV_GRAD_DIR_VER, 0);
  lv_obj_set_style_bg_color(b, lv_color_hex(kColPressed), LV_STATE_PRESSED);
  lv_obj_set_style_bg_grad_dir(b, LV_GRAD_DIR_NONE, LV_STATE_PRESSED);
  lv_obj_set_style_border_width(b, 1, 0);
  lv_obj_set_style_border_color(
      b, lv_color_hex(bg == kColAccent ? 0xFB486E
                      : (bg == kColPlay ? kColPlayBorder
                      : (bg == kColDanger ? 0xB91C1C : kColBorder))), 0);
  lv_obj_set_style_border_color(b, lv_color_hex(kColAccent), LV_STATE_PRESSED);
  lv_obj_set_style_radius(b, 5, 0);
  lv_obj_set_style_shadow_width(b, 0, 0);
  lv_obj_set_style_pad_hor(b, 10, 0);
  lv_obj_set_style_pad_ver(b, 4, 0);
  if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, user_data);
  lv_obj_t* lbl = lv_label_create(b);
  lv_label_set_text(lbl, text);
  lv_obj_set_style_text_color(lbl, lv_color_hex(kColText), 0);
  lv_obj_center(lbl);
  return b;
}

lv_obj_t* make_lbl(lv_obj_t* parent, const char* text, std::uint32_t color) {
  lv_obj_t* l = lv_label_create(parent);
  lv_label_set_text(l, text);
  lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
  return l;
}

void style_textarea(lv_obj_t* ta) {
  lv_textarea_set_one_line(ta, true);
  lv_obj_set_scroll_dir(ta, LV_DIR_HOR);
  lv_obj_set_style_bg_color(ta, lv_color_hex(kColPanel), 0);
  lv_obj_set_style_bg_opa(ta, LV_OPA_COVER, 0);
  lv_obj_set_style_text_color(ta, lv_color_hex(kColText), 0);
  lv_obj_set_style_border_width(ta, 1, 0);
  lv_obj_set_style_border_color(ta, lv_color_hex(kColBorder), 0);
  lv_obj_set_style_border_color(ta, lv_color_hex(kColAccent), LV_STATE_FOCUSED);
  lv_obj_set_style_border_width(ta, 1, LV_STATE_FOCUSED);
  lv_obj_set_style_radius(ta, 3, 0);
  lv_obj_set_style_pad_hor(ta, 10, 0);
  lv_obj_set_style_pad_ver(ta, 6, 0);
  lv_obj_set_style_text_color(ta, lv_color_hex(kColMuted), LV_PART_TEXTAREA_PLACEHOLDER);

  // Crisp, stable blinking cursor (zero vertical jump).
  lv_obj_set_style_border_width(ta, 2, LV_PART_CURSOR | LV_STATE_FOCUSED);
  lv_obj_set_style_border_color(ta, lv_color_hex(kColAccent), LV_PART_CURSOR | LV_STATE_FOCUSED);
  lv_obj_set_style_border_side(ta, LV_BORDER_SIDE_LEFT, LV_PART_CURSOR | LV_STATE_FOCUSED);
  lv_obj_set_style_bg_opa(ta, LV_OPA_TRANSP, LV_PART_CURSOR | LV_STATE_FOCUSED);
  lv_obj_set_style_anim_duration(ta, 500, LV_PART_CURSOR | LV_STATE_FOCUSED);
}

void style_switch_crimson(lv_obj_t* sw) {
  lv_obj_set_style_bg_color(sw, lv_color_hex(kColCard), LV_PART_MAIN);
  lv_obj_set_style_border_width(sw, 1, LV_PART_MAIN);
  lv_obj_set_style_border_color(sw, lv_color_hex(kColBorder), LV_PART_MAIN);
  lv_obj_set_style_radius(sw, LV_RADIUS_CIRCLE, LV_PART_MAIN);
  lv_obj_set_style_bg_color(sw, lv_color_hex(kColAccent), LV_PART_INDICATOR | LV_STATE_CHECKED);
  lv_obj_set_style_radius(sw, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
  lv_obj_set_style_bg_color(sw, lv_color_hex(kColText), LV_PART_KNOB);
  lv_obj_set_style_radius(sw, LV_RADIUS_CIRCLE, LV_PART_KNOB);
}

void draw_vector_star(lv_layer_t* layer, const lv_area_t& area,
                      bool filled, std::uint32_t color) {
  if (!layer) return;
  const float cx = 0.5f * static_cast<float>(area.x1 + area.x2);
  const float cy = 0.5f * static_cast<float>(area.y1 + area.y2);
  const float r_out = std::max(4.0f, 0.36f * static_cast<float>(
      std::min(area.x2 - area.x1, area.y2 - area.y1)));
  const float r_in = r_out * 0.42f;
  constexpr float kPi = 3.14159265358979323846f;
  lv_point_precise_t pts[10];
  for (int i = 0; i < 10; ++i) {
    float ang = -0.5f * kPi + static_cast<float>(i) * (kPi / 5.0f);
    float r = (i % 2 == 0) ? r_out : r_in;
    pts[i].x = cx + std::cos(ang) * r;
    pts[i].y = cy + std::sin(ang) * r;
  }
  if (filled) {
    lv_draw_triangle_dsc_t td;
    lv_draw_triangle_dsc_init(&td);
    td.color = lv_color_hex(color);
    td.opa = LV_OPA_COVER;
    td.p[0].x = cx;
    td.p[0].y = cy;
    for (int i = 0; i < 10; ++i) {
      td.p[1] = pts[i];
      td.p[2] = pts[(i + 1) % 10];
      lv_draw_triangle(layer, &td);
    }
  } else {
    lv_draw_line_dsc_t ld;
    lv_draw_line_dsc_init(&ld);
    ld.color = lv_color_hex(color);
    ld.width = 2;
    ld.opa = LV_OPA_COVER;
    ld.round_start = 1;
    ld.round_end = 1;
    for (int i = 0; i < 10; ++i) {
      ld.p1 = pts[i];
      ld.p2 = pts[(i + 1) % 10];
      lv_draw_line(layer, &ld);
    }
  }
}

void draw_vector_camera(lv_layer_t* layer, const lv_area_t& area, std::uint32_t color) {
  if (!layer) return;
  const std::int32_t cx = (area.x1 + area.x2) / 2;
  const std::int32_t cy = (area.y1 + area.y2) / 2;
  lv_draw_fill_dsc_t fd;
  lv_draw_fill_dsc_init(&fd);
  fd.opa = LV_OPA_COVER;
  fd.color = lv_color_hex(color);

  // Camera body (24x16)
  fd.radius = 3;
  lv_area_t body{cx - 12, cy - 6, cx + 12, cy + 9};
  lv_draw_fill(layer, &fd, &body);

  // Top viewfinder bump (10x4)
  fd.radius = 2;
  lv_area_t prism{cx - 5, cy - 9, cx + 5, cy - 5};
  lv_draw_fill(layer, &fd, &prism);

  // Shutter button (4x2)
  fd.radius = 1;
  lv_area_t shutter{cx + 6, cy - 8, cx + 10, cy - 6};
  lv_draw_fill(layer, &fd, &shutter);

  // Lens cutout ring (dark) + inner glass dot
  fd.radius = LV_RADIUS_CIRCLE;
  fd.color = lv_color_hex(kColCard);
  lv_area_t ring{cx - 5, cy - 4, cx + 5, cy + 6};
  lv_draw_fill(layer, &fd, &ring);

  fd.color = lv_color_hex(color);
  lv_area_t glass{cx - 2, cy - 1, cx + 2, cy + 3};
  lv_draw_fill(layer, &fd, &glass);
}

lv_obj_t* make_side_icon_btn(lv_obj_t* parent, const char* symbol, const char* text,
                             int w, int h, std::uint32_t icon_color,
                             lv_event_cb_t cb, void* user_data) {
  lv_obj_t* b = lv_button_create(parent);
  lv_obj_set_size(b, w, h);
  lv_obj_set_style_bg_color(b, lv_color_hex(kColBtnHi), 0);
  lv_obj_set_style_bg_grad_color(b, lv_color_hex(kColBtn), 0);
  lv_obj_set_style_bg_grad_dir(b, LV_GRAD_DIR_VER, 0);
  lv_obj_set_style_bg_color(b, lv_color_hex(kColPressed), LV_STATE_PRESSED);
  lv_obj_set_style_bg_grad_dir(b, LV_GRAD_DIR_NONE, LV_STATE_PRESSED);
  lv_obj_set_style_border_width(b, 1, 0);
  lv_obj_set_style_border_color(b, lv_color_hex(kColBorder), 0);
  lv_obj_set_style_border_color(b, lv_color_hex(kColAccent), LV_STATE_PRESSED);
  lv_obj_set_style_radius(b, 5, 0);
  lv_obj_set_style_shadow_width(b, 0, 0);
  lv_obj_set_style_pad_hor(b, 10, 0);
  lv_obj_set_style_pad_ver(b, 4, 0);
  if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, user_data);

  lv_obj_t* ic = lv_label_create(b);
  lv_label_set_text(ic, symbol ? symbol : "");
  lv_obj_set_style_text_font(ic, &lv_font_montserrat_16, 0);
  lv_obj_set_style_text_color(ic, lv_color_hex(icon_color), 0);
  lv_obj_align(ic, LV_ALIGN_LEFT_MID, 0, 0);

  lv_obj_t* lbl = lv_label_create(b);
  lv_label_set_text(lbl, text ? text : "");
  lv_obj_set_style_text_font(lbl, &lv_font_montserrat_18, 0);
  lv_obj_set_style_text_color(lbl, lv_color_hex(kColText), 0);
  lv_obj_set_width(lbl, w - 46);
  lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_LEFT, 0);
  lv_label_set_long_mode(lbl, LV_LABEL_LONG_MODE_DOTS);
  lv_obj_align(lbl, LV_ALIGN_LEFT_MID, 24, 0);
  return b;
}

void style_knob_arc(lv_obj_t* arc) {
  lv_arc_set_bg_angles(arc, 135, 45);
  lv_obj_set_style_arc_width(arc, 6, LV_PART_MAIN);
  lv_obj_set_style_arc_color(arc, lv_color_hex(kColBorder), LV_PART_MAIN);
  lv_obj_set_style_arc_rounded(arc, true, LV_PART_MAIN);
  lv_obj_set_style_arc_width(arc, 6, LV_PART_INDICATOR);
  lv_obj_set_style_arc_color(arc, lv_color_hex(kColAccent), LV_PART_INDICATOR);
  lv_obj_set_style_arc_rounded(arc, true, LV_PART_INDICATOR);
  lv_obj_set_style_bg_color(arc, lv_color_hex(kColText), LV_PART_KNOB);
  lv_obj_set_style_border_width(arc, 2, LV_PART_KNOB);
  lv_obj_set_style_border_color(arc, lv_color_hex(kColAccent), LV_PART_KNOB);
  lv_obj_set_style_radius(arc, LV_RADIUS_CIRCLE, LV_PART_KNOB);
  lv_obj_set_style_pad_all(arc, 2, LV_PART_KNOB);
  lv_obj_set_ext_click_area(arc, 8);
}

void drm_flush_cb(lv_display_t* disp, const lv_area_t* area, std::uint8_t* px_map) {
  auto* backend = static_cast<DisplayBackend*>(lv_display_get_user_data(disp));
  if (backend && backend->is_real_hardware_backend() && area && px_map) {
    int stride = area->x2 - area->x1 + 1;
    backend->flush_rect(area->x1, area->y1, area->x2, area->y2,
                        reinterpret_cast<const std::uint32_t*>(px_map), stride,
                        lv_display_flush_is_last(disp));
  }
  lv_display_flush_ready(disp);
}

void evdev_read_cb(lv_indev_t* indev, lv_indev_data_t* data) {
  if (!data) return;
  TouchState ts{};
  auto* backend = static_cast<DisplayBackend*>(lv_indev_get_user_data(indev));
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
    : state_(state), svc_(services), browse_spots_(state.settings.browse_spots) {}

AppUi::~AppUi() { shutdown(); }

void AppUi::attach_display(DisplayBackend* backend) {
  svc_.display = backend;
}

void AppUi::set_services(AppServices services) {
  svc_ = services;
}

void AppUi::remember_session_password(const std::string& profile_id, const std::string& pass) {
  if (profile_id.empty()) return;
  if (!pass.empty()) {
    session_passwords_[profile_id] = pass;
  }
}

std::string AppUi::resolve_profile_password(const SourceProfile& profile,
                                            const std::string& typed_pass) const {
  if (profile.guest) return {};
  if (!typed_pass.empty()) return typed_pass;
  if (!profile.secret_vault_key.empty() && svc_.vault && svc_.vault->is_unlocked()) {
    auto sr = svc_.vault->get_secret(profile.secret_vault_key);
    if (sr.ok() && !sr.value.empty()) return sr.value;
  }
  auto it = session_passwords_.find(profile.id);
  if (it != session_passwords_.end()) return it->second;
  return {};
}

void AppUi::persist_settings() {
  if (state_.settings_path.empty()) return;
  Error err;
  if (state_.settings_mutex) {
    std::lock_guard<std::mutex> lock(*state_.settings_mutex);
    err = state_.settings.save_to_file(state_.settings_path);
  } else {
    err = state_.settings.save_to_file(state_.settings_path);
  }
  if (!err.ok()) {
    Logger::instance().log(LogLevel::Warn, "settings",
                           "save failed (" + state_.settings_path + "): " + err.message);
  }
}

void AppUi::start_worker_thread() {
  if (worker_thread_.joinable()) return;
  {
    std::lock_guard<std::mutex> lock(worker_mutex_);
    worker_stop_ = false;
  }
  worker_thread_ = std::thread([this]() { worker_loop(); });
}

void AppUi::enqueue_worker_task(std::function<void()> fn) {
  start_worker_thread();
  {
    std::lock_guard<std::mutex> lock(worker_mutex_);
    high_prio_jobs_.push_back(std::move(fn));
  }
  worker_cv_.notify_one();
}

void AppUi::enqueue_background_peaks_for_visible(int first_idx, int last_idx) {
  if (entries_.empty() || (viewing_tags_ && tags_active_tag_key_.empty())) return;
  const std::string fallback_skey = current_source_cache_key();
  const std::uint64_t gen = nav_generation_.load();

  std::vector<PeakJob> jobs;
  int lo = std::max(0, first_idx);
  int hi = std::min(static_cast<int>(entries_.size()) - 1, last_idx);
  for (int i = lo; i <= hi; ++i) {
    const Node& n = entries_[static_cast<std::size_t>(i)];
    if (!is_audio_node(n)) continue;
    RemoteSource* src = nullptr;
    std::string skey = fallback_skey;
    if (viewing_tags_ && !tags_active_tag_key_.empty()) {
      std::string dummy_rel, prof_id, lroot;
      bool is_loc = false;
      std::string tskey;
      sample_source_and_rel_for_entry(i, tskey, dummy_rel, &is_loc, &prof_id, &lroot);
      if (is_loc && !lroot.empty()) {
        if (local_source_ && local_root_path_ == lroot) {
          src = local_source_.get();
        }
        skey = "local:" + lroot;
      } else if (!is_loc && !prof_id.empty()) {
        auto mit = mounted_sources_.find(prof_id);
        if (mit != mounted_sources_.end() && mit->second) src = mit->second.get();
        skey = "smb:" + prof_id;
      }
    } else {
      src = current_browse_source();
    }
    if (!src) continue;
    std::string ck = make_peak_cache_key(skey, n);
    {
      std::lock_guard<std::mutex> lock(peak_mutex_);
      auto it = peak_cache_.find(ck);
      if (it != peak_cache_.end() && (it->second.loaded || it->second.failed)) continue;
    }
    jobs.push_back(PeakJob{src, skey, n, gen});
  }
  if (jobs.empty()) return;

  // Smallest files first (NO hard size cap: large files run last and update progressively).
  std::sort(jobs.begin(), jobs.end(), [](const PeakJob& a, const PeakJob& b) {
    return a.node.size < b.node.size;
  });

  start_worker_thread();
  {
    std::lock_guard<std::mutex> lock(worker_mutex_);
    peak_jobs_ = std::move(jobs);
  }
  worker_cv_.notify_one();
}

void AppUi::worker_loop() {
  for (;;) {
    std::function<void()> high_job;
    PeakJob peak_job{};
    bool has_peak = false;
    {
      std::unique_lock<std::mutex> lock(worker_mutex_);
      worker_cv_.wait(lock, [this]() {
        return worker_stop_ || !high_prio_jobs_.empty() || !peak_jobs_.empty();
      });
      if (worker_stop_) return;
      if (!high_prio_jobs_.empty()) {
        high_job = std::move(high_prio_jobs_.front());
        high_prio_jobs_.pop_front();
      } else if (!peak_jobs_.empty()) {
        peak_job = std::move(peak_jobs_.front());
        peak_jobs_.erase(peak_jobs_.begin());
        has_peak = true;
      }
    }

    if (high_job) {
      worker_busy_.store(true);
      high_job();
      worker_busy_.store(false);
      continue;
    }

    if (has_peak) {
      if (peak_job.generation != nav_generation_.load() || !peak_job.source) continue;
      std::string ck = make_peak_cache_key(peak_job.source_key, peak_job.node);
      {
        std::lock_guard<std::mutex> lock(peak_mutex_);
        auto it = peak_cache_.find(ck);
        if (it != peak_cache_.end() && (it->second.loaded || it->second.failed)) continue;
      }

      std::error_code ec;
      auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
      fs::path tmp_path = fs::temp_directory_path(ec) /
                          ("cb_pk_" + std::to_string(stamp) + ".tmp");
      if (ec) continue;

      Error rf_err = peak_job.source->read_to_file(
          peak_job.node, tmp_path.string(), peak_job.node.size);
      if (!rf_err.ok() || peak_job.generation != nav_generation_.load()) {
        fs::remove(tmp_path, ec);
        if (!rf_err.ok()) {
          std::lock_guard<std::mutex> lock(peak_mutex_);
          PeakCacheEntry pe;
          pe.failed = true;
          peak_cache_[ck] = std::move(pe);
        }
        continue;
      }

      std::ifstream ifs(tmp_path, std::ios::binary);
      std::vector<std::uint8_t> raw((std::istreambuf_iterator<char>(ifs)),
                                    std::istreambuf_iterator<char>());
      ifs.close();
      fs::remove(tmp_path, ec);

      PeakCacheEntry entry;
      auto decoded = AudioDecoder::decode(raw, &entry.meta);
      if (decoded.ok()) {
        entry.peaks = compute_waveform_peaks(decoded.value, 128);
        entry.loaded = true;
        entry.progress = 1.0f;
      } else {
        entry.failed = true;
      }

      {
        std::lock_guard<std::mutex> lock(peak_mutex_);
        if (peak_cache_.find(ck) == peak_cache_.end()) {
          peak_lru_.push_back(ck);
          while (peak_lru_.size() > kMaxPeakCacheEntries) {
            peak_cache_.erase(peak_lru_.front());
            peak_lru_.pop_front();
          }
        }
        peak_cache_[ck] = std::move(entry);
      }

      std::string nid = peak_job.node.id;
      std::uint64_t jgen = peak_job.generation;
      post_ui_update([this, nid, jgen]() {
        if (jgen != nav_generation_.load()) return;
        invalidate_waveform_for_node(nid);
      });
    }
  }
}

void AppUi::start_audio_playback(double start_ratio) {
  stop_audio_playback();
  if (!svc_.player) return;
  svc_.player->clear_stop_request();
  svc_.player->set_volume(preview_volume_);
  svc_.player->set_live_warp(state_.settings.warp, static_cast<double>(pitch_override_semitones_));
  playback_starting_ = true;
  audio_thread_ = std::thread([this, start_ratio]() {
    svc_.player->play_from_ratio(start_ratio);
    post_ui_update([this]() {
      playback_starting_ = false;
      last_is_playing_ = false;
      update_transport_labels();
      invalidate_waveform_for_node(loaded_waveform_node_id_);
    });
  });
}

void AppUi::stop_audio_playback() {
  if (svc_.player && svc_.player->metadata().duration_sec > 0.0) {
    last_stopped_ratio_ = svc_.player->position_ratio();
    seek_ratio_ = static_cast<float>(std::clamp(last_stopped_ratio_, 0.0, 1.0));
  pending_seek_apply_ = false;
  last_seek_settle_until_ms_ = 0;
  }
  playback_starting_ = false;
  if (svc_.player) {
    svc_.player->stop();
  }
  if (audio_thread_.joinable()) {
    audio_thread_.join();
  }
  last_is_playing_ = false;
}

void AppUi::on_live_warp_param_changed(bool pitch_touched) {
  (void)pitch_touched;
  // Locked rule: BPM & Pitch are tied to Warp - no auto-pitch-warp when Warp is OFF.
  if (svc_.player) {
    svc_.player->set_live_warp(state_.settings.warp,
                               static_cast<double>(pitch_override_semitones_));
  }
  update_transport_labels();
}

void AppUi::sync_transport_from_sample(const AudioMetadata&, const SampleMusicalInfo& info) {
  if (info.bpm > 0.0) {
    state_.settings.warp.target_bpm = std::clamp(info.bpm, 40.0, 220.0);
  }
  pitch_override_semitones_ = 0;
  qlink_pitch_accum_ = 0;
  if (svc_.player) {
    svc_.player->set_live_warp(state_.settings.warp, 0.0);
  }
  update_transport_labels();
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
  nav_generation_.fetch_add(1);
  stop_audio_playback();
  {
    std::lock_guard<std::mutex> lock(worker_mutex_);
    worker_stop_ = true;
    high_prio_jobs_.clear();
    peak_jobs_.clear();
  }
  worker_cv_.notify_all();
  if (worker_thread_.joinable()) {
    worker_thread_.join();
  }
  worker_busy_.store(false);
  preview_loading_ = false;
}

std::string AppUi::current_source_cache_key() const {
  if (active_kind_ == SourceKind::Local) {
    return "local:" + local_root_path_;
  }
  return "smb:" + active_profile_id_;
}

std::string AppUi::make_peak_cache_key(const std::string& source_key, const Node& n) {
  return source_key + "|" + n.id + "|" + std::to_string(n.size) + "|" +
         std::to_string(n.modified_unix);
}

RemoteSource* AppUi::current_browse_source() const {
  if (active_kind_ == SourceKind::Local) {
    return local_source_.get();
  }
  if (!active_profile_id_.empty()) {
    auto it = mounted_sources_.find(active_profile_id_);
    if (it != mounted_sources_.end()) return it->second.get();
  }
  return nullptr;
}

std::string AppUi::boot_launcher_dir() const {
  if (!state_.settings_path.empty()) {
    fs::path parent = fs::path(state_.settings_path).parent_path();
    if (!parent.empty()) return parent.string();
  }
  return fs::current_path().string();
}

std::string AppUi::format_breadcrumb_text(const std::string& source_label,
                                          const std::string& dir_id) {
  std::string src = source_label;
  std::string dir = clean_subpath(dir_id);
  if (dir.empty()) return src + " /";
  // Avoid repeating the trailing subpath segment if source_label already includes it
  // (e.g. "milhouse/mpc" + "mpc" -> "milhouse/mpc").
  std::size_t slash = src.find_last_of('/');
  if (slash != std::string::npos) {
    std::string tail = src.substr(slash + 1);
    if (dir == tail) return src;
    if (dir.size() > tail.size() &&
        dir.compare(0, tail.size(), tail) == 0 &&
        dir[tail.size()] == '/') {
      return src + " / " + dir.substr(tail.size() + 1);
    }
  }
  return src + " / " + dir;
}

void AppUi::sort_browser_entries(std::vector<Node>& entries) {
  std::sort(entries.begin(), entries.end(), [](const Node& a, const Node& b) {
    int ga = file_group_rank(a);
    int gb = file_group_rank(b);
    if (ga != gb) return ga < gb;
    if (ga == 4) {
      std::string ea = lowercase_ascii(lowercase_extension(a.name));
      std::string eb = lowercase_ascii(lowercase_extension(b.name));
      if (ea != eb) return ea < eb;
    }
    std::string la = lowercase_ascii(a.name);
    std::string lb = lowercase_ascii(b.name);
    if (la != lb) return la < lb;
    return a.name < b.name;
  });
}

void AppUi::probe_boot_persistence_state() {
  bool daemon_unit_present = false;
  bool daemon_active = false;
  bool dropin_present = false;
#ifndef _WIN32
  std::error_code ec;
  daemon_unit_present = fs::exists("/run/systemd/system/cratebridge-daemon.service", ec);
  if (daemon_unit_present) {
    int raw_rc = std::system("systemctl is-active --quiet cratebridge-daemon.service >/dev/null 2>&1");
    int exit_rc = (raw_rc >= 0 && WIFEXITED(raw_rc)) ? WEXITSTATUS(raw_rc) : raw_rc;
    daemon_active = (exit_rc == 0);
  }
  for (const char* dropin : {
           "/run/systemd/system/acvs.service.d/cratebridge.conf",
           "/run/systemd/system/inmusic-mpc.service.d/cratebridge.conf"}) {
    if (fs::exists(dropin, ec)) {
      dropin_present = true;
      break;
    }
  }
#endif
  // Inside standalone CrateBridge (acvs stopped), staged units + active daemon mean ON.
  boot_auto_mount_ = daemon_unit_present && daemon_active && dropin_present;

  bool save_found = false;
  bool save_enabled = true;
#ifndef _WIN32
  std::error_code ec2;
  for (const char* dropin : {
           "/run/systemd/system/acvs.service.d/cratebridge.conf",
           "/run/systemd/system/inmusic-mpc.service.d/cratebridge.conf"}) {
    if (fs::exists(dropin, ec2)) {
      save_found = true;
      save_enabled = file_contains_text(dropin, "CRATEBRIDGE_ALLOW_SAVE=1");
      break;
    }
  }
#endif
  if (save_found) {
    boot_allow_save_ = save_enabled;
  }
#if CRATEBRIDGE_HAVE_LVGL
  if (boot_auto_sw_) {
    if (boot_auto_mount_) lv_obj_add_state(static_cast<lv_obj_t*>(boot_auto_sw_), LV_STATE_CHECKED);
    else lv_obj_remove_state(static_cast<lv_obj_t*>(boot_auto_sw_), LV_STATE_CHECKED);
  }
  if (boot_save_sw_) {
    if (boot_allow_save_) lv_obj_add_state(static_cast<lv_obj_t*>(boot_save_sw_), LV_STATE_CHECKED);
    else lv_obj_remove_state(static_cast<lv_obj_t*>(boot_save_sw_), LV_STATE_CHECKED);
  }
#endif
}

void AppUi::apply_boot_persistence(bool enable_boot, bool allow_save) {
  std::string ldir = boot_launcher_dir();
  std::string cmd;
  if (enable_boot) {
    cmd = "sh " + shell_quote_single(ldir + "/startup-addin/install-addin.sh") +
          " --install" + (allow_save ? "" : " --read-only") + " >/dev/null 2>&1";
  } else {
    cmd = "sh " + shell_quote_single(ldir + "/startup-addin/uninstall-addin.sh") +
          " >/dev/null 2>&1";
  }
  set_mount_inline_msg(enable_boot ? "Enabling Cratebridge Places..." : "Disabling Cratebridge Places...", false);
  enqueue_worker_task([this, cmd, enable_boot, allow_save]() {
    int raw_rc = std::system(cmd.c_str());
    int exit_rc = raw_rc;
#ifndef _WIN32
    if (raw_rc >= 0 && WIFEXITED(raw_rc)) exit_rc = WEXITSTATUS(raw_rc);
#endif
    post_ui_update([this, exit_rc, enable_boot, allow_save]() {
      if (exit_rc == 0) {
        boot_allow_save_ = allow_save;
        probe_boot_persistence_state();
        set_mount_inline_msg(
            enable_boot
                ? (allow_save ? "Cratebridge Places ON (Save ON)."
                              : "Cratebridge Places ON (Read-Only).")
                : "Cratebridge Places OFF.",
            false);
      } else {
        set_mount_inline_msg(
            "Cratebridge Places failed (rc=" + std::to_string(exit_rc) + ").", true);
        probe_boot_persistence_state();
      }
    });
  });
}

void AppUi::enqueue_web_refresh_ui() {
  post_ui_update([this]() {
    rebuild_sidebar_mounts();
    rebuild_mount_list();
    update_top_bar();
    refresh_web_page();
    refresh_diagnostics();
  });
}

void AppUi::enqueue_web_connect_profile(const std::string& profile_id) {
  post_ui_update([this, profile_id]() {
    connect_profile_by_id(profile_id);
  });
}

void AppUi::enqueue_web_disconnect_profile() {
  post_ui_update([this]() {
    disconnect_active_mount();
  });
}

void AppUi::enqueue_web_disconnect_profile_id(const std::string& profile_id) {
  post_ui_update([this, profile_id]() {
    disconnect_profile_by_id(profile_id);
  });
}

void AppUi::enqueue_web_tags_changed() {
  post_ui_update([this]() {
    if (viewing_tags_) {
      rebuild_tags_entries();
    } else {
      update_virtual_rows();
    }
    if (modal_tag_picker_ && !lv_obj_is_hidden(static_cast<lv_obj_t*>(modal_tag_picker_))) {
      rebuild_tag_picker_modal_contents();
    }
    // Push any imported updates to connected SMB shares & writable local drives.
    for (const auto& kv : mounted_sources_) {
      if (!kv.second || kv.second->auth_state() != AuthState::Ready) continue;
      auto pit = std::find_if(state_.settings.profiles.begin(), state_.settings.profiles.end(),
                              [&](const SourceProfile& sp) { return sp.id == kv.first; });
      if (pit != state_.settings.profiles.end()) {
        std::string skey;
        if (state_.tags_mutex) {
          std::lock_guard<std::mutex> lock(*state_.tags_mutex);
          skey = state_.tags.resolve_or_register_source(
              TagStore::make_smb_source_key(pit->host, pit->share), false,
              pit->host, pit->share, format_profile_sidebar(*pit), "");
        }
        schedule_smb_sidecar_sync(pit->id, kv.second, skey);
      }
    }
    for (const auto& d : LocalSource::discover_drives()) {
      if (!d.present || !d.allow_tag_sidecar) continue;
      std::string skey;
      if (state_.tags_mutex) {
        std::lock_guard<std::mutex> lock(*state_.tags_mutex);
        skey = state_.tags.resolve_or_register_source(
            TagStore::make_local_source_key(!d.volume_id.empty() ? d.volume_id : d.mount_path),
            true, "", "", d.label, d.mount_path);
      }
      schedule_local_sidecar_sync(d.mount_path, skey, false);
    }
  });
}

void AppUi::record_conn_history(const std::string& line) {
  state_.health.record_connection_event("[" + timestamp_hms() + "] " + line);
  refresh_diagnostics();
}

bool AppUi::initialize(std::uint32_t width, std::uint32_t height) {
  if (initialized_) return true;
  exit_requested_ = false;
  hide_requested_ = false;
  exit_after_copies_ = false;
  browse_spots_ = state_.settings.browse_spots;
  web_bind_lan_ = state_.settings.web_allow_lan;
  preview_volume_ = std::clamp(state_.settings.preview_volume, 0.0f, 1.0f);
  preview_vol_save_pending_ = false;
  if (svc_.player) {
    svc_.player->set_volume(preview_volume_);
    svc_.player->set_loop(state_.settings.preview_loop);
  }
  last_ui_warp_on_ = -1;
  last_ui_low_conf_ = -1;
  last_ui_bpm_ = -999;
  last_ui_pitch_ = -999;
  last_ui_vol_pct_ = -999;
  last_ui_playing_ = -1;
  last_ui_loop_ = -1;
  last_ui_key_warp_ = -1;
  last_ui_detected_key_ = "__UNINIT__";
  qlink_pitch_accum_ = 0;
  has_flushed_qlink_ui_ = false;
  last_qlink_ui_flush_ms_ = 0;
  qlink_ui_flush_count_ = 0;
  last_ql_seek_pct_ = -999;
  last_ql_bpm_ = -999;
  last_ql_pitch_ = -999;
  last_ql_vol_pct_ = -999;
  last_ql_warp_on_ = -1;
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
  probe_boot_persistence_state();
  rebuild_sidebar_drives();
  rebuild_sidebar_mounts();
  update_favorites_sidebar_visibility();
  update_top_bar();
  update_sidebar_highlight();
  update_transport_labels();
  rebuild_breadcrumb_bar();
  rebuild_mount_list();
  refresh_web_page();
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
  const int kTopH2 = 68;
  const int kBotH = 104;
  const int kSideW2 = 214;
  const int kMidH = H - kTopH2 - kBotH;

  lv_obj_t* scr = lv_screen_active();
  lv_obj_set_style_bg_color(scr, lv_color_hex(kColBg), 0);
  lv_obj_set_style_text_color(scr, lv_color_hex(kColText), 0);
  lv_obj_set_scrollable(scr, false);

  // ---------------- TOP BAR (68 px) ----------------
  lv_obj_t* top = lv_obj_create(scr);
  lv_obj_set_size(top, W, kTopH2);
  lv_obj_align(top, LV_ALIGN_TOP_LEFT, 0, 0);
  lv_obj_set_style_bg_color(top, lv_color_hex(kColBarHi), 0);
  lv_obj_set_style_bg_grad_color(top, lv_color_hex(kColBar), 0);
  lv_obj_set_style_bg_grad_dir(top, LV_GRAD_DIR_VER, 0);
  lv_obj_set_style_border_width(top, 1, 0);
  lv_obj_set_style_border_side(top, LV_BORDER_SIDE_BOTTOM, 0);
  lv_obj_set_style_border_color(top, lv_color_hex(kColBorder), 0);
  lv_obj_set_style_radius(top, 0, 0);
  lv_obj_set_style_pad_all(top, 0, 0);
  lv_obj_set_scrollable(top, false);

  lv_obj_t* title = make_lbl(top, "CRATEBRIDGE", kColAccent);
  lv_obj_set_style_text_font(title, &wingman_display_44, 0);
  lv_obj_align(title, LV_ALIGN_LEFT_MID, 16, 0);

  // Right controls (12px gaps, zero overlap):
  //   Cratebridge Places: x=798..1028 (lbl + switch)
  //   Shot:               x=1040..1124 (w=84, right offset=-156)
  //   Exit:               x=1136..1268 (w=132, right offset=-12)
  lv_obj_t* places_lbl = make_lbl(top, "Cratebridge Places", kColText);
  lv_obj_set_style_text_font(places_lbl, &lv_font_montserrat_16, 0);
  lv_obj_align(places_lbl, LV_ALIGN_RIGHT_MID, -318, 0);

  lv_obj_t* ba_sw = lv_switch_create(top);
  style_switch_crimson(ba_sw);
  lv_obj_align(ba_sw, LV_ALIGN_RIGHT_MID, -252, 0);
  lv_obj_add_event_cb(ba_sw, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    bool on = lv_obj_has_state(static_cast<lv_obj_t*>(self->boot_auto_sw_), LV_STATE_CHECKED);
    self->apply_boot_persistence(on, self->boot_allow_save_);
  }, LV_EVENT_VALUE_CHANGED, this);
  boot_auto_sw_ = ba_sw;

  lv_obj_t* shot_btn = make_btn(
      top, "", 84, 44, kColBtn,
      [](lv_event_t* e) {
        auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
        if (self) self->trigger_screenshot();
      },
      this);
  lv_obj_align(shot_btn, LV_ALIGN_RIGHT_MID, -156, 0);
  if (lv_obj_t* shot_lbl = lv_obj_get_child(shot_btn, 0)) {
    lv_obj_set_size(shot_lbl, 28, 22);
    lv_obj_center(shot_lbl);
    lv_obj_add_event_cb(shot_lbl, [](lv_event_t* e) {
      lv_obj_t* o = static_cast<lv_obj_t*>(lv_event_get_target(e));
      lv_layer_t* layer = lv_event_get_layer(e);
      if (!o || !layer) return;
      lv_area_t a;
      lv_obj_get_coords(o, &a);
      draw_vector_camera(layer, a, kColText);
    }, LV_EVENT_DRAW_MAIN, nullptr);
  }

  lv_obj_t* exit_btn = make_btn(
      top, "Exit", 132, 44, kColDanger,
      [](lv_event_t* e) {
        auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
        if (self) self->request_exit();
      },
      this);
  lv_obj_align(exit_btn, LV_ALIGN_RIGHT_MID, -12, 0);

  // ---------------- LEFT SIDEBAR (214 px, dynamic per-mount buttons) ----------------
  lv_obj_t* side = lv_obj_create(scr);
  lv_obj_set_size(side, kSideW2, kMidH);
  lv_obj_align(side, LV_ALIGN_TOP_LEFT, 0, kTopH2);
  lv_obj_set_style_bg_color(side, lv_color_hex(kColSideHi), 0);
  lv_obj_set_style_bg_grad_color(side, lv_color_hex(kColPanel), 0);
  lv_obj_set_style_bg_grad_dir(side, LV_GRAD_DIR_VER, 0);
  lv_obj_set_style_border_width(side, 1, 0);
  lv_obj_set_style_border_side(side, LV_BORDER_SIDE_RIGHT, 0);
  lv_obj_set_style_border_color(side, lv_color_hex(kColBorder), 0);
  lv_obj_set_style_radius(side, 0, 0);
  lv_obj_set_style_pad_all(side, 12, 0);
  lv_obj_set_flex_flow(side, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(side, 8, 0);
  lv_obj_set_scrollable(side, true);
  lv_obj_set_scrollbar_mode(side, LV_SCROLLBAR_MODE_AUTO);

  auto add_side = [&](const char* label, lv_event_cb_t cb) -> void* {
    lv_obj_t* b = make_btn(side, label, kSideW2 - 24, 52, kColBtn, cb, this);
    lv_obj_t* lbl = lv_obj_get_child(b, 0);
    if (lbl) {
      lv_obj_set_style_text_font(lbl, &lv_font_montserrat_18, 0);
      lv_obj_set_width(lbl, kSideW2 - 48);
      lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_LEFT, 0);
      lv_label_set_long_mode(lbl, LV_LABEL_LONG_MODE_DOTS);
      lv_obj_align(lbl, LV_ALIGN_LEFT_MID, 4, 0);
    }
    return b;
  };
  // Favorites button (hidden until user stars at least one file or folder).
  lv_obj_t* fav_btn = make_side_icon_btn(
      side, "", "Favorites", kSideW2 - 24, 52, kColAccent,
      [](lv_event_t* e) {
        static_cast<AppUi*>(lv_event_get_user_data(e))->select_favorites_view();
      },
      this);
  lv_obj_t* fav_icon = lv_obj_get_child(fav_btn, 0);
  if (fav_icon) {
    lv_obj_set_size(fav_icon, 20, 20);
    lv_obj_align(fav_icon, LV_ALIGN_LEFT_MID, -2, 0);
    lv_obj_add_event_cb(fav_icon, [](lv_event_t* e) {
      lv_obj_t* o = static_cast<lv_obj_t*>(lv_event_get_target(e));
      lv_layer_t* layer = lv_event_get_layer(e);
      if (!o || !layer) return;
      lv_area_t a;
      lv_obj_get_coords(o, &a);
      draw_vector_star(layer, a, true, kColAccent);
    }, LV_EVENT_DRAW_MAIN, nullptr);
  }
  side_btn_favorites_ = fav_btn;

  // Tags button (always visible directly below Favorites).
  lv_obj_t* tags_btn = make_side_icon_btn(
      side, "#", "Tags", kSideW2 - 24, 52, kColMuted,
      [](lv_event_t* e) {
        static_cast<AppUi*>(lv_event_get_user_data(e))->select_tags_view();
      },
      this);
  side_btn_tags_ = tags_btn;

  // Dynamic container for discovered local drives (replaces single "Local Storage").
  lv_obj_t* dbox = lv_obj_create(side);
  lv_obj_set_size(dbox, kSideW2 - 24, LV_SIZE_CONTENT);
  lv_obj_set_style_bg_opa(dbox, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(dbox, 0, 0);
  lv_obj_set_style_pad_all(dbox, 0, 0);
  lv_obj_set_style_pad_row(dbox, 8, 0);
  lv_obj_set_flex_flow(dbox, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_scrollable(dbox, false);
  side_drives_box_ = dbox;

  // Dynamic container for per-mount IP-free sidebar buttons.
  lv_obj_t* mbox = lv_obj_create(side);
  lv_obj_set_size(mbox, kSideW2 - 24, LV_SIZE_CONTENT);
  lv_obj_set_style_bg_opa(mbox, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(mbox, 0, 0);
  lv_obj_set_style_pad_all(mbox, 0, 0);
  lv_obj_set_style_pad_row(mbox, 8, 0);
  lv_obj_set_flex_flow(mbox, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_scrollable(mbox, false);
  side_mounts_box_ = mbox;

  side_btn_mounts_ = add_side("Mounts / Vault", [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    self->probe_boot_persistence_state();
    self->set_screen(UiScreen::MountsVault);
  });
  side_btn_web_ = add_side("Web Companion", [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    self->refresh_web_page();
    self->set_screen(UiScreen::WebCompanion);
  });
  side_btn_diag_ = add_side("Diagnostics", [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    self->refresh_diagnostics();
    self->set_screen(UiScreen::Diagnostics);
  });

  // ---------------- CENTER CONTAINERS ----------------
  const int kMainW2 = W - kSideW2;
  const int kMidH2 = H - kTopH2 - kBotH;
  auto make_center = [&]() {
    lv_obj_t* p = lv_obj_create(scr);
    lv_obj_set_size(p, kMainW2, kMidH2);
    lv_obj_align(p, LV_ALIGN_TOP_LEFT, kSideW2, kTopH2);
    lv_obj_set_style_bg_color(p, lv_color_hex(kColBg), 0);
    lv_obj_set_style_text_color(p, lv_color_hex(kColText), 0);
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
  lv_obj_set_size(brow_bar, kMainW2 - 24, 48);
  lv_obj_align(brow_bar, LV_ALIGN_TOP_LEFT, 0, 0);
  lv_obj_set_style_bg_opa(brow_bar, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(brow_bar, 0, 0);
  lv_obj_set_style_pad_all(brow_bar, 0, 0);
  lv_obj_set_flex_flow(brow_bar, LV_FLEX_FLOW_ROW);
  lv_obj_set_style_pad_column(brow_bar, 8, 0);
  lv_obj_set_scrollable(brow_bar, false);

  lv_obj_t* back_b = make_btn(brow_bar, LV_SYMBOL_LEFT " Back", 104, 46, kColBtn, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->navigate_up();
  }, this);
  back_btn_ = back_b;
  make_btn(brow_bar, LV_SYMBOL_REFRESH " Refresh", 118, 46, kColBtn, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->refresh_listing();
  }, this);
  make_btn(brow_bar, "Copy to ...", 132, 46, kColAccent, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->open_copy_destination_picker();
  }, this);
  lv_obj_t* view_btn = make_btn(brow_bar, LV_SYMBOL_LIST " Grid", 96, 46, kColBtn, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    self->grid_view_ = !self->grid_view_;
    if (self->browse_view_btn_label_) {
      lv_label_set_text(static_cast<lv_obj_t*>(self->browse_view_btn_label_),
                        self->grid_view_ ? (LV_SYMBOL_LIST " List") : (LV_SYMBOL_LIST " Grid"));
    }
    self->rebuild_file_list();
  }, this);
  browse_view_btn_label_ = lv_obj_get_child(view_btn, 0);

  lv_obj_t* tnew_b = make_btn(brow_bar, "+ New", 84, 46, kColAccent, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->show_tag_name_modal(false);
  }, this);
  lv_obj_set_hidden(tnew_b, true);
  tags_new_btn_ = tnew_b;

  lv_obj_t* s_ta = lv_textarea_create(brow_bar);
  style_textarea(s_ta);
  lv_obj_set_size(s_ta, 340, 42);
  lv_textarea_set_placeholder_text(s_ta, "Search or #tag");
  lv_obj_add_event_cb(s_ta, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    if (!self) return;
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_FOCUSED) {
      self->show_keyboard_for(lv_event_get_target(e), false);
    } else if (code == LV_EVENT_VALUE_CHANGED) {
      self->set_search_query(ta_text(lv_event_get_target(e)));
    }
  }, LV_EVENT_ALL, this);
  search_ta_ = s_ta;

  lv_obj_t* s_clr = make_btn(brow_bar, LV_SYMBOL_CLOSE, 44, 42, kColBtn, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    if (!self) return;
    if (self->search_ta_) {
      lv_textarea_set_text(static_cast<lv_obj_t*>(self->search_ta_), "");
    }
    self->set_search_query("");
  }, this);
  search_clear_btn_ = s_clr;

  // Clickable breadcrumb bar
  lv_obj_t* bc_bar = lv_obj_create(pb);
  lv_obj_set_size(bc_bar, kMainW2 - 24, 40);
  lv_obj_align(bc_bar, LV_ALIGN_TOP_LEFT, 0, 56);
  lv_obj_set_style_bg_color(bc_bar, lv_color_hex(kColPanel), 0);
  lv_obj_set_style_border_width(bc_bar, 1, 0);
  lv_obj_set_style_border_color(bc_bar, lv_color_hex(kColBorder), 0);
  lv_obj_set_style_radius(bc_bar, 5, 0);
  lv_obj_set_style_pad_hor(bc_bar, 6, 0);
  lv_obj_set_style_pad_ver(bc_bar, 3, 0);
  lv_obj_set_flex_flow(bc_bar, LV_FLEX_FLOW_ROW);
  lv_obj_set_style_pad_column(bc_bar, 6, 0);
  lv_obj_set_scrollable(bc_bar, true);
  lv_obj_set_scroll_dir(bc_bar, LV_DIR_HOR);
  browse_breadcrumb_bar_ = bc_bar;

  // Full-width virtualized file browser expanded cleanly down to bottom bar.
  lv_obj_t* fl = lv_obj_create(pb);
  lv_obj_set_size(fl, kMainW2 - 24, kMidH2 - 116);
  lv_obj_align(fl, LV_ALIGN_TOP_LEFT, 0, 104);
  lv_obj_set_style_bg_color(fl, lv_color_hex(kColPanel), 0);
  lv_obj_set_style_border_width(fl, 1, 0);
  lv_obj_set_style_border_color(fl, lv_color_hex(kColBorder), 0);
  lv_obj_set_style_radius(fl, 6, 0);
  lv_obj_set_style_pad_all(fl, 8, 0);
  lv_obj_set_scroll_dir(fl, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(fl, LV_SCROLLBAR_MODE_AUTO);
  lv_obj_add_event_cb(fl, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    if (self && !self->grid_view_) self->update_virtual_rows();
  }, LV_EVENT_SCROLL, this);
  file_list_ = fl;
  init_virtual_row_pool();

  // 2) MOUNTS / VAULT PANEL (compact form for expanded saved-mount list)
  lv_obj_t* pm = make_center();
  panel_mounts_ = pm;
  lv_obj_set_hidden(pm, true);
  lv_obj_set_scrollable(pm, true);
  lv_obj_set_scrollbar_mode(pm, LV_SCROLLBAR_MODE_AUTO);

  lv_obj_t* mhdr = make_lbl(pm, "MOUNTS & VAULT", kColText);
  lv_obj_set_style_text_font(mhdr, &lv_font_montserrat_20, 0);
  lv_obj_align(mhdr, LV_ALIGN_TOP_LEFT, 0, 0);

  lv_obj_t* mform = lv_obj_create(pm);
  lv_obj_set_size(mform, 560, 326);
  lv_obj_align(mform, LV_ALIGN_TOP_LEFT, 0, 30);
  lv_obj_set_style_bg_color(mform, lv_color_hex(kColCardHi), 0);
  lv_obj_set_style_bg_grad_color(mform, lv_color_hex(kColCard), 0);
  lv_obj_set_style_bg_grad_dir(mform, LV_GRAD_DIR_VER, 0);
  lv_obj_set_style_border_width(mform, 1, 0);
  lv_obj_set_style_border_color(mform, lv_color_hex(kColBorder), 0);
  lv_obj_set_style_radius(mform, 6, 0);
  lv_obj_set_style_text_color(mform, lv_color_hex(kColText), 0);
  lv_obj_set_style_pad_all(mform, 12, 0);
  lv_obj_set_scrollable(mform, false);

  lv_obj_t* ft = make_lbl(mform, "Add Mount Profile", kColAccent);
  lv_obj_set_style_text_font(ft, &lv_font_montserrat_18, 0);
  lv_obj_align(ft, LV_ALIGN_TOP_LEFT, 0, -2);
  mount_form_title_ = ft;

  auto make_field_lbl = [&](lv_obj_t* parent, const char* txt, int x, int y) {
    lv_obj_t* l = make_lbl(parent, txt, kColMuted);
    lv_obj_align(l, LV_ALIGN_TOP_LEFT, x, y);
    return l;
  };

  make_field_lbl(mform, "Protocol", 0, 22);
  lv_obj_t* dd = lv_dropdown_create(mform);
  lv_dropdown_set_options(dd, "SMB2/3");
  lv_obj_set_style_bg_color(dd, lv_color_hex(kColPanel), 0);
  lv_obj_set_style_text_color(dd, lv_color_hex(kColText), 0);
  lv_obj_set_style_border_color(dd, lv_color_hex(kColBorder), 0);
  lv_obj_set_style_radius(dd, 4, 0);
  lv_obj_set_size(dd, 180, 38);
  lv_obj_align(dd, LV_ALIGN_TOP_LEFT, 0, 40);
  mount_kind_dd_ = dd;

  lv_obj_t* guest_lbl = make_lbl(mform, "Guest", kColText);
  lv_obj_align(guest_lbl, LV_ALIGN_TOP_LEFT, 196, 48);

  lv_obj_t* gsw = lv_switch_create(mform);
  style_switch_crimson(gsw);
  lv_obj_remove_state(gsw, LV_STATE_CHECKED);
  lv_obj_align(gsw, LV_ALIGN_TOP_LEFT, 256, 44);
  lv_obj_add_event_cb(gsw, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    bool is_guest = lv_obj_has_state(static_cast<lv_obj_t*>(self->mount_guest_sw_), LV_STATE_CHECKED);
    self->set_guest_fields_disabled(is_guest);
  }, LV_EVENT_VALUE_CHANGED, this);
  mount_guest_sw_ = gsw;

  auto make_ta = [&](lv_obj_t* parent, const char* lbl, const char* ph,
                     int x, int y, int w, bool pass, bool ip_mode) {
    make_field_lbl(parent, lbl, x, y);
    lv_obj_t* ta = lv_textarea_create(parent);
    style_textarea(ta);
    lv_textarea_set_placeholder_text(ta, ph);
    if (pass) lv_textarea_set_password_mode(ta, true);
    lv_obj_set_size(ta, w, 38);
    lv_obj_align(ta, LV_ALIGN_TOP_LEFT, x, y + 18);
    lv_obj_set_user_data(ta, reinterpret_cast<void*>(static_cast<std::uintptr_t>(ip_mode ? 1 : 0)));
    lv_obj_add_event_cb(ta, [](lv_event_t* e) {
      if (lv_event_get_code(e) == LV_EVENT_FOCUSED) {
        auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
        auto* target = static_cast<lv_obj_t*>(lv_event_get_target(e));
        bool prefer_num = (reinterpret_cast<std::uintptr_t>(lv_obj_get_user_data(target)) == 1u);
        self->show_keyboard_for(target, prefer_num);
      }
    }, LV_EVENT_FOCUSED, this);
    return ta;
  };
  mount_host_ta_ = make_ta(mform, "Host / IP", "NAS IP / hostname", 0, 82, 534, false, true);
  mount_share_ta_ = make_ta(mform, "Share / Volume", "Samples", 0, 142, 272, false, false);
  mount_subpath_ta_ = make_ta(mform, "Folder / Subpath", "optional", 282, 142, 252, false, false);
  mount_user_ta_ = make_ta(mform, "Username", "username", 0, 202, 272, false, false);
  mount_pass_ta_ = make_ta(mform, "Password", "blank keeps saved", 282, 202, 204, true, false);
  lv_obj_t* mp_eye = make_btn(mform, LV_SYMBOL_EYE_CLOSE, 42, 38, kColPanel, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    self->mount_pass_visible_ = !self->mount_pass_visible_;
    if (self->mount_pass_ta_) {
      lv_textarea_set_password_mode(static_cast<lv_obj_t*>(self->mount_pass_ta_),
                                    !self->mount_pass_visible_);
    }
    if (self->mount_pass_eye_label_) {
      lv_label_set_text(static_cast<lv_obj_t*>(self->mount_pass_eye_label_),
                        self->mount_pass_visible_ ? LV_SYMBOL_EYE_OPEN : LV_SYMBOL_EYE_CLOSE);
    }
  }, this);
  lv_obj_align(mp_eye, LV_ALIGN_TOP_LEFT, 492, 220);
  mount_pass_eye_btn_ = mp_eye;
  mount_pass_eye_label_ = lv_obj_get_child(mp_eye, 0);

  lv_obj_t* add_conn_btn = make_btn(mform, "Add & Connect", 210, 44, kColAccent, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    self->hide_keyboard();
    self->clear_mount_inline_msg();

    SourceProfile p;
    p.kind = SourceKind::Smb;
    p.host = ta_text(self->mount_host_ta_);
    p.share = ta_text(self->mount_share_ta_);
    p.subpath = clean_subpath(ta_text(self->mount_subpath_ta_));
    if (p.host.empty() || p.share.empty()) {
      self->set_mount_inline_msg("Enter Host / IP and Share / Volume.", true);
      return;
    }
    p.guest = lv_obj_has_state(static_cast<lv_obj_t*>(self->mount_guest_sw_), LV_STATE_CHECKED);
    p.username = p.guest ? std::string{} : ta_text(self->mount_user_ta_);
    std::string typed_pass = p.guest ? std::string{} : ta_text(self->mount_pass_ta_);
    p.label = p.share + (p.subpath.empty() ? "" : ("/" + p.subpath));

    if (WebCompanionServer::is_duplicate_profile(self->state_.settings.profiles, p, self->editing_profile_id_)) {
      self->set_mount_inline_msg("Identical saved mount already exists.", true);
      return;
    }

    if (!self->editing_profile_id_.empty()) {
      if (self->state_.health.is_profile_connected(self->editing_profile_id_)) {
        self->set_mount_inline_msg("Disconnect mount before editing.", true);
        return;
      }
      auto it = std::find_if(self->state_.settings.profiles.begin(),
                             self->state_.settings.profiles.end(),
                             [&](const SourceProfile& sp) { return sp.id == self->editing_profile_id_; });
      if (it != self->state_.settings.profiles.end()) {
        p.id = it->id;
        p.secret_vault_key = it->secret_vault_key;
        if (!p.guest && !typed_pass.empty()) {
          self->remember_session_password(p.id, typed_pass);
          if (self->svc_.vault && self->svc_.vault->is_unlocked()) {
            p.secret_vault_key = "cred:" + p.id;
            self->svc_.vault->set_secret(p.secret_vault_key, typed_pass);
          }
        }
        *it = p;
      }
      self->persist_settings();
      self->editing_profile_id_.clear();
      self->update_mount_form_mode();
      self->rebuild_sidebar_mounts();
      self->rebuild_mount_list();
      self->set_mount_inline_msg("Profile updated.", false);
      self->connect_profile_by_id(p.id);
      return;
    }

    std::size_t n = self->state_.settings.profiles.size() + 1;
    do {
      p.id = to_string(p.kind) + "-" + std::to_string(n++);
    } while (std::any_of(self->state_.settings.profiles.begin(),
                         self->state_.settings.profiles.end(),
                         [&](const SourceProfile& sp) { return sp.id == p.id; }));

    if (!p.guest && !typed_pass.empty()) {
      self->remember_session_password(p.id, typed_pass);
      if (self->svc_.vault && self->svc_.vault->is_unlocked()) {
        p.secret_vault_key = "cred:" + p.id;
        self->svc_.vault->set_secret(p.secret_vault_key, typed_pass);
      }
    }
    self->state_.settings.profiles.push_back(p);
    self->persist_settings();
    self->rebuild_sidebar_mounts();
    self->rebuild_mount_list();
    self->connect_profile_by_id(p.id);
  }, this);
  lv_obj_align(add_conn_btn, LV_ALIGN_BOTTOM_LEFT, 0, 0);
  lv_obj_set_style_text_font(lv_obj_get_child(add_conn_btn, 0), &lv_font_montserrat_18, 0);
  mount_save_btn_label_ = lv_obj_get_child(add_conn_btn, 0);

  lv_obj_t* cancel_edit_btn = make_btn(mform, "Cancel Edit", 126, 44, kColPanel, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->cancel_profile_edit();
  }, this);
  lv_obj_align_to(cancel_edit_btn, add_conn_btn, LV_ALIGN_OUT_RIGHT_MID, 10, 0);
  lv_obj_set_hidden(cancel_edit_btn, true);
  mount_cancel_edit_btn_ = cancel_edit_btn;

  // Expanded saved mounts list (232 px height -> comfortable room under Add Mount Profile)
  lv_obj_t* mlist = lv_obj_create(pm);
  lv_obj_set_size(mlist, 560, 232);
  lv_obj_align(mlist, LV_ALIGN_TOP_LEFT, 0, 366);
  lv_obj_set_style_bg_color(mlist, lv_color_hex(kColPanel), 0);
  lv_obj_set_style_border_width(mlist, 1, 0);
  lv_obj_set_style_border_color(mlist, lv_color_hex(kColBorder), 0);
  lv_obj_set_style_radius(mlist, 6, 0);
  lv_obj_set_style_text_color(mlist, lv_color_hex(kColText), 0);
  lv_obj_set_style_pad_all(mlist, 8, 0);
  lv_obj_set_style_pad_row(mlist, 8, 0);
  lv_obj_set_flex_flow(mlist, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_scrollbar_mode(mlist, LV_SCROLLBAR_MODE_AUTO);
  mount_list_ = mlist;

  // Vault card on right half of Mounts / Vault panel (no clutter blurbs).
  const int kRightW = kMainW2 - 596;
  lv_obj_t* vcard = lv_obj_create(pm);
  lv_obj_set_size(vcard, kRightW, 326);
  lv_obj_align(vcard, LV_ALIGN_TOP_RIGHT, 0, 30);
  lv_obj_set_style_bg_color(vcard, lv_color_hex(kColCardHi), 0);
  lv_obj_set_style_bg_grad_color(vcard, lv_color_hex(kColCard), 0);
  lv_obj_set_style_bg_grad_dir(vcard, LV_GRAD_DIR_VER, 0);
  lv_obj_set_style_border_width(vcard, 1, 0);
  lv_obj_set_style_border_color(vcard, lv_color_hex(kColBorder), 0);
  lv_obj_set_style_radius(vcard, 6, 0);
  lv_obj_set_style_text_color(vcard, lv_color_hex(kColText), 0);
  lv_obj_set_style_pad_all(vcard, 14, 0);
  lv_obj_set_scrollable(vcard, false);

  lv_obj_t* vhdr = make_lbl(vcard, "Encrypted Credential Vault", kColText);
  lv_obj_set_style_text_font(vhdr, &lv_font_montserrat_18, 0);

  lv_obj_t* pin_ta = make_ta(vcard, "Vault PIN / passphrase", "PIN / passphrase", 0, 36, kRightW - 246, true, false);
  vault_pin_ta_ = pin_ta;

  lv_obj_t* vp_eye = make_btn(vcard, LV_SYMBOL_EYE_CLOSE, 40, 40, kColPanel, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    self->vault_pin_visible_ = !self->vault_pin_visible_;
    if (self->vault_pin_ta_) {
      lv_textarea_set_password_mode(static_cast<lv_obj_t*>(self->vault_pin_ta_),
                                    !self->vault_pin_visible_);
    }
    if (self->vault_pin_eye_label_) {
      lv_label_set_text(static_cast<lv_obj_t*>(self->vault_pin_eye_label_),
                        self->vault_pin_visible_ ? LV_SYMBOL_EYE_OPEN : LV_SYMBOL_EYE_CLOSE);
    }
  }, this);
  lv_obj_align_to(vp_eye, pin_ta, LV_ALIGN_OUT_RIGHT_MID, 6, 0);
  vault_pin_eye_label_ = lv_obj_get_child(vp_eye, 0);

  lv_obj_t* unl_btn = make_btn(vcard, "Unlock", 84, 40, kColAccent, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    self->hide_keyboard();
    if (!self->svc_.vault) return;
    Error err = self->svc_.vault->create_or_unlock(ta_text(self->vault_pin_ta_));
    if (self->vault_status_label_) {
      lv_label_set_text(static_cast<lv_obj_t*>(self->vault_status_label_),
                        err.ok() ? "Vault: UNLOCKED" : ("Vault error: " + err.message).c_str());
      lv_obj_set_style_text_color(static_cast<lv_obj_t*>(self->vault_status_label_),
                                  lv_color_hex(err.ok() ? kColAccent : kColWarn), 0);
    }
    self->update_top_bar();
  }, this);
  lv_obj_align_to(unl_btn, vp_eye, LV_ALIGN_OUT_RIGHT_MID, 8, 0);

  lv_obj_t* lck_btn = make_btn(vcard, "Lock", 70, 40, kColPanel, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    if (self->svc_.vault) self->svc_.vault->lock();
    self->reset_password_visibility(false, true);
    if (self->vault_status_label_) {
      lv_label_set_text(static_cast<lv_obj_t*>(self->vault_status_label_), "Vault: LOCKED");
      lv_obj_set_style_text_color(static_cast<lv_obj_t*>(self->vault_status_label_),
                                  lv_color_hex(kColMuted), 0);
    }
    self->update_top_bar();
  }, this);
  lv_obj_align_to(lck_btn, unl_btn, LV_ALIGN_OUT_RIGHT_MID, 6, 0);

  lv_obj_t* da_lbl = make_lbl(vcard, "Don't ask again", kColText);
  lv_obj_align(da_lbl, LV_ALIGN_TOP_LEFT, 0, 118);

  const bool da_enabled =
      state_.settings.vault_dont_ask_again &&
      (svc_.vault && svc_.vault->is_dont_ask_again_enabled());
  lv_obj_t* da_sw = lv_switch_create(vcard);
  style_switch_crimson(da_sw);
  if (da_enabled) lv_obj_add_state(da_sw, LV_STATE_CHECKED);
  else lv_obj_remove_state(da_sw, LV_STATE_CHECKED);
  lv_obj_align(da_sw, LV_ALIGN_TOP_LEFT, 150, 114);
  lv_obj_add_event_cb(da_sw, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    if (!self->svc_.vault) return;
    bool on = lv_obj_has_state(static_cast<lv_obj_t*>(self->vault_auto_sw_), LV_STATE_CHECKED);
    Error err = self->svc_.vault->set_dont_ask_again(on, ta_text(self->vault_pin_ta_));
    if (!err.ok()) {
      if (on) lv_obj_remove_state(static_cast<lv_obj_t*>(self->vault_auto_sw_), LV_STATE_CHECKED);
      else lv_obj_add_state(static_cast<lv_obj_t*>(self->vault_auto_sw_), LV_STATE_CHECKED);
      self->show_error_status("Auto-unlock error: " + err.message);
      self->set_mount_inline_msg("Auto-unlock failed: " + err.message, true);
      self->update_top_bar();
      return;
    }
    self->state_.settings.vault_dont_ask_again = on;
    self->persist_settings();
    self->set_mount_inline_msg(on ? "Auto-unlock enabled." : "Auto-unlock disabled.", false);
    self->update_top_bar();
  }, LV_EVENT_VALUE_CHANGED, this);
  vault_auto_sw_ = da_sw;

  const bool v_unlocked = svc_.vault && svc_.vault->is_unlocked();
  lv_obj_t* vs_lbl = make_lbl(vcard, v_unlocked ? "Vault: UNLOCKED" : "Vault: LOCKED",
                              v_unlocked ? kColText : kColMuted);
  lv_obj_set_style_text_font(vs_lbl, &lv_font_montserrat_18, 0);
  lv_obj_align(vs_lbl, LV_ALIGN_TOP_LEFT, 0, 174);
  vault_status_label_ = vs_lbl;

  lv_obj_t* ms_lbl = make_lbl(vcard, "", kColWarn);
  lv_obj_set_width(ms_lbl, kRightW - 28);
  lv_label_set_long_mode(ms_lbl, LV_LABEL_LONG_MODE_WRAP);
  lv_obj_align(ms_lbl, LV_ALIGN_TOP_LEFT, 0, 214);
  mount_status_label_ = ms_lbl;

  // Allow Save card below Vault (Cratebridge Places switch lives in top-right header)
  lv_obj_t* bcard = lv_obj_create(pm);
  lv_obj_set_size(bcard, kRightW, 82);
  lv_obj_align(bcard, LV_ALIGN_TOP_RIGHT, 0, 366);
  lv_obj_set_style_bg_color(bcard, lv_color_hex(kColCardHi), 0);
  lv_obj_set_style_bg_grad_color(bcard, lv_color_hex(kColCard), 0);
  lv_obj_set_style_bg_grad_dir(bcard, LV_GRAD_DIR_VER, 0);
  lv_obj_set_style_border_width(bcard, 1, 0);
  lv_obj_set_style_border_color(bcard, lv_color_hex(kColBorder), 0);
  lv_obj_set_style_radius(bcard, 6, 0);
  lv_obj_set_style_pad_all(bcard, 14, 0);
  lv_obj_set_scrollable(bcard, false);

  lv_obj_t* bs_lbl = make_lbl(bcard, "Allow Save", kColText);
  lv_obj_set_style_text_font(bs_lbl, &lv_font_montserrat_18, 0);
  lv_obj_align(bs_lbl, LV_ALIGN_LEFT_MID, 0, 0);

  lv_obj_t* bs_sw = lv_switch_create(bcard);
  style_switch_crimson(bs_sw);
  lv_obj_add_state(bs_sw, LV_STATE_CHECKED);
  lv_obj_align(bs_sw, LV_ALIGN_RIGHT_MID, 0, 0);
  lv_obj_add_event_cb(bs_sw, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    bool save_on = lv_obj_has_state(static_cast<lv_obj_t*>(self->boot_save_sw_), LV_STATE_CHECKED);
    self->boot_allow_save_ = save_on;
    if (self->boot_auto_mount_) {
      self->apply_boot_persistence(true, save_on);
    } else {
      self->set_mount_inline_msg(save_on ? "Allow Save ON." : "Allow Save Read-Only.", false);
    }
  }, LV_EVENT_VALUE_CHANGED, this);
  boot_save_sw_ = bs_sw;

  // 3) DEDICATED WEB COMPANION PANEL (clean, zero clutter blurbs)
  lv_obj_t* pw = make_center();
  panel_web_ = pw;
  lv_obj_set_hidden(pw, true);
  lv_obj_set_scrollable(pw, false);

  lv_obj_t* whdr = make_lbl(pw, "WEB COMPANION", kColText);
  lv_obj_set_style_text_font(whdr, &lv_font_montserrat_20, 0);
  lv_obj_align(whdr, LV_ALIGN_TOP_LEFT, 0, 0);

  lv_obj_t* wcard = lv_obj_create(pw);
  lv_obj_set_size(wcard, kMainW2 - 24, 210);
  lv_obj_align(wcard, LV_ALIGN_TOP_LEFT, 0, 44);
  lv_obj_set_style_bg_color(wcard, lv_color_hex(kColCardHi), 0);
  lv_obj_set_style_bg_grad_color(wcard, lv_color_hex(kColCard), 0);
  lv_obj_set_style_bg_grad_dir(wcard, LV_GRAD_DIR_VER, 0);
  lv_obj_set_style_border_width(wcard, 1, 0);
  lv_obj_set_style_border_color(wcard, lv_color_hex(kColBorder), 0);
  lv_obj_set_style_radius(wcard, 6, 0);
  lv_obj_set_style_pad_all(wcard, 16, 0);
  lv_obj_set_scrollable(wcard, false);

  lv_obj_t* ws_lbl = make_lbl(wcard, "Status: stopped", kColMuted);
  lv_obj_set_style_text_font(ws_lbl, &lv_font_montserrat_16, 0);
  lv_obj_align(ws_lbl, LV_ALIGN_TOP_LEFT, 0, 0);
  web_status_label_ = ws_lbl;

  lv_obj_t* wu_lbl = make_lbl(wcard, "LAN access off", kColMuted);
  lv_obj_set_style_text_font(wu_lbl, &lv_font_montserrat_20, 0);
  lv_obj_align(wu_lbl, LV_ALIGN_TOP_LEFT, 0, 40);
  web_url_label_ = wu_lbl;

  lv_obj_t* lan_lbl = make_lbl(wcard, "Allow LAN", kColText);
  lv_obj_set_style_text_font(lan_lbl, &lv_font_montserrat_16, 0);
  lv_obj_align(lan_lbl, LV_ALIGN_TOP_LEFT, 0, 108);
  web_lan_label_ = lan_lbl;

  lv_obj_t* lan_sw = lv_switch_create(wcard);
  style_switch_crimson(lan_sw);
  if (web_bind_lan_) {
    lv_obj_add_state(lan_sw, LV_STATE_CHECKED);
  } else {
    lv_obj_remove_state(lan_sw, LV_STATE_CHECKED);
  }
  lv_obj_align(lan_sw, LV_ALIGN_TOP_LEFT, 480, 104);
  lv_obj_add_event_cb(lan_sw, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    if (!self->svc_.web) return;
    self->web_bind_lan_ =
        lv_obj_has_state(static_cast<lv_obj_t*>(self->web_lan_sw_), LV_STATE_CHECKED);
    self->state_.settings.web_allow_lan = self->web_bind_lan_;
    self->persist_settings();
    std::string host = self->web_bind_lan_ ? "0.0.0.0" : "127.0.0.1";
    self->svc_.web->stop();
    self->svc_.web->start(host, self->state_.settings.web_companion_port);
    self->update_top_bar();
    self->refresh_web_page();
    self->refresh_diagnostics();
  }, LV_EVENT_VALUE_CHANGED, this);
  web_lan_sw_ = lan_sw;

  // 4) DIAGNOSTICS PANEL (clean, no ssh/threat-model blurbs)
  lv_obj_t* pd = make_center();
  panel_diag_ = pd;
  lv_obj_set_hidden(pd, true);
  lv_obj_set_scrollable(pd, true);
  lv_obj_set_scrollbar_mode(pd, LV_SCROLLBAR_MODE_AUTO);

  lv_obj_t* dhdr = make_lbl(pd, "DIAGNOSTICS", kColText);
  lv_obj_set_style_text_font(dhdr, &lv_font_montserrat_20, 0);

  lv_obj_t* ref_btn = make_btn(pd, LV_SYMBOL_REFRESH " Refresh", 126, 44, kColBtn, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->refresh_diagnostics();
  }, this);
  lv_obj_align_to(ref_btn, pd, LV_ALIGN_TOP_RIGHT, -12, 0);

  lv_obj_t* probe_btn = make_btn(pd, "Probe MIDI", 126, 44, kColAccent, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    if (!self->svc_.rawmidi) return;
    Error err = self->svc_.rawmidi->send_identity_inquiry();
    if (!err.ok()) {
      self->show_error_status("Probe failed: " + err.message);
    }
    self->refresh_diagnostics();
  }, this);
  lv_obj_align_to(probe_btn, ref_btn, LV_ALIGN_OUT_LEFT_MID, -8, 0);

  lv_obj_t* dtxt = make_lbl(pd, "", kColText);
  lv_obj_set_width(dtxt, kMainW2 - 48);
  lv_label_set_long_mode(dtxt, LV_LABEL_LONG_MODE_WRAP);
  lv_obj_align(dtxt, LV_ALIGN_TOP_LEFT, 0, 52);
  diag_text_label_ = dtxt;

  lv_obj_t* dmidi_hdr = make_lbl(pd, "Live RawMIDI Monitor:", kColAccent);
  lv_obj_set_style_text_font(dmidi_hdr, &lv_font_montserrat_18, 0);
  lv_obj_align(dmidi_hdr, LV_ALIGN_TOP_LEFT, 0, 260);

  lv_obj_t* dmidi = make_lbl(pd, "(none captured yet)", kColText);
  lv_obj_set_width(dmidi, kMainW2 - 48);
  lv_label_set_long_mode(dmidi, LV_LABEL_LONG_MODE_WRAP);
  lv_obj_align(dmidi, LV_ALIGN_TOP_LEFT, 0, 288);
  diag_midi_label_ = dmidi;

  lv_obj_t* dch_hdr = make_lbl(pd, "Mount Connection History:", kColAccent);
  lv_obj_set_style_text_font(dch_hdr, &lv_font_montserrat_18, 0);
  lv_obj_align(dch_hdr, LV_ALIGN_TOP_LEFT, 0, 426);

  lv_obj_t* dch = make_lbl(pd, "(no connection attempts yet)", kColText);
  lv_obj_set_width(dch, kMainW2 - 48);
  lv_label_set_long_mode(dch, LV_LABEL_LONG_MODE_WRAP);
  lv_obj_align(dch, LV_ALIGN_TOP_LEFT, 0, 454);
  diag_conn_history_label_ = dch;

  // ---------------- BOTTOM TRANSPORT / PREVIEW BAR (104 px) ----------------
  lv_obj_t* bot = lv_obj_create(scr);
  lv_obj_set_size(bot, W, kBotH);
  lv_obj_align(bot, LV_ALIGN_BOTTOM_LEFT, 0, 0);
  lv_obj_set_style_bg_color(bot, lv_color_hex(kColBarHi), 0);
  lv_obj_set_style_bg_grad_color(bot, lv_color_hex(kColBar), 0);
  lv_obj_set_style_bg_grad_dir(bot, LV_GRAD_DIR_VER, 0);
  lv_obj_set_style_border_width(bot, 1, 0);
  lv_obj_set_style_border_side(bot, LV_BORDER_SIDE_TOP, 0);
  lv_obj_set_style_border_color(bot, lv_color_hex(kColBorder), 0);
  lv_obj_set_style_radius(bot, 0, 0);
  lv_obj_set_style_pad_all(bot, 12, 0);
  lv_obj_set_scrollable(bot, false);

  lv_obj_t* play_b = make_btn(bot, "Play", 88, 52, kColPlay, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->trigger_preview_play_stop();
  }, this);
  lv_obj_align(play_b, LV_ALIGN_LEFT_MID, 0, 0);
  play_btn_ = play_b;
  play_btn_label_ = lv_obj_get_child(play_b, 0);

  lv_obj_t* loop_b = make_btn(bot, "Loop", 78, 52,
                              state_.settings.preview_loop ? kColAccent : kColBtn,
                              [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    bool on = !self->state_.settings.preview_loop;
    self->state_.settings.preview_loop = on;
    if (self->svc_.player) self->svc_.player->set_loop(on);
    self->update_transport_labels();
    self->persist_settings();
  }, this);
  lv_obj_set_style_pad_hor(loop_b, 6, 0);
  lv_obj_align(loop_b, LV_ALIGN_LEFT_MID, 96, 0);
  loop_btn_ = loop_b;
  loop_btn_label_ = lv_obj_get_child(loop_b, 0);

  lv_obj_t* wb = make_btn(bot, "Warp", 88, 52, kColBtn, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    // Decoupled from pitch_warp_enabled: Warp toggles time-stretch + unlocks knobs; Key to C owns pitch key-match.
    bool next = !self->state_.settings.warp.bpm_warp_enabled;
    self->state_.settings.warp.bpm_warp_enabled = next;
    self->state_.settings.warp.engine = "signalsmith";
    self->offer_signalsmith_switch_ = false;
    self->on_live_warp_param_changed(false);
  }, this);
  lv_obj_set_style_pad_hor(wb, 6, 0);
  lv_obj_align(wb, LV_ALIGN_LEFT_MID, 182, 0);
  warp_btn_ = wb;
  warp_btn_label_ = lv_obj_get_child(wb, 0);

  auto make_knob = [&](int x, int min_v, int max_v, int init_v, const char* title,
                       lv_event_cb_t cb, void** out_val_lbl) -> lv_obj_t* {
    lv_obj_t* arc = lv_arc_create(bot);
    style_knob_arc(arc);
    lv_obj_set_size(arc, 62, 62);
    lv_arc_set_range(arc, min_v, max_v);
    lv_arc_set_value(arc, init_v);
    lv_obj_align(arc, LV_ALIGN_LEFT_MID, x, -6);
    lv_obj_add_event_cb(arc, cb, LV_EVENT_VALUE_CHANGED, this);

    lv_obj_t* vlbl = make_lbl(arc, "", kColText);
    lv_obj_set_style_text_font(vlbl, &lv_font_montserrat_14, 0);
    lv_obj_center(vlbl);
    if (out_val_lbl) *out_val_lbl = vlbl;

    lv_obj_t* tlbl = make_lbl(bot, title, kColMuted);
    lv_obj_set_style_text_font(tlbl, &lv_font_montserrat_14, 0);
    lv_obj_set_width(tlbl, 72);
    lv_obj_set_style_text_align(tlbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(tlbl, LV_ALIGN_LEFT_MID, x - 5, 31);
    return arc;
  };

  lv_obj_t* bpm_arc = make_knob(
      284, 40, 220, static_cast<int>(state_.settings.warp.target_bpm + 0.5), "BPM",
      [](lv_event_t* e) {
        auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
        auto* a = static_cast<lv_obj_t*>(lv_event_get_target(e));
        if (!self->state_.settings.warp.bpm_warp_enabled) return;
        self->state_.settings.warp.target_bpm = static_cast<double>(lv_arc_get_value(a));
        self->on_live_warp_param_changed(false);
      },
      &bpm_label_);
  lv_obj_add_event_cb(bpm_arc, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    if ((self->ui_clock_ms_ - self->last_bpm_tap_ms_) < 450u) {
      self->last_bpm_tap_ms_ = 0;
      self->open_bpm_dialog();
    } else {
      self->last_bpm_tap_ms_ = self->ui_clock_ms_;
    }
  }, LV_EVENT_CLICKED, this);
  bpm_arc_ = bpm_arc;

  lv_obj_t* pitch_arc = make_knob(
      360, -12, 12, pitch_override_semitones_, "Pitch",
      [](lv_event_t* e) {
        auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
        auto* a = static_cast<lv_obj_t*>(lv_event_get_target(e));
        if (!self->state_.settings.warp.bpm_warp_enabled) return;
        self->pitch_override_semitones_ = static_cast<int>(lv_arc_get_value(a));
        self->on_live_warp_param_changed(true);
      },
      &pitch_label_);
  pitch_arc_ = pitch_arc;

  lv_obj_t* vol_arc = make_knob(
      436, 0, 100, static_cast<int>(preview_volume_ * 100.0f + 0.5f), "Vol",
      [](lv_event_t* e) {
        auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
        auto* a = static_cast<lv_obj_t*>(lv_event_get_target(e));
        self->preview_volume_ = static_cast<float>(lv_arc_get_value(a)) / 100.0f;
        self->state_.settings.preview_volume = self->preview_volume_;
        self->preview_vol_save_pending_ = true;
        self->preview_vol_save_due_ms_ = self->ui_clock_ms_ + 500u;
        if (self->svc_.player) self->svc_.player->set_volume(self->preview_volume_);
        self->update_transport_labels();
      },
      &vol_label_);
  vol_arc_ = vol_arc;

  lv_obj_t* key_b = make_btn(bot, "Key to C", 104, 52, kColBtn, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    if (!self->state_.settings.warp.bpm_warp_enabled) return;
    self->state_.settings.warp.pitch_warp_enabled =
        !self->state_.settings.warp.pitch_warp_enabled;
    if (self->svc_.player && self->svc_.player->has_loaded_audio()) {
      const auto& sinfo = self->svc_.player->sample_info();
      const auto lp = compute_live_warp_params(
          sinfo, self->state_.settings.warp.bpm_warp_enabled,
          self->state_.settings.warp.pitch_warp_enabled,
          self->state_.settings.warp.target_bpm,
          self->state_.settings.warp.target_key.empty() ? std::string("C")
                                                        : self->state_.settings.warp.target_key,
          static_cast<double>(self->pitch_override_semitones_));
      char logbuf[224];
      std::snprintf(logbuf, sizeof(logbuf),
                    "key_toggle=%s orig_key=%s src=%s conf=%.2f semi=%.2f",
                    self->state_.settings.warp.pitch_warp_enabled ? "ON" : "OFF",
                    sinfo.key.empty() ? "(none)" : sinfo.key.c_str(),
                    to_string(sinfo.key_source).c_str(),
                    static_cast<double>(sinfo.key_confidence),
                    lp.semitone_shift);
      Logger::instance().log(LogLevel::Info, "warp", logbuf);
    }
    self->on_live_warp_param_changed(false);
    self->persist_settings();
  }, this);
  lv_obj_set_style_pad_hor(key_b, 6, 0);
  lv_obj_align(key_b, LV_ALIGN_LEFT_MID, 514, 0);
  key_btn_ = key_b;
  key_btn_label_ = lv_obj_get_child(key_b, 0);
  if (key_btn_label_) {
    lv_obj_set_style_text_font(static_cast<lv_obj_t*>(key_btn_label_), &lv_font_montserrat_14, 0);
  }

  // Detected key readout in the 94 px gap between "Key to C" (x=618) and status stack (x=712).
  lv_obj_t* dk_lbl = make_lbl(bot, "--", kColMuted);
  lv_obj_set_size(dk_lbl, 78, 22);
  lv_label_set_long_mode(dk_lbl, LV_LABEL_LONG_MODE_DOTS);
  lv_obj_set_style_text_font(dk_lbl, &lv_font_montserrat_16, 0);
  lv_obj_set_style_text_align(dk_lbl, LV_TEXT_ALIGN_LEFT, 0);
  lv_obj_align(dk_lbl, LV_ALIGN_LEFT_MID, 626, 0);
  detected_key_label_ = dk_lbl;

  // Fixed-geometry right-half status / copy progress / toast area (x=712..1252, clear 36 px gap).
  lv_obj_t* warp_bot_lbl = make_lbl(bot, warp_indicator_.c_str(), kColWarn);
  lv_obj_set_size(warp_bot_lbl, 540, 20);
  lv_label_set_long_mode(warp_bot_lbl, LV_LABEL_LONG_MODE_DOTS);
  lv_obj_set_style_text_align(warp_bot_lbl, LV_TEXT_ALIGN_LEFT, 0);
  lv_obj_align(warp_bot_lbl, LV_ALIGN_RIGHT_MID, -4, -22);
  warp_label_ = warp_bot_lbl;

  lv_obj_t* st_lbl = make_lbl(bot, status_text_.c_str(), kColText);
  lv_obj_set_size(st_lbl, 448, 20);
  lv_label_set_long_mode(st_lbl, LV_LABEL_LONG_MODE_DOTS);
  lv_obj_set_style_text_font(st_lbl, &lv_font_montserrat_14, 0);
  lv_obj_set_style_text_align(st_lbl, LV_TEXT_ALIGN_LEFT, 0);
  lv_obj_align(st_lbl, LV_ALIGN_RIGHT_MID, -96, 4);
  status_label_ = st_lbl;

  lv_obj_t* cq_lbl = make_lbl(bot, "", kColMuted);
  lv_obj_set_size(cq_lbl, 84, 20);
  lv_obj_set_style_text_font(cq_lbl, &lv_font_montserrat_14, 0);
  lv_obj_set_style_text_align(cq_lbl, LV_TEXT_ALIGN_RIGHT, 0);
  lv_obj_align(cq_lbl, LV_ALIGN_RIGHT_MID, -4, 4);
  copy_queue_label_ = cq_lbl;

  lv_obj_t* cpb = lv_bar_create(bot);
  lv_obj_set_size(cpb, 540, 6);
  lv_bar_set_range(cpb, 0, 100);
  lv_bar_set_value(cpb, 0, LV_ANIM_OFF);
  lv_obj_set_style_bg_color(cpb, lv_color_hex(kColBorder), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(cpb, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_radius(cpb, 3, LV_PART_MAIN);
  lv_obj_set_style_bg_color(cpb, lv_color_hex(kColAccent), LV_PART_INDICATOR);
  lv_obj_set_style_bg_opa(cpb, LV_OPA_COVER, LV_PART_INDICATOR);
  lv_obj_set_style_radius(cpb, 3, LV_PART_INDICATOR);
  lv_obj_align(cpb, LV_ALIGN_RIGHT_MID, -4, 24);
  lv_obj_set_hidden(cpb, true);
  copy_progress_bar_ = cpb;

  // ---------------- MANUAL NUMERIC BPM ENTRY MODAL ----------------
  lv_obj_t* bmod = lv_obj_create(scr);
  lv_obj_set_size(bmod, 380, 180);
  lv_obj_align(bmod, LV_ALIGN_TOP_MID, 0, 110);
  lv_obj_set_style_bg_color(bmod, lv_color_hex(kColCard), 0);
  lv_obj_set_style_border_width(bmod, 2, 0);
  lv_obj_set_style_border_color(bmod, lv_color_hex(kColAccent), 0);
  lv_obj_set_style_radius(bmod, 5, 0);
  lv_obj_set_style_pad_all(bmod, 14, 0);
  lv_obj_set_scrollable(bmod, false);
  lv_obj_set_hidden(bmod, true);
  modal_bpm_ = bmod;

  lv_obj_t* bm_hdr = make_lbl(bmod, "Set BPM (40-220)", kColText);
  lv_obj_set_style_text_font(bm_hdr, &lv_font_montserrat_18, 0);
  lv_obj_align(bm_hdr, LV_ALIGN_TOP_LEFT, 0, 0);

  lv_obj_t* bm_ta = lv_textarea_create(bmod);
  style_textarea(bm_ta);
  lv_obj_set_size(bm_ta, 348, 42);
  lv_obj_align(bm_ta, LV_ALIGN_TOP_LEFT, 0, 34);
  lv_obj_add_event_cb(bm_ta, [](lv_event_t* e) {
    if (lv_event_get_code(e) == LV_EVENT_FOCUSED) {
      auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
      self->show_keyboard_for(lv_event_get_target(e), true);
    }
  }, LV_EVENT_FOCUSED, this);
  modal_bpm_ta_ = bm_ta;

  lv_obj_t* bm_cancel = make_btn(bmod, "Cancel", 120, 44, kColPanel, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->close_bpm_dialog();
  }, this);
  lv_obj_align(bm_cancel, LV_ALIGN_BOTTOM_LEFT, 0, 0);

  lv_obj_t* bm_ok = make_btn(bmod, "Apply", 120, 44, kColAccent, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->apply_bpm_dialog();
  }, this);
  lv_obj_align(bm_ok, LV_ALIGN_BOTTOM_RIGHT, 0, 0);

  // ---------------- COPY DESTINATION PICKER MODAL (2-step mini browser) ----------------
  lv_obj_t* cd = lv_obj_create(scr);
  lv_obj_set_size(cd, 580, 420);
  lv_obj_center(cd);
  lv_obj_set_style_bg_color(cd, lv_color_hex(kColCard), 0);
  lv_obj_set_style_border_width(cd, 2, 0);
  lv_obj_set_style_border_color(cd, lv_color_hex(kColAccent), 0);
  lv_obj_set_style_radius(cd, 5, 0);
  lv_obj_set_style_pad_all(cd, 14, 0);
  lv_obj_set_scrollable(cd, false);
  lv_obj_set_hidden(cd, true);
  modal_copy_dest_ = cd;

  lv_obj_t* cd_hdr = make_lbl(cd, "Copy to ...", kColText);
  lv_obj_set_style_text_font(cd_hdr, &lv_font_montserrat_20, 0);
  lv_obj_align(cd_hdr, LV_ALIGN_TOP_LEFT, 0, 2);
  modal_copy_title_ = cd_hdr;

  lv_obj_t* cd_back = make_btn(cd, LV_SYMBOL_LEFT " Back", 104, 34, kColPanel, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    if (!self || !self->copy_step_folders_) return;
    if (self->copy_dest_cur_dir_.empty()) {
      self->copy_step_folders_ = false;
      self->copy_list_gen_++;
      self->rebuild_copy_dest_modal_contents();
    } else {
      auto slash = self->copy_dest_cur_dir_.find_last_of('/');
      self->copy_dest_cur_dir_ =
          (slash == std::string::npos) ? std::string{} : self->copy_dest_cur_dir_.substr(0, slash);
      self->refresh_copy_dest_folders();
    }
  }, this);
  lv_obj_align(cd_back, LV_ALIGN_TOP_RIGHT, 0, 0);
  lv_obj_set_hidden(cd_back, true);
  modal_copy_back_btn_ = cd_back;

  lv_obj_t* cd_path = make_lbl(cd, "Select destination", kColMuted);
  lv_obj_set_size(cd_path, 548, 20);
  lv_label_set_long_mode(cd_path, LV_LABEL_LONG_MODE_DOTS);
  lv_obj_align(cd_path, LV_ALIGN_TOP_LEFT, 0, 38);
  modal_copy_path_ = cd_path;

  lv_obj_t* cd_list = lv_obj_create(cd);
  lv_obj_set_size(cd_list, 548, 268);
  lv_obj_align(cd_list, LV_ALIGN_TOP_LEFT, 0, 62);
  lv_obj_set_style_bg_color(cd_list, lv_color_hex(kColPanel), 0);
  lv_obj_set_style_border_width(cd_list, 1, 0);
  lv_obj_set_style_border_color(cd_list, lv_color_hex(kColBorder), 0);
  lv_obj_set_style_radius(cd_list, 4, 0);
  lv_obj_set_style_pad_all(cd_list, 8, 0);
  lv_obj_set_style_pad_row(cd_list, 6, 0);
  lv_obj_set_flex_flow(cd_list, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_scrollbar_mode(cd_list, LV_SCROLLBAR_MODE_AUTO);
  modal_copy_dest_list_ = cd_list;

  lv_obj_t* cd_cancel = make_btn(cd, "Cancel", 140, 44, kColPanel, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->hide_copy_dest_modal();
  }, this);
  lv_obj_align(cd_cancel, LV_ALIGN_BOTTOM_LEFT, 0, 0);

  lv_obj_t* cd_here = make_btn(cd, "Copy here", 160, 44, kColAccent, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->commit_copy_here();
  }, this);
  lv_obj_align(cd_here, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
  lv_obj_set_hidden(cd_here, true);
  modal_copy_here_btn_ = cd_here;

  // ---------------- COPY OVERWRITE / CANCEL MODAL ----------------
  lv_obj_t* mod = lv_obj_create(scr);
  lv_obj_set_size(mod, 480, 180);
  lv_obj_center(mod);
  lv_obj_set_style_bg_color(mod, lv_color_hex(kColCard), 0);
  lv_obj_set_style_border_width(mod, 2, 0);
  lv_obj_set_style_border_color(mod, lv_color_hex(kColAccent), 0);
  lv_obj_set_style_radius(mod, 5, 0);
  lv_obj_set_hidden(mod, true);
  modal_copy_overwrite_ = mod;

  lv_obj_t* mlbl = make_lbl(mod, "Overwrite existing file?", kColText);
  lv_obj_set_width(mlbl, 440);
  lv_label_set_long_mode(mlbl, LV_LABEL_LONG_MODE_WRAP);
  lv_obj_align(mlbl, LV_ALIGN_TOP_LEFT, 10, 10);
  modal_copy_overwrite_label_ = mlbl;

  lv_obj_t* mcancel_btn = make_btn(mod, "Cancel", 140, 48, kColPanel, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->hide_copy_overwrite_modal();
  }, this);
  lv_obj_align_to(mcancel_btn, mod, LV_ALIGN_BOTTOM_LEFT, 16, -12);

  lv_obj_t* movw_btn = make_btn(mod, "Overwrite", 160, 48, kColAccent, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    self->hide_copy_overwrite_modal();
    self->start_copy_to_destination(self->pending_copy_dest_is_local_,
                                    self->pending_copy_dest_id_,
                                    self->pending_copy_dest_label_, true,
                                    self->pending_copy_dest_subpath_);
  }, this);
  lv_obj_align_to(movw_btn, mod, LV_ALIGN_BOTTOM_RIGHT, -16, -12);

  // ---------------- EXIT COPY GUARD MODAL ----------------
  lv_obj_t* emod = lv_obj_create(scr);
  lv_obj_set_size(emod, 520, 184);
  lv_obj_center(emod);
  lv_obj_set_style_bg_color(emod, lv_color_hex(kColCard), 0);
  lv_obj_set_style_border_width(emod, 2, 0);
  lv_obj_set_style_border_color(emod, lv_color_hex(kColAccent), 0);
  lv_obj_set_style_radius(emod, 5, 0);
  lv_obj_set_style_pad_all(emod, 14, 0);
  lv_obj_set_scrollable(emod, false);
  lv_obj_set_hidden(emod, true);
  modal_exit_copy_guard_ = emod;

  lv_obj_t* ehdr = make_lbl(emod, "Copies in progress", kColText);
  lv_obj_set_style_text_font(ehdr, &lv_font_montserrat_20, 0);
  lv_obj_align(ehdr, LV_ALIGN_TOP_LEFT, 0, 0);

  lv_obj_t* elbl = make_lbl(emod, "", kColMuted);
  lv_obj_set_width(elbl, 488);
  lv_label_set_long_mode(elbl, LV_LABEL_LONG_MODE_WRAP);
  lv_obj_align(elbl, LV_ALIGN_TOP_LEFT, 0, 34);
  modal_exit_copy_guard_label_ = elbl;

  lv_obj_t* e_keep = make_btn(emod, "Keep browsing", 150, 44, kColPanel, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->hide_exit_copy_guard_modal();
  }, this);
  lv_obj_align(e_keep, LV_ALIGN_BOTTOM_LEFT, 0, 0);

  lv_obj_t* e_cancel = make_btn(emod, "Cancel & exit", 150, 44, kColDanger, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    self->copy_cancel_requested_.store(true);
    self->copy_queue_.clear();
    self->exit_after_copies_ = true;
    self->hide_exit_copy_guard_modal();
    if (!self->copy_active_) {
      self->force_exit();
    } else {
      self->set_status_text("Cancelling copy...");
    }
  }, this);
  lv_obj_align(e_cancel, LV_ALIGN_BOTTOM_MID, 0, 0);

  lv_obj_t* e_wait = make_btn(emod, "Wait & exit", 150, 44, kColAccent, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    self->exit_after_copies_ = true;
    self->hide_exit_copy_guard_modal();
    self->set_status_text("Waiting for copies to finish...");
  }, this);
  lv_obj_align(e_wait, LV_ALIGN_BOTTOM_RIGHT, 0, 0);

  // ---------------- TAG PICKER MODAL (with + New, Rename, Delete) ----------------
  lv_obj_t* tpm = lv_obj_create(scr);
  lv_obj_set_size(tpm, 560, 440);
  lv_obj_center(tpm);
  lv_obj_set_style_bg_color(tpm, lv_color_hex(kColCard), 0);
  lv_obj_set_style_border_width(tpm, 2, 0);
  lv_obj_set_style_border_color(tpm, lv_color_hex(kColAccent), 0);
  lv_obj_set_style_radius(tpm, 5, 0);
  lv_obj_set_style_pad_all(tpm, 14, 0);
  lv_obj_set_scrollable(tpm, false);
  lv_obj_set_hidden(tpm, true);
  modal_tag_picker_ = tpm;

  lv_obj_t* tp_title = make_lbl(tpm, "Tags", kColText);
  lv_obj_set_style_text_font(tp_title, &lv_font_montserrat_18, 0);
  lv_obj_set_size(tp_title, 330, 26);
  lv_label_set_long_mode(tp_title, LV_LABEL_LONG_MODE_DOTS);
  lv_obj_align(tp_title, LV_ALIGN_TOP_LEFT, 0, 6);
  modal_tag_picker_title_ = tp_title;

  lv_obj_t* tp_new = make_btn(tpm, "+ New", 88, 36, kColAccent, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->show_tag_name_modal(false, "", "", true);
  }, this);
  lv_obj_align(tp_new, LV_ALIGN_TOP_RIGHT, -96, 0);

  lv_obj_t* tp_close = make_btn(tpm, "Close", 88, 36, kColPanel, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->hide_tag_picker_modal();
  }, this);
  lv_obj_align(tp_close, LV_ALIGN_TOP_RIGHT, 0, 0);

  lv_obj_t* tp_list = lv_obj_create(tpm);
  lv_obj_set_size(tp_list, 532, 364);
  lv_obj_align(tp_list, LV_ALIGN_TOP_LEFT, 0, 46);
  lv_obj_set_style_bg_color(tp_list, lv_color_hex(kColPanel), 0);
  lv_obj_set_style_border_width(tp_list, 1, 0);
  lv_obj_set_style_border_color(tp_list, lv_color_hex(kColBorder), 0);
  lv_obj_set_style_radius(tp_list, 4, 0);
  lv_obj_set_style_pad_all(tp_list, 8, 0);
  lv_obj_set_flex_flow(tp_list, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(tp_list, 6, 0);
  lv_obj_set_scroll_dir(tp_list, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(tp_list, LV_SCROLLBAR_MODE_AUTO);
  modal_tag_picker_list_ = tp_list;

  // ---------------- TAG CREATE / RENAME MODAL ----------------
  lv_obj_t* tnm = lv_obj_create(scr);
  lv_obj_set_size(tnm, 420, 176);
  lv_obj_align(tnm, LV_ALIGN_TOP_MID, 0, 90);
  lv_obj_set_style_bg_color(tnm, lv_color_hex(kColCard), 0);
  lv_obj_set_style_border_width(tnm, 2, 0);
  lv_obj_set_style_border_color(tnm, lv_color_hex(kColAccent), 0);
  lv_obj_set_style_radius(tnm, 5, 0);
  lv_obj_set_style_pad_all(tnm, 14, 0);
  lv_obj_set_scrollable(tnm, false);
  lv_obj_set_hidden(tnm, true);
  modal_tag_name_ = tnm;

  lv_obj_t* tn_hdr = make_lbl(tnm, "New Tag", kColText);
  lv_obj_set_style_text_font(tn_hdr, &lv_font_montserrat_18, 0);
  lv_obj_align(tn_hdr, LV_ALIGN_TOP_LEFT, 0, 0);
  modal_tag_name_title_ = tn_hdr;

  lv_obj_t* tn_ta = lv_textarea_create(tnm);
  style_textarea(tn_ta);
  lv_obj_set_size(tn_ta, 388, 42);
  lv_textarea_set_placeholder_text(tn_ta, "Tag name");
  lv_obj_align(tn_ta, LV_ALIGN_TOP_LEFT, 0, 34);
  lv_obj_add_event_cb(tn_ta, [](lv_event_t* e) {
    if (lv_event_get_code(e) == LV_EVENT_FOCUSED) {
      auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
      self->show_keyboard_for(lv_event_get_target(e), false);
    }
  }, LV_EVENT_FOCUSED, this);
  modal_tag_name_ta_ = tn_ta;

  lv_obj_t* tn_cancel = make_btn(tnm, "Cancel", 120, 44, kColPanel, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->hide_tag_name_modal();
  }, this);
  lv_obj_align(tn_cancel, LV_ALIGN_BOTTOM_LEFT, 0, 0);

  lv_obj_t* tn_ok = make_btn(tnm, "Save", 120, 44, kColAccent, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->apply_tag_name_modal();
  }, this);
  lv_obj_align(tn_ok, LV_ALIGN_BOTTOM_RIGHT, 0, 0);

  // ---------------- TAG DELETE CONFIRMATION MODAL ----------------
  lv_obj_t* tdm = lv_obj_create(scr);
  lv_obj_set_size(tdm, 460, 168);
  lv_obj_center(tdm);
  lv_obj_set_style_bg_color(tdm, lv_color_hex(kColCard), 0);
  lv_obj_set_style_border_width(tdm, 2, 0);
  lv_obj_set_style_border_color(tdm, lv_color_hex(kColAccent), 0);
  lv_obj_set_style_radius(tdm, 5, 0);
  lv_obj_set_style_pad_all(tdm, 14, 0);
  lv_obj_set_scrollable(tdm, false);
  lv_obj_set_hidden(tdm, true);
  modal_tag_del_confirm_ = tdm;

  lv_obj_t* td_lbl = make_lbl(tdm, "Delete tag?", kColText);
  lv_obj_set_style_text_font(td_lbl, &lv_font_montserrat_18, 0);
  lv_obj_set_width(td_lbl, 428);
  lv_label_set_long_mode(td_lbl, LV_LABEL_LONG_MODE_WRAP);
  lv_obj_align(td_lbl, LV_ALIGN_TOP_LEFT, 0, 8);
  modal_tag_del_confirm_label_ = td_lbl;

  lv_obj_t* td_cancel = make_btn(tdm, "Cancel", 140, 44, kColPanel, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->hide_tag_delete_confirm_modal();
  }, this);
  lv_obj_align(td_cancel, LV_ALIGN_BOTTOM_LEFT, 0, 0);

  lv_obj_t* td_ok = make_btn(tdm, "Delete", 140, 44, kColDanger, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->confirm_delete_tag();
  }, this);
  lv_obj_align(td_ok, LV_ALIGN_BOTTOM_RIGHT, 0, 0);

  // ---------------- STOCK-STYLE RIGHT-SIDE Q-LINK OVERLAY (168 x H) ----------------
  lv_obj_t* ql_bd = lv_obj_create(scr);
  lv_obj_set_size(ql_bd, W, H);
  lv_obj_align(ql_bd, LV_ALIGN_TOP_LEFT, 0, 0);
  lv_obj_set_style_bg_opa(ql_bd, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(ql_bd, 0, 0);
  lv_obj_set_style_pad_all(ql_bd, 0, 0);
  lv_obj_set_scrollable(ql_bd, false);
  lv_obj_set_hidden(ql_bd, true);
  lv_obj_add_event_cb(ql_bd, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    self->qlink_touched_mask_ = 0;
    self->qlink_hide_due_ms_ = 0;
    self->set_qlink_overlay_visible(false);
  }, LV_EVENT_CLICKED, this);
  qlink_backdrop_ = ql_bd;

  lv_obj_t* ql_ov = lv_obj_create(scr);
  lv_obj_set_size(ql_ov, 168, H);
  lv_obj_align(ql_ov, LV_ALIGN_RIGHT_MID, 0, 0);
  lv_obj_set_style_bg_color(ql_ov, lv_color_hex(kColPanel), 0);
  lv_obj_set_style_bg_opa(ql_ov, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(ql_ov, 1, 0);
  lv_obj_set_style_border_side(ql_ov, LV_BORDER_SIDE_LEFT, 0);
  lv_obj_set_style_border_color(ql_ov, lv_color_hex(kColBorder), 0);
  lv_obj_set_style_radius(ql_ov, 0, 0);
  lv_obj_set_style_pad_ver(ql_ov, 24, 0);
  lv_obj_set_style_pad_hor(ql_ov, 12, 0);
  lv_obj_set_flex_flow(ql_ov, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(ql_ov, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_scrollable(ql_ov, false);
  lv_obj_set_hidden(ql_ov, true);
  qlink_overlay_ = ql_ov;

  auto make_qlink_dial = [&](const char* title, int min_v, int max_v, int init_v,
                             lv_event_cb_t cb, void** out_arc, void** out_val) {
    lv_obj_t* slot = lv_obj_create(ql_ov);
    lv_obj_set_size(slot, 140, 152);
    lv_obj_set_style_bg_opa(slot, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(slot, 0, 0);
    lv_obj_set_style_pad_all(slot, 0, 0);
    lv_obj_set_scrollable(slot, false);

    lv_obj_t* tl = make_lbl(slot, title, kColMuted);
    lv_obj_set_style_text_font(tl, &lv_font_montserrat_14, 0);
    lv_obj_set_width(tl, 140);
    lv_obj_set_style_text_align(tl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(tl, LV_ALIGN_TOP_MID, 0, 2);

    lv_obj_t* arc = lv_arc_create(slot);
    lv_obj_set_size(arc, 100, 100);
    lv_arc_set_bg_angles(arc, 135, 45);
    lv_arc_set_range(arc, min_v, max_v);
    lv_arc_set_value(arc, init_v);
    lv_obj_set_style_arc_width(arc, 8, LV_PART_MAIN);
    lv_obj_set_style_arc_color(arc, lv_color_hex(kColBorder), LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(arc, true, LV_PART_MAIN);
    lv_obj_set_style_arc_width(arc, 8, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(arc, lv_color_hex(kColAccent), LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(arc, true, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(arc, LV_OPA_TRANSP, LV_PART_KNOB);
    lv_obj_set_style_border_width(arc, 0, LV_PART_KNOB);
    lv_obj_set_style_pad_all(arc, 0, LV_PART_KNOB);
    lv_obj_set_ext_click_area(arc, 8);
    lv_obj_align(arc, LV_ALIGN_TOP_MID, 0, 26);
    lv_obj_add_event_cb(arc, cb, LV_EVENT_VALUE_CHANGED, this);

    lv_obj_t* vl = make_lbl(arc, "", kColText);
    lv_obj_set_style_text_font(vl, &lv_font_montserrat_18, 0);
    lv_obj_center(vl);

    *out_arc = arc;
    *out_val = vl;
  };

  make_qlink_dial("SEEK", 0, 100, 0, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    auto* a = static_cast<lv_obj_t*>(lv_event_get_target(e));
    float r = static_cast<float>(lv_arc_get_value(a)) / 100.0f;
    self->seek_ratio_ = std::clamp(r, 0.0f, 1.0f);
    self->last_stopped_ratio_ = static_cast<double>(self->seek_ratio_);
    if (self->svc_.player && self->svc_.player->metadata().duration_sec > 0.0) {
      self->svc_.player->seek(static_cast<double>(self->seek_ratio_) *
                              self->svc_.player->metadata().duration_sec);
      self->invalidate_waveform_for_node(self->loaded_waveform_node_id_);
    }
    self->update_qlink_overlay();
  }, &qlink_seek_arc_, &qlink_seek_val_);

  make_qlink_dial("BPM", 40, 220, static_cast<int>(state_.settings.warp.target_bpm + 0.5),
                  [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    auto* a = static_cast<lv_obj_t*>(lv_event_get_target(e));
    if (!self->state_.settings.warp.bpm_warp_enabled) return;
    self->state_.settings.warp.target_bpm = static_cast<double>(lv_arc_get_value(a));
    self->on_live_warp_param_changed(false);
  }, &qlink_bpm_arc_, &qlink_bpm_val_);

  make_qlink_dial("PITCH", -12, 12, pitch_override_semitones_, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    auto* a = static_cast<lv_obj_t*>(lv_event_get_target(e));
    if (!self->state_.settings.warp.bpm_warp_enabled) return;
    self->pitch_override_semitones_ = static_cast<int>(lv_arc_get_value(a));
    self->on_live_warp_param_changed(true);
  }, &qlink_pitch_arc_, &qlink_pitch_val_);

  make_qlink_dial("VOL", 0, 100, static_cast<int>(preview_volume_ * 100.0f + 0.5f),
                  [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    auto* a = static_cast<lv_obj_t*>(lv_event_get_target(e));
    self->preview_volume_ = static_cast<float>(lv_arc_get_value(a)) / 100.0f;
    self->state_.settings.preview_volume = self->preview_volume_;
    self->preview_vol_save_pending_ = true;
    self->preview_vol_save_due_ms_ = self->ui_clock_ms_ + 500u;
    if (self->svc_.player) self->svc_.player->set_volume(self->preview_volume_);
    self->update_transport_labels();
  }, &qlink_vol_arc_, &qlink_vol_val_);

  // ---------------- TOUCH ON-SCREEN KEYBOARD (360 px + IP toolbar) ----------------
  lv_obj_t* kbt = lv_obj_create(scr);
  lv_obj_set_size(kbt, W, 44);
  lv_obj_align(kbt, LV_ALIGN_BOTTOM_MID, 0, -360);
  lv_obj_set_style_bg_color(kbt, lv_color_hex(kColPanel), 0);
  lv_obj_set_style_border_width(kbt, 1, 0);
  lv_obj_set_style_border_side(kbt, LV_BORDER_SIDE_TOP, 0);
  lv_obj_set_style_border_color(kbt, lv_color_hex(kColBorder), 0);
  lv_obj_set_style_radius(kbt, 0, 0);
  lv_obj_set_style_pad_hor(kbt, 12, 0);
  lv_obj_set_style_pad_ver(kbt, 4, 0);
  lv_obj_set_scrollable(kbt, false);
  lv_obj_set_hidden(kbt, true);

  lv_obj_t* num_btn = make_btn(kbt, "123 / IP", 120, 34, kColCard, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    if (self->keyboard_) {
      lv_keyboard_set_mode(static_cast<lv_obj_t*>(self->keyboard_), LV_KEYBOARD_MODE_NUMBER);
    }
  }, this);
  lv_obj_align(num_btn, LV_ALIGN_LEFT_MID, 0, 0);

  lv_obj_t* abc_btn = make_btn(kbt, "ABC", 90, 34, kColCard, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    if (self->keyboard_) {
      lv_keyboard_set_mode(static_cast<lv_obj_t*>(self->keyboard_), LV_KEYBOARD_MODE_TEXT_LOWER);
    }
  }, this);
  lv_obj_align_to(abc_btn, num_btn, LV_ALIGN_OUT_RIGHT_MID, 8, 0);

  lv_obj_t* hide_btn = make_btn(kbt, LV_SYMBOL_CLOSE " Hide", 104, 34, kColCard, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->hide_keyboard();
  }, this);
  lv_obj_align(hide_btn, LV_ALIGN_RIGHT_MID, 0, 0);
  kb_toolbar_ = kbt;

  lv_obj_t* kb = lv_keyboard_create(scr);
  lv_obj_set_size(kb, W, 360);
  lv_obj_align(kb, LV_ALIGN_BOTTOM_MID, 0, 0);
  lv_obj_set_style_bg_color(kb, lv_color_hex(kColBg), 0);
  lv_obj_set_style_bg_color(kb, lv_color_hex(kColCard), LV_PART_ITEMS);
  lv_obj_set_style_bg_color(kb, lv_color_hex(kColPressed), LV_PART_ITEMS | LV_STATE_PRESSED);
  lv_obj_set_style_text_color(kb, lv_color_hex(kColText), LV_PART_ITEMS);
  lv_obj_set_style_border_width(kb, 1, LV_PART_ITEMS);
  lv_obj_set_style_border_color(kb, lv_color_hex(kColBorder), LV_PART_ITEMS);
  lv_obj_set_style_text_font(kb, &lv_font_montserrat_24, LV_PART_ITEMS);
  lv_obj_set_style_radius(kb, 3, LV_PART_ITEMS);
  lv_obj_set_style_pad_row(kb, 8, 0);
  lv_obj_set_style_pad_column(kb, 8, 0);
  lv_keyboard_set_map(kb, LV_KEYBOARD_MODE_NUMBER, kIpNumberMap, kIpNumberCtrl);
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

void AppUi::show_keyboard_for(void* textarea, bool prefer_numeric) {
#if CRATEBRIDGE_HAVE_LVGL
  if (!keyboard_ || !textarea) return;
  lv_obj_t* kb = static_cast<lv_obj_t*>(keyboard_);
  lv_obj_t* ta = static_cast<lv_obj_t*>(textarea);
  lv_keyboard_set_textarea(kb, ta);
  lv_keyboard_set_mode(kb, prefer_numeric ? LV_KEYBOARD_MODE_NUMBER
                                          : LV_KEYBOARD_MODE_TEXT_LOWER);
  lv_obj_set_hidden(kb, false);
  if (kb_toolbar_) {
    lv_obj_set_hidden(static_cast<lv_obj_t*>(kb_toolbar_), false);
    lv_obj_move_foreground(static_cast<lv_obj_t*>(kb_toolbar_));
  }
  lv_obj_move_foreground(kb);

  if (active_screen_ == UiScreen::MountsVault && panel_mounts_) {
    active_kb_panel_ = panel_mounts_;
    lv_obj_set_style_pad_bottom(static_cast<lv_obj_t*>(panel_mounts_), 410, 0);
    lv_obj_scroll_to_view_recursive(ta, LV_ANIM_OFF);
  } else if (active_screen_ == UiScreen::Browse && file_list_) {
    active_kb_panel_ = file_list_;
    lv_obj_set_height(static_cast<lv_obj_t*>(file_list_), 212);
  }
#else
  (void)textarea;
  (void)prefer_numeric;
#endif
}

void AppUi::hide_keyboard() {
#if CRATEBRIDGE_HAVE_LVGL
  if (keyboard_) {
    lv_obj_set_hidden(static_cast<lv_obj_t*>(keyboard_), true);
  }
  if (kb_toolbar_) {
    lv_obj_set_hidden(static_cast<lv_obj_t*>(kb_toolbar_), true);
  }
  if (active_kb_panel_) {
    if (active_kb_panel_ == file_list_) {
      lv_obj_set_height(static_cast<lv_obj_t*>(file_list_), 800 - 68 - 104 - 116);
    } else {
      lv_obj_set_style_pad_bottom(static_cast<lv_obj_t*>(active_kb_panel_), 12, 0);
      lv_obj_scroll_to_y(static_cast<lv_obj_t*>(active_kb_panel_), 0, LV_ANIM_OFF);
    }
    active_kb_panel_ = nullptr;
  }
#endif
}

void AppUi::set_guest_fields_disabled(bool is_guest) {
#if CRATEBRIDGE_HAVE_LVGL
  if (mount_user_ta_) {
    lv_obj_set_disabled(static_cast<lv_obj_t*>(mount_user_ta_), is_guest);
    lv_obj_set_style_opa(static_cast<lv_obj_t*>(mount_user_ta_),
                         is_guest ? LV_OPA_40 : LV_OPA_COVER, 0);
  }
  if (mount_pass_ta_) {
    lv_obj_set_disabled(static_cast<lv_obj_t*>(mount_pass_ta_), is_guest);
    lv_obj_set_style_opa(static_cast<lv_obj_t*>(mount_pass_ta_),
                         is_guest ? LV_OPA_40 : LV_OPA_COVER, 0);
  }
  if (mount_pass_eye_btn_) {
    lv_obj_set_disabled(static_cast<lv_obj_t*>(mount_pass_eye_btn_), is_guest);
    lv_obj_set_style_opa(static_cast<lv_obj_t*>(mount_pass_eye_btn_),
                         is_guest ? LV_OPA_40 : LV_OPA_COVER, 0);
  }
#else
  (void)is_guest;
#endif
}

void AppUi::reset_password_visibility(bool mount_pw, bool vault_pw) {
  if (mount_pw) mount_pass_visible_ = false;
  if (vault_pw) vault_pin_visible_ = false;
#if CRATEBRIDGE_HAVE_LVGL
  if (mount_pw) {
    if (mount_pass_ta_) {
      lv_textarea_set_password_mode(static_cast<lv_obj_t*>(mount_pass_ta_), true);
    }
    if (mount_pass_eye_label_) {
      lv_label_set_text(static_cast<lv_obj_t*>(mount_pass_eye_label_), LV_SYMBOL_EYE_CLOSE);
    }
  }
  if (vault_pw) {
    if (vault_pin_ta_) {
      lv_textarea_set_password_mode(static_cast<lv_obj_t*>(vault_pin_ta_), true);
    }
    if (vault_pin_eye_label_) {
      lv_label_set_text(static_cast<lv_obj_t*>(vault_pin_eye_label_), LV_SYMBOL_EYE_CLOSE);
    }
  }
#endif
}

void AppUi::clear_mount_inline_msg() {
#if CRATEBRIDGE_HAVE_LVGL
  if (mount_status_label_) {
    lv_label_set_text(static_cast<lv_obj_t*>(mount_status_label_), "");
  }
#endif
}

void AppUi::set_mount_inline_msg(const std::string& msg, bool is_error) {
#if CRATEBRIDGE_HAVE_LVGL
  if (mount_status_label_) {
    lv_label_set_text(static_cast<lv_obj_t*>(mount_status_label_), msg.c_str());
    lv_obj_set_style_text_color(static_cast<lv_obj_t*>(mount_status_label_),
                                lv_color_hex(is_error ? kColWarn : kColAccent), 0);
  }
#else
  (void)msg;
  (void)is_error;
#endif
}

void AppUi::update_mount_form_mode() {
#if CRATEBRIDGE_HAVE_LVGL
  const bool editing = !editing_profile_id_.empty();
  if (mount_form_title_) {
    std::string t = editing ? ("Edit Mount (" + editing_profile_id_ + ")")
                            : "Add Mount Profile";
    lv_label_set_text(static_cast<lv_obj_t*>(mount_form_title_), t.c_str());
  }
  if (mount_save_btn_label_) {
    lv_label_set_text(static_cast<lv_obj_t*>(mount_save_btn_label_),
                      editing ? "Save & Connect" : "Add & Connect");
  }
  if (mount_cancel_edit_btn_) {
    lv_obj_set_hidden(static_cast<lv_obj_t*>(mount_cancel_edit_btn_), !editing);
  }
#endif
}

void AppUi::save_current_browse_spot() {
  if (viewing_favorites_ || viewing_tags_ || !current_browse_source()) return;
  std::string key = current_source_cache_key();
  if (key.empty()) return;
  BrowseSpot spot;
  spot.dir_id = current_dir_id_;
  spot.selected_index = selected_index_;
#if CRATEBRIDGE_HAVE_LVGL
  if (file_list_) {
    spot.scroll_y = std::max(0, static_cast<int>(lv_obj_get_scroll_y(static_cast<lv_obj_t*>(file_list_))));
  }
#endif
  browse_spots_[key] = spot;
  state_.settings.browse_spots[key] = spot;
}

bool AppUi::is_entry_favorited(const Node& n) const {
  if (viewing_favorites_) return true;
  const std::string skey = current_source_cache_key();
  for (const auto& f : state_.settings.favorites) {
    if (f.source_key == skey && f.node_id == n.id) return true;
  }
  return false;
}

void AppUi::update_favorites_sidebar_visibility() {
#if CRATEBRIDGE_HAVE_LVGL
  if (!side_btn_favorites_) return;
  lv_obj_set_hidden(static_cast<lv_obj_t*>(side_btn_favorites_),
                    state_.settings.favorites.empty());
#endif
}

void AppUi::toggle_favorite_for_entry(int entry_index) {
  if (entry_index < 0 || static_cast<std::size_t>(entry_index) >= entries_.size()) return;
  const Node& n = entries_[static_cast<std::size_t>(entry_index)];

  if (viewing_favorites_) {
    int raw_idx = entry_index;
    if (static_cast<std::size_t>(entry_index) < filtered_to_unfiltered_.size()) {
      raw_idx = filtered_to_unfiltered_[static_cast<std::size_t>(entry_index)];
    }
    if (raw_idx >= 0 && static_cast<std::size_t>(raw_idx) < state_.settings.favorites.size()) {
      state_.settings.favorites.erase(state_.settings.favorites.begin() + raw_idx);
      persist_settings();
      update_favorites_sidebar_visibility();
      if (state_.settings.favorites.empty()) {
        viewing_favorites_ = false;
        select_source(SourceKind::Local);
      } else {
        rebuild_favorites_entries();
      }
    }
    return;
  }

  std::string skey = current_source_cache_key();
  bool is_loc = (active_kind_ == SourceKind::Local);
  std::string prof_id = is_loc ? std::string{} : active_profile_id_;
  std::string lroot = is_loc ? local_root_path_ : std::string{};
  if (viewing_tags_ && !tags_active_tag_key_.empty()) {
    std::string dummy_ts, dummy_rel;
    sample_source_and_rel_for_entry(entry_index, dummy_ts, dummy_rel, &is_loc, &prof_id, &lroot);
    skey = is_loc ? ("local:" + lroot) : ("smb:" + prof_id);
    if (skey == "local:" || skey == "smb:") return;
  }

  auto it = std::find_if(state_.settings.favorites.begin(), state_.settings.favorites.end(),
                         [&](const FavoriteEntry& f) {
                           return f.source_key == skey && f.node_id == n.id;
                         });
  if (it != state_.settings.favorites.end()) {
    state_.settings.favorites.erase(it);
  } else {
    FavoriteEntry f;
    f.is_local = is_loc;
    f.source_key = skey;
    f.profile_id = prof_id;
    f.local_root = lroot;
    f.node_id = n.id;
    f.name = n.name;
    f.is_dir = (n.kind == NodeKind::Directory || n.kind == NodeKind::Root);
    state_.settings.favorites.push_back(std::move(f));
  }
  persist_settings();
  update_favorites_sidebar_visibility();
#if CRATEBRIDGE_HAVE_LVGL
  for (auto& slot : row_pool_) {
    if (slot.bound_index == entry_index && slot.star_btn) {
      lv_obj_invalidate(static_cast<lv_obj_t*>(slot.star_btn));
      break;
    }
  }
#endif
}

void AppUi::rebuild_favorites_entries() {
  unfiltered_entries_.clear();
  unfiltered_entries_.reserve(state_.settings.favorites.size());
  for (const auto& f : state_.settings.favorites) {
    Node n;
    n.id = f.node_id;
    n.name = f.name;
    n.kind = f.is_dir ? NodeKind::Directory : NodeKind::File;
    unfiltered_entries_.push_back(std::move(n));
  }
  apply_browse_search_filter();
}

void AppUi::select_favorites_view() {
  save_current_browse_spot();
  persist_settings();
  nav_generation_.fetch_add(1);
  stop_preview_for_navigation();
  viewing_favorites_ = true;
  viewing_tags_ = false;
  tags_active_tag_key_.clear();
  tags_active_tag_name_.clear();
  current_source_label_ = "Favorites";
  current_dir_id_.clear();
  set_screen(UiScreen::Browse);
  rebuild_favorites_entries();
  update_top_bar();
  rebuild_breadcrumb_bar();
  update_sidebar_highlight();
}

void AppUi::open_favorite_entry(int idx) {
  int raw_idx = idx;
  if (idx >= 0 && static_cast<std::size_t>(idx) < filtered_to_unfiltered_.size()) {
    raw_idx = filtered_to_unfiltered_[static_cast<std::size_t>(idx)];
  }
  if (raw_idx < 0 || static_cast<std::size_t>(raw_idx) >= state_.settings.favorites.size()) return;
  const FavoriteEntry fav = state_.settings.favorites[static_cast<std::size_t>(raw_idx)];
  std::string target_dir;
  if (fav.is_dir) {
    target_dir = clean_subpath(fav.node_id);
    pending_fav_jump_node_id_.clear();
    pending_fav_autoplay_ = false;
  } else {
    std::string norm = clean_subpath(fav.node_id);
    auto slash = norm.find_last_of('/');
    target_dir = (slash == std::string::npos) ? std::string{} : norm.substr(0, slash);
    pending_fav_jump_node_id_ = fav.node_id;
    Node tmp;
    tmp.name = fav.name;
    tmp.kind = NodeKind::File;
    pending_fav_autoplay_ = is_audio_node(tmp);
  }
  pending_fav_dir_override_ = target_dir;
  has_pending_fav_dir_ = true;
  viewing_favorites_ = false;
  viewing_tags_ = false;
  if (fav.is_local) {
    std::string lbl = "Local";
    auto drives = LocalSource::discover_drives();
    for (const auto& d : drives) {
      if (d.mount_path == fav.local_root) {
        lbl = "Local: " + d.label;
        break;
      }
    }
    set_screen(UiScreen::Browse);
    open_local_drive(fav.local_root, lbl);
  } else {
    connect_profile_by_id(fav.profile_id);
  }
}

std::string AppUi::current_tag_source_key() const {
  if (active_kind_ == SourceKind::Local) {
    if (local_root_path_.empty()) return {};
    auto drives = LocalSource::discover_drives();
    for (const auto& d : drives) {
      if (d.mount_path == local_root_path_) {
        std::string id = !d.volume_id.empty() ? d.volume_id : d.mount_path;
        return TagStore::make_local_source_key(id);
      }
    }
    return TagStore::make_local_source_key(local_root_path_);
  }
  if (!active_profile_id_.empty()) {
    for (const auto& p : state_.settings.profiles) {
      if (p.id == active_profile_id_) {
        return TagStore::make_smb_source_key(p.host, p.share);
      }
    }
  }
  return {};
}

std::string AppUi::register_current_tag_source() {
  if (!state_.tags_mutex) return current_tag_source_key();
  std::lock_guard<std::mutex> lock(*state_.tags_mutex);
  if (active_kind_ == SourceKind::Local) {
    if (local_root_path_.empty()) return {};
    std::string vol_id = local_root_path_;
    std::string dlabel = fs::path(local_root_path_).filename().string();
    for (const auto& d : LocalSource::discover_drives()) {
      if (d.mount_path == local_root_path_) {
        if (!d.volume_id.empty()) vol_id = d.volume_id;
        if (!d.label.empty()) dlabel = d.label;
        break;
      }
    }
    return state_.tags.resolve_or_register_source(
        TagStore::make_local_source_key(vol_id),
        true, "", "", dlabel, local_root_path_);
  }
  for (const auto& p : state_.settings.profiles) {
    if (p.id == active_profile_id_) {
      return state_.tags.resolve_or_register_source(
          TagStore::make_smb_source_key(p.host, p.share),
          false, p.host, p.share, format_profile_sidebar(p), "");
    }
  }
  return {};
}

void AppUi::sample_source_and_rel_for_entry(int entry_index,
                                             std::string& out_source_key,
                                             std::string& out_rel_path,
                                             bool* out_is_local,
                                             std::string* out_profile_id,
                                             std::string* out_local_root) const {
  out_source_key.clear();
  out_rel_path.clear();
  if (out_is_local) *out_is_local = false;
  if (out_profile_id) out_profile_id->clear();
  if (out_local_root) out_local_root->clear();

  if (entry_index < 0 || static_cast<std::size_t>(entry_index) >= entries_.size()) return;
  const Node& n = entries_[static_cast<std::size_t>(entry_index)];

  if (viewing_tags_) {
    if (tags_active_tag_key_.empty()) return;
    int raw_idx = entry_index;
    if (static_cast<std::size_t>(entry_index) < filtered_to_unfiltered_.size()) {
      raw_idx = filtered_to_unfiltered_[static_cast<std::size_t>(entry_index)];
    }
    if (raw_idx < 0 || static_cast<std::size_t>(raw_idx) >= tag_sample_refs_.size()) return;
    const auto& r = tag_sample_refs_[static_cast<std::size_t>(raw_idx)];
    out_source_key = r.source_key;
    out_rel_path = r.rel_path;
    if (out_is_local) *out_is_local = r.is_local;
    if (r.is_local && out_local_root) {
      std::string root = r.last_local_root;
      auto drives = LocalSource::discover_drives();
      for (const auto& d : drives) {
        if ((!r.last_local_root.empty() && d.mount_path == r.last_local_root) ||
            (!r.drive_label.empty() && d.label == r.drive_label)) {
          root = d.mount_path;
          break;
        }
      }
      *out_local_root = root;
    } else if (!r.is_local && out_profile_id) {
      for (const auto& p : state_.settings.profiles) {
        if (TagStore::make_smb_source_key(p.host, p.share) == r.source_key) {
          *out_profile_id = p.id;
          break;
        }
      }
      if (out_profile_id->empty() && !r.share.empty()) {
        for (const auto& p : state_.settings.profiles) {
          if (lowercase_ascii(p.share) == lowercase_ascii(r.share)) {
            *out_profile_id = p.id;
            break;
          }
        }
      }
    }
    return;
  }

  if (viewing_favorites_) {
    int raw_idx = entry_index;
    if (static_cast<std::size_t>(entry_index) < filtered_to_unfiltered_.size()) {
      raw_idx = filtered_to_unfiltered_[static_cast<std::size_t>(entry_index)];
    }
    if (raw_idx < 0 || static_cast<std::size_t>(raw_idx) >= state_.settings.favorites.size()) return;
    const auto& f = state_.settings.favorites[static_cast<std::size_t>(raw_idx)];
    out_rel_path = clean_subpath(f.node_id);
    if (out_is_local) *out_is_local = f.is_local;
    if (f.is_local) {
      if (out_local_root) *out_local_root = f.local_root;
      auto drives = LocalSource::discover_drives();
      std::string vid = f.local_root;
      for (const auto& d : drives) {
        if (d.mount_path == f.local_root && !d.volume_id.empty()) {
          vid = d.volume_id;
          break;
        }
      }
      out_source_key = TagStore::make_local_source_key(vid);
    } else {
      if (out_profile_id) *out_profile_id = f.profile_id;
      for (const auto& p : state_.settings.profiles) {
        if (p.id == f.profile_id) {
          out_source_key = TagStore::make_smb_source_key(p.host, p.share);
          break;
        }
      }
    }
    return;
  }

  out_source_key = current_tag_source_key();
  out_rel_path = clean_subpath(n.id);
  if (out_is_local) *out_is_local = (active_kind_ == SourceKind::Local);
  if (active_kind_ == SourceKind::Local && out_local_root) *out_local_root = local_root_path_;
  if (active_kind_ == SourceKind::Smb && out_profile_id) *out_profile_id = active_profile_id_;
}

void AppUi::persist_tags_and_schedule_sync(const std::string& affected_source_key) {
  if (state_.tags_mutex && !state_.tags_path.empty()) {
    std::string bundle;
    {
      std::lock_guard<std::mutex> lock(*state_.tags_mutex);
      bundle = state_.tags.export_bundle_json();
    }
    (void)atomic_write_text_file(state_.tags_path, bundle);
  }

  // Sync affected or connected writable mounts asynchronously via worker_thread_.
  auto drives = LocalSource::discover_drives();
  for (const auto& d : drives) {
    if (!d.present || !d.allow_tag_sidecar) continue;
    std::string d_skey;
    if (state_.tags_mutex) {
      std::lock_guard<std::mutex> lock(*state_.tags_mutex);
      d_skey = state_.tags.resolve_or_register_source(
          TagStore::make_local_source_key(!d.volume_id.empty() ? d.volume_id : d.mount_path),
          true, "", "", d.label, d.mount_path);
    }
    if (affected_source_key.empty() || d_skey == affected_source_key) {
      schedule_local_sidecar_sync(d.mount_path, d_skey, false);
    }
  }
  for (const auto& kv : mounted_sources_) {
    if (!kv.second || kv.second->auth_state() != AuthState::Ready) continue;
    auto pit = std::find_if(state_.settings.profiles.begin(), state_.settings.profiles.end(),
                            [&](const SourceProfile& sp) { return sp.id == kv.first; });
    if (pit == state_.settings.profiles.end()) continue;
    std::string s_skey = TagStore::make_smb_source_key(pit->host, pit->share);
    if (affected_source_key.empty() || s_skey == affected_source_key) {
      schedule_smb_sidecar_sync(pit->id, kv.second, s_skey);
    }
  }
}

void AppUi::schedule_local_sidecar_sync(const std::string& mount_path,
                                        const std::string& source_key,
                                        bool write_local_only) {
  if (mount_path.empty() || source_key.empty()) return;
  enqueue_worker_task([this, mount_path, source_key, write_local_only]() {
    std::error_code ec;
    fs::path sidecar = fs::path(mount_path) / kTagSidecarFilename;
    bool local_changed = false;
    bool remote_needs_write = false;

    if (fs::exists(sidecar, ec)) {
      std::ifstream ifs(sidecar, std::ios::binary);
      if (ifs) {
        std::string body((std::istreambuf_iterator<char>(ifs)),
                         std::istreambuf_iterator<char>());
        if (state_.tags_mutex) {
          std::lock_guard<std::mutex> lock(*state_.tags_mutex);
          auto mres = state_.tags.merge_sidecar_json(source_key, body, &local_changed);
          if (mres.ok()) remote_needs_write = mres.value;
        }
      }
    } else {
      remote_needs_write = !write_local_only;
    }

    if (!write_local_only && remote_needs_write) {
      // Double-check drive is writable (never write to read-only mounts).
      bool allow_write = false;
      for (const auto& d : LocalSource::discover_drives()) {
        if (d.mount_path == mount_path) {
          allow_write = d.present && d.allow_tag_sidecar && !d.read_only;
          break;
        }
      }
      if (allow_write && state_.tags_mutex) {
        std::string payload;
        {
          std::lock_guard<std::mutex> lock(*state_.tags_mutex);
          payload = state_.tags.export_sidecar_json(source_key);
        }
        (void)atomic_write_text_file(sidecar.string(), payload);
      }
    }

    if (local_changed) {
      if (state_.tags_mutex && !state_.tags_path.empty()) {
        std::string bundle;
        {
          std::lock_guard<std::mutex> lock(*state_.tags_mutex);
          bundle = state_.tags.export_bundle_json();
        }
        (void)atomic_write_text_file(state_.tags_path, bundle);
      }
      post_ui_update([this]() {
        if (viewing_tags_) rebuild_tags_entries();
        else update_virtual_rows();
      });
    }
  });
}

void AppUi::schedule_smb_sidecar_sync(const std::string& profile_id,
                                      const std::shared_ptr<RemoteSource>& src,
                                      const std::string& source_key) {
  if (!src || profile_id.empty() || source_key.empty()) return;
  enqueue_worker_task([this, src, source_key]() {
    if (src->auth_state() != AuthState::Ready) return;
    std::error_code ec;
    auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    fs::path tmp_path = fs::temp_directory_path(ec) /
                        ("cb_tags_" + std::to_string(stamp) + ".tmp");
    if (ec) return;

    bool remote_exists = false;
    bool local_changed = false;
    bool remote_needs_write = false;

    Node sidecar_node{kTagSidecarFilename, kTagSidecarFilename, "", NodeKind::File};
    auto st = src->stat(sidecar_node);
    if (st.ok() && src->read_to_file(st.value.node, tmp_path.string(), st.value.node.size).ok()) {
      std::ifstream ifs(tmp_path, std::ios::binary);
      if (ifs) {
        remote_exists = true;
        std::string body((std::istreambuf_iterator<char>(ifs)),
                         std::istreambuf_iterator<char>());
        if (state_.tags_mutex) {
          std::lock_guard<std::mutex> lock(*state_.tags_mutex);
          auto mres = state_.tags.merge_sidecar_json(source_key, body, &local_changed);
          if (mres.ok()) remote_needs_write = mres.value;
        }
      }
      fs::remove(tmp_path, ec);
    } else {
      remote_needs_write = true;
    }

    if (remote_needs_write && state_.tags_mutex) {
      std::string payload;
      bool has_content = false;
      {
        std::lock_guard<std::mutex> lock(*state_.tags_mutex);
        payload = state_.tags.export_sidecar_json(source_key);
        auto it = state_.tags.sources().find(source_key);
        has_content = remote_exists || !state_.tags.catalog().empty() ||
                      (it != state_.tags.sources().end() && !it->second.entries.empty());
      }
      if (has_content && atomic_write_text_file(tmp_path.string(), payload).ok()) {
        Node root_dir{"", "", "", NodeKind::Root};
        (void)src->upload_from_file(root_dir, kTagSidecarFilename, tmp_path.string(), true);
        fs::remove(tmp_path, ec);
      }
    }

    if (local_changed) {
      if (state_.tags_mutex && !state_.tags_path.empty()) {
        std::string bundle;
        {
          std::lock_guard<std::mutex> lock(*state_.tags_mutex);
          bundle = state_.tags.export_bundle_json();
        }
        (void)atomic_write_text_file(state_.tags_path, bundle);
      }
      post_ui_update([this]() {
        if (viewing_tags_) rebuild_tags_entries();
        else update_virtual_rows();
      });
    }
  });
}

void AppUi::set_search_query(const std::string& q) {
  if (search_query_ == q) return;
  search_query_ = q;
  apply_browse_search_filter();
}

void AppUi::apply_browse_search_filter() {
  entries_.clear();
  filtered_to_unfiltered_.clear();

  if (viewing_tags_ && tags_active_tag_key_.empty()) {
    std::string q = search_query_;
    while (!q.empty() && (q.front() == ' ' || q.front() == '#')) q.erase(q.begin());
    std::string qlow = lowercase_ascii(q);
    for (int i = 0; i < static_cast<int>(unfiltered_entries_.size()); ++i) {
      const auto& n = unfiltered_entries_[static_cast<std::size_t>(i)];
      if (qlow.empty() || lowercase_ascii(n.name).find(qlow) != std::string::npos) {
        entries_.push_back(n);
        filtered_to_unfiltered_.push_back(i);
      }
    }
  } else {
    const std::string fallback_skey = current_tag_source_key();
    std::unique_lock<std::mutex> lock;
    if (state_.tags_mutex) lock = std::unique_lock<std::mutex>(*state_.tags_mutex);

    for (int i = 0; i < static_cast<int>(unfiltered_entries_.size()); ++i) {
      const auto& n = unfiltered_entries_[static_cast<std::size_t>(i)];
      std::string skey = fallback_skey;
      std::string rel = clean_subpath(n.id);
      if (viewing_tags_ && static_cast<std::size_t>(i) < tag_sample_refs_.size()) {
        skey = tag_sample_refs_[static_cast<std::size_t>(i)].source_key;
        rel = tag_sample_refs_[static_cast<std::size_t>(i)].rel_path;
      } else if (viewing_favorites_ && static_cast<std::size_t>(i) < state_.settings.favorites.size()) {
        const auto& f = state_.settings.favorites[static_cast<std::size_t>(i)];
        rel = clean_subpath(f.node_id);
        if (f.is_local) {
          skey = TagStore::make_local_source_key(f.local_root);
        } else {
          for (const auto& p : state_.settings.profiles) {
            if (p.id == f.profile_id) {
              skey = TagStore::make_smb_source_key(p.host, p.share);
              break;
            }
          }
        }
      }
      if (state_.tags.matches_search(skey, rel, n.name, search_query_)) {
        entries_.push_back(n);
        filtered_to_unfiltered_.push_back(i);
      }
    }
  }

  selected_index_ = -1;
  rebuild_file_list();
  update_back_button_state();
}

void AppUi::rebuild_tags_entries() {
  unfiltered_entries_.clear();
  visible_tag_folders_.clear();
  tag_sample_refs_.clear();

  if (state_.tags_mutex) {
    std::lock_guard<std::mutex> lock(*state_.tags_mutex);
    if (tags_active_tag_key_.empty()) {
      visible_tag_folders_ = state_.tags.list_all_tags();
      unfiltered_entries_.reserve(visible_tag_folders_.size());
      for (const auto& ts : visible_tag_folders_) {
        Node n;
        n.id = ts.key;
        n.name = ts.name;
        n.kind = NodeKind::Directory;
        n.size = ts.sample_count;
        unfiltered_entries_.push_back(std::move(n));
      }
    } else {
      tag_sample_refs_ = state_.tags.list_samples_for_tag(tags_active_tag_key_);
      unfiltered_entries_.reserve(tag_sample_refs_.size());
      for (const auto& r : tag_sample_refs_) {
        Node n;
        n.id = r.rel_path;
        n.name = r.name;
        n.kind = r.is_dir ? NodeKind::Directory : NodeKind::File;
        n.size = r.size;
        n.modified_unix = r.modified_unix;
        unfiltered_entries_.push_back(std::move(n));
      }
    }
  }
  apply_browse_search_filter();
}

void AppUi::select_tags_view() {
  save_current_browse_spot();
  persist_settings();
  nav_generation_.fetch_add(1);
  stop_preview_for_navigation();
  viewing_favorites_ = false;
  viewing_tags_ = true;
  tags_active_tag_key_.clear();
  tags_active_tag_name_.clear();
  current_source_label_ = "Tags";
  current_dir_id_.clear();
  set_screen(UiScreen::Browse);
  rebuild_tags_entries();
  update_top_bar();
  rebuild_breadcrumb_bar();
  update_sidebar_highlight();
}

void AppUi::open_tag_folder(const std::string& tag_key, const std::string& tag_name) {
  stop_preview_for_navigation();
  viewing_favorites_ = false;
  viewing_tags_ = true;
  tags_active_tag_key_ = tag_key;
  tags_active_tag_name_ = tag_name;
  current_dir_id_ = tag_name;
  rebuild_tags_entries();
  update_top_bar();
  rebuild_breadcrumb_bar();
  update_sidebar_highlight();
}

void AppUi::open_tagged_sample_entry(int idx, bool autoplay) {
  std::string skey, rel, prof_id, lroot;
  bool is_loc = false;
  sample_source_and_rel_for_entry(idx, skey, rel, &is_loc, &prof_id, &lroot);
  if (rel.empty()) return;

  if (autoplay && idx >= 0 && static_cast<std::size_t>(idx) < entries_.size() &&
      is_audio_node(entries_[static_cast<std::size_t>(idx)])) {
    if (is_loc && !lroot.empty()) {
      select_and_autoplay_row(idx, true, true);
      return;
    }
    if (!is_loc && !prof_id.empty() && mounted_sources_.count(prof_id) > 0) {
      select_and_autoplay_row(idx, true, true);
      return;
    }
  }

  // Fallback for folders or currently disconnected SMB mounts: jump directly to backing source.
  const bool is_dir = entries_[static_cast<std::size_t>(idx)].kind == NodeKind::Directory;
  if (is_dir) {
    pending_fav_dir_override_ = clean_subpath(rel);
    pending_fav_jump_node_id_.clear();
    pending_fav_autoplay_ = false;
  } else {
    auto slash = rel.find_last_of('/');
    pending_fav_dir_override_ = (slash == std::string::npos) ? std::string{} : rel.substr(0, slash);
    pending_fav_jump_node_id_ = rel;
    pending_fav_autoplay_ = autoplay && is_audio_node(entries_[static_cast<std::size_t>(idx)]);
  }
  has_pending_fav_dir_ = true;
  viewing_tags_ = false;
  tags_active_tag_key_.clear();
  tags_active_tag_name_.clear();
  if (is_loc && !lroot.empty()) {
    std::string lbl = "Local";
    for (const auto& d : LocalSource::discover_drives()) {
      if (d.mount_path == lroot) {
        lbl = "Local: " + d.label;
        break;
      }
    }
    set_screen(UiScreen::Browse);
    open_local_drive(lroot, lbl);
  } else if (!prof_id.empty()) {
    connect_profile_by_id(prof_id);
  }
}

void AppUi::show_tag_picker_for_entry(int entry_index) {
  if (entry_index < 0 || static_cast<std::size_t>(entry_index) >= entries_.size()) return;
  if (viewing_tags_ && tags_active_tag_key_.empty()) return;
  const Node& n = entries_[static_cast<std::size_t>(entry_index)];
  std::string skey, rel;
  sample_source_and_rel_for_entry(entry_index, skey, rel);
  if (skey.empty() || rel.empty()) return;

  tag_picker_source_key_ = skey;
  tag_picker_rel_path_ = rel;
  tag_picker_name_ = n.name;
  tag_picker_is_dir_ = (n.kind == NodeKind::Directory || n.kind == NodeKind::Root);
  tag_picker_size_ = n.size;
  tag_picker_mtime_ = n.modified_unix;

#if CRATEBRIDGE_HAVE_LVGL
  if (modal_tag_picker_title_) {
    std::string t = "Tags: " + n.name;
    lv_label_set_text(static_cast<lv_obj_t*>(modal_tag_picker_title_), t.c_str());
  }
  rebuild_tag_picker_modal_contents();
  if (modal_tag_picker_) {
    lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_tag_picker_), false);
    lv_obj_move_foreground(static_cast<lv_obj_t*>(modal_tag_picker_));
  }
#endif
}

void AppUi::hide_tag_picker_modal() {
#if CRATEBRIDGE_HAVE_LVGL
  if (modal_tag_picker_) {
    lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_tag_picker_), true);
  }
#endif
}

void AppUi::rebuild_tag_picker_modal_contents() {
#if CRATEBRIDGE_HAVE_LVGL
  if (!modal_tag_picker_list_) return;
  lv_obj_t* list = static_cast<lv_obj_t*>(modal_tag_picker_list_);
  lv_obj_clean(list);

  std::vector<TagSummary> all_tags;
  std::vector<std::string> active_on_sample;
  if (state_.tags_mutex) {
    std::lock_guard<std::mutex> lock(*state_.tags_mutex);
    all_tags = state_.tags.list_all_tags();
    active_on_sample = state_.tags.tags_for_sample(tag_picker_source_key_, tag_picker_rel_path_);
  }

  for (const auto& ts : all_tags) {
    bool is_on = std::any_of(active_on_sample.begin(), active_on_sample.end(),
                             [&](const std::string& t) {
                               return TagStore::normalize_tag_key(t) == ts.key;
                             });

    lv_obj_t* row = lv_obj_create(list);
    lv_obj_set_size(row, 512, 42);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(row, 0, 0);
    lv_obj_set_style_pad_all(row, 0, 0);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(row, 6, 0);
    lv_obj_set_scrollable(row, false);

    lv_obj_t* tog = make_btn(row, ts.name.c_str(), 380, 40, is_on ? kColAccent : kColBtn,
                             [](lv_event_t* e) {
      auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
      auto* data = static_cast<std::pair<std::string, std::string>*>(
          lv_obj_get_user_data(static_cast<lv_obj_t*>(lv_event_get_target(e))));
      if (!self || !data || !self->state_.tags_mutex) return;
      {
        std::lock_guard<std::mutex> lock(*self->state_.tags_mutex);
        (void)self->state_.tags.toggle_sample_tag(
            self->tag_picker_source_key_, self->tag_picker_rel_path_, data->second,
            self->tag_picker_name_, self->tag_picker_is_dir_,
            self->tag_picker_size_, self->tag_picker_mtime_);
      }
      self->persist_tags_and_schedule_sync(self->tag_picker_source_key_);
      self->rebuild_tag_picker_modal_contents();
      if (self->viewing_tags_) self->rebuild_tags_entries();
      else self->update_virtual_rows();
    }, this);
    lv_obj_set_user_data(tog, new std::pair<std::string, std::string>{ts.key, ts.name});
    lv_obj_add_event_cb(tog, [](lv_event_t* e) {
      delete static_cast<std::pair<std::string, std::string>*>(
          lv_obj_get_user_data(static_cast<lv_obj_t*>(lv_event_get_target(e))));
    }, LV_EVENT_DELETE, nullptr);

    lv_obj_t* rb = make_btn(row, "Ren", 58, 40, kColPanel, [](lv_event_t* e) {
      auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
      auto* data = static_cast<std::pair<std::string, std::string>*>(
          lv_obj_get_user_data(static_cast<lv_obj_t*>(lv_event_get_target(e))));
      if (self && data) self->show_tag_name_modal(true, data->first, data->second, false);
    }, this);
    lv_obj_set_user_data(rb, new std::pair<std::string, std::string>{ts.key, ts.name});
    lv_obj_add_event_cb(rb, [](lv_event_t* e) {
      delete static_cast<std::pair<std::string, std::string>*>(
          lv_obj_get_user_data(static_cast<lv_obj_t*>(lv_event_get_target(e))));
    }, LV_EVENT_DELETE, nullptr);

    lv_obj_t* db = make_btn(row, "Del", 58, 40, kColDanger, [](lv_event_t* e) {
      auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
      auto* data = static_cast<std::pair<std::string, std::string>*>(
          lv_obj_get_user_data(static_cast<lv_obj_t*>(lv_event_get_target(e))));
      if (self && data) self->show_tag_delete_confirm_modal(data->first, data->second);
    }, this);
    lv_obj_set_user_data(db, new std::pair<std::string, std::string>{ts.key, ts.name});
    lv_obj_add_event_cb(db, [](lv_event_t* e) {
      delete static_cast<std::pair<std::string, std::string>*>(
          lv_obj_get_user_data(static_cast<lv_obj_t*>(lv_event_get_target(e))));
    }, LV_EVENT_DELETE, nullptr);
  }
#endif
}

void AppUi::show_tag_name_modal(bool is_rename,
                                const std::string& old_key,
                                const std::string& initial_text,
                                bool assign_to_picker_target) {
  tag_name_modal_is_rename_ = is_rename;
  tag_name_modal_old_key_ = old_key;
  tag_name_modal_assign_to_picker_ = assign_to_picker_target;
#if CRATEBRIDGE_HAVE_LVGL
  if (!modal_tag_name_ || !modal_tag_name_ta_) return;
  if (modal_tag_name_title_) {
    lv_label_set_text(static_cast<lv_obj_t*>(modal_tag_name_title_),
                      is_rename ? "Rename Tag" : "New Tag");
  }
  lv_textarea_set_text(static_cast<lv_obj_t*>(modal_tag_name_ta_), initial_text.c_str());
  lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_tag_name_), false);
  lv_obj_move_foreground(static_cast<lv_obj_t*>(modal_tag_name_));
  show_keyboard_for(modal_tag_name_ta_, false);
#endif
}

void AppUi::hide_tag_name_modal() {
  hide_keyboard();
#if CRATEBRIDGE_HAVE_LVGL
  if (modal_tag_name_) {
    lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_tag_name_), true);
  }
#endif
}

void AppUi::apply_tag_name_modal() {
#if CRATEBRIDGE_HAVE_LVGL
  std::string raw = ta_text(modal_tag_name_ta_);
  std::string norm_name = TagStore::normalize_tag_display(raw);
  if (norm_name.empty()) {
    hide_tag_name_modal();
    return;
  }
  std::string affected_skey;
  if (state_.tags_mutex) {
    std::lock_guard<std::mutex> lock(*state_.tags_mutex);
    if (tag_name_modal_is_rename_) {
      Error e = state_.tags.rename_tag(tag_name_modal_old_key_, norm_name);
      if (e.ok() && viewing_tags_ && tags_active_tag_key_ == tag_name_modal_old_key_) {
        tags_active_tag_key_ = TagStore::normalize_tag_key(norm_name);
        tags_active_tag_name_ = norm_name;
        current_dir_id_ = norm_name;
      }
    } else {
      auto cr = state_.tags.create_tag(norm_name);
      if (cr.ok() && tag_name_modal_assign_to_picker_ &&
          !tag_picker_source_key_.empty() && !tag_picker_rel_path_.empty()) {
        (void)state_.tags.set_sample_tag(
            tag_picker_source_key_, tag_picker_rel_path_, cr.value, true,
            tag_picker_name_, tag_picker_is_dir_, tag_picker_size_, tag_picker_mtime_);
        affected_skey = tag_picker_source_key_;
      }
    }
  }
  hide_tag_name_modal();
  persist_tags_and_schedule_sync(affected_skey);
  if (modal_tag_picker_ && !lv_obj_is_hidden(static_cast<lv_obj_t*>(modal_tag_picker_))) {
    rebuild_tag_picker_modal_contents();
  }
  if (viewing_tags_) {
    rebuild_tags_entries();
    rebuild_breadcrumb_bar();
  } else {
    update_virtual_rows();
  }
#endif
}

void AppUi::show_tag_delete_confirm_modal(const std::string& tag_key,
                                          const std::string& tag_name) {
  tag_delete_pending_key_ = tag_key;
#if CRATEBRIDGE_HAVE_LVGL
  if (!modal_tag_del_confirm_) return;
  if (modal_tag_del_confirm_label_) {
    std::string msg = "Delete tag '" + tag_name + "'? Samples keep any favorites.";
    lv_label_set_text(static_cast<lv_obj_t*>(modal_tag_del_confirm_label_), msg.c_str());
  }
  lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_tag_del_confirm_), false);
  lv_obj_move_foreground(static_cast<lv_obj_t*>(modal_tag_del_confirm_));
#endif
}

void AppUi::hide_tag_delete_confirm_modal() {
#if CRATEBRIDGE_HAVE_LVGL
  if (modal_tag_del_confirm_) {
    lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_tag_del_confirm_), true);
  }
#endif
}

void AppUi::confirm_delete_tag() {
  if (!tag_delete_pending_key_.empty() && state_.tags_mutex) {
    {
      std::lock_guard<std::mutex> lock(*state_.tags_mutex);
      (void)state_.tags.delete_tag(tag_delete_pending_key_);
      if (viewing_tags_ && tags_active_tag_key_ == tag_delete_pending_key_) {
        tags_active_tag_key_.clear();
        tags_active_tag_name_.clear();
        current_dir_id_.clear();
      }
    }
    tag_delete_pending_key_.clear();
    persist_tags_and_schedule_sync();
  }
  hide_tag_delete_confirm_modal();
#if CRATEBRIDGE_HAVE_LVGL
  if (modal_tag_picker_ && !lv_obj_is_hidden(static_cast<lv_obj_t*>(modal_tag_picker_))) {
    rebuild_tag_picker_modal_contents();
  }
#endif
  if (viewing_tags_) {
    rebuild_tags_entries();
    rebuild_breadcrumb_bar();
    update_top_bar();
  } else {
    update_virtual_rows();
  }
}

void AppUi::show_copy_dest_modal() {
#if CRATEBRIDGE_HAVE_LVGL
  if (!modal_copy_dest_) return;
  copy_step_folders_ = false;
  copy_dest_cur_dir_.clear();
  copy_dest_subdirs_.clear();
  copy_list_gen_++;
  rebuild_copy_dest_modal_contents();
  lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_copy_dest_), false);
  lv_obj_move_foreground(static_cast<lv_obj_t*>(modal_copy_dest_));
#endif
}

void AppUi::rebuild_copy_dest_modal_contents() {
#if CRATEBRIDGE_HAVE_LVGL
  if (!modal_copy_dest_list_) return;
  lv_obj_t* list = static_cast<lv_obj_t*>(modal_copy_dest_list_);
  lv_obj_clean(list);

  if (modal_copy_back_btn_) {
    lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_copy_back_btn_), !copy_step_folders_);
  }
  if (modal_copy_here_btn_) {
    lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_copy_here_btn_), !copy_step_folders_);
    if (copy_step_folders_) {
      bool same_file = false;
      if (copy_dest_is_local_ && active_kind_ == SourceKind::Local &&
          copy_dest_root_id_ == local_root_path_) {
        std::string src_parent = clean_subpath(pending_copy_node_.parent_id);
        same_file = (src_parent == clean_subpath(copy_dest_cur_dir_));
      } else if (!copy_dest_is_local_ && active_kind_ == SourceKind::Smb &&
                 copy_dest_root_id_ == active_profile_id_) {
        std::string src_parent = clean_subpath(pending_copy_node_.parent_id);
        same_file = (src_parent == clean_subpath(copy_dest_cur_dir_));
      }
      bool can_copy = !copy_dest_read_only_ && !same_file;
      lv_obj_set_disabled(static_cast<lv_obj_t*>(modal_copy_here_btn_), !can_copy);
      lv_obj_set_style_opa(static_cast<lv_obj_t*>(modal_copy_here_btn_),
                           can_copy ? LV_OPA_COVER : LV_OPA_40, 0);
    }
  }
  if (modal_copy_path_) {
    std::string ptxt = "Select destination";
    if (copy_step_folders_) {
      ptxt = copy_dest_label_ + (copy_dest_cur_dir_.empty() ? " /" : (" / " + copy_dest_cur_dir_));
    }
    lv_label_set_text(static_cast<lv_obj_t*>(modal_copy_path_), ptxt.c_str());
  }

  if (!copy_step_folders_) {
    struct DestChoice {
      bool is_local;
      bool read_only;
      std::string root_id;
      std::string label;
      std::string start_dir;
    };
    auto add_dest = [&](const std::string& display, bool is_local, bool read_only,
                        const std::string& root_id, const std::string& label,
                        const std::string& start_dir) {
      lv_obj_t* b = make_btn(list, display.c_str(), 524, 44, kColCard, [](lv_event_t* e) {
        auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
        auto* target = static_cast<lv_obj_t*>(lv_event_get_target(e));
        auto* d = static_cast<DestChoice*>(lv_obj_get_user_data(target));
        if (!self || !d) return;
        self->copy_step_folders_ = true;
        self->copy_dest_is_local_ = d->is_local;
        self->copy_dest_read_only_ = d->read_only;
        self->copy_dest_root_id_ = d->root_id;
        self->copy_dest_label_ = d->label;
        self->copy_dest_cur_dir_ = d->start_dir;
        self->refresh_copy_dest_folders();
      }, this);
      lv_obj_t* lbl = lv_obj_get_child(b, 0);
      if (lbl) {
        lv_obj_set_width(lbl, 500);
        lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_LEFT, 0);
        lv_label_set_long_mode(lbl, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_align(lbl, LV_ALIGN_LEFT_MID, 4, 0);
      }
      lv_obj_set_user_data(b, new DestChoice{is_local, read_only, root_id, label, start_dir});
      lv_obj_add_event_cb(b, [](lv_event_t* e) {
        delete static_cast<DestChoice*>(
            lv_obj_get_user_data(static_cast<lv_obj_t*>(lv_event_get_target(e))));
      }, LV_EVENT_DELETE, nullptr);
    };

    auto drives = LocalSource::discover_drives();
    for (const auto& d : drives) {
      if (d.present && !d.read_only) {
        add_dest(std::string(LV_SYMBOL_DRIVE) + " " + d.label,
                 true, d.read_only, d.mount_path, d.label, "");
      }
    }
    for (const auto& kv : mounted_sources_) {
      if (!kv.second || kv.second->auth_state() != AuthState::Ready) continue;
      std::string disp = kv.first;
      std::string start_dir;
      auto pit = std::find_if(state_.settings.profiles.begin(), state_.settings.profiles.end(),
                              [&](const SourceProfile& sp) { return sp.id == kv.first; });
      if (pit != state_.settings.profiles.end()) {
        disp = format_profile_display(*pit);
        start_dir = clean_subpath(pit->subpath);
      }
      add_dest(std::string(LV_SYMBOL_HOME) + " " + disp, false, false, kv.first, disp, start_dir);
    }
    if (lv_obj_get_child_count(list) == 0) {
      make_lbl(list, "No writable destinations available.", kColMuted);
    }
    return;
  }

  // Step 2: show subdirectories inside selected destination.
  if (copy_dest_subdirs_.empty()) {
    make_lbl(list, "(no subfolders)", kColMuted);
    return;
  }
  for (const auto& dir : copy_dest_subdirs_) {
    lv_obj_t* b = make_btn(list, (std::string(LV_SYMBOL_DIRECTORY) + " " + dir.name).c_str(),
                           524, 42, kColCard, [](lv_event_t* e) {
      auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
      auto* target = static_cast<lv_obj_t*>(lv_event_get_target(e));
      auto* dir_id = static_cast<std::string*>(lv_obj_get_user_data(target));
      if (!self || !dir_id) return;
      self->copy_dest_cur_dir_ = clean_subpath(*dir_id);
      self->refresh_copy_dest_folders();
    }, this);
    lv_obj_t* lbl = lv_obj_get_child(b, 0);
    if (lbl) {
      lv_obj_set_width(lbl, 500);
      lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_LEFT, 0);
      lv_label_set_long_mode(lbl, LV_LABEL_LONG_MODE_DOTS);
      lv_obj_align(lbl, LV_ALIGN_LEFT_MID, 4, 0);
    }
    lv_obj_set_user_data(b, new std::string(dir.id));
    lv_obj_add_event_cb(b, [](lv_event_t* e) {
      delete static_cast<std::string*>(
          lv_obj_get_user_data(static_cast<lv_obj_t*>(lv_event_get_target(e))));
    }, LV_EVENT_DELETE, nullptr);
  }
#endif
}

void AppUi::refresh_copy_dest_folders() {
  const std::uint64_t gen = ++copy_list_gen_;
  copy_dest_subdirs_.clear();
  if (copy_dest_is_local_) {
    LocalSource ls(copy_dest_root_id_, copy_dest_label_);
    SourceProfile prof;
    prof.kind = SourceKind::Local;
    prof.share = copy_dest_root_id_;
    if (ls.connect(prof, {}).ok()) {
      auto lr = ls.list(Node{copy_dest_cur_dir_, copy_dest_cur_dir_, "", NodeKind::Directory},
                        ListOptions{false, 0, 500});
      if (lr.ok()) {
        for (auto& e : lr.value.entries) {
          if (e.kind == NodeKind::Directory || e.kind == NodeKind::Root) {
            copy_dest_subdirs_.push_back(std::move(e));
          }
        }
        sort_browser_entries(copy_dest_subdirs_);
      }
    }
    rebuild_copy_dest_modal_contents();
    return;
  }

  auto it = mounted_sources_.find(copy_dest_root_id_);
  if (it == mounted_sources_.end() || !it->second) {
    rebuild_copy_dest_modal_contents();
    return;
  }
  RemoteSource* dst_src = it->second.get();
  std::string cur = copy_dest_cur_dir_;
#if CRATEBRIDGE_HAVE_LVGL
  if (modal_copy_dest_list_) {
    lv_obj_clean(static_cast<lv_obj_t*>(modal_copy_dest_list_));
    make_lbl(static_cast<lv_obj_t*>(modal_copy_dest_list_), "Loading folders...", kColMuted);
  }
  if (modal_copy_path_) {
    std::string ptxt = copy_dest_label_ + (cur.empty() ? " /" : (" / " + cur));
    lv_label_set_text(static_cast<lv_obj_t*>(modal_copy_path_), ptxt.c_str());
  }
#endif
  enqueue_worker_task([this, dst_src, cur, gen]() {
    auto lr = dst_src->list(Node{cur, cur, "", NodeKind::Directory},
                            ListOptions{false, 0, 500});
    std::vector<Node> subdirs;
    if (lr.ok()) {
      for (auto& e : lr.value.entries) {
        if (e.kind == NodeKind::Directory || e.kind == NodeKind::Root) {
          subdirs.push_back(std::move(e));
        }
      }
      sort_browser_entries(subdirs);
    }
    post_ui_update([this, gen, subdirs = std::move(subdirs)]() mutable {
      if (gen != copy_list_gen_ || !copy_step_folders_) return;
      copy_dest_subdirs_ = std::move(subdirs);
      rebuild_copy_dest_modal_contents();
    });
  });
}

void AppUi::commit_copy_here() {
  if (!copy_step_folders_ || copy_dest_read_only_) return;
  bool is_local = copy_dest_is_local_;
  std::string dest_id = is_local
                            ? (copy_dest_cur_dir_.empty()
                                   ? copy_dest_root_id_
                                   : (fs::path(copy_dest_root_id_) / copy_dest_cur_dir_).string())
                            : copy_dest_root_id_;
  std::string dest_label = copy_dest_label_ +
                           (copy_dest_cur_dir_.empty() ? "" : (" / " + copy_dest_cur_dir_));
  std::string dest_sub = is_local ? std::string{} : copy_dest_cur_dir_;
  hide_copy_dest_modal();
  start_copy_to_destination(is_local, dest_id, dest_label, false, dest_sub);
}

void AppUi::hide_copy_dest_modal() {
  copy_list_gen_++;
  copy_step_folders_ = false;
#if CRATEBRIDGE_HAVE_LVGL
  if (modal_copy_dest_) {
    lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_copy_dest_), true);
  }
#endif
}

void AppUi::show_copy_overwrite_modal(const std::string& filename,
                                      const std::string& dest_label) {
  copy_overwrite_modal_visible_ = true;
#if CRATEBRIDGE_HAVE_LVGL
  if (modal_copy_overwrite_label_) {
    std::string txt = "Overwrite '" + filename + "' in " + dest_label + "?";
    lv_label_set_text(static_cast<lv_obj_t*>(modal_copy_overwrite_label_), txt.c_str());
  }
  if (modal_copy_overwrite_) {
    lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_copy_overwrite_), false);
    lv_obj_move_foreground(static_cast<lv_obj_t*>(modal_copy_overwrite_));
  }
#else
  (void)filename;
  (void)dest_label;
#endif
}

void AppUi::hide_copy_overwrite_modal() {
  copy_overwrite_modal_visible_ = false;
#if CRATEBRIDGE_HAVE_LVGL
  if (modal_copy_overwrite_) {
    lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_copy_overwrite_), true);
  }
#endif
}

void AppUi::request_exit() {
  if (has_active_or_queued_copies()) {
    show_exit_copy_guard_modal();
    return;
  }
  force_exit();
}

void AppUi::force_exit() {
  if (initialized_) {
    if (preview_vol_save_pending_ ||
        std::abs(state_.settings.preview_volume - preview_volume_) > 0.0001f) {
      state_.settings.preview_volume = preview_volume_;
      preview_vol_save_pending_ = false;
    }
    save_current_browse_spot();
    persist_settings();
  }
  if (overlay_mode_) hide_requested_ = true;
  else exit_requested_ = true;
}

void AppUi::show_exit_copy_guard_modal() {
#if CRATEBRIDGE_HAVE_LVGL
  if (!modal_exit_copy_guard_) return;
  if (modal_exit_copy_guard_label_) {
    int remaining = (copy_active_ ? 1 : 0) + static_cast<int>(copy_queue_.size());
    std::string msg = std::to_string(remaining) +
                      (remaining == 1 ? " copy is still active." : " copies are still active or queued.");
    if (!copy_active_name_.empty()) {
      msg += "\nActive: " + copy_active_name_;
    }
    lv_label_set_text(static_cast<lv_obj_t*>(modal_exit_copy_guard_label_), msg.c_str());
  }
  lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_exit_copy_guard_), false);
  lv_obj_move_foreground(static_cast<lv_obj_t*>(modal_exit_copy_guard_));
#endif
}

void AppUi::hide_exit_copy_guard_modal() {
#if CRATEBRIDGE_HAVE_LVGL
  if (modal_exit_copy_guard_) {
    lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_exit_copy_guard_), true);
  }
#endif
}

void AppUi::set_qlink_overlay_visible(bool visible) {
  const bool was_visible = qlink_overlay_visible_;
  qlink_overlay_visible_ = visible;
  if (!visible) {
    qlink_hide_due_ms_ = 0;
  }
#if CRATEBRIDGE_HAVE_LVGL
  if (visible != was_visible) {
    if (qlink_backdrop_) {
      lv_obj_set_hidden(static_cast<lv_obj_t*>(qlink_backdrop_), !visible);
      if (visible) lv_obj_move_foreground(static_cast<lv_obj_t*>(qlink_backdrop_));
    }
    if (qlink_overlay_) {
      lv_obj_set_hidden(static_cast<lv_obj_t*>(qlink_overlay_), !visible);
      if (visible) lv_obj_move_foreground(static_cast<lv_obj_t*>(qlink_overlay_));
    }
  }
#endif
  if (visible) update_qlink_overlay();
}

void AppUi::toggle_qlink_overlay() {
  set_qlink_overlay_visible(!qlink_overlay_visible_);
}

void AppUi::update_copy_status_ui() {
#if CRATEBRIDGE_HAVE_LVGL
  const bool show_bar = copy_active_ || !copy_queue_.empty();
  if (copy_progress_bar_) {
    lv_obj_t* bar = static_cast<lv_obj_t*>(copy_progress_bar_);
    lv_obj_set_hidden(bar, !show_bar);
    if (show_bar) {
      int pct = static_cast<int>(std::clamp(copy_active_ratio_, 0.0f, 1.0f) * 100.0f + 0.5f);
      lv_bar_set_value(bar, pct, LV_ANIM_OFF);
    }
  }
  if (copy_queue_label_) {
    lv_obj_t* ql = static_cast<lv_obj_t*>(copy_queue_label_);
    if (show_bar && copy_total_ > 0) {
      int current_idx = std::min(copy_total_, copy_done_ + copy_failed_ + 1);
      std::string txt = std::to_string(current_idx) + " of " + std::to_string(copy_total_);
      lv_label_set_text(ql, txt.c_str());
    } else {
      lv_label_set_text(ql, "");
    }
  }
#endif
}

void AppUi::update_back_button_state() {
#if CRATEBRIDGE_HAVE_LVGL
  if (tags_new_btn_) {
    lv_obj_set_hidden(static_cast<lv_obj_t*>(tags_new_btn_),
                      !(viewing_tags_ && tags_active_tag_key_.empty()));
  }
  if (!back_btn_) return;
  bool can_go_back = (!viewing_favorites_ && !viewing_tags_ &&
                      (current_browse_source() != nullptr) && !current_dir_id_.empty()) ||
                     (viewing_tags_ && !tags_active_tag_key_.empty());
  lv_obj_t* b = static_cast<lv_obj_t*>(back_btn_);
  lv_obj_set_disabled(b, !can_go_back);
  lv_obj_set_style_opa(b, can_go_back ? LV_OPA_COVER : LV_OPA_40, 0);
#endif
}

void AppUi::rebuild_sidebar_drives() {
#if CRATEBRIDGE_HAVE_LVGL
  if (!side_drives_box_) return;
  lv_obj_t* box = static_cast<lv_obj_t*>(side_drives_box_);
  lv_obj_clean(box);

  using DriveBtnPair = std::pair<std::string, std::string>;
  auto drives = LocalSource::discover_drives();
  for (const auto& d : drives) {
    if (!d.present) continue;
    const bool active = (active_screen_ == UiScreen::Browse && !viewing_favorites_ &&
                         active_kind_ == SourceKind::Local && local_root_path_ == d.mount_path);
    lv_obj_t* b = make_side_icon_btn(
        box, LV_SYMBOL_DRIVE, d.label.c_str(), 190, 52,
        active ? kColAccent : kColMuted,
        [](lv_event_t* e) {
          auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
          auto* target = static_cast<lv_obj_t*>(lv_event_get_target(e));
          auto* info = static_cast<DriveBtnPair*>(lv_obj_get_user_data(target));
          if (self && info) {
            self->set_screen(UiScreen::Browse);
            self->open_local_drive(info->first, info->second);
          }
        },
        this);
    lv_obj_set_user_data(b, new DriveBtnPair{d.mount_path, "Local: " + d.label});
    lv_obj_add_event_cb(b, [](lv_event_t* e) {
      delete static_cast<DriveBtnPair*>(
          lv_obj_get_user_data(static_cast<lv_obj_t*>(lv_event_get_target(e))));
    }, LV_EVENT_DELETE, nullptr);
  }
  update_sidebar_highlight();
#endif
}

void AppUi::rebuild_sidebar_mounts() {
#if CRATEBRIDGE_HAVE_LVGL
  if (!side_mounts_box_) return;
  lv_obj_t* box = static_cast<lv_obj_t*>(side_mounts_box_);
  lv_obj_clean(box);

  for (const auto& p : state_.settings.profiles) {
    if (p.kind != SourceKind::Smb) continue;
    std::string btn_txt = format_profile_sidebar(p);
    const bool is_conn = state_.health.is_profile_connected(p.id);
    lv_obj_t* b = make_side_icon_btn(
        box, LV_SYMBOL_HOME, btn_txt.c_str(), 190, 52,
        is_conn ? kColAccent : kColMuted,
        [](lv_event_t* e) {
          auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
          auto* target = static_cast<lv_obj_t*>(lv_event_get_target(e));
          auto* id = static_cast<std::string*>(lv_obj_get_user_data(target));
          if (self && id) self->select_mount_profile(*id);
        },
        this);
    lv_obj_set_user_data(b, new std::string(p.id));
    lv_obj_add_event_cb(b, [](lv_event_t* e) {
      delete static_cast<std::string*>(
          lv_obj_get_user_data(static_cast<lv_obj_t*>(lv_event_get_target(e))));
    }, LV_EVENT_DELETE, nullptr);
  }
  update_sidebar_highlight();
#endif
}

void AppUi::update_sidebar_highlight() {
#if CRATEBRIDGE_HAVE_LVGL
  auto style_btn = [](void* ptr, bool active) {
    if (!ptr) return;
    lv_obj_t* b = static_cast<lv_obj_t*>(ptr);
    lv_obj_set_style_bg_color(b, lv_color_hex(active ? kColSelBg : kColBtnHi), 0);
    lv_obj_set_style_bg_grad_color(b, lv_color_hex(active ? kColSelEnd : kColBtn), 0);
    lv_obj_set_style_bg_grad_dir(b, active ? LV_GRAD_DIR_HOR : LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_border_width(b, active ? 2 : 1, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(active ? kColAccent : kColBorder), 0);
  };
  const bool in_browse = (active_screen_ == UiScreen::Browse);
  style_btn(side_btn_favorites_, in_browse && viewing_favorites_);
  style_btn(side_btn_tags_, in_browse && viewing_tags_);
  if (side_btn_tags_) {
    lv_obj_t* ic = lv_obj_get_child(static_cast<lv_obj_t*>(side_btn_tags_), 0);
    if (ic) {
      lv_obj_set_style_text_color(ic, lv_color_hex((in_browse && viewing_tags_) ? kColAccent : kColMuted), 0);
    }
  }
  if (side_drives_box_) {
    lv_obj_t* box = static_cast<lv_obj_t*>(side_drives_box_);
    const std::uint32_t cnt = lv_obj_get_child_count(box);
    for (std::uint32_t i = 0; i < cnt; ++i) {
      lv_obj_t* b = lv_obj_get_child(box, static_cast<std::int32_t>(i));
      auto* data = static_cast<std::pair<std::string, std::string>*>(lv_obj_get_user_data(b));
      const bool active = in_browse && !viewing_favorites_ && !viewing_tags_ &&
                          active_kind_ == SourceKind::Local &&
                          data && data->first == local_root_path_;
      style_btn(b, active);
      lv_obj_t* ic = lv_obj_get_child(b, 0);
      if (ic) {
        lv_obj_set_style_text_color(ic, lv_color_hex(active ? kColAccent : kColMuted), 0);
      }
    }
  }
  if (side_mounts_box_) {
    lv_obj_t* box = static_cast<lv_obj_t*>(side_mounts_box_);
    const std::uint32_t cnt = lv_obj_get_child_count(box);
    for (std::uint32_t i = 0; i < cnt; ++i) {
      lv_obj_t* b = lv_obj_get_child(box, static_cast<std::int32_t>(i));
      auto* id = static_cast<std::string*>(lv_obj_get_user_data(b));
      const bool is_conn = (id && state_.health.is_profile_connected(*id));
      const bool active = in_browse && !viewing_favorites_ && !viewing_tags_ &&
                          active_kind_ == SourceKind::Smb &&
                          id && *id == active_profile_id_;
      style_btn(b, active);
      lv_obj_t* ic = lv_obj_get_child(b, 0);
      if (ic) {
        lv_obj_set_style_text_color(ic, lv_color_hex(is_conn ? kColAccent : kColMuted), 0);
      }
    }
  }
  style_btn(side_btn_mounts_, active_screen_ == UiScreen::MountsVault);
  style_btn(side_btn_web_, active_screen_ == UiScreen::WebCompanion);
  style_btn(side_btn_diag_, active_screen_ == UiScreen::Diagnostics);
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
  toggle(panel_mounts_, screen == UiScreen::MountsVault);
  toggle(panel_web_, screen == UiScreen::WebCompanion);
  toggle(panel_diag_, screen == UiScreen::Diagnostics);
#endif
  update_sidebar_highlight();
}

void AppUi::set_screen(UiScreen screen) {
  hide_keyboard();
  switch_center_panel(screen);
  if (screen == UiScreen::WebCompanion) refresh_web_page();
  if (screen == UiScreen::Diagnostics) refresh_diagnostics();
}

void AppUi::update_top_bar() {
  update_back_button_state();
}

void AppUi::update_transport_labels() {
#if CRATEBRIDGE_HAVE_LVGL
  const bool warp_on = state_.settings.warp.bpm_warp_enabled;
  const bool low_conf =
      warp_on && svc_.player && svc_.player->has_loaded_audio() &&
      svc_.player->sample_info().bpm_source != ValueSource::ManualOverride &&
      (svc_.player->sample_info().bpm <= 0.0 ||
       svc_.player->sample_info().bpm_confidence < kLowConfidenceThreshold);
  const int warp_on_i = warp_on ? 1 : 0;
  const int low_conf_i = low_conf ? 1 : 0;

  if (warp_on_i != last_ui_warp_on_ || low_conf_i != last_ui_low_conf_) {
    last_ui_warp_on_ = warp_on_i;
    last_ui_low_conf_ = low_conf_i;
    if (warp_btn_) {
      std::uint32_t bg = kColBtn;
      std::uint32_t border = kColBorder;
      if (warp_on) {
        bg = low_conf ? kColWarn : kColAccent;
        border = low_conf ? 0xFBBF24 : 0xFB486E;
      }
      lv_obj_t* b = static_cast<lv_obj_t*>(warp_btn_);
      lv_obj_set_style_bg_color(b, lv_color_hex(bg), 0);
      lv_obj_set_style_bg_grad_dir(b, LV_GRAD_DIR_NONE, 0);
      lv_obj_set_style_border_color(b, lv_color_hex(border), 0);
    }
    if (bpm_arc_) {
      lv_obj_t* a = static_cast<lv_obj_t*>(bpm_arc_);
      lv_obj_set_disabled(a, !warp_on);
      lv_obj_set_style_opa(a, warp_on ? LV_OPA_COVER : LV_OPA_40, 0);
    }
    if (pitch_arc_) {
      lv_obj_t* a = static_cast<lv_obj_t*>(pitch_arc_);
      lv_obj_set_disabled(a, !warp_on);
      lv_obj_set_style_opa(a, warp_on ? LV_OPA_COVER : LV_OPA_40, 0);
    }
  }
  const int bpm_i = static_cast<int>(std::clamp(state_.settings.warp.target_bpm, 40.0, 220.0) + 0.5);
  if (bpm_i != last_ui_bpm_) {
    last_ui_bpm_ = bpm_i;
    if (bpm_arc_) {
      lv_arc_set_value(static_cast<lv_obj_t*>(bpm_arc_), bpm_i);
    }
    if (bpm_label_) {
      char buf[16];
      std::snprintf(buf, sizeof(buf), "%d", bpm_i);
      lv_label_set_text(static_cast<lv_obj_t*>(bpm_label_), buf);
    }
  }
  const int pitch_i = std::clamp(pitch_override_semitones_, -12, 12);
  if (pitch_i != last_ui_pitch_) {
    last_ui_pitch_ = pitch_i;
    if (pitch_arc_) {
      lv_arc_set_value(static_cast<lv_obj_t*>(pitch_arc_), pitch_i);
    }
    if (pitch_label_) {
      char buf[16];
      std::snprintf(buf, sizeof(buf), "%+d", pitch_i);
      lv_label_set_text(static_cast<lv_obj_t*>(pitch_label_), buf);
    }
  }
  const int vol_pct = static_cast<int>(std::clamp(preview_volume_, 0.0f, 1.0f) * 100.0f + 0.5f);
  if (vol_pct != last_ui_vol_pct_) {
    last_ui_vol_pct_ = vol_pct;
    if (vol_arc_) {
      lv_arc_set_value(static_cast<lv_obj_t*>(vol_arc_), vol_pct);
    }
    if (vol_label_) {
      char buf[16];
      std::snprintf(buf, sizeof(buf), "%d%%", vol_pct);
      lv_label_set_text(static_cast<lv_obj_t*>(vol_label_), buf);
    }
  }
  const int loop_i = state_.settings.preview_loop ? 1 : 0;
  if (loop_i != last_ui_loop_) {
    last_ui_loop_ = loop_i;
    if (loop_btn_) {
      lv_obj_t* b = static_cast<lv_obj_t*>(loop_btn_);
      const bool loop_on = state_.settings.preview_loop;
      lv_obj_set_style_bg_color(b, lv_color_hex(loop_on ? kColAccent : kColBtn), 0);
      lv_obj_set_style_bg_grad_dir(b, LV_GRAD_DIR_NONE, 0);
      lv_obj_set_style_border_color(b, lv_color_hex(loop_on ? 0xFB486E : kColBorder), 0);
    }
  }
  const int key_state_code = (warp_on ? 2 : 0) + ((warp_on && state_.settings.warp.pitch_warp_enabled) ? 1 : 0);
  if (key_state_code != last_ui_key_warp_) {
    last_ui_key_warp_ = key_state_code;
    const bool key_on = warp_on && state_.settings.warp.pitch_warp_enabled;
    if (key_btn_) {
      lv_obj_t* b = static_cast<lv_obj_t*>(key_btn_);
      lv_obj_set_disabled(b, !warp_on);
      lv_obj_set_style_opa(b, warp_on ? LV_OPA_COVER : LV_OPA_40, 0);
      lv_obj_set_style_bg_color(b, lv_color_hex(key_on ? kColAccent : kColBtn), 0);
      lv_obj_set_style_bg_grad_dir(b, LV_GRAD_DIR_NONE, 0);
      lv_obj_set_style_border_color(b, lv_color_hex(key_on ? 0xFB486E : kColBorder), 0);
    }
  }
  const std::string det_key = detected_key_readout();
  if (det_key != last_ui_detected_key_) {
    last_ui_detected_key_ = det_key;
    if (detected_key_label_) {
      lv_obj_t* dl = static_cast<lv_obj_t*>(detected_key_label_);
      lv_label_set_text(dl, det_key.c_str());
      lv_obj_set_style_text_color(
          dl, lv_color_hex(det_key == "--" ? kColMuted : kColText), 0);
    }
  }
  const bool active = preview_loading_ || playback_starting_ ||
                      (svc_.player && svc_.player->is_playing());
  const int active_i = active ? 1 : 0;
  if (active_i != last_ui_playing_) {
    last_ui_playing_ = active_i;
    if (play_btn_label_) {
      lv_label_set_text(static_cast<lv_obj_t*>(play_btn_label_), active ? "Stop" : "Play");
    }
    if (play_btn_) {
      lv_obj_t* b = static_cast<lv_obj_t*>(play_btn_);
      lv_obj_set_style_bg_color(b, lv_color_hex(active ? kColAccentHi : kColPlayHi), 0);
      lv_obj_set_style_bg_grad_color(b, lv_color_hex(active ? kColAccent : kColPlay), 0);
      lv_obj_set_style_bg_grad_dir(b, LV_GRAD_DIR_VER, 0);
      lv_obj_set_style_border_color(b, lv_color_hex(active ? 0xFB486E : kColPlayBorder), 0);
    }
  }
#endif
  update_qlink_overlay();
}

void AppUi::update_qlink_overlay() {
#if CRATEBRIDGE_HAVE_LVGL
  if (!qlink_overlay_ || !qlink_overlay_visible_) return;
  const bool warp_on = state_.settings.warp.bpm_warp_enabled;
  const int warp_on_i = warp_on ? 1 : 0;
  float live_seek = seek_ratio_;
  if (!pending_seek_apply_ && ui_clock_ms_ >= last_seek_settle_until_ms_ &&
      svc_.player && svc_.player->is_playing() &&
      svc_.player->metadata().duration_sec > 0.0) {
    live_seek = static_cast<float>(std::clamp(svc_.player->position_ratio(), 0.0, 1.0));
  }
  const int seek_pct = static_cast<int>(live_seek * 100.0f + 0.5f);
  if (seek_pct != last_ql_seek_pct_) {
    last_ql_seek_pct_ = seek_pct;
    if (qlink_seek_arc_) {
      lv_arc_set_value(static_cast<lv_obj_t*>(qlink_seek_arc_), seek_pct);
    }
    if (qlink_seek_val_) {
      char buf[16];
      std::snprintf(buf, sizeof(buf), "%d%%", seek_pct);
      lv_label_set_text(static_cast<lv_obj_t*>(qlink_seek_val_), buf);
    }
  }
  if (warp_on_i != last_ql_warp_on_) {
    last_ql_warp_on_ = warp_on_i;
    if (qlink_bpm_arc_) {
      lv_obj_t* a = static_cast<lv_obj_t*>(qlink_bpm_arc_);
      lv_obj_set_disabled(a, !warp_on);
      lv_obj_set_style_opa(a, warp_on ? LV_OPA_COVER : LV_OPA_40, 0);
    }
    if (qlink_bpm_val_) {
      lv_obj_set_style_opa(static_cast<lv_obj_t*>(qlink_bpm_val_),
                           warp_on ? LV_OPA_COVER : LV_OPA_40, 0);
    }
    if (qlink_pitch_arc_) {
      lv_obj_t* a = static_cast<lv_obj_t*>(qlink_pitch_arc_);
      lv_obj_set_disabled(a, !warp_on);
      lv_obj_set_style_opa(a, warp_on ? LV_OPA_COVER : LV_OPA_40, 0);
    }
    if (qlink_pitch_val_) {
      lv_obj_set_style_opa(static_cast<lv_obj_t*>(qlink_pitch_val_),
                           warp_on ? LV_OPA_COVER : LV_OPA_40, 0);
    }
  }
  const int bpm_i = static_cast<int>(std::clamp(state_.settings.warp.target_bpm, 40.0, 220.0) + 0.5);
  if (bpm_i != last_ql_bpm_) {
    last_ql_bpm_ = bpm_i;
    if (qlink_bpm_arc_) {
      lv_arc_set_value(static_cast<lv_obj_t*>(qlink_bpm_arc_), bpm_i);
    }
    if (qlink_bpm_val_) {
      char buf[16];
      std::snprintf(buf, sizeof(buf), "%d", bpm_i);
      lv_label_set_text(static_cast<lv_obj_t*>(qlink_bpm_val_), buf);
    }
  }
  const int pitch_i = std::clamp(pitch_override_semitones_, -12, 12);
  if (pitch_i != last_ql_pitch_) {
    last_ql_pitch_ = pitch_i;
    if (qlink_pitch_arc_) {
      lv_arc_set_value(static_cast<lv_obj_t*>(qlink_pitch_arc_), pitch_i);
    }
    if (qlink_pitch_val_) {
      char buf[16];
      std::snprintf(buf, sizeof(buf), "%+d st", pitch_i);
      lv_label_set_text(static_cast<lv_obj_t*>(qlink_pitch_val_), buf);
    }
  }
  const int vol_pct = static_cast<int>(std::clamp(preview_volume_, 0.0f, 1.0f) * 100.0f + 0.5f);
  if (vol_pct != last_ql_vol_pct_) {
    last_ql_vol_pct_ = vol_pct;
    if (qlink_vol_arc_) {
      lv_arc_set_value(static_cast<lv_obj_t*>(qlink_vol_arc_), vol_pct);
    }
    if (qlink_vol_val_) {
      char buf[16];
      std::snprintf(buf, sizeof(buf), "%d%%", vol_pct);
      lv_label_set_text(static_cast<lv_obj_t*>(qlink_vol_val_), buf);
    }
  }
#endif
}

void AppUi::open_bpm_dialog() {
#if CRATEBRIDGE_HAVE_LVGL
  if (!modal_bpm_ || !modal_bpm_ta_) return;
  char buf[24];
  const double bpm = state_.settings.warp.target_bpm;
  if (std::abs(bpm - std::round(bpm)) < 0.005) {
    std::snprintf(buf, sizeof(buf), "%.0f", bpm);
  } else {
    std::snprintf(buf, sizeof(buf), "%.2f", bpm);
    std::size_t n = std::strlen(buf);
    while (n > 0 && buf[n - 1] == '0') buf[--n] = '\0';
    if (n > 0 && buf[n - 1] == '.') buf[--n] = '\0';
  }
  lv_textarea_set_text(static_cast<lv_obj_t*>(modal_bpm_ta_), buf);
  lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_bpm_), false);
  lv_obj_move_foreground(static_cast<lv_obj_t*>(modal_bpm_));
  show_keyboard_for(modal_bpm_ta_, true);
#endif
}

void AppUi::close_bpm_dialog() {
  hide_keyboard();
#if CRATEBRIDGE_HAVE_LVGL
  if (modal_bpm_) {
    lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_bpm_), true);
  }
#endif
}

void AppUi::apply_bpm_dialog() {
#if CRATEBRIDGE_HAVE_LVGL
  std::string txt = ta_text(modal_bpm_ta_);
  double val = std::atof(txt.c_str());
  if (val >= 40.0 && val <= 220.0) {
    state_.settings.warp.target_bpm = val;
    on_live_warp_param_changed(false);
  }
#endif
  close_bpm_dialog();
}

void AppUi::init_virtual_row_pool() {
#if CRATEBRIDGE_HAVE_LVGL
  if (!file_list_) return;
  lv_obj_t* list = static_cast<lv_obj_t*>(file_list_);
  lv_obj_clean(list);
  row_pool_.clear();
  file_list_spacer_ = nullptr;

  lv_obj_t* spacer = lv_obj_create(list);
  lv_obj_set_size(spacer, lv_pct(100), 10);
  lv_obj_set_pos(spacer, 0, 0);
  lv_obj_set_style_bg_opa(spacer, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(spacer, 0, 0);
  lv_obj_set_style_pad_all(spacer, 0, 0);
  lv_obj_set_scrollable(spacer, false);
  file_list_spacer_ = spacer;

  row_pool_.reserve(kPoolRows);
  for (int slot_i = 0; slot_i < kPoolRows; ++slot_i) {
    RowSlot s;
    lv_obj_t* btn = lv_button_create(spacer);
    lv_obj_set_size(btn, lv_pct(100), kRowHCompact);
    lv_obj_set_style_radius(btn, 5, 0);
    lv_obj_set_style_shadow_width(btn, 0, 0);
    lv_obj_set_style_border_width(btn, 1, 0);
    lv_obj_set_style_border_color(btn, lv_color_hex(kColBorder), 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x161618), 0);
    lv_obj_set_style_bg_grad_color(btn, lv_color_hex(0x121214), 0);
    lv_obj_set_style_bg_grad_dir(btn, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(kColPressed), LV_STATE_PRESSED);
    lv_obj_set_style_bg_grad_dir(btn, LV_GRAD_DIR_NONE, LV_STATE_PRESSED);
    lv_obj_set_style_pad_hor(btn, 12, 0);
    lv_obj_set_style_pad_ver(btn, 4, 0);
    lv_obj_set_hidden(btn, true);
    lv_obj_set_user_data(btn, reinterpret_cast<void*>(static_cast<std::uintptr_t>(slot_i)));
    lv_obj_add_event_cb(btn, [](lv_event_t* e) {
      auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
      auto* target = static_cast<lv_obj_t*>(lv_event_get_target(e));
      int si = static_cast<int>(reinterpret_cast<std::uintptr_t>(lv_obj_get_user_data(target)));
      if (!self || si < 0 || static_cast<std::size_t>(si) >= self->row_pool_.size()) return;
      int idx = self->row_pool_[static_cast<std::size_t>(si)].bound_index;
      if (idx < 0 || static_cast<std::size_t>(idx) >= self->entries_.size()) return;

      bool dbl = (self->last_tap_index_ == static_cast<std::uint32_t>(idx) &&
                  (self->ui_clock_ms_ - self->last_tap_tick_ms_) < 450u);
      self->last_tap_index_ = static_cast<std::uint32_t>(idx);
      self->last_tap_tick_ms_ = self->ui_clock_ms_;

      const Node& n = self->entries_[static_cast<std::size_t>(idx)];
      if (self->viewing_favorites_) {
        self->open_favorite_entry(idx);
        return;
      }
      if (self->viewing_tags_ && self->tags_active_tag_key_.empty()) {
        const bool was_sel = (self->selected_index_ == idx);
        self->selected_index_ = idx;
        self->compute_row_layout();
        self->update_virtual_rows();
        if (dbl || was_sel) {
          self->open_tag_folder(n.id, n.name);
        }
        return;
      }
      if (self->viewing_tags_ && !self->tags_active_tag_key_.empty()) {
        const bool was_sel = (self->selected_index_ == idx);
        if (!is_audio_node(n)) {
          self->selected_index_ = idx;
          self->compute_row_layout();
          self->update_virtual_rows();
          if (dbl) self->open_tagged_sample_entry(idx, false);
        } else if (!was_sel || dbl) {
          self->open_tagged_sample_entry(idx, true);
        }
        return;
      }
      if (is_audio_node(n)) {
        // Unified rule: tapping any unselected audio row selects, dims old row, and auto-plays.
        const bool was_sel = (self->selected_index_ == idx);
        if (!was_sel) {
          self->select_and_autoplay_row(idx, true, true);
        } else if (dbl) {
          self->select_and_autoplay_row(idx, true, true);
        }
      } else {
        self->selected_index_ = idx;
        self->compute_row_layout();
        self->update_virtual_rows();
        if (dbl && (n.kind == NodeKind::Directory || n.kind == NodeKind::Root)) {
          self->open_selected();
        }
      }
    }, LV_EVENT_CLICKED, this);

    lv_obj_t* ic = make_lbl(btn, LV_SYMBOL_FILE, kColMuted);
    lv_obj_set_style_text_font(ic, &lv_font_montserrat_18, 0);
    lv_obj_align(ic, LV_ALIGN_TOP_LEFT, 2, 6);

    lv_obj_t* nl = make_lbl(btn, "", kColText);
    lv_obj_set_style_text_font(nl, &lv_font_montserrat_18, 0);
    lv_obj_set_size(nl, 456, 24);
    lv_label_set_long_mode(nl, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_align(nl, LV_ALIGN_TOP_LEFT, 34, 6);

    lv_obj_t* tlbl = make_lbl(btn, "", kColMuted);
    lv_obj_set_style_text_font(tlbl, &lv_font_montserrat_14, 0);
    lv_obj_set_size(tlbl, 224, 20);
    lv_label_set_long_mode(tlbl, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_align(tlbl, LV_TEXT_ALIGN_LEFT, 0);
    lv_obj_align(tlbl, LV_ALIGN_TOP_LEFT, 498, 7);

    lv_obj_t* ml = make_lbl(btn, "", kColMuted);
    lv_obj_set_style_text_font(ml, &lv_font_montserrat_16, 0);
    lv_obj_align(ml, LV_ALIGN_TOP_RIGHT, -70, 6);

    lv_obj_t* tag_b = make_btn(btn, "#", 30, 30, kColBtn, [](lv_event_t* e) {
      auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
      auto* tb = static_cast<lv_obj_t*>(lv_event_get_target(e));
      int si = static_cast<int>(reinterpret_cast<std::uintptr_t>(lv_obj_get_user_data(tb)));
      if (!self || si < 0 || static_cast<std::size_t>(si) >= self->row_pool_.size()) return;
      int idx = self->row_pool_[static_cast<std::size_t>(si)].bound_index;
      if (idx >= 0) self->show_tag_picker_for_entry(idx);
    }, this);
    lv_obj_align(tag_b, LV_ALIGN_TOP_RIGHT, -34, 2);
    lv_obj_set_user_data(tag_b, reinterpret_cast<void*>(static_cast<std::uintptr_t>(slot_i)));
    lv_obj_set_hidden(tag_b, true);

    lv_obj_t* ren_b = make_btn(btn, "Ren", 50, 30, kColBtn, [](lv_event_t* e) {
      auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
      auto* rb = static_cast<lv_obj_t*>(lv_event_get_target(e));
      int si = static_cast<int>(reinterpret_cast<std::uintptr_t>(lv_obj_get_user_data(rb)));
      if (!self || si < 0 || static_cast<std::size_t>(si) >= self->row_pool_.size()) return;
      int idx = self->row_pool_[static_cast<std::size_t>(si)].bound_index;
      if (idx >= 0 && static_cast<std::size_t>(idx) < self->entries_.size()) {
        const Node& n = self->entries_[static_cast<std::size_t>(idx)];
        self->show_tag_name_modal(true, n.id, n.name, false);
      }
    }, this);
    lv_obj_align(ren_b, LV_ALIGN_TOP_RIGHT, -58, 2);
    lv_obj_set_user_data(ren_b, reinterpret_cast<void*>(static_cast<std::uintptr_t>(slot_i)));
    lv_obj_set_hidden(ren_b, true);

    lv_obj_t* del_b = make_btn(btn, "Del", 50, 30, kColDanger, [](lv_event_t* e) {
      auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
      auto* db = static_cast<lv_obj_t*>(lv_event_get_target(e));
      int si = static_cast<int>(reinterpret_cast<std::uintptr_t>(lv_obj_get_user_data(db)));
      if (!self || si < 0 || static_cast<std::size_t>(si) >= self->row_pool_.size()) return;
      int idx = self->row_pool_[static_cast<std::size_t>(si)].bound_index;
      if (idx >= 0 && static_cast<std::size_t>(idx) < self->entries_.size()) {
        const Node& n = self->entries_[static_cast<std::size_t>(idx)];
        self->show_tag_delete_confirm_modal(n.id, n.name);
      }
    }, this);
    lv_obj_align(del_b, LV_ALIGN_TOP_RIGHT, -4, 2);
    lv_obj_set_user_data(del_b, reinterpret_cast<void*>(static_cast<std::uintptr_t>(slot_i)));
    lv_obj_set_hidden(del_b, true);

    // Compact vector 5-point favorite star button (zero font glyphs).
    lv_obj_t* star_b = lv_button_create(btn);
    lv_obj_set_size(star_b, 34, 34);
    lv_obj_set_style_bg_opa(star_b, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(star_b, 0, 0);
    lv_obj_set_style_shadow_width(star_b, 0, 0);
    lv_obj_set_style_pad_all(star_b, 2, 0);
    lv_obj_align(star_b, LV_ALIGN_TOP_RIGHT, 4, 0);
    lv_obj_set_user_data(star_b, reinterpret_cast<void*>(static_cast<std::uintptr_t>(slot_i)));
    lv_obj_add_event_cb(star_b, [](lv_event_t* e) {
      auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
      auto* sb = static_cast<lv_obj_t*>(lv_event_get_target(e));
      int si = static_cast<int>(reinterpret_cast<std::uintptr_t>(lv_obj_get_user_data(sb)));
      if (!self || si < 0 || static_cast<std::size_t>(si) >= self->row_pool_.size()) return;
      int idx = self->row_pool_[static_cast<std::size_t>(si)].bound_index;
      if (idx < 0 || static_cast<std::size_t>(idx) >= self->entries_.size()) return;
      lv_layer_t* layer = lv_event_get_layer(e);
      if (!layer) return;
      lv_area_t area;
      lv_obj_get_coords(sb, &area);
      const Node& entry_node = self->entries_[static_cast<std::size_t>(idx)];
      bool fav = false;
      if (self->viewing_favorites_) {
        fav = true;
      } else if (self->viewing_tags_ && !self->tags_active_tag_key_.empty()) {
        std::string tskey, trel, prof_id, lroot;
        bool is_loc = false;
        self->sample_source_and_rel_for_entry(idx, tskey, trel, &is_loc, &prof_id, &lroot);
        std::string fskey = is_loc ? ("local:" + lroot) : ("smb:" + prof_id);
        for (const auto& f : self->state_.settings.favorites) {
          if (f.source_key == fskey && f.node_id == entry_node.id) {
            fav = true;
            break;
          }
        }
      } else {
        fav = self->is_entry_favorited(entry_node);
      }
      draw_vector_star(layer, area, fav, fav ? kColAccent : kColMuted);
    }, LV_EVENT_DRAW_MAIN, this);
    lv_obj_add_event_cb(star_b, [](lv_event_t* e) {
      auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
      auto* sb = static_cast<lv_obj_t*>(lv_event_get_target(e));
      int si = static_cast<int>(reinterpret_cast<std::uintptr_t>(lv_obj_get_user_data(sb)));
      if (!self || si < 0 || static_cast<std::size_t>(si) >= self->row_pool_.size()) return;
      int idx = self->row_pool_[static_cast<std::size_t>(si)].bound_index;
      if (idx >= 0) self->toggle_favorite_for_entry(idx);
    }, LV_EVENT_CLICKED, this);

    // Custom LV_EVENT_DRAW_MAIN waveform strip (zero child objects, zero lv_canvas RAM).
    lv_obj_t* wf = lv_obj_create(btn);
    lv_obj_set_size(wf, lv_pct(100), kWaveStripH);
    lv_obj_align(wf, LV_ALIGN_BOTTOM_LEFT, 0, -2);
    lv_obj_set_style_bg_color(wf, lv_color_hex(kColBg), 0);
    lv_obj_set_style_border_width(wf, 1, 0);
    lv_obj_set_style_border_color(wf, lv_color_hex(kColBorder), 0);
    lv_obj_set_style_radius(wf, 3, 0);
    lv_obj_set_style_pad_all(wf, 0, 0);
    lv_obj_set_scrollable(wf, false);
    lv_obj_set_gesture_bubble(wf, true);
    lv_obj_set_scroll_chain_ver(wf, true);
    lv_obj_set_hidden(wf, true);
    lv_obj_set_user_data(wf, reinterpret_cast<void*>(static_cast<std::uintptr_t>(slot_i)));

    lv_obj_add_event_cb(wf, [](lv_event_t* e) {
      auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
      auto* strip = static_cast<lv_obj_t*>(lv_event_get_target(e));
      int si = static_cast<int>(reinterpret_cast<std::uintptr_t>(lv_obj_get_user_data(strip)));
      if (!self || si < 0 || static_cast<std::size_t>(si) >= self->row_pool_.size()) return;
      const RowSlot& slot = self->row_pool_[static_cast<std::size_t>(si)];
      if (slot.bound_index < 0 || static_cast<std::size_t>(slot.bound_index) >= self->entries_.size()) return;
      const Node& n = self->entries_[static_cast<std::size_t>(slot.bound_index)];

      lv_layer_t* layer = lv_event_get_layer(e);
      if (!layer) return;
      lv_area_t area;
      lv_obj_get_coords(strip, &area);
      const int w = area.x2 - area.x1 - 4;
      const int h = area.y2 - area.y1 - 4;
      if (w <= 4 || h <= 4) return;
      const int mid_y = area.y1 + 2 + h / 2;

      lv_draw_fill_dsc_t fd;
      lv_draw_fill_dsc_init(&fd);

      // Center guide line.
      fd.color = lv_color_hex(kColBorder);
      fd.opa = LV_OPA_COVER;
      lv_area_t cl{area.x1 + 2, mid_y, area.x2 - 2, mid_y};
      lv_draw_fill(layer, &fd, &cl);

      std::string ck = AppUi::make_peak_cache_key(self->current_source_cache_key(), n);
      PeakCacheEntry entry;
      bool found = false;
      {
        std::lock_guard<std::mutex> lock(self->peak_mutex_);
        auto it = self->peak_cache_.find(ck);
        if (it != self->peak_cache_.end()) {
          entry = it->second;
          found = true;
        }
      }

      const bool is_sel = (slot.bound_index == self->selected_index_);
      const bool is_loaded = (self->svc_.player && self->svc_.player->loaded_node_id() == n.id);
      const auto* peaks_ptr = (found && entry.loaded && !entry.peaks.empty())
                                  ? &entry.peaks
                                  : (is_loaded && !self->svc_.player->waveform().empty()
                                         ? &self->svc_.player->waveform()
                                         : nullptr);

      if (peaks_ptr && !peaks_ptr->empty()) {
        const auto& peaks = *peaks_ptr;
        const int bars = std::min<int>(static_cast<int>(peaks.size()), std::max(1, w / 4));
        const int half_h = h / 2;
        fd.color = lv_color_hex((is_sel || is_loaded) ? kColAccent : 0x8A253A);
        for (int b = 0; b < bars; ++b) {
          std::size_t p_idx = (static_cast<std::size_t>(b) * peaks.size()) / static_cast<std::size_t>(bars);
          float amp = std::max(std::abs(peaks[p_idx].min_val), std::abs(peaks[p_idx].max_val));
          int bh = std::clamp(static_cast<int>(amp * static_cast<float>(half_h)), 1, half_h);
          int x1 = area.x1 + 2 + (b * w) / bars;
          int x2 = std::min(area.x2 - 2, x1 + 2);
          lv_area_t ba{x1, mid_y - bh, x2, mid_y + bh};
          lv_draw_fill(layer, &fd, &ba);
        }
      } else if (found && entry.progress > 0.0f && !entry.failed) {
        int pw = static_cast<int>(std::clamp(entry.progress, 0.0f, 1.0f) * static_cast<float>(w));
        fd.color = lv_color_hex(kColAccent);
        fd.opa = LV_OPA_50;
        lv_area_t pa{area.x1 + 2, mid_y - 2, area.x1 + 2 + pw, mid_y + 2};
        lv_draw_fill(layer, &fd, &pa);
        fd.opa = LV_OPA_COVER;
      }

      // Live playhead on loaded/playing row.
      if (is_loaded && self->svc_.player && self->svc_.player->metadata().duration_sec > 0.0) {
        double ratio = self->svc_.player->position_ratio();
        int px = area.x1 + 2 + static_cast<int>(ratio * static_cast<double>(w));
        fd.color = lv_color_hex(kColText);
        lv_area_t ph{px, area.y1 + 1, std::min(area.x2 - 1, px + 2), area.y2 - 1};
        lv_draw_fill(layer, &fd, &ph);
      }
    }, LV_EVENT_DRAW_MAIN, this);

    // Waveform gesture discrimination:
    //  - Vertical drag -> let parent file_list_ scroll naturally.
    //  - Horizontal drag on selected row's waveform -> scrub playhead (no encoder focus steal).
    //  - Clean tap -> select + auto-play if unselected, else seek playhead.
    auto wf_touch_cb = [](lv_event_t* e) {
      auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
      auto* strip = static_cast<lv_obj_t*>(lv_event_get_target(e));
      if (!self || !strip) return;
      int si = static_cast<int>(reinterpret_cast<std::uintptr_t>(lv_obj_get_user_data(strip)));
      if (si < 0 || static_cast<std::size_t>(si) >= self->row_pool_.size()) return;
      const RowSlot& slot = self->row_pool_[static_cast<std::size_t>(si)];
      if (slot.bound_index < 0) return;
      lv_indev_t* indev = lv_event_get_indev(e);
      if (!indev) return;
      lv_point_t pt;
      lv_indev_get_point(indev, &pt);
      const lv_event_code_t code = lv_event_get_code(e);

      if (code == LV_EVENT_PRESSED) {
        self->wf_press_slot_ = si;
        self->wf_press_x_ = pt.x;
        self->wf_press_y_ = pt.y;
        self->wf_drag_decided_ = false;
        self->wf_is_horiz_seek_ = false;
        lv_obj_set_scroll_chain_ver(strip, true);
        return;
      }
      if (self->wf_press_slot_ != si) return;

      const int dx = pt.x - self->wf_press_x_;
      const int dy = pt.y - self->wf_press_y_;
      if (code == LV_EVENT_PRESSING) {
        if (!self->wf_drag_decided_) {
          if (std::abs(dy) > 10 && std::abs(dy) > std::abs(dx)) {
            self->wf_drag_decided_ = true;
            self->wf_is_horiz_seek_ = false;
            lv_obj_set_scroll_chain_ver(strip, true);
            return;
          }
          if (std::abs(dx) > 10 && std::abs(dx) > std::abs(dy) &&
              slot.bound_index == self->selected_index_) {
            self->wf_drag_decided_ = true;
            self->wf_is_horiz_seek_ = true;
            lv_obj_set_scroll_chain_ver(strip, false);
          }
        }
        if (self->wf_is_horiz_seek_) {
          lv_area_t area;
          lv_obj_get_coords(strip, &area);
          int w = area.x2 - area.x1;
          if (w > 0) {
            float ratio = std::clamp(static_cast<float>(pt.x - area.x1) / static_cast<float>(w), 0.0f, 1.0f);
            self->handle_waveform_seek_ratio(slot.bound_index, ratio);
          }
        }
        return;
      }
      if (code == LV_EVENT_RELEASED) {
        lv_obj_set_scroll_chain_ver(strip, true);
        if (!self->wf_drag_decided_ && std::abs(dx) <= 10 && std::abs(dy) <= 10) {
          if (slot.bound_index != self->selected_index_) {
            self->select_and_autoplay_row(slot.bound_index, true, true);
          } else {
            lv_area_t area;
            lv_obj_get_coords(strip, &area);
            int w = area.x2 - area.x1;
            if (w > 0) {
              float ratio = std::clamp(static_cast<float>(pt.x - area.x1) / static_cast<float>(w), 0.0f, 1.0f);
              self->handle_waveform_seek_ratio(slot.bound_index, ratio);
            }
          }
        }
        self->wf_press_slot_ = -1;
        self->wf_drag_decided_ = false;
        self->wf_is_horiz_seek_ = false;
      }
    };
    lv_obj_add_event_cb(wf, wf_touch_cb, LV_EVENT_PRESSED, this);
    lv_obj_add_event_cb(wf, wf_touch_cb, LV_EVENT_PRESSING, this);
    lv_obj_add_event_cb(wf, wf_touch_cb, LV_EVENT_RELEASED, this);

    s.btn = btn;
    s.icon = ic;
    s.name = nl;
    s.tags_lbl = tlbl;
    s.meta = ml;
    s.tag_btn = tag_b;
    s.tag_ren_btn = ren_b;
    s.tag_del_btn = del_b;
    s.star_btn = star_b;
    s.wave_strip = wf;
    row_pool_.push_back(std::move(s));
  }
#endif
}

void AppUi::compute_row_layout() {
  row_offsets_.clear();
  row_heights_.clear();
  row_offsets_.reserve(entries_.size());
  row_heights_.reserve(entries_.size());
  int y = 0;
  for (std::size_t i = 0; i < entries_.size(); ++i) {
    const Node& n = entries_[i];
    const bool is_tag_root = (viewing_tags_ && tags_active_tag_key_.empty());
    int h = (!viewing_favorites_ && !is_tag_root && is_audio_node(n)) ? kRowHAudio : kRowHCompact;
    row_offsets_.push_back(y);
    row_heights_.push_back(h);
    y += h + kRowGap;
  }
  total_list_height_ = std::max(10, y);
#if CRATEBRIDGE_HAVE_LVGL
  if (file_list_spacer_) {
    lv_obj_set_height(static_cast<lv_obj_t*>(file_list_spacer_), total_list_height_);
  }
#endif
}

void AppUi::update_virtual_rows() {
#if CRATEBRIDGE_HAVE_LVGL
  if (!file_list_ || grid_view_) return;
  if (row_pool_.empty()) init_virtual_row_pool();
  if (row_offsets_.size() != entries_.size()) compute_row_layout();

  lv_obj_t* list = static_cast<lv_obj_t*>(file_list_);
  const int scroll_y = std::max(0, static_cast<int>(lv_obj_get_scroll_y(list)));
  const int view_h = std::max(300, static_cast<int>(lv_obj_get_height(list)));

  int first = 0;
  if (!row_offsets_.empty()) {
    auto it = std::upper_bound(row_offsets_.begin(), row_offsets_.end(), scroll_y);
    first = static_cast<int>(it - row_offsets_.begin()) - 1;
    first = std::clamp(first, 0, static_cast<int>(entries_.size()) - 1);
  }

  const bool is_playing_any = (svc_.player && svc_.player->is_playing());
  const std::string skey = current_source_cache_key();
  int last_vis = first;

  for (std::size_t si = 0; si < row_pool_.size(); ++si) {
    RowSlot& slot = row_pool_[si];
    int idx = first + static_cast<int>(si);
    if (idx < 0 || static_cast<std::size_t>(idx) >= entries_.size() ||
        (si > 0 && row_offsets_[static_cast<std::size_t>(idx)] > scroll_y + view_h + 120)) {
      slot.bound_index = -1;
      slot.bound_node_id.clear();
      lv_obj_set_hidden(static_cast<lv_obj_t*>(slot.btn), true);
      continue;
    }
    last_vis = idx;
    const Node& n = entries_[static_cast<std::size_t>(idx)];
    const bool is_tag_root = (viewing_tags_ && tags_active_tag_key_.empty());
    const bool is_sel = (idx == selected_index_);
    const bool is_dir = (n.kind == NodeKind::Directory || n.kind == NodeKind::Root);
    const bool is_aud = !viewing_favorites_ && !is_tag_root && is_audio_node(n);
    const bool is_playing_here = is_playing_any && svc_.player &&
                                 svc_.player->loaded_node_id() == n.id;
    const int rh = row_heights_[static_cast<std::size_t>(idx)];
    const int ry = row_offsets_[static_cast<std::size_t>(idx)];

    lv_obj_t* btn = static_cast<lv_obj_t*>(slot.btn);
    lv_obj_set_pos(btn, 0, ry);
    lv_obj_set_size(btn, lv_pct(100), rh);
    lv_obj_set_hidden(btn, false);
    lv_obj_set_style_border_width(btn, is_sel ? 2 : 1, 0);
    lv_obj_set_style_border_color(btn, lv_color_hex(is_sel ? kColAccent : kColBorder), 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(is_sel ? kColSelBg : 0x161618), 0);
    lv_obj_set_style_bg_grad_color(btn, lv_color_hex(is_sel ? kColSelEnd : 0x121214), 0);
    lv_obj_set_style_bg_grad_dir(btn, is_sel ? LV_GRAD_DIR_HOR : LV_GRAD_DIR_VER, 0);

    const std::uint32_t icon_col = is_tag_root ? kColAccent : (is_dir ? kColFolder : (is_aud ? kColAccent : kColMuted));
    lv_label_set_text(static_cast<lv_obj_t*>(slot.icon), is_tag_root ? "#" : node_symbol(n, is_playing_here));
    lv_obj_set_style_text_color(static_cast<lv_obj_t*>(slot.icon), lv_color_hex(icon_col), 0);
    lv_label_set_text(static_cast<lv_obj_t*>(slot.name), n.name.c_str());

    std::string inline_tags;
    std::string meta;
    std::string row_skey = skey;
    if (is_tag_root) {
      meta = std::to_string(n.size) + (n.size == 1 ? " sample" : " samples");
    } else {
      std::string tskey, trel, prof_id, lroot;
      bool is_loc = false;
      sample_source_and_rel_for_entry(idx, tskey, trel, &is_loc, &prof_id, &lroot);
      if (viewing_tags_ && !tags_active_tag_key_.empty()) {
        row_skey = is_loc ? ("local:" + lroot) : ("smb:" + prof_id);
      }
      if (!tskey.empty() && !trel.empty() && state_.tags_mutex) {
        std::lock_guard<std::mutex> lock(*state_.tags_mutex);
        inline_tags = state_.tags.format_tags_inline(tskey, trel);
      }
      meta = node_type_tag(n);
      if (n.kind == NodeKind::File && n.size > 0) meta += " | " + format_size(n.size);
      if (is_aud && !row_skey.empty()) {
        std::string ck = make_peak_cache_key(row_skey, n);
        std::lock_guard<std::mutex> lock(peak_mutex_);
        auto it = peak_cache_.find(ck);
        if (it != peak_cache_.end() && it->second.loaded) {
          std::string am = format_audio_meta_short(it->second.meta);
          if (!am.empty()) meta = am + " | " + meta;
        }
      }
    }
    if (slot.tags_lbl) {
      lv_label_set_text(static_cast<lv_obj_t*>(slot.tags_lbl), inline_tags.c_str());
    }
    if (slot.meta) {
      lv_obj_t* ml = static_cast<lv_obj_t*>(slot.meta);
      lv_obj_align(ml, LV_ALIGN_TOP_RIGHT, (is_tag_root && is_sel) ? -116 : -70, 6);
      lv_label_set_text(ml, meta.c_str());
    }

    if (slot.star_btn) {
      lv_obj_set_hidden(static_cast<lv_obj_t*>(slot.star_btn), is_tag_root);
      if (!is_tag_root) lv_obj_invalidate(static_cast<lv_obj_t*>(slot.star_btn));
    }
    if (slot.tag_btn) {
      lv_obj_set_hidden(static_cast<lv_obj_t*>(slot.tag_btn), is_tag_root || !is_sel);
    }
    if (slot.tag_ren_btn) {
      lv_obj_set_hidden(static_cast<lv_obj_t*>(slot.tag_ren_btn), !(is_tag_root && is_sel));
    }
    if (slot.tag_del_btn) {
      lv_obj_set_hidden(static_cast<lv_obj_t*>(slot.tag_del_btn), !(is_tag_root && is_sel));
    }

    lv_obj_set_hidden(static_cast<lv_obj_t*>(slot.wave_strip), !is_aud);
    if (is_aud) {
      lv_obj_invalidate(static_cast<lv_obj_t*>(slot.wave_strip));
    }
    slot.bound_index = idx;
    slot.bound_node_id = n.id;
  }

  if (!viewing_favorites_ && !viewing_tags_ &&
      (first != last_first_visible_ || last_vis != last_last_visible_)) {
    last_first_visible_ = first;
    last_last_visible_ = last_vis;
    enqueue_background_peaks_for_visible(first, last_vis);
  } else if (viewing_tags_ && !tags_active_tag_key_.empty() &&
             (first != last_first_visible_ || last_vis != last_last_visible_)) {
    last_first_visible_ = first;
    last_last_visible_ = last_vis;
    enqueue_background_peaks_for_visible(first, last_vis);
  }
#endif
}

void AppUi::invalidate_waveform_for_node(const std::string& node_id) {
#if CRATEBRIDGE_HAVE_LVGL
  if (node_id.empty()) return;
  const std::string skey = current_source_cache_key();
  for (auto& slot : row_pool_) {
    if (slot.bound_index >= 0 && slot.bound_node_id == node_id &&
        static_cast<std::size_t>(slot.bound_index) < entries_.size()) {
      const Node& n = entries_[static_cast<std::size_t>(slot.bound_index)];
      if (is_audio_node(n) && slot.meta) {
        std::string meta = node_type_tag(n);
        if (n.size > 0) meta += " | " + format_size(n.size);
        std::string ck = make_peak_cache_key(skey, n);
        std::lock_guard<std::mutex> lock(peak_mutex_);
        auto it = peak_cache_.find(ck);
        if (it != peak_cache_.end() && it->second.loaded) {
          std::string am = format_audio_meta_short(it->second.meta);
          if (!am.empty()) meta = am + " | " + meta;
        }
        lv_label_set_text(static_cast<lv_obj_t*>(slot.meta), meta.c_str());
      }
      if (slot.wave_strip) {
        lv_obj_invalidate(static_cast<lv_obj_t*>(slot.wave_strip));
      }
      if (slot.icon && svc_.player) {
        bool here = svc_.player->is_playing() && svc_.player->loaded_node_id() == node_id;
        lv_label_set_text(static_cast<lv_obj_t*>(slot.icon), node_symbol(n, here));
      }
      break;
    }
  }
#else
  (void)node_id;
#endif
}

void AppUi::invalidate_waveform_strip_only(const std::string& node_id) {
#if CRATEBRIDGE_HAVE_LVGL
  if (node_id.empty()) return;
  for (auto& slot : row_pool_) {
    if (slot.bound_index >= 0 && slot.bound_node_id == node_id) {
      if (slot.wave_strip) {
        lv_obj_invalidate(static_cast<lv_obj_t*>(slot.wave_strip));
      }
      break;
    }
  }
#else
  (void)node_id;
#endif
}

void AppUi::select_and_autoplay_row(int idx, bool immediate_play, bool from_zero) {
  if (idx < 0 || static_cast<std::size_t>(idx) >= entries_.size()) return;
  const std::string prev_loaded = loaded_waveform_node_id_;
  const int prev_sel = selected_index_;
  const bool changed_row = (idx != prev_sel);

  // Stop previous playback and clear stale playhead immediately when changing rows.
  if (changed_row || from_zero) {
    stop_audio_playback();
    preview_loading_ = false;
    loaded_waveform_node_id_.clear();
    last_playhead_px_ = -1;
    if (svc_.player) svc_.player->clear_loaded_node();
    if (!prev_loaded.empty()) invalidate_waveform_for_node(prev_loaded);
  }

  selected_index_ = idx;
  compute_row_layout();
  update_file_selection_visuals();

  const Node& n = entries_[static_cast<std::size_t>(idx)];
  if (!is_audio_node(n)) {
    autoplay_pending_ = false;
    update_transport_labels();
    return;
  }

  // Refresh BPM/Pitch readout from cached sample metadata if available.
  {
    std::string ck = make_peak_cache_key(current_source_cache_key(), n);
    std::lock_guard<std::mutex> lock(peak_mutex_);
    auto it = peak_cache_.find(ck);
    if (it != peak_cache_.end() && it->second.loaded) {
      if (it->second.meta.has_bpm_tag && it->second.meta.bpm_tag > 0.0) {
        state_.settings.warp.target_bpm = std::clamp(it->second.meta.bpm_tag, 40.0, 220.0);
      }
    }
  }
  pitch_override_semitones_ = 0;
  qlink_pitch_accum_ = 0;
  update_transport_labels();

  if (immediate_play) {
    autoplay_pending_ = false;
    trigger_preview_play_stop();
  } else {
    autoplay_pending_ = true;
    autoplay_index_ = idx;
    autoplay_due_ms_ = ui_clock_ms_ + 200u;
  }
}

void AppUi::trigger_encoder_click() {
  if (selected_index_ < 0 || static_cast<std::size_t>(selected_index_) >= entries_.size()) {
    return;
  }
  const Node& n = entries_[static_cast<std::size_t>(selected_index_)];
  if (viewing_tags_ && tags_active_tag_key_.empty()) {
    open_tag_folder(n.id, n.name);
    return;
  }
  if (!is_audio_node(n)) {
    open_selected();
    return;
  }
  // Single-click toggles Stop / Resume from stopped playhead position.
  if (preview_loading_ || playback_starting_ || (svc_.player && svc_.player->is_playing())) {
    stop_audio_playback();
    preview_loading_ = false;
    update_transport_labels();
    invalidate_waveform_for_node(loaded_waveform_node_id_);
  } else if (svc_.player && svc_.player->loaded_node_id() == n.id &&
             svc_.player->has_loaded_audio()) {
    start_audio_playback(last_stopped_ratio_);
    update_transport_labels();
    invalidate_waveform_for_node(n.id);
  } else {
    last_stopped_ratio_ = 0.0;
    seek_ratio_ = 0.0f;
    trigger_preview_play_stop();
  }
}

void AppUi::handle_waveform_seek_ratio(int entry_index, float ratio) {
  if (entry_index < 0 || static_cast<std::size_t>(entry_index) >= entries_.size()) return;
  const Node& n = entries_[static_cast<std::size_t>(entry_index)];
  if (!is_audio_node(n)) return;
  // Never steal encoder focus when scrubbing a waveform!
  seek_ratio_ = std::clamp(ratio, 0.0f, 1.0f);
  last_stopped_ratio_ = static_cast<double>(seek_ratio_);
  if (svc_.player && svc_.player->loaded_node_id() == n.id &&
      svc_.player->metadata().duration_sec > 0.0) {
    svc_.player->seek(static_cast<double>(seek_ratio_) * svc_.player->metadata().duration_sec);
    invalidate_waveform_for_node(n.id);
  }
}

void AppUi::rebuild_breadcrumb_bar() {
#if CRATEBRIDGE_HAVE_LVGL
  if (!browse_breadcrumb_bar_) return;
  lv_obj_t* bar = static_cast<lv_obj_t*>(browse_breadcrumb_bar_);
  lv_obj_clean(bar);

  lv_obj_t* root_btn = lv_button_create(bar);
  lv_obj_set_size(root_btn, LV_SIZE_CONTENT, 28);
  lv_obj_set_style_bg_color(root_btn, lv_color_hex(kColCard), 0);
  lv_obj_set_style_border_width(root_btn, 0, 0);
  lv_obj_set_style_radius(root_btn, 3, 0);
  lv_obj_set_style_pad_hor(root_btn, 8, 0);
  lv_obj_t* rlbl = make_lbl(root_btn, (LV_SYMBOL_HOME " " + current_source_label_).c_str(), kColAccent);
  lv_obj_center(rlbl);
  lv_obj_add_event_cb(root_btn, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    if (self->viewing_tags_) self->select_tags_view();
    else if (!self->viewing_favorites_) self->navigate_to_dir("");
  }, LV_EVENT_CLICKED, this);

  if (viewing_favorites_ || (viewing_tags_ && tags_active_tag_key_.empty()) || current_dir_id_.empty()) {
    lv_obj_update_layout(bar);
    lv_obj_scroll_to_x(bar, LV_COORD_MAX, LV_ANIM_OFF);
    return;
  }

  std::string accum;
  std::size_t start = 0;
  while (start < current_dir_id_.size()) {
    std::size_t slash = current_dir_id_.find('/', start);
    std::string seg = (slash == std::string::npos)
                          ? current_dir_id_.substr(start)
                          : current_dir_id_.substr(start, slash - start);
    if (!seg.empty()) {
      accum = accum.empty() ? seg : (accum + "/" + seg);
      make_lbl(bar, "/", kColMuted);
      lv_obj_t* sb = lv_button_create(bar);
      lv_obj_set_size(sb, LV_SIZE_CONTENT, 28);
      lv_obj_set_style_bg_color(sb, lv_color_hex(kColCard), 0);
      lv_obj_set_style_border_width(sb, 0, 0);
      lv_obj_set_style_radius(sb, 3, 0);
      lv_obj_set_style_pad_hor(sb, 8, 0);
      lv_obj_t* sl = make_lbl(sb, seg.c_str(), kColText);
      lv_obj_center(sl);
      auto* path_copy = new std::string(accum);
      lv_obj_set_user_data(sb, path_copy);
      lv_obj_add_event_cb(sb, [](lv_event_t* e) {
        auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
        auto* target = static_cast<lv_obj_t*>(lv_event_get_target(e));
        auto* dir = static_cast<std::string*>(lv_obj_get_user_data(target));
        if (self && dir) self->navigate_to_dir(*dir);
      }, LV_EVENT_CLICKED, this);
      lv_obj_add_event_cb(sb, [](lv_event_t* e) {
        auto* target = static_cast<lv_obj_t*>(lv_event_get_target(e));
        delete static_cast<std::string*>(lv_obj_get_user_data(target));
      }, LV_EVENT_DELETE, nullptr);
    }
    if (slash == std::string::npos) break;
    start = slash + 1;
  }
  lv_obj_update_layout(bar);
  lv_obj_scroll_to_x(bar, LV_COORD_MAX, LV_ANIM_OFF);
#endif
}

void AppUi::rebuild_file_list() {
#if CRATEBRIDGE_HAVE_LVGL
  if (!file_list_) return;
  lv_obj_t* list = static_cast<lv_obj_t*>(file_list_);

  if (!grid_view_) {
    lv_obj_set_layout(list, LV_LAYOUT_NONE);
    if (!file_list_spacer_ || row_pool_.empty()) {
      init_virtual_row_pool();
    }
    last_first_visible_ = -1;
    last_last_visible_ = -1;
    compute_row_layout();
    update_virtual_rows();
    return;
  }

  // Grid mode fallback (compact cards without inline waveforms).
  row_pool_.clear();
  file_list_spacer_ = nullptr;
  lv_obj_clean(list);
  lv_obj_set_flex_flow(list, LV_FLEX_FLOW_ROW_WRAP);

  const bool is_playing_any = (svc_.player && svc_.player->is_playing());
  for (std::size_t i = 0; i < entries_.size(); ++i) {
    const Node& n = entries_[i];
    const bool is_sel = (static_cast<int>(i) == selected_index_);
    const bool is_dir = (n.kind == NodeKind::Directory || n.kind == NodeKind::Root);
    const std::uint32_t icon_col = is_dir ? kColFolder
                                          : (is_audio_node(n) ? kColAccent : kColMuted);

    lv_obj_t* btn = lv_button_create(list);
    lv_obj_set_size(btn, 186, 92);
    lv_obj_set_style_radius(btn, 5, 0);
    lv_obj_set_style_shadow_width(btn, 0, 0);
    lv_obj_set_style_border_width(btn, is_sel ? 2 : 1, 0);
    lv_obj_set_style_border_color(btn, lv_color_hex(is_sel ? kColAccent : kColBorder), 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(is_sel ? kColSelBg : 0x161618), 0);
    lv_obj_set_style_bg_grad_color(btn, lv_color_hex(is_sel ? kColSelEnd : 0x121214), 0);
    lv_obj_set_style_bg_grad_dir(btn, is_sel ? LV_GRAD_DIR_HOR : LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_pad_hor(btn, 12, 0);
    lv_obj_set_style_pad_ver(btn, 6, 0);

    std::string meta = node_type_tag(n);
    if (n.kind == NodeKind::File && n.size > 0) meta += " | " + format_size(n.size);
    std::string inline_tags;
    if (!(viewing_tags_ && tags_active_tag_key_.empty())) {
      std::string tskey, trel;
      sample_source_and_rel_for_entry(static_cast<int>(i), tskey, trel);
      if (!tskey.empty() && !trel.empty() && state_.tags_mutex) {
        std::lock_guard<std::mutex> lock(*state_.tags_mutex);
        inline_tags = state_.tags.format_tags_inline(tskey, trel);
      }
    }

    lv_obj_t* ic = make_lbl(btn, node_symbol(n, is_sel && is_playing_any), icon_col);
    lv_obj_set_style_text_font(ic, &lv_font_montserrat_20, 0);
    lv_obj_align(ic, LV_ALIGN_TOP_LEFT, 0, 0);

    lv_obj_t* ml = make_lbl(btn, meta.c_str(), kColMuted);
    lv_obj_align(ml, LV_ALIGN_TOP_RIGHT, 0, 2);

    if (!inline_tags.empty()) {
      lv_obj_t* gtl = make_lbl(btn, inline_tags.c_str(), kColMuted);
      lv_obj_set_style_text_font(gtl, &lv_font_montserrat_14, 0);
      lv_obj_set_size(gtl, 162, 18);
      lv_label_set_long_mode(gtl, LV_LABEL_LONG_MODE_DOTS);
      lv_obj_align(gtl, LV_ALIGN_TOP_LEFT, 0, 28);
    }

    lv_obj_t* nl = make_lbl(btn, n.name.c_str(), kColText);
    lv_obj_set_style_text_font(nl, &lv_font_montserrat_16, 0);
    lv_obj_set_size(nl, 162, 22);
    lv_label_set_long_mode(nl, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_align(nl, LV_ALIGN_BOTTOM_LEFT, 0, -2);

    lv_obj_set_user_data(btn, reinterpret_cast<void*>(static_cast<std::uintptr_t>(i)));
    lv_obj_add_event_cb(btn, [](lv_event_t* e) {
      auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
      auto* target = static_cast<lv_obj_t*>(lv_event_get_target(e));
      std::size_t idx = static_cast<std::size_t>(
          reinterpret_cast<std::uintptr_t>(lv_obj_get_user_data(target)));
      bool dbl = (self->last_tap_index_ == idx &&
                  (self->ui_clock_ms_ - self->last_tap_tick_ms_) < 450u);
      self->last_tap_index_ = static_cast<std::uint32_t>(idx);
      self->last_tap_tick_ms_ = self->ui_clock_ms_;
      self->selected_index_ = static_cast<int>(idx);
      self->update_file_selection_visuals();
      if (dbl && idx < self->entries_.size() &&
          (self->entries_[idx].kind == NodeKind::Directory ||
           self->entries_[idx].kind == NodeKind::Root)) {
        self->open_selected();
      }
    }, LV_EVENT_CLICKED, this);
  }
#endif
}

void AppUi::update_file_selection_visuals() {
#if CRATEBRIDGE_HAVE_LVGL
  if (!file_list_) return;
  if (!grid_view_) {
    compute_row_layout();
    if (selected_index_ >= 0 && static_cast<std::size_t>(selected_index_) < row_offsets_.size()) {
      lv_obj_t* list = static_cast<lv_obj_t*>(file_list_);
      const int sy = std::max(0, static_cast<int>(lv_obj_get_scroll_y(list)));
      const int vh = std::max(300, static_cast<int>(lv_obj_get_height(list)));
      const int ry = row_offsets_[static_cast<std::size_t>(selected_index_)];
      const int rh = row_heights_[static_cast<std::size_t>(selected_index_)];
      if (ry < sy) {
        lv_obj_scroll_to_y(list, ry, LV_ANIM_OFF);
      } else if (ry + rh > sy + vh - 16) {
        lv_obj_scroll_to_y(list, ry + rh - vh + 24, LV_ANIM_OFF);
      }
    }
    update_virtual_rows();
    return;
  }
  lv_obj_t* list = static_cast<lv_obj_t*>(file_list_);
  const std::uint32_t count = lv_obj_get_child_count(list);
  lv_obj_t* sel_btn = nullptr;
  for (std::uint32_t i = 0; i < count && i < entries_.size(); ++i) {
    lv_obj_t* btn = lv_obj_get_child(list, static_cast<std::int32_t>(i));
    if (!btn) continue;
    const bool is_sel = (static_cast<int>(i) == selected_index_);
    lv_obj_set_style_border_width(btn, is_sel ? 2 : 1, 0);
    lv_obj_set_style_border_color(btn, lv_color_hex(is_sel ? kColAccent : kColBorder), 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(is_sel ? kColSelBg : 0x161618), 0);
    lv_obj_set_style_bg_grad_color(btn, lv_color_hex(is_sel ? kColSelEnd : 0x121214), 0);
    lv_obj_set_style_bg_grad_dir(btn, is_sel ? LV_GRAD_DIR_HOR : LV_GRAD_DIR_VER, 0);
    if (is_sel) sel_btn = btn;
  }
  if (sel_btn) {
    lv_obj_update_layout(list);
    lv_obj_scroll_to_view(sel_btn, LV_ANIM_OFF);
  }
#endif
}

void AppUi::rebuild_mount_list() {
#if CRATEBRIDGE_HAVE_LVGL
  if (!mount_list_) return;
  lv_obj_t* list = static_cast<lv_obj_t*>(mount_list_);
  lv_obj_clean(list);

  if (state_.settings.profiles.empty()) {
    make_lbl(list, "No saved mounts.", kColMuted);
    return;
  }

  for (std::size_t i = 0; i < state_.settings.profiles.size(); ++i) {
    const auto& p = state_.settings.profiles[i];
    const bool is_connected = state_.health.is_profile_connected(p.id);

    lv_obj_t* card = lv_obj_create(list);
    lv_obj_set_size(card, lv_pct(100), 86);
    lv_obj_set_style_bg_color(card, lv_color_hex(is_connected ? kColSelBg : kColCard), 0);
    lv_obj_set_style_bg_grad_color(card, lv_color_hex(is_connected ? kColSelEnd : kColCard), 0);
    lv_obj_set_style_bg_grad_dir(card, is_connected ? LV_GRAD_DIR_HOR : LV_GRAD_DIR_NONE, 0);
    lv_obj_set_style_border_width(card, is_connected ? 2 : 1, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(is_connected ? kColAccent : kColBorder), 0);
    lv_obj_set_style_radius(card, 5, 0);
    lv_obj_set_style_pad_all(card, 8, 0);
    lv_obj_set_scrollable(card, false);

    std::string disp = format_profile_display(p);
    std::string hdr = "[SMB] " + disp + (p.guest ? " (guest)" : (" | " + p.username));
    if (is_connected) hdr += "  [Connected]";
    lv_obj_t* ml = make_lbl(card, hdr.c_str(), is_connected ? kColAccent : kColText);
    lv_obj_set_style_text_font(ml, &lv_font_montserrat_16, 0);
    lv_obj_set_size(ml, 510, 22);
    lv_label_set_long_mode(ml, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_align(ml, LV_ALIGN_TOP_LEFT, 2, 0);

    lv_obj_t* actions = lv_obj_create(card);
    lv_obj_set_size(actions, 520, 38);
    lv_obj_align(actions, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_set_style_bg_opa(actions, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(actions, 0, 0);
    lv_obj_set_style_pad_all(actions, 0, 0);
    lv_obj_set_flex_flow(actions, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(actions, 6, 0);
    lv_obj_set_scrollable(actions, false);

    auto attach_id = [](lv_obj_t* b, const std::string& id) {
      lv_obj_set_user_data(b, new std::string(id));
      lv_obj_add_event_cb(b, [](lv_event_t* e) {
        delete static_cast<std::string*>(
            lv_obj_get_user_data(static_cast<lv_obj_t*>(lv_event_get_target(e))));
      }, LV_EVENT_DELETE, nullptr);
    };

    if (is_connected) {
      lv_obj_t* disc_b = make_btn(actions, "Disconnect", 118, 34, kColDanger, [](lv_event_t* e) {
        auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
        auto* id = static_cast<std::string*>(
            lv_obj_get_user_data(static_cast<lv_obj_t*>(lv_event_get_target(e))));
        if (self && id) self->disconnect_profile_by_id(*id);
      }, this);
      attach_id(disc_b, p.id);
    } else {
      lv_obj_t* conn_b = make_btn(actions, "Connect", 96, 34, kColAccent, [](lv_event_t* e) {
        auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
        auto* id = static_cast<std::string*>(
            lv_obj_get_user_data(static_cast<lv_obj_t*>(lv_event_get_target(e))));
        if (self && id) self->connect_profile_by_id(*id);
      }, this);
      attach_id(conn_b, p.id);
    }

    lv_obj_t* edit_b = make_btn(actions, "Edit", 74, 34, kColPanel, [](lv_event_t* e) {
      auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
      auto* id = static_cast<std::string*>(
          lv_obj_get_user_data(static_cast<lv_obj_t*>(lv_event_get_target(e))));
      if (self && id) self->edit_profile_by_id(*id);
    }, this);
    attach_id(edit_b, p.id);

    lv_obj_t* dup_b = make_btn(actions, "Duplicate", 96, 34, kColPanel, [](lv_event_t* e) {
      auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
      auto* id = static_cast<std::string*>(
          lv_obj_get_user_data(static_cast<lv_obj_t*>(lv_event_get_target(e))));
      if (self && id) self->duplicate_profile_by_id(*id);
    }, this);
    attach_id(dup_b, p.id);

    lv_obj_t* del_b = make_btn(actions, "Delete", 84, 34, kColDanger, [](lv_event_t* e) {
      auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
      auto* id = static_cast<std::string*>(
          lv_obj_get_user_data(static_cast<lv_obj_t*>(lv_event_get_target(e))));
      if (self && id) self->delete_profile_by_id(*id);
    }, this);
    attach_id(del_b, p.id);

    if (is_connected) {
      for (lv_obj_t* b : {edit_b, dup_b, del_b}) {
        lv_obj_set_disabled(b, true);
        lv_obj_set_style_opa(b, LV_OPA_40, 0);
      }
    }
  }
#endif
}

void AppUi::connect_profile_by_id(const std::string& profile_id) {
  auto it = std::find_if(state_.settings.profiles.begin(), state_.settings.profiles.end(),
                         [&](const SourceProfile& sp) { return sp.id == profile_id; });
  if (it == state_.settings.profiles.end()) {
    set_mount_inline_msg("Saved profile not found.", true);
    return;
  }
  // If already connected, simply switch to browsing it without reconnecting.
  auto existing = mounted_sources_.find(profile_id);
  if (existing != mounted_sources_.end() && existing->second) {
    save_current_browse_spot();
    persist_settings();
    stop_preview_for_navigation();
    viewing_favorites_ = false;
    viewing_tags_ = false;
    tags_active_tag_key_.clear();
    tags_active_tag_name_.clear();
    active_kind_ = it->kind;
    active_profile_id_ = it->id;
    current_source_label_ = it->share.empty() ? format_profile_display(*it) : it->share;
    std::string key = "smb:" + it->id;
    if (has_pending_fav_dir_) {
      current_dir_id_ = clean_subpath(pending_fav_dir_override_);
      has_pending_fav_dir_ = false;
      pending_restore_spot_ = false;
    } else if (auto sit = browse_spots_.find(key); sit != browse_spots_.end()) {
      current_dir_id_ = sit->second.dir_id;
      pending_restore_spot_ = true;
      pending_restore_sel_ = sit->second.selected_index;
      pending_restore_scroll_y_ = sit->second.scroll_y;
    } else {
      current_dir_id_ = clean_subpath(it->subpath);
      pending_restore_spot_ = false;
    }
    update_top_bar();
    rebuild_breadcrumb_bar();
    update_sidebar_highlight();
    set_screen(UiScreen::Browse);
    refresh_listing();
    return;
  }
  SourceProfile p = *it;
  std::string disp_label = format_profile_display(p);
  std::string typed;
#if CRATEBRIDGE_HAVE_LVGL
  typed = ta_text(mount_pass_ta_);
#endif
  std::string pass = resolve_profile_password(p, typed);
  if (!p.guest && !pass.empty()) {
    remember_session_password(p.id, pass);
  }
  ConnectionCredentials creds{p.username, pass, p.guest};
  if (!svc_.registry) return;
  auto src = svc_.registry->create(p.kind);
  if (!src) {
    std::string msg = "Backend unavailable: " + to_string(p.kind);
    set_mount_inline_msg(msg, true);
    record_conn_history(to_string(p.kind) + " " + disp_label + " -> FAILED: " + msg);
    return;
  }
  clear_mount_inline_msg();
  auto* raw_src = src.release();
  std::string start_subpath = clean_subpath(p.subpath);
  enqueue_worker_task([this, raw_src, p, disp_label, creds, start_subpath]() {
    Error err = raw_src->connect(p, creds);
    post_ui_update([this, raw_src, p, disp_label, err, start_subpath]() {
      if (!err.ok()) {
        delete raw_src;
        std::string msg = (err.code == ErrorCode::Smb1Refused)
                              ? "REFUSED: SMB1-only server. SMB2/3 required."
                              : ("Connect failed: " + err.message);
        set_mount_inline_msg(msg, true);
        show_error_status(msg);
        record_conn_history(to_string(p.kind) + " " + disp_label + " -> FAILED: " + err.message);
        return;
      }
      // Keep all previously connected mounts alive simultaneously.
      save_current_browse_spot();
      persist_settings();
      stop_preview_for_navigation();
      viewing_favorites_ = false;
      viewing_tags_ = false;
      tags_active_tag_key_.clear();
      tags_active_tag_name_.clear();
      mounted_sources_[p.id] = std::shared_ptr<RemoteSource>(raw_src);
      state_.health.mark_profile_connected(p.id);
      active_kind_ = p.kind;
      active_profile_id_ = p.id;
      current_source_label_ = p.share.empty() ? disp_label : p.share;
      const std::string tag_skey = register_current_tag_source();
      schedule_smb_sidecar_sync(p.id, mounted_sources_[p.id], tag_skey);
      std::string key = "smb:" + p.id;
      if (has_pending_fav_dir_) {
        current_dir_id_ = clean_subpath(pending_fav_dir_override_);
        has_pending_fav_dir_ = false;
        pending_restore_spot_ = false;
      } else if (auto sit = browse_spots_.find(key); sit != browse_spots_.end()) {
        current_dir_id_ = sit->second.dir_id;
        pending_restore_spot_ = true;
        pending_restore_sel_ = sit->second.selected_index;
        pending_restore_scroll_y_ = sit->second.scroll_y;
      } else {
        current_dir_id_ = start_subpath;
        pending_restore_spot_ = false;
      }
      clear_mount_inline_msg();
      record_conn_history(to_string(p.kind) + " " + disp_label + " -> Connected");
      rebuild_sidebar_mounts();
      rebuild_mount_list();
      update_top_bar();
      rebuild_breadcrumb_bar();
      clear_stale_error_status();
      set_screen(UiScreen::Browse);
      refresh_listing();
    });
  });
}

void AppUi::disconnect_profile_by_id(const std::string& profile_id) {
  if (profile_id.empty()) return;
  auto it = mounted_sources_.find(profile_id);
  if (it == mounted_sources_.end() && !state_.health.is_profile_connected(profile_id)) {
    return;
  }
  std::string disp_label = profile_id;
  auto pit = std::find_if(state_.settings.profiles.begin(), state_.settings.profiles.end(),
                          [&](const SourceProfile& sp) { return sp.id == profile_id; });
  if (pit != state_.settings.profiles.end()) {
    disp_label = format_profile_display(*pit);
  }
  if (active_profile_id_ == profile_id && svc_.player) {
    svc_.player->stop();
  }
  if (it != mounted_sources_.end()) {
    mounted_sources_.erase(it);
  }
  state_.health.mark_profile_disconnected(profile_id);
  if (active_profile_id_ == profile_id) {
    nav_generation_.fetch_add(1);
    stop_audio_playback();
    active_profile_id_.clear();
    entries_.clear();
    selected_index_ = -1;
    current_dir_id_.clear();
    current_source_label_ = disp_label + " (disconnected)";
    rebuild_file_list();
  }
  record_conn_history(disp_label + " -> Disconnected");
  clear_mount_inline_msg();
  rebuild_sidebar_mounts();
  rebuild_mount_list();
  update_top_bar();
  rebuild_breadcrumb_bar();
}

void AppUi::disconnect_active_mount() {
  std::string target = !active_profile_id_.empty()
                           ? active_profile_id_
                           : state_.health.connected_profile_id;
  disconnect_profile_by_id(target);
}

void AppUi::edit_profile_by_id(const std::string& profile_id) {
  if (state_.health.is_profile_connected(profile_id)) {
    set_mount_inline_msg("Disconnect mount before editing.", true);
    return;
  }
  auto it = std::find_if(state_.settings.profiles.begin(), state_.settings.profiles.end(),
                         [&](const SourceProfile& sp) { return sp.id == profile_id; });
  if (it == state_.settings.profiles.end()) return;
  editing_profile_id_ = it->id;
#if CRATEBRIDGE_HAVE_LVGL
  if (mount_kind_dd_) {
    lv_dropdown_set_selected(static_cast<lv_obj_t*>(mount_kind_dd_), 0);
  }
  if (mount_guest_sw_) {
    if (it->guest) lv_obj_add_state(static_cast<lv_obj_t*>(mount_guest_sw_), LV_STATE_CHECKED);
    else lv_obj_remove_state(static_cast<lv_obj_t*>(mount_guest_sw_), LV_STATE_CHECKED);
  }
  set_guest_fields_disabled(it->guest);
  if (mount_host_ta_) lv_textarea_set_text(static_cast<lv_obj_t*>(mount_host_ta_), it->host.c_str());
  if (mount_share_ta_) lv_textarea_set_text(static_cast<lv_obj_t*>(mount_share_ta_), it->share.c_str());
  if (mount_subpath_ta_) lv_textarea_set_text(static_cast<lv_obj_t*>(mount_subpath_ta_), it->subpath.c_str());
  if (mount_user_ta_) lv_textarea_set_text(static_cast<lv_obj_t*>(mount_user_ta_), it->username.c_str());
  if (mount_pass_ta_) lv_textarea_set_text(static_cast<lv_obj_t*>(mount_pass_ta_), "");
#endif
  reset_password_visibility(true, false);
  clear_mount_inline_msg();
  update_mount_form_mode();
}

void AppUi::duplicate_profile_by_id(const std::string& profile_id) {
  if (state_.health.is_profile_connected(profile_id)) {
    set_mount_inline_msg("Disconnect mount before duplicating.", true);
    return;
  }
  auto it = std::find_if(state_.settings.profiles.begin(), state_.settings.profiles.end(),
                         [&](const SourceProfile& sp) { return sp.id == profile_id; });
  if (it == state_.settings.profiles.end()) return;
  SourceProfile copy = *it;
  std::size_t n = state_.settings.profiles.size() + 1;
  do {
    copy.id = to_string(copy.kind) + "-" + std::to_string(n++);
  } while (std::any_of(state_.settings.profiles.begin(),
                       state_.settings.profiles.end(),
                       [&](const SourceProfile& sp) { return sp.id == copy.id; }));
  copy.label = it->label + " (Copy)";
  copy.secret_vault_key.clear();
  {
    const std::string base_sub = copy.subpath.empty() ? "copy" : (copy.subpath + "-copy");
    copy.subpath = base_sub;
    std::size_t suffix = 2;
    while (WebCompanionServer::is_duplicate_profile(state_.settings.profiles, copy)) {
      copy.subpath = base_sub + "-" + std::to_string(suffix++);
    }
  }
  auto sit = session_passwords_.find(it->id);
  if (sit != session_passwords_.end()) {
    session_passwords_[copy.id] = sit->second;
  }
  if (!it->secret_vault_key.empty() && svc_.vault && svc_.vault->is_unlocked()) {
    auto sr = svc_.vault->get_secret(it->secret_vault_key);
    if (sr.ok()) {
      copy.secret_vault_key = "cred:" + copy.id;
      svc_.vault->set_secret(copy.secret_vault_key, sr.value);
    }
  }
  state_.settings.profiles.push_back(copy);
  persist_settings();
  clear_mount_inline_msg();
  set_mount_inline_msg("Duplicated into " + copy.id, false);
  rebuild_mount_list();
  edit_profile_by_id(copy.id);
}

void AppUi::delete_profile_by_id(const std::string& profile_id) {
  if (state_.health.is_profile_connected(profile_id)) {
    set_mount_inline_msg("Disconnect mount before deleting.", true);
    return;
  }
  auto it = std::find_if(state_.settings.profiles.begin(), state_.settings.profiles.end(),
                         [&](const SourceProfile& sp) { return sp.id == profile_id; });
  if (it == state_.settings.profiles.end()) return;
  if (!it->secret_vault_key.empty() && svc_.vault && svc_.vault->is_unlocked()) {
    svc_.vault->remove_secret(it->secret_vault_key);
  }
  session_passwords_.erase(profile_id);
  if (editing_profile_id_ == profile_id) {
    cancel_profile_edit();
  }
  std::string removed_lbl = it->label;
  state_.settings.profiles.erase(it);
  persist_settings();
  set_mount_inline_msg("Removed profile: " + removed_lbl, false);
  rebuild_sidebar_mounts();
  rebuild_mount_list();
}

void AppUi::cancel_profile_edit() {
  editing_profile_id_.clear();
#if CRATEBRIDGE_HAVE_LVGL
  if (mount_host_ta_) lv_textarea_set_text(static_cast<lv_obj_t*>(mount_host_ta_), "");
  if (mount_share_ta_) lv_textarea_set_text(static_cast<lv_obj_t*>(mount_share_ta_), "");
  if (mount_subpath_ta_) lv_textarea_set_text(static_cast<lv_obj_t*>(mount_subpath_ta_), "");
  if (mount_user_ta_) lv_textarea_set_text(static_cast<lv_obj_t*>(mount_user_ta_), "");
  if (mount_pass_ta_) lv_textarea_set_text(static_cast<lv_obj_t*>(mount_pass_ta_), "");
  if (mount_guest_sw_) lv_obj_remove_state(static_cast<lv_obj_t*>(mount_guest_sw_), LV_STATE_CHECKED);
#endif
  reset_password_visibility(true, false);
  set_guest_fields_disabled(false);
  update_mount_form_mode();
}

void AppUi::select_mount_profile(const std::string& profile_id) {
  auto it = std::find_if(state_.settings.profiles.begin(), state_.settings.profiles.end(),
                         [&](const SourceProfile& sp) { return sp.id == profile_id; });
  if (it == state_.settings.profiles.end()) {
    set_screen(UiScreen::MountsVault);
    return;
  }
  connect_profile_by_id(profile_id);
}

void AppUi::select_source(SourceKind kind) {
  save_current_browse_spot();
  persist_settings();
  stop_preview_for_navigation();
  viewing_favorites_ = false;
  viewing_tags_ = false;
  tags_active_tag_key_.clear();
  tags_active_tag_name_.clear();
  active_kind_ = kind;
  set_screen(UiScreen::Browse);
  selected_index_ = -1;
  current_dir_id_.clear();
  entries_.clear();

  if (kind == SourceKind::Local) {
    // Switching to Local keeps all connected SMB mounts alive.
    current_source_label_ = "Local";
    auto drives = LocalSource::discover_drives();
    for (const auto& d : drives) {
      if (d.present) {
        open_local_drive(d.mount_path, "Local: " + d.label);
        return;
      }
    }
    update_top_bar();
    rebuild_breadcrumb_bar();
    rebuild_file_list();
    return;
  }

  RemoteSource* src = current_browse_source();
  if (src && src->kind() == kind && src->auth_state() == AuthState::Ready) {
    update_top_bar();
    rebuild_breadcrumb_bar();
    refresh_listing();
    return;
  }
  current_source_label_ = to_string(kind) + " (not connected)";
  update_top_bar();
  rebuild_breadcrumb_bar();
  rebuild_file_list();
}

void AppUi::open_local_drive(const std::string& mount_path, const std::string& label) {
  if (!viewing_favorites_ && !viewing_tags_ &&
      !(active_kind_ == SourceKind::Local && local_root_path_ == mount_path)) {
    save_current_browse_spot();
    persist_settings();
  }
  stop_preview_for_navigation();
  viewing_favorites_ = false;
  viewing_tags_ = false;
  tags_active_tag_key_.clear();
  tags_active_tag_name_.clear();
  local_root_path_ = mount_path;
  current_source_label_ = label;
  std::string key = "local:" + mount_path;
  if (has_pending_fav_dir_) {
    current_dir_id_ = clean_subpath(pending_fav_dir_override_);
    has_pending_fav_dir_ = false;
    pending_restore_spot_ = false;
  } else if (auto sit = browse_spots_.find(key); sit != browse_spots_.end()) {
    current_dir_id_ = sit->second.dir_id;
    pending_restore_spot_ = true;
    pending_restore_sel_ = sit->second.selected_index;
    pending_restore_scroll_y_ = sit->second.scroll_y;
  } else {
    current_dir_id_.clear();
    pending_restore_spot_ = false;
  }
  auto local = std::make_shared<LocalSource>(mount_path, label);
  SourceProfile prof;
  prof.kind = SourceKind::Local;
  prof.share = mount_path;
  prof.label = label;
  Error ce = local->connect(prof, {});
  if (!ce.ok()) {
    show_error_status("Local open failed: " + ce.message);
    update_top_bar();
    rebuild_breadcrumb_bar();
    return;
  }
  local_source_ = std::move(local);
  active_kind_ = SourceKind::Local;
  {
    const std::string tag_skey = register_current_tag_source();
    bool sidecar_allowed = false;
    for (const auto& d : LocalSource::discover_drives()) {
      if (d.mount_path == mount_path) {
        sidecar_allowed = d.present && d.allow_tag_sidecar && !d.read_only;
        break;
      }
    }
    if (sidecar_allowed && !tag_skey.empty()) {
      schedule_local_sidecar_sync(mount_path, tag_skey, false);
    }
  }
  update_sidebar_highlight();
  update_top_bar();
  rebuild_breadcrumb_bar();
  refresh_listing();
}

void AppUi::refresh_listing() {
  if (viewing_favorites_) {
    rebuild_favorites_entries();
    return;
  }
  if (viewing_tags_) {
    rebuild_tags_entries();
    return;
  }
  RemoteSource* src = current_browse_source();
  if (!src) return;
  nav_generation_.fetch_add(1);
  {
    std::lock_guard<std::mutex> lock(worker_mutex_);
    peak_jobs_.clear();
  }
  Node target{current_dir_id_, current_dir_id_, "", NodeKind::Directory};
  enqueue_worker_task([this, src, target]() {
    auto lr = src->list(target, ListOptions{state_.settings.show_hidden, 0, 500});
    post_ui_update([this, lr]() {
      if (!lr.ok()) {
        show_error_status("List error: " + lr.error.message);
        return;
      }
      unfiltered_entries_ = std::move(lr.value.entries);
      sort_browser_entries(unfiltered_entries_);
      apply_browse_search_filter();

      int target_sel = -1;
      bool scroll_to_saved = false;
      int saved_scroll_y = 0;
      std::string fav_node = pending_fav_jump_node_id_;
      bool fav_play = pending_fav_autoplay_;
      pending_fav_jump_node_id_.clear();
      pending_fav_autoplay_ = false;

      if (!fav_node.empty()) {
        for (std::size_t i = 0; i < entries_.size(); ++i) {
          if (entries_[i].id == fav_node) {
            target_sel = static_cast<int>(i);
            break;
          }
        }
        pending_restore_spot_ = false;
      } else if (pending_restore_spot_) {
        pending_restore_spot_ = false;
        target_sel = entries_.empty()
                         ? -1
                         : std::clamp(pending_restore_sel_, -1,
                                      static_cast<int>(entries_.size()) - 1);
        scroll_to_saved = true;
        saved_scroll_y = std::max(0, pending_restore_scroll_y_);
      }

      selected_index_ = target_sel;
      rebuild_file_list();
      update_back_button_state();
#if CRATEBRIDGE_HAVE_LVGL
      if (file_list_) {
        lv_obj_t* list = static_cast<lv_obj_t*>(file_list_);
        if (scroll_to_saved) {
          lv_obj_scroll_to_y(list, saved_scroll_y, LV_ANIM_OFF);
          update_virtual_rows();
        } else if (!fav_node.empty() && target_sel >= 0) {
          update_file_selection_visuals();
        } else {
          lv_obj_scroll_to_y(list, 0, LV_ANIM_OFF);
        }
      }
#endif
      if (!fav_node.empty() && target_sel >= 0 && fav_play &&
          is_audio_node(entries_[static_cast<std::size_t>(target_sel)])) {
        select_and_autoplay_row(target_sel, true, true);
      }
      clear_stale_error_status();
    });
  });
}

void AppUi::stop_preview_for_navigation() {
  autoplay_pending_ = false;
  stop_audio_playback();
  preview_loading_ = false;
  loaded_waveform_node_id_.clear();
  last_playhead_px_ = -1;
  if (svc_.player) svc_.player->clear_loaded_node();
  update_transport_labels();
}

bool AppUi::is_playback_or_loading() const {
  return preview_loading_ || playback_starting_ ||
         (svc_.player && svc_.player->is_playing());
}

std::string AppUi::format_detected_key_readout(const SampleMusicalInfo& info,
                                               bool sample_active) {
  if (!sample_active || info.key.empty()) return "--";
  if (info.key_source == ValueSource::ManualOverride ||
      info.key_confidence >= kLowConfidenceThreshold) {
    return info.key;
  }
  return "--";
}

std::string AppUi::detected_key_readout() const {
  const bool sample_active = !loaded_waveform_node_id_.empty() &&
                             svc_.player && svc_.player->has_loaded_audio();
  return format_detected_key_readout(
      sample_active ? svc_.player->sample_info() : SampleMusicalInfo{}, sample_active);
}

std::string AppUi::transport_button_text(const char* which) const {
  if (!which) return {};
#if CRATEBRIDGE_HAVE_LVGL
  void* lbl = nullptr;
  if (std::strcmp(which, "play") == 0) lbl = play_btn_label_;
  else if (std::strcmp(which, "loop") == 0) lbl = loop_btn_label_;
  else if (std::strcmp(which, "warp") == 0) lbl = warp_btn_label_;
  else if (std::strcmp(which, "key") == 0) lbl = key_btn_label_;
  if (lbl) {
    const char* s = lv_label_get_text(static_cast<lv_obj_t*>(lbl));
    return s ? std::string(s) : std::string{};
  }
#endif
  if (std::strcmp(which, "loop") == 0) return "Loop";
  if (std::strcmp(which, "warp") == 0) return "Warp";
  if (std::strcmp(which, "key") == 0) return "Key to C";
  if (std::strcmp(which, "play") == 0) return is_playback_or_loading() ? "Stop" : "Play";
  return {};
}

void AppUi::navigate_to_dir(const std::string& dir_id) {
  if (!current_browse_source()) return;
  stop_preview_for_navigation();
  current_dir_id_ = clean_subpath(dir_id);
  update_top_bar();
  rebuild_breadcrumb_bar();
  refresh_listing();
}

void AppUi::navigate_up() {
  if (viewing_tags_) {
    if (!tags_active_tag_key_.empty()) {
      select_tags_view();
    }
    return;
  }
  if (!current_browse_source() || current_dir_id_.empty()) return;
  auto slash = current_dir_id_.find_last_of('/');
  std::string parent = (slash == std::string::npos) ? "" : current_dir_id_.substr(0, slash);
  navigate_to_dir(parent);
}

void AppUi::open_selected() {
  if (selected_index_ < 0 || static_cast<std::size_t>(selected_index_) >= entries_.size()) {
    return;
  }
  Node n = entries_[static_cast<std::size_t>(selected_index_)];
  if (viewing_tags_) {
    if (tags_active_tag_key_.empty()) {
      open_tag_folder(n.id, n.name);
    } else {
      open_tagged_sample_entry(selected_index_, is_audio_node(n));
    }
    return;
  }
  if (!current_browse_source()) return;
  if (n.kind == NodeKind::Directory || n.kind == NodeKind::Root) {
    navigate_to_dir(n.id);
  } else if (is_audio_node(n)) {
    trigger_preview_play_stop();
  }
}

void AppUi::trigger_preview_play_stop() {
  if (!svc_.player) return;
  if (preview_loading_ || svc_.player->is_playing()) {
    stop_audio_playback();
    preview_loading_ = false;
    update_transport_labels();
    invalidate_waveform_for_node(loaded_waveform_node_id_);
    return;
  }
  if (selected_index_ < 0 || static_cast<std::size_t>(selected_index_) >= entries_.size()) {
    return;
  }
  Node n = entries_[static_cast<std::size_t>(selected_index_)];
  if (!is_audio_node(n)) {
    return;
  }
  std::shared_ptr<RemoteSource> src_hold;
  RemoteSource* src = nullptr;
  std::string skey = current_source_cache_key();
  if (viewing_tags_ && !tags_active_tag_key_.empty()) {
    std::string tskey, trel, prof_id, lroot;
    bool is_loc = false;
    sample_source_and_rel_for_entry(selected_index_, tskey, trel, &is_loc, &prof_id, &lroot);
    if (is_loc && !lroot.empty()) {
      auto loc = std::make_shared<LocalSource>(lroot, "Local");
      SourceProfile prof;
      prof.kind = SourceKind::Local;
      prof.share = lroot;
      if (loc->connect(prof, {}).ok()) {
        src_hold = loc;
        src = src_hold.get();
        skey = "local:" + lroot;
      }
    } else if (!is_loc && !prof_id.empty()) {
      auto mit = mounted_sources_.find(prof_id);
      if (mit != mounted_sources_.end() && mit->second) {
        src_hold = mit->second;
        src = src_hold.get();
        skey = "smb:" + prof_id;
      }
    }
  } else {
    src = current_browse_source();
  }
  if (!src) return;
  WarpSettings ws = state_.settings.warp;
  double manual_pitch = static_cast<double>(pitch_override_semitones_);
  svc_.player->clear_stop_request();
  preview_loading_ = true;
  update_transport_labels();
  enqueue_worker_task([this, src, src_hold, skey, n, ws, manual_pitch]() {
    Error err = svc_.player->load_and_prepare(
        *src, n, ws, 0.0, {}, nullptr, manual_pitch);
    if (err.ok() && !svc_.player->stop_requested()) {
      // Cache compact metadata + 128 waveform peaks for instant row display.
      std::string ck = make_peak_cache_key(skey, n);
      PeakCacheEntry pe;
      pe.meta = svc_.player->metadata();
      pe.peaks = svc_.player->waveform();
      pe.loaded = true;
      pe.progress = 1.0f;
      {
        std::lock_guard<std::mutex> lock(peak_mutex_);
        if (peak_cache_.find(ck) == peak_cache_.end()) {
          peak_lru_.push_back(ck);
          while (peak_lru_.size() > kMaxPeakCacheEntries) {
            peak_cache_.erase(peak_lru_.front());
            peak_lru_.pop_front();
          }
        }
        peak_cache_[ck] = std::move(pe);
      }

      post_ui_update([this, n]() {
        preview_loading_ = false;
        loaded_waveform_node_id_ = n.id;
        last_playhead_px_ = -1;
        sync_transport_from_sample(svc_.player->metadata(), svc_.player->sample_info());
        show_warp_indicator("", false);
        clear_stale_error_status();
        start_audio_playback(last_stopped_ratio_);
        update_transport_labels();
        invalidate_waveform_for_node(n.id);
      });
      return;
    }
    post_ui_update([this, err]() {
      preview_loading_ = false;
      if (!err.ok() && err.code != ErrorCode::Cancelled) {
        show_error_status("Preview failed: " + err.message);
      }
      update_transport_labels();
    });
  });
}

void AppUi::open_copy_destination_picker() {
  if (viewing_favorites_) {
    return;
  }
  RemoteSource* src = current_browse_source();
  if (!src || selected_index_ < 0 ||
      static_cast<std::size_t>(selected_index_) >= entries_.size()) {
    return;
  }
  const Node& n = entries_[static_cast<std::size_t>(selected_index_)];
  if (n.kind != NodeKind::File) {
    return;
  }
  pending_copy_node_ = n;
  show_copy_dest_modal();
}

void AppUi::start_copy_to_destination(bool is_local, const std::string& dest_id,
                                      const std::string& dest_label,
                                      bool confirmed_overwrite,
                                      const std::string& dest_subpath) {
  RemoteSource* src = current_browse_source();
  if (!src || pending_copy_node_.name.empty()) {
    return;
  }
  Node n = pending_copy_node_;
  pending_copy_dest_is_local_ = is_local;
  pending_copy_dest_id_ = dest_id;
  pending_copy_dest_label_ = dest_label;
  pending_copy_dest_subpath_ = dest_subpath;

  if (is_local) {
    std::error_code ec;
    fs::path dst_file = fs::path(dest_id) / n.name;
    if (!confirmed_overwrite && fs::exists(dst_file, ec)) {
      show_copy_overwrite_modal(n.name, dest_label);
      return;
    }
    CopyJob job;
    job.src = src;
    job.node = n;
    job.is_local_src = (active_kind_ == SourceKind::Local);
    job.src_local_root = local_root_path_;
    job.is_local_dest = true;
    job.dest_id = dest_id;
    job.dest_label = dest_label;
    job.confirmed_overwrite = confirmed_overwrite;
    copy_queue_.push_back(std::move(job));
    ++copy_total_;
    if (!copy_active_) {
      copy_cancel_requested_.store(false);
      pump_next_copy_job();
    } else {
      update_copy_status_ui();
    }
    return;
  }

  // Remote SMB destination
  auto it = mounted_sources_.find(dest_id);
  if (it == mounted_sources_.end() || !it->second) {
    show_error_status("Destination mount is no longer connected.");
    return;
  }
  RemoteSource* dst_src = it->second.get();
  std::string dst_subpath = clean_subpath(dest_subpath);
  std::string dst_file_id = dst_subpath.empty() ? n.name : (dst_subpath + "/" + n.name);

  if (!confirmed_overwrite) {
    enqueue_worker_task([this, dst_src, dst_file_id, n, dest_label, dst_subpath]() {
      auto st = dst_src->stat(Node{dst_file_id, n.name, "", NodeKind::File});
      bool exists = st.ok();
      post_ui_update([this, exists, n, dest_label, dst_subpath]() {
        if (exists) {
          show_copy_overwrite_modal(n.name, dest_label);
        } else {
          start_copy_to_destination(false, pending_copy_dest_id_, dest_label, true, dst_subpath);
        }
      });
    });
    return;
  }

  CopyJob job;
  job.src = src;
  job.node = n;
  job.is_local_src = (active_kind_ == SourceKind::Local);
  job.src_local_root = local_root_path_;
  job.is_local_dest = false;
  job.dest_id = dest_id;
  job.dest_label = dest_label;
  job.dest_subpath = dst_subpath;
  job.confirmed_overwrite = true;
  copy_queue_.push_back(std::move(job));
  ++copy_total_;
  if (!copy_active_) {
    copy_cancel_requested_.store(false);
    pump_next_copy_job();
  } else {
    update_copy_status_ui();
  }
}

void AppUi::pump_next_copy_job() {
  if (copy_queue_.empty()) {
    copy_active_ = false;
    copy_active_name_.clear();
    copy_active_ratio_ = 0.0f;
    if (copy_failed_ == 0 && copy_done_ > 0) {
      // Clear stale error/toast when copies finish cleanly.
      show_warp_indicator("", false);
    }
    copy_total_ = 0;
    copy_done_ = 0;
    copy_failed_ = 0;
    update_copy_status_ui();
    if (exit_after_copies_) {
      force_exit();
    }
    return;
  }

  CopyJob job = std::move(copy_queue_.front());
  copy_queue_.pop_front();
  copy_active_ = true;
  copy_active_name_ = job.node.name;
  copy_active_ratio_ = 0.0f;
  last_copy_progress_ui_ms_ = 0;
  set_status_text("Copying " + job.node.name + "...");
  update_copy_status_ui();

  RemoteSource* dst_src = nullptr;
  if (!job.is_local_dest) {
    auto it = mounted_sources_.find(job.dest_id);
    if (it != mounted_sources_.end()) dst_src = it->second.get();
  }

  enqueue_worker_task([this, job, dst_src]() {
    auto progress_cb = [this](const ProgressInfo& info) -> bool {
      if (copy_cancel_requested_.load()) return false;
      float ratio = (info.bytes_total > 0)
                        ? std::clamp(static_cast<float>(info.bytes_done) /
                                         static_cast<float>(info.bytes_total),
                                     0.0f, 1.0f)
                        : 0.0f;
      post_ui_update([this, ratio]() {
        copy_active_ratio_ = ratio;
        if (ui_clock_ms_ - last_copy_progress_ui_ms_ >= 50u || ratio >= 1.0f) {
          last_copy_progress_ui_ms_ = ui_clock_ms_;
          update_copy_status_ui();
        }
      });
      return true;
    };

    Error err;
    if (copy_cancel_requested_.load()) {
      err = Error::make(ErrorCode::Cancelled, "Copy cancelled");
    } else if (job.is_local_dest) {
      if (job.is_local_src && !job.src_local_root.empty()) {
        fs::path src_full = fs::path(job.src_local_root) / job.node.id;
        err = TransferQueue::copy_local_to_local(src_full.string(), job.dest_id,
                                                 job.node.name, job.confirmed_overwrite,
                                                 progress_cb);
      } else {
        err = TransferQueue::copy_to_local(*job.src, job.node, job.dest_id,
                                           job.node.name, job.confirmed_overwrite,
                                           progress_cb);
      }
    } else if (!dst_src) {
      err = Error::make(ErrorCode::NotFound, "Destination mount disconnected");
    } else {
      Node dst_dir{job.dest_subpath, job.dest_subpath, "", NodeKind::Directory};
      err = TransferQueue::copy_to_remote(*job.src, job.node, *dst_src, dst_dir,
                                          job.node.name, job.confirmed_overwrite,
                                          progress_cb);
    }

    post_ui_update([this, err, job]() {
      if (err.ok()) {
        ++copy_done_;
        show_warp_indicator("", false);
        show_transient_status("Copied " + job.node.name + " -> " + job.dest_label);
      } else if (err.code == ErrorCode::Cancelled) {
        ++copy_failed_;
        show_transient_status("Copy cancelled: " + job.node.name);
      } else {
        ++copy_failed_;
        show_error_status("Copy failed: " + err.message);
      }
      pump_next_copy_job();
    });
  });
}

void AppUi::trigger_copy_selected() {
  RemoteSource* src = current_browse_source();
  if (!svc_.transfers || !src || selected_index_ < 0 ||
      static_cast<std::size_t>(selected_index_) >= entries_.size()) {
    return;
  }
  Node n = entries_[static_cast<std::size_t>(selected_index_)];
  std::string dst = choose_local_export_dir();
  svc_.transfers->enqueue_copy(n, dst);
  enqueue_worker_task([this, src, dst]() {
    svc_.transfers->run_all_copies(*src, ClashPolicy::RenameIncoming);
    post_ui_update([this, dst]() {
      show_transient_status("Copied to " + dst);
    });
  });
}

void AppUi::trigger_add_selected_to_kit() {
  if (!svc_.kit || selected_index_ < 0 ||
      static_cast<std::size_t>(selected_index_) >= entries_.size()) {
    return;
  }
  const Node& n = entries_[static_cast<std::size_t>(selected_index_)];
  if (!is_audio_node(n)) return;
  Error err = svc_.kit->assign_pad(selected_kit_pad_, n, 0);
  if (err.ok()) {
    selected_kit_pad_ = (selected_kit_pad_ + 1) % 16;
  }
}

void AppUi::trigger_screenshot() {
  if (!svc_.display) {
    show_error_status("Screenshot failed: no display backend.");
    return;
  }
  auto res = capture_drm_screenshot(*svc_.display, state_.settings.screenshot_dir);
  if (res.ok()) {
    show_warp_indicator("", offer_signalsmith_switch_);
    show_transient_status("Screenshot saved: " + res.value);
  } else {
    show_error_status("Screenshot failed: " + res.error.message);
  }
}

void AppUi::refresh_web_page() {
#if CRATEBRIDGE_HAVE_LVGL
  const std::uint16_t port = (svc_.web && svc_.web->port() > 0)
                                 ? svc_.web->port()
                                 : state_.settings.web_companion_port;
  const std::string lan_url = WebCompanionServer::format_url(true, port);

  if (web_lan_label_) {
    std::string txt = "Allow LAN (" + lan_url + ")";
    lv_label_set_text(static_cast<lv_obj_t*>(web_lan_label_), txt.c_str());
  }
  if (web_status_label_) {
    std::string st = (svc_.web && svc_.web->is_running())
                         ? (web_bind_lan_ ? "Status: running (LAN)" : "Status: running (local)")
                         : "Status: stopped";
    lv_label_set_text(static_cast<lv_obj_t*>(web_status_label_), st.c_str());
    lv_obj_set_style_text_color(
        static_cast<lv_obj_t*>(web_status_label_),
        lv_color_hex((svc_.web && svc_.web->is_running()) ? kColAccent : kColMuted), 0);
  }
  if (web_url_label_) {
    std::string u = web_bind_lan_ ? lan_url : "LAN access off";
    lv_label_set_text(static_cast<lv_obj_t*>(web_url_label_), u.c_str());
    lv_obj_set_style_text_color(
        static_cast<lv_obj_t*>(web_url_label_),
        lv_color_hex(web_bind_lan_ ? kColAccent : kColMuted), 0);
  }
#endif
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
      os << "RawMIDI open: "
         << (svc_.rawmidi->is_open() ? svc_.rawmidi->active_port_name() : "closed/unavailable") << "\n";
      os << "RawMIDI RX: bytes=" << svc_.rawmidi->bytes_rx()
         << " msgs=" << svc_.rawmidi->msgs_rx();
      std::string rerr = svc_.rawmidi->last_read_error();
      if (!rerr.empty()) os << "  err=" << rerr;
      os << "\n";
      auto ports = svc_.rawmidi->discovered_ports();
      if (!ports.empty()) {
        os << "MIDI ports: ";
        for (std::size_t i = 0; i < ports.size(); ++i) {
          if (i > 0) os << "; ";
          os << ports[i].device_id << " (" << ports[i].name << ") [" << ports[i].status << "]";
        }
        os << "\n";
      }
    }
    if (svc_.web) {
      std::uint16_t port = (svc_.web->port() > 0) ? svc_.web->port()
                                                  : state_.settings.web_companion_port;
      os << "Web Companion: "
         << (web_bind_lan_ ? WebCompanionServer::format_url(true, port) : "LAN access off")
         << "\n";
    }
    auto local_drives = LocalSource::discover_drives();
    os << "Local drives: ";
    if (local_drives.empty()) {
      os << "(none)";
    } else {
      for (std::size_t i = 0; i < local_drives.size(); ++i) {
        if (i > 0) os << "; ";
        os << local_drives[i].label << "=" << local_drives[i].mount_path;
      }
    }
    os << "\n";
    lv_label_set_text(static_cast<lv_obj_t*>(diag_text_label_), os.str().c_str());
  }
  if (diag_midi_label_ && svc_.rawmidi) {
    auto msgs = svc_.rawmidi->recent_unmapped(8);
    if (msgs.empty()) {
      lv_label_set_text(static_cast<lv_obj_t*>(diag_midi_label_), "(none captured yet)");
    } else {
      std::ostringstream os;
      for (const auto& m : msgs) os << m << "\n";
      lv_label_set_text(static_cast<lv_obj_t*>(diag_midi_label_), os.str().c_str());
    }
  }
  if (diag_conn_history_label_) {
    if (state_.health.connection_history.empty()) {
      lv_label_set_text(static_cast<lv_obj_t*>(diag_conn_history_label_),
                        "(no connection attempts yet)");
    } else {
      std::ostringstream os;
      std::size_t start = state_.health.connection_history.size() > 8
                              ? state_.health.connection_history.size() - 8
                              : 0;
      for (std::size_t i = state_.health.connection_history.size(); i > start; --i) {
        os << state_.health.connection_history[i - 1] << "\n";
      }
      lv_label_set_text(static_cast<lv_obj_t*>(diag_conn_history_label_), os.str().c_str());
    }
  }
#endif
}

void AppUi::tick_hidden() {
  // Keep copy queue completions and Web Companion actions alive while hidden
  // without paying LVGL redraw CPU cost.
  drain_ui_updates();
  if (initialized_ && preview_vol_save_pending_) {
    preview_vol_save_pending_ = false;
    state_.settings.preview_volume = preview_volume_;
    persist_settings();
  }
}

void AppUi::release_idle_preview_memory() {
  stop_audio_playback();
  if (svc_.player) {
    svc_.player->release_loaded_audio();
  }
  loaded_waveform_node_id_.clear();
  last_is_playing_ = false;
  playback_starting_ = false;
}

void AppUi::tick(std::uint32_t elapsed_ms) {
  ui_clock_ms_ += elapsed_ms;
  drain_ui_updates();
  if (!initialized_) return;

  // Debounced encoder auto-play on landed audio row (~200 ms).
  if (autoplay_pending_ && ui_clock_ms_ >= autoplay_due_ms_) {
    autoplay_pending_ = false;
    if (autoplay_index_ == selected_index_ &&
        autoplay_index_ >= 0 &&
        static_cast<std::size_t>(autoplay_index_) < entries_.size() &&
        is_audio_node(entries_[static_cast<std::size_t>(autoplay_index_)])) {
      last_stopped_ratio_ = 0.0;
      seek_ratio_ = 0.0f;
      pending_seek_apply_ = false;
      last_seek_settle_until_ms_ = 0;
      trigger_preview_play_stop();
    }
  }

  // Flush coalesced/dirty Q-Link and transport UI updates at most once per 50 ms
  // (20 Hz) during bursts, flushing immediately on first change and final settle.
  bool updated_qlink_this_tick = false;
  const bool any_qlink_dirty =
      transport_ui_dirty_ || qlink_overlay_dirty_ || waveform_seek_dirty_;
  if (any_qlink_dirty &&
      (!has_flushed_qlink_ui_ ||
       (ui_clock_ms_ - last_qlink_ui_flush_ms_) >= kQlinkUiMinIntervalMs)) {
    has_flushed_qlink_ui_ = true;
    last_qlink_ui_flush_ms_ = ui_clock_ms_;
    ++qlink_ui_flush_count_;
    if (transport_ui_dirty_) {
      transport_ui_dirty_ = false;
      qlink_overlay_dirty_ = false;
      update_transport_labels();
      updated_qlink_this_tick = true;
    } else if (qlink_overlay_dirty_) {
      qlink_overlay_dirty_ = false;
      update_qlink_overlay();
      updated_qlink_this_tick = true;
    }
    if (waveform_seek_dirty_) {
      waveform_seek_dirty_ = false;
      if (!loaded_waveform_node_id_.empty()) {
        invalidate_waveform_strip_only(loaded_waveform_node_id_);
      }
    }
  }
  // Throttle live audio seek() during Q-Link sweeps (~50 ms) with final-position snap.
  if (pending_seek_apply_ && (ui_clock_ms_ - last_seek_apply_ms_) >= 50u) {
    pending_seek_apply_ = false;
    last_seek_apply_ms_ = ui_clock_ms_;
    last_seek_settle_until_ms_ = ui_clock_ms_ + 150u;
    if (svc_.player && svc_.player->metadata().duration_sec > 0.0) {
      svc_.player->seek(static_cast<double>(pending_seek_ratio_) *
                        svc_.player->metadata().duration_sec);
    }
  }
  // Auto-hide Q-Link overlay 2 seconds after all capacitive-touch knobs are released.
  if (qlink_overlay_visible_ && qlink_touched_mask_ == 0 &&
      qlink_hide_due_ms_ != 0 && ui_clock_ms_ >= qlink_hide_due_ms_) {
    qlink_hide_due_ms_ = 0;
    set_qlink_overlay_visible(false);
  }
  // Auto-clear transient bottom-bar confirmations (~3 s).
  if (status_clear_due_ms_ != 0 && ui_clock_ms_ >= status_clear_due_ms_) {
    status_clear_due_ms_ = 0;
    set_status_text("");
  }
  if (preview_vol_save_pending_ && ui_clock_ms_ >= preview_vol_save_due_ms_) {
    preview_vol_save_pending_ = false;
    state_.settings.preview_volume = preview_volume_;
    persist_settings();
  }

  // Keep Play/Stop button synced to audio_thread_ playing_ edge transition.
  const bool now_playing = svc_.player && svc_.player->is_playing();
  if (now_playing) playback_starting_ = false;
  if (now_playing != last_is_playing_) {
    last_is_playing_ = now_playing;
    update_transport_labels();
    if (!loaded_waveform_node_id_.empty()) {
      invalidate_waveform_for_node(loaded_waveform_node_id_);
    }
  }

  // Only invalidate the single active row's waveform strip when the playhead pixel moves.
  if (active_screen_ == UiScreen::Browse && !grid_view_ &&
      svc_.player && svc_.player->is_playing() && !loaded_waveform_node_id_.empty()) {
    int px = static_cast<int>(svc_.player->position_ratio() * 980.0);
    if (px != last_playhead_px_) {
      last_playhead_px_ = px;
      invalidate_waveform_for_node(loaded_waveform_node_id_);
    }
  }
  if (!updated_qlink_this_tick && !transport_ui_dirty_ && !qlink_overlay_dirty_ &&
      qlink_overlay_visible_ && svc_.player && svc_.player->is_playing() &&
      (!has_flushed_qlink_ui_ ||
       (ui_clock_ms_ - last_qlink_ui_flush_ms_) >= kQlinkUiMinIntervalMs)) {
    has_flushed_qlink_ui_ = true;
    last_qlink_ui_flush_ms_ = ui_clock_ms_;
    update_qlink_overlay();
  }

  if (active_screen_ == UiScreen::Diagnostics &&
      (ui_clock_ms_ - last_diag_refresh_ms_) >= 150u) {
    last_diag_refresh_ms_ = ui_clock_ms_;
    refresh_diagnostics();
  }
#if CRATEBRIDGE_HAVE_LVGL
  lv_tick_inc(elapsed_ms);
  lv_timer_handler();
#endif
}

void AppUi::shutdown() {
  if (initialized_) {
    save_current_browse_spot();
    state_.settings.preview_volume = preview_volume_;
    preview_vol_save_pending_ = false;
    persist_settings();
  }
  copy_cancel_requested_.store(true);
  copy_queue_.clear();
  copy_active_ = false;
  stop_worker();
  side_drives_box_ = nullptr;
  side_mounts_box_ = nullptr;
  side_btn_favorites_ = nullptr;
  side_btn_tags_ = nullptr;
  side_btn_mounts_ = nullptr;
  side_btn_web_ = nullptr;
  side_btn_diag_ = nullptr;
  status_label_ = nullptr;
  copy_queue_label_ = nullptr;
  copy_progress_bar_ = nullptr;
  warp_label_ = nullptr;
  browse_breadcrumb_bar_ = nullptr;
  browse_view_btn_label_ = nullptr;
  back_btn_ = nullptr;
  tags_new_btn_ = nullptr;
  search_ta_ = nullptr;
  search_clear_btn_ = nullptr;
  panel_browse_ = nullptr;
  panel_mounts_ = nullptr;
  panel_web_ = nullptr;
  panel_diag_ = nullptr;
  file_list_ = nullptr;
  file_list_spacer_ = nullptr;
  row_pool_.clear();
  mount_list_ = nullptr;
  mount_form_title_ = nullptr;
  mount_host_ta_ = nullptr;
  mount_share_ta_ = nullptr;
  mount_subpath_ta_ = nullptr;
  mount_user_ta_ = nullptr;
  mount_pass_ta_ = nullptr;
  mount_pass_eye_btn_ = nullptr;
  mount_pass_eye_label_ = nullptr;
  mount_kind_dd_ = nullptr;
  mount_guest_sw_ = nullptr;
  mount_save_btn_label_ = nullptr;
  mount_cancel_edit_btn_ = nullptr;
  mount_status_label_ = nullptr;
  vault_pin_ta_ = nullptr;
  vault_pin_eye_label_ = nullptr;
  vault_auto_sw_ = nullptr;
  vault_status_label_ = nullptr;
  boot_auto_sw_ = nullptr;
  boot_save_sw_ = nullptr;
  web_status_label_ = nullptr;
  web_url_label_ = nullptr;
  web_lan_label_ = nullptr;
  web_lan_sw_ = nullptr;
  diag_text_label_ = nullptr;
  diag_midi_label_ = nullptr;
  diag_conn_history_label_ = nullptr;
  play_btn_ = nullptr;
  play_btn_label_ = nullptr;
  loop_btn_ = nullptr;
  loop_btn_label_ = nullptr;
  key_btn_ = nullptr;
  key_btn_label_ = nullptr;
  detected_key_label_ = nullptr;
  warp_btn_ = nullptr;
  warp_btn_label_ = nullptr;
  bpm_label_ = nullptr;
  pitch_label_ = nullptr;
  vol_label_ = nullptr;
  bpm_arc_ = nullptr;
  pitch_arc_ = nullptr;
  vol_arc_ = nullptr;
  modal_bpm_ = nullptr;
  modal_bpm_ta_ = nullptr;
  keyboard_ = nullptr;
  kb_toolbar_ = nullptr;
  active_kb_panel_ = nullptr;
  modal_copy_dest_ = nullptr;
  modal_copy_title_ = nullptr;
  modal_copy_path_ = nullptr;
  modal_copy_back_btn_ = nullptr;
  modal_copy_here_btn_ = nullptr;
  modal_copy_dest_list_ = nullptr;
  modal_copy_overwrite_ = nullptr;
  modal_copy_overwrite_label_ = nullptr;
  modal_exit_copy_guard_ = nullptr;
  modal_exit_copy_guard_label_ = nullptr;
  modal_tag_picker_ = nullptr;
  modal_tag_picker_title_ = nullptr;
  modal_tag_picker_list_ = nullptr;
  modal_tag_name_ = nullptr;
  modal_tag_name_title_ = nullptr;
  modal_tag_name_ta_ = nullptr;
  modal_tag_del_confirm_ = nullptr;
  modal_tag_del_confirm_label_ = nullptr;
  qlink_backdrop_ = nullptr;
  qlink_overlay_ = nullptr;
  qlink_seek_arc_ = nullptr;
  qlink_seek_val_ = nullptr;
  qlink_bpm_arc_ = nullptr;
  qlink_bpm_val_ = nullptr;
  qlink_pitch_arc_ = nullptr;
  qlink_pitch_val_ = nullptr;
  qlink_vol_arc_ = nullptr;
  qlink_vol_val_ = nullptr;
  initialized_ = false;
  framebuffer_.clear();
}

void AppUi::set_status_text(const std::string& text) {
  if (status_text_ == text) return;
  status_text_ = text;
#if CRATEBRIDGE_HAVE_LVGL
  if (status_label_) {
    lv_label_set_text(static_cast<lv_obj_t*>(status_label_), status_text_.c_str());
  }
#endif
}

void AppUi::show_transient_status(const std::string& text, std::uint32_t ttl_ms) {
  status_is_error_ = false;
  status_clear_due_ms_ = (ttl_ms > 0) ? (ui_clock_ms_ + ttl_ms) : 0;
  set_status_text(text);
}

void AppUi::show_error_status(const std::string& text) {
  status_is_error_ = true;
  status_clear_due_ms_ = 0;
  set_status_text(text);
}

void AppUi::clear_stale_error_status() {
  if (status_is_error_) {
    status_is_error_ = false;
    status_clear_due_ms_ = 0;
    set_status_text("");
  }
}

void AppUi::show_warp_indicator(const std::string& text,
                                bool offer_signalsmith_switch) {
  offer_signalsmith_switch_ = offer_signalsmith_switch;
  if (warp_indicator_ == text) return;
  warp_indicator_ = text;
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
  show_warp_indicator("", false);
  update_top_bar();
}

void AppUi::apply_qlink_seek_delta(float& seek_ratio, bool can_seed_live,
                                   double live_ratio, int delta) {
  if (can_seed_live) {
    seek_ratio = static_cast<float>(std::clamp(live_ratio, 0.0, 1.0));
  }
  seek_ratio = std::clamp(seek_ratio + static_cast<float>(delta) * (1.0f / 127.0f),
                          0.0f, 1.0f);
}

void AppUi::apply_qlink_pitch_delta(int& accum, int& pitch_semi, int delta) {
  accum += delta;
  constexpr int kTicksPerSemi = 4;
  while (accum >= kTicksPerSemi) {
    accum -= kTicksPerSemi;
    pitch_semi = std::clamp(pitch_semi + 1, -12, 12);
    if (pitch_semi == 12) accum = 0;
  }
  while (accum <= -kTicksPerSemi) {
    accum += kTicksPerSemi;
    pitch_semi = std::clamp(pitch_semi - 1, -12, 12);
    if (pitch_semi == -12) accum = 0;
  }
}

void AppUi::apply_qlink_bpm_delta(double& bpm, int delta) {
  bpm = std::clamp(bpm + static_cast<double>(delta), 40.0, 220.0);
}

void AppUi::handle_control_event(const MappedEvent& ev) {
  switch (ev.action) {
    case ControlAction::ScrollList: {
      const int step = (ev.value >= 0) ? 1 : -1;
      if (entries_.empty()) break;
      int next = std::clamp(selected_index_ + step, 0, static_cast<int>(entries_.size()) - 1);
      select_and_autoplay_row(next, false, true);
      break;
    }
    case ControlAction::MoveSelection: {
      if (entries_.empty()) break;
      int next = std::clamp(selected_index_ + (ev.value >= 0 ? 1 : -1),
                            0, static_cast<int>(entries_.size()) - 1);
      select_and_autoplay_row(next, false, true);
      break;
    }
    case ControlAction::OpenOrSelect:
      trigger_encoder_click();
      break;
    case ControlAction::StepFolder:
      if (ev.value < 0) navigate_up();
      else open_selected();
      break;
    case ControlAction::PlayStopAudition:
      trigger_preview_play_stop();
      break;
    case ControlAction::ToggleWarp: {
      bool next = !state_.settings.warp.bpm_warp_enabled;
      state_.settings.warp.bpm_warp_enabled = next;
      state_.settings.warp.engine = "signalsmith";
      on_live_warp_param_changed(false);
      break;
    }
    case ControlAction::TriggerPad:
      if (ev.value >= 0 && static_cast<std::size_t>(ev.value) < entries_.size()) {
        select_and_autoplay_row(ev.value, true, true);
      }
      break;
    case ControlAction::QLinkTouch: {
      const int qidx = (ev.value >> 1) & 0x3;
      const bool touched = (ev.value & 1) != 0;
      if (touched) {
        qlink_touched_mask_ |= static_cast<std::uint8_t>(1u << qidx);
        qlink_hide_due_ms_ = 0;
        if (!qlink_overlay_visible_) {
          set_qlink_overlay_visible(true);
        }
      } else {
        qlink_touched_mask_ &= static_cast<std::uint8_t>(~(1u << qidx));
        if (qlink_touched_mask_ == 0 && qlink_overlay_visible_) {
          qlink_hide_due_ms_ = ui_clock_ms_ + 2000u;
        }
      }
      break;
    }
    case ControlAction::AdjustPreviewVol:
      preview_volume_ = std::clamp(preview_volume_ + static_cast<float>(ev.value) * (1.0f / 127.0f),
                                   0.0f, 1.0f);
      state_.settings.preview_volume = preview_volume_;
      preview_vol_save_pending_ = true;
      preview_vol_save_due_ms_ = ui_clock_ms_ + 500u;
      if (svc_.player) svc_.player->set_volume(preview_volume_);
      if (!qlink_overlay_visible_) set_qlink_overlay_visible(true);
      if (qlink_touched_mask_ == 0) qlink_hide_due_ms_ = ui_clock_ms_ + 2000u;
      transport_ui_dirty_ = true;
      qlink_overlay_dirty_ = true;
      break;
    case ControlAction::AdjustSeekOffset: {
      const bool can_seed_live = (!pending_seek_apply_ &&
                                  ui_clock_ms_ >= last_seek_settle_until_ms_ &&
                                  svc_.player && svc_.player->is_playing() &&
                                  svc_.player->metadata().duration_sec > 0.0);
      const double live_ratio = can_seed_live ? svc_.player->position_ratio() : 0.0;
      apply_qlink_seek_delta(seek_ratio_, can_seed_live, live_ratio, ev.value);
      last_stopped_ratio_ = static_cast<double>(seek_ratio_);
      pending_seek_ratio_ = seek_ratio_;
      pending_seek_apply_ = true;
      waveform_seek_dirty_ = true;
      if (!qlink_overlay_visible_) set_qlink_overlay_visible(true);
      if (qlink_touched_mask_ == 0) qlink_hide_due_ms_ = ui_clock_ms_ + 2000u;
      qlink_overlay_dirty_ = true;
      break;
    }
    case ControlAction::AdjustTargetBpm:
      if (!state_.settings.warp.bpm_warp_enabled) break;
      apply_qlink_bpm_delta(state_.settings.warp.target_bpm, ev.value);
      if (svc_.player) {
        svc_.player->set_live_warp(state_.settings.warp,
                                   static_cast<double>(pitch_override_semitones_));
      }
      if (!qlink_overlay_visible_) set_qlink_overlay_visible(true);
      if (qlink_touched_mask_ == 0) qlink_hide_due_ms_ = ui_clock_ms_ + 2000u;
      transport_ui_dirty_ = true;
      qlink_overlay_dirty_ = true;
      break;
    case ControlAction::AdjustPitchSemi:
      if (!state_.settings.warp.bpm_warp_enabled) break;
      apply_qlink_pitch_delta(qlink_pitch_accum_, pitch_override_semitones_, ev.value);
      if (svc_.player) {
        svc_.player->set_live_warp(state_.settings.warp,
                                   static_cast<double>(pitch_override_semitones_));
      }
      if (!qlink_overlay_visible_) set_qlink_overlay_visible(true);
      if (qlink_touched_mask_ == 0) qlink_hide_due_ms_ = ui_clock_ms_ + 2000u;
      transport_ui_dirty_ = true;
      qlink_overlay_dirty_ = true;
      break;
    case ControlAction::ExitOverlay:
      request_exit();
      break;
    case ControlAction::TakeScreenshot:
      trigger_screenshot();
      break;
    default:
      break;
  }
}

std::string AppUi::vault_notice() const {
  return CredentialVault::kThreatModelNotice;
}

}  // namespace cratebridge
