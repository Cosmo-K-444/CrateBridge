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
#include "core/settings_bundle.hpp"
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
#include "stems/onnx_separator.hpp"
#include "stems/wav_writer.hpp"
#include "preview/audio_decoder.hpp"
#include "preview/bpm_key_analyzer.hpp"
#include "preview/preview_cache.hpp"
#include "preview/preview_player.hpp"
#include "preview/warp_engine.hpp"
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

// Stock MPC-style keyboard layouts (alpha lower, alpha upper, #123 symbols/digits).
const char* const kMpcKbLcMap[] = {
    "q", "w", "e", "r", "t", "y", "u", "i", "o", "p", "\n",
    "a", "s", "d", "f", "g", "h", "j", "k", "l", "\n",
    LV_SYMBOL_UP, "z", "x", "c", "v", "b", "n", "m", LV_SYMBOL_BACKSPACE, "\n",
    "#123", LV_SYMBOL_CLOSE, " ", "", ""
};
const lv_buttonmatrix_ctrl_t kMpcKbLcCtrl[] = {
    static_cast<lv_buttonmatrix_ctrl_t>(1), static_cast<lv_buttonmatrix_ctrl_t>(1),
    static_cast<lv_buttonmatrix_ctrl_t>(1), static_cast<lv_buttonmatrix_ctrl_t>(1),
    static_cast<lv_buttonmatrix_ctrl_t>(1), static_cast<lv_buttonmatrix_ctrl_t>(1),
    static_cast<lv_buttonmatrix_ctrl_t>(1), static_cast<lv_buttonmatrix_ctrl_t>(1),
    static_cast<lv_buttonmatrix_ctrl_t>(1), static_cast<lv_buttonmatrix_ctrl_t>(1),
    static_cast<lv_buttonmatrix_ctrl_t>(1), static_cast<lv_buttonmatrix_ctrl_t>(1),
    static_cast<lv_buttonmatrix_ctrl_t>(1), static_cast<lv_buttonmatrix_ctrl_t>(1),
    static_cast<lv_buttonmatrix_ctrl_t>(1), static_cast<lv_buttonmatrix_ctrl_t>(1),
    static_cast<lv_buttonmatrix_ctrl_t>(1), static_cast<lv_buttonmatrix_ctrl_t>(1),
    static_cast<lv_buttonmatrix_ctrl_t>(1),
    static_cast<lv_buttonmatrix_ctrl_t>(2 | LV_BUTTONMATRIX_CTRL_CHECKED | LV_BUTTONMATRIX_CTRL_NO_REPEAT),
    static_cast<lv_buttonmatrix_ctrl_t>(1), static_cast<lv_buttonmatrix_ctrl_t>(1),
    static_cast<lv_buttonmatrix_ctrl_t>(1), static_cast<lv_buttonmatrix_ctrl_t>(1),
    static_cast<lv_buttonmatrix_ctrl_t>(1), static_cast<lv_buttonmatrix_ctrl_t>(1),
    static_cast<lv_buttonmatrix_ctrl_t>(1),
    static_cast<lv_buttonmatrix_ctrl_t>(2 | LV_BUTTONMATRIX_CTRL_CHECKED),
    static_cast<lv_buttonmatrix_ctrl_t>(2 | LV_BUTTONMATRIX_CTRL_CHECKED | LV_BUTTONMATRIX_CTRL_NO_REPEAT),
    static_cast<lv_buttonmatrix_ctrl_t>(1 | LV_BUTTONMATRIX_CTRL_CHECKED | LV_BUTTONMATRIX_CTRL_NO_REPEAT),
    static_cast<lv_buttonmatrix_ctrl_t>(5),
    static_cast<lv_buttonmatrix_ctrl_t>(2 | LV_BUTTONMATRIX_CTRL_HIDDEN),
};

const char* const kMpcKbUcMap[] = {
    "Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P", "\n",
    "A", "S", "D", "F", "G", "H", "J", "K", "L", "\n",
    LV_SYMBOL_DOWN, "Z", "X", "C", "V", "B", "N", "M", LV_SYMBOL_BACKSPACE, "\n",
    "#123", LV_SYMBOL_CLOSE, " ", "", ""
};

const char* const kMpcKbSpecMap[] = {
    "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "\n",
    "-", "_", ".", "/", "\\", ":", "*", "?", "\"", "@", "\n",
    "!", "#", "$", "&", "(", ")", "<", ">", "|", LV_SYMBOL_BACKSPACE, "\n",
    "ABCD", "+", "=", " ", LV_SYMBOL_CLOSE, "", ""
};
const lv_buttonmatrix_ctrl_t kMpcKbSpecCtrl[] = {
    static_cast<lv_buttonmatrix_ctrl_t>(1), static_cast<lv_buttonmatrix_ctrl_t>(1),
    static_cast<lv_buttonmatrix_ctrl_t>(1), static_cast<lv_buttonmatrix_ctrl_t>(1),
    static_cast<lv_buttonmatrix_ctrl_t>(1), static_cast<lv_buttonmatrix_ctrl_t>(1),
    static_cast<lv_buttonmatrix_ctrl_t>(1), static_cast<lv_buttonmatrix_ctrl_t>(1),
    static_cast<lv_buttonmatrix_ctrl_t>(1), static_cast<lv_buttonmatrix_ctrl_t>(1),
    static_cast<lv_buttonmatrix_ctrl_t>(1), static_cast<lv_buttonmatrix_ctrl_t>(1),
    static_cast<lv_buttonmatrix_ctrl_t>(1), static_cast<lv_buttonmatrix_ctrl_t>(1),
    static_cast<lv_buttonmatrix_ctrl_t>(1), static_cast<lv_buttonmatrix_ctrl_t>(1),
    static_cast<lv_buttonmatrix_ctrl_t>(1), static_cast<lv_buttonmatrix_ctrl_t>(1),
    static_cast<lv_buttonmatrix_ctrl_t>(1), static_cast<lv_buttonmatrix_ctrl_t>(1),
    static_cast<lv_buttonmatrix_ctrl_t>(1), static_cast<lv_buttonmatrix_ctrl_t>(1),
    static_cast<lv_buttonmatrix_ctrl_t>(1), static_cast<lv_buttonmatrix_ctrl_t>(1),
    static_cast<lv_buttonmatrix_ctrl_t>(1), static_cast<lv_buttonmatrix_ctrl_t>(1),
    static_cast<lv_buttonmatrix_ctrl_t>(1), static_cast<lv_buttonmatrix_ctrl_t>(1),
    static_cast<lv_buttonmatrix_ctrl_t>(1),
    static_cast<lv_buttonmatrix_ctrl_t>(1 | LV_BUTTONMATRIX_CTRL_CHECKED),
    static_cast<lv_buttonmatrix_ctrl_t>(2 | LV_BUTTONMATRIX_CTRL_CHECKED | LV_BUTTONMATRIX_CTRL_NO_REPEAT),
    static_cast<lv_buttonmatrix_ctrl_t>(1), static_cast<lv_buttonmatrix_ctrl_t>(1),
    static_cast<lv_buttonmatrix_ctrl_t>(3),
    static_cast<lv_buttonmatrix_ctrl_t>(1 | LV_BUTTONMATRIX_CTRL_CHECKED | LV_BUTTONMATRIX_CTRL_NO_REPEAT),
    static_cast<lv_buttonmatrix_ctrl_t>(2 | LV_BUTTONMATRIX_CTRL_HIDDEN),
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

void set_modal_row_selected(lv_obj_t* row, bool selected,
                            std::uint32_t unsel_top, std::uint32_t unsel_bot) {
  if (!row) return;
  lv_obj_set_style_bg_color(row, lv_color_hex(selected ? kColSelBg : unsel_top), 0);
  lv_obj_set_style_bg_grad_color(row, lv_color_hex(selected ? kColSelBg : unsel_bot), 0);
  lv_obj_set_style_border_color(row, lv_color_hex(selected ? kColAccent : kColBorder), 0);
}

void select_modal_row(lv_obj_t* list, lv_obj_t* selected_row,
                      std::uint32_t unsel_top, std::uint32_t unsel_bot) {
  if (!list) return;
  const std::uint32_t cnt = lv_obj_get_child_count(list);
  for (std::uint32_t i = 0; i < cnt; ++i) {
    lv_obj_t* ch = lv_obj_get_child(list, static_cast<std::int32_t>(i));
    set_modal_row_selected(ch, ch == selected_row, unsel_top, unsel_bot);
  }
}

lv_obj_t* make_lbl(lv_obj_t* parent, const char* text, std::uint32_t color) {
  lv_obj_t* l = lv_label_create(parent);
  lv_label_set_text(l, text);
  lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
  return l;
}

void style_textarea(lv_obj_t* ta) {
  lv_textarea_set_one_line(ta, true);
  lv_textarea_set_text_selection(ta, true);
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
  if (lv_obj_t* lbl = lv_textarea_get_label(ta)) {
    lv_obj_set_style_bg_color(lbl, lv_color_hex(kColAccent), LV_PART_SELECTED);
    lv_obj_set_style_bg_opa(lbl, LV_OPA_70, LV_PART_SELECTED);
    lv_obj_set_style_text_color(lbl, lv_color_hex(0xFFFFFF), LV_PART_SELECTED);
  }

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
  lv_obj_set_style_arc_rounded(arc, false, LV_PART_MAIN);
  lv_obj_set_style_arc_width(arc, 6, LV_PART_INDICATOR);
  lv_obj_set_style_arc_color(arc, lv_color_hex(kColAccent), LV_PART_INDICATOR);
  lv_obj_set_style_arc_rounded(arc, false, LV_PART_INDICATOR);
  lv_obj_set_style_bg_color(arc, lv_color_hex(kColText), LV_PART_KNOB);
  lv_obj_set_style_border_width(arc, 2, LV_PART_KNOB);
  lv_obj_set_style_border_color(arc, lv_color_hex(kColAccent), LV_PART_KNOB);
  lv_obj_set_style_radius(arc, LV_RADIUS_CIRCLE, LV_PART_KNOB);
  lv_obj_set_style_pad_all(arc, 2, LV_PART_KNOB);
  lv_obj_set_ext_click_area(arc, 8);
}

void draw_waveform_bars(lv_layer_t* layer, const std::vector<WaveformPeak>& peaks,
                        int x0, int x1, int mid_y, int half_h,
                        float vs, float ve, std::uint32_t color_hex,
                        lv_opa_t opa, int bars_cap, bool direct_peaks_slice,
                        float file_peak_override = 0.0f) {
  if (!layer || peaks.empty() || x1 <= x0 || half_h <= 0) return;
  const int w = x1 - x0;
  const int nbars = direct_peaks_slice
                        ? static_cast<int>(peaks.size())
                        : std::clamp(w / 4, 32, std::max(32, bars_cap));
  const float vspan = std::max(0.001f, ve - vs);
  float ref_peak = file_peak_override;
  if (ref_peak <= 0.0f) {
    for (const auto& pk : peaks) {
      ref_peak = std::max(ref_peak, std::max(std::abs(pk.min_val), std::abs(pk.max_val)));
    }
  }
  ref_peak = std::max(ref_peak, 1e-4f);
  lv_draw_fill_dsc_t fd;
  lv_draw_fill_dsc_init(&fd);
  fd.color = lv_color_hex(color_hex);
  fd.opa = opa;
  for (int b = 0; b < nbars; ++b) {
    float amp = 0.0f;
    if (direct_peaks_slice) {
      const std::size_t idx = static_cast<std::size_t>(b);
      amp = std::max(std::abs(peaks[idx].min_val), std::abs(peaks[idx].max_val));
    } else {
      const float r0 = std::clamp(vs + (static_cast<float>(b) / static_cast<float>(nbars)) * vspan,
                                  0.0f, 1.0f);
      const float r1 = std::clamp(vs + (static_cast<float>(b + 1) / static_cast<float>(nbars)) * vspan,
                                  r0, 1.0f);
      const std::size_t i0 = std::min(peaks.size() - 1,
                                      static_cast<std::size_t>(r0 * static_cast<float>(peaks.size())));
      const std::size_t i1 = std::min(peaks.size() - 1,
                                      static_cast<std::size_t>(r1 * static_cast<float>(peaks.size())));
      for (std::size_t k = i0; k <= i1; ++k) {
        amp = std::max(amp, std::max(std::abs(peaks[k].min_val), std::abs(peaks[k].max_val)));
      }
    }
    const float norm = std::clamp(amp / ref_peak, 0.0f, 1.0f);
    const float curved = std::sqrt(norm);
    int bh = std::clamp(static_cast<int>(std::llround(curved * static_cast<float>(half_h))),
                        1, half_h);
    int bx1 = x0 + (b * w) / nbars;
    int bx2 = std::min(x1, bx1 + std::max(2, w / nbars - 1));
    lv_area_t ba{bx1, mid_y - bh, bx2, mid_y + bh};
    lv_draw_fill(layer, &fd, &ba);
  }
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
  auto* self = static_cast<AppUi*>(lv_indev_get_user_data(indev));
  int x = 0;
  int y = 0;
  bool pressed = false;
  if (self) self->poll_indev_touch(x, y, pressed);
  data->point.x = x;
  data->point.y = y;
  data->state = pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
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

void AppUi::persist_settings_async() {
  if (state_.settings_path.empty()) return;
  AppSettings snap;
  if (state_.settings_mutex) {
    std::lock_guard<std::mutex> lock(*state_.settings_mutex);
    snap = state_.settings;
  } else {
    snap = state_.settings;
  }
  {
    std::lock_guard<std::mutex> lock(settings_io_mutex_);
    if (!settings_io_thread_.joinable()) {
      settings_io_stop_ = false;
      settings_io_thread_ = std::thread([this]() {
        for (;;) {
          AppSettings job;
          std::string path;
          {
            std::unique_lock<std::mutex> lk(settings_io_mutex_);
            settings_io_cv_.wait(lk, [this]() {
              return settings_io_stop_ || pending_async_settings_.has_value();
            });
            if (settings_io_stop_ && !pending_async_settings_.has_value()) break;
            job = std::move(*pending_async_settings_);
            pending_async_settings_.reset();
            path = settings_io_path_;
          }
          if (!path.empty()) {
            Error err = job.save_to_file(path);
            if (!err.ok()) {
              Logger::instance().log(LogLevel::Warn, "settings",
                                     "async save failed (" + path + "): " + err.message);
            }
          }
        }
      });
    }
    settings_io_path_ = state_.settings_path;
    pending_async_settings_ = std::move(snap);
  }
  settings_io_cv_.notify_one();
}

void AppUi::stop_settings_io() {
  {
    std::lock_guard<std::mutex> lock(settings_io_mutex_);
    settings_io_stop_ = true;
  }
  settings_io_cv_.notify_all();
  if (settings_io_thread_.joinable()) settings_io_thread_.join();
  settings_io_stop_ = false;
}

bool AppUi::poll_indev_touch(int& out_x, int& out_y, bool& out_pressed) {
  TouchState ts{};
  if (svc_.display) svc_.display->poll_touch(ts);
  out_x = ts.x;
  out_y = ts.y;
  out_pressed = ts.pressed;
#if CRATEBRIDGE_HAVE_LVGL
  if (ts.pressed && !indev_prev_pressed_ && qlink_overlay_visible_ && qlink_overlay_) {
    lv_area_t coords{};
    lv_obj_get_coords(static_cast<lv_obj_t*>(qlink_overlay_), &coords);
    if (ts.x < coords.x1 || ts.x > coords.x2 || ts.y < coords.y1 || ts.y > coords.y2) {
      qlink_touched_mask_ = 0;
      qlink_hide_due_ms_ = 0;
      set_qlink_overlay_visible(false);
    }
  }
#endif
  indev_prev_pressed_ = ts.pressed;
  return true;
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
    std::shared_ptr<RemoteSource> src_hold;
    std::string skey = fallback_skey;
    if (viewing_tags_ && !tags_active_tag_key_.empty()) {
      std::string dummy_rel, prof_id, lroot;
      bool is_loc = false;
      std::string tskey;
      sample_source_and_rel_for_entry(i, tskey, dummy_rel, &is_loc, &prof_id, &lroot);
      if (is_loc && !lroot.empty()) {
        if (local_source_ && local_root_path_ == lroot) {
          src_hold = local_source_;
          src = src_hold.get();
        }
        skey = "local:" + lroot;
      } else if (!is_loc && !prof_id.empty()) {
        auto mit = mounted_sources_.find(prof_id);
        if (mit != mounted_sources_.end() && mit->second) {
          src_hold = mit->second;
          src = src_hold.get();
        }
        skey = "smb:" + prof_id;
      }
    } else {
      src_hold = current_browse_source_shared();
      src = src_hold.get();
    }
    if (!src) continue;
    std::string ck = make_peak_cache_key(skey, n);
    {
      std::lock_guard<std::mutex> lock(peak_mutex_);
      auto it = peak_cache_.find(ck);
      if (it != peak_cache_.end() && (it->second.loaded || it->second.failed)) continue;
    }
    jobs.push_back(PeakJob{src, std::move(src_hold), skey, n, gen});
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
        entry.peaks = compute_waveform_peaks(decoded.value, 512);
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
        if (selected_index_ >= 0 &&
            static_cast<std::size_t>(selected_index_) < entries_.size() &&
            entries_[static_cast<std::size_t>(selected_index_)].id == nid) {
          update_transport_labels();
        }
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
    const double pr = std::clamp(svc_.player->position_ratio(), 0.0, 1.0);
    if (active_screen_ == UiScreen::Stems && !stems_source_solo_ &&
        !stems_playing_stem_id_.empty()) {
      for (auto& st : stems_outputs_) {
        if (st.id == stems_playing_stem_id_) {
          st.playhead_ratio = static_cast<float>(pr);
          break;
        }
      }
    } else {
      last_stopped_ratio_ = pr;
      seek_ratio_ = static_cast<float>(pr);
    }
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
  if (svc_.player && (active_screen_ != UiScreen::Stems || stems_source_solo_)) {
    svc_.player->set_live_warp(state_.settings.warp,
                               static_cast<double>(pitch_override_semitones_));
  }
  if (active_screen_ == UiScreen::Stems && !stems_outputs_.empty()) {
    stems_rebake_pending_ = true;
    stems_rebake_due_ms_ = ui_clock_ms_ + 250u;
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

std::shared_ptr<RemoteSource> AppUi::current_browse_source_shared() const {
  if (active_kind_ == SourceKind::Local) {
    return local_source_;
  }
  if (!active_profile_id_.empty()) {
    auto it = mounted_sources_.find(active_profile_id_);
    if (it != mounted_sources_.end()) return it->second;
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
#ifndef _WIN32
  std::error_code bec;
  if (enable_boot) {
    fs::remove("/data/cratebridge-places.disabled", bec);
  }
#endif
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
    if (exit_rc == 0 && !enable_boot) {
      std::error_code dec;
      if (fs::is_directory("/data", dec)) {
        (void)atomic_write_text_file("/data/cratebridge-places.disabled", "1\n");
      }
    }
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
  last_ql_seek_ds_ = -999;
  last_ql_bpm_ = -999;
  last_ql_pitch_ = -999;
  last_ql_vol_pct_ = -999;
  last_ql_warp_on_ = -1;
  last_ql_bank_ = -1;
  last_ql_start_ds_ = -999;
  last_ql_end_ds_ = -999;
  last_ql_zoom_x10_ = -999;
  StemPipeline::sweep_stale_temp_dirs();
  stems_model_catalog_ = StemModelManager::scan_models();
  std::uint32_t buf_rows = std::min<std::uint32_t>(height, 160u);
  framebuffer_.assign(static_cast<std::size_t>(width) * buf_rows * 4u, 0);

#if CRATEBRIDGE_HAVE_LVGL
  lv_init();
  lv_display_t* disp = lv_display_create(static_cast<std::int32_t>(width),
                                         static_cast<std::int32_t>(height));
  lv_disp_ = disp;
  lv_display_set_default(disp);
  lv_display_set_user_data(disp, svc_.display);
  lv_display_set_flush_cb(disp, drm_flush_cb);
  lv_display_set_buffers(disp, framebuffer_.data(), nullptr,
                         static_cast<std::uint32_t>(framebuffer_.size()),
                         LV_DISPLAY_RENDER_MODE_PARTIAL);

  if (svc_.display && svc_.display->is_real_hardware_backend()) {
    lv_indev_t* indev = lv_indev_create();
    lv_indev_set_user_data(indev, this);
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

  if (svc_.display) svc_.display->set_qlink_bank_led(1);
  if (svc_.rawmidi) svc_.rawmidi->set_qlink_bank_leds(1);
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
        auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
        if (!self) return;
        self->confirm_unsaved_stems_before(StemsGuardAction::SwitchScreen,
                                            [self]() { self->select_favorites_view(); });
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
        auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
        if (!self) return;
        self->confirm_unsaved_stems_before(StemsGuardAction::SwitchScreen,
                                            [self]() { self->select_tags_view(); });
      },
      this);
  side_btn_tags_ = tags_btn;

  // Stems separation screen button directly below Tags.
  lv_obj_t* stems_side_btn = make_side_icon_btn(
      side, LV_SYMBOL_AUDIO, "Stems", kSideW2 - 24, 52, kColMuted,
      [](lv_event_t* e) {
        static_cast<AppUi*>(lv_event_get_user_data(e))->open_stems_screen();
      },
      this);
  side_btn_stems_ = stems_side_btn;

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
    self->confirm_unsaved_stems_before(StemsGuardAction::SwitchScreen, [self]() {
      self->probe_boot_persistence_state();
      self->set_screen(UiScreen::MountsVault);
    });
  });
  side_btn_web_ = add_side("Web Companion", [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    self->confirm_unsaved_stems_before(StemsGuardAction::SwitchScreen, [self]() {
      self->refresh_web_page();
      self->set_screen(UiScreen::WebCompanion);
    });
  });
  side_btn_diag_ = add_side("Diagnostics", [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    self->confirm_unsaved_stems_before(StemsGuardAction::SwitchScreen, [self]() {
      self->refresh_diagnostics();
      self->set_screen(UiScreen::Diagnostics);
    });
  });

  lv_obj_t* set_btn = static_cast<lv_obj_t*>(add_side("Settings", [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    self->confirm_unsaved_stems_before(StemsGuardAction::SwitchScreen, [self]() {
      self->update_settings_ui();
      self->set_screen(UiScreen::Settings);
    });
  }));
  side_btn_settings_ = set_btn;
  lv_obj_t* settings_dot = lv_obj_create(set_btn);
  lv_obj_set_size(settings_dot, 10, 10);
  lv_obj_set_style_bg_color(settings_dot, lv_color_hex(kColAccent), 0);
  lv_obj_set_style_bg_opa(settings_dot, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(settings_dot, 0, 0);
  lv_obj_set_style_radius(settings_dot, LV_RADIUS_CIRCLE, 0);
  lv_obj_align(settings_dot, LV_ALIGN_RIGHT_MID, -6, 0);
  lv_obj_set_hidden(settings_dot, true);
  side_settings_badge_ = settings_dot;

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
  lv_obj_t* copy_b = make_btn(brow_bar, "Copy", 88, 46, kColAccent, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->open_copy_destination_picker();
  }, this);
  copy_btn_ = copy_b;
  lv_obj_t* save_b = make_btn(brow_bar, "Save", 84, 46, kColBtn, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->open_save_baked_destination_picker();
  }, this);
  lv_obj_set_disabled(save_b, true);
  lv_obj_set_style_opa(save_b, LV_OPA_40, 0);
  save_btn_ = save_b;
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
  lv_obj_set_size(s_ta, 284, 42);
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
      self->persist_settings_async();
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
    self->persist_settings_async();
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
    self->persist_settings_async();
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
    self->persist_settings_async();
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

  // 4b) SETTINGS PANEL (clean, zero small inline help text)
  lv_obj_t* pset = make_center();
  panel_settings_ = pset;
  lv_obj_set_hidden(pset, true);
  lv_obj_set_scrollable(pset, false);

  lv_obj_t* shdr = make_lbl(pset, "SETTINGS", kColText);
  lv_obj_set_style_text_font(shdr, &lv_font_montserrat_20, 0);
  lv_obj_align(shdr, LV_ALIGN_TOP_LEFT, 0, 0);

  lv_obj_t* scard = lv_obj_create(pset);
  lv_obj_set_size(scard, kMainW2 - 24, 338);
  lv_obj_align(scard, LV_ALIGN_TOP_LEFT, 0, 44);
  lv_obj_set_style_bg_color(scard, lv_color_hex(kColCardHi), 0);
  lv_obj_set_style_bg_grad_color(scard, lv_color_hex(kColCard), 0);
  lv_obj_set_style_bg_grad_dir(scard, LV_GRAD_DIR_VER, 0);
  lv_obj_set_style_border_width(scard, 1, 0);
  lv_obj_set_style_border_color(scard, lv_color_hex(kColBorder), 0);
  lv_obj_set_style_radius(scard, 6, 0);
  lv_obj_set_style_pad_all(scard, 18, 0);
  lv_obj_set_scrollable(scard, false);

  std::string ver_str = "Version: v" + AppUpdater::current_version();
  lv_obj_t* sver = make_lbl(scard, ver_str.c_str(), kColText);
  lv_obj_set_style_text_font(sver, &lv_font_montserrat_20, 0);
  lv_obj_align(sver, LV_ALIGN_TOP_LEFT, 0, 0);
  settings_ver_label_ = sver;

  lv_obj_t* sstat = make_lbl(scard, "Up to date", kColMuted);
  lv_obj_set_style_text_font(sstat, &lv_font_montserrat_18, 0);
  lv_obj_set_width(sstat, kMainW2 - 64);
  lv_label_set_long_mode(sstat, LV_LABEL_LONG_MODE_WRAP);
  lv_obj_align(sstat, LV_ALIGN_TOP_LEFT, 0, 36);
  settings_status_label_ = sstat;

  lv_obj_t* sbar = lv_bar_create(scard);
  lv_obj_set_size(sbar, kMainW2 - 64, 10);
  lv_bar_set_range(sbar, 0, 100);
  lv_bar_set_value(sbar, 0, LV_ANIM_OFF);
  lv_obj_set_style_bg_color(sbar, lv_color_hex(kColPanel), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(sbar, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_bg_color(sbar, lv_color_hex(kColAccent), LV_PART_INDICATOR);
  lv_obj_set_style_bg_opa(sbar, LV_OPA_COVER, LV_PART_INDICATOR);
  lv_obj_set_style_radius(sbar, 4, LV_PART_MAIN);
  lv_obj_set_style_radius(sbar, 4, LV_PART_INDICATOR);
  lv_obj_align(sbar, LV_ALIGN_TOP_LEFT, 0, 74);
  lv_obj_set_hidden(sbar, true);
  settings_prog_bar_ = sbar;

  lv_obj_t* scheck = make_btn(scard, "Check Now", 160, 44, kColBtn, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->trigger_manual_update_check();
  }, this);
  lv_obj_align(scheck, LV_ALIGN_TOP_LEFT, 0, 96);
  settings_check_btn_ = scheck;

  lv_obj_t* sapply = make_btn(scard, "Update Now", 200, 44, kColAccent, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->start_update_download_or_apply();
  }, this);
  lv_obj_align(sapply, LV_ALIGN_TOP_LEFT, 174, 96);
  lv_obj_set_hidden(sapply, true);
  settings_apply_btn_ = sapply;
  settings_apply_btn_label_ = lv_obj_get_child(sapply, 0);

  lv_obj_t* sn_lbl = make_lbl(scard, "Update Notifications", kColText);
  lv_obj_set_style_text_font(sn_lbl, &lv_font_montserrat_18, 0);
  lv_obj_align(sn_lbl, LV_ALIGN_TOP_LEFT, 0, 166);

  lv_obj_t* sn_sw = lv_switch_create(scard);
  style_switch_crimson(sn_sw);
  if (state_.settings.update_notifications) lv_obj_add_state(sn_sw, LV_STATE_CHECKED);
  else lv_obj_remove_state(sn_sw, LV_STATE_CHECKED);
  lv_obj_align(sn_sw, LV_ALIGN_TOP_LEFT, 260, 162);
  lv_obj_add_event_cb(sn_sw, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    self->state_.settings.update_notifications =
        lv_obj_has_state(static_cast<lv_obj_t*>(self->settings_notif_sw_), LV_STATE_CHECKED);
    self->persist_settings_async();
  }, LV_EVENT_VALUE_CHANGED, this);
  settings_notif_sw_ = sn_sw;

  lv_obj_t* sa_lbl = make_lbl(scard, "Auto-Update", kColText);
  lv_obj_set_style_text_font(sa_lbl, &lv_font_montserrat_18, 0);
  lv_obj_align(sa_lbl, LV_ALIGN_TOP_LEFT, 0, 218);

  lv_obj_t* sa_sw = lv_switch_create(scard);
  style_switch_crimson(sa_sw);
  if (state_.settings.auto_update) lv_obj_add_state(sa_sw, LV_STATE_CHECKED);
  else lv_obj_remove_state(sa_sw, LV_STATE_CHECKED);
  lv_obj_align(sa_sw, LV_ALIGN_TOP_LEFT, 260, 214);
  lv_obj_add_event_cb(sa_sw, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    self->state_.settings.auto_update =
        lv_obj_has_state(static_cast<lv_obj_t*>(self->settings_auto_sw_), LV_STATE_CHECKED);
    self->persist_settings_async();
  }, LV_EVENT_VALUE_CHANGED, this);
  settings_auto_sw_ = sa_sw;

  lv_obj_t* ssys_lbl = make_lbl(scard, "Show System", kColText);
  lv_obj_set_style_text_font(ssys_lbl, &lv_font_montserrat_18, 0);
  lv_obj_align(ssys_lbl, LV_ALIGN_TOP_LEFT, 0, 270);

  lv_obj_t* ssys_sw = lv_switch_create(scard);
  style_switch_crimson(ssys_sw);
  if (state_.settings.show_system_drive) lv_obj_add_state(ssys_sw, LV_STATE_CHECKED);
  else lv_obj_remove_state(ssys_sw, LV_STATE_CHECKED);
  lv_obj_align(ssys_sw, LV_ALIGN_TOP_LEFT, 260, 266);
  lv_obj_add_event_cb(ssys_sw, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    self->state_.settings.show_system_drive =
        lv_obj_has_state(static_cast<lv_obj_t*>(self->settings_show_system_sw_), LV_STATE_CHECKED);
    self->persist_settings_async();
    self->rebuild_sidebar_drives();
    if (!self->state_.settings.show_system_drive &&
        self->active_kind_ == SourceKind::Local && self->local_root_path_ == "/synths") {
      self->select_source(SourceKind::Local);
    }
  }, LV_EVENT_VALUE_CHANGED, this);
  settings_show_system_sw_ = ssys_sw;

  lv_obj_t* exp_btn = make_btn(pset, "Export Settings", 190, 44, kColBtn, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->open_settings_export_picker();
  }, this);
  lv_obj_align(exp_btn, LV_ALIGN_TOP_LEFT, 0, 398);

  lv_obj_t* imp_btn = make_btn(pset, "Import Settings", 190, 44, kColBtn, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->open_settings_import_picker();
  }, this);
  lv_obj_align(imp_btn, LV_ALIGN_TOP_LEFT, 202, 398);

  lv_obj_t* un_btn = make_btn(pset, "Uninstall", 160, 44, kColDanger, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->show_uninstall_modal();
  }, this);
  lv_obj_align(un_btn, LV_ALIGN_TOP_RIGHT, -24, 398);

  // ---------------- UNINSTALL CONFIRMATION MODAL ----------------
  lv_obj_t* umod = lv_obj_create(scr);
  lv_obj_set_size(umod, 560, 236);
  lv_obj_center(umod);
  lv_obj_set_style_bg_color(umod, lv_color_hex(kColCard), 0);
  lv_obj_set_style_border_width(umod, 2, 0);
  lv_obj_set_style_border_color(umod, lv_color_hex(kColDanger), 0);
  lv_obj_set_style_radius(umod, 6, 0);
  lv_obj_set_style_pad_all(umod, 16, 0);
  lv_obj_set_scrollable(umod, false);
  lv_obj_set_hidden(umod, true);
  modal_uninstall_ = umod;

  lv_obj_t* u_hdr = make_lbl(umod, "Uninstall CrateBridge", kColText);
  lv_obj_set_style_text_font(u_hdr, &lv_font_montserrat_20, 0);
  lv_obj_align(u_hdr, LV_ALIGN_TOP_LEFT, 0, 0);

  lv_obj_t* u_msg = make_lbl(
      umod,
      "Remove CrateBridge add-ins and launcher files?\n"
      "Active add-ins remain in MPC memory until MPC is rebooted.",
      kColMuted);
  lv_obj_set_style_text_font(u_msg, &lv_font_montserrat_16, 0);
  lv_obj_set_width(u_msg, 524);
  lv_label_set_long_mode(u_msg, LV_LABEL_LONG_MODE_WRAP);
  lv_obj_align(u_msg, LV_ALIGN_TOP_LEFT, 0, 36);
  modal_uninstall_msg_ = u_msg;

  lv_obj_t* u_bar = lv_bar_create(umod);
  lv_obj_set_size(u_bar, 524, 14);
  lv_bar_set_range(u_bar, 0, 100);
  lv_bar_set_value(u_bar, 0, LV_ANIM_OFF);
  lv_obj_set_style_bg_color(u_bar, lv_color_hex(kColPanel), LV_PART_MAIN);
  lv_obj_set_style_bg_color(u_bar, lv_color_hex(kColAccent), LV_PART_INDICATOR);
  lv_obj_set_style_radius(u_bar, 3, LV_PART_MAIN);
  lv_obj_set_style_radius(u_bar, 3, LV_PART_INDICATOR);
  lv_obj_align(u_bar, LV_ALIGN_BOTTOM_LEFT, 0, -24);
  lv_obj_set_hidden(u_bar, true);
  modal_uninstall_bar_ = u_bar;

  lv_obj_t* u_keep = make_btn(umod, "Keep data & models", 196, 44, kColPanel, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->request_uninstall(false);
  }, this);
  lv_obj_align(u_keep, LV_ALIGN_BOTTOM_LEFT, 0, 0);
  modal_uninstall_keep_btn_ = u_keep;

  lv_obj_t* u_purge = make_btn(umod, "Delete all data", 172, 44, kColDanger, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->request_uninstall(true);
  }, this);
  lv_obj_align(u_purge, LV_ALIGN_BOTTOM_LEFT, 206, 0);
  modal_uninstall_purge_btn_ = u_purge;

  lv_obj_t* u_can = make_btn(umod, "Cancel", 124, 44, kColBtn, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->hide_uninstall_modal();
  }, this);
  lv_obj_align(u_can, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
  modal_uninstall_cancel_btn_ = u_can;

  // ---------------- REBOOT MPC REQUIRED MODAL ----------------
  lv_obj_t* rmod = lv_obj_create(scr);
  lv_obj_set_size(rmod, 460, 156);
  lv_obj_center(rmod);
  lv_obj_set_style_bg_color(rmod, lv_color_hex(kColCard), 0);
  lv_obj_set_style_border_width(rmod, 2, 0);
  lv_obj_set_style_border_color(rmod, lv_color_hex(kColWarn), 0);
  lv_obj_set_style_radius(rmod, 6, 0);
  lv_obj_set_style_pad_all(rmod, 20, 0);
  lv_obj_set_scrollable(rmod, false);
  lv_obj_set_hidden(rmod, true);
  modal_reboot_ = rmod;

  lv_obj_t* r_hdr = make_lbl(rmod, "Reboot MPC to finish update", kColText);
  lv_obj_set_style_text_font(r_hdr, &lv_font_montserrat_20, 0);
  lv_obj_align(r_hdr, LV_ALIGN_TOP_MID, 0, 8);

  lv_obj_t* r_exit = make_btn(rmod, "Exit", 140, 44, kColDanger, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->request_exit();
  }, this);
  lv_obj_align(r_exit, LV_ALIGN_BOTTOM_MID, 0, 0);

  // 5) STEMS PANEL
  lv_obj_t* ps = make_center();
  panel_stems_ = ps;
  lv_obj_set_hidden(ps, true);
  lv_obj_set_scrollable(ps, false);

  const int kStemsW = kMainW2 - 24;
  lv_obj_t* s_back = make_btn(ps, LV_SYMBOL_LEFT " Back", 82, 36, kColPanel, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->return_from_stems_to_caller();
  }, this);
  lv_obj_align(s_back, LV_ALIGN_TOP_LEFT, 0, 2);
  stems_back_btn_ = s_back;

  lv_obj_t* s_badge = make_lbl(ps, "", kColMuted);
  lv_obj_set_size(s_badge, 160, 22);
  lv_label_set_long_mode(s_badge, LV_LABEL_LONG_MODE_DOTS);
  lv_obj_set_style_text_font(s_badge, &lv_font_montserrat_14, 0);
  lv_obj_align(s_badge, LV_ALIGN_TOP_LEFT, 92, 10);
  stems_source_badge_ = s_badge;

  lv_obj_t* s_name = make_lbl(ps, "Select a sample", kColText);
  lv_obj_set_size(s_name, kStemsW - 392, 24);
  lv_label_set_long_mode(s_name, LV_LABEL_LONG_MODE_DOTS);
  lv_obj_set_style_text_font(s_name, &lv_font_montserrat_18, 0);
  lv_obj_align(s_name, LV_ALIGN_TOP_LEFT, 260, 7);
  stems_sample_label_ = s_name;

  lv_obj_t* s_chg = make_btn(ps, "Change", 120, 36, kColBtn, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    self->picker_filter_ = PickerFilter::AudioSamples;
    self->show_stems_picker_modal();
  }, this);
  lv_obj_align(s_chg, LV_ALIGN_TOP_RIGHT, 0, 2);
  stems_change_btn_ = s_chg;

  // Zoomable waveform with S/E markers and outside shade
  lv_obj_t* swf = lv_obj_create(ps);
  lv_obj_set_size(swf, kStemsW, 116);
  lv_obj_align(swf, LV_ALIGN_TOP_LEFT, 0, 46);
  lv_obj_set_style_bg_color(swf, lv_color_hex(0x0E0F12), 0);
  lv_obj_set_style_bg_opa(swf, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(swf, 1, 0);
  lv_obj_set_style_border_color(swf, lv_color_hex(kColBorder), 0);
  lv_obj_set_style_radius(swf, 4, 0);
  lv_obj_set_style_pad_all(swf, 0, 0);
  lv_obj_set_scrollable(swf, false);
  lv_obj_add_event_cb(swf, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    auto* wobj = static_cast<lv_obj_t*>(lv_event_get_target(e));
    lv_layer_t* layer = lv_event_get_layer(e);
    if (!self || !wobj || !layer) return;
    lv_area_t area;
    lv_obj_get_coords(wobj, &area);
    const int x0 = area.x1 + 4;
    const int x1 = area.x2 - 4;
    const int w = x1 - x0;
    const int h = area.y2 - area.y1 - 8;
    if (w <= 8 || h <= 8) return;
    const int mid_y = area.y1 + 4 + h / 2;

    lv_draw_fill_dsc_t fd;
    lv_draw_fill_dsc_init(&fd);
    fd.color = lv_color_hex(kColBorder);
    fd.opa = LV_OPA_COVER;
    lv_area_t cl{x0, mid_y, x1, mid_y};
    lv_draw_fill(layer, &fd, &cl);

    const float vs = std::clamp(self->stems_view_start_, 0.0f, 0.99f);
    const float ve = std::clamp(self->stems_view_end_, vs + 0.005f, 1.0f);
    const float vspan = ve - vs;

    const int bars = std::clamp(w / 4, 32, 260);
    if (!self->stems_source_decoded_.empty()) {
      const bool cache_hit =
          (!self->stems_vis_peaks_.empty() &&
           self->stems_vis_peaks_node_id_ == self->stems_node_.id &&
           std::abs(self->stems_vis_peaks_vs_ - vs) < 1e-4f &&
           std::abs(self->stems_vis_peaks_ve_ - ve) < 1e-4f &&
           self->stems_vis_peaks_bars_ == bars);
      if (!cache_hit) {
        const std::size_t tot = self->stems_source_decoded_.frames();
        std::size_t sf = static_cast<std::size_t>(vs * static_cast<float>(tot));
        std::size_t ef = std::max(sf + 1, static_cast<std::size_t>(ve * static_cast<float>(tot)));
        self->stems_vis_peaks_ = compute_waveform_peaks_range(
            self->stems_source_decoded_, sf, ef, static_cast<std::size_t>(bars));
        self->stems_vis_peaks_node_id_ = self->stems_node_.id;
        self->stems_vis_peaks_vs_ = vs;
        self->stems_vis_peaks_ve_ = ve;
        self->stems_vis_peaks_bars_ = bars;
      }
    } else if (!self->stems_source_peaks_.empty()) {
      self->stems_vis_peaks_.resize(static_cast<std::size_t>(bars));
      for (int b = 0; b < bars; ++b) {
        float r = vs + (static_cast<float>(b) / static_cast<float>(bars)) * vspan;
        std::size_t pidx = std::min(self->stems_source_peaks_.size() - 1,
                                    static_cast<std::size_t>(r * static_cast<float>(self->stems_source_peaks_.size())));
        self->stems_vis_peaks_[static_cast<std::size_t>(b)] = self->stems_source_peaks_[pidx];
      }
    } else {
      self->stems_vis_peaks_.clear();
    }
    const auto& vis_peaks = self->stems_vis_peaks_;

    if (!vis_peaks.empty()) {
      float stems_fpeak = 0.0f;
      for (const auto& pk : self->stems_source_peaks_) {
        stems_fpeak = std::max(stems_fpeak, std::max(std::abs(pk.min_val), std::abs(pk.max_val)));
      }
      draw_waveform_bars(layer, vis_peaks, x0, x1, mid_y, h / 2,
                         0.0f, 1.0f, kColAccent, LV_OPA_COVER,
                         static_cast<int>(vis_peaks.size()), true, stems_fpeak);
    }

    auto ratio_to_x = [&](float r) -> int {
      float t = (r - vs) / vspan;
      return x0 + static_cast<int>(std::llround(t * static_cast<float>(w)));
    };
    const int sx = ratio_to_x(self->stems_start_ratio_);
    const int ex = ratio_to_x(self->stems_end_ratio_);

    // Shade regions outside [S, E]
    fd.color = lv_color_hex(0x050507);
    fd.opa = LV_OPA_60;
    if (sx > x0) {
      lv_area_t left_shade{x0, area.y1 + 2, std::min(x1, sx), area.y2 - 2};
      lv_draw_fill(layer, &fd, &left_shade);
    }
    if (ex < x1) {
      lv_area_t right_shade{std::max(x0, ex), area.y1 + 2, x1, area.y2 - 2};
      lv_draw_fill(layer, &fd, &right_shade);
    }

    // Playhead (source only)
    if (self->stems_has_sample_ && self->stems_source_meta_.duration_sec > 0.0) {
      float pr = self->seek_ratio_;
      if (self->stems_source_solo_ && self->svc_.player && self->svc_.player->is_playing() &&
          self->svc_.player->loaded_node_id() == "__stems_src__") {
        pr = static_cast<float>(self->svc_.player->position_ratio());
      }
      int px = ratio_to_x(pr);
      if (px >= x0 && px <= x1) {
        fd.color = lv_color_hex(kColText);
        fd.opa = LV_OPA_COVER;
        lv_area_t ph{px, area.y1 + 2, std::min(x1, px + 2), area.y2 - 2};
        lv_draw_fill(layer, &fd, &ph);
      }
    }

    // S and E vertical markers + pill heads
    auto draw_marker = [&](int mx, std::uint32_t col, const char* letter) {
      if (mx < x0 - 2 || mx > x1 + 2) return;
      int cx = std::clamp(mx, x0, x1);
      fd.color = lv_color_hex(col);
      fd.opa = LV_OPA_COVER;
      lv_area_t line_r{std::max(x0, cx - 1), area.y1 + 2, std::min(x1, cx + 2), area.y2 - 2};
      lv_draw_fill(layer, &fd, &line_r);
      lv_area_t badge_r{std::clamp(cx - 13, x0, x1 - 26), area.y1 + 2,
                        std::clamp(cx + 13, x0 + 26, x1), area.y1 + 22};
      lv_draw_fill(layer, &fd, &badge_r);
      lv_draw_label_dsc_t ld;
      lv_draw_label_dsc_init(&ld);
      ld.color = lv_color_hex(0x0B0B0C);
      ld.font = &lv_font_montserrat_14;
      ld.align = LV_TEXT_ALIGN_CENTER;
      ld.text = letter;
      lv_area_t ta{badge_r.x1, badge_r.y1 + 2, badge_r.x2, badge_r.y2};
      lv_draw_label(layer, &ld, &ta);
    };
    draw_marker(sx, kColPlayBorder, "S");
    draw_marker(ex, kColAccentHi, "E");
  }, LV_EVENT_DRAW_MAIN, this);

  auto stems_wf_touch = [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    auto* wobj = static_cast<lv_obj_t*>(lv_event_get_target(e));
    if (!self || !wobj || !self->stems_has_sample_) return;
    lv_indev_t* indev = lv_indev_active();
    if (!indev) return;
    lv_point_t pt{};
    lv_indev_get_point(indev, &pt);
    lv_area_t area;
    lv_obj_get_coords(wobj, &area);
    const int x0 = area.x1 + 4;
    const int x1 = area.x2 - 4;
    const int w = x1 - x0;
    if (w <= 8) return;
    const float vs = std::clamp(self->stems_view_start_, 0.0f, 0.99f);
    const float ve = std::clamp(self->stems_view_end_, vs + 0.005f, 1.0f);
    const float vspan = ve - vs;
    auto x_to_ratio = [&](int x) -> float {
      float t = std::clamp(static_cast<float>(x - x0) / static_cast<float>(w), 0.0f, 1.0f);
      return std::clamp(vs + t * vspan, 0.0f, 1.0f);
    };
    auto ratio_to_x = [&](float r) -> int {
      return x0 + static_cast<int>(std::llround(((r - vs) / vspan) * static_cast<float>(w)));
    };
    float min_span = 0.005f;
    if (self->stems_source_meta_.duration_sec > 0.05) {
      min_span = std::max(0.005f, static_cast<float>(0.05 / self->stems_source_meta_.duration_sec));
    }

    const lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_PRESSED) {
      const int sx = ratio_to_x(self->stems_start_ratio_);
      const int ex = ratio_to_x(self->stems_end_ratio_);
      const int hit = AppUi::hit_test_trim_marker(pt.x, sx, ex, 24);
      self->stems_wave_drag_mode_ = (hit != 0) ? hit : 3;
      self->stems_press_x_ = pt.x;
      self->stems_pan_start_vs_ = vs;
      self->stems_pan_decided_ = false;
      if (hit == 0 && vspan < 0.999f) {
        return;
      }
    }
    if (self->stems_wave_drag_mode_ == 0) return;
    if (self->stems_wave_drag_mode_ == 3 && vspan < 0.999f) {
      const int dx = pt.x - self->stems_press_x_;
      if (code == LV_EVENT_PRESSING) {
        if (!self->stems_pan_decided_ && std::abs(dx) > 8) {
          self->stems_pan_decided_ = true;
        }
        if (self->stems_pan_decided_) {
          const float delta_r = -static_cast<float>(dx) / static_cast<float>(w) * vspan;
          const float ns = std::clamp(self->stems_pan_start_vs_ + delta_r,
                                      0.0f, std::max(0.0f, 1.0f - vspan));
          self->stems_view_start_ = ns;
          self->stems_view_end_ = std::min(1.0f, ns + vspan);
          lv_obj_invalidate(wobj);
        }
        return;
      }
      if (code == LV_EVENT_RELEASED) {
        if (!self->stems_pan_decided_) {
          float r = x_to_ratio(pt.x);
          self->seek_ratio_ = std::clamp(r, self->stems_start_ratio_, self->stems_end_ratio_);
          self->last_stopped_ratio_ = static_cast<double>(self->seek_ratio_);
          self->stems_zoom_anchor_ = StemsZoomAnchor::Playhead;
          if (self->stems_source_solo_ && self->svc_.player &&
              self->svc_.player->loaded_node_id() == "__stems_src__" &&
              self->svc_.player->metadata().duration_sec > 0.0) {
            self->svc_.player->seek(static_cast<double>(self->seek_ratio_) *
                                    self->svc_.player->metadata().duration_sec);
          }
          lv_obj_invalidate(wobj);
        }
        self->stems_wave_drag_mode_ = 0;
        self->stems_pan_decided_ = false;
      }
      return;
    }
    float r = x_to_ratio(pt.x);
    if (self->stems_wave_drag_mode_ == 1) {
      self->stems_start_ratio_ = std::clamp(r, 0.0f, std::max(0.0f, self->stems_end_ratio_ - min_span));
      self->stems_zoom_anchor_ = StemsZoomAnchor::StartMarker;
      self->seek_ratio_ = std::clamp(self->seek_ratio_, self->stems_start_ratio_, self->stems_end_ratio_);
      if (self->stems_source_solo_ && self->svc_.player) {
        self->svc_.player->set_playback_region_ratios(self->stems_start_ratio_, self->stems_end_ratio_);
      }
      if (!self->stems_outputs_.empty()) self->stems_need_reseparate_ = true;
      self->update_stems_controls_ui();
    } else if (self->stems_wave_drag_mode_ == 2) {
      self->stems_end_ratio_ = std::clamp(r, std::min(1.0f, self->stems_start_ratio_ + min_span), 1.0f);
      self->stems_zoom_anchor_ = StemsZoomAnchor::EndMarker;
      self->seek_ratio_ = std::clamp(self->seek_ratio_, self->stems_start_ratio_, self->stems_end_ratio_);
      if (self->stems_source_solo_ && self->svc_.player) {
        self->svc_.player->set_playback_region_ratios(self->stems_start_ratio_, self->stems_end_ratio_);
      }
      if (!self->stems_outputs_.empty()) self->stems_need_reseparate_ = true;
      self->update_stems_controls_ui();
    } else if (self->stems_wave_drag_mode_ == 3) {
      self->seek_ratio_ = std::clamp(r, self->stems_start_ratio_, self->stems_end_ratio_);
      self->last_stopped_ratio_ = static_cast<double>(self->seek_ratio_);
      self->stems_zoom_anchor_ = StemsZoomAnchor::Playhead;
      if (self->stems_source_solo_ && self->svc_.player &&
          self->svc_.player->loaded_node_id() == "__stems_src__" &&
          self->svc_.player->metadata().duration_sec > 0.0) {
        self->svc_.player->seek(static_cast<double>(self->seek_ratio_) *
                                self->svc_.player->metadata().duration_sec);
      }
    }
    lv_obj_invalidate(wobj);
    if (code == LV_EVENT_RELEASED) {
      self->stems_wave_drag_mode_ = 0;
      self->stems_pan_decided_ = false;
    }
  };
  lv_obj_add_event_cb(swf, stems_wf_touch, LV_EVENT_PRESSED, this);
  lv_obj_add_event_cb(swf, stems_wf_touch, LV_EVENT_PRESSING, this);
  lv_obj_add_event_cb(swf, stems_wf_touch, LV_EVENT_RELEASED, this);
  stems_wave_panel_ = swf;

  // Stems Controls Row
  lv_obj_t* algo_dd = lv_dropdown_create(ps);
  lv_obj_set_size(algo_dd, 230, 38);
  lv_obj_set_style_bg_color(algo_dd, lv_color_hex(kColCard), 0);
  lv_obj_set_style_text_color(algo_dd, lv_color_hex(kColText), 0);
  lv_obj_set_style_border_width(algo_dd, 1, 0);
  lv_obj_set_style_border_color(algo_dd, lv_color_hex(kColBorder), 0);
  lv_obj_set_style_radius(algo_dd, 5, 0);
  lv_obj_align(algo_dd, LV_ALIGN_TOP_LEFT, 0, 170);
  lv_obj_add_event_cb(algo_dd, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    auto* dd = static_cast<lv_obj_t*>(lv_event_get_target(e));
    if (!self || !dd) return;
    std::uint32_t sel = lv_dropdown_get_selected(dd);
    if (sel < self->stems_algo_ids_.size()) {
      self->state_.settings.stems_algorithm = self->stems_algo_ids_[sel];
      self->persist_settings_async();
      if (!self->stems_outputs_.empty()) self->stems_need_reseparate_ = true;
      self->update_stems_controls_ui();
    }
  }, LV_EVENT_VALUE_CHANGED, this);
  stems_algo_dd_ = algo_dd;

  lv_obj_t* mod_b = make_btn(ps, "Models", 84, 38, kColCard, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->show_stems_models_modal();
  }, this);
  lv_obj_align(mod_b, LV_ALIGN_TOP_LEFT, 238, 170);
  stems_models_btn_ = mod_b;

  lv_obj_t* ql_b = make_btn(ps, "Quality: Fast", 116, 38, kColBtn, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    if (!self) return;
    self->state_.settings.stems_quality =
        (self->state_.settings.stems_quality == "hq") ? "fast" : "hq";
    self->persist_settings_async();
    if (!self->stems_outputs_.empty()) self->stems_need_reseparate_ = true;
    self->update_stems_controls_ui();
  }, this);
  lv_obj_align(ql_b, LV_ALIGN_TOP_LEFT, 330, 170);
  stems_quality_btn_ = ql_b;
  stems_quality_btn_label_ = lv_obj_get_child(ql_b, 0);

  lv_obj_t* sp_bar = lv_bar_create(ps);
  lv_obj_set_size(sp_bar, 220, 8);
  lv_bar_set_range(sp_bar, 0, 100);
  lv_bar_set_value(sp_bar, 0, LV_ANIM_OFF);
  lv_obj_set_style_bg_color(sp_bar, lv_color_hex(kColBorder), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(sp_bar, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_radius(sp_bar, 4, LV_PART_MAIN);
  lv_obj_set_style_bg_color(sp_bar, lv_color_hex(kColAccent), LV_PART_INDICATOR);
  lv_obj_set_style_bg_opa(sp_bar, LV_OPA_COVER, LV_PART_INDICATOR);
  lv_obj_set_style_radius(sp_bar, 4, LV_PART_INDICATOR);
  lv_obj_align(sp_bar, LV_ALIGN_TOP_LEFT, 454, 176);
  lv_obj_set_hidden(sp_bar, true);
  stems_prog_bar_ = sp_bar;

  lv_obj_t* sp_lbl = make_lbl(ps, "", kColMuted);
  lv_obj_set_size(sp_lbl, 220, 20);
  lv_label_set_long_mode(sp_lbl, LV_LABEL_LONG_MODE_DOTS);
  lv_obj_set_style_text_font(sp_lbl, &lv_font_montserrat_14, 0);
  lv_obj_align(sp_lbl, LV_ALIGN_TOP_LEFT, 454, 188);
  stems_prog_lbl_ = sp_lbl;

  lv_obj_t* can_b = make_btn(ps, "Cancel", 84, 38, kColDanger, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->cancel_stems_separation();
  }, this);
  lv_obj_align(can_b, LV_ALIGN_TOP_RIGHT, -150, 170);
  lv_obj_set_hidden(can_b, true);
  stems_cancel_btn_ = can_b;

  lv_obj_t* sep_b = make_btn(ps, "Separate", 142, 38, kColAccent, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->start_stems_separation(false);
  }, this);
  lv_obj_align(sep_b, LV_ALIGN_TOP_RIGHT, 0, 170);
  stems_sep_btn_ = sep_b;
  stems_sep_btn_label_ = lv_obj_get_child(sep_b, 0);

  // Scrollable stem outputs list
  lv_obj_t* sout = lv_obj_create(ps);
  lv_obj_set_size(sout, kStemsW, 334);
  lv_obj_align(sout, LV_ALIGN_TOP_LEFT, 0, 218);
  lv_obj_set_style_bg_color(sout, lv_color_hex(0x0D0D0F), 0);
  lv_obj_set_style_bg_opa(sout, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(sout, 1, 0);
  lv_obj_set_style_border_color(sout, lv_color_hex(kColBorder), 0);
  lv_obj_set_style_radius(sout, 4, 0);
  lv_obj_set_style_pad_all(sout, 8, 0);
  lv_obj_set_style_pad_row(sout, 8, 0);
  lv_obj_set_flex_flow(sout, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_scroll_dir(sout, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(sout, LV_SCROLLBAR_MODE_AUTO);
  stems_output_list_ = sout;

  lv_obj_t* sf_lbl = make_lbl(ps, "", kColMuted);
  lv_obj_set_size(sf_lbl, kStemsW - 160, 22);
  lv_label_set_long_mode(sf_lbl, LV_LABEL_LONG_MODE_DOTS);
  lv_obj_set_style_text_font(sf_lbl, &lv_font_montserrat_14, 0);
  lv_obj_align(sf_lbl, LV_ALIGN_BOTTOM_LEFT, 0, -8);
  stems_footer_status_lbl_ = sf_lbl;

  lv_obj_t* sa_b = make_btn(ps, "Save All", 142, 38, kColAccent, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    if (!self) return;
    bool any = false;
    for (const auto& s : self->stems_outputs_) {
      if (!s.discarded && !s.saved) {
        any = true;
        break;
      }
    }
    if (!any) {
      self->stems_footer_status_ = "No unsaved stems to export.";
      self->update_stems_controls_ui();
      return;
    }
    self->copy_dest_purpose_ = CopyDestPurpose::StemsSaveAll;
    self->show_copy_dest_modal();
  }, this);
  lv_obj_align(sa_b, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
  stems_save_all_btn_ = sa_b;
  rebuild_stems_algo_dropdown();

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
    self->persist_settings_async();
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
      char logbuf[256];
      std::string sample_base;
      if (self->svc_.player) {
        sample_base = std::filesystem::path(self->svc_.player->loaded_node_id()).filename().string();
      }
      std::snprintf(logbuf, sizeof(logbuf),
                    "file=%s key_toggle=%s orig_key=%s src=%s conf=%.2f semi=%.2f",
                    sample_base.empty() ? "(none)" : sample_base.c_str(),
                    self->state_.settings.warp.pitch_warp_enabled ? "ON" : "OFF",
                    sinfo.key.empty() ? "(none)" : sinfo.key.c_str(),
                    to_string(sinfo.key_source).c_str(),
                    static_cast<double>(sinfo.key_confidence),
                    lp.semitone_shift);
      Logger::instance().log(LogLevel::Info, "warp", logbuf);
    }
    self->on_live_warp_param_changed(false);
    self->persist_settings_async();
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

  // ---------------- COPY DESTINATION PICKER MODAL (2-step mini browser + optional filename) ----------------
  lv_obj_t* cd = lv_obj_create(scr);
  lv_obj_set_size(cd, 580, 444);
  lv_obj_center(cd);
  lv_obj_set_style_bg_color(cd, lv_color_hex(kColCard), 0);
  lv_obj_set_style_border_width(cd, 2, 0);
  lv_obj_set_style_border_color(cd, lv_color_hex(kColAccent), 0);
  lv_obj_set_style_radius(cd, 5, 0);
  lv_obj_set_style_pad_all(cd, 14, 0);
  lv_obj_set_scrollable(cd, false);
  lv_obj_set_hidden(cd, true);
  modal_copy_dest_ = cd;

  lv_obj_t* cd_hdr = make_lbl(cd, "Copy", kColText);
  lv_obj_set_style_text_font(cd_hdr, &lv_font_montserrat_20, 0);
  lv_obj_align(cd_hdr, LV_ALIGN_TOP_LEFT, 0, 2);
  modal_copy_title_ = cd_hdr;

  lv_obj_t* cd_nf = make_btn(cd, LV_SYMBOL_PLUS " Folder", 112, 34, kColPanel, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->begin_copy_dest_new_folder();
  }, this);
  lv_obj_align(cd_nf, LV_ALIGN_TOP_RIGHT, -112, 0);
  lv_obj_set_hidden(cd_nf, true);
  modal_copy_new_folder_btn_ = cd_nf;

  lv_obj_t* cd_back = make_btn(cd, LV_SYMBOL_LEFT " Back", 104, 34, kColPanel, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    if (!self || !self->copy_step_folders_) return;
    self->cancel_copy_dest_new_folder();
    self->copy_dest_error_.clear();
    if (self->copy_dest_cur_dir_.empty()) {
      self->copy_step_folders_ = false;
      self->copy_dest_selected_dir_.clear();
      self->copy_dest_last_tap_dir_.clear();
      self->copy_dest_last_tap_ms_ = 0;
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
  lv_obj_set_size(cd_list, 548, 240);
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

  lv_obj_t* cd_name_ta = lv_textarea_create(cd);
  style_textarea(cd_name_ta);
  lv_obj_set_size(cd_name_ta, 548, 40);
  lv_textarea_set_placeholder_text(cd_name_ta, "Filename (.wav)");
  lv_obj_align(cd_name_ta, LV_ALIGN_TOP_LEFT, 0, 310);
  lv_obj_add_event_cb(cd_name_ta, [](lv_event_t* e) {
    if (lv_event_get_code(e) == LV_EVENT_FOCUSED) {
      auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
      self->show_keyboard_for(lv_event_get_target(e), false);
    }
  }, LV_EVENT_FOCUSED, this);
  lv_obj_set_hidden(cd_name_ta, true);
  modal_copy_name_ta_ = cd_name_ta;

  lv_obj_t* cd_folder_ta = lv_textarea_create(cd);
  style_textarea(cd_folder_ta);
  lv_obj_set_size(cd_folder_ta, 548, 40);
  lv_textarea_set_placeholder_text(cd_folder_ta, "Folder name");
  lv_obj_align(cd_folder_ta, LV_ALIGN_TOP_LEFT, 0, 310);
  lv_obj_add_event_cb(cd_folder_ta, [](lv_event_t* e) {
    if (lv_event_get_code(e) == LV_EVENT_FOCUSED) {
      auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
      self->show_keyboard_for(lv_event_get_target(e), false);
    }
  }, LV_EVENT_FOCUSED, this);
  lv_obj_set_hidden(cd_folder_ta, true);
  modal_copy_folder_ta_ = cd_folder_ta;

  lv_obj_t* cd_cancel = make_btn(cd, "Cancel", 140, 44, kColPanel, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    if (!self) return;
    if (self->copy_creating_folder_) {
      self->cancel_copy_dest_new_folder();
      self->rebuild_copy_dest_modal_contents();
      return;
    }
    self->hide_copy_dest_modal();
  }, this);
  lv_obj_align(cd_cancel, LV_ALIGN_BOTTOM_LEFT, 0, 0);

  lv_obj_t* cd_vchk = lv_checkbox_create(cd);
  lv_checkbox_set_text(cd_vchk, "Include Vault");
  lv_obj_set_style_text_color(cd_vchk, lv_color_hex(kColText), 0);
  lv_obj_set_style_text_font(cd_vchk, &lv_font_montserrat_14, 0);
  lv_obj_set_style_bg_color(cd_vchk, lv_color_hex(kColAccent), LV_PART_INDICATOR | LV_STATE_CHECKED);
  lv_obj_set_style_border_color(cd_vchk, lv_color_hex(kColAccent), LV_PART_INDICATOR | LV_STATE_CHECKED);
  lv_obj_align(cd_vchk, LV_ALIGN_BOTTOM_MID, -6, -10);
  lv_obj_set_hidden(cd_vchk, true);
  modal_copy_vault_chk_ = cd_vchk;

  lv_obj_t* cd_here = make_btn(cd, "Copy here", 160, 44, kColAccent, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    if (!self) return;
    if (self->copy_creating_folder_) {
      self->commit_copy_dest_new_folder();
      return;
    }
    self->commit_copy_here();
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

  // ---------------- STEMS MODELS MODAL ----------------
  lv_obj_t* smm = lv_obj_create(scr);
  lv_obj_set_size(smm, 720, 520);
  lv_obj_center(smm);
  lv_obj_set_style_bg_color(smm, lv_color_hex(kColCard), 0);
  lv_obj_set_style_border_width(smm, 2, 0);
  lv_obj_set_style_border_color(smm, lv_color_hex(kColAccent), 0);
  lv_obj_set_style_radius(smm, 6, 0);
  lv_obj_set_style_pad_all(smm, 14, 0);
  lv_obj_set_scrollable(smm, false);
  lv_obj_set_hidden(smm, true);
  modal_stems_models_ = smm;

  lv_obj_t* sm_hdr = make_lbl(smm, "Stem Models", kColText);
  lv_obj_set_style_text_font(sm_hdr, &lv_font_montserrat_20, 0);
  lv_obj_align(sm_hdr, LV_ALIGN_TOP_LEFT, 0, 2);

  lv_obj_t* sm_rescan = make_btn(smm, "Check Updates", 148, 36, kColPanel, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    if (!self) return;
    self->stems_model_catalog_ = StemModelManager::scan_models(
        self->stems_catalog_specs_.empty() ? StemModelManager::builtin_catalog()
                                           : self->stems_catalog_specs_,
        LocalSource::discover_drives(), self->stems_runtime_spec_);
    self->stems_runtime_status_ = StemModelManager::scan_runtime(self->stems_runtime_spec_);
    self->rebuild_stems_algo_dropdown();
    self->rebuild_stems_models_modal();
    self->refresh_stems_manifest_async(false);
  }, this);
  lv_obj_align(sm_rescan, LV_ALIGN_TOP_RIGHT, -120, 0);

  lv_obj_t* sm_close = make_btn(smm, "Close", 110, 36, kColPanel, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->hide_stems_models_modal();
  }, this);
  lv_obj_align(sm_close, LV_ALIGN_TOP_RIGHT, 0, 0);

  lv_obj_t* sm_list = lv_obj_create(smm);
  lv_obj_set_size(sm_list, 688, 390);
  lv_obj_align(sm_list, LV_ALIGN_TOP_LEFT, 0, 48);
  lv_obj_set_style_bg_color(sm_list, lv_color_hex(kColBg), 0);
  lv_obj_set_style_border_width(sm_list, 1, 0);
  lv_obj_set_style_border_color(sm_list, lv_color_hex(kColBorder), 0);
  lv_obj_set_style_radius(sm_list, 4, 0);
  lv_obj_set_style_pad_all(sm_list, 8, 0);
  lv_obj_set_style_pad_row(sm_list, 8, 0);
  lv_obj_set_flex_flow(sm_list, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_scroll_dir(sm_list, LV_DIR_VER);
  modal_stems_models_list_ = sm_list;

  lv_obj_t* sm_bar = lv_bar_create(smm);
  lv_obj_set_size(sm_bar, 688, 8);
  lv_bar_set_range(sm_bar, 0, 100);
  lv_bar_set_value(sm_bar, 0, LV_ANIM_OFF);
  lv_obj_set_style_bg_color(sm_bar, lv_color_hex(kColBorder), LV_PART_MAIN);
  lv_obj_set_style_bg_color(sm_bar, lv_color_hex(kColAccent), LV_PART_INDICATOR);
  lv_obj_align(sm_bar, LV_ALIGN_BOTTOM_LEFT, 0, -28);
  lv_obj_set_hidden(sm_bar, true);
  modal_stems_models_bar_ = sm_bar;

  lv_obj_t* sm_st = make_lbl(smm, "", kColMuted);
  lv_obj_set_size(sm_st, 688, 22);
  lv_label_set_long_mode(sm_st, LV_LABEL_LONG_MODE_DOTS);
  lv_obj_set_style_text_font(sm_st, &lv_font_montserrat_14, 0);
  lv_obj_align(sm_st, LV_ALIGN_BOTTOM_LEFT, 0, 0);
  modal_stems_models_status_ = sm_st;

  // ---------------- STEMS SAMPLE PICKER MODAL ----------------
  lv_obj_t* spk = lv_obj_create(scr);
  lv_obj_set_size(spk, 760, 540);
  lv_obj_center(spk);
  lv_obj_set_style_bg_color(spk, lv_color_hex(kColCard), 0);
  lv_obj_set_style_border_width(spk, 2, 0);
  lv_obj_set_style_border_color(spk, lv_color_hex(kColAccent), 0);
  lv_obj_set_style_radius(spk, 6, 0);
  lv_obj_set_style_pad_all(spk, 14, 0);
  lv_obj_set_scrollable(spk, false);
  lv_obj_set_hidden(spk, true);
  modal_stems_picker_ = spk;

  lv_obj_t* pk_hdr = make_lbl(spk, "Select Sample", kColText);
  lv_obj_set_style_text_font(pk_hdr, &lv_font_montserrat_20, 0);
  lv_obj_align(pk_hdr, LV_ALIGN_TOP_LEFT, 0, 2);
  modal_stems_picker_title_ = pk_hdr;

  lv_obj_t* pk_back = make_btn(spk, LV_SYMBOL_LEFT " Back", 104, 34, kColPanel, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    if (!self || self->stems_pick_mode_ == StemsPickMode::RootList) return;
    self->stems_pick_selected_id_.clear();
    self->stems_pick_last_tap_id_.clear();
    self->stems_pick_last_tap_ms_ = 0;
    if (self->stems_pick_mode_ == StemsPickMode::Favorites ||
        self->stems_pick_mode_ == StemsPickMode::TagsFolders) {
      self->stems_pick_mode_ = StemsPickMode::RootList;
      self->stems_pick_return_mode_ = StemsPickMode::RootList;
      self->stems_pick_entry_dir_.clear();
      self->stems_pick_folders_ = false;
      self->stems_pick_gen_++;
      self->rebuild_stems_picker_contents();
    } else if (self->stems_pick_mode_ == StemsPickMode::TagSamples) {
      self->stems_pick_mode_ = StemsPickMode::TagsFolders;
      self->stems_pick_return_mode_ = StemsPickMode::RootList;
      self->stems_pick_entry_dir_.clear();
      self->stems_pick_tag_key_.clear();
      self->stems_pick_tag_name_.clear();
      self->stems_pick_gen_++;
      self->rebuild_stems_picker_contents();
    } else if (self->stems_pick_return_mode_ != StemsPickMode::RootList &&
               self->stems_pick_cur_dir_ == self->stems_pick_entry_dir_) {
      self->stems_pick_mode_ = self->stems_pick_return_mode_;
      self->stems_pick_return_mode_ = StemsPickMode::RootList;
      self->stems_pick_entry_dir_.clear();
      self->stems_pick_cur_dir_.clear();
      self->stems_pick_entries_.clear();
      self->stems_pick_gen_++;
      self->rebuild_stems_picker_contents();
    } else if (self->stems_pick_cur_dir_.empty()) {
      self->stems_pick_mode_ = (self->stems_pick_return_mode_ != StemsPickMode::RootList)
                                   ? self->stems_pick_return_mode_
                                   : StemsPickMode::RootList;
      self->stems_pick_return_mode_ = StemsPickMode::RootList;
      self->stems_pick_entry_dir_.clear();
      self->stems_pick_folders_ = (self->stems_pick_mode_ != StemsPickMode::RootList);
      self->stems_pick_gen_++;
      self->rebuild_stems_picker_contents();
    } else {
      auto slash = self->stems_pick_cur_dir_.find_last_of('/');
      std::string parent =
          (slash == std::string::npos) ? std::string{} : self->stems_pick_cur_dir_.substr(0, slash);
      self->open_stems_picker_folder(self->stems_pick_is_local_, self->stems_pick_root_id_,
                                     self->stems_pick_label_, parent,
                                     self->stems_pick_return_mode_, self->stems_pick_entry_dir_);
    }
  }, this);
  lv_obj_align(pk_back, LV_ALIGN_TOP_RIGHT, -112, 0);
  lv_obj_set_hidden(pk_back, true);
  modal_stems_picker_back_btn_ = pk_back;

  lv_obj_t* pk_close = make_btn(spk, "Close", 100, 34, kColPanel, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->hide_stems_picker_modal();
  }, this);
  lv_obj_align(pk_close, LV_ALIGN_TOP_RIGHT, 0, 0);

  lv_obj_t* pk_path = make_lbl(spk, "Select source", kColMuted);
  lv_obj_set_size(pk_path, 728, 22);
  lv_label_set_long_mode(pk_path, LV_LABEL_LONG_MODE_DOTS);
  lv_obj_set_style_text_font(pk_path, &lv_font_montserrat_14, 0);
  lv_obj_align(pk_path, LV_ALIGN_TOP_LEFT, 0, 42);
  modal_stems_picker_path_ = pk_path;

  lv_obj_t* pk_list = lv_obj_create(spk);
  lv_obj_set_size(pk_list, 728, 434);
  lv_obj_align(pk_list, LV_ALIGN_TOP_LEFT, 0, 72);
  lv_obj_set_style_bg_color(pk_list, lv_color_hex(kColBg), 0);
  lv_obj_set_style_border_width(pk_list, 1, 0);
  lv_obj_set_style_border_color(pk_list, lv_color_hex(kColBorder), 0);
  lv_obj_set_style_radius(pk_list, 4, 0);
  lv_obj_set_style_pad_all(pk_list, 8, 0);
  lv_obj_set_style_pad_row(pk_list, 6, 0);
  lv_obj_set_flex_flow(pk_list, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_scroll_dir(pk_list, LV_DIR_VER);
  modal_stems_picker_list_ = pk_list;

  // ---------------- STEMS CONFIRMATION MODAL ----------------
  lv_obj_t* scm = lv_obj_create(scr);
  lv_obj_set_size(scm, 480, 196);
  lv_obj_center(scm);
  lv_obj_set_style_bg_color(scm, lv_color_hex(kColCard), 0);
  lv_obj_set_style_border_width(scm, 2, 0);
  lv_obj_set_style_border_color(scm, lv_color_hex(kColAccent), 0);
  lv_obj_set_style_radius(scm, 5, 0);
  lv_obj_set_style_pad_all(scm, 14, 0);
  lv_obj_set_scrollable(scm, false);
  lv_obj_set_hidden(scm, true);
  modal_stems_confirm_ = scm;

  lv_obj_t* sc_lbl = make_lbl(scm, "Discard unsaved stems?", kColText);
  lv_obj_set_style_text_font(sc_lbl, &lv_font_montserrat_18, 0);
  lv_obj_set_width(sc_lbl, 448);
  lv_label_set_long_mode(sc_lbl, LV_LABEL_LONG_MODE_WRAP);
  lv_obj_align(sc_lbl, LV_ALIGN_TOP_LEFT, 0, 8);
  modal_stems_confirm_label_ = sc_lbl;

  lv_obj_t* sc_cancel = make_btn(scm, "Cancel", 150, 44, kColPanel, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->hide_stems_confirm_modal();
  }, this);
  lv_obj_align(sc_cancel, LV_ALIGN_BOTTOM_LEFT, 0, 0);

  lv_obj_t* sc_ok = make_btn(scm, "Continue", 180, 44, kColAccent, [](lv_event_t* e) {
    static_cast<AppUi*>(lv_event_get_user_data(e))->execute_stems_guard_continue();
  }, this);
  lv_obj_align(sc_ok, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
  modal_stems_confirm_ok_btn_ = sc_ok;
  modal_stems_confirm_ok_lbl_ = lv_obj_get_child(sc_ok, 0);

  // ---------------- BOTTOM-RIGHT Q-LINK OVERLAY ----------------
  lv_obj_t* ql_ov = lv_obj_create(scr);
  lv_obj_set_size(ql_ov, 556, kBotH);
  lv_obj_align(ql_ov, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
  lv_obj_set_style_bg_color(ql_ov, lv_color_hex(kColPanel), 0);
  lv_obj_set_style_bg_opa(ql_ov, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(ql_ov, 1, 0);
  lv_obj_set_style_border_side(
      ql_ov, static_cast<lv_border_side_t>(LV_BORDER_SIDE_TOP | LV_BORDER_SIDE_LEFT), 0);
  lv_obj_set_style_border_color(ql_ov, lv_color_hex(kColBorder), 0);
  lv_obj_set_style_radius(ql_ov, 0, 0);
  lv_obj_set_style_pad_ver(ql_ov, 4, 0);
  lv_obj_set_style_pad_hor(ql_ov, 8, 0);
  lv_obj_set_flex_flow(ql_ov, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(ql_ov, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_scrollable(ql_ov, false);
  lv_obj_set_hidden(ql_ov, true);
  qlink_overlay_ = ql_ov;

  lv_obj_t* qb_lbl = make_lbl(ql_ov, "Bank 1", kColAccent);
  lv_obj_set_floating(qb_lbl, true);
  lv_obj_set_style_text_font(qb_lbl, &lv_font_montserrat_14, 0);
  lv_obj_align(qb_lbl, LV_ALIGN_BOTTOM_LEFT, 2, -2);
  qlink_bank_label_ = qb_lbl;

  auto make_qlink_dial = [&](const char* title, int min_v, int max_v, int init_v,
                             lv_event_cb_t cb, void** out_title,
                             void** out_arc, void** out_val) {
    lv_obj_t* slot = lv_obj_create(ql_ov);
    lv_obj_set_size(slot, 130, 94);
    lv_obj_set_style_bg_opa(slot, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(slot, 0, 0);
    lv_obj_set_style_pad_all(slot, 0, 0);
    lv_obj_set_scrollable(slot, false);

    lv_obj_t* tl = make_lbl(slot, title, kColMuted);
    lv_obj_set_style_text_font(tl, &lv_font_montserrat_14, 0);
    lv_obj_set_width(tl, 130);
    lv_obj_set_style_text_align(tl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(tl, LV_ALIGN_TOP_MID, 0, 0);

    lv_obj_t* arc = lv_arc_create(slot);
    lv_obj_set_size(arc, 62, 62);
    lv_arc_set_bg_angles(arc, 135, 45);
    lv_arc_set_range(arc, min_v, max_v);
    lv_arc_set_value(arc, init_v);
    lv_obj_set_style_arc_width(arc, 6, LV_PART_MAIN);
    lv_obj_set_style_arc_color(arc, lv_color_hex(kColBorder), LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(arc, false, LV_PART_MAIN);
    lv_obj_set_style_arc_width(arc, 6, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(arc, lv_color_hex(kColAccent), LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(arc, false, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(arc, LV_OPA_TRANSP, LV_PART_KNOB);
    lv_obj_set_style_border_width(arc, 0, LV_PART_KNOB);
    lv_obj_set_style_pad_all(arc, 0, LV_PART_KNOB);
    lv_obj_set_ext_click_area(arc, 6);
    lv_obj_align(arc, LV_ALIGN_TOP_MID, 0, 22);
    lv_obj_add_event_cb(arc, cb, LV_EVENT_VALUE_CHANGED, this);

    lv_obj_t* vl = make_lbl(arc, "", kColText);
    lv_obj_set_style_text_font(vl, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_align(vl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(vl);

    *out_title = tl;
    *out_arc = arc;
    *out_val = vl;
  };

  make_qlink_dial("SEEK", 0, 100, 0, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    auto* a = static_cast<lv_obj_t*>(lv_event_get_target(e));
    const bool on_stems = (self->active_screen_ == UiScreen::Stems);
    const bool bank3 = (self->qlink_bank_ == QLinkBank::Bank3) && on_stems;
    const bool bank2 = (self->qlink_bank_ == QLinkBank::Bank2) &&
                       (on_stems || self->active_screen_ == UiScreen::Browse);
    float r = static_cast<float>(lv_arc_get_value(a)) / 100.0f;
    if (bank3) {
      const int sel = self->stems_selected_idx_;
      if (sel >= 0 && self->is_stem_selectable(static_cast<std::size_t>(sel))) {
        auto& st = self->stems_outputs_[static_cast<std::size_t>(sel)];
        st.playhead_ratio = std::clamp(r, st.start_ratio, st.end_ratio);
        st.zoom_anchor = StemsZoomAnchor::Playhead;
        self->ensure_ratio_visible_in_view(st.view_start, st.view_end, st.playhead_ratio, true);
        if (!self->stems_source_solo_ && self->stems_playing_stem_id_ == st.id &&
            self->svc_.player && self->svc_.player->metadata().duration_sec > 0.0) {
          self->svc_.player->seek(static_cast<double>(st.playhead_ratio) *
                                  self->svc_.player->metadata().duration_sec);
        }
        self->invalidate_stem_row_waveform(static_cast<std::size_t>(sel));
        self->update_qlink_overlay();
      }
      return;
    }
    if (on_stems) {
      if (!self->stems_source_solo_ ||
          (self->svc_.player && self->svc_.player->loaded_node_id() != "__stems_src__")) {
        if (!self->stems_source_solo_) self->stop_audio_playback();
        self->stems_playing_stem_id_.clear();
        self->stems_source_solo_ = true;
        self->loaded_waveform_node_id_ = "__stems_src__";
        if (self->svc_.player && self->stems_has_sample_ && !self->stems_source_decoded_.empty()) {
          (void)self->svc_.player->load_memory_buffer(
              "__stems_src__", self->stems_source_decoded_, self->stems_source_info_,
              self->state_.settings.warp, static_cast<double>(self->pitch_override_semitones_));
          self->svc_.player->set_playback_region_ratios(
              self->stems_start_ratio_, self->stems_end_ratio_);
        }
        self->rebuild_stems_output_list();
      }
      r = std::clamp(r, self->stems_start_ratio_, self->stems_end_ratio_);
      if (bank2) self->stems_zoom_anchor_ = StemsZoomAnchor::Playhead;
    } else if (self->active_screen_ == UiScreen::Browse) {
      r = std::clamp(r, self->browse_start_ratio_, self->browse_end_ratio_);
      if (bank2) self->browse_zoom_anchor_ = StemsZoomAnchor::Playhead;
    }
    self->seek_ratio_ = std::clamp(r, 0.0f, 1.0f);
    self->last_stopped_ratio_ = static_cast<double>(self->seek_ratio_);
    if (self->svc_.player && self->svc_.player->metadata().duration_sec > 0.0) {
      self->svc_.player->seek(static_cast<double>(self->seek_ratio_) *
                              self->svc_.player->metadata().duration_sec);
      if (on_stems) {
        if (self->stems_wave_panel_) lv_obj_invalidate(static_cast<lv_obj_t*>(self->stems_wave_panel_));
      } else {
        self->invalidate_waveform_for_node(self->loaded_waveform_node_id_);
      }
    }
    self->update_qlink_overlay();
  }, &qlink_title_1_, &qlink_seek_arc_, &qlink_seek_val_);

  make_qlink_dial("BPM", 40, 220, static_cast<int>(state_.settings.warp.target_bpm + 0.5),
                  [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    auto* a = static_cast<lv_obj_t*>(lv_event_get_target(e));
    const bool on_stems = (self->active_screen_ == UiScreen::Stems);
    const bool bank3 = (self->qlink_bank_ == QLinkBank::Bank3) && on_stems;
    const bool bank2 = (self->qlink_bank_ == QLinkBank::Bank2) &&
                       (on_stems || self->active_screen_ == UiScreen::Browse);
    if (bank3) {
      const int sel = self->stems_selected_idx_;
      if (sel >= 0 && self->is_stem_selectable(static_cast<std::size_t>(sel))) {
        auto& st = self->stems_outputs_[static_cast<std::size_t>(sel)];
        const double dur = st.baked_meta.duration_sec;
        const float ms = (dur > 0.05) ? std::max(0.005f, static_cast<float>(0.05 / dur)) : 0.005f;
        float r = static_cast<float>(lv_arc_get_value(a)) / 100.0f;
        st.start_ratio = std::clamp(r, 0.0f, std::max(0.0f, st.end_ratio - ms));
        st.playhead_ratio = std::clamp(st.playhead_ratio, st.start_ratio, st.end_ratio);
        st.zoom_anchor = StemsZoomAnchor::StartMarker;
        st.saved = false;
        if (!self->stems_source_solo_ && self->stems_playing_stem_id_ == st.id && self->svc_.player) {
          self->svc_.player->set_playback_region_ratios(st.start_ratio, st.end_ratio);
        }
        self->invalidate_stem_row_waveform(static_cast<std::size_t>(sel));
        self->update_stems_controls_ui();
        self->update_qlink_overlay();
      }
      return;
    }
    if (bank2) {
      float r = static_cast<float>(lv_arc_get_value(a)) / 100.0f;
      if (on_stems) {
        self->stems_start_ratio_ = std::clamp(r, 0.0f, std::max(0.0f, self->stems_end_ratio_ - 0.005f));
        self->stems_zoom_anchor_ = StemsZoomAnchor::StartMarker;
        self->seek_ratio_ = std::clamp(self->seek_ratio_, self->stems_start_ratio_, self->stems_end_ratio_);
        if (self->stems_source_solo_ && self->svc_.player) {
          self->svc_.player->set_playback_region_ratios(self->stems_start_ratio_, self->stems_end_ratio_);
        }
        if (!self->stems_outputs_.empty()) self->stems_need_reseparate_ = true;
        self->update_stems_controls_ui();
        if (self->stems_wave_panel_) lv_obj_invalidate(static_cast<lv_obj_t*>(self->stems_wave_panel_));
      } else {
        self->browse_start_ratio_ = std::clamp(r, 0.0f, std::max(0.0f, self->browse_end_ratio_ - 0.005f));
        self->browse_zoom_anchor_ = StemsZoomAnchor::StartMarker;
        self->seek_ratio_ = std::clamp(self->seek_ratio_, self->browse_start_ratio_, self->browse_end_ratio_);
        self->last_stopped_ratio_ = static_cast<double>(self->seek_ratio_);
        if (self->svc_.player) {
          self->svc_.player->set_playback_region_ratios(self->browse_start_ratio_, self->browse_end_ratio_);
        }
        self->save_trim_for_selected_entry(false);
        self->update_transport_labels();
        if (self->selected_index_ >= 0 &&
            static_cast<std::size_t>(self->selected_index_) < self->entries_.size()) {
          self->invalidate_waveform_for_node(
              self->entries_[static_cast<std::size_t>(self->selected_index_)].id);
        }
      }
      self->update_qlink_overlay();
      return;
    }
    if (!self->state_.settings.warp.bpm_warp_enabled) return;
    self->state_.settings.warp.target_bpm = static_cast<double>(lv_arc_get_value(a));
    self->on_live_warp_param_changed(false);
  }, &qlink_title_2_, &qlink_bpm_arc_, &qlink_bpm_val_);

  make_qlink_dial("PITCH", -12, 12, pitch_override_semitones_, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    auto* a = static_cast<lv_obj_t*>(lv_event_get_target(e));
    const bool on_stems = (self->active_screen_ == UiScreen::Stems);
    const bool bank3 = (self->qlink_bank_ == QLinkBank::Bank3) && on_stems;
    const bool bank2 = (self->qlink_bank_ == QLinkBank::Bank2) &&
                       (on_stems || self->active_screen_ == UiScreen::Browse);
    if (bank3) {
      const int sel = self->stems_selected_idx_;
      if (sel >= 0 && self->is_stem_selectable(static_cast<std::size_t>(sel))) {
        auto& st = self->stems_outputs_[static_cast<std::size_t>(sel)];
        const double dur = st.baked_meta.duration_sec;
        const float ms = (dur > 0.05) ? std::max(0.005f, static_cast<float>(0.05 / dur)) : 0.005f;
        float r = static_cast<float>(lv_arc_get_value(a)) / 100.0f;
        st.end_ratio = std::clamp(r, std::min(1.0f, st.start_ratio + ms), 1.0f);
        st.playhead_ratio = std::clamp(st.playhead_ratio, st.start_ratio, st.end_ratio);
        st.zoom_anchor = StemsZoomAnchor::EndMarker;
        st.saved = false;
        if (!self->stems_source_solo_ && self->stems_playing_stem_id_ == st.id && self->svc_.player) {
          self->svc_.player->set_playback_region_ratios(st.start_ratio, st.end_ratio);
        }
        self->invalidate_stem_row_waveform(static_cast<std::size_t>(sel));
        self->update_stems_controls_ui();
        self->update_qlink_overlay();
      }
      return;
    }
    if (bank2) {
      float r = static_cast<float>(lv_arc_get_value(a)) / 100.0f;
      if (on_stems) {
        self->stems_end_ratio_ = std::clamp(r, std::min(1.0f, self->stems_start_ratio_ + 0.005f), 1.0f);
        self->stems_zoom_anchor_ = StemsZoomAnchor::EndMarker;
        self->seek_ratio_ = std::clamp(self->seek_ratio_, self->stems_start_ratio_, self->stems_end_ratio_);
        if (self->stems_source_solo_ && self->svc_.player) {
          self->svc_.player->set_playback_region_ratios(self->stems_start_ratio_, self->stems_end_ratio_);
        }
        if (!self->stems_outputs_.empty()) self->stems_need_reseparate_ = true;
        self->update_stems_controls_ui();
        if (self->stems_wave_panel_) lv_obj_invalidate(static_cast<lv_obj_t*>(self->stems_wave_panel_));
      } else {
        self->browse_end_ratio_ = std::clamp(r, std::min(1.0f, self->browse_start_ratio_ + 0.005f), 1.0f);
        self->browse_zoom_anchor_ = StemsZoomAnchor::EndMarker;
        self->seek_ratio_ = std::clamp(self->seek_ratio_, self->browse_start_ratio_, self->browse_end_ratio_);
        self->last_stopped_ratio_ = static_cast<double>(self->seek_ratio_);
        if (self->svc_.player) {
          self->svc_.player->set_playback_region_ratios(self->browse_start_ratio_, self->browse_end_ratio_);
        }
        self->save_trim_for_selected_entry(false);
        self->update_transport_labels();
        if (self->selected_index_ >= 0 &&
            static_cast<std::size_t>(self->selected_index_) < self->entries_.size()) {
          self->invalidate_waveform_for_node(
              self->entries_[static_cast<std::size_t>(self->selected_index_)].id);
        }
      }
      self->update_qlink_overlay();
      return;
    }
    if (!self->state_.settings.warp.bpm_warp_enabled) return;
    self->pitch_override_semitones_ = static_cast<int>(lv_arc_get_value(a));
    self->on_live_warp_param_changed(true);
  }, &qlink_title_3_, &qlink_pitch_arc_, &qlink_pitch_val_);

  make_qlink_dial("VOL", 0, 100, static_cast<int>(preview_volume_ * 100.0f + 0.5f),
                  [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    auto* a = static_cast<lv_obj_t*>(lv_event_get_target(e));
    const bool on_stems = (self->active_screen_ == UiScreen::Stems);
    const bool bank3 = (self->qlink_bank_ == QLinkBank::Bank3) && on_stems;
    const bool bank2 = (self->qlink_bank_ == QLinkBank::Bank2) &&
                       (on_stems || self->active_screen_ == UiScreen::Browse);
    if (bank3) {
      const int sel = self->stems_selected_idx_;
      if (sel >= 0 && self->is_stem_selectable(static_cast<std::size_t>(sel))) {
        auto& st = self->stems_outputs_[static_cast<std::size_t>(sel)];
        int z10 = std::clamp(static_cast<int>(lv_arc_get_value(a)), 10, 320);
        float target_span = 10.0f / static_cast<float>(z10);
        float anchor = st.playhead_ratio;
        if (st.zoom_anchor == StemsZoomAnchor::StartMarker) anchor = st.start_ratio;
        else if (st.zoom_anchor == StemsZoomAnchor::EndMarker) anchor = st.end_ratio;
        float left_frac = (st.view_end > st.view_start)
                              ? ((anchor - st.view_start) / (st.view_end - st.view_start))
                              : 0.5f;
        left_frac = std::clamp(left_frac, 0.0f, 1.0f);
        float ns = std::clamp(anchor - left_frac * target_span, 0.0f, 1.0f - target_span);
        st.view_start = ns;
        st.view_end = std::min(1.0f, ns + target_span);
        self->invalidate_stem_row_waveform(static_cast<std::size_t>(sel));
        self->update_qlink_overlay();
      }
      return;
    }
    if (bank2) {
      int z10 = std::clamp(static_cast<int>(lv_arc_get_value(a)), 10, 320);
      float target_span = 10.0f / static_cast<float>(z10);
      float& vs_ref = on_stems ? self->stems_view_start_ : self->browse_view_start_;
      float& ve_ref = on_stems ? self->stems_view_end_ : self->browse_view_end_;
      const StemsZoomAnchor anc = on_stems ? self->stems_zoom_anchor_ : self->browse_zoom_anchor_;
      float anchor = on_stems ? self->stems_start_ratio_ : self->browse_start_ratio_;
      if (anc == StemsZoomAnchor::EndMarker) {
        anchor = on_stems ? self->stems_end_ratio_ : self->browse_end_ratio_;
      } else if (anc == StemsZoomAnchor::Playhead) {
        anchor = self->seek_ratio_;
      }
      float left_frac = (ve_ref > vs_ref)
                            ? ((anchor - vs_ref) / (ve_ref - vs_ref))
                            : 0.5f;
      left_frac = std::clamp(left_frac, 0.0f, 1.0f);
      float ns = std::clamp(anchor - left_frac * target_span, 0.0f, 1.0f - target_span);
      vs_ref = ns;
      ve_ref = std::min(1.0f, ns + target_span);
      if (on_stems) {
        if (self->stems_wave_panel_) lv_obj_invalidate(static_cast<lv_obj_t*>(self->stems_wave_panel_));
      } else if (self->selected_index_ >= 0 &&
                 static_cast<std::size_t>(self->selected_index_) < self->entries_.size()) {
        self->invalidate_waveform_for_node(
            self->entries_[static_cast<std::size_t>(self->selected_index_)].id);
      }
      self->update_qlink_overlay();
      return;
    }
    self->preview_volume_ = static_cast<float>(lv_arc_get_value(a)) / 100.0f;
    self->state_.settings.preview_volume = self->preview_volume_;
    self->preview_vol_save_pending_ = true;
    self->preview_vol_save_due_ms_ = self->ui_clock_ms_ + 500u;
    if (self->svc_.player) self->svc_.player->set_volume(self->preview_volume_);
    self->update_transport_labels();
  }, &qlink_title_4_, &qlink_vol_arc_, &qlink_vol_val_);

  // ---------------- TOUCH ON-SCREEN KEYBOARD (Stock MPC Style, y=396..800) ----------------
  lv_obj_t* kbp = lv_obj_create(scr);
  lv_obj_set_size(kbp, W, 404);
  lv_obj_align(kbp, LV_ALIGN_BOTTOM_MID, 0, 0);
  lv_obj_set_style_bg_color(kbp, lv_color_hex(0x141518), 0);
  lv_obj_set_style_bg_opa(kbp, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(kbp, 1, 0);
  lv_obj_set_style_border_side(kbp, LV_BORDER_SIDE_TOP, 0);
  lv_obj_set_style_border_color(kbp, lv_color_hex(0x2A2D34), 0);
  lv_obj_set_style_radius(kbp, 0, 0);
  lv_obj_set_style_pad_all(kbp, 8, 0);
  lv_obj_set_scrollable(kbp, false);
  lv_obj_set_hidden(kbp, true);
  kb_panel_ = kbp;

  // Integrated full-width taller light input bar + circular 'x' clear button
  lv_obj_t* kbin_wrap = lv_obj_create(kbp);
  lv_obj_set_size(kbin_wrap, W - 16, 54);
  lv_obj_align(kbin_wrap, LV_ALIGN_TOP_LEFT, 0, 0);
  lv_obj_set_style_bg_color(kbin_wrap, lv_color_hex(0xE6E8EC), 0);
  lv_obj_set_style_bg_opa(kbin_wrap, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(kbin_wrap, 0, 0);
  lv_obj_set_style_radius(kbin_wrap, 6, 0);
  lv_obj_set_style_pad_all(kbin_wrap, 0, 0);
  lv_obj_set_scrollable(kbin_wrap, false);

  lv_obj_t* kbin_ta = lv_textarea_create(kbin_wrap);
  lv_textarea_set_one_line(kbin_ta, true);
  lv_textarea_set_text_selection(kbin_ta, true);
  lv_obj_set_size(kbin_ta, W - 76, 46);
  lv_obj_align(kbin_ta, LV_ALIGN_LEFT_MID, 10, 0);
  lv_obj_set_style_bg_opa(kbin_ta, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(kbin_ta, 0, 0);
  lv_obj_set_style_text_color(kbin_ta, lv_color_hex(0x141518), 0);
  lv_obj_set_style_text_font(kbin_ta, &lv_font_montserrat_20, 0);
  lv_obj_set_style_pad_ver(kbin_ta, 8, 0);
  lv_obj_set_style_pad_hor(kbin_ta, 2, 0);
  lv_obj_set_style_bg_opa(kbin_ta, LV_OPA_TRANSP, LV_PART_CURSOR);
  lv_obj_set_style_border_width(kbin_ta, 2, LV_PART_CURSOR);
  lv_obj_set_style_border_side(kbin_ta, LV_BORDER_SIDE_LEFT, LV_PART_CURSOR);
  lv_obj_set_style_border_color(kbin_ta, lv_color_hex(0x141518), LV_PART_CURSOR);
  if (lv_obj_t* klbl = lv_textarea_get_label(kbin_ta)) {
    lv_obj_set_style_bg_color(klbl, lv_color_hex(kColAccent), LV_PART_SELECTED);
    lv_obj_set_style_bg_opa(klbl, LV_OPA_40, LV_PART_SELECTED);
  }
  lv_obj_set_clickable(kbin_ta, false);
  kb_input_ta_ = kbin_ta;

  lv_obj_t* kb_clr = lv_button_create(kbin_wrap);
  lv_obj_set_size(kb_clr, 36, 36);
  lv_obj_align(kb_clr, LV_ALIGN_RIGHT_MID, -10, 0);
  lv_obj_set_style_bg_color(kb_clr, lv_color_hex(0xB8BDC6), 0);
  lv_obj_set_style_bg_color(kb_clr, lv_color_hex(0x9AA0AA), LV_STATE_PRESSED);
  lv_obj_set_style_border_width(kb_clr, 0, 0);
  lv_obj_set_style_radius(kb_clr, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_shadow_width(kb_clr, 0, 0);
  lv_obj_t* kb_clr_lbl = lv_label_create(kb_clr);
  lv_label_set_text(kb_clr_lbl, LV_SYMBOL_CLOSE);
  lv_obj_set_style_text_color(kb_clr_lbl, lv_color_hex(0x141518), 0);
  lv_obj_set_style_text_font(kb_clr_lbl, &lv_font_montserrat_16, 0);
  lv_obj_center(kb_clr_lbl);
  lv_obj_add_event_cb(kb_clr, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    if (!self || !self->keyboard_) return;
    lv_obj_t* ta = lv_keyboard_get_textarea(static_cast<lv_obj_t*>(self->keyboard_));
    self->kb_select_all_pending_ = false;
    if (ta) {
      lv_textarea_set_text(ta, "");
      lv_textarea_clear_selection(ta);
    }
    self->sync_kb_input_bar();
  }, LV_EVENT_CLICKED, this);
  kb_clear_btn_ = kb_clr;

  lv_obj_t* kb = lv_keyboard_create(kbp);
  lv_obj_set_size(kb, W - 16, 326);
  lv_obj_align(kb, LV_ALIGN_BOTTOM_MID, 0, 0);
  lv_obj_set_style_bg_color(kb, lv_color_hex(0x141518), 0);
  lv_obj_set_style_bg_opa(kb, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(kb, 0, 0);
  lv_obj_set_style_pad_all(kb, 0, 0);
  lv_obj_set_style_pad_row(kb, 7, 0);
  lv_obj_set_style_pad_column(kb, 7, 0);
  lv_obj_set_style_bg_color(kb, lv_color_hex(0x2C3036), LV_PART_ITEMS);
  lv_obj_set_style_bg_color(kb, lv_color_hex(0x464B54), LV_PART_ITEMS | LV_STATE_PRESSED);
  lv_obj_set_style_bg_color(kb, lv_color_hex(0x202328), LV_PART_ITEMS | LV_STATE_CHECKED);
  lv_obj_set_style_bg_color(kb, lv_color_hex(0x1F2227), LV_PART_ITEMS | LV_STATE_DISABLED);
  lv_obj_set_style_opa(kb, LV_OPA_40, LV_PART_ITEMS | LV_STATE_DISABLED);
  lv_obj_set_style_text_color(kb, lv_color_hex(0xFFFFFF), LV_PART_ITEMS);
  lv_obj_set_style_text_color(kb, lv_color_hex(0x707580), LV_PART_ITEMS | LV_STATE_DISABLED);
  lv_obj_set_style_border_width(kb, 0, LV_PART_ITEMS);
  lv_obj_set_style_shadow_width(kb, 0, LV_PART_ITEMS);
  lv_obj_set_style_text_font(kb, &lv_font_montserrat_24, LV_PART_ITEMS);
  lv_obj_set_style_radius(kb, 5, LV_PART_ITEMS);
  lv_keyboard_set_map(kb, LV_KEYBOARD_MODE_TEXT_LOWER, kMpcKbLcMap, kMpcKbLcCtrl);
  lv_keyboard_set_map(kb, LV_KEYBOARD_MODE_TEXT_UPPER, kMpcKbUcMap, kMpcKbLcCtrl);
  lv_keyboard_set_map(kb, LV_KEYBOARD_MODE_SPECIAL, kMpcKbSpecMap, kMpcKbSpecCtrl);
  lv_keyboard_set_mode(kb, LV_KEYBOARD_MODE_TEXT_LOWER);
  lv_obj_remove_event_cb(kb, lv_keyboard_def_event_cb);
  lv_obj_add_event_cb(kb, [](lv_event_t* e) {
    lv_event_code_t code = lv_event_get_code(e);
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    lv_obj_t* obj = static_cast<lv_obj_t*>(lv_event_get_current_target(e));
    if (!self || !obj) return;
    if (code == LV_EVENT_VALUE_CHANGED) {
      const std::uint32_t btn_id = lv_buttonmatrix_get_selected_button(obj);
      if (btn_id == LV_BUTTONMATRIX_BUTTON_NONE) return;
      const char* txt = lv_buttonmatrix_get_button_text(obj, btn_id);
      if (!txt || txt[0] == '\0') return;
      if (std::strcmp(txt, "#123") == 0) {
        lv_keyboard_set_mode(obj, LV_KEYBOARD_MODE_SPECIAL);
        self->apply_keyboard_char_filters();
        return;
      }
      if (std::strcmp(txt, "ABCD") == 0) {
        lv_keyboard_set_mode(obj, LV_KEYBOARD_MODE_TEXT_LOWER);
        self->apply_keyboard_char_filters();
        return;
      }
      if (std::strcmp(txt, LV_SYMBOL_UP) == 0) {
        lv_keyboard_set_mode(obj, LV_KEYBOARD_MODE_TEXT_UPPER);
        self->apply_keyboard_char_filters();
        return;
      }
      if (std::strcmp(txt, LV_SYMBOL_DOWN) == 0) {
        lv_keyboard_set_mode(obj, LV_KEYBOARD_MODE_TEXT_LOWER);
        self->apply_keyboard_char_filters();
        return;
      }
      if (std::strcmp(txt, LV_SYMBOL_CLOSE) == 0) {
        if (self->copy_creating_folder_) self->cancel_copy_dest_new_folder();
        else self->hide_keyboard();
        return;
      }
      lv_obj_t* ta = lv_keyboard_get_textarea(obj);
      if (!ta) return;
      if (std::strcmp(txt, LV_SYMBOL_BACKSPACE) == 0) {
        if (self->kb_select_all_pending_) {
          lv_textarea_set_text(ta, "");
          lv_textarea_clear_selection(ta);
          self->kb_select_all_pending_ = false;
        } else {
          lv_textarea_delete_char(ta);
        }
        self->sync_kb_input_bar();
        return;
      }
      if (self->kb_select_all_pending_) {
        lv_textarea_set_text(ta, "");
        lv_textarea_clear_selection(ta);
        self->kb_select_all_pending_ = false;
      }
      lv_textarea_add_text(ta, txt);
      self->sync_kb_input_bar();
    } else if (code == LV_EVENT_CANCEL) {
      if (self->copy_creating_folder_) self->cancel_copy_dest_new_folder();
      else self->hide_keyboard();
    }
  }, LV_EVENT_ALL, this);
  keyboard_ = kb;

  // Crimson borderless DO IT confirm button aligned over the bottom-right 2/10 matrix slot
  lv_obj_t* doit_b = lv_button_create(kbp);
  lv_obj_set_size(doit_b, 246, 76);
  lv_obj_align(doit_b, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
  lv_obj_set_style_bg_color(doit_b, lv_color_hex(kColAccent), 0);
  lv_obj_set_style_bg_color(doit_b, lv_color_hex(0xB4122D), LV_STATE_PRESSED);
  lv_obj_set_style_border_width(doit_b, 0, 0);
  lv_obj_set_style_radius(doit_b, 5, 0);
  lv_obj_set_style_shadow_width(doit_b, 0, 0);
  lv_obj_t* doit_lbl = lv_label_create(doit_b);
  lv_label_set_text(doit_lbl, "DO IT");
  lv_obj_set_style_text_color(doit_lbl, lv_color_hex(0xFFFFFF), 0);
  lv_obj_set_style_text_font(doit_lbl, &lv_font_montserrat_20, 0);
  lv_obj_center(doit_lbl);
  lv_obj_add_event_cb(doit_b, [](lv_event_t* e) {
    auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
    if (!self) return;
    lv_obj_t* ta = self->keyboard_
                       ? lv_keyboard_get_textarea(static_cast<lv_obj_t*>(self->keyboard_))
                       : nullptr;
    if (ta && ta == self->modal_copy_folder_ta_) {
      self->commit_copy_dest_new_folder();
      return;
    }
    self->hide_keyboard();
  }, LV_EVENT_CLICKED, this);
#else
  (void)width;
  (void)height;
#endif
}

namespace {
std::uint32_t utf8_char_count(const char* s) {
  if (!s) return 0;
  std::uint32_t n = 0;
  while (*s) {
    if ((static_cast<unsigned char>(*s) & 0xC0u) != 0x80u) ++n;
    ++s;
  }
  return n;
}
}  // namespace

void AppUi::sync_kb_input_bar() {
#if CRATEBRIDGE_HAVE_LVGL
  if (!kb_input_ta_ || !keyboard_) return;
  lv_obj_t* mirror = static_cast<lv_obj_t*>(kb_input_ta_);
  lv_obj_t* ta = lv_keyboard_get_textarea(static_cast<lv_obj_t*>(keyboard_));
  if (!ta) {
    lv_textarea_set_text(mirror, "");
    return;
  }
  const char* raw = lv_textarea_get_text(ta);
  std::string disp = raw ? std::string(raw) : std::string{};
  if (lv_textarea_get_password_mode(ta)) {
    disp.assign(utf8_char_count(disp.c_str()), '*');
  }
  lv_textarea_set_text(mirror, disp.c_str());
  lv_textarea_set_cursor_pos(mirror, lv_textarea_get_cursor_pos(ta));
  if (lv_obj_t* ml = lv_textarea_get_label(mirror)) {
    const std::uint32_t len = utf8_char_count(disp.c_str());
    if (kb_select_all_pending_ && len > 0) {
      lv_label_set_text_selection_start(ml, 0);
      lv_label_set_text_selection_end(ml, len);
    } else {
      lv_label_set_text_selection_start(ml, LV_LABEL_TEXT_SELECTION_OFF);
      lv_label_set_text_selection_end(ml, LV_LABEL_TEXT_SELECTION_OFF);
    }
  }
#endif
}

void AppUi::apply_keyboard_char_filters() {
#if CRATEBRIDGE_HAVE_LVGL
  if (!keyboard_) return;
  lv_obj_t* kb = static_cast<lv_obj_t*>(keyboard_);
  lv_buttonmatrix_clear_button_ctrl_all(kb, LV_BUTTONMATRIX_CTRL_DISABLED);
  lv_obj_t* ta = lv_keyboard_get_textarea(kb);
  const char* const* map = lv_buttonmatrix_get_map(kb);
  if (!ta || !map) return;

  const bool is_name = (ta == modal_copy_name_ta_ || ta == modal_copy_folder_ta_);
  const bool is_bpm = (ta == modal_bpm_ta_);
  const bool is_host = (ta == mount_host_ta_);
  if (!is_name && !is_bpm && !is_host) return;

  std::uint32_t btn_i = 0;
  for (std::size_t mi = 0; map[mi] != nullptr && map[mi][0] != '\0'; ++mi) {
    const char* txt = map[mi];
    if (std::strcmp(txt, "\n") == 0) continue;
    const bool is_ctrl =
        (std::strcmp(txt, "#123") == 0 || std::strcmp(txt, "ABCD") == 0 ||
         std::strcmp(txt, LV_SYMBOL_UP) == 0 || std::strcmp(txt, LV_SYMBOL_DOWN) == 0 ||
         std::strcmp(txt, LV_SYMBOL_BACKSPACE) == 0 || std::strcmp(txt, LV_SYMBOL_CLOSE) == 0);
    if (!is_ctrl && txt[1] == '\0') {
      const unsigned char ch = static_cast<unsigned char>(txt[0]);
      bool disable = false;
      if (is_name) {
        disable = (std::strchr("/\\:*?\"<>|", ch) != nullptr);
      } else if (is_bpm) {
        disable = !((ch >= '0' && ch <= '9') || ch == '.');
      } else if (is_host) {
        const bool ok_host = std::isalnum(ch) || ch == '.' || ch == '-' || ch == ':';
        disable = !ok_host;
      }
      if (disable) {
        lv_buttonmatrix_set_button_ctrl(kb, btn_i, LV_BUTTONMATRIX_CTRL_DISABLED);
      }
    }
    ++btn_i;
  }
#endif
}

void AppUi::select_all_textarea_for_edit(void* textarea) {
#if CRATEBRIDGE_HAVE_LVGL
  if (!textarea) return;
  lv_obj_t* ta = static_cast<lv_obj_t*>(textarea);
  const char* raw = lv_textarea_get_text(ta);
  const std::uint32_t len = utf8_char_count(raw);
  lv_textarea_set_cursor_pos(ta, LV_TEXTAREA_CURSOR_LAST);
  lv_textarea_set_text_selection(ta, true);
  if (lv_obj_t* lbl = lv_textarea_get_label(ta)) {
    if (len > 0) {
      lv_label_set_text_selection_start(lbl, 0);
      lv_label_set_text_selection_end(lbl, len);
      kb_select_all_pending_ = true;
    } else {
      lv_label_set_text_selection_start(lbl, LV_LABEL_TEXT_SELECTION_OFF);
      lv_label_set_text_selection_end(lbl, LV_LABEL_TEXT_SELECTION_OFF);
      kb_select_all_pending_ = false;
    }
  }
#else
  (void)textarea;
#endif
}

void AppUi::show_keyboard_for(void* textarea, bool prefer_numeric) {
#if CRATEBRIDGE_HAVE_LVGL
  if (!keyboard_ || !textarea) return;
  lv_obj_t* kb = static_cast<lv_obj_t*>(keyboard_);
  lv_obj_t* ta = static_cast<lv_obj_t*>(textarea);
  lv_keyboard_set_textarea(kb, ta);
  lv_keyboard_set_mode(kb, prefer_numeric ? LV_KEYBOARD_MODE_SPECIAL
                                          : LV_KEYBOARD_MODE_TEXT_LOWER);
  apply_keyboard_char_filters();
  if (kb_panel_) {
    lv_obj_set_hidden(static_cast<lv_obj_t*>(kb_panel_), false);
    lv_obj_move_foreground(static_cast<lv_obj_t*>(kb_panel_));
  }
  lv_obj_set_hidden(kb, false);

  if (ta == modal_copy_name_ta_) {
    select_all_textarea_for_edit(ta);
  } else {
    kb_select_all_pending_ = false;
  }
  sync_kb_input_bar();

  if ((ta == modal_copy_name_ta_ || ta == modal_copy_folder_ta_) && modal_copy_dest_) {
    lv_obj_t* cd = static_cast<lv_obj_t*>(modal_copy_dest_);
    active_kb_panel_ = cd;
    lv_obj_set_height(cd, 368);
    lv_obj_align(cd, LV_ALIGN_TOP_MID, 0, 16);
    if (modal_copy_dest_list_) {
      lv_obj_set_height(static_cast<lv_obj_t*>(modal_copy_dest_list_), 164);
    }
    lv_obj_align(ta, LV_ALIGN_TOP_LEFT, 0, 234);
  } else if (active_screen_ == UiScreen::MountsVault && panel_mounts_) {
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
  kb_select_all_pending_ = false;
  if (kb_panel_) {
    lv_obj_set_hidden(static_cast<lv_obj_t*>(kb_panel_), true);
  }
  if (keyboard_) {
    lv_obj_t* kb = static_cast<lv_obj_t*>(keyboard_);
    if (lv_obj_t* ta = lv_keyboard_get_textarea(kb)) {
      lv_textarea_clear_selection(ta);
    }
    lv_obj_set_hidden(kb, true);
  }
  if (active_kb_panel_) {
    if (active_kb_panel_ == modal_copy_dest_) {
      lv_obj_t* cd = static_cast<lv_obj_t*>(modal_copy_dest_);
      lv_obj_set_height(cd, 444);
      lv_obj_center(cd);
      const bool show_ta =
          copy_creating_folder_ ||
          (modal_copy_name_ta_ && !lv_obj_is_hidden(static_cast<lv_obj_t*>(modal_copy_name_ta_)));
      if (modal_copy_name_ta_) {
        lv_obj_t* name_ta = static_cast<lv_obj_t*>(modal_copy_name_ta_);
        lv_obj_align(name_ta, LV_ALIGN_TOP_LEFT, 0, 310);
        lv_obj_remove_state(name_ta, LV_STATE_FOCUSED);
      }
      if (modal_copy_folder_ta_) {
        lv_obj_t* f_ta = static_cast<lv_obj_t*>(modal_copy_folder_ta_);
        lv_obj_align(f_ta, LV_ALIGN_TOP_LEFT, 0, 310);
        lv_obj_remove_state(f_ta, LV_STATE_FOCUSED);
      }
      if (modal_copy_dest_list_) {
        lv_obj_set_height(static_cast<lv_obj_t*>(modal_copy_dest_list_), show_ta ? 240 : 292);
      }
    } else if (active_kb_panel_ == file_list_) {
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
  if (viewing_tags_) {
    BrowseSpot state_spot;
    state_spot.dir_id = tags_active_tag_key_;
    browse_spots_["tags:__state__"] = state_spot;
    state_.settings.browse_spots["tags:__state__"] = state_spot;

    std::string spot_key = "tags:" + tags_active_tag_key_;
    BrowseSpot spot;
    spot.dir_id = tags_active_tag_name_;
    spot.selected_index = selected_index_;
#if CRATEBRIDGE_HAVE_LVGL
    if (file_list_) {
      spot.scroll_y = std::max(0, static_cast<int>(lv_obj_get_scroll_y(static_cast<lv_obj_t*>(file_list_))));
    }
#endif
    browse_spots_[spot_key] = spot;
    state_.settings.browse_spots[spot_key] = spot;
    return;
  }
  if (viewing_favorites_ || !current_browse_source()) return;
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
      persist_settings_async();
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
  persist_settings_async();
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
  persist_settings_async();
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

std::vector<LocalDriveInfo> AppUi::discover_ui_drives() const {
  return LocalSource::discover_drives(state_.settings.show_system_drive);
}

std::string AppUi::current_tag_source_key() const {
  if (active_kind_ == SourceKind::Local) {
    if (local_root_path_.empty()) return {};
    auto drives = discover_ui_drives();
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
    for (const auto& d : discover_ui_drives()) {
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

void AppUi::select_tags_view(bool restore_saved) {
  save_current_browse_spot();
  nav_generation_.fetch_add(1);
  stop_preview_for_navigation();
  viewing_favorites_ = false;
  viewing_tags_ = true;
  tags_active_tag_key_.clear();
  tags_active_tag_name_.clear();
  current_dir_id_.clear();

  if (restore_saved) {
    auto sit = browse_spots_.find("tags:__state__");
    if (sit != browse_spots_.end() && !sit->second.dir_id.empty()) {
      const std::string saved_key = sit->second.dir_id;
      std::vector<TagSummary> all_tags;
      if (state_.tags_mutex) {
        std::lock_guard<std::mutex> lock(*state_.tags_mutex);
        all_tags = state_.tags.list_all_tags();
      } else {
        all_tags = state_.tags.list_all_tags();
      }
      for (const auto& ts : all_tags) {
        if (ts.key == saved_key) {
          tags_active_tag_key_ = ts.key;
          tags_active_tag_name_ = ts.name;
          current_dir_id_ = ts.name;
          break;
        }
      }
    }
  } else {
    BrowseSpot cleared;
    browse_spots_["tags:__state__"] = cleared;
    state_.settings.browse_spots["tags:__state__"] = cleared;
  }

  persist_settings_async();
  current_source_label_ = "Tags";
  set_screen(UiScreen::Browse);
  rebuild_tags_entries();

  int saved_sel = -1;
  int saved_scroll = 0;
  auto spot_it = browse_spots_.find("tags:" + tags_active_tag_key_);
  if (spot_it != browse_spots_.end()) {
    saved_sel = entries_.empty()
                    ? -1
                    : std::clamp(spot_it->second.selected_index, -1,
                                 static_cast<int>(entries_.size()) - 1);
    saved_scroll = std::max(0, spot_it->second.scroll_y);
  }
  selected_index_ = saved_sel;
  update_top_bar();
  rebuild_breadcrumb_bar();
  update_sidebar_highlight();
#if CRATEBRIDGE_HAVE_LVGL
  if (file_list_) {
    lv_obj_t* list = static_cast<lv_obj_t*>(file_list_);
    lv_obj_scroll_to_y(list, saved_scroll, LV_ANIM_OFF);
    update_virtual_rows();
  }
#else
  (void)saved_scroll;
#endif
}

void AppUi::open_tag_folder(const std::string& tag_key, const std::string& tag_name) {
  if (viewing_tags_) save_current_browse_spot();
  stop_preview_for_navigation();
  viewing_favorites_ = false;
  viewing_tags_ = true;
  tags_active_tag_key_ = tag_key;
  tags_active_tag_name_ = tag_name;
  current_dir_id_ = tag_name;
  BrowseSpot st;
  st.dir_id = tag_key;
  browse_spots_["tags:__state__"] = st;
  state_.settings.browse_spots["tags:__state__"] = st;
  persist_settings_async();
  rebuild_tags_entries();

  int saved_sel = -1;
  int saved_scroll = 0;
  auto spot_it = browse_spots_.find("tags:" + tag_key);
  if (spot_it != browse_spots_.end()) {
    saved_sel = entries_.empty()
                    ? -1
                    : std::clamp(spot_it->second.selected_index, -1,
                                 static_cast<int>(entries_.size()) - 1);
    saved_scroll = std::max(0, spot_it->second.scroll_y);
  }
  selected_index_ = saved_sel;
  update_top_bar();
  rebuild_breadcrumb_bar();
  update_sidebar_highlight();
#if CRATEBRIDGE_HAVE_LVGL
  if (file_list_) {
    lv_obj_t* list = static_cast<lv_obj_t*>(file_list_);
    lv_obj_scroll_to_y(list, saved_scroll, LV_ANIM_OFF);
    update_virtual_rows();
  }
#else
  (void)saved_scroll;
#endif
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
    for (const auto& d : discover_ui_drives()) {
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

void AppUi::snapshot_save_modal_return_state() {
  SaveModalReturnState snap;
  snap.valid = true;
  snap.active_screen = active_screen_;
  snap.selected_index = selected_index_;
  snap.seek_ratio = seek_ratio_;
  snap.last_stopped_ratio = last_stopped_ratio_;
  snap.browse_start_ratio = browse_start_ratio_;
  snap.browse_end_ratio = browse_end_ratio_;
  snap.browse_view_start = browse_view_start_;
  snap.browse_view_end = browse_view_end_;
  snap.stems_start_ratio = stems_start_ratio_;
  snap.stems_end_ratio = stems_end_ratio_;
  snap.stems_view_start = stems_view_start_;
  snap.stems_view_end = stems_view_end_;
  snap.qlink_bank = qlink_bank_;
  snap.stems_selected_idx = stems_selected_idx_;
  snap.stem_playheads.reserve(stems_outputs_.size());
  for (const auto& s : stems_outputs_) {
    snap.stem_playheads.push_back(s.playhead_ratio);
  }
#if CRATEBRIDGE_HAVE_LVGL
  if (file_list_) {
    snap.browse_scroll_y =
        std::max(0, static_cast<int>(lv_obj_get_scroll_y(static_cast<lv_obj_t*>(file_list_))));
  }
  if (stems_output_list_) {
    snap.stems_scroll_y = std::max(
        0, static_cast<int>(lv_obj_get_scroll_y(static_cast<lv_obj_t*>(stems_output_list_))));
  }
  if (lv_group_t* grp = lv_group_get_default()) {
    snap.focused_obj = lv_group_get_focused(grp);
  }
#endif
  save_modal_return_ = std::move(snap);
}

void AppUi::restore_save_modal_return_state() {
  if (!save_modal_return_.valid) return;
  const SaveModalReturnState snap = std::move(save_modal_return_);
  save_modal_return_ = SaveModalReturnState{};

  if (active_screen_ != snap.active_screen) {
    switch_center_panel(snap.active_screen);
  }
  selected_index_ = snap.selected_index;
  seek_ratio_ = snap.seek_ratio;
  last_stopped_ratio_ = snap.last_stopped_ratio;
  browse_start_ratio_ = snap.browse_start_ratio;
  browse_end_ratio_ = snap.browse_end_ratio;
  browse_view_start_ = snap.browse_view_start;
  browse_view_end_ = snap.browse_view_end;
  stems_start_ratio_ = snap.stems_start_ratio;
  stems_end_ratio_ = snap.stems_end_ratio;
  stems_view_start_ = snap.stems_view_start;
  stems_view_end_ = snap.stems_view_end;
  if (snap.stem_playheads.size() == stems_outputs_.size()) {
    for (std::size_t i = 0; i < stems_outputs_.size(); ++i) {
      stems_outputs_[i].playhead_ratio = snap.stem_playheads[i];
    }
  }
  qlink_bank_ = snap.qlink_bank;
  stems_selected_idx_ = snap.stems_selected_idx;
  ensure_valid_selected_stem();

#if CRATEBRIDGE_HAVE_LVGL
  if (file_list_) {
    lv_obj_t* fl = static_cast<lv_obj_t*>(file_list_);
    lv_obj_scroll_to_y(fl, snap.browse_scroll_y, LV_ANIM_OFF);
  }
  if (snap.active_screen == UiScreen::Browse) {
    update_file_selection_visuals();
    if (selected_index_ >= 0 && static_cast<std::size_t>(selected_index_) < entries_.size()) {
      invalidate_waveform_for_node(entries_[static_cast<std::size_t>(selected_index_)].id);
    }
  } else if (snap.active_screen == UiScreen::Stems) {
    if (stems_output_list_) {
      lv_obj_scroll_to_y(static_cast<lv_obj_t*>(stems_output_list_), snap.stems_scroll_y, LV_ANIM_OFF);
    }
    if (stems_wave_panel_) {
      lv_obj_invalidate(static_cast<lv_obj_t*>(stems_wave_panel_));
    }
    for (void* w : stems_wf_widgets_) {
      if (w) lv_obj_invalidate(static_cast<lv_obj_t*>(w));
    }
    update_stems_controls_ui();
  }
  if (modal_copy_name_ta_) {
    lv_obj_remove_state(static_cast<lv_obj_t*>(modal_copy_name_ta_), LV_STATE_FOCUSED);
  }
  if (snap.focused_obj) {
    if (lv_group_t* grp = lv_group_get_default()) {
      auto* fo = static_cast<lv_obj_t*>(snap.focused_obj);
      if (lv_obj_get_group(fo) == grp) {
        lv_group_focus_obj(fo);
      }
    }
  }
#endif
  update_transport_labels();
}

bool AppUi::is_copy_dest_modal_open() const {
#if CRATEBRIDGE_HAVE_LVGL
  return modal_copy_dest_ && !lv_obj_is_hidden(static_cast<lv_obj_t*>(modal_copy_dest_));
#else
  return false;
#endif
}

bool AppUi::is_virtual_keyboard_open() const {
#if CRATEBRIDGE_HAVE_LVGL
  return keyboard_ && !lv_obj_is_hidden(static_cast<lv_obj_t*>(keyboard_));
#else
  return false;
#endif
}

void AppUi::open_copy_name_keyboard_for_test() {
  if (modal_copy_name_ta_) {
    show_keyboard_for(modal_copy_name_ta_, false);
  }
}

std::array<int, 4> AppUi::copy_dest_modal_layout_for_test() const {
#if CRATEBRIDGE_HAVE_LVGL
  if (!modal_copy_dest_) return {0, 0, 0, 0};
  auto* cd = static_cast<lv_obj_t*>(modal_copy_dest_);
  lv_obj_update_layout(cd);
  int y = static_cast<int>(lv_obj_get_y(cd));
  int h = static_cast<int>(lv_obj_get_height(cd));
  int lh = modal_copy_dest_list_
               ? static_cast<int>(lv_obj_get_height(static_cast<lv_obj_t*>(modal_copy_dest_list_)))
               : 0;
  int ny = modal_copy_name_ta_
               ? static_cast<int>(lv_obj_get_y(static_cast<lv_obj_t*>(modal_copy_name_ta_)))
               : 0;
  return {y, h, lh, ny};
#else
  return {0, 0, 0, 0};
#endif
}

std::string AppUi::copy_here_btn_text_for_test() const {
#if CRATEBRIDGE_HAVE_LVGL
  if (!modal_copy_here_btn_) return {};
  lv_obj_t* lbl = lv_obj_get_child(static_cast<lv_obj_t*>(modal_copy_here_btn_), 0);
  const char* s = lbl ? lv_label_get_text(lbl) : nullptr;
  return s ? std::string(s) : std::string{};
#else
  return {};
#endif
}

std::string AppUi::kb_input_bar_text_for_test() const {
#if CRATEBRIDGE_HAVE_LVGL
  return kb_input_ta_ ? ta_text(kb_input_ta_) : std::string{};
#else
  return {};
#endif
}

void AppUi::click_kb_clear_for_test() {
#if CRATEBRIDGE_HAVE_LVGL
  if (kb_clear_btn_) {
    lv_obj_send_event(static_cast<lv_obj_t*>(kb_clear_btn_), LV_EVENT_CLICKED, nullptr);
  }
#endif
}

std::string AppUi::qlink_bank_label_text_for_test() const {
#if CRATEBRIDGE_HAVE_LVGL
  if (!qlink_bank_label_) return {};
  const char* s = lv_label_get_text(static_cast<lv_obj_t*>(qlink_bank_label_));
  return s ? std::string(s) : std::string{};
#else
  return {};
#endif
}

void AppUi::open_qlink_overlay_for_test() {
#if CRATEBRIDGE_HAVE_LVGL
  set_qlink_overlay_visible(true);
  update_qlink_overlay();
#endif
}

void AppUi::sync_copy_dest_focus_for_row(void* row) {
#if CRATEBRIDGE_HAVE_LVGL
  if (!modal_copy_dest_list_ || !row) return;
  lv_obj_t* list = static_cast<lv_obj_t*>(modal_copy_dest_list_);
  const std::uint32_t cnt = lv_obj_get_child_count(list);
  int clickable_idx = 0;
  for (std::uint32_t i = 0; i < cnt; ++i) {
    lv_obj_t* ch = lv_obj_get_child(list, static_cast<std::int32_t>(i));
    if (!lv_obj_check_type(ch, &lv_button_class)) continue;
    if (ch == row) {
      copy_dest_focus_idx_ = clickable_idx;
      return;
    }
    ++clickable_idx;
  }
#else
  (void)row;
#endif
}

void AppUi::move_copy_dest_focus(int step) {
#if CRATEBRIDGE_HAVE_LVGL
  if (!modal_copy_dest_list_) return;
  lv_obj_t* list = static_cast<lv_obj_t*>(modal_copy_dest_list_);
  std::vector<lv_obj_t*> rows;
  const std::uint32_t cnt = lv_obj_get_child_count(list);
  for (std::uint32_t i = 0; i < cnt; ++i) {
    lv_obj_t* ch = lv_obj_get_child(list, static_cast<std::int32_t>(i));
    if (lv_obj_check_type(ch, &lv_button_class)) {
      rows.push_back(ch);
    }
  }
  if (rows.empty()) {
    copy_dest_focus_idx_ = -1;
    return;
  }
  const int n = static_cast<int>(rows.size());
  if (copy_dest_focus_idx_ < 0 || copy_dest_focus_idx_ >= n) {
    copy_dest_focus_idx_ = (step >= 0) ? 0 : (n - 1);
  } else {
    copy_dest_focus_idx_ = std::clamp(copy_dest_focus_idx_ + ((step >= 0) ? 1 : -1), 0, n - 1);
  }
  lv_obj_t* target = rows[static_cast<std::size_t>(copy_dest_focus_idx_)];
  select_modal_row(list, target, kColBtnHi, kColCard);
  lv_obj_scroll_to_view(target, LV_ANIM_OFF);
#else
  (void)step;
#endif
}

void AppUi::activate_copy_dest_focus() {
#if CRATEBRIDGE_HAVE_LVGL
  if (!modal_copy_dest_list_) return;
  lv_obj_t* list = static_cast<lv_obj_t*>(modal_copy_dest_list_);
  std::vector<lv_obj_t*> rows;
  const std::uint32_t cnt = lv_obj_get_child_count(list);
  for (std::uint32_t i = 0; i < cnt; ++i) {
    lv_obj_t* ch = lv_obj_get_child(list, static_cast<std::int32_t>(i));
    if (lv_obj_check_type(ch, &lv_button_class)) {
      rows.push_back(ch);
    }
  }
  if (rows.empty()) return;
  if (copy_dest_focus_idx_ < 0 || copy_dest_focus_idx_ >= static_cast<int>(rows.size())) {
    copy_dest_focus_idx_ = 0;
  }
  lv_obj_t* target = rows[static_cast<std::size_t>(copy_dest_focus_idx_)];
  lv_obj_send_event(target, LV_EVENT_CLICKED, nullptr);
#endif
}

void AppUi::update_copy_here_btn_label() {
#if CRATEBRIDGE_HAVE_LVGL
  if (!modal_copy_here_btn_) return;
  lv_obj_t* lbl = lv_obj_get_child(static_cast<lv_obj_t*>(modal_copy_here_btn_), 0);
  if (!lbl) return;
  if (copy_creating_folder_) {
    lv_label_set_text(lbl, "Create");
    return;
  }
  lv_label_set_text(lbl,
                    (copy_dest_purpose_ == CopyDestPurpose::CopyFile)
                        ? "Copy here"
                        : (copy_dest_purpose_ == CopyDestPurpose::SettingsExport
                               ? "Export here"
                               : "Save here"));
#endif
}

void AppUi::record_last_save_dest() {
  if (copy_dest_purpose_ == CopyDestPurpose::SettingsExport ||
      !copy_step_folders_ || copy_dest_read_only_ || copy_dest_root_id_.empty()) {
    return;
  }
  BrowseSpot spot;
  spot.dir_id = std::string(copy_dest_is_local_ ? "local:" : "smb:") + copy_dest_root_id_ +
                "\n" + clean_subpath(copy_dest_cur_dir_);
  browse_spots_["save_dest:__last__"] = spot;
  state_.settings.browse_spots["save_dest:__last__"] = spot;
}

void AppUi::show_copy_dest_modal() {
#if CRATEBRIDGE_HAVE_LVGL
  if (!modal_copy_dest_) return;
  snapshot_save_modal_return_state();
  copy_dest_focus_idx_ = -1;
  if (modal_copy_title_) {
    const char* t = (copy_dest_purpose_ == CopyDestPurpose::StemsSaveAll)
                        ? "Save All Stems"
                        : (copy_dest_purpose_ == CopyDestPurpose::StemsSaveSingle
                               ? "Save Stem"
                               : (copy_dest_purpose_ == CopyDestPurpose::BrowseSaveBaked
                                      ? "Save"
                                      : (copy_dest_purpose_ == CopyDestPurpose::SettingsExport
                                             ? "Export Settings"
                                             : "Copy")));
    lv_label_set_text(static_cast<lv_obj_t*>(modal_copy_title_), t);
  }
  if (modal_copy_vault_chk_) {
    lv_obj_t* chk = static_cast<lv_obj_t*>(modal_copy_vault_chk_);
    const bool is_exp = (copy_dest_purpose_ == CopyDestPurpose::SettingsExport);
    lv_obj_set_hidden(chk, !is_exp);
    lv_obj_remove_state(chk, LV_STATE_CHECKED);
    const bool has_v = (svc_.vault && svc_.vault->has_vault_file());
    lv_obj_set_disabled(chk, !has_v);
    lv_obj_set_style_opa(chk, has_v ? LV_OPA_COVER : LV_OPA_40, 0);
  }
  if (modal_copy_name_ta_) {
    const bool show_name = (copy_dest_purpose_ == CopyDestPurpose::StemsSaveSingle ||
                            copy_dest_purpose_ == CopyDestPurpose::BrowseSaveBaked ||
                            copy_dest_purpose_ == CopyDestPurpose::SettingsExport);
    lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_copy_name_ta_), !show_name);
    if (modal_copy_dest_list_) {
      lv_obj_set_height(static_cast<lv_obj_t*>(modal_copy_dest_list_), show_name ? 240 : 292);
    }
    if (copy_dest_purpose_ == CopyDestPurpose::BrowseSaveBaked) {
      std::string src_for_name = pending_copy_node_.name;
      if (state_.settings.warp.bpm_warp_enabled && state_.settings.warp.pitch_warp_enabled) {
        const std::string tk = state_.settings.warp.target_key.empty()
                                   ? std::string("C")
                                   : state_.settings.warp.target_key;
        src_for_name = rewrite_filename_stem_for_key(pending_copy_node_.name, tk) + ".wav";
      }
      std::string def_name = compute_unique_baked_filename_from_set({}, src_for_name);
      lv_textarea_set_text(static_cast<lv_obj_t*>(modal_copy_name_ta_), def_name.c_str());
    } else if (copy_dest_purpose_ == CopyDestPurpose::StemsSaveSingle &&
               stems_save_target_idx_ < stems_outputs_.size()) {
      const std::string base = fs::path(stems_node_.name).stem().string();
      const std::string stem_lbl = stems_outputs_[stems_save_target_idx_].label;
      std::string def_name = compute_unique_stem_filename_from_set({}, base, stem_lbl);
      lv_textarea_set_text(static_cast<lv_obj_t*>(modal_copy_name_ta_), def_name.c_str());
    } else if (copy_dest_purpose_ == CopyDestPurpose::SettingsExport) {
      lv_textarea_set_text(static_cast<lv_obj_t*>(modal_copy_name_ta_), "cratebridge-backup.json");
    } else {
      lv_textarea_set_text(static_cast<lv_obj_t*>(modal_copy_name_ta_), "");
    }
    if (show_name) {
      select_all_textarea_for_edit(modal_copy_name_ta_);
    } else {
      kb_select_all_pending_ = false;
    }
  }
  copy_step_folders_ = false;
  copy_creating_folder_ = false;
  copy_dest_error_.clear();
  copy_dest_cur_dir_.clear();
  copy_dest_selected_dir_.clear();
  copy_dest_last_tap_dir_.clear();
  copy_dest_last_tap_ms_ = 0;
  copy_dest_subdirs_.clear();
  if (modal_copy_folder_ta_) {
    lv_textarea_set_text(static_cast<lv_obj_t*>(modal_copy_folder_ta_), "");
    lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_copy_folder_ta_), true);
  }
  update_copy_here_btn_label();

  bool restored_last = false;
  if (copy_dest_purpose_ != CopyDestPurpose::SettingsExport) {
    auto sit = browse_spots_.find("save_dest:__last__");
    if (sit != browse_spots_.end() && !sit->second.dir_id.empty()) {
      const auto nl = sit->second.dir_id.find('\n');
      const std::string tag = (nl == std::string::npos) ? sit->second.dir_id
                                                        : sit->second.dir_id.substr(0, nl);
      const std::string saved_sub =
          (nl == std::string::npos) ? std::string{}
                                    : clean_subpath(sit->second.dir_id.substr(nl + 1));
      if (tag.rfind("local:", 0) == 0) {
        const std::string root_id = tag.substr(6);
        for (const auto& d : LocalSource::discover_drives()) {
          if (d.present && !d.read_only && d.mount_path == root_id) {
            std::string sub = saved_sub;
            std::error_code ec;
            while (!sub.empty()) {
              fs::path p = fs::path(d.mount_path) / sub;
              if (fs::exists(p, ec) && fs::is_directory(p, ec)) break;
              auto slash = sub.find_last_of('/');
              sub = (slash == std::string::npos) ? std::string{} : sub.substr(0, slash);
            }
            copy_step_folders_ = true;
            copy_dest_is_local_ = true;
            copy_dest_read_only_ = false;
            copy_dest_root_id_ = d.mount_path;
            copy_dest_label_ = d.label;
            copy_dest_cur_dir_ = sub;
            restored_last = true;
            break;
          }
        }
      } else if (tag.rfind("smb:", 0) == 0) {
        const std::string root_id = tag.substr(4);
        for (const auto& sp : state_.settings.profiles) {
          if (sp.id == root_id) {
            copy_step_folders_ = true;
            copy_dest_is_local_ = false;
            copy_dest_read_only_ = false;
            copy_dest_root_id_ = sp.id;
            copy_dest_label_ = format_profile_display(sp);
            copy_dest_cur_dir_ = saved_sub;
            restored_last = true;
            break;
          }
        }
        if (!restored_last) {
          auto mit = mounted_sources_.find(root_id);
          if (mit != mounted_sources_.end() && mit->second &&
              mit->second->auth_state() == AuthState::Ready) {
            copy_step_folders_ = true;
            copy_dest_is_local_ = false;
            copy_dest_read_only_ = false;
            copy_dest_root_id_ = root_id;
            copy_dest_label_ = root_id;
            copy_dest_cur_dir_ = saved_sub;
            restored_last = true;
          }
        }
      }
    }
  }

  if (restored_last) {
    refresh_copy_dest_folders();
  } else {
    copy_list_gen_++;
    rebuild_copy_dest_modal_contents();
  }
  lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_copy_dest_), false);
  lv_obj_move_foreground(static_cast<lv_obj_t*>(modal_copy_dest_));
#endif
}

void AppUi::begin_copy_dest_new_folder() {
  if (!copy_step_folders_ || copy_dest_read_only_) return;
  copy_dest_error_.clear();
  copy_creating_folder_ = true;
#if CRATEBRIDGE_HAVE_LVGL
  update_copy_here_btn_label();
  if (modal_copy_name_ta_) {
    lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_copy_name_ta_), true);
  }
  if (modal_copy_vault_chk_) {
    lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_copy_vault_chk_), true);
  }
  if (modal_copy_folder_ta_) {
    lv_textarea_set_text(static_cast<lv_obj_t*>(modal_copy_folder_ta_), "");
    lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_copy_folder_ta_), false);
    show_keyboard_for(modal_copy_folder_ta_, false);
  }
  rebuild_copy_dest_modal_contents();
#endif
}

void AppUi::cancel_copy_dest_new_folder() {
  copy_creating_folder_ = false;
#if CRATEBRIDGE_HAVE_LVGL
  update_copy_here_btn_label();
  if (modal_copy_folder_ta_) {
    lv_textarea_set_text(static_cast<lv_obj_t*>(modal_copy_folder_ta_), "");
    lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_copy_folder_ta_), true);
  }
  if (modal_copy_name_ta_) {
    const bool show_name = (copy_dest_purpose_ == CopyDestPurpose::StemsSaveSingle ||
                            copy_dest_purpose_ == CopyDestPurpose::BrowseSaveBaked ||
                            copy_dest_purpose_ == CopyDestPurpose::SettingsExport);
    lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_copy_name_ta_), !show_name);
    if (show_name) select_all_textarea_for_edit(modal_copy_name_ta_);
  }
  if (modal_copy_vault_chk_ && copy_dest_purpose_ == CopyDestPurpose::SettingsExport) {
    lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_copy_vault_chk_), false);
  }
  hide_keyboard();
#endif
}

bool AppUi::commit_copy_dest_new_folder_name(const std::string& raw_name) {
  if (!copy_step_folders_ || copy_dest_read_only_) {
    copy_dest_error_ = "Destination is read-only";
    rebuild_copy_dest_modal_contents();
    return false;
  }
  auto valid = validate_directory_name(raw_name);
  if (!valid.ok()) {
    copy_dest_error_ = valid.error.message;
    if (raw_name.find_first_not_of(" \t\r\n") == std::string::npos) {
      copy_dest_error_ = "Enter a folder name";
    }
    hide_keyboard();
    rebuild_copy_dest_modal_contents();
    return false;
  }
  const std::string dir_name = valid.value;
  auto to_low = [](std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
  };
  const std::string low_want = to_low(dir_name);
  for (const auto& sub : copy_dest_subdirs_) {
    if (to_low(sub.name) == low_want) {
      copy_dest_error_ = "Folder already exists";
      hide_keyboard();
      rebuild_copy_dest_modal_contents();
      return false;
    }
  }
  const std::string parent_dir = clean_subpath(copy_dest_cur_dir_);
  const std::string new_rel = parent_dir.empty() ? dir_name : (parent_dir + "/" + dir_name);

  if (copy_dest_is_local_) {
    LocalSource ls(copy_dest_root_id_, copy_dest_label_);
    SourceProfile prof;
    prof.kind = SourceKind::Local;
    prof.share = copy_dest_root_id_;
    Error err = ls.connect(prof, {});
    if (err.ok()) {
      err = ls.create_directory(Node{parent_dir, parent_dir, "", NodeKind::Directory}, dir_name);
    }
    if (!err.ok()) {
      copy_dest_error_ = err.message;
      hide_keyboard();
      rebuild_copy_dest_modal_contents();
      return false;
    }
    copy_dest_error_.clear();
    cancel_copy_dest_new_folder();
    copy_dest_cur_dir_ = new_rel;
    refresh_copy_dest_folders();
    return true;
  }

  auto it = mounted_sources_.find(copy_dest_root_id_);
  if (it == mounted_sources_.end() || !it->second ||
      it->second->auth_state() != AuthState::Ready) {
    copy_dest_error_ = "Destination not connected";
    hide_keyboard();
    rebuild_copy_dest_modal_contents();
    return false;
  }
  std::shared_ptr<RemoteSource> dst_src = it->second;
  const std::uint64_t gen = ++copy_list_gen_;
  hide_keyboard();
#if CRATEBRIDGE_HAVE_LVGL
  if (modal_copy_path_) {
    lv_label_set_text(static_cast<lv_obj_t*>(modal_copy_path_),
                      ("Creating " + dir_name + "...").c_str());
    lv_obj_set_style_text_color(static_cast<lv_obj_t*>(modal_copy_path_),
                                lv_color_hex(kColMuted), 0);
  }
#endif
  enqueue_worker_task([this, dst_src, parent_dir, dir_name, new_rel, gen]() {
    auto st_res = dst_src->stat(Node{new_rel, dir_name, parent_dir, NodeKind::Directory});
    Error err = st_res.ok()
                    ? Error::make(ErrorCode::AlreadyExists, "Folder already exists")
                    : dst_src->create_directory(
                          Node{parent_dir, parent_dir, "", NodeKind::Directory}, dir_name);
    post_ui_update([this, err, new_rel, gen]() {
      if (gen != copy_list_gen_ || !copy_step_folders_) return;
      if (!err.ok()) {
        copy_dest_error_ = err.message;
        rebuild_copy_dest_modal_contents();
        return;
      }
      copy_dest_error_.clear();
      cancel_copy_dest_new_folder();
      copy_dest_cur_dir_ = new_rel;
      refresh_copy_dest_folders();
    });
  });
  return true;
}

void AppUi::commit_copy_dest_new_folder() {
#if CRATEBRIDGE_HAVE_LVGL
  std::string raw = modal_copy_folder_ta_ ? ta_text(modal_copy_folder_ta_) : std::string{};
  (void)commit_copy_dest_new_folder_name(raw);
#endif
}

bool AppUi::create_copy_dest_folder_for_test(const std::string& raw_name) {
  return commit_copy_dest_new_folder_name(raw_name);
}

void AppUi::open_copy_dest_folder_for_test(const std::string& root_path,
                                           const std::string& label,
                                           const std::string& sub_dir) {
  copy_step_folders_ = true;
  copy_dest_is_local_ = true;
  copy_dest_read_only_ = false;
  copy_dest_root_id_ = root_path;
  copy_dest_label_ = label;
  copy_dest_cur_dir_ = clean_subpath(sub_dir);
  refresh_copy_dest_folders();
}

void AppUi::rebuild_copy_dest_modal_contents() {
#if CRATEBRIDGE_HAVE_LVGL
  if (!modal_copy_dest_list_) return;
  lv_obj_t* list = static_cast<lv_obj_t*>(modal_copy_dest_list_);
  copy_dest_focus_idx_ = -1;
  lv_obj_clean(list);

  if (modal_copy_back_btn_) {
    lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_copy_back_btn_), !copy_step_folders_);
  }
  if (modal_copy_new_folder_btn_) {
    const bool show_nf = copy_step_folders_ && !copy_dest_read_only_;
    lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_copy_new_folder_btn_), !show_nf);
  }
  if (modal_copy_here_btn_) {
    lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_copy_here_btn_), !copy_step_folders_);
    if (copy_step_folders_) {
      update_copy_here_btn_label();
      bool same_file = false;
      if (copy_dest_purpose_ == CopyDestPurpose::CopyFile && !copy_creating_folder_) {
        if (copy_dest_is_local_ && active_kind_ == SourceKind::Local &&
            copy_dest_root_id_ == local_root_path_) {
          std::string src_parent = clean_subpath(pending_copy_node_.parent_id);
          same_file = (src_parent == clean_subpath(copy_dest_cur_dir_));
        } else if (!copy_dest_is_local_ && active_kind_ == SourceKind::Smb &&
                   copy_dest_root_id_ == active_profile_id_) {
          std::string src_parent = clean_subpath(pending_copy_node_.parent_id);
          same_file = (src_parent == clean_subpath(copy_dest_cur_dir_));
        }
      }
      bool can_copy = !copy_dest_read_only_ && !same_file;
      lv_obj_set_disabled(static_cast<lv_obj_t*>(modal_copy_here_btn_), !can_copy);
      lv_obj_set_style_opa(static_cast<lv_obj_t*>(modal_copy_here_btn_),
                           can_copy ? LV_OPA_COVER : LV_OPA_40, 0);
    }
  }
  if (modal_copy_path_) {
    lv_obj_t* pl = static_cast<lv_obj_t*>(modal_copy_path_);
    if (!copy_dest_error_.empty()) {
      lv_label_set_text(pl, copy_dest_error_.c_str());
      lv_obj_set_style_text_color(pl, lv_color_hex(kColAccent), 0);
    } else {
      std::string ptxt = "Select destination";
      if (copy_step_folders_) {
        ptxt = copy_dest_label_ + (copy_dest_cur_dir_.empty() ? " /" : (" / " + copy_dest_cur_dir_));
      }
      lv_label_set_text(pl, ptxt.c_str());
      lv_obj_set_style_text_color(pl, lv_color_hex(kColMuted), 0);
    }
  }

  if (!copy_step_folders_) {
    struct DestChoice {
      bool is_local;
      bool read_only;
      std::string root_id;
      std::string label;
      std::string start_dir;
      std::string tap_key;
    };
    auto add_dest = [&](const std::string& display, bool is_local, bool read_only,
                        const std::string& root_id, const std::string& label,
                        const std::string& start_dir) {
      const std::string tap_key = std::string(is_local ? "local:" : "smb:") + root_id;
      const bool is_sel = (!tap_key.empty() && tap_key == copy_dest_selected_dir_);
      lv_obj_t* b = make_btn(list, display.c_str(), 524, 44, is_sel ? kColSelBg : kColCard, [](lv_event_t* e) {
        auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
        auto* target = static_cast<lv_obj_t*>(lv_event_get_target(e));
        auto* d = static_cast<DestChoice*>(lv_obj_get_user_data(target));
        if (!self || !d) return;
        if (AppUi::evaluate_double_tap(d->tap_key, self->copy_dest_last_tap_dir_,
                                       self->copy_dest_last_tap_ms_, self->ui_clock_ms_, 500u)) {
          self->copy_step_folders_ = true;
          self->copy_dest_is_local_ = d->is_local;
          self->copy_dest_read_only_ = d->read_only;
          self->copy_dest_root_id_ = d->root_id;
          self->copy_dest_label_ = d->label;
          self->copy_dest_cur_dir_ = d->start_dir;
          self->refresh_copy_dest_folders();
          return;
        }
        self->copy_dest_selected_dir_ = d->tap_key;
        self->sync_copy_dest_focus_for_row(target);
        select_modal_row(static_cast<lv_obj_t*>(self->modal_copy_dest_list_),
                         target, kColBtnHi, kColCard);
      }, this);
      set_modal_row_selected(b, is_sel, kColBtnHi, kColCard);
      lv_obj_t* lbl = lv_obj_get_child(b, 0);
      if (lbl) {
        lv_obj_set_width(lbl, 500);
        lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_LEFT, 0);
        lv_label_set_long_mode(lbl, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_align(lbl, LV_ALIGN_LEFT_MID, 4, 0);
      }
      lv_obj_set_user_data(b, new DestChoice{is_local, read_only, root_id, label, start_dir, tap_key});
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
    std::vector<std::string> added_smb_ids;
    for (const auto& sp : state_.settings.profiles) {
      std::string disp = format_profile_display(sp);
      std::string start_dir = clean_subpath(sp.subpath);
      std::string row_disp = std::string(LV_SYMBOL_HOME) + " " + disp;
      add_dest(row_disp, false, false, sp.id, disp, start_dir);
      added_smb_ids.push_back(sp.id);
    }
    for (const auto& kv : mounted_sources_) {
      if (!kv.second || kv.second->auth_state() != AuthState::Ready) continue;
      if (std::find(added_smb_ids.begin(), added_smb_ids.end(), kv.first) != added_smb_ids.end()) {
        continue;
      }
      add_dest(std::string(LV_SYMBOL_HOME) + " " + kv.first, false, false, kv.first, kv.first, "");
    }
    if (lv_obj_get_child_count(list) == 0) {
      make_lbl(list, "No writable destinations available.", kColMuted);
    }
    return;
  }

  // Step 2: show subdirectories inside selected destination (single tap selects, double-tap opens).
  if (copy_dest_subdirs_.empty()) {
    make_lbl(list, "(no subfolders)", kColMuted);
    return;
  }
  for (const auto& dir : copy_dest_subdirs_) {
    const std::string sub = clean_subpath(dir.id);
    const bool is_sel = (!sub.empty() && sub == copy_dest_selected_dir_);
    lv_obj_t* b = make_btn(list, (std::string(LV_SYMBOL_DIRECTORY) + " " + dir.name).c_str(),
                           524, 42, is_sel ? kColSelBg : kColCard, [](lv_event_t* e) {
      auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
      auto* target = static_cast<lv_obj_t*>(lv_event_get_target(e));
      auto* dir_id = static_cast<std::string*>(lv_obj_get_user_data(target));
      if (!self || !dir_id) return;
      const std::string clean_id = clean_subpath(*dir_id);
      if (AppUi::evaluate_double_tap(clean_id, self->copy_dest_last_tap_dir_,
                                     self->copy_dest_last_tap_ms_, self->ui_clock_ms_, 500u)) {
        self->copy_dest_cur_dir_ = clean_id;
        self->refresh_copy_dest_folders();
        return;
      }
      self->copy_dest_selected_dir_ = clean_id;
      self->sync_copy_dest_focus_for_row(target);
      select_modal_row(static_cast<lv_obj_t*>(self->modal_copy_dest_list_),
                       target, kColBtnHi, kColCard);
    }, this);
    set_modal_row_selected(b, is_sel, kColBtnHi, kColCard);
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
  if (copy_creating_folder_) cancel_copy_dest_new_folder();
  copy_dest_error_.clear();
  copy_dest_selected_dir_.clear();
  copy_dest_last_tap_dir_.clear();
  copy_dest_last_tap_ms_ = 0;
  copy_dest_subdirs_.clear();
  if (copy_dest_is_local_) {
    LocalSource ls(copy_dest_root_id_, copy_dest_label_);
    SourceProfile prof;
    prof.kind = SourceKind::Local;
    prof.share = copy_dest_root_id_;
    if (ls.connect(prof, {}).ok()) {
      for (;;) {
        auto lr = ls.list(Node{copy_dest_cur_dir_, copy_dest_cur_dir_, "", NodeKind::Directory},
                          ListOptions{false, 0, 500});
        if (lr.ok()) {
          for (auto& e : lr.value.entries) {
            if (e.kind == NodeKind::Directory || e.kind == NodeKind::Root) {
              copy_dest_subdirs_.push_back(std::move(e));
            }
          }
          sort_browser_entries(copy_dest_subdirs_);
          break;
        }
        if (copy_dest_cur_dir_.empty()) break;
        auto slash = copy_dest_cur_dir_.find_last_of('/');
        copy_dest_cur_dir_ =
            (slash == std::string::npos) ? std::string{} : copy_dest_cur_dir_.substr(0, slash);
      }
    }
    record_last_save_dest();
    rebuild_copy_dest_modal_contents();
    return;
  }

  record_last_save_dest();
  auto it = mounted_sources_.find(copy_dest_root_id_);
  std::string cur = copy_dest_cur_dir_;
  if (it == mounted_sources_.end() || !it->second ||
      it->second->auth_state() != AuthState::Ready) {
    auto pit = std::find_if(state_.settings.profiles.begin(), state_.settings.profiles.end(),
                            [&](const SourceProfile& sp) { return sp.id == copy_dest_root_id_; });
    if (pit == state_.settings.profiles.end() || !svc_.registry) {
      copy_dest_read_only_ = true;
      rebuild_copy_dest_modal_contents();
      return;
    }
    SourceProfile sp = *pit;
    std::string pass = resolve_profile_password(sp, "");
    ConnectionCredentials creds{sp.username, pass, sp.guest};
    auto src_ptr = svc_.registry->create(sp.kind);
    if (!src_ptr) {
      copy_dest_read_only_ = true;
      rebuild_copy_dest_modal_contents();
      return;
    }
    auto* raw_src = src_ptr.release();
#if CRATEBRIDGE_HAVE_LVGL
    if (modal_copy_dest_list_) {
      lv_obj_clean(static_cast<lv_obj_t*>(modal_copy_dest_list_));
      make_lbl(static_cast<lv_obj_t*>(modal_copy_dest_list_),
               ("Connecting " + copy_dest_label_ + "...").c_str(), kColMuted);
    }
    if (modal_copy_here_btn_) lv_obj_set_disabled(static_cast<lv_obj_t*>(modal_copy_here_btn_), true);
    if (modal_copy_path_) {
      std::string ptxt = copy_dest_label_ + (cur.empty() ? " /" : (" / " + cur));
      lv_label_set_text(static_cast<lv_obj_t*>(modal_copy_path_), ptxt.c_str());
    }
#endif
    enqueue_worker_task([this, raw_src, sp, creds, cur, gen]() {
      Error cerr = raw_src->connect(sp, creds);
      if (!cerr.ok()) {
        delete raw_src;
        post_ui_update([this, gen, msg = cerr.message]() {
          if (gen != copy_list_gen_ || !copy_step_folders_) return;
          copy_dest_read_only_ = true;
          rebuild_copy_dest_modal_contents();
#if CRATEBRIDGE_HAVE_LVGL
          if (modal_copy_dest_list_) {
            lv_obj_clean(static_cast<lv_obj_t*>(modal_copy_dest_list_));
            make_lbl(static_cast<lv_obj_t*>(modal_copy_dest_list_),
                     ("Connect failed: " + msg).c_str(), kColAccent);
          }
#endif
        });
        return;
      }
      std::string resolved_cur = cur;
      std::vector<Node> subdirs;
      for (;;) {
        auto lr = raw_src->list(Node{resolved_cur, resolved_cur, "", NodeKind::Directory},
                                ListOptions{false, 0, 500});
        if (lr.ok()) {
          for (auto& e : lr.value.entries) {
            if (e.kind == NodeKind::Directory || e.kind == NodeKind::Root) {
              subdirs.push_back(std::move(e));
            }
          }
          sort_browser_entries(subdirs);
          break;
        }
        if (resolved_cur.empty()) break;
        auto slash = resolved_cur.find_last_of('/');
        resolved_cur =
            (slash == std::string::npos) ? std::string{} : resolved_cur.substr(0, slash);
      }
      post_ui_update([this, gen, raw_src, sp, resolved_cur, subdirs = std::move(subdirs)]() mutable {
        mounted_sources_[sp.id] = std::shared_ptr<RemoteSource>(raw_src);
        state_.health.mark_profile_connected(sp.id);
        rebuild_sidebar_mounts();
        if (gen != copy_list_gen_ || !copy_step_folders_) return;
        copy_dest_cur_dir_ = resolved_cur;
        record_last_save_dest();
        copy_dest_subdirs_ = std::move(subdirs);
        rebuild_copy_dest_modal_contents();
      });
    });
    return;
  }
  RemoteSource* dst_src = it->second.get();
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
    std::string resolved_cur = cur;
    std::vector<Node> subdirs;
    for (;;) {
      auto lr = dst_src->list(Node{resolved_cur, resolved_cur, "", NodeKind::Directory},
                              ListOptions{false, 0, 500});
      if (lr.ok()) {
        for (auto& e : lr.value.entries) {
          if (e.kind == NodeKind::Directory || e.kind == NodeKind::Root) {
            subdirs.push_back(std::move(e));
          }
        }
        sort_browser_entries(subdirs);
        break;
      }
      if (resolved_cur.empty()) break;
      auto slash = resolved_cur.find_last_of('/');
      resolved_cur =
          (slash == std::string::npos) ? std::string{} : resolved_cur.substr(0, slash);
    }
    post_ui_update([this, gen, resolved_cur, subdirs = std::move(subdirs)]() mutable {
      if (gen != copy_list_gen_ || !copy_step_folders_) return;
      copy_dest_cur_dir_ = resolved_cur;
      record_last_save_dest();
      copy_dest_subdirs_ = std::move(subdirs);
      rebuild_copy_dest_modal_contents();
    });
  });
}

void AppUi::commit_copy_here() {
  if (!copy_step_folders_ || copy_dest_read_only_) return;
  record_last_save_dest();
  if (copy_dest_purpose_ != CopyDestPurpose::SettingsExport) {
    persist_settings_async();
  }
  bool is_local = copy_dest_is_local_;
  std::string dest_id = is_local
                            ? (copy_dest_cur_dir_.empty()
                                   ? copy_dest_root_id_
                                   : (fs::path(copy_dest_root_id_) / copy_dest_cur_dir_).string())
                            : copy_dest_root_id_;
  std::string dest_label = copy_dest_label_ +
                           (copy_dest_cur_dir_.empty() ? "" : (" / " + copy_dest_cur_dir_));
  std::string dest_sub = is_local ? std::string{} : copy_dest_cur_dir_;
  std::string custom_name;
  bool include_vault = false;
#if CRATEBRIDGE_HAVE_LVGL
  if (modal_copy_name_ta_ &&
      (copy_dest_purpose_ == CopyDestPurpose::StemsSaveSingle ||
       copy_dest_purpose_ == CopyDestPurpose::BrowseSaveBaked ||
       copy_dest_purpose_ == CopyDestPurpose::SettingsExport)) {
    custom_name = ta_text(modal_copy_name_ta_);
  }
  if (modal_copy_vault_chk_ && copy_dest_purpose_ == CopyDestPurpose::SettingsExport) {
    include_vault =
        lv_obj_has_state(static_cast<lv_obj_t*>(modal_copy_vault_chk_), LV_STATE_CHECKED);
  }
#endif
  CopyDestPurpose purpose = copy_dest_purpose_;
  copy_dest_purpose_ = CopyDestPurpose::CopyFile;
  hide_keyboard();
  hide_copy_dest_modal();
  if (purpose == CopyDestPurpose::StemsSaveSingle) {
    export_stem_single_to_dest(stems_save_target_idx_, is_local, dest_id, dest_label,
                               dest_sub, custom_name);
  } else if (purpose == CopyDestPurpose::StemsSaveAll) {
    export_stems_all_to_dest(is_local, dest_id, dest_label, dest_sub);
  } else if (purpose == CopyDestPurpose::BrowseSaveBaked) {
    save_baked_sample_to_dest(is_local, dest_id, dest_label,
                              copy_dest_cur_dir_, copy_dest_root_id_, copy_dest_label_,
                              custom_name);
  } else if (purpose == CopyDestPurpose::SettingsExport) {
    export_settings_to_dest(is_local, dest_id, dest_label, dest_sub, custom_name, include_vault);
  } else {
    start_copy_to_destination(is_local, dest_id, dest_label, false, dest_sub);
  }
}

void AppUi::hide_copy_dest_modal() {
  copy_list_gen_++;
  copy_step_folders_ = false;
  copy_creating_folder_ = false;
  copy_dest_error_.clear();
  copy_dest_focus_idx_ = -1;
  copy_dest_purpose_ = CopyDestPurpose::CopyFile;
  hide_keyboard();
#if CRATEBRIDGE_HAVE_LVGL
  if (modal_copy_new_folder_btn_) {
    lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_copy_new_folder_btn_), true);
  }
  if (modal_copy_folder_ta_) {
    lv_textarea_set_text(static_cast<lv_obj_t*>(modal_copy_folder_ta_), "");
    lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_copy_folder_ta_), true);
  }
  if (modal_copy_vault_chk_) {
    lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_copy_vault_chk_), true);
  }
  if (modal_copy_dest_) {
    lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_copy_dest_), true);
  }
#endif
  restore_save_modal_return_state();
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
  if (active_screen_ == UiScreen::Stems && stems_has_unsaved_outputs()) {
    confirm_unsaved_stems_before(StemsGuardAction::SwitchScreen,
                                 [this]() { force_exit(); });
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
  auto drives = discover_ui_drives();
  last_drive_signature_ = compute_drive_signature(drives);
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
            std::string path = info->first;
            std::string lbl = info->second;
            self->confirm_unsaved_stems_before(StemsGuardAction::SwitchScreen, [self, path, lbl]() {
              self->set_screen(UiScreen::Browse);
              self->open_local_drive(path, lbl);
            });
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
          if (self && id) {
            std::string pid = *id;
            self->confirm_unsaved_stems_before(StemsGuardAction::SwitchScreen,
                                                [self, pid]() { self->select_mount_profile(pid); });
          }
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
  style_btn(side_btn_stems_, active_screen_ == UiScreen::Stems);
  if (side_btn_tags_) {
    lv_obj_t* ic = lv_obj_get_child(static_cast<lv_obj_t*>(side_btn_tags_), 0);
    if (ic) {
      lv_obj_set_style_text_color(ic, lv_color_hex((in_browse && viewing_tags_) ? kColAccent : kColMuted), 0);
    }
  }
  if (side_btn_stems_) {
    lv_obj_t* ic = lv_obj_get_child(static_cast<lv_obj_t*>(side_btn_stems_), 0);
    if (ic) {
      lv_obj_set_style_text_color(ic, lv_color_hex(active_screen_ == UiScreen::Stems ? kColAccent : kColMuted), 0);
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
  style_btn(side_btn_settings_, active_screen_ == UiScreen::Settings);
#endif
}

void AppUi::switch_center_panel(UiScreen screen) {
  const bool leave_bank3 = (screen != UiScreen::Stems && qlink_bank_ == QLinkBank::Bank3);
  const bool leave_bank2 = (screen != UiScreen::Stems && screen != UiScreen::Browse &&
                            qlink_bank_ != QLinkBank::Bank1);
  active_screen_ = screen;
  if (leave_bank3 || leave_bank2) {
    set_qlink_bank(QLinkBank::Bank1);
  }
#if CRATEBRIDGE_HAVE_LVGL
  auto toggle = [&](void* p, bool show) {
    if (!p) return;
    lv_obj_set_hidden(static_cast<lv_obj_t*>(p), !show);
  };
  toggle(panel_browse_, screen == UiScreen::Browse);
  toggle(panel_stems_, screen == UiScreen::Stems);
  toggle(panel_mounts_, screen == UiScreen::MountsVault);
  toggle(panel_web_, screen == UiScreen::WebCompanion);
  toggle(panel_diag_, screen == UiScreen::Diagnostics);
  toggle(panel_settings_, screen == UiScreen::Settings);
#endif
  update_sidebar_highlight();
  if (screen == UiScreen::Stems) update_stems_controls_ui();
}

void AppUi::set_screen(UiScreen screen) {
  hide_keyboard();
  switch_center_panel(screen);
  if (screen == UiScreen::WebCompanion) refresh_web_page();
  if (screen == UiScreen::Diagnostics) refresh_diagnostics();
  if (screen == UiScreen::Settings) update_settings_ui();
}

void AppUi::update_top_bar() {
  update_back_button_state();
}

void AppUi::update_transport_labels() {
#if CRATEBRIDGE_HAVE_LVGL
  const bool warp_on = state_.settings.warp.bpm_warp_enabled;
  const bool has_info =
      (active_screen_ == UiScreen::Stems && stems_has_sample_) ||
      (svc_.player && svc_.player->has_loaded_audio());
  const SampleMusicalInfo& cur_info =
      (active_screen_ == UiScreen::Stems && stems_has_sample_)
          ? stems_source_info_
          : (svc_.player ? svc_.player->sample_info() : SampleMusicalInfo{});
  const bool low_conf =
      warp_on && has_info &&
      cur_info.bpm_source != ValueSource::ManualOverride &&
      (cur_info.bpm <= 0.0 ||
       cur_info.bpm_confidence < kLowConfidenceThreshold);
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
  const int save_en_i = is_browser_save_enabled() ? 1 : 0;
  if (save_en_i != last_ui_save_enabled_) {
    last_ui_save_enabled_ = save_en_i;
    if (save_btn_) {
      lv_obj_t* sb = static_cast<lv_obj_t*>(save_btn_);
      const bool en = (save_en_i != 0);
      lv_obj_set_disabled(sb, !en);
      lv_obj_set_style_opa(sb, en ? LV_OPA_COVER : LV_OPA_40, 0);
      lv_obj_set_style_bg_color(sb, lv_color_hex(en ? kColAccentHi : kColBtnHi), 0);
      lv_obj_set_style_bg_grad_color(sb, lv_color_hex(en ? kColAccent : kColBtn), 0);
      lv_obj_set_style_bg_grad_dir(sb, LV_GRAD_DIR_VER, 0);
      lv_obj_set_style_border_color(sb, lv_color_hex(en ? 0xFB486E : kColBorder), 0);
    }
  }
#endif
  update_qlink_overlay();
}

void AppUi::update_qlink_overlay() {
#if CRATEBRIDGE_HAVE_LVGL
  if (!qlink_overlay_ || !qlink_overlay_visible_) return;
  const bool on_stems = (active_screen_ == UiScreen::Stems);
  const bool bank3 = (qlink_bank_ == QLinkBank::Bank3) && on_stems;
  const bool bank2 = (qlink_bank_ == QLinkBank::Bank2) &&
                     (on_stems || active_screen_ == UiScreen::Browse);
  const bool trim_bank = bank2 || bank3;
  const int bank_i = bank3 ? 2 : (bank2 ? 1 : 0);
  if (bank_i != last_ql_bank_) {
    last_ql_bank_ = bank_i;
    last_ql_seek_ds_ = -999;
    last_ql_warp_on_ = -1;
    last_ql_bpm_ = -999;
    last_ql_pitch_ = -999;
    last_ql_vol_pct_ = -999;
    last_ql_start_ds_ = -999;
    last_ql_end_ds_ = -999;
    last_ql_zoom_x10_ = -999;
    if (qlink_bank_label_) {
      lv_label_set_text(static_cast<lv_obj_t*>(qlink_bank_label_),
                        bank3 ? "Bank 3" : (bank2 ? "Bank 2" : "Bank 1"));
    }
    if (qlink_title_1_) lv_label_set_text(static_cast<lv_obj_t*>(qlink_title_1_), "SEEK");
    if (qlink_title_2_) lv_label_set_text(static_cast<lv_obj_t*>(qlink_title_2_), trim_bank ? "START" : "BPM");
    if (qlink_title_3_) lv_label_set_text(static_cast<lv_obj_t*>(qlink_title_3_), trim_bank ? "END" : "PITCH");
    if (qlink_title_4_) lv_label_set_text(static_cast<lv_obj_t*>(qlink_title_4_), trim_bank ? "ZOOM" : "VOL");
    if (qlink_bpm_arc_) {
      lv_obj_t* a = static_cast<lv_obj_t*>(qlink_bpm_arc_);
      lv_arc_set_range(a, trim_bank ? 0 : 40, trim_bank ? 100 : 220);
      if (trim_bank) {
        lv_obj_set_disabled(a, false);
        lv_obj_set_style_opa(a, LV_OPA_COVER, 0);
      }
    }
    if (qlink_bpm_val_ && trim_bank) {
      lv_obj_set_style_opa(static_cast<lv_obj_t*>(qlink_bpm_val_), LV_OPA_COVER, 0);
    }
    if (qlink_pitch_arc_) {
      lv_obj_t* a = static_cast<lv_obj_t*>(qlink_pitch_arc_);
      lv_arc_set_range(a, trim_bank ? 0 : -12, trim_bank ? 100 : 12);
      if (trim_bank) {
        lv_obj_set_disabled(a, false);
        lv_obj_set_style_opa(a, LV_OPA_COVER, 0);
      }
    }
    if (qlink_pitch_val_ && trim_bank) {
      lv_obj_set_style_opa(static_cast<lv_obj_t*>(qlink_pitch_val_), LV_OPA_COVER, 0);
    }
    if (qlink_vol_arc_) {
      lv_arc_set_range(static_cast<lv_obj_t*>(qlink_vol_arc_), trim_bank ? 10 : 0, trim_bank ? 320 : 100);
    }
  }

  if (bank3) {
    const bool has_sel = (stems_selected_idx_ >= 0 &&
                          is_stem_selectable(static_cast<std::size_t>(stems_selected_idx_)));
    double s_dur = 0.0;
    float s_seek = 0.0f;
    float s_sr = 0.0f;
    float s_er = 1.0f;
    float s_vs = 0.0f;
    float s_ve = 1.0f;
    if (has_sel) {
      const StagedStem& st = stems_outputs_[static_cast<std::size_t>(stems_selected_idx_)];
      s_dur = st.baked_meta.duration_sec;
      s_sr = st.start_ratio;
      s_er = st.end_ratio;
      s_vs = st.view_start;
      s_ve = st.view_end;
      s_seek = st.playhead_ratio;
      if (!stems_source_solo_ && stems_playing_stem_id_ == st.id &&
          svc_.player && svc_.player->is_playing() && s_dur > 0.0) {
        s_seek = static_cast<float>(std::clamp(svc_.player->position_ratio(), 0.0, 1.0));
      }
    }
    const double live_sec = std::clamp(static_cast<double>(s_seek) * s_dur, 0.0, s_dur);
    const int seek_ds = has_sel ? static_cast<int>(std::llround(live_sec * 10.0)) : -1;
    if (seek_ds != last_ql_seek_ds_) {
      last_ql_seek_ds_ = seek_ds;
      if (qlink_seek_arc_) {
        lv_arc_set_value(static_cast<lv_obj_t*>(qlink_seek_arc_),
                         has_sel ? static_cast<int>(s_seek * 100.0f + 0.5f) : 0);
      }
      if (qlink_seek_val_) {
        lv_label_set_text(static_cast<lv_obj_t*>(qlink_seek_val_),
                          has_sel ? format_time_msd(live_sec).c_str() : "--");
      }
    }
    const double s_sec = static_cast<double>(s_sr) * s_dur;
    const int s_ds = has_sel ? static_cast<int>(std::llround(s_sec * 10.0)) : -1;
    if (s_ds != last_ql_start_ds_) {
      last_ql_start_ds_ = s_ds;
      if (qlink_bpm_arc_) {
        lv_arc_set_value(static_cast<lv_obj_t*>(qlink_bpm_arc_),
                         has_sel ? static_cast<int>(s_sr * 100.0f + 0.5f) : 0);
      }
      if (qlink_bpm_val_) {
        lv_label_set_text(static_cast<lv_obj_t*>(qlink_bpm_val_),
                          has_sel ? format_time_msd(s_sec).c_str() : "--");
      }
    }
    const double e_sec = static_cast<double>(s_er) * s_dur;
    const int e_ds = has_sel ? static_cast<int>(std::llround(e_sec * 10.0)) : -1;
    if (e_ds != last_ql_end_ds_) {
      last_ql_end_ds_ = e_ds;
      if (qlink_pitch_arc_) {
        lv_arc_set_value(static_cast<lv_obj_t*>(qlink_pitch_arc_),
                         has_sel ? static_cast<int>(s_er * 100.0f + 0.5f) : 100);
      }
      if (qlink_pitch_val_) {
        lv_label_set_text(static_cast<lv_obj_t*>(qlink_pitch_val_),
                          has_sel ? format_time_msd(e_sec).c_str() : "--");
      }
    }
    float span = std::max(0.03125f, s_ve - s_vs);
    int z10 = has_sel ? std::clamp(static_cast<int>(std::llround((1.0f / span) * 10.0f)), 10, 320) : 10;
    if (z10 != last_ql_zoom_x10_) {
      last_ql_zoom_x10_ = z10;
      if (qlink_vol_arc_) lv_arc_set_value(static_cast<lv_obj_t*>(qlink_vol_arc_), z10);
      if (qlink_vol_val_) {
        char buf[16];
        std::snprintf(buf, sizeof(buf), "%.1fx", static_cast<double>(z10) * 0.1);
        lv_label_set_text(static_cast<lv_obj_t*>(qlink_vol_val_), buf);
      }
    }
    return;
  }

  const double dur_sec =
      (on_stems && stems_source_meta_.duration_sec > 0.0)
          ? stems_source_meta_.duration_sec
          : ((svc_.player && svc_.player->metadata().duration_sec > 0.0)
                 ? svc_.player->metadata().duration_sec
                 : selected_sample_duration_sec());
  float live_seek = seek_ratio_;
  if (!pending_seek_apply_ && ui_clock_ms_ >= last_seek_settle_until_ms_ &&
      svc_.player && svc_.player->is_playing() && dur_sec > 0.0 &&
      (!on_stems || (stems_source_solo_ && svc_.player->loaded_node_id() == "__stems_src__"))) {
    live_seek = static_cast<float>(std::clamp(svc_.player->position_ratio(), 0.0, 1.0));
  }
  const double live_sec = std::clamp(static_cast<double>(live_seek) * dur_sec, 0.0, dur_sec);
  const int seek_pct = static_cast<int>(live_seek * 100.0f + 0.5f);
  const int seek_ds = static_cast<int>(std::llround(live_sec * 10.0));
  if (seek_ds != last_ql_seek_ds_) {
    last_ql_seek_ds_ = seek_ds;
    if (qlink_seek_arc_) {
      lv_arc_set_value(static_cast<lv_obj_t*>(qlink_seek_arc_), seek_pct);
    }
    if (qlink_seek_val_) {
      lv_label_set_text(static_cast<lv_obj_t*>(qlink_seek_val_),
                        format_time_msd(live_sec).c_str());
    }
  }

  if (bank2) {
    const float sr_cur = on_stems ? stems_start_ratio_ : browse_start_ratio_;
    const float er_cur = on_stems ? stems_end_ratio_ : browse_end_ratio_;
    const float vs_cur = on_stems ? stems_view_start_ : browse_view_start_;
    const float ve_cur = on_stems ? stems_view_end_ : browse_view_end_;
    const double s_sec = static_cast<double>(sr_cur) * dur_sec;
    const int s_ds = static_cast<int>(std::llround(s_sec * 10.0));
    if (s_ds != last_ql_start_ds_) {
      last_ql_start_ds_ = s_ds;
      if (qlink_bpm_arc_) {
        lv_arc_set_value(static_cast<lv_obj_t*>(qlink_bpm_arc_),
                         static_cast<int>(sr_cur * 100.0f + 0.5f));
      }
      if (qlink_bpm_val_) {
        lv_label_set_text(static_cast<lv_obj_t*>(qlink_bpm_val_), format_time_msd(s_sec).c_str());
      }
    }
    const double e_sec = static_cast<double>(er_cur) * dur_sec;
    const int e_ds = static_cast<int>(std::llround(e_sec * 10.0));
    if (e_ds != last_ql_end_ds_) {
      last_ql_end_ds_ = e_ds;
      if (qlink_pitch_arc_) {
        lv_arc_set_value(static_cast<lv_obj_t*>(qlink_pitch_arc_),
                         static_cast<int>(er_cur * 100.0f + 0.5f));
      }
      if (qlink_pitch_val_) {
        lv_label_set_text(static_cast<lv_obj_t*>(qlink_pitch_val_), format_time_msd(e_sec).c_str());
      }
    }
    float span = std::max(0.03125f, ve_cur - vs_cur);
    int z10 = std::clamp(static_cast<int>(std::llround((1.0f / span) * 10.0f)), 10, 320);
    if (z10 != last_ql_zoom_x10_) {
      last_ql_zoom_x10_ = z10;
      if (qlink_vol_arc_) lv_arc_set_value(static_cast<lv_obj_t*>(qlink_vol_arc_), z10);
      if (qlink_vol_val_) {
        char buf[16];
        std::snprintf(buf, sizeof(buf), "%.1fx", static_cast<double>(z10) * 0.1);
        lv_label_set_text(static_cast<lv_obj_t*>(qlink_vol_val_), buf);
      }
    }
    return;
  }

  const bool warp_on = state_.settings.warp.bpm_warp_enabled;
  const int warp_on_i = warp_on ? 1 : 0;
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

    lv_obj_t* stems_b = make_btn(btn, "Stems", 60, 30, kColBtn, [](lv_event_t* e) {
      auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
      auto* sb = static_cast<lv_obj_t*>(lv_event_get_target(e));
      int si = static_cast<int>(reinterpret_cast<std::uintptr_t>(lv_obj_get_user_data(sb)));
      if (!self || si < 0 || static_cast<std::size_t>(si) >= self->row_pool_.size()) return;
      int idx = self->row_pool_[static_cast<std::size_t>(si)].bound_index;
      if (idx >= 0) self->open_stems_for_entry(idx);
    }, this);
    lv_obj_set_style_pad_hor(stems_b, 4, 0);
    if (lv_obj_t* sl = lv_obj_get_child(stems_b, 0)) {
      lv_obj_set_style_text_font(sl, &lv_font_montserrat_14, 0);
    }
    lv_obj_align(stems_b, LV_ALIGN_TOP_RIGHT, -70, 2);
    lv_obj_set_user_data(stems_b, reinterpret_cast<void*>(static_cast<std::uintptr_t>(slot_i)));
    lv_obj_set_hidden(stems_b, true);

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

      const bool is_sel = (slot.bound_index == self->selected_index_);
      const bool is_loaded = (self->svc_.player && self->svc_.player->loaded_node_id() == n.id);
      std::string ck = AppUi::make_peak_cache_key(self->current_source_cache_key(), n);
      const std::vector<WaveformPeak>* peaks_ptr = nullptr;
      float peaks_prog = 0.0f;
      bool peaks_failed = false;
      float wf_file_peak = 0.0f;
      if (is_sel && self->wf_draw_ck_ == ck && !self->wf_draw_peaks_.empty()) {
        peaks_ptr = &self->wf_draw_peaks_;
        wf_file_peak = self->wf_draw_file_peak_;
      } else {
        std::lock_guard<std::mutex> lock(self->peak_mutex_);
        auto it = self->peak_cache_.find(ck);
        if (it != self->peak_cache_.end()) {
          peaks_prog = it->second.progress;
          peaks_failed = it->second.failed;
          if (it->second.loaded && !it->second.peaks.empty()) {
            self->wf_draw_ck_ = ck;
            self->wf_draw_peaks_ = it->second.peaks;
            float mp = 0.0f;
            for (const auto& pk : self->wf_draw_peaks_) {
              mp = std::max(mp, std::max(std::abs(pk.min_val), std::abs(pk.max_val)));
            }
            self->wf_draw_file_peak_ = mp;
            peaks_ptr = &self->wf_draw_peaks_;
            wf_file_peak = mp;
          }
        }
      }
      if (!peaks_ptr && is_loaded && !self->svc_.player->waveform().empty()) {
        peaks_ptr = &self->svc_.player->waveform();
      }

      const float vs = is_sel ? std::clamp(self->browse_view_start_, 0.0f, 0.99f) : 0.0f;
      const float ve = is_sel ? std::clamp(self->browse_view_end_, vs + 0.005f, 1.0f) : 1.0f;
      const float vspan = ve - vs;
      const int x0 = area.x1 + 2;
      const int x1 = area.x2 - 2;
      auto ratio_to_x = [&](float r) -> int {
        return x0 + static_cast<int>(std::llround(((r - vs) / vspan) * static_cast<float>(w)));
      };

      if (peaks_ptr && !peaks_ptr->empty()) {
        draw_waveform_bars(layer, *peaks_ptr, x0, x1, mid_y, h / 2,
                           vs, ve, (is_sel || is_loaded) ? kColAccent : 0x8A253A,
                           LV_OPA_COVER, 260, false, wf_file_peak);
      } else if (peaks_prog > 0.0f && !peaks_failed) {
        int pw = static_cast<int>(std::clamp(peaks_prog, 0.0f, 1.0f) * static_cast<float>(w));
        fd.color = lv_color_hex(kColAccent);
        fd.opa = LV_OPA_50;
        lv_area_t pa{x0, mid_y - 2, x0 + pw, mid_y + 2};
        lv_draw_fill(layer, &fd, &pa);
        fd.opa = LV_OPA_COVER;
      }

      // Per-sample trim shading & draggable S / E markers on selected/trimmed rows.
      float sr = 0.0f;
      float er = 1.0f;
      if (is_sel) {
        sr = self->browse_start_ratio_;
        er = self->browse_end_ratio_;
      } else {
        std::string tkey = self->sample_trim_key_for_entry(slot.bound_index);
        if (!tkey.empty()) {
          auto tit = self->state_.settings.sample_trims.find(tkey);
          if (tit != self->state_.settings.sample_trims.end()) {
            sr = tit->second.start_ratio;
            er = tit->second.end_ratio;
          }
        }
      }
      if (is_sel || sr > 0.001f || er < 0.999f) {
        const int sx = ratio_to_x(sr);
        const int ex = ratio_to_x(er);
        fd.color = lv_color_hex(0x050507);
        fd.opa = LV_OPA_60;
        if (sx > x0) {
          lv_area_t ls{x0, area.y1 + 1, std::min(x1, sx), area.y2 - 1};
          lv_draw_fill(layer, &fd, &ls);
        }
        if (ex < x1) {
          lv_area_t rs{std::max(x0, ex), area.y1 + 1, x1, area.y2 - 1};
          lv_draw_fill(layer, &fd, &rs);
        }
        if (is_sel) {
          auto draw_row_marker = [&](int mx, std::uint32_t col, const char* letter) {
            if (mx < x0 - 2 || mx > x1 + 2) return;
            int cx = std::clamp(mx, x0, x1);
            fd.color = lv_color_hex(col);
            fd.opa = LV_OPA_COVER;
            lv_area_t lr{std::max(x0, cx - 1), area.y1 + 1, std::min(x1, cx + 2), area.y2 - 1};
            lv_draw_fill(layer, &fd, &lr);
            lv_area_t br{std::clamp(cx - 10, x0, x1 - 20), area.y1 + 1,
                         std::clamp(cx + 10, x0 + 20, x1), area.y1 + 17};
            lv_draw_fill(layer, &fd, &br);
            lv_draw_label_dsc_t ld;
            lv_draw_label_dsc_init(&ld);
            ld.color = lv_color_hex(0x0B0B0C);
            ld.font = &lv_font_montserrat_14;
            ld.align = LV_TEXT_ALIGN_CENTER;
            ld.text = letter;
            lv_draw_label(layer, &ld, &br);
          };
          draw_row_marker(sx, kColPlayBorder, "S");
          draw_row_marker(ex, kColAccentHi, "E");
        }
      }

      // Playhead on loaded/playing row OR stopped selected waveform.
      const bool show_playhead =
          (is_loaded && self->svc_.player && self->svc_.player->metadata().duration_sec > 0.0) ||
          (is_sel && peaks_ptr && !peaks_ptr->empty());
      if (show_playhead) {
        double ratio = (is_loaded && self->svc_.player && self->svc_.player->is_playing())
                           ? self->svc_.player->position_ratio()
                           : static_cast<double>(self->seek_ratio_);
        int px = ratio_to_x(static_cast<float>(ratio));
        if (px >= x0 && px <= x1) {
          fd.color = lv_color_hex(kColText);
          fd.opa = LV_OPA_COVER;
          lv_area_t ph{px, area.y1 + 1, std::min(x1, px + 2), area.y2 - 1};
          lv_draw_fill(layer, &fd, &ph);
        }
      }
    }, LV_EVENT_DRAW_MAIN, this);

    // Waveform gesture discrimination:
    //  - Drag near S / E marker on selected row -> move Start / End trim marker.
    //  - Vertical drag -> let parent file_list_ scroll naturally.
    //  - Horizontal drag on selected row's waveform -> scrub playhead (clamped to [S, E]).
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

      lv_area_t area;
      lv_obj_get_coords(strip, &area);
      const int x0 = area.x1 + 2;
      const int w = std::max(1, (area.x2 - area.x1) - 4);
      const float vs = (slot.bound_index == self->selected_index_)
                           ? std::clamp(self->browse_view_start_, 0.0f, 0.99f)
                           : 0.0f;
      const float ve = (slot.bound_index == self->selected_index_)
                           ? std::clamp(self->browse_view_end_, vs + 0.005f, 1.0f)
                           : 1.0f;
      const float vspan = ve - vs;
      auto x_to_ratio = [&](int x) -> float {
        float t = std::clamp(static_cast<float>(x - x0) / static_cast<float>(w), 0.0f, 1.0f);
        return std::clamp(vs + t * vspan, 0.0f, 1.0f);
      };
      auto ratio_to_x = [&](float r) -> int {
        return x0 + static_cast<int>(std::llround(((r - vs) / vspan) * static_cast<float>(w)));
      };

      if (code == LV_EVENT_PRESSED) {
        self->wf_press_slot_ = si;
        self->wf_press_x_ = pt.x;
        self->wf_press_y_ = pt.y;
        self->wf_drag_decided_ = false;
        self->wf_is_horiz_seek_ = false;
        self->browse_wave_drag_mode_ = 0;
        self->browse_pan_start_vs_ = vs;
        if (slot.bound_index == self->selected_index_) {
          const int sx = ratio_to_x(self->browse_start_ratio_);
          const int ex = ratio_to_x(self->browse_end_ratio_);
          const int hit = AppUi::hit_test_trim_marker(pt.x, sx, ex, 22);
          if (hit != 0) {
            self->browse_wave_drag_mode_ = hit;
            self->wf_drag_decided_ = true;
            lv_obj_set_scroll_chain_ver(strip, false);
            return;
          }
        }
        lv_obj_set_scroll_chain_ver(strip, true);
        return;
      }
      if (self->wf_press_slot_ != si) return;

      if (self->browse_wave_drag_mode_ == 1 || self->browse_wave_drag_mode_ == 2) {
        if (code == LV_EVENT_PRESSING) {
          float r = x_to_ratio(pt.x);
          if (self->browse_wave_drag_mode_ == 1) {
            self->set_browse_trim_markers(r, self->browse_end_ratio_);
            self->browse_zoom_anchor_ = StemsZoomAnchor::StartMarker;
          } else {
            self->set_browse_trim_markers(self->browse_start_ratio_, r);
            self->browse_zoom_anchor_ = StemsZoomAnchor::EndMarker;
          }
        } else if (code == LV_EVENT_RELEASED) {
          lv_obj_set_scroll_chain_ver(strip, true);
          self->save_trim_for_selected_entry(true);
          self->browse_wave_drag_mode_ = 0;
          self->wf_press_slot_ = -1;
          self->wf_drag_decided_ = false;
        }
        return;
      }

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
          if (vspan < 0.999f) {
            const float delta_r = -static_cast<float>(dx) / static_cast<float>(w) * vspan;
            const float ns = std::clamp(self->browse_pan_start_vs_ + delta_r,
                                        0.0f, std::max(0.0f, 1.0f - vspan));
            self->browse_view_start_ = ns;
            self->browse_view_end_ = std::min(1.0f, ns + vspan);
            lv_obj_invalidate(strip);
          } else {
            self->handle_waveform_seek_ratio(slot.bound_index, x_to_ratio(pt.x));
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
            self->handle_waveform_seek_ratio(slot.bound_index, x_to_ratio(pt.x));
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
    s.stems_btn = stems_b;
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
      double cached_dur_sec = 0.0;
      if (is_aud && !row_skey.empty()) {
        std::string ck = make_peak_cache_key(row_skey, n);
        std::lock_guard<std::mutex> lock(peak_mutex_);
        auto it = peak_cache_.find(ck);
        if (it != peak_cache_.end() && it->second.loaded) {
          cached_dur_sec = it->second.meta.duration_sec;
          std::string am = format_audio_meta_short(it->second.meta);
          if (!am.empty()) meta = am + " | " + meta;
        }
      }
      if (is_aud && svc_.player && svc_.player->loaded_node_id() == n.id &&
          svc_.player->metadata().duration_sec > 0.0) {
        const double dur_sec = svc_.player->metadata().duration_sec;
        double pos_sec = (!pending_seek_apply_ && ui_clock_ms_ >= last_seek_settle_until_ms_ &&
                          svc_.player->is_playing())
                             ? svc_.player->position_sec()
                             : (static_cast<double>(seek_ratio_) * dur_sec);
        pos_sec = std::clamp(pos_sec, 0.0, dur_sec);
        meta = format_time_ms(pos_sec) + " / " + format_time_ms(dur_sec) + " | " + meta;
      } else if (is_aud && is_sel && cached_dur_sec > 0.0) {
        meta = "0:00 / " + format_time_ms(cached_dur_sec) + " | " + meta;
      }
    }
    if (slot.tags_lbl) {
      lv_label_set_text(static_cast<lv_obj_t*>(slot.tags_lbl), inline_tags.c_str());
    }
    if (slot.meta) {
      lv_obj_t* ml = static_cast<lv_obj_t*>(slot.meta);
      const int meta_x = (is_tag_root && is_sel) ? -116 : ((is_aud && is_sel && !is_tag_root) ? -138 : -70);
      lv_obj_align(ml, LV_ALIGN_TOP_RIGHT, meta_x, 6);
      lv_label_set_text(ml, meta.c_str());
    }

    if (slot.star_btn) {
      lv_obj_set_hidden(static_cast<lv_obj_t*>(slot.star_btn), is_tag_root);
      if (!is_tag_root) lv_obj_invalidate(static_cast<lv_obj_t*>(slot.star_btn));
    }
    if (slot.tag_btn) {
      lv_obj_set_hidden(static_cast<lv_obj_t*>(slot.tag_btn), is_tag_root || !is_sel);
    }
    if (slot.stems_btn) {
      lv_obj_set_hidden(static_cast<lv_obj_t*>(slot.stems_btn), is_tag_root || !is_aud || !is_sel);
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
        double cached_dur_sec = 0.0;
        std::string ck = make_peak_cache_key(skey, n);
        std::lock_guard<std::mutex> lock(peak_mutex_);
        auto it = peak_cache_.find(ck);
        if (it != peak_cache_.end() && it->second.loaded) {
          cached_dur_sec = it->second.meta.duration_sec;
          std::string am = format_audio_meta_short(it->second.meta);
          if (!am.empty()) meta = am + " | " + meta;
        }
        if (svc_.player && svc_.player->loaded_node_id() == n.id &&
            svc_.player->metadata().duration_sec > 0.0) {
          const double dur_sec = svc_.player->metadata().duration_sec;
          double pos_sec = (!pending_seek_apply_ && ui_clock_ms_ >= last_seek_settle_until_ms_ &&
                            svc_.player->is_playing())
                               ? svc_.player->position_sec()
                               : (static_cast<double>(seek_ratio_) * dur_sec);
          pos_sec = std::clamp(pos_sec, 0.0, dur_sec);
          meta = format_time_ms(pos_sec) + " / " + format_time_ms(dur_sec) + " | " + meta;
        } else if (slot.bound_index == selected_index_ && cached_dur_sec > 0.0) {
          double pos_sec = std::clamp(static_cast<double>(seek_ratio_) * cached_dur_sec,
                                      0.0, cached_dur_sec);
          meta = format_time_ms(pos_sec) + " / " + format_time_ms(cached_dur_sec) + " | " + meta;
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
    last_playhead_sec_ = -1;
    seek_ratio_ = 0.0f;
    last_stopped_ratio_ = 0.0;
    pending_seek_apply_ = false;
    last_seek_settle_until_ms_ = 0;
    if (svc_.player) svc_.player->clear_loaded_node();
    if (!prev_loaded.empty()) invalidate_waveform_for_node(prev_loaded);
  }

  selected_index_ = idx;
  load_trim_for_selected_entry();
  if (changed_row || from_zero) {
    seek_ratio_ = browse_start_ratio_;
    last_stopped_ratio_ = static_cast<double>(browse_start_ratio_);
  }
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
  if (active_screen_ == UiScreen::Stems) {
    trigger_preview_play_stop();
    return;
  }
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
    svc_.player->set_playback_region_ratios(browse_start_ratio_, browse_end_ratio_);
    double start_r = std::clamp(last_stopped_ratio_,
                                static_cast<double>(browse_start_ratio_),
                                static_cast<double>(browse_end_ratio_));
    if (start_r >= browse_end_ratio_ - 1e-4f) start_r = browse_start_ratio_;
    start_audio_playback(start_r);
    update_transport_labels();
    invalidate_waveform_for_node(n.id);
  } else {
    last_stopped_ratio_ = static_cast<double>(browse_start_ratio_);
    seek_ratio_ = browse_start_ratio_;
    trigger_preview_play_stop();
  }
}

void AppUi::handle_waveform_seek_ratio(int entry_index, float ratio) {
  if (entry_index < 0 || static_cast<std::size_t>(entry_index) >= entries_.size()) return;
  const Node& n = entries_[static_cast<std::size_t>(entry_index)];
  if (!is_audio_node(n)) return;
  // Never steal encoder focus when scrubbing a waveform!
  if (entry_index == selected_index_) {
    seek_ratio_ = std::clamp(ratio, browse_start_ratio_, browse_end_ratio_);
    browse_zoom_anchor_ = StemsZoomAnchor::Playhead;
    ensure_ratio_visible_in_view(browse_view_start_, browse_view_end_, seek_ratio_);
  } else {
    seek_ratio_ = std::clamp(ratio, 0.0f, 1.0f);
  }
  last_stopped_ratio_ = static_cast<double>(seek_ratio_);
  if (svc_.player && svc_.player->loaded_node_id() == n.id &&
      svc_.player->metadata().duration_sec > 0.0) {
    svc_.player->seek(static_cast<double>(seek_ratio_) * svc_.player->metadata().duration_sec);
  }
  invalidate_waveform_for_node(n.id);
}

void AppUi::invalidate_stem_row_waveform(std::size_t idx) {
#if CRATEBRIDGE_HAVE_LVGL
  if (idx < stems_wf_widgets_.size() && stems_wf_widgets_[idx]) {
    lv_obj_invalidate(static_cast<lv_obj_t*>(stems_wf_widgets_[idx]));
  }
#else
  (void)idx;
#endif
}

double AppUi::selected_sample_duration_sec() const {
  if (active_screen_ != UiScreen::Browse ||
      selected_index_ < 0 || static_cast<std::size_t>(selected_index_) >= entries_.size()) {
    return 0.0;
  }
  const Node& n = entries_[static_cast<std::size_t>(selected_index_)];
  if (svc_.player && svc_.player->loaded_node_id() == n.id &&
      svc_.player->metadata().duration_sec > 0.0) {
    return svc_.player->metadata().duration_sec;
  }
  const std::string ck = make_peak_cache_key(current_source_cache_key(), n);
  std::lock_guard<std::mutex> lock(peak_mutex_);
  auto it = peak_cache_.find(ck);
  if (it != peak_cache_.end() && it->second.loaded && it->second.meta.duration_sec > 0.0) {
    return it->second.meta.duration_sec;
  }
  return 0.0;
}

void AppUi::apply_stem_waveform_seek(std::size_t idx, float stem_ratio) {
  if (idx >= stems_outputs_.size()) return;
  auto& st = stems_outputs_[idx];
  const float sr = std::clamp(stem_ratio, st.start_ratio, st.end_ratio);
  st.playhead_ratio = sr;
  st.zoom_anchor = StemsZoomAnchor::Playhead;
  if (!stems_source_solo_ && stems_playing_stem_id_ == st.id &&
      svc_.player && svc_.player->metadata().duration_sec > 0.0) {
    svc_.player->seek(static_cast<double>(sr) * svc_.player->metadata().duration_sec);
  }
  invalidate_stem_row_waveform(idx);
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
    if (self->viewing_tags_) self->select_tags_view(false);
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

void AppUi::connect_profile_by_id(const std::string& profile_id, bool fallback_on_fail) {
  auto it = std::find_if(state_.settings.profiles.begin(), state_.settings.profiles.end(),
                         [&](const SourceProfile& sp) { return sp.id == profile_id; });
  if (it == state_.settings.profiles.end()) {
    if (fallback_on_fail) {
      fallback_to_user_drive_or_favorites("Drive unavailable, switched to User");
    } else {
      set_mount_inline_msg("Saved profile not found.", true);
    }
    return;
  }
  // If already connected, simply switch to browsing it without reconnecting.
  auto existing = mounted_sources_.find(profile_id);
  if (existing != mounted_sources_.end() && existing->second) {
    save_current_browse_spot();
    persist_settings_async();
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
    if (fallback_on_fail) {
      fallback_to_user_drive_or_favorites("Drive unavailable, switched to User");
      return;
    }
    set_mount_inline_msg(msg, true);
    record_conn_history(to_string(p.kind) + " " + disp_label + " -> FAILED: " + msg);
    return;
  }
  clear_mount_inline_msg();
  auto* raw_src = src.release();
  std::string start_subpath = clean_subpath(p.subpath);
  enqueue_worker_task([this, raw_src, p, disp_label, creds, start_subpath, fallback_on_fail]() {
    Error err = raw_src->connect(p, creds);
    post_ui_update([this, raw_src, p, disp_label, err, start_subpath, fallback_on_fail]() {
      if (!err.ok()) {
        delete raw_src;
        if (fallback_on_fail) {
          record_conn_history(to_string(p.kind) + " " + disp_label + " -> FAILED: " + err.message);
          fallback_to_user_drive_or_favorites("Drive unavailable, switched to User");
          return;
        }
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
      persist_settings_async();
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
  persist_settings_async();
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
  persist_settings_async();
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
  connect_profile_by_id(profile_id, true);
}

void AppUi::select_source(SourceKind kind) {
  save_current_browse_spot();
  persist_settings_async();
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
    auto drives = discover_ui_drives();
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
    persist_settings_async();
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
    fallback_to_user_drive_or_favorites("Drive unavailable, switched to User");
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

void AppUi::fallback_to_user_drive_or_favorites(const std::string& reason) {
  viewing_favorites_ = false;
  viewing_tags_ = false;
  tags_active_tag_key_.clear();
  tags_active_tag_name_.clear();
  active_profile_id_.clear();
  current_dir_id_.clear();
  pending_restore_spot_ = false;
  clear_stale_error_status();

  if (in_drive_fallback_) {
    in_drive_fallback_ = false;
    select_favorites_view();
    if (!reason.empty()) show_transient_status(reason);
    return;
  }
  in_drive_fallback_ = true;

  auto drives = LocalSource::discover_drives();
  const LocalDriveInfo* picked = nullptr;
  for (const auto& d : drives) {
    if (d.present && !d.read_only &&
        (d.mount_path == "/nvme" || d.mount_path == "/storage" || d.volume_id == "user")) {
      picked = &d;
      break;
    }
  }
  if (!picked) {
    for (const auto& d : drives) {
      if (d.present &&
          (d.mount_path == "/nvme" || d.mount_path == "/storage" || d.volume_id == "user")) {
        picked = &d;
        break;
      }
    }
  }
  if (!picked) {
    for (const auto& d : drives) {
      if (d.present && !d.mount_path.empty()) {
        picked = &d;
        break;
      }
    }
  }
  if (picked) {
    auto local = std::make_shared<LocalSource>(picked->mount_path, picked->label);
    SourceProfile prof;
    prof.kind = SourceKind::Local;
    prof.share = picked->mount_path;
    prof.label = picked->label;
    if (local->connect(prof, {}).ok()) {
      local_source_ = std::move(local);
      active_kind_ = SourceKind::Local;
      local_root_path_ = picked->mount_path;
      current_source_label_ = "Local: " + picked->label;
      set_screen(UiScreen::Browse);
      update_sidebar_highlight();
      update_top_bar();
      rebuild_breadcrumb_bar();
      refresh_listing();
      if (!reason.empty()) show_transient_status(reason);
      return;
    }
  }
  in_drive_fallback_ = false;
  select_favorites_view();
  if (!reason.empty()) show_transient_status(reason);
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
  std::shared_ptr<RemoteSource> src_hold = current_browse_source_shared();
  RemoteSource* src = src_hold.get();
  if (!src) return;
  nav_generation_.fetch_add(1);
  {
    std::lock_guard<std::mutex> lock(worker_mutex_);
    peak_jobs_.clear();
  }
  const std::string req_dir = clean_subpath(current_dir_id_);
  const bool was_restoring = pending_restore_spot_;
  const bool show_hidden = state_.settings.show_hidden;
  enqueue_worker_task([this, src, src_hold = std::move(src_hold), req_dir,
                       was_restoring, show_hidden]() {
    std::string cur = req_dir;
    auto lr = src->list(Node{cur, cur, "", NodeKind::Directory},
                        ListOptions{show_hidden, 0, 500});
    bool walked_up = false;
    while (!lr.ok() && !cur.empty()) {
      auto slash = cur.find_last_of('/');
      cur = (slash == std::string::npos) ? std::string{} : cur.substr(0, slash);
      lr = src->list(Node{cur, cur, "", NodeKind::Directory},
                     ListOptions{show_hidden, 0, 500});
      walked_up = true;
    }
    post_ui_update([this, lr, cur, walked_up, was_restoring]() {
      if (!lr.ok()) {
        pending_select_name_.clear();
        fallback_to_user_drive_or_favorites("Drive unavailable, switched to User");
        return;
      }
      in_drive_fallback_ = false;
      (void)was_restoring;
      if (walked_up) {
        current_dir_id_ = cur;
        pending_restore_spot_ = false;
        save_current_browse_spot();
        persist_settings_async();
        rebuild_breadcrumb_bar();
        clear_stale_error_status();
        show_transient_status("Folder missing, opened nearest folder");
      }
      unfiltered_entries_ = std::move(lr.value.entries);
      sort_browser_entries(unfiltered_entries_);
      apply_browse_search_filter();

      int target_sel = -1;
      bool scroll_to_saved = false;
      int saved_scroll_y = 0;
      std::string fav_node = pending_fav_jump_node_id_;
      bool fav_play = pending_fav_autoplay_;
      std::string sel_name = pending_select_name_;
      pending_fav_jump_node_id_.clear();
      pending_fav_autoplay_ = false;
      pending_select_name_.clear();

      if (!sel_name.empty()) {
        for (std::size_t i = 0; i < entries_.size(); ++i) {
          if (entries_[i].name == sel_name) {
            target_sel = static_cast<int>(i);
            break;
          }
        }
        pending_restore_spot_ = false;
      } else if (!fav_node.empty()) {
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
        if (!sel_name.empty() && target_sel >= 0) {
          update_file_selection_visuals();
        } else if (!fav_node.empty() && target_sel >= 0) {
          update_file_selection_visuals();
        } else if (scroll_to_saved) {
          lv_obj_scroll_to_y(list, saved_scroll_y, LV_ANIM_OFF);
          update_virtual_rows();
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
  last_playhead_sec_ = -1;
  seek_ratio_ = 0.0f;
  last_stopped_ratio_ = 0.0;
  if (svc_.player) svc_.player->clear_loaded_node();
  update_transport_labels();
}

bool AppUi::is_playback_or_loading() const {
  return preview_loading_ || playback_starting_ ||
         (svc_.player && svc_.player->is_playing());
}

std::string AppUi::format_time_ms(double sec) {
  int total = static_cast<int>(std::max(0.0, sec) + 1e-6);
  int m = total / 60;
  int s = total % 60;
  char buf[24];
  std::snprintf(buf, sizeof(buf), "%d:%02d", m, s);
  return std::string(buf);
}

std::string AppUi::format_time_msd(double sec) {
  int tenths = static_cast<int>(std::llround(std::max(0.0, sec) * 10.0));
  int m = tenths / 600;
  int s = (tenths / 10) % 60;
  int d = tenths % 10;
  char buf[24];
  std::snprintf(buf, sizeof(buf), "%d:%02d.%d", m, s, d);
  return std::string(buf);
}

int AppUi::hit_test_trim_marker(int tap_x, int sx, int ex, int radius) {
  const int ds = std::abs(tap_x - sx);
  const int de = std::abs(tap_x - ex);
  if (ds <= radius && ds <= de) return 1;
  if (de <= radius) return 2;
  return 0;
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
  const bool on_stems = (active_screen_ == UiScreen::Stems && stems_has_sample_);
  const bool sample_active = on_stems ||
                             (!loaded_waveform_node_id_.empty() &&
                              svc_.player && svc_.player->has_loaded_audio());
  const SampleMusicalInfo info =
      on_stems ? stems_source_info_
               : (sample_active ? svc_.player->sample_info() : SampleMusicalInfo{});
  const std::string base = format_detected_key_readout(info, sample_active);
  if (base == "--") return "--";
  const std::string tk = state_.settings.warp.target_key.empty()
                             ? std::string("C")
                             : state_.settings.warp.target_key;
  const LiveWarpParams lp = compute_live_warp_params(
      info, state_.settings.warp.bpm_warp_enabled, state_.settings.warp.pitch_warp_enabled,
      state_.settings.warp.target_bpm, tk, static_cast<double>(pitch_override_semitones_));
  const std::string eff = BpmKeyAnalyzer::transpose_key_name(base, lp.semitone_shift);
  return eff.empty() ? base : eff;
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
      select_tags_view(false);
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

void AppUi::trigger_stop_action() {
  autoplay_pending_ = false;
  stop_audio_playback();
  preview_loading_ = false;
  stems_playing_stem_id_.clear();
  update_transport_labels();
  if (active_screen_ == UiScreen::Stems) {
    rebuild_stems_output_list();
    if (stems_wave_panel_) lv_obj_invalidate(static_cast<lv_obj_t*>(stems_wave_panel_));
  } else {
    invalidate_waveform_for_node(loaded_waveform_node_id_);
  }
}

void AppUi::trigger_play_action() {
  if (!svc_.player) return;
  if (active_screen_ == UiScreen::Stems) {
    if (!stems_has_sample_ || stems_source_decoded_.empty()) return;
    if (stems_source_solo_ && (playback_starting_ || preview_loading_ || svc_.player->is_playing())) {
      return;
    }
    stop_audio_playback();
    stems_playing_stem_id_.clear();
    stems_source_solo_ = true;
    loaded_waveform_node_id_ = "__stems_src__";
    (void)svc_.player->load_memory_buffer("__stems_src__", stems_source_decoded_,
                                          stems_source_info_, state_.settings.warp,
                                          static_cast<double>(pitch_override_semitones_));
    svc_.player->set_playback_region_ratios(stems_start_ratio_, stems_end_ratio_);
    svc_.player->set_loop(state_.settings.preview_loop);
    svc_.player->set_volume(preview_volume_);
    double start_r = std::clamp(seek_ratio_, stems_start_ratio_, stems_end_ratio_);
    if (start_r >= stems_end_ratio_ - 1e-4f) start_r = stems_start_ratio_;
    start_audio_playback(start_r);
    update_transport_labels();
    rebuild_stems_output_list();
#if CRATEBRIDGE_HAVE_LVGL
    if (stems_wave_panel_) lv_obj_invalidate(static_cast<lv_obj_t*>(stems_wave_panel_));
#endif
    return;
  }
  if (preview_loading_ || playback_starting_ || svc_.player->is_playing()) return;
  trigger_preview_play_stop();
}

void AppUi::trigger_preview_play_stop() {
  if (!svc_.player) return;
  if (preview_loading_ || playback_starting_ || svc_.player->is_playing()) {
    trigger_stop_action();
    return;
  }
  if (active_screen_ == UiScreen::Stems) {
    trigger_play_action();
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
        svc_.player->set_playback_region_ratios(browse_start_ratio_, browse_end_ratio_);
        double start_r = std::clamp(last_stopped_ratio_,
                                    static_cast<double>(browse_start_ratio_),
                                    static_cast<double>(browse_end_ratio_));
        if (start_r >= browse_end_ratio_ - 1e-4f) start_r = browse_start_ratio_;
        seek_ratio_ = static_cast<float>(start_r);
        show_warp_indicator("", false);
        clear_stale_error_status();
        start_audio_playback(start_r);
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
  copy_dest_purpose_ = CopyDestPurpose::CopyFile;
  show_copy_dest_modal();
}

std::string AppUi::make_sample_trim_key(const std::string& source_key,
                                        const std::string& node_id) const {
  if (source_key.empty() || node_id.empty()) return {};
  return source_key + "|" + clean_subpath(node_id);
}

std::string AppUi::sample_trim_key_for_entry(int entry_index) const {
  if (entry_index < 0 || static_cast<std::size_t>(entry_index) >= entries_.size()) return {};
  const Node& n = entries_[static_cast<std::size_t>(entry_index)];
  if (!is_audio_node(n)) return {};
  if (viewing_tags_ && !tags_active_tag_key_.empty()) {
    std::string tskey, trel, prof_id, lroot;
    bool is_loc = false;
    sample_source_and_rel_for_entry(entry_index, tskey, trel, &is_loc, &prof_id, &lroot);
    std::string row_skey = is_loc ? ("local:" + lroot) : ("smb:" + prof_id);
    return make_sample_trim_key(row_skey, n.id);
  }
  return make_sample_trim_key(current_source_cache_key(), n.id);
}

void AppUi::load_trim_for_selected_entry() {
  browse_start_ratio_ = 0.0f;
  browse_end_ratio_ = 1.0f;
  browse_view_start_ = 0.0f;
  browse_view_end_ = 1.0f;
  browse_zoom_anchor_ = StemsZoomAnchor::Playhead;
  std::string tkey = sample_trim_key_for_entry(selected_index_);
  if (tkey.empty()) return;
  auto it = state_.settings.sample_trims.find(tkey);
  if (it != state_.settings.sample_trims.end()) {
    float s = std::clamp(it->second.start_ratio, 0.0f, 0.995f);
    float e = std::clamp(it->second.end_ratio, s + 0.005f, 1.0f);
    browse_start_ratio_ = s;
    browse_end_ratio_ = e;
  }
}

void AppUi::save_trim_for_selected_entry(bool immediate_persist) {
  std::string tkey = sample_trim_key_for_entry(selected_index_);
  if (tkey.empty()) return;
  if (browse_start_ratio_ <= 0.0005f && browse_end_ratio_ >= 0.9995f) {
    state_.settings.sample_trims.erase(tkey);
  } else {
    if (state_.settings.sample_trims.size() >= 512 &&
        state_.settings.sample_trims.find(tkey) == state_.settings.sample_trims.end()) {
      state_.settings.sample_trims.erase(state_.settings.sample_trims.begin());
    }
    state_.settings.sample_trims[tkey] = SampleTrimSpot{browse_start_ratio_, browse_end_ratio_};
  }
  if (immediate_persist) {
    trim_save_pending_ = false;
    persist_settings_async();
  } else {
    trim_save_pending_ = true;
    trim_save_due_ms_ = ui_clock_ms_ + 500u;
  }
}

void AppUi::set_browse_trim_markers(float s, float e) {
  float min_span = 0.005f;
  if (svc_.player && svc_.player->metadata().duration_sec > 0.05) {
    min_span = std::max(0.005f, static_cast<float>(0.05 / svc_.player->metadata().duration_sec));
  }
  float cs = std::clamp(s, 0.0f, std::max(0.0f, e - min_span));
  float ce = std::clamp(e, std::min(1.0f, cs + min_span), 1.0f);
  browse_start_ratio_ = cs;
  browse_end_ratio_ = ce;
  seek_ratio_ = std::clamp(seek_ratio_, browse_start_ratio_, browse_end_ratio_);
  last_stopped_ratio_ = static_cast<double>(seek_ratio_);
  if (svc_.player && selected_index_ >= 0 &&
      static_cast<std::size_t>(selected_index_) < entries_.size() &&
      svc_.player->loaded_node_id() == entries_[static_cast<std::size_t>(selected_index_)].id) {
    svc_.player->set_playback_region_ratios(browse_start_ratio_, browse_end_ratio_);
  }
  save_trim_for_selected_entry(false);
  update_transport_labels();
  if (selected_index_ >= 0 && static_cast<std::size_t>(selected_index_) < entries_.size()) {
    invalidate_waveform_for_node(entries_[static_cast<std::size_t>(selected_index_)].id);
  }
}

bool AppUi::compute_browser_sample_save_dirty() const {
  if (active_screen_ != UiScreen::Browse || viewing_favorites_) return false;
  if (selected_index_ < 0 || static_cast<std::size_t>(selected_index_) >= entries_.size()) {
    return false;
  }
  const Node& n = entries_[static_cast<std::size_t>(selected_index_)];
  if (!is_audio_node(n)) return false;

  if (browse_start_ratio_ > 0.001f || browse_end_ratio_ < 0.999f) return true;
  if (!state_.settings.warp.bpm_warp_enabled) return false;
  if (pitch_override_semitones_ != 0) return true;

  if (svc_.player && svc_.player->loaded_node_id() == n.id && svc_.player->has_loaded_audio()) {
    const SampleMusicalInfo& info = svc_.player->sample_info();
    if (info.bpm > 0.0) {
      double def_bpm = std::clamp(info.bpm, 40.0, 220.0);
      if (std::abs(state_.settings.warp.target_bpm - def_bpm) > 0.05) return true;
    }
    if (state_.settings.warp.pitch_warp_enabled &&
        !info.key.empty() && info.key_confidence >= kLowConfidenceThreshold) {
      const std::string tgt = state_.settings.warp.target_key.empty()
                                  ? std::string("C")
                                  : state_.settings.warp.target_key;
      if (std::abs(BpmKeyAnalyzer::semitone_shift_between(info.key, tgt)) > 0.05) {
        return true;
      }
    }
  } else {
    std::string ck = make_peak_cache_key(current_source_cache_key(), n);
    std::lock_guard<std::mutex> lock(peak_mutex_);
    auto it = peak_cache_.find(ck);
    if (it != peak_cache_.end() && it->second.loaded &&
        it->second.meta.has_bpm_tag && it->second.meta.bpm_tag > 0.0) {
      double def_bpm = std::clamp(it->second.meta.bpm_tag, 40.0, 220.0);
      if (std::abs(state_.settings.warp.target_bpm - def_bpm) > 0.05) return true;
    }
    if (state_.settings.warp.pitch_warp_enabled) {
      const std::string tgt = state_.settings.warp.target_key.empty()
                                  ? std::string("C")
                                  : state_.settings.warp.target_key;
      std::string orig_key;
      if (it != peak_cache_.end() && it->second.loaded &&
          it->second.meta.has_key_tag && !it->second.meta.key_tag.empty()) {
        orig_key = it->second.meta.key_tag;
      } else {
        BpmKeyAnalyzer::parse_key_from_filename(n.name, orig_key);
      }
      if (!orig_key.empty() &&
          std::abs(BpmKeyAnalyzer::semitone_shift_between(orig_key, tgt)) > 0.05) {
        return true;
      }
    }
  }
  return false;
}

bool AppUi::is_browser_save_enabled() const {
  return compute_browser_sample_save_dirty();
}

void AppUi::open_save_baked_destination_picker() {
  if (!is_browser_save_enabled()) return;
  if (selected_index_ < 0 || static_cast<std::size_t>(selected_index_) >= entries_.size()) {
    return;
  }
  const Node& n = entries_[static_cast<std::size_t>(selected_index_)];
  if (!is_audio_node(n)) return;
  pending_copy_node_ = n;
  copy_dest_purpose_ = CopyDestPurpose::BrowseSaveBaked;
  show_copy_dest_modal();
}

void AppUi::save_baked_sample_to_dest(bool is_local, const std::string& dest_id,
                                      const std::string& dest_label,
                                      const std::string& dest_subpath,
                                      const std::string& dest_root_id,
                                      const std::string& dest_root_label,
                                      const std::string& custom_filename) {
  if (selected_index_ < 0 || static_cast<std::size_t>(selected_index_) >= entries_.size()) {
    return;
  }
  const Node n = pending_copy_node_.name.empty()
                     ? entries_[static_cast<std::size_t>(selected_index_)]
                     : pending_copy_node_;
  if (!is_audio_node(n)) return;

  std::shared_ptr<RemoteSource> src_hold;
  RemoteSource* raw_src = nullptr;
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
        raw_src = src_hold.get();
      }
    } else if (!is_loc && !prof_id.empty()) {
      auto mit = mounted_sources_.find(prof_id);
      if (mit != mounted_sources_.end() && mit->second) {
        src_hold = mit->second;
        raw_src = src_hold.get();
      }
    }
  } else {
    raw_src = current_browse_source();
    if (active_kind_ == SourceKind::Smb) {
      auto mit = mounted_sources_.find(active_profile_id_);
      if (mit != mounted_sources_.end()) src_hold = mit->second;
    } else if (active_kind_ == SourceKind::Local) {
      src_hold = local_source_;
    }
  }

  std::shared_ptr<RemoteSource> dst_src;
  if (!is_local) {
    auto mit = mounted_sources_.find(dest_id);
    if (mit == mounted_sources_.end() || !mit->second) {
      show_error_status("Save destination is disconnected.");
      return;
    }
    dst_src = mit->second;
  }

  bool have_ram = false;
  StereoFloatBuffer ram_buf;
  SampleMusicalInfo ram_info{};
  std::uint16_t out_ch = 2u;
  if (svc_.player && svc_.player->loaded_node_id() == n.id &&
      !svc_.player->raw_decoded().empty()) {
    have_ram = true;
    ram_buf = svc_.player->raw_decoded();
    ram_info = svc_.player->sample_info();
    out_ch = (svc_.player->metadata().channels == 1) ? 1u : 2u;
  } else if (!raw_src) {
    show_error_status("Source unavailable for baking.");
    return;
  }

  const float sr = browse_start_ratio_;
  const float er = browse_end_ratio_;
  const WarpSettings warp = state_.settings.warp;
  const int pitch_semi = pitch_override_semitones_;
  set_status_text("Saving baked " + n.name + "...");

  enqueue_worker_task([this, is_local, dest_id, dest_label, dest_subpath,
                       dest_root_id, dest_root_label, custom_filename, dst_src,
                       n, raw_src, src_hold, have_ram,
                       ram_buf = std::move(ram_buf), ram_info, out_ch,
                       sr, er, warp, pitch_semi]() mutable {
    if (!have_ram) {
      std::error_code ec;
      auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
      fs::path tmp_in = fs::temp_directory_path(ec) /
                        ("cb_bake_src_" + std::to_string(stamp) + ".tmp");
      Error rf_err = raw_src->read_to_file(n, tmp_in.string(), n.size);
      if (!rf_err.ok()) {
        fs::remove(tmp_in, ec);
        post_ui_update([this, msg = rf_err.message]() {
          show_error_status("Save failed: " + msg);
        });
        return;
      }
      std::ifstream ifs(tmp_in, std::ios::binary);
      std::vector<std::uint8_t> raw_bytes((std::istreambuf_iterator<char>(ifs)),
                                          std::istreambuf_iterator<char>());
      ifs.close();
      fs::remove(tmp_in, ec);

      AudioMetadata meta{};
      auto dec = AudioDecoder::decode(raw_bytes, &meta);
      if (!dec.ok()) {
        post_ui_update([this, msg = dec.error.message]() {
          show_error_status("Save decode failed: " + msg);
        });
        return;
      }
      ram_buf = std::move(dec.value);
      ram_info = BpmKeyAnalyzer::analyze(n.name, meta, ram_buf);
      out_ch = (meta.channels == 1) ? 1u : 2u;
    }

    auto trimmed = StemPipeline::trim_stereo_range(ram_buf, sr, er, 0.003);
    if (!trimmed.ok()) {
      post_ui_update([this, msg = trimmed.error.message]() {
        show_error_status("Save trim failed: " + msg);
      });
      return;
    }
    StemBakeSettings bake_cfg;
    bake_cfg.warp = warp;
    bake_cfg.manual_pitch_semitones = static_cast<double>(pitch_semi);
    bake_cfg.source_info = ram_info;
    auto baked = StemPipeline::bake_stem_audio(trimmed.value, bake_cfg, 0.99f);
    if (!baked.ok()) {
      post_ui_update([this, msg = baked.error.message]() {
        show_error_status("Save bake failed: " + msg);
      });
      return;
    }

    WavExportMetadata export_meta;
    std::string source_name_for_save = n.name;
    if (warp.bpm_warp_enabled && warp.target_bpm > 0.0) {
      export_meta.bpm = warp.target_bpm;
    }
    if (warp.bpm_warp_enabled && warp.pitch_warp_enabled) {
      export_meta.tkey = warp.target_key.empty() ? std::string("C") : warp.target_key;
      source_name_for_save =
          rewrite_filename_stem_for_key(n.name, export_meta.tkey) + ".wav";
    }

    std::string fname;
    Error werr;
    if (!custom_filename.empty()) {
      std::string safe_req = normalize_custom_wav_filename(
          custom_filename, fs::path(source_name_for_save).stem().string() + "_new");
      if (is_local) {
        fname = compute_unique_wav_filename(dest_id, safe_req);
        std::string final_p = (fs::path(dest_id) / fname).string();
        werr = write_wav_24bit_pcm_atomic(final_p, baked.value, out_ch, &export_meta);
      } else {
        std::string sub = clean_subpath(dest_subpath);
        auto lr = dst_src->list(Node{sub, sub, "", NodeKind::Directory},
                                ListOptions{false, 0, 2000});
        std::vector<std::string> existing;
        if (lr.ok()) {
          for (const auto& e : lr.value.entries) existing.push_back(e.name);
        }
        fname = compute_unique_wav_filename_from_set(existing, safe_req);
        std::error_code ec;
        auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        fs::path tmp_out = fs::temp_directory_path(ec) /
                           ("cb_bake_up_" + std::to_string(stamp) + ".wav");
        werr = write_wav_24bit_pcm_atomic(tmp_out.string(), baked.value, out_ch, &export_meta);
        if (werr.ok()) {
          werr = dst_src->upload_from_file(
              Node{sub, sub, "", NodeKind::Directory}, fname, tmp_out.string(), false);
        }
        fs::remove(tmp_out, ec);
      }
    } else if (is_local) {
      fname = compute_unique_baked_filename(dest_id, source_name_for_save);
      std::string final_p = (fs::path(dest_id) / fname).string();
      werr = write_wav_24bit_pcm_atomic(final_p, baked.value, out_ch, &export_meta);
    } else {
      std::string sub = clean_subpath(dest_subpath);
      auto lr = dst_src->list(Node{sub, sub, "", NodeKind::Directory},
                              ListOptions{false, 0, 2000});
      std::vector<std::string> existing;
      if (lr.ok()) {
        for (const auto& e : lr.value.entries) existing.push_back(e.name);
      }
      fname = compute_unique_baked_filename_from_set(existing, source_name_for_save);
      std::error_code ec;
      auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
      fs::path tmp_out = fs::temp_directory_path(ec) /
                         ("cb_bake_up_" + std::to_string(stamp) + ".wav");
      werr = write_wav_24bit_pcm_atomic(tmp_out.string(), baked.value, out_ch, &export_meta);
      if (werr.ok()) {
        werr = dst_src->upload_from_file(
            Node{sub, sub, "", NodeKind::Directory}, fname, tmp_out.string(), false);
      }
      fs::remove(tmp_out, ec);
    }

    post_ui_update([this, werr, fname, is_local, dest_id, dest_label,
                    dest_subpath, dest_root_id, dest_root_label]() {
      if (!werr.ok()) {
        show_error_status("Save failed: " + werr.message);
      } else {
        show_warp_indicator("", false);
        show_transient_status("Saved " + fname + " -> " + dest_label);
        viewing_favorites_ = false;
        viewing_tags_ = false;
        tags_active_tag_key_.clear();
        tags_active_tag_name_.clear();
        set_screen(UiScreen::Browse);
        has_pending_fav_dir_ = true;
        pending_fav_dir_override_ = clean_subpath(dest_subpath);
        pending_select_name_ = fname;
        if (is_local) {
          std::string lroot = dest_root_id.empty() ? dest_id : dest_root_id;
          std::string llbl = dest_root_label.empty() ? ("Local: " + dest_label)
                                                   : ("Local: " + dest_root_label);
          open_local_drive(lroot, llbl);
        } else {
          connect_profile_by_id(dest_id, true);
        }
      }
    });
  });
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
  std::shared_ptr<RemoteSource> src_hold = current_browse_source_shared();
  RemoteSource* src = src_hold.get();
  if (!svc_.transfers || !src || selected_index_ < 0 ||
      static_cast<std::size_t>(selected_index_) >= entries_.size()) {
    return;
  }
  Node n = entries_[static_cast<std::size_t>(selected_index_)];
  std::string dst = choose_local_export_dir();
  svc_.transfers->enqueue_copy(n, dst);
  enqueue_worker_task([this, src, src_hold = std::move(src_hold), dst]() {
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
  const std::string shot_dir = !state_.settings.screenshot_dir.empty()
                                   ? state_.settings.screenshot_dir
                                   : resolve_default_screenshots_dir();
  auto res = capture_drm_screenshot(*svc_.display, shot_dir);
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
         << (overlay_mode_
                 ? "overlay (forwarded via dispswap)"
                 : (svc_.rawmidi->is_open() ? svc_.rawmidi->active_port_name() : "closed/unavailable"))
         << "\n";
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
    auto local_drives = discover_ui_drives();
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

void AppUi::on_overlay_reentered() {
  if (!initialized_) return;
  hide_requested_ = false;
  refresh_reboot_mpc_modal();
  set_qlink_overlay_visible(false);
  {
    const int b = (qlink_bank_ == QLinkBank::Bank3) ? 3
                  : ((qlink_bank_ == QLinkBank::Bank2) ? 2 : 1);
    if (svc_.display) svc_.display->set_qlink_bank_led(b);
    if (svc_.rawmidi) svc_.rawmidi->set_qlink_bank_leds(b);
  }
  switch_center_panel(active_screen_);

  if (active_screen_ == UiScreen::Browse) {
    bool list_blank = entries_.empty();
#if CRATEBRIDGE_HAVE_LVGL
    if (!list_blank && !grid_view_ && !row_pool_.empty()) {
      bool any_bound = false;
      for (const auto& r : row_pool_) {
        if (r.bound_index >= 0) {
          any_bound = true;
          break;
        }
      }
      if (!any_bound) list_blank = true;
    }
#endif
    if (viewing_favorites_) {
      if (list_blank) rebuild_favorites_entries();
    } else if (viewing_tags_) {
      if (list_blank) rebuild_tags_entries();
    } else if (!active_profile_id_.empty()) {
      if (current_browse_source() && state_.health.is_profile_connected(active_profile_id_)) {
        refresh_listing();
      } else {
        connect_profile_by_id(active_profile_id_, true);
      }
    } else if (!local_root_path_.empty()) {
      if (local_source_) {
        refresh_listing();
      } else {
        open_local_drive(local_root_path_, current_source_label_);
      }
    } else {
      select_source(SourceKind::Local);
    }
  } else if (active_screen_ == UiScreen::Stems) {
    update_stems_controls_ui();
    rebuild_stems_output_list();
  }

  update_sidebar_highlight();
  update_top_bar();
  update_transport_labels();
#if CRATEBRIDGE_HAVE_LVGL
  lv_obj_t* scr = lv_screen_active();
  if (scr) lv_obj_invalidate(scr);
#endif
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
  using tclk = std::chrono::steady_clock;
  const auto tp_0 = tclk::now();
  drain_ui_updates();
  const auto tp_drain = tclk::now();
  last_tick_profile_.drain_ms =
      std::chrono::duration_cast<std::chrono::milliseconds>(tp_drain - tp_0).count();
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
  const auto tp_q0 = tclk::now();
  bool updated_qlink_this_tick = false;
  const bool any_qlink_dirty =
      transport_ui_dirty_ || qlink_overlay_dirty_ || waveform_seek_dirty_ ||
      stems_controls_dirty_ || stems_wave_dirty_ || stems_list_dirty_;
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
    if (stems_controls_dirty_) {
      stems_controls_dirty_ = false;
      update_stems_controls_ui();
    }
    if (stems_list_dirty_) {
      stems_list_dirty_ = false;
      rebuild_stems_output_list();
    }
    if (stems_wave_dirty_) {
      stems_wave_dirty_ = false;
#if CRATEBRIDGE_HAVE_LVGL
      if (stems_wave_panel_) lv_obj_invalidate(static_cast<lv_obj_t*>(stems_wave_panel_));
#endif
    }
    if (waveform_seek_dirty_) {
      waveform_seek_dirty_ = false;
      std::string target_nid = loaded_waveform_node_id_;
      if (target_nid.empty() && active_screen_ == UiScreen::Browse &&
          selected_index_ >= 0 && static_cast<std::size_t>(selected_index_) < entries_.size()) {
        target_nid = entries_[static_cast<std::size_t>(selected_index_)].id;
      }
      const double dur = selected_sample_duration_sec();
      const int psec = (dur > 0.0)
                           ? static_cast<int>(std::max(0.0, static_cast<double>(seek_ratio_) * dur) + 1e-6)
                           : -1;
      if (psec >= 0 && psec != last_playhead_sec_) {
        last_playhead_sec_ = psec;
        invalidate_waveform_for_node(target_nid);
      } else {
        invalidate_waveform_strip_only(target_nid);
      }
    }
  }
  const auto tp_q1 = tclk::now();
  last_tick_profile_.qlink_ms =
      std::chrono::duration_cast<std::chrono::milliseconds>(tp_q1 - tp_q0).count();

  if (stems_rebake_pending_ && ui_clock_ms_ >= stems_rebake_due_ms_) {
    if (stems_worker_running_.load()) {
      stems_cancel_requested_.store(true);
      stems_rebake_due_ms_ = ui_clock_ms_ + 50u;
    } else {
      stems_rebake_pending_ = false;
      start_stems_rebake_worker();
    }
  }
  if (trim_save_pending_ && ui_clock_ms_ >= trim_save_due_ms_) {
    trim_save_pending_ = false;
    persist_settings_async();
  }
  // Throttle live audio seek() during Q-Link sweeps (~50 ms) with final-position snap.
  const auto tp_s0 = tclk::now();
  if (pending_seek_apply_ && (ui_clock_ms_ - last_seek_apply_ms_) >= 50u) {
    pending_seek_apply_ = false;
    last_seek_apply_ms_ = ui_clock_ms_;
    last_seek_settle_until_ms_ = ui_clock_ms_ + 150u;
    if (svc_.player && svc_.player->metadata().duration_sec > 0.0) {
      svc_.player->seek(static_cast<double>(pending_seek_ratio_) *
                        svc_.player->metadata().duration_sec);
    }
  }
  const auto tp_s1 = tclk::now();
  last_tick_profile_.seek_ms =
      std::chrono::duration_cast<std::chrono::milliseconds>(tp_s1 - tp_s0).count();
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
    persist_settings_async();
  }

  // Keep Play/Stop button synced to audio_thread_ playing_ edge transition.
  const auto tp_ph0 = tclk::now();
  const bool now_playing = svc_.player && svc_.player->is_playing();
  if (now_playing) playback_starting_ = false;
  if (now_playing != last_is_playing_) {
    last_is_playing_ = now_playing;
    if (active_screen_ == UiScreen::Stems && !stems_playing_stem_id_.empty()) {
      if (!now_playing) stems_playing_stem_id_.clear();
      rebuild_stems_output_list();
    }
    update_transport_labels();
    if (active_screen_ == UiScreen::Stems && stems_wave_panel_) {
      lv_obj_invalidate(static_cast<lv_obj_t*>(stems_wave_panel_));
    } else if (!loaded_waveform_node_id_.empty()) {
      invalidate_waveform_for_node(loaded_waveform_node_id_);
    }
  }

  // Only invalidate the single active row's waveform strip when the playhead pixel moves.
  if (active_screen_ == UiScreen::Browse && !grid_view_ &&
      svc_.player && svc_.player->is_playing() && !loaded_waveform_node_id_.empty()) {
    const double pr = svc_.player->position_ratio();
    if ((browse_view_end_ - browse_view_start_) < 0.999f) {
      ensure_ratio_visible_in_view(browse_view_start_, browse_view_end_, static_cast<float>(pr));
    }
    int px = static_cast<int>(pr * 980.0);
    int psec = static_cast<int>(std::max(0.0, svc_.player->position_sec()) + 1e-6);
    if (psec != last_playhead_sec_) {
      last_playhead_sec_ = psec;
      last_playhead_px_ = px;
      invalidate_waveform_for_node(loaded_waveform_node_id_);
    } else if (px != last_playhead_px_) {
      last_playhead_px_ = px;
      invalidate_waveform_strip_only(loaded_waveform_node_id_);
    }
  }
  if (active_screen_ == UiScreen::Stems && svc_.player && svc_.player->is_playing() &&
      (ui_clock_ms_ - last_stems_playhead_ms_) >= 33u) {
    last_stems_playhead_ms_ = ui_clock_ms_;
    if (stems_source_solo_) {
      if ((stems_view_end_ - stems_view_start_) < 0.999f) {
        ensure_ratio_visible_in_view(stems_view_start_, stems_view_end_,
                                     static_cast<float>(svc_.player->position_ratio()));
      }
#if CRATEBRIDGE_HAVE_LVGL
      if (stems_wave_panel_) lv_obj_invalidate(static_cast<lv_obj_t*>(stems_wave_panel_));
#endif
    } else if (!stems_playing_stem_id_.empty()) {
      const float sr = static_cast<float>(std::clamp(svc_.player->position_ratio(), 0.0, 1.0));
      for (std::size_t idx = 0; idx < stems_outputs_.size(); ++idx) {
        if (stems_outputs_[idx].id == stems_playing_stem_id_) {
          auto& st = stems_outputs_[idx];
          st.playhead_ratio = std::clamp(sr, st.start_ratio, st.end_ratio);
          if ((st.view_end - st.view_start) < 0.999f) {
            ensure_ratio_visible_in_view(st.view_start, st.view_end, st.playhead_ratio);
          }
          invalidate_stem_row_waveform(idx);
          break;
        }
      }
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

  // Poll dynamic local drives (~2 s) off-thread to detect USB/SD hotplug cleanly.
  if (!drive_poll_inflight_ && ui_clock_ms_ >= next_drive_poll_ms_) {
    next_drive_poll_ms_ = ui_clock_ms_ + 2000u;
    drive_poll_inflight_ = true;
    const bool inc_sys = state_.settings.show_system_drive;
    enqueue_worker_task([this, inc_sys]() {
      auto drives = LocalSource::discover_drives(inc_sys);
      auto sig = AppUi::compute_drive_signature(drives);
      post_ui_update([this, drives = std::move(drives), sig = std::move(sig)]() {
        drive_poll_inflight_ = false;
        if (sig != last_drive_signature_) {
          last_drive_signature_ = sig;
          rebuild_sidebar_drives();
#if CRATEBRIDGE_HAVE_LVGL
          if (modal_copy_dest_ &&
              !lv_obj_is_hidden(static_cast<lv_obj_t*>(modal_copy_dest_)) &&
              !copy_step_folders_) {
            rebuild_copy_dest_modal_contents();
          }
          if (modal_stems_picker_ &&
              !lv_obj_is_hidden(static_cast<lv_obj_t*>(modal_stems_picker_)) &&
              stems_pick_mode_ == StemsPickMode::RootList) {
            rebuild_stems_picker_contents();
          }
#endif
          if (active_screen_ == UiScreen::Browse && !viewing_favorites_ && !viewing_tags_ &&
              active_kind_ == SourceKind::Local && !local_root_path_.empty()) {
            bool still_present = false;
            for (const auto& d : drives) {
              if (d.present && d.mount_path == local_root_path_) {
                still_present = true;
                break;
              }
            }
            if (!still_present) {
              std::string fallback_path = "/storage";
              std::string fallback_label = "Local: User";
              for (const auto& d : drives) {
                if (d.present && !d.read_only &&
                    (d.mount_path == "/nvme" || d.mount_path == "/storage" || d.volume_id == "user")) {
                  fallback_path = d.mount_path;
                  fallback_label = "Local: " + d.label;
                  break;
                }
              }
              if (fallback_path == "/storage" && !drives.empty() && drives.front().present) {
                fallback_path = drives.front().mount_path;
                fallback_label = "Local: " + drives.front().label;
              }
              open_local_drive(fallback_path, fallback_label);
              show_transient_status("Drive removed, switched to User", 3000u);
            }
          }
        }
      });
    });
  }

  if (active_screen_ == UiScreen::Diagnostics &&
      (ui_clock_ms_ - last_diag_refresh_ms_) >= 150u) {
    last_diag_refresh_ms_ = ui_clock_ms_;
    refresh_diagnostics();
  }
  const auto tp_ph1 = tclk::now();
  last_tick_profile_.playhead_ms =
      std::chrono::duration_cast<std::chrono::milliseconds>(tp_ph1 - tp_ph0).count();
#if CRATEBRIDGE_HAVE_LVGL
  lv_tick_inc(elapsed_ms);
  lv_timer_handler();
#endif
  const auto tp_lv1 = tclk::now();
  last_tick_profile_.lvgl_ms =
      std::chrono::duration_cast<std::chrono::milliseconds>(tp_lv1 - tp_ph1).count();
}

void AppUi::shutdown() {
  stop_settings_io();
  if (initialized_) {
    save_current_browse_spot();
    state_.settings.preview_volume = preview_volume_;
    preview_vol_save_pending_ = false;
    if (!uninstall_purge_) {
      persist_settings();
    }
    if (svc_.display) svc_.display->set_qlink_bank_led(1);
    if (svc_.rawmidi) svc_.rawmidi->restore_qlink_bank_leds();
  }
  stop_update_thread();
  if (uninstall_thread_.joinable()) uninstall_thread_.join();
  copy_cancel_requested_.store(true);
  copy_queue_.clear();
  copy_active_ = false;
  stop_stems_threads();
  StemPipeline::cleanup_session_dir(stems_session_dir_);
  stems_session_dir_.clear();
  StemPipeline::sweep_stale_temp_dirs();
  stop_worker();
  side_drives_box_ = nullptr;
  side_mounts_box_ = nullptr;
  side_btn_favorites_ = nullptr;
  side_btn_tags_ = nullptr;
  side_btn_stems_ = nullptr;
  side_btn_mounts_ = nullptr;
  side_btn_web_ = nullptr;
  side_btn_diag_ = nullptr;
  side_btn_settings_ = nullptr;
  side_settings_badge_ = nullptr;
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
  copy_btn_ = nullptr;
  save_btn_ = nullptr;
  panel_browse_ = nullptr;
  panel_stems_ = nullptr;
  panel_mounts_ = nullptr;
  panel_web_ = nullptr;
  panel_diag_ = nullptr;
  panel_settings_ = nullptr;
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
  settings_ver_label_ = nullptr;
  settings_status_label_ = nullptr;
  settings_prog_bar_ = nullptr;
  settings_check_btn_ = nullptr;
  settings_apply_btn_ = nullptr;
  settings_apply_btn_label_ = nullptr;
  settings_notif_sw_ = nullptr;
  settings_auto_sw_ = nullptr;
  settings_show_system_sw_ = nullptr;
  modal_uninstall_ = nullptr;
  modal_uninstall_msg_ = nullptr;
  modal_uninstall_bar_ = nullptr;
  modal_uninstall_keep_btn_ = nullptr;
  modal_uninstall_purge_btn_ = nullptr;
  modal_uninstall_cancel_btn_ = nullptr;
  modal_reboot_ = nullptr;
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
  kb_panel_ = nullptr;
  kb_input_ta_ = nullptr;
  kb_clear_btn_ = nullptr;
  kb_select_all_pending_ = false;
  active_kb_panel_ = nullptr;
  modal_copy_dest_ = nullptr;
  modal_copy_title_ = nullptr;
  modal_copy_path_ = nullptr;
  modal_copy_new_folder_btn_ = nullptr;
  modal_copy_back_btn_ = nullptr;
  modal_copy_here_btn_ = nullptr;
  modal_copy_dest_list_ = nullptr;
  modal_copy_name_ta_ = nullptr;
  modal_copy_folder_ta_ = nullptr;
  modal_copy_vault_chk_ = nullptr;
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
  qlink_overlay_ = nullptr;
  qlink_bank_label_ = nullptr;
  qlink_title_1_ = nullptr;
  qlink_title_2_ = nullptr;
  qlink_title_3_ = nullptr;
  qlink_title_4_ = nullptr;
  qlink_seek_arc_ = nullptr;
  qlink_seek_val_ = nullptr;
  qlink_bpm_arc_ = nullptr;
  qlink_bpm_val_ = nullptr;
  qlink_pitch_arc_ = nullptr;
  qlink_pitch_val_ = nullptr;
  qlink_vol_arc_ = nullptr;
  qlink_vol_val_ = nullptr;
  stems_back_btn_ = nullptr;
  stems_source_badge_ = nullptr;
  stems_sample_label_ = nullptr;
  stems_change_btn_ = nullptr;
  stems_wave_panel_ = nullptr;
  stems_algo_dd_ = nullptr;
  stems_models_btn_ = nullptr;
  stems_quality_btn_ = nullptr;
  stems_quality_btn_label_ = nullptr;
  stems_prog_bar_ = nullptr;
  stems_prog_lbl_ = nullptr;
  stems_cancel_btn_ = nullptr;
  stems_sep_btn_ = nullptr;
  stems_sep_btn_label_ = nullptr;
  stems_output_list_ = nullptr;
  stems_row_widgets_.clear();
  stems_wf_widgets_.clear();
  stems_footer_status_lbl_ = nullptr;
  stems_save_all_btn_ = nullptr;
  modal_stems_models_ = nullptr;
  modal_stems_models_list_ = nullptr;
  modal_stems_models_status_ = nullptr;
  modal_stems_models_bar_ = nullptr;
  modal_stems_picker_ = nullptr;
  modal_stems_picker_title_ = nullptr;
  modal_stems_picker_path_ = nullptr;
  modal_stems_picker_back_btn_ = nullptr;
  modal_stems_picker_list_ = nullptr;
  modal_stems_confirm_ = nullptr;
  modal_stems_confirm_label_ = nullptr;
  modal_stems_confirm_ok_btn_ = nullptr;
  modal_stems_confirm_ok_lbl_ = nullptr;
#if CRATEBRIDGE_HAVE_LVGL
  if (ind_ctx_) {
    lv_indev_delete(static_cast<lv_indev_t*>(ind_ctx_));
    ind_ctx_ = nullptr;
  }
  if (lv_disp_) {
    lv_display_delete(static_cast<lv_display_t*>(lv_disp_));
    lv_disp_ = nullptr;
  }
#else
  ind_ctx_ = nullptr;
  lv_disp_ = nullptr;
#endif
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
                                   double live_ratio, int delta, float view_span) {
  if (can_seed_live) {
    seek_ratio = static_cast<float>(std::clamp(live_ratio, 0.0, 1.0));
  }
  const float span = std::clamp(view_span, 0.005f, 1.0f);
  const float step = std::max(0.0002f, span / 127.0f) * static_cast<float>(delta);
  seek_ratio = std::clamp(seek_ratio + step, 0.0f, 1.0f);
}

void AppUi::ensure_ratio_visible_in_view(float& view_start, float& view_end,
                                         float ratio, bool center_if_offscreen) {
  const float span = std::clamp(view_end - view_start, 0.005f, 1.0f);
  if (span >= 0.999f) {
    view_start = 0.0f;
    view_end = 1.0f;
    return;
  }
  const float r = std::clamp(ratio, 0.0f, 1.0f);
  if (center_if_offscreen && (r < view_start || r > view_end)) {
    view_start = std::clamp(r - span * 0.5f, 0.0f, std::max(0.0f, 1.0f - span));
    view_end = std::min(1.0f, view_start + span);
    return;
  }
  const float margin = span * 0.08f;
  if (r < view_start + margin) {
    view_start = std::max(0.0f, r - margin);
    view_end = std::min(1.0f, view_start + span);
  } else if (r > view_end - margin) {
    view_end = std::min(1.0f, r + margin);
    view_start = std::max(0.0f, view_end - span);
  }
}

bool AppUi::evaluate_double_tap(const std::string& item_id,
                                std::string& last_id,
                                std::uint32_t& last_ms,
                                std::uint32_t now_ms,
                                std::uint32_t window_ms) {
  constexpr std::uint32_t kMinBounceMs = 80u;
  if (!item_id.empty() && item_id == last_id) {
    const std::uint32_t dt = now_ms - last_ms;
    if (dt < kMinBounceMs) {
      return false;
    }
    if (dt <= window_ms) {
      last_id.clear();
      last_ms = 0;
      return true;
    }
  }
  last_id = item_id;
  last_ms = now_ms;
  return false;
}

std::vector<std::string> AppUi::compute_drive_signature(const std::vector<LocalDriveInfo>& drives) {
  std::vector<std::string> sig;
  for (const auto& d : drives) {
    if (!d.present) continue;
    sig.push_back(d.mount_path + "|" + d.label + "|" + (d.read_only ? "1" : "0"));
  }
  std::sort(sig.begin(), sig.end());
  return sig;
}

void AppUi::apply_qlink_pitch_delta(int& accum, int& pitch_semi, int delta) {
  accum = 0;
  pitch_semi = std::clamp(pitch_semi + delta, -12, 12);
}

void AppUi::apply_qlink_bpm_delta(double& bpm, int delta) {
  bpm = std::clamp(bpm + static_cast<double>(delta), 40.0, 220.0);
}

void AppUi::apply_stems_start_delta(float& s_ratio, float e_ratio,
                                    float min_span, float view_span, int delta) {
  float span = std::clamp(view_span, min_span, 1.0f);
  float step = std::max(0.0005f, span * 0.01f) * static_cast<float>(delta);
  float hi = std::max(0.0f, e_ratio - min_span);
  s_ratio = std::clamp(s_ratio + step, 0.0f, hi);
}

void AppUi::apply_stems_end_delta(float s_ratio, float& e_ratio,
                                  float min_span, float view_span, int delta) {
  float span = std::clamp(view_span, min_span, 1.0f);
  float step = std::max(0.0005f, span * 0.01f) * static_cast<float>(delta);
  float lo = std::min(1.0f, s_ratio + min_span);
  e_ratio = std::clamp(e_ratio + step, lo, 1.0f);
}

void AppUi::apply_stems_zoom_delta(float& view_start, float& view_end,
                                   float anchor_ratio, float min_span, int delta) {
  float span = std::clamp(view_end - view_start, min_span, 1.0f);
  float anchor = std::clamp(anchor_ratio, 0.0f, 1.0f);
  float frac = (span > 1e-6f) ? ((anchor - view_start) / span) : 0.5f;
  frac = std::clamp(frac, 0.0f, 1.0f);
  float factor = std::pow(0.90f, static_cast<float>(delta));
  float new_span = std::clamp(span * factor, min_span, 1.0f);
  float ns = anchor - frac * new_span;
  if (ns < 0.0f) ns = 0.0f;
  if (ns + new_span > 1.0f) ns = std::max(0.0f, 1.0f - new_span);
  view_start = ns;
  view_end = std::min(1.0f, ns + new_span);
}

void AppUi::set_qlink_bank(QLinkBank bank) {
  if (bank == QLinkBank::Bank3 && active_screen_ != UiScreen::Stems) {
    bank = QLinkBank::Bank1;
  } else if (bank == QLinkBank::Bank2 &&
             active_screen_ != UiScreen::Stems && active_screen_ != UiScreen::Browse) {
    bank = QLinkBank::Bank1;
  }
  qlink_bank_ = bank;
  last_ql_bank_ = -1;
  {
    const int b = (qlink_bank_ == QLinkBank::Bank3) ? 3
                  : ((qlink_bank_ == QLinkBank::Bank2) ? 2 : 1);
    if (svc_.display) svc_.display->set_qlink_bank_led(b);
    if (svc_.rawmidi) svc_.rawmidi->set_qlink_bank_leds(b);
  }
  if (active_screen_ == UiScreen::Stems) update_stems_controls_ui();
  if (qlink_overlay_visible_) update_qlink_overlay();
}

void AppUi::toggle_qlink_bank() {
  if (active_screen_ == UiScreen::Stems) {
    QLinkBank next = QLinkBank::Bank1;
    if (qlink_bank_ == QLinkBank::Bank1) next = QLinkBank::Bank2;
    else if (qlink_bank_ == QLinkBank::Bank2) next = QLinkBank::Bank3;
    set_qlink_bank(next);
  } else if (active_screen_ == UiScreen::Browse) {
    set_qlink_bank(qlink_bank_ == QLinkBank::Bank1 ? QLinkBank::Bank2 : QLinkBank::Bank1);
  }
}

bool AppUi::is_stem_selectable(std::size_t idx) const {
  return idx < stems_outputs_.size() &&
         !stems_outputs_[idx].discarded &&
         !stems_outputs_[idx].baked.empty();
}

void AppUi::select_stem_row(int idx, bool clear_err) {
  (void)clear_err;
  if (idx < 0 || !is_stem_selectable(static_cast<std::size_t>(idx))) return;
  if (stems_selected_idx_ == idx) return;
  stems_selected_idx_ = idx;
  update_stem_row_selection_visuals();
  if (qlink_overlay_visible_ && active_screen_ == UiScreen::Stems &&
      qlink_bank_ == QLinkBank::Bank3) {
    last_ql_bank_ = -1;
    update_qlink_overlay();
  }
}

void AppUi::ensure_valid_selected_stem() {
  if (stems_selected_idx_ >= 0 &&
      is_stem_selectable(static_cast<std::size_t>(stems_selected_idx_))) {
    return;
  }
  stems_selected_idx_ = -1;
  for (std::size_t i = 0; i < stems_outputs_.size(); ++i) {
    if (is_stem_selectable(i)) {
      stems_selected_idx_ = static_cast<int>(i);
      break;
    }
  }
}

void AppUi::update_stem_row_selection_visuals() {
#if CRATEBRIDGE_HAVE_LVGL
  for (std::size_t i = 0; i < stems_row_widgets_.size() && i < stems_outputs_.size(); ++i) {
    lv_obj_t* row = static_cast<lv_obj_t*>(stems_row_widgets_[i]);
    if (!row) continue;
    const StagedStem& st = stems_outputs_[i];
    const bool playing_this = (svc_.player && (svc_.player->is_playing() || playback_starting_) &&
                               !stems_source_solo_ && stems_playing_stem_id_ == st.id);
    const bool selected = (!st.discarded && static_cast<int>(i) == stems_selected_idx_);
    lv_obj_set_style_bg_color(row, lv_color_hex(selected ? kColSelBg : kColCard), 0);
    lv_obj_set_style_border_width(row, selected ? 2 : 1, 0);
    lv_obj_set_style_border_color(
        row, lv_color_hex(selected ? kColAccentHi : (playing_this ? kColAccent : kColBorder)), 0);
  }
#endif
}

void AppUi::set_stems_staged_outputs_for_test(std::vector<StagedStem> stems) {
  stems_outputs_ = std::move(stems);
  stems_selected_idx_ = -1;
  ensure_valid_selected_stem();
}

bool AppUi::adjust_selected_stem_seek(int delta) {
  if (stems_selected_idx_ < 0 || !is_stem_selectable(static_cast<std::size_t>(stems_selected_idx_))) {
    return false;
  }
  const std::size_t idx = static_cast<std::size_t>(stems_selected_idx_);
  auto& st = stems_outputs_[idx];
  const double dur = st.baked_meta.duration_sec;
  const float min_span = (dur > 0.05) ? std::max(0.005f, static_cast<float>(0.05 / dur)) : 0.005f;
  const float view_span = std::max(min_span, st.view_end - st.view_start);
  const bool playing_this = (!stems_source_solo_ && stems_playing_stem_id_ == st.id &&
                             !pending_seek_apply_ &&
                             ui_clock_ms_ >= last_seek_settle_until_ms_ &&
                             svc_.player && svc_.player->is_playing() && dur > 0.0);
  const double live_ratio = playing_this ? svc_.player->position_ratio() : 0.0;
  apply_qlink_seek_delta(st.playhead_ratio, playing_this, live_ratio, delta, view_span);
  st.playhead_ratio = std::clamp(st.playhead_ratio, st.start_ratio, st.end_ratio);
  st.zoom_anchor = StemsZoomAnchor::Playhead;
  ensure_ratio_visible_in_view(st.view_start, st.view_end, st.playhead_ratio, true);
  if (playing_this) {
    pending_seek_ratio_ = st.playhead_ratio;
    pending_seek_apply_ = true;
  }
  invalidate_stem_row_waveform(idx);
  return true;
}

bool AppUi::adjust_selected_stem_start(int delta) {
  if (stems_selected_idx_ < 0 || !is_stem_selectable(static_cast<std::size_t>(stems_selected_idx_))) {
    return false;
  }
  const std::size_t idx = static_cast<std::size_t>(stems_selected_idx_);
  auto& st = stems_outputs_[idx];
  const double dur = st.baked_meta.duration_sec;
  const float min_span = (dur > 0.05) ? std::max(0.005f, static_cast<float>(0.05 / dur)) : 0.005f;
  const float view_span = std::max(min_span, st.view_end - st.view_start);
  const float prev = st.start_ratio;
  apply_stems_start_delta(st.start_ratio, st.end_ratio, min_span, view_span, delta);
  st.playhead_ratio = std::clamp(st.playhead_ratio, st.start_ratio, st.end_ratio);
  st.zoom_anchor = StemsZoomAnchor::StartMarker;
  if (st.start_ratio != prev) {
    st.saved = false;
  }
  ensure_ratio_visible_in_view(st.view_start, st.view_end, st.start_ratio, true);
  if (!stems_source_solo_ && stems_playing_stem_id_ == st.id && svc_.player) {
    svc_.player->set_playback_region_ratios(st.start_ratio, st.end_ratio);
  }
  invalidate_stem_row_waveform(idx);
  return true;
}

bool AppUi::adjust_selected_stem_end(int delta) {
  if (stems_selected_idx_ < 0 || !is_stem_selectable(static_cast<std::size_t>(stems_selected_idx_))) {
    return false;
  }
  const std::size_t idx = static_cast<std::size_t>(stems_selected_idx_);
  auto& st = stems_outputs_[idx];
  const double dur = st.baked_meta.duration_sec;
  const float min_span = (dur > 0.05) ? std::max(0.005f, static_cast<float>(0.05 / dur)) : 0.005f;
  const float view_span = std::max(min_span, st.view_end - st.view_start);
  const float prev = st.end_ratio;
  apply_stems_end_delta(st.start_ratio, st.end_ratio, min_span, view_span, delta);
  st.playhead_ratio = std::clamp(st.playhead_ratio, st.start_ratio, st.end_ratio);
  st.zoom_anchor = StemsZoomAnchor::EndMarker;
  if (st.end_ratio != prev) {
    st.saved = false;
  }
  ensure_ratio_visible_in_view(st.view_start, st.view_end, st.end_ratio, true);
  if (!stems_source_solo_ && stems_playing_stem_id_ == st.id && svc_.player) {
    svc_.player->set_playback_region_ratios(st.start_ratio, st.end_ratio);
  }
  invalidate_stem_row_waveform(idx);
  return true;
}

bool AppUi::adjust_selected_stem_zoom(int delta) {
  if (stems_selected_idx_ < 0 || !is_stem_selectable(static_cast<std::size_t>(stems_selected_idx_))) {
    return false;
  }
  const std::size_t idx = static_cast<std::size_t>(stems_selected_idx_);
  auto& st = stems_outputs_[idx];
  float anchor = st.playhead_ratio;
  if (st.zoom_anchor == StemsZoomAnchor::StartMarker) anchor = st.start_ratio;
  else if (st.zoom_anchor == StemsZoomAnchor::EndMarker) anchor = st.end_ratio;
  apply_stems_zoom_delta(st.view_start, st.view_end, anchor, 0.03125f, delta);
  invalidate_stem_row_waveform(idx);
  return true;
}

Result<StereoFloatBuffer> AppUi::trim_stem_for_export(const StagedStem& stem) {
  if (stem.start_ratio <= 0.0f && stem.end_ratio >= 1.0f) {
    return Result<StereoFloatBuffer>::success(stem.baked);
  }
  return StemPipeline::trim_stereo_range(stem.baked, stem.start_ratio, stem.end_ratio, 0.003);
}

void AppUi::set_stems_markers_for_test(float s, float e) {
  float cs = std::clamp(s, 0.0f, 1.0f);
  float ce = std::clamp(e, cs + 0.005f, 1.0f);
  stems_start_ratio_ = cs;
  stems_end_ratio_ = ce;
  if (!stems_outputs_.empty()) stems_need_reseparate_ = true;
}

bool AppUi::stems_has_unsaved_outputs() const {
  for (const auto& s : stems_outputs_) {
    if (!s.discarded && !s.saved) return true;
  }
  return false;
}

void AppUi::toggle_stem_discard(std::size_t idx) {
  if (idx >= stems_outputs_.size()) return;
  stems_outputs_[idx].discarded = !stems_outputs_[idx].discarded;
  if (stems_outputs_[idx].discarded &&
      stems_playing_stem_id_ == stems_outputs_[idx].id) {
    stop_audio_playback();
    stems_playing_stem_id_.clear();
    update_transport_labels();
  }
  ensure_valid_selected_stem();
  rebuild_stems_output_list();
  update_stems_controls_ui();
}

void AppUi::stop_stems_threads() {
  stems_cancel_requested_.store(true);
  model_dl_cancel_.store(true);
  manifest_fetch_cancel_.store(true);
  stems_rebake_pending_ = false;
  if (stem_worker_thread_.joinable()) stem_worker_thread_.join();
  if (model_dl_thread_.joinable()) model_dl_thread_.join();
  if (manifest_fetch_thread_.joinable()) manifest_fetch_thread_.join();
  stems_worker_running_.store(false);
  stems_separating_ = false;
  stems_baking_ = false;
  model_dl_active_.store(false);
  manifest_fetch_active_.store(false);
}

void AppUi::clear_stems_outputs() {
  if (!stems_playing_stem_id_.empty()) {
    stop_audio_playback();
    stems_playing_stem_id_.clear();
  }
  stems_outputs_.clear();
  stems_selected_idx_ = -1;
  StemPipeline::cleanup_session_dir(stems_session_dir_);
  stems_session_dir_.clear();
  stems_need_reseparate_ = false;
  rebuild_stems_output_list();
  update_stems_controls_ui();
}

void AppUi::capture_stems_caller_state() {
  if (active_screen_ == UiScreen::Stems && stems_caller_.valid) return;
  stems_caller_.valid = true;
  stems_caller_.screen = active_screen_;
  stems_caller_.viewing_favorites = viewing_favorites_;
  stems_caller_.viewing_tags = viewing_tags_;
  stems_caller_.active_kind = active_kind_;
  stems_caller_.active_profile_id = active_profile_id_;
  stems_caller_.local_root_path = local_root_path_;
  stems_caller_.current_dir_id = current_dir_id_;
  stems_caller_.source_label = current_source_label_;
  stems_caller_.selected_index = selected_index_;
  stems_caller_.search_query = search_query_;
#if CRATEBRIDGE_HAVE_LVGL
  if (file_list_) {
    stems_caller_.scroll_y = std::max(0, static_cast<int>(lv_obj_get_scroll_y(static_cast<lv_obj_t*>(file_list_))));
  }
#endif
}

bool AppUi::confirm_unsaved_stems_before(StemsGuardAction act,
                                         std::function<void()> pending_fn) {
  if (active_screen_ != UiScreen::Stems || !stems_has_unsaved_outputs()) {
    if (pending_fn) pending_fn();
    return true;
  }
  stems_pending_nav_ = std::move(pending_fn);
#if CRATEBRIDGE_HAVE_LVGL
  if (modal_stems_confirm_) {
    show_stems_confirm_modal("Discard unsaved staged stems?", "Discard & Continue", act, false);
    return false;
  }
#endif
  (void)act;
  clear_stems_outputs();
  if (stems_pending_nav_) {
    auto fn = std::move(stems_pending_nav_);
    stems_pending_nav_ = nullptr;
    fn();
  }
  return true;
}

void AppUi::return_from_stems_to_caller() {
  confirm_unsaved_stems_before(StemsGuardAction::ReturnToCaller, [this]() {
    stop_stems_threads();
    clear_stems_outputs();
    stop_preview_for_navigation();
    if (svc_.player) svc_.player->clear_playback_region();
    set_qlink_bank(QLinkBank::Bank1);
    StemsCallerState cs = stems_caller_;
    stems_caller_.valid = false;
    if (!cs.valid) {
      set_screen(UiScreen::Browse);
      return;
    }
    search_query_ = cs.search_query;
    set_screen(cs.screen);
    if (cs.screen == UiScreen::Browse) {
      if (cs.viewing_favorites) {
        select_favorites_view();
      } else if (cs.viewing_tags) {
        select_tags_view(true);
      } else if (cs.active_kind == SourceKind::Local && !cs.local_root_path.empty()) {
        current_dir_id_ = cs.current_dir_id;
        pending_restore_spot_ = true;
        pending_restore_sel_ = cs.selected_index;
        pending_restore_scroll_y_ = cs.scroll_y;
        has_pending_fav_dir_ = true;
        pending_fav_dir_override_ = cs.current_dir_id;
        open_local_drive(cs.local_root_path, cs.source_label);
      } else if (cs.active_kind == SourceKind::Smb && !cs.active_profile_id.empty()) {
        has_pending_fav_dir_ = true;
        pending_fav_dir_override_ = cs.current_dir_id;
        pending_restore_sel_ = cs.selected_index;
        pending_restore_scroll_y_ = cs.scroll_y;
        select_mount_profile(cs.active_profile_id);
      } else {
        select_source(cs.active_kind);
      }
    }
  });
}

void AppUi::open_stems_screen() {
  if (active_screen_ == UiScreen::Stems) return;
  save_current_browse_spot();
  capture_stems_caller_state();
  stop_preview_for_navigation();
  set_screen(UiScreen::Stems);
  if (!stems_has_sample_ && selected_index_ >= 0 &&
      static_cast<std::size_t>(selected_index_) < entries_.size() &&
      is_audio_node(entries_[static_cast<std::size_t>(selected_index_)])) {
    open_stems_for_entry(selected_index_);
    return;
  }
  update_stems_controls_ui();
  update_transport_labels();
  if (!stems_manifest_checked_once_) {
    stems_manifest_checked_once_ = true;
    refresh_stems_manifest_async(true);
  }
}

void AppUi::open_stems_for_entry(int entry_index) {
  if (!stems_manifest_checked_once_) {
    stems_manifest_checked_once_ = true;
    refresh_stems_manifest_async(true);
  }
  if (entry_index < 0 || static_cast<std::size_t>(entry_index) >= entries_.size()) return;
  const Node n = entries_[static_cast<std::size_t>(entry_index)];
  if (!is_audio_node(n)) return;

  std::shared_ptr<RemoteSource> src_hold;
  std::string skey = current_source_cache_key();
  std::string badge = current_source_label_;
  bool is_loc = (active_kind_ == SourceKind::Local);
  std::string prof_id = is_loc ? std::string{} : active_profile_id_;
  std::string lroot = is_loc ? local_root_path_ : std::string{};

  if (viewing_favorites_) {
    std::string dummy_rel;
    sample_source_and_rel_for_entry(entry_index, skey, dummy_rel, &is_loc, &prof_id, &lroot);
    if (is_loc && !lroot.empty()) {
      auto loc = std::make_shared<LocalSource>(lroot, "Local");
      SourceProfile prof;
      prof.kind = SourceKind::Local;
      prof.share = lroot;
      if (loc->connect(prof, {}).ok()) {
        src_hold = loc;
        badge = "Local: " + fs::path(lroot).filename().string();
        skey = "local:" + lroot;
      }
    } else if (!is_loc && !prof_id.empty()) {
      auto mit = mounted_sources_.find(prof_id);
      if (mit != mounted_sources_.end() && mit->second) {
        src_hold = mit->second;
        badge = "[SMB]";
        skey = "smb:" + prof_id;
      }
    }
  } else if (viewing_tags_ && !tags_active_tag_key_.empty()) {
    std::string tskey, trel;
    sample_source_and_rel_for_entry(entry_index, tskey, trel, &is_loc, &prof_id, &lroot);
    if (is_loc && !lroot.empty()) {
      auto loc = std::make_shared<LocalSource>(lroot, "Local");
      SourceProfile prof;
      prof.kind = SourceKind::Local;
      prof.share = lroot;
      if (loc->connect(prof, {}).ok()) {
        src_hold = loc;
        badge = "Local: " + fs::path(lroot).filename().string();
        skey = "local:" + lroot;
      }
    } else if (!is_loc && !prof_id.empty()) {
      auto mit = mounted_sources_.find(prof_id);
      if (mit != mounted_sources_.end() && mit->second) {
        src_hold = mit->second;
        badge = "[SMB]";
        skey = "smb:" + prof_id;
      }
    }
  } else if (is_loc) {
    src_hold = local_source_;
  } else if (!active_profile_id_.empty()) {
    auto mit = mounted_sources_.find(active_profile_id_);
    if (mit != mounted_sources_.end()) src_hold = mit->second;
  }
  if (!src_hold) return;

  confirm_unsaved_stems_before(StemsGuardAction::ChangeSample,
                               [this, src_hold, skey, badge, is_loc, prof_id, lroot, n]() {
    if (active_screen_ != UiScreen::Stems) {
      save_current_browse_spot();
      capture_stems_caller_state();
      set_screen(UiScreen::Stems);
    }
    load_stems_source_node(src_hold, skey, badge, is_loc, prof_id, lroot, n);
  });
}

void AppUi::load_stems_source_node(std::shared_ptr<RemoteSource> src,
                                   std::string source_key,
                                   std::string badge_label,
                                   bool is_local,
                                   std::string profile_id,
                                   std::string local_root,
                                   const Node& node) {
  if (!src) return;
  stop_stems_threads();
  clear_stems_outputs();
  stop_preview_for_navigation();

  stems_source_hold_ = src;
  stems_source_key_ = std::move(source_key);
  stems_badge_label_ = std::move(badge_label);
  stems_src_is_local_ = is_local;
  stems_src_profile_id_ = std::move(profile_id);
  stems_src_local_root_ = std::move(local_root);
  stems_node_ = node;
  stems_vis_peaks_node_id_.clear();
  stems_has_sample_ = true;
  stems_source_solo_ = true;
  stems_start_ratio_ = 0.0f;
  stems_end_ratio_ = 1.0f;
  {
    std::string tkey = make_sample_trim_key(stems_source_key_, node.id);
    if (!tkey.empty()) {
      auto tit = state_.settings.sample_trims.find(tkey);
      if (tit != state_.settings.sample_trims.end()) {
        float s = std::clamp(tit->second.start_ratio, 0.0f, 0.995f);
        float e = std::clamp(tit->second.end_ratio, s + 0.005f, 1.0f);
        stems_start_ratio_ = s;
        stems_end_ratio_ = e;
      }
    }
  }
  stems_view_start_ = 0.0f;
  stems_view_end_ = 1.0f;
  stems_zoom_anchor_ = StemsZoomAnchor::Playhead;
  seek_ratio_ = 0.0f;
  last_stopped_ratio_ = 0.0;
  stems_footer_status_.clear();

  // Reuse RAM decoded buffer if already loaded in PreviewPlayer!
  if (svc_.player && svc_.player->loaded_node_id() == node.id &&
      !svc_.player->raw_decoded().empty()) {
    stems_source_decoded_ = svc_.player->raw_decoded();
    stems_source_meta_ = svc_.player->metadata();
    stems_source_info_ = svc_.player->sample_info();
    stems_source_peaks_ = svc_.player->waveform();
    stems_decoding_ = false;
    sync_transport_from_sample(stems_source_meta_, stems_source_info_);
    update_stems_controls_ui();
    update_transport_labels();
#if CRATEBRIDGE_HAVE_LVGL
    if (stems_wave_panel_) lv_obj_invalidate(static_cast<lv_obj_t*>(stems_wave_panel_));
#endif
    return;
  }

  stems_decoding_ = true;
  stems_source_decoded_ = StereoFloatBuffer{};
  stems_source_meta_ = AudioMetadata{};
  stems_source_info_ = SampleMusicalInfo{};
  stems_source_peaks_.clear();
  update_stems_controls_ui();

  enqueue_worker_task([this, src, node]() {
    std::error_code ec;
    auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    fs::path tmp = fs::temp_directory_path(ec) /
                   ("cb_stem_dec_" + std::to_string(stamp) + ".tmp");
    if (ec || !src->read_to_file(node, tmp.string(), node.size).ok()) {
      fs::remove(tmp, ec);
      post_ui_update([this, node]() {
        if (stems_node_.id != node.id) return;
        stems_decoding_ = false;
        stems_footer_status_ = "Failed to read sample";
        update_stems_controls_ui();
      });
      return;
    }
    std::ifstream ifs(tmp, std::ios::binary);
    std::vector<std::uint8_t> raw((std::istreambuf_iterator<char>(ifs)),
                                  std::istreambuf_iterator<char>());
    ifs.close();
    fs::remove(tmp, ec);

    AudioMetadata meta{};
    auto dec = AudioDecoder::decode(raw, &meta);
    if (!dec.ok()) {
      post_ui_update([this, node, msg = dec.error.message]() {
        if (stems_node_.id != node.id) return;
        stems_decoding_ = false;
        stems_footer_status_ = "Decode failed: " + msg;
        update_stems_controls_ui();
      });
      return;
    }
    SampleMusicalInfo sinfo = BpmKeyAnalyzer::analyze(node.name, meta, dec.value);
    auto peaks = compute_waveform_peaks(dec.value, 512);
    post_ui_update([this, node, meta, sinfo,
                    buf = std::move(dec.value), peaks = std::move(peaks)]() mutable {
      if (stems_node_.id != node.id) return;
      stems_decoding_ = false;
      stems_source_decoded_ = std::move(buf);
      stems_source_meta_ = meta;
      stems_source_info_ = sinfo;
      stems_source_peaks_ = std::move(peaks);
      sync_transport_from_sample(stems_source_meta_, stems_source_info_);
      update_stems_controls_ui();
      update_transport_labels();
#if CRATEBRIDGE_HAVE_LVGL
      if (stems_wave_panel_) lv_obj_invalidate(static_cast<lv_obj_t*>(stems_wave_panel_));
#endif
    });
  });
}

void AppUi::rebuild_stems_algo_dropdown() {
  if (stems_catalog_specs_.empty()) {
    ModelCatalog best = StemModelManager::load_best_cached_catalog();
    stems_runtime_spec_ = std::move(best.runtime);
    stems_catalog_specs_ = std::move(best.models);
  }
  const auto drives = LocalSource::discover_drives();
  stems_runtime_status_ = StemModelManager::scan_runtime(stems_runtime_spec_, drives);
  stems_model_catalog_ = StemModelManager::scan_models(
      stems_catalog_specs_, drives, stems_runtime_spec_);
  stems_algo_ids_.clear();
  std::string opts;
  int sel_idx = 0;
  int opt_idx = 0;
  for (const auto& ms : stems_model_catalog_) {
    if (ms.spec.backend == StemBackendKind::Onnx && (!ms.compatible || !ms.installed)) continue;
    if (opt_idx > 0) opts += "\n";
    opts += ms.spec.display_name;
    stems_algo_ids_.push_back(ms.spec.id);
    if (ms.spec.id == state_.settings.stems_algorithm) {
      sel_idx = opt_idx;
    }
    ++opt_idx;
  }
#if CRATEBRIDGE_HAVE_LVGL
  if (stems_algo_dd_) {
    lv_obj_t* dd = static_cast<lv_obj_t*>(stems_algo_dd_);
    lv_dropdown_set_options(dd, opts.c_str());
    lv_dropdown_set_selected(dd, static_cast<std::uint32_t>(sel_idx));
  }
#else
  (void)sel_idx;
#endif
}

void AppUi::update_stems_controls_ui() {
#if CRATEBRIDGE_HAVE_LVGL
  if (stems_source_badge_) {
    lv_label_set_text(static_cast<lv_obj_t*>(stems_source_badge_),
                      stems_has_sample_ ? stems_badge_label_.c_str() : "");
  }
  if (stems_sample_label_) {
    lv_label_set_text(static_cast<lv_obj_t*>(stems_sample_label_),
                      stems_has_sample_ ? stems_node_.name.c_str() : "Select a sample");
  }
  if (stems_quality_btn_) {
    const bool hq = (state_.settings.stems_quality == "hq");
    lv_obj_t* qb = static_cast<lv_obj_t*>(stems_quality_btn_);
    lv_obj_set_style_bg_color(qb, lv_color_hex(hq ? kColAccent : kColBtn), 0);
    lv_obj_set_style_bg_grad_dir(qb, LV_GRAD_DIR_NONE, 0);
    lv_obj_set_style_border_color(qb, lv_color_hex(hq ? 0xFB486E : kColBorder), 0);
    if (stems_quality_btn_label_) {
      lv_label_set_text(static_cast<lv_obj_t*>(stems_quality_btn_label_),
                        hq ? "Quality: HQ" : "Quality: Fast");
    }
  }
  if (stems_prog_bar_) {
    const bool busy = stems_decoding_ || stems_separating_ || stems_baking_;
    lv_obj_set_hidden(static_cast<lv_obj_t*>(stems_prog_bar_), !busy);
    if (busy) {
      int pct = static_cast<int>(std::clamp(stems_progress_, 0.0f, 1.0f) * 100.0f + 0.5f);
      lv_bar_set_value(static_cast<lv_obj_t*>(stems_prog_bar_), pct, LV_ANIM_OFF);
    }
  }
  if (stems_prog_lbl_) {
    std::string ptxt;
    if (stems_decoding_) ptxt = "Decoding...";
    else if (stems_separating_ || stems_baking_) ptxt = stems_progress_stage_;
    else if (stems_has_sample_ && stems_source_meta_.duration_sec > 0.0) {
      double s_sec = static_cast<double>(stems_start_ratio_) * stems_source_meta_.duration_sec;
      double e_sec = static_cast<double>(stems_end_ratio_) * stems_source_meta_.duration_sec;
      ptxt = format_time_msd(s_sec) + " - " + format_time_msd(e_sec);
    }
    lv_label_set_text(static_cast<lv_obj_t*>(stems_prog_lbl_), ptxt.c_str());
  }
  if (stems_cancel_btn_) {
    lv_obj_set_hidden(static_cast<lv_obj_t*>(stems_cancel_btn_), !stems_separating_);
  }
  if (stems_sep_btn_) {
    const bool can_sep = stems_has_sample_ && !stems_decoding_ && !stems_separating_ &&
                         !stems_source_decoded_.empty();
    lv_obj_t* sb = static_cast<lv_obj_t*>(stems_sep_btn_);
    lv_obj_set_disabled(sb, !can_sep);
    lv_obj_set_style_opa(sb, can_sep ? LV_OPA_COVER : LV_OPA_40, 0);
    if (stems_sep_btn_label_) {
      lv_label_set_text(static_cast<lv_obj_t*>(stems_sep_btn_label_),
                        stems_need_reseparate_ ? "Re-separate" : "Separate");
    }
  }
  if (stems_footer_status_lbl_) {
    std::string ftxt = stems_footer_status_;
    if (ftxt.empty() && !stems_outputs_.empty()) {
      int active_cnt = 0;
      for (const auto& s : stems_outputs_) {
        if (!s.discarded) ++active_cnt;
      }
      ftxt = std::to_string(active_cnt) + (active_cnt == 1 ? " stem ready" : " stems ready");
    }
    lv_label_set_text(static_cast<lv_obj_t*>(stems_footer_status_lbl_), ftxt.c_str());
  }
  if (stems_save_all_btn_) {
    bool any = false;
    for (const auto& s : stems_outputs_) {
      if (!s.discarded && !s.saved) {
        any = true;
        break;
      }
    }
    lv_obj_t* b = static_cast<lv_obj_t*>(stems_save_all_btn_);
    lv_obj_set_disabled(b, !any);
    lv_obj_set_style_opa(b, any ? LV_OPA_COVER : LV_OPA_40, 0);
  }
#endif
}

void AppUi::start_stems_separation(bool bypass_long_guard) {
  if (!stems_has_sample_ || stems_decoding_ || stems_separating_ ||
      stems_source_decoded_.empty()) {
    return;
  }
  const StemModelStatus* chosen = nullptr;
  for (const auto& ms : stems_model_catalog_) {
    if (ms.spec.id == state_.settings.stems_algorithm) {
      chosen = &ms;
      break;
    }
  }
  if (!chosen && !stems_model_catalog_.empty()) chosen = &stems_model_catalog_.front();
  if (!chosen) return;

  if (chosen->spec.backend == StemBackendKind::Onnx) {
    if (!chosen->installed) {
      stems_footer_status_ = chosen->spec.filename + " not installed";
      update_stems_controls_ui();
      show_stems_models_modal();
      return;
    }
    std::string ort_err;
    if (!onnx_runtime_available(nullptr, &ort_err)) {
      if (!stems_runtime_status_.installed) {
        if (stems_runtime_spec_.files.empty()) {
          ModelCatalog best = StemModelManager::load_best_cached_catalog();
          stems_runtime_spec_ = std::move(best.runtime);
          if (stems_catalog_specs_.empty()) stems_catalog_specs_ = std::move(best.models);
        }
        stems_runtime_status_ = StemModelManager::scan_runtime(
            stems_runtime_spec_, LocalSource::discover_drives());
      }
      if (!stems_runtime_status_.installed) {
        stems_footer_status_ = "Downloading ONNX Runtime...";
        model_dl_status_ = "Downloading ONNX Runtime...";
        update_stems_controls_ui();
        show_stems_models_modal();
        if (!stems_runtime_status_.spec.files.empty()) {
          start_stems_model_download(stems_runtime_status_.spec.id);
        }
        return;
      }
      std::string err_msg = ort_err.empty()
                                ? "ONNX Runtime (libonnxruntime.so) missing; download it from Models."
                                : ("ONNX Runtime load error: " + ort_err);
      Logger::instance().log(LogLevel::Warn, "stems", err_msg);
      stems_footer_status_ = err_msg;
      model_dl_status_ = err_msg;
      update_stems_controls_ui();
      show_stems_models_modal();
      return;
    }
  }

  double trim_sec = (stems_end_ratio_ - stems_start_ratio_) * stems_source_meta_.duration_sec;
  if (!bypass_long_guard && trim_sec > 60.0) {
#if CRATEBRIDGE_HAVE_LVGL
    if (modal_stems_confirm_) {
      show_stems_confirm_modal("Trim selection exceeds 60 s. Separate anyway?",
                               "Separate", StemsGuardAction::RerunSeparate, true);
      return;
    }
#endif
  }
  if (!bypass_long_guard && stems_has_unsaved_outputs()) {
    if (!confirm_unsaved_stems_before(StemsGuardAction::RerunSeparate,
                                      [this]() { start_stems_separation(true); })) {
      return;
    }
  }

  if (stem_worker_thread_.joinable()) {
    stems_cancel_requested_.store(true);
    stem_worker_thread_.join();
  }
  clear_stems_outputs();
  stems_cancel_requested_.store(false);
  stems_separating_ = true;
  stems_progress_ = 0.0f;
  stems_progress_stage_ = "Starting...";
  stems_footer_status_.clear();
  update_stems_controls_ui();

  StereoFloatBuffer src_copy = stems_source_decoded_;
  float s_r = stems_start_ratio_;
  float e_r = stems_end_ratio_;
  StemModelSpec spec_copy = chosen->spec;
  std::string mpath_copy = chosen->installed_path;
  StemBakeSettings bake_cfg;
  bake_cfg.warp = state_.settings.warp;
  bake_cfg.manual_pitch_semitones = static_cast<double>(pitch_override_semitones_);
  bake_cfg.source_info = stems_source_info_;
  OnnxStemOptions onnx_opts;
  onnx_opts.quality = (state_.settings.stems_quality == "hq") ? "hq" : "fast";
  onnx_opts.threads = std::clamp(state_.settings.stems_onnx_threads, 1, 4);
  std::string tmp_root = StemPipeline::choose_temp_root();
  std::string expected_node_id = stems_node_.id;

  stem_worker_thread_ = std::thread([this, src_copy = std::move(src_copy), s_r, e_r,
                                     spec_copy, mpath_copy, bake_cfg, onnx_opts, tmp_root,
                                     expected_node_id]() {
    auto last_prog_push = std::chrono::steady_clock::now();
    auto prog_cb = [&](float p, const std::string& stg) -> bool {
      if (stems_cancel_requested_.load()) return false;
      auto now = std::chrono::steady_clock::now();
      if (p >= 0.99f ||
          std::chrono::duration_cast<std::chrono::milliseconds>(now - last_prog_push).count() >= 50) {
        last_prog_push = now;
        post_ui_update([this, p, stg]() {
          stems_progress_ = p;
          stems_progress_stage_ = stg;
          update_stems_controls_ui();
        });
      }
      return !stems_cancel_requested_.load();
    };

    auto res = StemPipeline::run_separation(src_copy, s_r, e_r, spec_copy, mpath_copy,
                                            bake_cfg, tmp_root, prog_cb, onnx_opts);
    if (!res.ok()) {
      Logger::instance().log(LogLevel::Warn, "stems",
                             "Separation failed [" + spec_copy.id + "]: " + res.error.message);
    }
    post_ui_update([this, expected_node_id, res = std::move(res)]() mutable {
      stems_separating_ = false;
      if (stems_node_.id != expected_node_id) {
        if (res.ok()) StemPipeline::cleanup_session_dir(res.value.session_dir);
        return;
      }
      if (!res.ok()) {
        stems_footer_status_ = res.error.message;
        update_stems_controls_ui();
        return;
      }
      stems_session_dir_ = std::move(res.value.session_dir);
      stems_outputs_ = std::move(res.value.stems);
      stems_selected_idx_ = -1;
      ensure_valid_selected_stem();
      stems_need_reseparate_ = false;
      stems_footer_status_.clear();
      rebuild_stems_output_list();
      update_stems_controls_ui();
    });
  });
}

void AppUi::cancel_stems_separation() {
  stems_cancel_requested_.store(true);
  stems_footer_status_ = "Cancelling separation...";
  update_stems_controls_ui();
}

void AppUi::schedule_stems_rebake() {
  if (stems_outputs_.empty() || stems_separating_) return;
  stems_rebake_pending_ = true;
  stems_rebake_due_ms_ = ui_clock_ms_ + 250u;
}

void AppUi::start_stems_rebake_worker() {
  if (stems_outputs_.empty() || stems_separating_ || stems_worker_running_.load()) return;
  if (stem_worker_thread_.joinable()) {
    stem_worker_thread_.join();
  }
  stems_cancel_requested_.store(false);
  stems_worker_running_.store(true);
  stems_baking_ = true;
  stems_progress_ = 0.0f;
  stems_progress_stage_ = "Baking Warp...";
  update_stems_controls_ui();

  std::vector<StagedStem> work = stems_outputs_;
  StemBakeSettings bake_cfg;
  bake_cfg.warp = state_.settings.warp;
  bake_cfg.manual_pitch_semitones = static_cast<double>(pitch_override_semitones_);
  bake_cfg.source_info = stems_source_info_;
  std::string expected_sess = stems_session_dir_;

  stem_worker_thread_ = std::thread([this, work = std::move(work), bake_cfg, expected_sess]() mutable {
    Error err = StemPipeline::rebake_staged(work, bake_cfg, [&](float p, const std::string& stg) {
      if (stems_cancel_requested_.load()) return false;
      post_ui_update([this, p, stg]() {
        stems_progress_ = p;
        stems_progress_stage_ = stg;
        update_stems_controls_ui();
      });
      return true;
    });
    stems_worker_running_.store(false);
    post_ui_update([this, err, expected_sess, work = std::move(work)]() mutable {
      stems_baking_ = false;
      if (stems_session_dir_ != expected_sess) return;
      if (!err.ok()) {
        if (err.code != ErrorCode::Cancelled) {
          stems_footer_status_ = err.message;
        }
        update_stems_controls_ui();
        return;
      }
      stems_outputs_ = std::move(work);
      rebuild_stems_output_list();
      update_stems_controls_ui();
    });
  });
}

void AppUi::rebuild_stems_output_list() {
#if CRATEBRIDGE_HAVE_LVGL
  stems_row_widgets_.clear();
  stems_wf_widgets_.clear();
  if (!stems_output_list_) return;
  lv_obj_t* list = static_cast<lv_obj_t*>(stems_output_list_);
  const int saved_y = std::max(0, static_cast<int>(lv_obj_get_scroll_y(list)));
  lv_obj_clean(list);
  ensure_valid_selected_stem();

  for (std::size_t i = 0; i < stems_outputs_.size(); ++i) {
    const StagedStem& st = stems_outputs_[i];
    const bool playing_this = (svc_.player && (svc_.player->is_playing() || playback_starting_) &&
                               !stems_source_solo_ && stems_playing_stem_id_ == st.id);
    const bool selected = (!st.discarded && static_cast<int>(i) == stems_selected_idx_);

    lv_obj_t* row = lv_obj_create(list);
    lv_obj_set_size(row, 1018, 68);
    lv_obj_set_style_bg_color(row, lv_color_hex(selected ? kColSelBg : kColCard), 0);
    lv_obj_set_style_border_width(row, selected ? 2 : 1, 0);
    lv_obj_set_style_border_color(
        row, lv_color_hex(selected ? kColAccentHi : (playing_this ? kColAccent : kColBorder)), 0);
    lv_obj_set_style_radius(row, 5, 0);
    lv_obj_set_style_pad_hor(row, 10, 0);
    lv_obj_set_style_pad_ver(row, 6, 0);
    lv_obj_set_style_opa(row, st.discarded ? LV_OPA_50 : LV_OPA_COVER, 0);
    lv_obj_set_scrollable(row, false);
    lv_obj_set_user_data(row, reinterpret_cast<void*>(static_cast<std::uintptr_t>(i)));
    lv_obj_add_event_cb(row, [](lv_event_t* e) {
      auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
      std::size_t idx = static_cast<std::size_t>(
          reinterpret_cast<std::uintptr_t>(lv_obj_get_user_data(static_cast<lv_obj_t*>(lv_event_get_target(e)))));
      if (self) self->select_stem_row(static_cast<int>(idx), true);
    }, LV_EVENT_CLICKED, this);
    stems_row_widgets_.push_back(row);

    lv_obj_t* lbl = make_lbl(row, st.label.c_str(), kColText);
    lv_obj_set_style_text_font(lbl, &lv_font_montserrat_16, 0);
    lv_obj_set_size(lbl, 114, 22);
    lv_obj_align(lbl, LV_ALIGN_LEFT_MID, 0, st.saved ? -8 : 0);

    if (st.saved) {
      lv_obj_t* sv_badge = make_lbl(row, "Saved", kColPlayBorder);
      lv_obj_set_style_text_font(sv_badge, &lv_font_montserrat_14, 0);
      lv_obj_align(sv_badge, LV_ALIGN_LEFT_MID, 0, 12);
    }

    // Mini waveform with per-stem zoom window & S/E trim markers
    lv_obj_t* wf = lv_obj_create(row);
    lv_obj_set_size(wf, 480, 48);
    lv_obj_align(wf, LV_ALIGN_LEFT_MID, 122, 0);
    lv_obj_set_style_bg_color(wf, lv_color_hex(0x0E0F12), 0);
    lv_obj_set_style_bg_opa(wf, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(wf, 1, 0);
    lv_obj_set_style_border_color(wf, lv_color_hex(kColBorder), 0);
    lv_obj_set_style_radius(wf, 3, 0);
    lv_obj_set_style_pad_all(wf, 0, 0);
    lv_obj_set_scrollable(wf, false);
    lv_obj_set_gesture_bubble(wf, true);
    lv_obj_set_scroll_chain_ver(wf, true);
    lv_obj_set_user_data(wf, reinterpret_cast<void*>(static_cast<std::uintptr_t>(i)));
    lv_obj_add_event_cb(wf, [](lv_event_t* e) {
      auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
      auto* wobj = static_cast<lv_obj_t*>(lv_event_get_target(e));
      lv_layer_t* layer = lv_event_get_layer(e);
      if (!self || !wobj || !layer) return;
      std::size_t idx = static_cast<std::size_t>(
          reinterpret_cast<std::uintptr_t>(lv_obj_get_user_data(wobj)));
      if (idx >= self->stems_outputs_.size()) return;
      const StagedStem& item = self->stems_outputs_[idx];
      lv_area_t area;
      lv_obj_get_coords(wobj, &area);
      const int x0 = area.x1 + 2;
      const int x1 = area.x2 - 2;
      const int w = x1 - x0;
      const int h = area.y2 - area.y1 - 4;
      if (w <= 4 || h <= 4) return;
      const int mid_y = area.y1 + 2 + h / 2;
      const float vs = std::clamp(item.view_start, 0.0f, 0.99f);
      const float ve = std::clamp(item.view_end, vs + 0.005f, 1.0f);
      const float vspan = ve - vs;

      lv_draw_fill_dsc_t fd;
      lv_draw_fill_dsc_init(&fd);
      draw_waveform_bars(layer, item.peaks, x0, x1, mid_y, h / 2,
                         vs, ve, kColAccent, LV_OPA_COVER, 260, false);

      auto ratio_to_x = [&](float r) -> int {
        return x0 + static_cast<int>(std::llround(((r - vs) / vspan) * static_cast<float>(w)));
      };
      const int sx = ratio_to_x(item.start_ratio);
      const int ex = ratio_to_x(item.end_ratio);
      fd.color = lv_color_hex(0x050507);
      fd.opa = LV_OPA_60;
      if (sx > x0) {
        lv_area_t ls{x0, area.y1 + 2, std::min(x1, sx), area.y2 - 2};
        lv_draw_fill(layer, &fd, &ls);
      }
      if (ex < x1) {
        lv_area_t rs{std::max(x0, ex), area.y1 + 2, x1, area.y2 - 2};
        lv_draw_fill(layer, &fd, &rs);
      }

      if (self->stems_has_sample_) {
        float sr = item.playhead_ratio;
        if (!self->stems_source_solo_ && self->stems_playing_stem_id_ == item.id &&
            self->svc_.player && self->svc_.player->is_playing()) {
          sr = static_cast<float>(std::clamp(self->svc_.player->position_ratio(), 0.0, 1.0));
        }
        int px = ratio_to_x(sr);
        if (px >= x0 && px <= x1) {
          fd.color = lv_color_hex(kColText);
          fd.opa = LV_OPA_COVER;
          lv_area_t ph{px, area.y1 + 2, std::min(x1, px + 2), area.y2 - 2};
          lv_draw_fill(layer, &fd, &ph);
        }
      }

      auto draw_marker = [&](int mx, std::uint32_t col, const char* letter) {
        if (mx < x0 - 2 || mx > x1 + 2) return;
        int cx = std::clamp(mx, x0, x1);
        fd.color = lv_color_hex(col);
        fd.opa = LV_OPA_COVER;
        lv_area_t line_r{std::max(x0, cx - 1), area.y1 + 2, std::min(x1, cx + 1), area.y2 - 2};
        lv_draw_fill(layer, &fd, &line_r);
        lv_area_t badge_r{std::clamp(cx - 8, x0, x1 - 16), area.y1 + 2,
                          std::clamp(cx + 8, x0 + 16, x1), area.y1 + 18};
        lv_draw_fill(layer, &fd, &badge_r);
        lv_draw_label_dsc_t ld;
        lv_draw_label_dsc_init(&ld);
        ld.color = lv_color_hex(0x0B0B0C);
        ld.font = &lv_font_montserrat_14;
        ld.align = LV_TEXT_ALIGN_CENTER;
        ld.text = letter;
        lv_area_t ta{badge_r.x1, badge_r.y1, badge_r.x2, badge_r.y2};
        lv_draw_label(layer, &ld, &ta);
      };
      draw_marker(sx, kColPlayBorder, "S");
      draw_marker(ex, kColAccentHi, "E");
    }, LV_EVENT_DRAW_MAIN, this);

    auto stem_wf_touch_cb = [](lv_event_t* e) {
      auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
      auto* wobj = static_cast<lv_obj_t*>(lv_event_get_target(e));
      if (!self || !wobj) return;
      std::size_t idx = static_cast<std::size_t>(
          reinterpret_cast<std::uintptr_t>(lv_obj_get_user_data(wobj)));
      if (idx >= self->stems_outputs_.size()) return;
      auto& st = self->stems_outputs_[idx];
      lv_indev_t* indev = lv_indev_active();
      if (!indev) return;
      lv_point_t pt{};
      lv_indev_get_point(indev, &pt);
      lv_area_t area;
      lv_obj_get_coords(wobj, &area);
      const int x0 = area.x1 + 2;
      const int w = area.x2 - area.x1 - 4;
      if (w <= 4) return;
      const float vs = std::clamp(st.view_start, 0.0f, 0.99f);
      const float ve = std::clamp(st.view_end, vs + 0.005f, 1.0f);
      const float vspan = ve - vs;
      auto x_to_stem_ratio = [&](int x) -> float {
        float t = std::clamp(static_cast<float>(x - x0) / static_cast<float>(w), 0.0f, 1.0f);
        return std::clamp(vs + t * vspan, 0.0f, 1.0f);
      };
      auto ratio_to_x = [&](float r) -> int {
        return x0 + static_cast<int>(std::llround(((r - vs) / vspan) * static_cast<float>(w)));
      };
      const double dur = st.baked_meta.duration_sec;
      const float min_span = (dur > 0.05) ? std::max(0.005f, static_cast<float>(0.05 / dur)) : 0.005f;
      const lv_event_code_t code = lv_event_get_code(e);
      if (code == LV_EVENT_PRESSED) {
        self->select_stem_row(static_cast<int>(idx), true);
        const int sx = ratio_to_x(st.start_ratio);
        const int ex = ratio_to_x(st.end_ratio);
        const int hit = AppUi::hit_test_trim_marker(pt.x, sx, ex, 18);
        self->stems_row_wf_idx_ = static_cast<int>(idx);
        self->stems_row_drag_mode_ = hit;
        self->stems_row_press_x_ = pt.x;
        self->stems_row_press_y_ = pt.y;
        self->stems_row_drag_decided_ = (hit != 0);
        self->stems_row_is_seek_ = (hit != 0);
        lv_obj_set_scroll_chain_ver(wobj, hit == 0);
        return;
      }
      if (self->stems_row_wf_idx_ != static_cast<int>(idx)) return;
      if (self->stems_row_drag_mode_ == 1 || self->stems_row_drag_mode_ == 2) {
        const float r = x_to_stem_ratio(pt.x);
        if (self->stems_row_drag_mode_ == 1) {
          const float prev = st.start_ratio;
          st.start_ratio = std::clamp(r, 0.0f, std::max(0.0f, st.end_ratio - min_span));
          st.zoom_anchor = StemsZoomAnchor::StartMarker;
          if (st.start_ratio != prev) st.saved = false;
        } else {
          const float prev = st.end_ratio;
          st.end_ratio = std::clamp(r, std::min(1.0f, st.start_ratio + min_span), 1.0f);
          st.zoom_anchor = StemsZoomAnchor::EndMarker;
          if (st.end_ratio != prev) st.saved = false;
        }
        st.playhead_ratio = std::clamp(st.playhead_ratio, st.start_ratio, st.end_ratio);
        if (!self->stems_source_solo_ && self->stems_playing_stem_id_ == st.id && self->svc_.player) {
          self->svc_.player->set_playback_region_ratios(st.start_ratio, st.end_ratio);
        }
        self->invalidate_stem_row_waveform(idx);
        if (code == LV_EVENT_RELEASED) {
          lv_obj_set_scroll_chain_ver(wobj, true);
          self->stems_row_wf_idx_ = -1;
          self->stems_row_drag_mode_ = 0;
          self->stems_row_drag_decided_ = false;
          self->stems_row_is_seek_ = false;
          self->update_stems_controls_ui();
          if (self->qlink_overlay_visible_) self->update_qlink_overlay();
        }
        return;
      }
      const int dx = pt.x - self->stems_row_press_x_;
      const int dy = pt.y - self->stems_row_press_y_;
      if (code == LV_EVENT_PRESSING) {
        if (!self->stems_row_drag_decided_) {
          if (std::abs(dy) > 10 && std::abs(dy) > std::abs(dx)) {
            self->stems_row_drag_decided_ = true;
            self->stems_row_is_seek_ = false;
            lv_obj_set_scroll_chain_ver(wobj, true);
            return;
          }
          if (std::abs(dx) > 10 && std::abs(dx) > std::abs(dy)) {
            self->stems_row_drag_decided_ = true;
            self->stems_row_is_seek_ = true;
            lv_obj_set_scroll_chain_ver(wobj, false);
          }
        }
        if (self->stems_row_is_seek_) {
          self->apply_stem_waveform_seek(idx, x_to_stem_ratio(pt.x));
        }
        return;
      }
      if (code == LV_EVENT_RELEASED) {
        lv_obj_set_scroll_chain_ver(wobj, true);
        if ((!self->stems_row_drag_decided_ && std::abs(dx) <= 10 && std::abs(dy) <= 10) ||
            self->stems_row_is_seek_) {
          self->apply_stem_waveform_seek(idx, x_to_stem_ratio(pt.x));
        }
        self->stems_row_wf_idx_ = -1;
        self->stems_row_drag_mode_ = 0;
        self->stems_row_drag_decided_ = false;
        self->stems_row_is_seek_ = false;
      }
    };
    lv_obj_add_event_cb(wf, stem_wf_touch_cb, LV_EVENT_PRESSED, this);
    lv_obj_add_event_cb(wf, stem_wf_touch_cb, LV_EVENT_PRESSING, this);
    lv_obj_add_event_cb(wf, stem_wf_touch_cb, LV_EVENT_RELEASED, this);

    stems_wf_widgets_.push_back(wf);

    lv_obj_t* pbtn = make_btn(row, playing_this ? "Stop" : "Play", 96, 48,
                              playing_this ? kColAccent : kColPlay, [](lv_event_t* e) {
      auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
      std::size_t idx = static_cast<std::size_t>(
          reinterpret_cast<std::uintptr_t>(lv_obj_get_user_data(static_cast<lv_obj_t*>(lv_event_get_target(e)))));
      if (self) self->play_stop_stem_solo(idx);
    }, this);
    lv_obj_set_user_data(pbtn, reinterpret_cast<void*>(static_cast<std::uintptr_t>(i)));
    lv_obj_set_ext_click_area(pbtn, 8);
    lv_obj_set_scroll_chain_ver(pbtn, false);
    lv_obj_set_scroll_chain_hor(pbtn, false);
    lv_obj_align(pbtn, LV_ALIGN_RIGHT_MID, -252, 0);

    lv_obj_t* sbtn = make_btn(row, "Save", 92, 44, kColBtn, [](lv_event_t* e) {
      auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
      std::size_t idx = static_cast<std::size_t>(
          reinterpret_cast<std::uintptr_t>(lv_obj_get_user_data(static_cast<lv_obj_t*>(lv_event_get_target(e)))));
      if (!self || idx >= self->stems_outputs_.size()) return;
      self->stems_save_target_idx_ = idx;
      self->copy_dest_purpose_ = CopyDestPurpose::StemsSaveSingle;
      self->show_copy_dest_modal();
    }, this);
    lv_obj_set_user_data(sbtn, reinterpret_cast<void*>(static_cast<std::uintptr_t>(i)));
    lv_obj_set_scroll_chain_ver(sbtn, false);
    lv_obj_set_scroll_chain_hor(sbtn, false);
    lv_obj_align(sbtn, LV_ALIGN_RIGHT_MID, -150, 0);

    lv_obj_t* dbtn = make_btn(row, st.discarded ? "Restore" : "Discard", 110, 44,
                              st.discarded ? kColPanel : kColDanger, [](lv_event_t* e) {
      auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
      std::size_t idx = static_cast<std::size_t>(
          reinterpret_cast<std::uintptr_t>(lv_obj_get_user_data(static_cast<lv_obj_t*>(lv_event_get_target(e)))));
      if (self) self->toggle_stem_discard(idx);
    }, this);
    lv_obj_set_user_data(dbtn, reinterpret_cast<void*>(static_cast<std::uintptr_t>(i)));
    lv_obj_set_scroll_chain_ver(dbtn, false);
    lv_obj_set_scroll_chain_hor(dbtn, false);
    lv_obj_align(dbtn, LV_ALIGN_RIGHT_MID, -30, 0);
  }
  lv_obj_update_layout(list);
  lv_obj_scroll_to_y(list, saved_y, LV_ANIM_OFF);
#endif
}

void AppUi::play_stop_stem_solo(std::size_t idx) {
  if (!svc_.player || idx >= stems_outputs_.size()) return;
  select_stem_row(static_cast<int>(idx), true);
  const std::string target_id = stems_outputs_[idx].id;
  if (!stems_source_solo_ && stems_playing_stem_id_ == target_id &&
      (svc_.player->is_playing() || preview_loading_ || playback_starting_)) {
    trigger_stop_action();
    return;
  }

  stop_audio_playback();
  preview_loading_ = false;
  stems_source_solo_ = false;
  stems_playing_stem_id_ = target_id;
  loaded_waveform_node_id_ = "__stem:" + target_id;
  const auto& st = stems_outputs_[idx];
  (void)svc_.player->load_memory_buffer(loaded_waveform_node_id_,
                                        st.baked,
                                        stems_source_info_, WarpSettings{}, 0.0);
  svc_.player->set_playback_region_ratios(st.start_ratio, st.end_ratio);
  svc_.player->set_loop(state_.settings.preview_loop);
  svc_.player->set_volume(preview_volume_);
  double start_r = static_cast<double>(std::clamp(st.playhead_ratio, st.start_ratio, st.end_ratio));
  if (start_r >= static_cast<double>(st.end_ratio) - 1e-4) start_r = st.start_ratio;
  start_audio_playback(start_r);
  update_transport_labels();
  rebuild_stems_output_list();
}

void AppUi::export_stem_single_to_dest(std::size_t idx, bool is_local,
                                       const std::string& dest_id,
                                       const std::string& dest_label,
                                       const std::string& dest_subpath,
                                       const std::string& custom_filename) {
  if (idx >= stems_outputs_.size()) return;
  auto trimmed = trim_stem_for_export(stems_outputs_[idx]);
  if (!trimmed.ok()) {
    stems_footer_status_ = "Save failed: " + trimmed.error.message;
    update_stems_controls_ui();
    return;
  }
  const std::string base = fs::path(stems_node_.name).stem().string();
  const std::string stem_lbl = stems_outputs_[idx].label;
  StereoFloatBuffer buf = std::move(trimmed.value);
  std::string sess = stems_session_dir_;

  if (is_local) {
    enqueue_worker_task([this, idx, sess, buf = std::move(buf), base, stem_lbl,
                         custom_filename, dest_id, dest_label]() {
      std::string fname = custom_filename.empty()
                              ? compute_unique_stem_filename(dest_id, base, stem_lbl)
                              : compute_unique_wav_filename(
                                    dest_id, normalize_custom_wav_filename(
                                                 custom_filename, base + "_" + stem_lbl));
      std::string final_p = (fs::path(dest_id) / fname).string();
      Error err = write_wav_24bit_pcm_atomic(final_p, buf);
      post_ui_update([this, idx, sess, err, fname, final_p, dest_label]() {
        if (stems_session_dir_ != sess || idx >= stems_outputs_.size()) return;
        if (!err.ok()) {
          stems_footer_status_ = "Save failed: " + err.message;
        } else {
          stems_outputs_[idx].saved = true;
          stems_outputs_[idx].last_saved_path = final_p;
          stems_footer_status_ = "Saved " + fname + " -> " + dest_label;
        }
        rebuild_stems_output_list();
        update_stems_controls_ui();
      });
    });
    return;
  }

  auto mit = mounted_sources_.find(dest_id);
  if (mit == mounted_sources_.end() || !mit->second) return;
  std::shared_ptr<RemoteSource> dst_src = mit->second;
  enqueue_worker_task([this, idx, sess, buf = std::move(buf), base, stem_lbl,
                       custom_filename, dst_src, dest_label, dest_subpath]() {
    std::string sub = clean_subpath(dest_subpath);
    auto lr = dst_src->list(Node{sub, sub, "", NodeKind::Directory}, ListOptions{false, 0, 2000});
    std::vector<std::string> existing;
    if (lr.ok()) {
      for (const auto& e : lr.value.entries) existing.push_back(e.name);
    }
    std::string fname = custom_filename.empty()
                            ? compute_unique_stem_filename_from_set(existing, base, stem_lbl)
                            : compute_unique_wav_filename_from_set(
                                  existing, normalize_custom_wav_filename(
                                                custom_filename, base + "_" + stem_lbl));
    std::error_code ec;
    fs::path tmp = fs::temp_directory_path(ec) / ("cb_stems_up_" + fname);
    Error err = write_wav_24bit_pcm_atomic(tmp.string(), buf);
    if (err.ok()) {
      err = dst_src->upload_from_file(Node{sub, sub, "", NodeKind::Directory}, fname, tmp.string(), false);
    }
    fs::remove(tmp, ec);
    post_ui_update([this, idx, sess, err, fname, dest_label]() {
      if (stems_session_dir_ != sess || idx >= stems_outputs_.size()) return;
      if (!err.ok()) {
        stems_footer_status_ = "Upload failed: " + err.message;
      } else {
        stems_outputs_[idx].saved = true;
        stems_outputs_[idx].last_saved_path = fname;
        stems_footer_status_ = "Saved " + fname + " -> " + dest_label;
      }
      rebuild_stems_output_list();
      update_stems_controls_ui();
    });
  });
}

void AppUi::export_stems_all_to_dest(bool is_local,
                                     const std::string& dest_id,
                                     const std::string& dest_label,
                                     const std::string& dest_subpath) {
  std::vector<std::size_t> targets;
  for (std::size_t i = 0; i < stems_outputs_.size(); ++i) {
    if (!stems_outputs_[i].discarded && !stems_outputs_[i].saved) {
      targets.push_back(i);
    }
  }
  for (std::size_t idx : targets) {
    export_stem_single_to_dest(idx, is_local, dest_id, dest_label, dest_subpath);
  }
}

void AppUi::show_stems_models_modal() {
#if CRATEBRIDGE_HAVE_LVGL
  if (!modal_stems_models_) return;
  if (stems_catalog_specs_.empty()) {
    ModelCatalog best = StemModelManager::load_best_cached_catalog();
    stems_runtime_spec_ = std::move(best.runtime);
    stems_catalog_specs_ = std::move(best.models);
  }
  const auto drives = LocalSource::discover_drives();
  stems_runtime_status_ = StemModelManager::scan_runtime(stems_runtime_spec_, drives);
  stems_model_catalog_ = StemModelManager::scan_models(
      stems_catalog_specs_, drives, stems_runtime_spec_);
  rebuild_stems_models_modal();
  lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_stems_models_), false);
  lv_obj_move_foreground(static_cast<lv_obj_t*>(modal_stems_models_));
  refresh_stems_manifest_async(true);
#endif
}

void AppUi::refresh_stems_manifest_async(bool silent_if_offline) {
  if (manifest_fetch_active_.load()) return;
  if (manifest_fetch_thread_.joinable()) manifest_fetch_thread_.join();
  manifest_fetch_cancel_.store(false);
  manifest_fetch_active_.store(true);
  if (!silent_if_offline) {
    model_dl_status_ = "Checking model catalog...";
    rebuild_stems_models_modal();
  }
  manifest_fetch_thread_ = std::thread([this, silent_if_offline]() {
    std::string remote_json;
    Error ferr = StemModelManager::fetch_remote_manifest_json(remote_json, 7);
    Result<ModelCatalog> parsed = Result<ModelCatalog>::failure(ferr);
    if (ferr.ok()) {
      parsed = StemModelManager::parse_manifest_json(remote_json);
      if (parsed.ok()) {
        (void)StemModelManager::save_manifest_cache(remote_json);
      }
    }
    post_ui_update([this, silent_if_offline, parsed = std::move(parsed)]() mutable {
      manifest_fetch_active_.store(false);
      if (manifest_fetch_cancel_.load()) return;
      if (parsed.ok()) {
        stems_runtime_spec_ = std::move(parsed.value.runtime);
        stems_catalog_specs_ = std::move(parsed.value.models);
        if (!silent_if_offline) model_dl_status_ = "Catalog up to date";
        rebuild_stems_algo_dropdown();
        rebuild_stems_models_modal();
      } else if (!silent_if_offline) {
        model_dl_status_ = "Offline: using cached catalog";
        rebuild_stems_models_modal();
      }
    });
  });
}

void AppUi::hide_stems_models_modal() {
#if CRATEBRIDGE_HAVE_LVGL
  if (modal_stems_models_) lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_stems_models_), true);
#endif
}

void AppUi::rebuild_stems_models_modal() {
#if CRATEBRIDGE_HAVE_LVGL
  if (!modal_stems_models_list_) return;
  lv_obj_t* list = static_cast<lv_obj_t*>(modal_stems_models_list_);
  lv_obj_clean(list);

  std::string ort_diag_err;
  const bool ort_ok = onnx_runtime_available(nullptr, &ort_diag_err);
  if (stems_runtime_status_.installed && !ort_ok && !ort_diag_err.empty() &&
      model_dl_status_.empty()) {
    model_dl_status_ = "Runtime load error: " + ort_diag_err;
  }

  auto append_row = [&](const StemModelStatus& ms, bool is_runtime_row) {
    const bool dl_this = model_dl_active_.load() && model_dl_active_id_ == ms.spec.id;
    const bool rt_ready_elsewhere = is_runtime_row && !ms.installed && ort_ok;
    lv_obj_t* row = lv_obj_create(list);
    lv_obj_set_size(row, 666, 56);
    lv_obj_set_style_bg_color(row, lv_color_hex(kColCard), 0);
    lv_obj_set_style_border_width(row, 1, 0);
    lv_obj_set_style_border_color(row, lv_color_hex(kColBorder), 0);
    lv_obj_set_style_radius(row, 4, 0);
    lv_obj_set_style_pad_hor(row, 10, 0);
    lv_obj_set_scrollable(row, false);

    lv_obj_t* title = make_lbl(row, ms.spec.display_name.c_str(), kColText);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_16, 0);
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 0, 6);

    std::string state_txt;
    std::uint32_t meta_col = kColMuted;
    if (!ms.compatible) {
      state_txt = "Requires newer CrateBridge";
      meta_col = kColWarn;
    } else if (ms.installed && ms.update_available) {
      state_txt = "Installed (" + format_size(ms.disk_bytes) + ") | Update ready";
      meta_col = kColWarn;
    } else if (ms.installed || rt_ready_elsewhere) {
      state_txt = "Installed" + (ms.installed ? (" (" + format_size(ms.disk_bytes) + ")") : std::string{});
      meta_col = kColPlayBorder;
    } else {
      state_txt = "~" + format_size(ms.spec.approx_bytes);
    }
    std::string meta = ms.spec.stems_summary + " | " + state_txt;
    lv_obj_t* ml = make_lbl(row, meta.c_str(), meta_col);
    lv_obj_set_style_text_font(ml, &lv_font_montserrat_14, 0);
    lv_obj_align(ml, LV_ALIGN_BOTTOM_LEFT, 0, -6);

    auto attach_id_cb = [](lv_obj_t* btn, const std::string& id_str) {
      lv_obj_set_user_data(btn, new std::string(id_str));
      lv_obj_add_event_cb(btn, [](lv_event_t* ev) {
        delete static_cast<std::string*>(
            lv_obj_get_user_data(static_cast<lv_obj_t*>(lv_event_get_target(ev))));
      }, LV_EVENT_DELETE, nullptr);
    };

    if (!ms.compatible) {
      lv_obj_t* ub = make_btn(row, "Update app", 118, 36, kColBorder, nullptr, nullptr);
      lv_obj_set_disabled(ub, true);
      lv_obj_align(ub, LV_ALIGN_RIGHT_MID, 0, 0);
    } else if (dl_this) {
      lv_obj_t* cb = make_btn(row, "Cancel", 112, 36, kColDanger, [](lv_event_t* e) {
        static_cast<AppUi*>(lv_event_get_user_data(e))->cancel_stems_model_download();
      }, this);
      lv_obj_align(cb, LV_ALIGN_RIGHT_MID, 0, 0);
    } else if (ms.installed) {
      auto make_del = [&](int w, int xoff) {
        lv_obj_t* db = make_btn(row, "Delete", w, 36, kColDanger, [](lv_event_t* e) {
          auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
          auto* idp = static_cast<std::string*>(
              lv_obj_get_user_data(static_cast<lv_obj_t*>(lv_event_get_target(e))));
          if (!self || !idp) return;
          StemModelSpec del_spec;
          bool found = false;
          if (*idp == self->stems_runtime_status_.spec.id) {
            del_spec = self->stems_runtime_status_.spec;
            found = true;
          } else {
            for (const auto& cm : self->stems_model_catalog_) {
              if (cm.spec.id == *idp) {
                del_spec = cm.spec;
                found = true;
                break;
              }
            }
          }
          if (found) {
            Error de = StemModelManager::delete_model(del_spec);
            self->model_dl_status_ = de.ok() ? ("Deleted " + del_spec.display_name) : de.message;
            self->rebuild_stems_algo_dropdown();
            self->rebuild_stems_models_modal();
          }
        }, this);
        attach_id_cb(db, ms.spec.id);
        lv_obj_align(db, LV_ALIGN_RIGHT_MID, xoff, 0);
      };
      if (ms.update_available) {
        lv_obj_t* ub = make_btn(row, "Update", 92, 36, kColAccent, [](lv_event_t* e) {
          auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
          auto* idp = static_cast<std::string*>(
              lv_obj_get_user_data(static_cast<lv_obj_t*>(lv_event_get_target(e))));
          if (self && idp) self->start_stems_model_download(*idp);
        }, this);
        attach_id_cb(ub, ms.spec.id);
        lv_obj_align(ub, LV_ALIGN_RIGHT_MID, -96, 0);
        make_del(90, 0);
      } else {
        make_del(112, 0);
      }
    } else if (!rt_ready_elsewhere) {
      lv_obj_t* gb = make_btn(row, "Download", 112, 36, kColAccent, [](lv_event_t* e) {
        auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
        auto* idp = static_cast<std::string*>(
            lv_obj_get_user_data(static_cast<lv_obj_t*>(lv_event_get_target(e))));
        if (self && idp) self->start_stems_model_download(*idp);
      }, this);
      attach_id_cb(gb, ms.spec.id);
      lv_obj_align(gb, LV_ALIGN_RIGHT_MID, 0, 0);
    }
  };

  if (!stems_runtime_status_.spec.files.empty()) {
    append_row(stems_runtime_status_, true);
  }
  for (const auto& ms : stems_model_catalog_) {
    if (ms.spec.backend != StemBackendKind::Onnx) continue;
    append_row(ms, false);
  }

  if (modal_stems_models_bar_) {
    const bool dl = model_dl_active_.load();
    lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_stems_models_bar_), !dl);
    lv_bar_set_value(static_cast<lv_obj_t*>(modal_stems_models_bar_),
                     static_cast<int>(std::clamp(model_dl_progress_, 0.0f, 1.0f) * 100.0f), LV_ANIM_OFF);
  }
  if (modal_stems_models_status_) {
    lv_label_set_text(static_cast<lv_obj_t*>(modal_stems_models_status_), model_dl_status_.c_str());
  }
#endif
}

void AppUi::start_stems_model_download(const std::string& model_id, bool skip_ram_warn) {
  if (model_dl_active_.load()) return;
  if (!skip_ram_warn && model_id == "htdemucs_ft") {
    std::uint64_t total_ram = 0;
    (void)read_available_ram_bytes(&total_ram);
    constexpr std::uint64_t kFourHalfGiB = 4831838208ull;
    if (total_ram > 0 && total_ram <= kFourHalfGiB) {
      stems_pending_dl_model_id_ = model_id;
      show_stems_confirm_modal(
          "HTDemucs Fine-Tuned may cause a reboot on 4 GB models if RAM runs out.",
          "Go Ahead", StemsGuardAction::None, false);
      return;
    }
  }
  if (stems_runtime_spec_.files.empty() || stems_catalog_specs_.empty()) {
    ModelCatalog best = StemModelManager::load_best_cached_catalog();
    if (stems_runtime_spec_.files.empty()) stems_runtime_spec_ = std::move(best.runtime);
    if (stems_catalog_specs_.empty()) stems_catalog_specs_ = std::move(best.models);
    const auto cur_drives = LocalSource::discover_drives();
    if (stems_runtime_status_.spec.files.empty()) {
      stems_runtime_status_ = StemModelManager::scan_runtime(stems_runtime_spec_, cur_drives);
    }
    if (stems_model_catalog_.empty()) {
      stems_model_catalog_ = StemModelManager::scan_models(
          stems_catalog_specs_, cur_drives, stems_runtime_spec_);
    }
  }
  const StemModelSpec* sp = nullptr;
  if (model_id == stems_runtime_status_.spec.id) {
    sp = &stems_runtime_status_.spec;
  } else {
    for (const auto& cm : stems_model_catalog_) {
      if (cm.spec.id == model_id) {
        sp = &cm.spec;
        break;
      }
    }
  }
  if (!sp) return;
  if (model_dl_thread_.joinable()) model_dl_thread_.join();

  const bool need_runtime =
      (sp->id != stems_runtime_status_.spec.id) &&
      (sp->backend == StemBackendKind::Onnx) &&
      !stems_runtime_status_.installed &&
      !stems_runtime_status_.spec.files.empty() &&
      !onnx_runtime_available(nullptr, nullptr);
  StemModelSpec rt_spec_copy = stems_runtime_status_.spec;

  model_dl_active_.store(true);
  model_dl_cancel_.store(false);
  model_dl_active_id_ = model_id;
  model_dl_progress_ = 0.0f;
  model_dl_status_ = "Downloading " +
                     (need_runtime ? rt_spec_copy.display_name : sp->display_name) + "...";
  rebuild_stems_models_modal();

  StemModelSpec spec_copy = *sp;
  auto drives = LocalSource::discover_drives();
  model_dl_thread_ = std::thread([this, spec_copy, rt_spec_copy, need_runtime, drives]() {
    auto make_prog = [&](const std::string& prefix) {
      return [this, prefix](std::uint64_t done, std::uint64_t total) {
        float p = (total > 0) ? static_cast<float>(done) / static_cast<float>(total) : 0.0f;
        post_ui_update([this, p, done, total, prefix]() {
          model_dl_progress_ = std::clamp(p, 0.0f, 1.0f);
          model_dl_status_ = prefix + format_size(done) +
                             (total > 0 ? (" / " + format_size(total)) : std::string{});
#if CRATEBRIDGE_HAVE_LVGL
          if (modal_stems_models_bar_) {
            lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_stems_models_bar_), false);
            lv_bar_set_value(static_cast<lv_obj_t*>(modal_stems_models_bar_),
                             static_cast<int>(model_dl_progress_ * 100.0f), LV_ANIM_OFF);
          }
          if (modal_stems_models_status_) {
            lv_label_set_text(static_cast<lv_obj_t*>(modal_stems_models_status_), model_dl_status_.c_str());
          }
#endif
        });
      };
    };

    Error err = Error::success();
    if (need_runtime) {
      std::string rt_out;
      err = StemModelManager::download_model(
          rt_spec_copy, drives, model_dl_cancel_,
          make_prog(rt_spec_copy.display_name + ": "), &rt_out);
      Logger::instance().log(
          err.ok() ? LogLevel::Info : LogLevel::Warn, "stems",
          err.ok() ? ("Installed " + rt_spec_copy.display_name + " -> " + rt_out)
                   : ("Runtime download failed: " + err.message));
    }

    std::string out_path;
    if (err.ok() && !model_dl_cancel_.load()) {
      err = StemModelManager::download_model(
          spec_copy, drives, model_dl_cancel_, make_prog(""), &out_path);
      Logger::instance().log(
          err.ok() ? LogLevel::Info : LogLevel::Warn, "stems",
          err.ok() ? ("Installed " + spec_copy.display_name + " -> " + out_path)
                   : ("Model download failed (" + spec_copy.display_name + "): " + err.message));
    }
    post_ui_update([this, err, spec_copy]() {
      model_dl_active_.store(false);
      model_dl_active_id_.clear();
      model_dl_status_ = err.ok() ? ("Installed " + spec_copy.display_name) : err.message;
      rebuild_stems_algo_dropdown();
      rebuild_stems_models_modal();
      update_stems_controls_ui();
    });
  });
}

void AppUi::cancel_stems_model_download() {
  model_dl_cancel_.store(true);
  model_dl_status_ = "Cancelling...";
  rebuild_stems_models_modal();
}

void AppUi::show_stems_picker_modal() {
#if CRATEBRIDGE_HAVE_LVGL
  if (!modal_stems_picker_) return;
  stems_pick_mode_ = StemsPickMode::RootList;
  stems_pick_folders_ = false;
  stems_pick_cur_dir_.clear();
  stems_pick_tag_key_.clear();
  stems_pick_tag_name_.clear();
  stems_pick_entries_.clear();
  stems_pick_return_mode_ = StemsPickMode::RootList;
  stems_pick_entry_dir_.clear();
  stems_pick_selected_id_.clear();
  stems_pick_last_tap_id_.clear();
  stems_pick_last_tap_ms_ = 0;
  stems_pick_gen_++;
  rebuild_stems_picker_contents();
  lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_stems_picker_), false);
  lv_obj_move_foreground(static_cast<lv_obj_t*>(modal_stems_picker_));
#endif
}

void AppUi::hide_stems_picker_modal() {
#if CRATEBRIDGE_HAVE_LVGL
  if (modal_stems_picker_) lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_stems_picker_), true);
#endif
}

void AppUi::open_stems_picker_resolved(bool is_loc,
                                       const std::string& lroot,
                                       const std::string& prof_id,
                                       const std::string& label,
                                       const Node& chosen) {
  if (is_loc) {
    auto ls = std::make_shared<LocalSource>(lroot, label);
    SourceProfile pr;
    pr.kind = SourceKind::Local;
    pr.share = lroot;
    if (!ls->connect(pr, {}).ok()) return;
    hide_stems_picker_modal();
    std::string skey = "local:" + lroot;
    confirm_unsaved_stems_before(
        StemsGuardAction::ChangeSample,
        [this, ls, skey, label, lroot, chosen]() {
          load_stems_source_node(ls, skey, label, true, std::string{}, lroot, chosen);
        });
    return;
  }

  auto mit = mounted_sources_.find(prof_id);
  if (mit != mounted_sources_.end() && mit->second &&
      mit->second->auth_state() == AuthState::Ready) {
    auto src_hold = mit->second;
    hide_stems_picker_modal();
    std::string skey = "smb:" + prof_id;
    confirm_unsaved_stems_before(
        StemsGuardAction::ChangeSample,
        [this, src_hold, skey, label, prof_id, chosen]() {
          load_stems_source_node(src_hold, skey, label, false, prof_id, std::string{}, chosen);
        });
    return;
  }

  auto pit = std::find_if(state_.settings.profiles.begin(), state_.settings.profiles.end(),
                          [&](const SourceProfile& sp) { return sp.id == prof_id; });
  if (pit == state_.settings.profiles.end() || !svc_.registry) return;
  SourceProfile sp = *pit;
  std::string pass = resolve_profile_password(sp, "");
  ConnectionCredentials creds{sp.username, pass, sp.guest};
  auto src_ptr = svc_.registry->create(sp.kind);
  if (!src_ptr) return;
  auto* raw_src = src_ptr.release();
#if CRATEBRIDGE_HAVE_LVGL
  if (modal_stems_picker_list_) {
    lv_obj_clean(static_cast<lv_obj_t*>(modal_stems_picker_list_));
    make_lbl(static_cast<lv_obj_t*>(modal_stems_picker_list_),
             ("Connecting " + label + "...").c_str(), kColMuted);
  }
#endif
  const std::uint64_t g = ++stems_pick_gen_;
  enqueue_worker_task([this, raw_src, sp, creds, label, chosen, g]() {
    Error cerr = raw_src->connect(sp, creds);
    post_ui_update([this, raw_src, sp, cerr, label, chosen, g]() {
      if (!cerr.ok()) {
        delete raw_src;
#if CRATEBRIDGE_HAVE_LVGL
        if (g == stems_pick_gen_ && modal_stems_picker_list_) {
          lv_obj_clean(static_cast<lv_obj_t*>(modal_stems_picker_list_));
          make_lbl(static_cast<lv_obj_t*>(modal_stems_picker_list_),
                   ("Connect failed: " + cerr.message).c_str(), kColAccent);
        }
#endif
        return;
      }
      auto src_hold = std::shared_ptr<RemoteSource>(raw_src);
      mounted_sources_[sp.id] = src_hold;
      state_.health.mark_profile_connected(sp.id);
      rebuild_sidebar_mounts();
      hide_stems_picker_modal();
      std::string skey = "smb:" + sp.id;
      confirm_unsaved_stems_before(
          StemsGuardAction::ChangeSample,
          [this, src_hold, skey, label, pid = sp.id, chosen]() {
            load_stems_source_node(src_hold, skey, label, false, pid, std::string{}, chosen);
          });
    });
  });
}

void AppUi::open_stems_picker_folder(bool is_local, const std::string& root_id,
                                     const std::string& label, const std::string& start_dir,
                                     StemsPickMode return_mode, const std::string& entry_dir) {
  stems_pick_mode_ = is_local ? StemsPickMode::LocalFolder : StemsPickMode::SmbFolder;
  stems_pick_folders_ = true;
  stems_pick_is_local_ = is_local;
  stems_pick_root_id_ = root_id;
  stems_pick_label_ = label;
  stems_pick_cur_dir_ = clean_subpath(start_dir);
  stems_pick_return_mode_ = return_mode;
  stems_pick_entry_dir_ = clean_subpath(entry_dir);
  stems_pick_selected_id_.clear();
  stems_pick_last_tap_id_.clear();
  stems_pick_last_tap_ms_ = 0;
  stems_pick_entries_.clear();
  const std::uint64_t g = ++stems_pick_gen_;
  const std::string cur = stems_pick_cur_dir_;
  const NodeKind lk = cur.empty() ? NodeKind::Root : NodeKind::Directory;

  if (is_local) {
    LocalSource ls(root_id, label);
    SourceProfile pr;
    pr.kind = SourceKind::Local;
    pr.share = root_id;
    if (ls.connect(pr, {}).ok()) {
      auto lr = ls.list(Node{cur, cur, "", lk}, ListOptions{false, 0, 500});
      if (lr.ok()) {
        stems_pick_entries_ = std::move(lr.value.entries);
        sort_browser_entries(stems_pick_entries_);
      }
    }
    rebuild_stems_picker_contents();
    return;
  }

  auto it = mounted_sources_.find(root_id);
  if (it != mounted_sources_.end() && it->second &&
      it->second->auth_state() == AuthState::Ready) {
    RemoteSource* rs = it->second.get();
    enqueue_worker_task([this, rs, cur, lk, g]() {
      auto lr = rs->list(Node{cur, cur, "", lk}, ListOptions{false, 0, 500});
      std::vector<Node> out;
      if (lr.ok()) {
        out = std::move(lr.value.entries);
        sort_browser_entries(out);
      }
      post_ui_update([this, g, out = std::move(out)]() mutable {
        if (g != stems_pick_gen_ || stems_pick_mode_ != StemsPickMode::SmbFolder) return;
        stems_pick_entries_ = std::move(out);
        rebuild_stems_picker_contents();
      });
    });
    return;
  }

  auto pit = std::find_if(state_.settings.profiles.begin(), state_.settings.profiles.end(),
                          [&](const SourceProfile& sp) { return sp.id == root_id; });
  if (pit == state_.settings.profiles.end() || !svc_.registry) {
    rebuild_stems_picker_contents();
    return;
  }
  SourceProfile sp = *pit;
  std::string pass = resolve_profile_password(sp, "");
  ConnectionCredentials creds{sp.username, pass, sp.guest};
  auto src_ptr = svc_.registry->create(sp.kind);
  if (!src_ptr) {
    rebuild_stems_picker_contents();
    return;
  }
  auto* raw_src = src_ptr.release();
#if CRATEBRIDGE_HAVE_LVGL
  if (modal_stems_picker_list_) {
    lv_obj_clean(static_cast<lv_obj_t*>(modal_stems_picker_list_));
    make_lbl(static_cast<lv_obj_t*>(modal_stems_picker_list_),
             ("Connecting " + label + "...").c_str(), kColMuted);
  }
#endif
  enqueue_worker_task([this, raw_src, sp, creds, cur, lk, g]() {
    Error cerr = raw_src->connect(sp, creds);
    if (!cerr.ok()) {
      delete raw_src;
      post_ui_update([this, g, msg = cerr.message]() {
        if (g != stems_pick_gen_ || stems_pick_mode_ != StemsPickMode::SmbFolder) return;
#if CRATEBRIDGE_HAVE_LVGL
        if (modal_stems_picker_list_) {
          lv_obj_clean(static_cast<lv_obj_t*>(modal_stems_picker_list_));
          make_lbl(static_cast<lv_obj_t*>(modal_stems_picker_list_),
                   ("Connect failed: " + msg).c_str(), kColAccent);
        }
#endif
      });
      return;
    }
    auto lr = raw_src->list(Node{cur, cur, "", lk}, ListOptions{false, 0, 500});
    std::vector<Node> out;
    if (lr.ok()) {
      out = std::move(lr.value.entries);
      sort_browser_entries(out);
    }
    post_ui_update([this, g, raw_src, sp, out = std::move(out)]() mutable {
      mounted_sources_[sp.id] = std::shared_ptr<RemoteSource>(raw_src);
      state_.health.mark_profile_connected(sp.id);
      rebuild_sidebar_mounts();
      if (g != stems_pick_gen_ || stems_pick_mode_ != StemsPickMode::SmbFolder) return;
      stems_pick_entries_ = std::move(out);
      rebuild_stems_picker_contents();
    });
  });
}

void AppUi::rebuild_stems_picker_contents() {
#if CRATEBRIDGE_HAVE_LVGL
  if (!modal_stems_picker_list_) return;
  lv_obj_t* list = static_cast<lv_obj_t*>(modal_stems_picker_list_);
  lv_obj_clean(list);
  const bool in_sub = (stems_pick_mode_ != StemsPickMode::RootList);
  stems_pick_folders_ = in_sub;
  if (modal_stems_picker_back_btn_) {
    lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_stems_picker_back_btn_), !in_sub);
  }
  if (modal_stems_picker_title_) {
    lv_label_set_text(static_cast<lv_obj_t*>(modal_stems_picker_title_),
                      (picker_filter_ == PickerFilter::JsonFilesOnly) ? "Import Settings"
                                                                       : "Select Sample");
  }
  if (modal_stems_picker_path_) {
    std::string ptxt = "Select source";
    if (stems_pick_mode_ == StemsPickMode::Favorites) ptxt = "Favorites";
    else if (stems_pick_mode_ == StemsPickMode::TagsFolders) ptxt = "Tags";
    else if (stems_pick_mode_ == StemsPickMode::TagSamples) ptxt = "Tag: " + stems_pick_tag_name_;
    else if (in_sub) {
      ptxt = stems_pick_label_ + (stems_pick_cur_dir_.empty() ? " /" : (" / " + stems_pick_cur_dir_));
    }
    lv_label_set_text(static_cast<lv_obj_t*>(modal_stems_picker_path_), ptxt.c_str());
  }

  auto make_picker_row = [&](const char* symbol, const std::string& text,
                             std::uint32_t icon_col, bool vector_star,
                             lv_event_cb_t cb, void* user_data) -> lv_obj_t* {
    lv_obj_t* b = make_side_icon_btn(list, vector_star ? "" : symbol, text.c_str(),
                                     700, 42, icon_col, cb, user_data);
    lv_obj_t* ic = lv_obj_get_child(b, 0);
    if (vector_star && ic) {
      lv_obj_set_size(ic, 20, 20);
      lv_obj_align(ic, LV_ALIGN_LEFT_MID, -2, 0);
      lv_obj_add_event_cb(ic, [](lv_event_t* ev) {
        lv_obj_t* o = static_cast<lv_obj_t*>(lv_event_get_target(ev));
        lv_layer_t* layer = lv_event_get_layer(ev);
        if (!o || !layer) return;
        lv_area_t a{};
        lv_obj_get_coords(o, &a);
        draw_vector_star(layer, a, true, kColAccent);
      }, LV_EVENT_DRAW_MAIN, nullptr);
    }
    return b;
  };

  if (stems_pick_mode_ == StemsPickMode::RootList) {
    if (picker_filter_ == PickerFilter::AudioSamples) {
      // 1. Favorites entry
      {
        std::string fav_disp = "Favorites (" + std::to_string(state_.settings.favorites.size()) + ")";
        make_picker_row("", fav_disp, kColAccent, true, [](lv_event_t* e) {
        auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
        if (!self) return;
        self->stems_pick_mode_ = StemsPickMode::Favorites;
        self->stems_pick_gen_++;
        self->rebuild_stems_picker_contents();
      }, this);
    }

    // 2. Tags entry
    {
      std::size_t tag_cnt = 0;
      if (state_.tags_mutex) {
        std::lock_guard<std::mutex> lock(*state_.tags_mutex);
        tag_cnt = state_.tags.list_all_tags().size();
      } else {
        tag_cnt = state_.tags.list_all_tags().size();
      }
      std::string tag_disp = "Tags (" + std::to_string(tag_cnt) + ")";
      make_picker_row("#", tag_disp, kColAccent, false, [](lv_event_t* e) {
        auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
        if (!self) return;
        self->stems_pick_mode_ = StemsPickMode::TagsFolders;
        self->stems_pick_gen_++;
        self->rebuild_stems_picker_contents();
      }, this);
    }
    }

    struct PickSrc { bool is_local; std::string root_id; std::string label; };
    auto add_src = [&](const char* icon_sym, const std::string& disp,
                       std::uint32_t icon_col, bool loc,
                       const std::string& rid, const std::string& lbl) {
      lv_obj_t* b = make_picker_row(icon_sym, disp, icon_col, false, [](lv_event_t* e) {
        auto* self = static_cast<AppUi*>(lv_event_get_user_data(e));
        auto* ps = static_cast<PickSrc*>(lv_obj_get_user_data(static_cast<lv_obj_t*>(lv_event_get_target(e))));
        if (!self || !ps) return;
        self->open_stems_picker_folder(ps->is_local, ps->root_id, ps->label, "");
      }, this);
      lv_obj_set_user_data(b, new PickSrc{loc, rid, lbl});
      lv_obj_add_event_cb(b, [](lv_event_t* e) {
        delete static_cast<PickSrc*>(lv_obj_get_user_data(static_cast<lv_obj_t*>(lv_event_get_target(e))));
      }, LV_EVENT_DELETE, nullptr);
    };
    for (const auto& d : discover_ui_drives()) {
      if (d.present) add_src(LV_SYMBOL_DRIVE, d.label, kColMuted, true, d.mount_path, d.label);
    }
    for (const auto& p : state_.settings.profiles) {
      const bool ready = (mounted_sources_.count(p.id) > 0);
      std::string lbl = format_profile_sidebar(p);
      add_src(LV_SYMBOL_HOME, lbl, ready ? kColAccent : kColMuted, false, p.id, lbl);
    }
    return;
  }

  if (stems_pick_mode_ == StemsPickMode::Favorites) {
    struct FavPick { bool is_loc; std::string lroot; std::string prof_id; std::string lbl; Node n; std::string tap_key; };
    int count = 0;
    auto drives = discover_ui_drives();
    for (const auto& f : state_.settings.favorites) {
      Node fn{f.node_id, f.name, "", f.is_dir ? NodeKind::Directory : NodeKind::File, 0};
      if (!f.is_dir && !is_audio_node(fn)) continue;
      std::string lbl;
      if (f.is_local) {
        bool found = false;
        for (const auto& d : drives) {
          if (d.present && d.mount_path == f.local_root) {
            lbl = d.label;
            found = true;
            break;
          }
        }
        if (!found) continue;
      } else {
        for (const auto& p : state_.settings.profiles) {
          if (p.id == f.profile_id) {
            lbl = format_profile_sidebar(p);
            break;
          }
        }
        if (lbl.empty()) lbl = "Share";
      }
      ++count;
      const std::string tap_key = f.is_dir
          ? (std::string(f.is_local ? "fl:" : "fs:") +
             (f.is_local ? f.local_root : f.profile_id) + "|" + clean_subpath(f.node_id))
          : std::string{};
      const bool is_sel = (f.is_dir && !tap_key.empty() && tap_key == stems_pick_selected_id_);
      std::string disp = f.name + "  [" + lbl + "]";
      lv_obj_t* b = make_picker_row(
          f.is_dir ? LV_SYMBOL_DIRECTORY : LV_SYMBOL_AUDIO, disp,
          f.is_dir ? kColFolder : kColAccent, false, [](lv_event_t* ev) {
        auto* self = static_cast<AppUi*>(lv_event_get_user_data(ev));
        auto* target = static_cast<lv_obj_t*>(lv_event_get_target(ev));
        auto* fp = static_cast<FavPick*>(lv_obj_get_user_data(target));
        if (!self || !fp) return;
        if (fp->n.kind == NodeKind::Directory) {
          if (!AppUi::evaluate_double_tap(fp->tap_key, self->stems_pick_last_tap_id_,
                                          self->stems_pick_last_tap_ms_, self->ui_clock_ms_, 500u)) {
            self->stems_pick_selected_id_ = fp->tap_key;
            select_modal_row(static_cast<lv_obj_t*>(self->modal_stems_picker_list_),
                             target, kColBtnHi, kColBtn);
            return;
          }
          std::string dir = clean_subpath(fp->n.id);
          self->open_stems_picker_folder(fp->is_loc, fp->is_loc ? fp->lroot : fp->prof_id,
                                         fp->lbl, dir, StemsPickMode::Favorites, dir);
          return;
        }
        self->open_stems_picker_resolved(fp->is_loc, fp->lroot, fp->prof_id, fp->lbl, fp->n);
      }, this);
      lv_obj_set_user_data(b, new FavPick{f.is_local, f.local_root, f.profile_id, lbl, fn, tap_key});
      set_modal_row_selected(b, is_sel, kColBtnHi, kColBtn);
      lv_obj_add_event_cb(b, [](lv_event_t* ev) {
        delete static_cast<FavPick*>(lv_obj_get_user_data(static_cast<lv_obj_t*>(lv_event_get_target(ev))));
      }, LV_EVENT_DELETE, nullptr);
    }
    if (count == 0) {
      make_lbl(list, "No favorited samples or folders.", kColMuted);
    }
    return;
  }

  if (stems_pick_mode_ == StemsPickMode::TagsFolders) {
    struct TagPick { std::string key; std::string name; };
    std::vector<TagSummary> all_tags;
    if (state_.tags_mutex) {
      std::lock_guard<std::mutex> lock(*state_.tags_mutex);
      all_tags = state_.tags.list_all_tags();
    } else {
      all_tags = state_.tags.list_all_tags();
    }
    if (all_tags.empty()) {
      make_lbl(list, "No tags created.", kColMuted);
      return;
    }
    for (const auto& ts : all_tags) {
      std::string disp = "#" + ts.name + " (" + std::to_string(ts.sample_count) + ")";
      lv_obj_t* b = make_picker_row("#", disp, kColAccent, false, [](lv_event_t* ev) {
        auto* self = static_cast<AppUi*>(lv_event_get_user_data(ev));
        auto* tp = static_cast<TagPick*>(lv_obj_get_user_data(static_cast<lv_obj_t*>(lv_event_get_target(ev))));
        if (!self || !tp) return;
        self->stems_pick_mode_ = StemsPickMode::TagSamples;
        self->stems_pick_tag_key_ = tp->key;
        self->stems_pick_tag_name_ = tp->name;
        self->stems_pick_gen_++;
        self->rebuild_stems_picker_contents();
      }, this);
      lv_obj_set_user_data(b, new TagPick{ts.key, ts.name});
      lv_obj_add_event_cb(b, [](lv_event_t* ev) {
        delete static_cast<TagPick*>(lv_obj_get_user_data(static_cast<lv_obj_t*>(lv_event_get_target(ev))));
      }, LV_EVENT_DELETE, nullptr);
    }
    return;
  }

  if (stems_pick_mode_ == StemsPickMode::TagSamples) {
    struct TagSamplePick { bool is_loc; std::string lroot; std::string prof_id; std::string lbl; Node n; std::string tap_key; };
    std::vector<TaggedSampleRef> refs;
    if (state_.tags_mutex) {
      std::lock_guard<std::mutex> lock(*state_.tags_mutex);
      refs = state_.tags.list_samples_for_tag(stems_pick_tag_key_);
    } else {
      refs = state_.tags.list_samples_for_tag(stems_pick_tag_key_);
    }
    int count = 0;
    auto drives = discover_ui_drives();
    for (const auto& r : refs) {
      Node tn{r.rel_path, r.name, "", r.is_dir ? NodeKind::Directory : NodeKind::File, 0};
      if (!r.is_dir && !is_audio_node(tn)) continue;
      bool is_loc = r.is_local;
      std::string lroot;
      std::string prof_id;
      std::string lbl;
      if (is_loc) {
        lroot = r.last_local_root;
        for (const auto& d : drives) {
          if ((!r.last_local_root.empty() && d.mount_path == r.last_local_root) ||
              (!r.drive_label.empty() && d.label == r.drive_label)) {
            lroot = d.mount_path;
            lbl = d.label;
            break;
          }
        }
        if (lroot.empty()) continue;
        if (lbl.empty()) lbl = r.drive_label.empty() ? "User" : r.drive_label;
      } else {
        for (const auto& p : state_.settings.profiles) {
          if (TagStore::make_smb_source_key(p.host, p.share) == r.source_key) {
            prof_id = p.id;
            lbl = format_profile_sidebar(p);
            break;
          }
        }
        if (prof_id.empty() && !r.share.empty()) {
          for (const auto& p : state_.settings.profiles) {
            if (lowercase_ascii(p.share) == lowercase_ascii(r.share)) {
              prof_id = p.id;
              lbl = format_profile_sidebar(p);
              break;
            }
          }
        }
        if (prof_id.empty()) continue;
      }
      ++count;
      const std::string tap_key = r.is_dir
          ? (std::string(is_loc ? "tl:" : "ts:") + (is_loc ? lroot : prof_id) + "|" +
             clean_subpath(r.rel_path))
          : std::string{};
      const bool is_sel = (r.is_dir && !tap_key.empty() && tap_key == stems_pick_selected_id_);
      std::string disp = r.name + "  [" + lbl + "]";
      lv_obj_t* b = make_picker_row(
          r.is_dir ? LV_SYMBOL_DIRECTORY : LV_SYMBOL_AUDIO, disp,
          r.is_dir ? kColFolder : kColAccent, false, [](lv_event_t* ev) {
        auto* self = static_cast<AppUi*>(lv_event_get_user_data(ev));
        auto* target = static_cast<lv_obj_t*>(lv_event_get_target(ev));
        auto* sp = static_cast<TagSamplePick*>(lv_obj_get_user_data(target));
        if (!self || !sp) return;
        if (sp->n.kind == NodeKind::Directory) {
          if (!AppUi::evaluate_double_tap(sp->tap_key, self->stems_pick_last_tap_id_,
                                          self->stems_pick_last_tap_ms_, self->ui_clock_ms_, 500u)) {
            self->stems_pick_selected_id_ = sp->tap_key;
            select_modal_row(static_cast<lv_obj_t*>(self->modal_stems_picker_list_),
                             target, kColBtnHi, kColBtn);
            return;
          }
          std::string dir = clean_subpath(sp->n.id);
          self->open_stems_picker_folder(sp->is_loc, sp->is_loc ? sp->lroot : sp->prof_id,
                                         sp->lbl, dir, StemsPickMode::TagSamples, dir);
          return;
        }
        self->open_stems_picker_resolved(sp->is_loc, sp->lroot, sp->prof_id, sp->lbl, sp->n);
      }, this);
      lv_obj_set_user_data(b, new TagSamplePick{is_loc, lroot, prof_id, lbl, tn, tap_key});
      set_modal_row_selected(b, is_sel, kColBtnHi, kColBtn);
      lv_obj_add_event_cb(b, [](lv_event_t* ev) {
        delete static_cast<TagSamplePick*>(lv_obj_get_user_data(static_cast<lv_obj_t*>(lv_event_get_target(ev))));
      }, LV_EVENT_DELETE, nullptr);
    }
    if (count == 0) {
      make_lbl(list, "No tagged items.", kColMuted);
    }
    return;
  }

  for (const auto& e : stems_pick_entries_) {
    const bool is_dir = (e.kind == NodeKind::Directory || e.kind == NodeKind::Root);
    const bool is_json = (!is_dir && lowercase_ascii(lowercase_extension(e.name)) == ".json");
    if (picker_filter_ == PickerFilter::JsonFilesOnly) {
      if (!is_dir && !is_json) continue;
    } else if (!is_dir && !is_audio_node(e)) {
      continue;
    }
    const std::string dir_key = is_dir ? clean_subpath(e.id) : std::string{};
    const bool is_sel = (is_dir && !dir_key.empty() && dir_key == stems_pick_selected_id_);
    const char* row_sym = is_dir ? LV_SYMBOL_DIRECTORY
                                 : (is_json ? LV_SYMBOL_FILE : LV_SYMBOL_AUDIO);
    lv_obj_t* b = make_picker_row(row_sym, e.name, is_dir ? kColFolder : kColAccent, false,
                                  [](lv_event_t* ev) {
      auto* self = static_cast<AppUi*>(lv_event_get_user_data(ev));
      auto* target = static_cast<lv_obj_t*>(lv_event_get_target(ev));
      auto* np = static_cast<Node*>(lv_obj_get_user_data(target));
      if (!self || !np) return;
      if (np->kind == NodeKind::Directory || np->kind == NodeKind::Root) {
        const std::string clean_id = clean_subpath(np->id);
        if (!AppUi::evaluate_double_tap(clean_id, self->stems_pick_last_tap_id_,
                                        self->stems_pick_last_tap_ms_, self->ui_clock_ms_, 500u)) {
          self->stems_pick_selected_id_ = clean_id;
          select_modal_row(static_cast<lv_obj_t*>(self->modal_stems_picker_list_),
                           target, kColBtnHi, kColBtn);
          return;
        }
        self->open_stems_picker_folder(self->stems_pick_is_local_, self->stems_pick_root_id_,
                                       self->stems_pick_label_, clean_id,
                                       self->stems_pick_return_mode_, self->stems_pick_entry_dir_);
        return;
      }

      Node chosen = *np;
      std::shared_ptr<RemoteSource> src_hold;
      std::string skey;
      if (self->stems_pick_is_local_) {
        auto ls = std::make_shared<LocalSource>(self->stems_pick_root_id_, self->stems_pick_label_);
        SourceProfile pr; pr.kind = SourceKind::Local; pr.share = self->stems_pick_root_id_;
        if (ls->connect(pr, {}).ok()) {
          src_hold = ls;
          skey = "local:" + self->stems_pick_root_id_;
        }
      } else {
        auto it = self->mounted_sources_.find(self->stems_pick_root_id_);
        if (it != self->mounted_sources_.end()) {
          src_hold = it->second;
          skey = "smb:" + self->stems_pick_root_id_;
        }
      }
      self->hide_stems_picker_modal();
      if (!src_hold) return;
      if (self->picker_filter_ == PickerFilter::JsonFilesOnly) {
        self->import_settings_from_node(src_hold, self->stems_pick_is_local_,
                                        self->stems_pick_root_id_,
                                        self->stems_pick_root_id_, chosen);
        return;
      }
      self->confirm_unsaved_stems_before(
          StemsGuardAction::ChangeSample,
          [self, src_hold, skey, chosen]() {
            self->load_stems_source_node(src_hold, skey, self->stems_pick_label_,
                                         self->stems_pick_is_local_,
                                         self->stems_pick_is_local_ ? std::string{} : self->stems_pick_root_id_,
                                         self->stems_pick_is_local_ ? self->stems_pick_root_id_ : std::string{},
                                         chosen);
          });
    }, this);
    lv_obj_set_user_data(b, new Node(e));
    set_modal_row_selected(b, is_sel, kColBtnHi, kColBtn);
    lv_obj_add_event_cb(b, [](lv_event_t* ev) {
      delete static_cast<Node*>(lv_obj_get_user_data(static_cast<lv_obj_t*>(lv_event_get_target(ev))));
    }, LV_EVENT_DELETE, nullptr);
  }
#endif
}

void AppUi::show_stems_confirm_modal(const std::string& msg, const std::string& ok_lbl,
                                     StemsGuardAction guard_act, bool is_long_warn) {
  stems_guard_action_ = guard_act;
  stems_confirm_is_long_warn_ = is_long_warn;
#if CRATEBRIDGE_HAVE_LVGL
  if (!modal_stems_confirm_) return;
  if (modal_stems_confirm_label_) {
    lv_label_set_text(static_cast<lv_obj_t*>(modal_stems_confirm_label_), msg.c_str());
  }
  if (modal_stems_confirm_ok_lbl_) {
    lv_label_set_text(static_cast<lv_obj_t*>(modal_stems_confirm_ok_lbl_), ok_lbl.c_str());
  }
  lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_stems_confirm_), false);
  lv_obj_move_foreground(static_cast<lv_obj_t*>(modal_stems_confirm_));
#endif
}

void AppUi::hide_stems_confirm_modal() {
  stems_guard_action_ = StemsGuardAction::None;
  stems_confirm_is_long_warn_ = false;
  stems_pending_dl_model_id_.clear();
  stems_pending_nav_ = nullptr;
#if CRATEBRIDGE_HAVE_LVGL
  if (modal_stems_confirm_) lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_stems_confirm_), true);
#endif
}

void AppUi::execute_stems_guard_continue() {
  const bool long_warn = stems_confirm_is_long_warn_;
  std::string dl_id = std::move(stems_pending_dl_model_id_);
  stems_pending_dl_model_id_.clear();
  auto pending = std::move(stems_pending_nav_);
  stems_pending_nav_ = nullptr;
  stems_guard_action_ = StemsGuardAction::None;
  stems_confirm_is_long_warn_ = false;
#if CRATEBRIDGE_HAVE_LVGL
  if (modal_stems_confirm_) lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_stems_confirm_), true);
#endif
  if (!dl_id.empty()) {
    start_stems_model_download(dl_id, true);
    return;
  }
  if (long_warn) {
    start_stems_separation(true);
    return;
  }
  clear_stems_outputs();
  if (pending) pending();
}

void AppUi::handle_control_event(const MappedEvent& ev) {
  const bool on_stems = (active_screen_ == UiScreen::Stems);
  const bool on_browse = (active_screen_ == UiScreen::Browse);
  const bool bank3 = (qlink_bank_ == QLinkBank::Bank3) && on_stems;
  const bool bank2 = (qlink_bank_ == QLinkBank::Bank2) && (on_stems || on_browse);
  float min_span = 0.005f;
  if (on_stems && stems_source_meta_.duration_sec > 0.05) {
    min_span = std::max(0.005f, static_cast<float>(0.05 / stems_source_meta_.duration_sec));
  } else if (on_browse && svc_.player && svc_.player->metadata().duration_sec > 0.05) {
    min_span = std::max(0.005f, static_cast<float>(0.05 / svc_.player->metadata().duration_sec));
  }
  const float view_span = std::max(
      min_span, on_stems ? (stems_view_end_ - stems_view_start_)
                         : (browse_view_end_ - browse_view_start_));

  switch (ev.action) {
    case ControlAction::ScrollList: {
      const int step = (ev.value >= 0) ? 1 : -1;
      if (is_copy_dest_modal_open()) {
        if (!is_virtual_keyboard_open()) move_copy_dest_focus(step);
        break;
      }
      if (active_screen_ == UiScreen::Stems) {
#if CRATEBRIDGE_HAVE_LVGL
        if (stems_output_list_) {
          lv_obj_t* list = static_cast<lv_obj_t*>(stems_output_list_);
          const int sy = std::max(0, static_cast<int>(lv_obj_get_scroll_y(list)));
          lv_obj_scroll_to_y(list, std::max(0, sy + step * 56), LV_ANIM_OFF);
        }
#else
        (void)step;
#endif
        break;
      }
      if (entries_.empty()) break;
      int next = std::clamp(selected_index_ + step, 0, static_cast<int>(entries_.size()) - 1);
      select_and_autoplay_row(next, false, true);
      break;
    }
    case ControlAction::MoveSelection: {
      if (is_copy_dest_modal_open()) {
        if (!is_virtual_keyboard_open()) move_copy_dest_focus(ev.value);
        break;
      }
      if (active_screen_ == UiScreen::Stems) {
#if CRATEBRIDGE_HAVE_LVGL
        if (stems_output_list_) {
          lv_obj_t* list = static_cast<lv_obj_t*>(stems_output_list_);
          const int sy = std::max(0, static_cast<int>(lv_obj_get_scroll_y(list)));
          lv_obj_scroll_to_y(list, std::max(0, sy + (ev.value >= 0 ? 56 : -56)), LV_ANIM_OFF);
        }
#endif
        break;
      }
      if (entries_.empty()) break;
      int next = std::clamp(selected_index_ + (ev.value >= 0 ? 1 : -1),
                            0, static_cast<int>(entries_.size()) - 1);
      select_and_autoplay_row(next, false, true);
      break;
    }
    case ControlAction::OpenOrSelect:
      if (is_copy_dest_modal_open()) {
        if (!is_virtual_keyboard_open()) activate_copy_dest_focus();
        break;
      }
      trigger_encoder_click();
      break;
    case ControlAction::StepFolder:
      if (is_copy_dest_modal_open()) break;
      if (ev.value < 0) navigate_up();
      else open_selected();
      break;
    case ControlAction::PlayStopAudition:
      trigger_preview_play_stop();
      break;
    case ControlAction::PlayAudition:
      trigger_play_action();
      break;
    case ControlAction::StopAudition:
      trigger_stop_action();
      break;
    case ControlAction::ToggleQLinkBank:
      toggle_qlink_bank();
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
          if (trim_save_pending_) trim_save_due_ms_ = ui_clock_ms_ + 250u;
        }
      }
      break;
    }
    case ControlAction::AdjustPreviewVol:
      if (bank3) {
        (void)adjust_selected_stem_zoom(ev.value);
        if (!qlink_overlay_visible_) set_qlink_overlay_visible(true);
        if (qlink_touched_mask_ == 0) qlink_hide_due_ms_ = ui_clock_ms_ + 2000u;
        qlink_overlay_dirty_ = true;
        break;
      }
      if (bank2) {
        if (on_stems) {
          float anchor = stems_start_ratio_;
          if (stems_zoom_anchor_ == StemsZoomAnchor::EndMarker) anchor = stems_end_ratio_;
          else if (stems_zoom_anchor_ == StemsZoomAnchor::Playhead) anchor = seek_ratio_;
          apply_stems_zoom_delta(stems_view_start_, stems_view_end_, anchor, 0.03125f, ev.value);
          stems_wave_dirty_ = true;
        } else {
          float anchor = browse_start_ratio_;
          if (browse_zoom_anchor_ == StemsZoomAnchor::EndMarker) anchor = browse_end_ratio_;
          else if (browse_zoom_anchor_ == StemsZoomAnchor::Playhead) anchor = seek_ratio_;
          apply_stems_zoom_delta(browse_view_start_, browse_view_end_, anchor, 0.03125f, ev.value);
          waveform_seek_dirty_ = true;
        }
        if (!qlink_overlay_visible_) set_qlink_overlay_visible(true);
        if (qlink_touched_mask_ == 0) qlink_hide_due_ms_ = ui_clock_ms_ + 2000u;
        qlink_overlay_dirty_ = true;
        break;
      }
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
      if (bank3) {
        (void)adjust_selected_stem_seek(ev.value);
        if (!qlink_overlay_visible_) set_qlink_overlay_visible(true);
        if (qlink_touched_mask_ == 0) qlink_hide_due_ms_ = ui_clock_ms_ + 2000u;
        qlink_overlay_dirty_ = true;
        break;
      }
      if (bank2) {
        if (on_stems) stems_zoom_anchor_ = StemsZoomAnchor::Playhead;
        else browse_zoom_anchor_ = StemsZoomAnchor::Playhead;
      }
      const bool stem_playing = (on_stems && !stems_source_solo_ && !stems_playing_stem_id_.empty());
      const bool src_loaded_or_solo =
          (!on_stems) ||
          (!stem_playing && stems_source_solo_ && svc_.player &&
           svc_.player->loaded_node_id() == "__stems_src__");
      const bool can_seed_live = (src_loaded_or_solo &&
                                  !pending_seek_apply_ &&
                                  ui_clock_ms_ >= last_seek_settle_until_ms_ &&
                                  svc_.player && svc_.player->is_playing() &&
                                  svc_.player->metadata().duration_sec > 0.0);
      const double live_ratio = can_seed_live ? svc_.player->position_ratio() : 0.0;
      apply_qlink_seek_delta(seek_ratio_, can_seed_live, live_ratio, ev.value, view_span);
      if (on_stems) {
        seek_ratio_ = std::clamp(seek_ratio_, stems_start_ratio_, stems_end_ratio_);
        ensure_ratio_visible_in_view(stems_view_start_, stems_view_end_, seek_ratio_, true);
        stems_wave_dirty_ = true;
      } else if (on_browse) {
        seek_ratio_ = std::clamp(seek_ratio_, browse_start_ratio_, browse_end_ratio_);
        ensure_ratio_visible_in_view(browse_view_start_, browse_view_end_, seek_ratio_, true);
        waveform_seek_dirty_ = true;
      }
      last_stopped_ratio_ = static_cast<double>(seek_ratio_);
      if (!stem_playing) {
        pending_seek_ratio_ = seek_ratio_;
        pending_seek_apply_ = true;
      }
      if (!on_stems) waveform_seek_dirty_ = true;
      if (!qlink_overlay_visible_) set_qlink_overlay_visible(true);
      if (qlink_touched_mask_ == 0) qlink_hide_due_ms_ = ui_clock_ms_ + 2000u;
      qlink_overlay_dirty_ = true;
      break;
    }
    case ControlAction::AdjustTargetBpm:
      if (bank3) {
        if (adjust_selected_stem_start(ev.value)) stems_controls_dirty_ = true;
        if (!qlink_overlay_visible_) set_qlink_overlay_visible(true);
        if (qlink_touched_mask_ == 0) qlink_hide_due_ms_ = ui_clock_ms_ + 2000u;
        qlink_overlay_dirty_ = true;
        break;
      }
      if (bank2) {
        if (on_stems) {
          apply_stems_start_delta(stems_start_ratio_, stems_end_ratio_, min_span, view_span, ev.value);
          stems_zoom_anchor_ = StemsZoomAnchor::StartMarker;
          seek_ratio_ = std::clamp(seek_ratio_, stems_start_ratio_, stems_end_ratio_);
          ensure_ratio_visible_in_view(stems_view_start_, stems_view_end_, stems_start_ratio_, true);
          if (stems_source_solo_ && svc_.player) {
            svc_.player->set_playback_region_ratios(stems_start_ratio_, stems_end_ratio_);
          }
          if (!stems_outputs_.empty()) stems_need_reseparate_ = true;
          stems_controls_dirty_ = true;
          stems_wave_dirty_ = true;
        } else {
          apply_stems_start_delta(browse_start_ratio_, browse_end_ratio_, min_span, view_span, ev.value);
          browse_zoom_anchor_ = StemsZoomAnchor::StartMarker;
          seek_ratio_ = std::clamp(seek_ratio_, browse_start_ratio_, browse_end_ratio_);
          ensure_ratio_visible_in_view(browse_view_start_, browse_view_end_, browse_start_ratio_, true);
          last_stopped_ratio_ = static_cast<double>(seek_ratio_);
          if (svc_.player) {
            svc_.player->set_playback_region_ratios(browse_start_ratio_, browse_end_ratio_);
          }
          save_trim_for_selected_entry(false);
          if (qlink_touched_mask_ != 0 && trim_save_pending_) {
            trim_save_due_ms_ = ui_clock_ms_ + 700u;
          }
          if (last_ui_save_enabled_ != 1 ||
              (browse_start_ratio_ <= 0.002f && browse_end_ratio_ >= 0.998f)) {
            if ((is_browser_save_enabled() ? 1 : 0) != last_ui_save_enabled_) {
              transport_ui_dirty_ = true;
            }
          }
          waveform_seek_dirty_ = true;
        }
        if (!qlink_overlay_visible_) set_qlink_overlay_visible(true);
        if (qlink_touched_mask_ == 0) qlink_hide_due_ms_ = ui_clock_ms_ + 2000u;
        qlink_overlay_dirty_ = true;
        break;
      }
      if (!state_.settings.warp.bpm_warp_enabled) break;
      apply_qlink_bpm_delta(state_.settings.warp.target_bpm, ev.value);
      if (svc_.player && (!on_stems || stems_source_solo_)) {
        svc_.player->set_live_warp(state_.settings.warp,
                                   static_cast<double>(pitch_override_semitones_));
      }
      if (on_stems && !stems_outputs_.empty()) {
        stems_rebake_pending_ = true;
        stems_rebake_due_ms_ = ui_clock_ms_ + 250u;
      }
      if (!qlink_overlay_visible_) set_qlink_overlay_visible(true);
      if (qlink_touched_mask_ == 0) qlink_hide_due_ms_ = ui_clock_ms_ + 2000u;
      transport_ui_dirty_ = true;
      qlink_overlay_dirty_ = true;
      break;
    case ControlAction::AdjustPitchSemi:
      if (bank3) {
        if (adjust_selected_stem_end(ev.value)) stems_controls_dirty_ = true;
        if (!qlink_overlay_visible_) set_qlink_overlay_visible(true);
        if (qlink_touched_mask_ == 0) qlink_hide_due_ms_ = ui_clock_ms_ + 2000u;
        qlink_overlay_dirty_ = true;
        break;
      }
      if (bank2) {
        if (on_stems) {
          apply_stems_end_delta(stems_start_ratio_, stems_end_ratio_, min_span, view_span, ev.value);
          stems_zoom_anchor_ = StemsZoomAnchor::EndMarker;
          seek_ratio_ = std::clamp(seek_ratio_, stems_start_ratio_, stems_end_ratio_);
          ensure_ratio_visible_in_view(stems_view_start_, stems_view_end_, stems_end_ratio_, true);
          if (stems_source_solo_ && svc_.player) {
            svc_.player->set_playback_region_ratios(stems_start_ratio_, stems_end_ratio_);
          }
          if (!stems_outputs_.empty()) stems_need_reseparate_ = true;
          stems_controls_dirty_ = true;
          stems_wave_dirty_ = true;
        } else {
          apply_stems_end_delta(browse_start_ratio_, browse_end_ratio_, min_span, view_span, ev.value);
          browse_zoom_anchor_ = StemsZoomAnchor::EndMarker;
          seek_ratio_ = std::clamp(seek_ratio_, browse_start_ratio_, browse_end_ratio_);
          ensure_ratio_visible_in_view(browse_view_start_, browse_view_end_, browse_end_ratio_, true);
          last_stopped_ratio_ = static_cast<double>(seek_ratio_);
          if (svc_.player) {
            svc_.player->set_playback_region_ratios(browse_start_ratio_, browse_end_ratio_);
          }
          save_trim_for_selected_entry(false);
          if (qlink_touched_mask_ != 0 && trim_save_pending_) {
            trim_save_due_ms_ = ui_clock_ms_ + 700u;
          }
          if (last_ui_save_enabled_ != 1 ||
              (browse_start_ratio_ <= 0.002f && browse_end_ratio_ >= 0.998f)) {
            if ((is_browser_save_enabled() ? 1 : 0) != last_ui_save_enabled_) {
              transport_ui_dirty_ = true;
            }
          }
          waveform_seek_dirty_ = true;
        }
        if (!qlink_overlay_visible_) set_qlink_overlay_visible(true);
        if (qlink_touched_mask_ == 0) qlink_hide_due_ms_ = ui_clock_ms_ + 2000u;
        qlink_overlay_dirty_ = true;
        break;
      }
      if (!state_.settings.warp.bpm_warp_enabled) break;
      {
        const int prev_pitch = pitch_override_semitones_;
        apply_qlink_pitch_delta(qlink_pitch_accum_, pitch_override_semitones_, ev.value);
        if (pitch_override_semitones_ != prev_pitch) {
          if (svc_.player && (!on_stems || stems_source_solo_)) {
            svc_.player->set_live_warp(state_.settings.warp,
                                       static_cast<double>(pitch_override_semitones_));
          }
          if (on_stems && !stems_outputs_.empty()) {
            stems_rebake_pending_ = true;
            stems_rebake_due_ms_ = ui_clock_ms_ + 250u;
          }
          transport_ui_dirty_ = true;
          qlink_overlay_dirty_ = true;
        }
      }
      if (!qlink_overlay_visible_) set_qlink_overlay_visible(true);
      if (qlink_touched_mask_ == 0) qlink_hide_due_ms_ = ui_clock_ms_ + 2000u;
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

void AppUi::stop_update_thread() {
  update_cancel_.store(true);
  if (update_worker_thread_.joinable()) {
    update_worker_thread_.join();
  }
}

void AppUi::update_settings_ui() {
#if CRATEBRIDGE_HAVE_LVGL
  if (settings_ver_label_) {
    std::string vtxt = "Version: v" + AppUpdater::current_version();
    lv_label_set_text(static_cast<lv_obj_t*>(settings_ver_label_), vtxt.c_str());
  }
  if (settings_status_label_) {
    std::string st = update_status_text_;
    if (update_reboot_mpc_req_ && st.find("Restart MPC") == std::string::npos) {
      st += " (Restart MPC required)";
    }
    lv_label_set_text(static_cast<lv_obj_t*>(settings_status_label_), st.c_str());
    std::uint32_t col = update_reboot_mpc_req_ || update_rolled_back_
                            ? kColWarn
                            : (update_staged_ready_ || update_available_ ? kColPlayBorder : kColMuted);
    lv_obj_set_style_text_color(static_cast<lv_obj_t*>(settings_status_label_),
                                lv_color_hex(col), 0);
  }
  if (settings_prog_bar_) {
    lv_obj_set_hidden(static_cast<lv_obj_t*>(settings_prog_bar_), !update_downloading_);
    int pct = static_cast<int>(std::clamp(update_dl_progress_, 0.0f, 1.0f) * 100.0f);
    lv_bar_set_value(static_cast<lv_obj_t*>(settings_prog_bar_), pct, LV_ANIM_OFF);
  }
  if (settings_check_btn_) {
    bool dis = update_busy_.load();
    lv_obj_set_disabled(static_cast<lv_obj_t*>(settings_check_btn_), dis);
    lv_obj_set_style_opa(static_cast<lv_obj_t*>(settings_check_btn_),
                         dis ? LV_OPA_40 : LV_OPA_COVER, 0);
  }
  if (settings_apply_btn_) {
    bool show_apply = (update_staged_ready_ || update_available_) && !update_downloading_;
    lv_obj_set_hidden(static_cast<lv_obj_t*>(settings_apply_btn_), !show_apply);
    if (settings_apply_btn_label_) {
      lv_label_set_text(static_cast<lv_obj_t*>(settings_apply_btn_label_),
                        update_staged_ready_ ? "Restart to Apply" : "Update Now");
    }
  }
  if (side_settings_badge_) {
    const bool show_dot = update_available_ || update_staged_ready_ || update_reboot_mpc_req_;
    lv_obj_set_hidden(static_cast<lv_obj_t*>(side_settings_badge_), !show_dot);
  }
#endif
}

bool AppUi::sync_reboot_mpc_marker(const std::string& marker_path,
                                   const std::string& shim_ready_path) {
  std::error_code ec;
  if (!fs::is_regular_file(marker_path, ec)) return false;

  auto parse_pid_field = [](const std::string& path, const char* key) -> long {
    std::ifstream ifs(path);
    if (!ifs.is_open()) return 0;
    const std::string prefix = std::string(key) + "=";
    std::string line;
    while (std::getline(ifs, line)) {
      if (line.rfind(prefix, 0) == 0) {
        char* endp = nullptr;
        long v = std::strtol(line.c_str() + prefix.size(), &endp, 10);
        if (endp != line.c_str() + prefix.size() && v > 0) return v;
      }
    }
    return 0;
  };

  const long recorded_pid = parse_pid_field(marker_path, "mpc_pid");
  const long live_pid = parse_pid_field(shim_ready_path, "pid");
  if (recorded_pid > 0 && live_pid > 0 && recorded_pid != live_pid) {
    fs::remove(marker_path, ec);
    return false;
  }
  return true;
}

void AppUi::refresh_reboot_mpc_modal() {
  const char* env_ready = std::getenv("CB_SHIM_READY_FILE");
  const std::string ready_path =
      (env_ready && *env_ready) ? env_ready : "/run/cratebridge-page/shim.ready";
  const bool req = sync_reboot_mpc_marker("/tmp/cratebridge.reboot-mpc-required", ready_path);
  update_reboot_mpc_req_ = req;
  if (req) {
    update_status_text_ = "Reboot MPC to finish update";
  }
#if CRATEBRIDGE_HAVE_LVGL
  if (modal_reboot_) {
    if (req) hide_keyboard();
    lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_reboot_), !req);
    if (req) lv_obj_move_foreground(static_cast<lv_obj_t*>(modal_reboot_));
  }
#endif
}

void AppUi::start_background_update_check() {
  refresh_reboot_mpc_modal();
  if (update_checked_once_ || update_busy_.load()) return;
  update_checked_once_ = true;

  std::error_code ec;
  if (fs::is_regular_file("/tmp/cratebridge.overlay-installed-toast", ec)) {
    fs::remove("/tmp/cratebridge.overlay-installed-toast", ec);
    show_transient_status("Overlay add-in installed for next launch", 5000u);
  }
  if (!update_reboot_mpc_req_ &&
      fs::is_regular_file("/tmp/cratebridge.update-rolled-back", ec)) {
    update_rolled_back_ = true;
    fs::remove("/tmp/cratebridge.update-rolled-back", ec);
    update_status_text_ = "Update rolled back to v" + AppUpdater::current_version();
    show_transient_status("Update rolled back after failed start", 5000u);
  }

  auto staged = AppUpdater::read_staged_update(state_.launcher_dir);
  if (staged.ready) {
    update_staged_ready_ = true;
    update_available_ = true;
    update_status_text_ = "Update " + staged.tag + " ready";
    if (state_.settings.update_notifications) {
      show_transient_status("Update " + staged.tag + " ready", 4000u);
    }
    update_settings_ui();
    return;
  }
  update_settings_ui();

  if (!state_.settings.update_notifications && !state_.settings.auto_update) {
    return;
  }

  if (update_worker_thread_.joinable()) update_worker_thread_.join();
  update_cancel_.store(false);
  update_busy_.store(true);
  const bool do_auto = state_.settings.auto_update;
  const bool rolled_back = update_rolled_back_;
  const std::string ldir = state_.launcher_dir;

  update_worker_thread_ = std::thread([this, do_auto, rolled_back, ldir]() {
    std::optional<ReleaseInfo> rel;
    Error cerr = AppUpdater::check_latest_stable_release(rel, 8);
    if (!cerr.ok() || !rel.has_value() ||
        AppUpdater::compare_semver(rel->version, AppUpdater::current_version()) <= 0) {
      post_ui_update([this]() {
        update_busy_.store(false);
        update_settings_ui();
      });
      return;
    }

    ReleaseInfo found = *rel;
    if (do_auto && !rolled_back && !ldir.empty() && !update_cancel_.load()) {
      post_ui_update([this, found]() {
        latest_release_ = found;
        update_available_ = true;
        update_downloading_ = true;
        update_dl_progress_ = 0.0f;
        update_status_text_ = "Downloading " + found.tag + "...";
        update_settings_ui();
      });
      auto prog = [this](std::uint64_t done, std::uint64_t tot) {
        float p = (tot > 0) ? static_cast<float>(done) / static_cast<float>(tot) : 0.0f;
        post_ui_update([this, p]() {
          update_dl_progress_ = std::clamp(p, 0.0f, 1.0f);
          update_settings_ui();
        });
      };
      Error serr = AppUpdater::download_and_stage_update(found, ldir, update_cancel_, prog);
      post_ui_update([this, found, serr]() {
        update_busy_.store(false);
        update_downloading_ = false;
        if (serr.ok()) {
          update_staged_ready_ = true;
          update_status_text_ = "Update " + found.tag + " ready";
          show_transient_status("Update " + found.tag + " ready", 4000u);
        } else if (serr.code != ErrorCode::Cancelled) {
          update_status_text_ = "Update " + found.tag + " available (" + serr.message + ")";
        }
        update_settings_ui();
      });
      return;
    }

    post_ui_update([this, found]() {
      update_busy_.store(false);
      latest_release_ = found;
      update_available_ = true;
      update_status_text_ = update_rolled_back_
          ? ("Update rolled back (" + found.tag + " available)")
          : ("Update " + found.tag + " available");
      if (state_.settings.update_notifications && !update_rolled_back_) {
        show_transient_status("Update " + found.tag + " available", 4000u);
      }
      update_settings_ui();
    });
  });
}

void AppUi::trigger_manual_update_check() {
  if (update_busy_.load()) return;
  if (update_worker_thread_.joinable()) update_worker_thread_.join();
  update_cancel_.store(false);
  update_busy_.store(true);
  update_status_text_ = "Checking for updates...";
  update_settings_ui();

  update_worker_thread_ = std::thread([this]() {
    std::optional<ReleaseInfo> rel;
    Error cerr = AppUpdater::check_latest_stable_release(rel, 10);
    post_ui_update([this, cerr, rel = std::move(rel)]() {
      update_busy_.store(false);
      if (!cerr.ok()) {
        update_status_text_ = "Check failed: " + cerr.message;
      } else if (!rel.has_value() ||
                 AppUpdater::compare_semver(rel->version, AppUpdater::current_version()) <= 0) {
        update_available_ = false;
        latest_release_.reset();
        update_status_text_ = "Up to date (v" + AppUpdater::current_version() + ")";
      } else {
        latest_release_ = *rel;
        update_available_ = true;
        update_status_text_ = "Update " + rel->tag + " available";
      }
      update_settings_ui();
    });
  });
}

void AppUi::start_update_download_or_apply() {
  if (update_staged_ready_) {
    if (has_active_or_queued_copies()) {
      show_transient_status("Finish copies before restarting", 3000u);
      return;
    }
    update_exit_requested_ = true;
    return;
  }
  if (!latest_release_.has_value() || update_busy_.load()) return;
  if (state_.launcher_dir.empty()) {
    update_status_text_ = "Launcher path unavailable";
    update_settings_ui();
    return;
  }
  if (update_worker_thread_.joinable()) update_worker_thread_.join();
  update_cancel_.store(false);
  update_busy_.store(true);
  update_downloading_ = true;
  update_dl_progress_ = 0.0f;
  ReleaseInfo rel = *latest_release_;
  update_status_text_ = "Downloading " + rel.tag + "...";
  update_settings_ui();

  const std::string ldir = state_.launcher_dir;
  update_worker_thread_ = std::thread([this, rel, ldir]() {
    auto prog = [this](std::uint64_t done, std::uint64_t tot) {
      float p = (tot > 0) ? static_cast<float>(done) / static_cast<float>(tot) : 0.0f;
      post_ui_update([this, p]() {
        update_dl_progress_ = std::clamp(p, 0.0f, 1.0f);
        update_settings_ui();
      });
    };
    Error serr = AppUpdater::download_and_stage_update(rel, ldir, update_cancel_, prog);
    post_ui_update([this, rel, serr]() {
      update_busy_.store(false);
      update_downloading_ = false;
      if (!serr.ok()) {
        update_status_text_ = "Update failed: " + serr.message;
        update_settings_ui();
        return;
      }
      update_staged_ready_ = true;
      update_status_text_ = "Update " + rel.tag + " ready";
      update_settings_ui();
      if (!has_active_or_queued_copies()) {
        update_exit_requested_ = true;
      }
    });
  });
}

void AppUi::show_uninstall_modal() {
#if CRATEBRIDGE_HAVE_LVGL
  if (!modal_uninstall_ || uninstall_in_progress_) return;
  lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_uninstall_), false);
  lv_obj_move_foreground(static_cast<lv_obj_t*>(modal_uninstall_));
#endif
}

void AppUi::hide_uninstall_modal() {
  if (uninstall_in_progress_) return;
#if CRATEBRIDGE_HAVE_LVGL
  if (modal_uninstall_) {
    lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_uninstall_), true);
  }
#endif
}

void AppUi::request_uninstall(bool purge_data) {
  if (uninstall_in_progress_) return;
  if (has_active_or_queued_copies()) {
    hide_uninstall_modal();
    show_transient_status("Finish copies before uninstalling", 3000u);
    return;
  }
  stop_audio_playback();
  std::string ldir = !state_.launcher_dir.empty() ? state_.launcher_dir : boot_launcher_dir();
  std::string payload = std::string("mode=") + (purge_data ? "purge" : "keep") +
                        "\nlauncher_dir=" + ldir + "\n";
  if (!state_.settings.screenshot_dir.empty()) {
    payload += "shot_dir=" + state_.settings.screenshot_dir + "\n";
  }
  Error werr = atomic_write_text_file("/tmp/cratebridge.uninstall-request", payload);
  if (!werr.ok()) {
    hide_uninstall_modal();
    show_error_status("Uninstall request failed: " + werr.message);
    return;
  }

  uninstall_purge_ = purge_data;
  uninstall_in_progress_ = true;

  std::vector<std::shared_ptr<RemoteSource>> closing_sources;
  closing_sources.reserve(mounted_sources_.size());
  for (auto& kv : mounted_sources_) {
    state_.health.mark_profile_disconnected(kv.first);
    if (kv.second) closing_sources.push_back(std::move(kv.second));
  }
  mounted_sources_.clear();
  active_profile_id_.clear();

#if CRATEBRIDGE_HAVE_LVGL
  if (modal_uninstall_) {
    lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_uninstall_), false);
    lv_obj_move_foreground(static_cast<lv_obj_t*>(modal_uninstall_));
  }
  if (modal_uninstall_keep_btn_) {
    lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_uninstall_keep_btn_), true);
  }
  if (modal_uninstall_purge_btn_) {
    lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_uninstall_purge_btn_), true);
  }
  if (modal_uninstall_cancel_btn_) {
    lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_uninstall_cancel_btn_), true);
  }
  if (modal_uninstall_msg_) {
    lv_label_set_text(static_cast<lv_obj_t*>(modal_uninstall_msg_), "Stopping services...");
  }
  if (modal_uninstall_bar_) {
    lv_obj_set_hidden(static_cast<lv_obj_t*>(modal_uninstall_bar_), false);
    lv_bar_set_value(static_cast<lv_obj_t*>(modal_uninstall_bar_), 20, LV_ANIM_OFF);
  }
#endif

  if (uninstall_thread_.joinable()) uninstall_thread_.join();
  auto closing_ptr = std::make_shared<std::vector<std::shared_ptr<RemoteSource>>>(
      std::move(closing_sources));
  uninstall_thread_ = std::thread([this, closing_ptr]() {
    closing_ptr->clear();
#ifndef _WIN32
    std::error_code sec;
    if (fs::exists("/run/systemd/system/cratebridge-daemon.service", sec)) {
      (void)std::system("systemctl stop cratebridge-daemon.service >/dev/null 2>&1");
    }
#endif
    std::this_thread::sleep_for(std::chrono::milliseconds(180));
    post_ui_update([this]() {
#if CRATEBRIDGE_HAVE_LVGL
      if (modal_uninstall_msg_) {
        lv_label_set_text(static_cast<lv_obj_t*>(modal_uninstall_msg_), "Removing add-ins...");
      }
      if (modal_uninstall_bar_) {
        lv_bar_set_value(static_cast<lv_obj_t*>(modal_uninstall_bar_), 55, LV_ANIM_OFF);
      }
#endif
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    post_ui_update([this]() {
#if CRATEBRIDGE_HAVE_LVGL
      if (modal_uninstall_msg_) {
        lv_label_set_text(static_cast<lv_obj_t*>(modal_uninstall_msg_), "Cleaning up CrateBridge...");
      }
      if (modal_uninstall_bar_) {
        lv_bar_set_value(static_cast<lv_obj_t*>(modal_uninstall_bar_), 95, LV_ANIM_OFF);
      }
#endif
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(220));
    post_ui_update([this]() {
#if CRATEBRIDGE_HAVE_LVGL
      if (modal_uninstall_bar_) {
        lv_bar_set_value(static_cast<lv_obj_t*>(modal_uninstall_bar_), 100, LV_ANIM_OFF);
      }
#endif
      uninstall_exit_requested_ = true;
    });
  });
}

void AppUi::open_settings_export_picker() {
  copy_dest_purpose_ = CopyDestPurpose::SettingsExport;
  show_copy_dest_modal();
}

void AppUi::open_settings_import_picker() {
  picker_filter_ = PickerFilter::JsonFilesOnly;
  show_stems_picker_modal();
}

void AppUi::export_settings_to_dest(bool is_local, const std::string& dest_id,
                                    const std::string& dest_label,
                                    const std::string& dest_subpath,
                                    const std::string& custom_filename,
                                    bool include_vault) {
  AppSettings cfg_snap = state_.settings;
  TagStore tags_snap;
  if (state_.tags_mutex) {
    std::lock_guard<std::mutex> lock(*state_.tags_mutex);
    tags_snap = state_.tags;
  } else {
    tags_snap = state_.tags;
  }
  std::string vault_path = state_.vault_path;
  std::string fname = normalize_custom_json_filename(custom_filename, "cratebridge-backup");

  std::shared_ptr<RemoteSource> dst_src;
  if (!is_local) {
    auto mit = mounted_sources_.find(dest_id);
    if (mit == mounted_sources_.end() || !mit->second) {
      show_error_status("Export destination is disconnected.");
      return;
    }
    dst_src = mit->second;
  }

  set_status_text("Exporting settings...");
  enqueue_worker_task([this, is_local, dest_id, dest_label, dest_subpath, dst_src,
                       cfg_snap, tags_snap, vault_path, fname, include_vault]() {
    auto bres = export_settings_bundle_json(cfg_snap, tags_snap, vault_path, include_vault);
    if (!bres.ok()) {
      post_ui_update([this, msg = bres.error.message]() {
        show_error_status("Export failed: " + msg);
      });
      return;
    }
    Error err;
    if (is_local) {
      std::string out_p = (fs::path(dest_id) / fname).string();
      err = atomic_write_text_file(out_p, bres.value);
    } else {
      std::string sub = clean_subpath(dest_subpath);
      std::error_code ec;
      auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
      fs::path tmp_out = fs::temp_directory_path(ec) /
                         ("cb_cfg_exp_" + std::to_string(stamp) + ".json");
      err = atomic_write_text_file(tmp_out.string(), bres.value);
      if (err.ok()) {
        err = dst_src->upload_from_file(
            Node{sub, sub, "", NodeKind::Directory}, fname, tmp_out.string(), true);
      }
      fs::remove(tmp_out, ec);
    }
    post_ui_update([this, err, fname, dest_label]() {
      if (!err.ok()) {
        show_error_status("Export failed: " + err.message);
      } else {
        show_transient_status("Exported " + fname + " -> " + dest_label, 4000u);
      }
    });
  });
}

void AppUi::import_settings_from_node(std::shared_ptr<RemoteSource> src,
                                      bool is_local,
                                      const std::string& local_root,
                                      const std::string& profile_id,
                                      const Node& file_node) {
  (void)profile_id;
  if (!src) return;
  if (file_node.size > 8ull * 1024ull * 1024ull) {
    show_error_status("Import file exceeds 8 MB limit.");
    return;
  }
  const std::string settings_path = state_.settings_path;
  const std::string tags_path = state_.tags_path;
  const std::string vault_path = state_.vault_path;
  set_status_text("Importing " + file_node.name + "...");

  enqueue_worker_task([this, src, is_local, local_root, file_node, settings_path, tags_path, vault_path]() {
    std::string raw;
    Error rerr;
    if (is_local) {
      std::string open_path = file_node.id;
      if (!local_root.empty()) {
        auto norm = normalize_relative_path(file_node.id);
        if (!norm.ok() || norm.value.empty()) {
          rerr = Error::make(ErrorCode::InvalidPath, "Invalid backup file path");
        } else {
          std::error_code ec;
          fs::path canon_root = fs::weakly_canonical(local_root, ec);
          if (ec) canon_root = fs::path(local_root);
          fs::path full = canon_root / fs::path(norm.value);
          fs::path canon_full = fs::weakly_canonical(full, ec);
          if (ec || !is_within_root(canon_root.string(), canon_full.string())) {
            rerr = Error::make(ErrorCode::InvalidPath, "Backup path escapes drive root");
          } else {
            open_path = canon_full.string();
          }
        }
      }
      if (rerr.ok()) {
        std::ifstream ifs(open_path, std::ios::binary);
        if (!ifs) {
          rerr = Error::make(ErrorCode::IoError, "Cannot open local file");
        } else {
          raw.assign((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        }
      }
    } else {
      std::error_code ec;
      auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
      fs::path tmp_in = fs::temp_directory_path(ec) /
                        ("cb_cfg_imp_" + std::to_string(stamp) + ".json");
      rerr = src->read_to_file(file_node, tmp_in.string(), file_node.size);
      if (rerr.ok()) {
        std::ifstream ifs(tmp_in, std::ios::binary);
        if (!ifs) {
          rerr = Error::make(ErrorCode::IoError, "Cannot read downloaded settings file");
        } else {
          raw.assign((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        }
      }
      fs::remove(tmp_in, ec);
    }

    if (!rerr.ok()) {
      post_ui_update([this, msg = rerr.message]() {
        show_error_status("Import failed: " + msg);
      });
      return;
    }

    auto parsed = parse_settings_bundle_json(raw);
    if (!parsed.ok()) {
      post_ui_update([this, msg = parsed.error.message]() {
        show_error_status("Invalid settings file: " + msg);
      });
      return;
    }

    Error aerr = apply_settings_bundle_to_disk(parsed.value, settings_path, tags_path, vault_path);
    if (!aerr.ok()) {
      post_ui_update([this, msg = aerr.message]() {
        show_error_status("Import write failed: " + msg);
      });
      return;
    }

    post_ui_update([this, bundle = std::move(parsed.value), fname = file_node.name]() mutable {
      state_.settings = std::move(bundle.settings);
      browse_spots_ = state_.settings.browse_spots;
      if (bundle.has_tags) {
        if (state_.tags_mutex) {
          std::lock_guard<std::mutex> lock(*state_.tags_mutex);
          state_.tags = std::move(bundle.tags);
        } else {
          state_.tags = std::move(bundle.tags);
        }
      }
      if (bundle.has_vault && svc_.vault) {
        svc_.vault->lock();
        if (state_.settings.vault_dont_ask_again && svc_.vault->is_dont_ask_again_enabled()) {
          (void)svc_.vault->try_auto_unlock();
        }
#if CRATEBRIDGE_HAVE_LVGL
        const bool vu = svc_.vault->is_unlocked();
        if (vault_status_label_) {
          lv_label_set_text(static_cast<lv_obj_t*>(vault_status_label_),
                            vu ? "Vault: UNLOCKED" : "Vault: LOCKED");
          lv_obj_set_style_text_color(static_cast<lv_obj_t*>(vault_status_label_),
                                      lv_color_hex(vu ? kColText : kColMuted), 0);
        }
        if (vault_auto_sw_) {
          const bool da = state_.settings.vault_dont_ask_again &&
                          svc_.vault->is_dont_ask_again_enabled();
          if (da) lv_obj_add_state(static_cast<lv_obj_t*>(vault_auto_sw_), LV_STATE_CHECKED);
          else lv_obj_remove_state(static_cast<lv_obj_t*>(vault_auto_sw_), LV_STATE_CHECKED);
        }
#endif
      }
      preview_volume_ = std::clamp(state_.settings.preview_volume, 0.0f, 1.0f);
      if (svc_.player) {
        svc_.player->set_volume(preview_volume_);
        svc_.player->set_loop(state_.settings.preview_loop);
      }
#if CRATEBRIDGE_HAVE_LVGL
      if (settings_notif_sw_) {
        auto* sw = static_cast<lv_obj_t*>(settings_notif_sw_);
        if (state_.settings.update_notifications) lv_obj_add_state(sw, LV_STATE_CHECKED);
        else lv_obj_remove_state(sw, LV_STATE_CHECKED);
      }
      if (settings_auto_sw_) {
        auto* sw = static_cast<lv_obj_t*>(settings_auto_sw_);
        if (state_.settings.auto_update) lv_obj_add_state(sw, LV_STATE_CHECKED);
        else lv_obj_remove_state(sw, LV_STATE_CHECKED);
      }
      if (settings_show_system_sw_) {
        auto* sw = static_cast<lv_obj_t*>(settings_show_system_sw_);
        if (state_.settings.show_system_drive) lv_obj_add_state(sw, LV_STATE_CHECKED);
        else lv_obj_remove_state(sw, LV_STATE_CHECKED);
      }
#endif
      update_top_bar();
      update_favorites_sidebar_visibility();
      rebuild_sidebar_drives();
      rebuild_sidebar_mounts();
      rebuild_mount_list();
      update_transport_labels();
      update_settings_ui();
      if (viewing_favorites_) rebuild_favorites_entries();
      else if (viewing_tags_) rebuild_tags_entries();
      show_transient_status(bundle.has_vault ? ("Imported " + fname + " (+ Vault)")
                                             : ("Imported " + fname),
                            4000u);
    });
  });
}

}  // namespace cratebridge
