#pragma once

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "core/app_state.hpp"
#include "core/app_updater.hpp"
#include "core/remote_source.hpp"
#include "platform/control_map.hpp"
#include "preview/audio_buffer.hpp"
#include "preview/bpm_key_analyzer.hpp"
#include "preview/waveform.hpp"
#include "stems/model_manager.hpp"
#include "stems/stem_pipeline.hpp"

namespace cratebridge {

class AudioOutput;
class CredentialVault;
class DisplayBackend;
class KitBuilder;
class PreviewCache;
class PreviewPlayer;
class RawMidiInput;
class SourceRegistry;
class TransferQueue;
class WebCompanionServer;

// Injected backend services for AppUi (no global singletons).
struct AppServices {
  SourceRegistry* registry = nullptr;
  AudioOutput* audio = nullptr;
  PreviewCache* cache = nullptr;
  PreviewPlayer* player = nullptr;
  TransferQueue* transfers = nullptr;
  KitBuilder* kit = nullptr;
  CredentialVault* vault = nullptr;
  WebCompanionServer* web = nullptr;
  DisplayBackend* display = nullptr;
  RawMidiInput* rawmidi = nullptr;
};

enum class UiScreen {
  Browse,
  KitBuilder,
  Stems,
  MountsVault,
  WebCompanion,
  Diagnostics,
  Settings,
};

enum class QLinkBank {
  Bank1 = 0,
  Bank2 = 1,
  Bank3 = 2,
};

// Full 1280x800 Matte Black + Crimson LVGL 10 UI (software rendering, touch primary).
// Wired directly to existing backend engines via AppServices.
class AppUi {
 public:
  static constexpr float kDefaultPreviewVolume = 0.28f;

  explicit AppUi(AppState& state, AppServices services = {});
  ~AppUi();

  void attach_display(DisplayBackend* backend);
  void set_services(AppServices services);

  bool initialize(std::uint32_t width = 1280, std::uint32_t height = 800);
  void shutdown();
  void tick(std::uint32_t elapsed_ms);
  void tick_hidden();
  void release_idle_preview_memory();
  void on_overlay_reentered();

  struct TickProfile {
    std::int64_t drain_ms = 0;
    std::int64_t qlink_ms = 0;
    std::int64_t seek_ms = 0;
    std::int64_t playhead_ms = 0;
    std::int64_t lvgl_ms = 0;
  };
  TickProfile last_tick_profile() const { return last_tick_profile_; }
  void set_screen(UiScreen screen);
  UiScreen active_screen() const { return active_screen_; }

  void request_exit();
  void force_exit();
  bool exit_requested() const { return exit_requested_; }
  bool update_exit_requested() const { return update_exit_requested_; }
  bool uninstall_exit_requested() const { return uninstall_exit_requested_; }
  bool is_copy_dest_modal_open() const;
  bool is_virtual_keyboard_open() const;
  int copy_dest_focus_index() const { return copy_dest_focus_idx_; }
  void cancel_copy_dest_modal() { hide_copy_dest_modal(); }
  void open_copy_name_keyboard_for_test();
  void hide_keyboard_for_test() { hide_keyboard(); }
  std::array<int, 4> copy_dest_modal_layout_for_test() const;
  void start_background_update_check();
  static bool sync_reboot_mpc_marker(const std::string& marker_path,
                                     const std::string& shim_ready_path);
  void trigger_manual_update_check();
  void start_update_download_or_apply();
  void show_uninstall_modal();
  void hide_uninstall_modal();
  void request_uninstall(bool purge_data);
  void open_settings_export_picker();
  void open_settings_import_picker();
  void export_settings_to_dest(bool is_local, const std::string& dest_id,
                               const std::string& dest_label, const std::string& dest_subpath,
                               const std::string& custom_filename, bool include_vault);
  void import_settings_from_node(std::shared_ptr<RemoteSource> src,
                                 bool is_local,
                                 const std::string& local_root,
                                 const std::string& profile_id,
                                 const Node& file_node);
  bool hide_requested() const { return hide_requested_; }
  void clear_hide_request() { hide_requested_ = false; }
  void set_overlay_mode(bool overlay_mode) { overlay_mode_ = overlay_mode; }
  bool has_active_or_queued_copies() const { return copy_active_ || !copy_queue_.empty(); }
  bool qlink_overlay_visible() const { return qlink_overlay_visible_; }
  bool qlink_ui_flush_pending() const {
    return transport_ui_dirty_ || qlink_overlay_dirty_ || waveform_seek_dirty_;
  }
  std::uint64_t qlink_ui_flush_count() const { return qlink_ui_flush_count_; }
  void set_qlink_overlay_visible(bool visible);
  void toggle_qlink_overlay();

  void set_status_text(const std::string& text);
  void show_transient_status(const std::string& text, std::uint32_t ttl_ms = 3000u);
  void show_error_status(const std::string& text);
  void clear_stale_error_status();
  std::string status_text() const { return status_text_; }
  bool preview_loop() const { return state_.settings.preview_loop; }
  void show_warp_indicator(const std::string& text, bool offer_signalsmith_switch);
  void apply_manual_switch_to_signalsmith();
  void handle_control_event(const MappedEvent& ev);

  // Pure Q-Link scaling/sync helpers (unit-testable without LVGL).
  static void apply_qlink_seek_delta(float& seek_ratio, bool can_seed_live,
                                     double live_ratio, int delta,
                                     float view_span = 1.0f);
  static void ensure_ratio_visible_in_view(float& view_start, float& view_end,
                                           float ratio,
                                           bool center_if_offscreen = false);
  static bool evaluate_double_tap(const std::string& item_id,
                                  std::string& last_id,
                                  std::uint32_t& last_ms,
                                  std::uint32_t now_ms,
                                  std::uint32_t window_ms = 500u);
  static void apply_qlink_pitch_delta(int& accum, int& pitch_semi, int delta);
  static void apply_qlink_bpm_delta(double& bpm, int delta);
  static std::string format_detected_key_readout(const SampleMusicalInfo& info, bool sample_active);
  static std::string format_time_ms(double sec);
  static std::string format_time_msd(double sec);
  static int hit_test_trim_marker(int tap_x, int sx, int ex, int radius = 24);
  static std::vector<std::string> compute_drive_signature(const std::vector<LocalDriveInfo>& drives);

  // Pure Stems Bank 2 marker / zoom math (unit-testable without LVGL).
  static void apply_stems_start_delta(float& s_ratio, float e_ratio,
                                      float min_span, float view_span, int delta);
  static void apply_stems_end_delta(float s_ratio, float& e_ratio,
                                    float min_span, float view_span, int delta);
  static void apply_stems_zoom_delta(float& view_start, float& view_end,
                                     float anchor_ratio, float min_span, int delta);

  // Thread-safe hooks invoked from Web Companion HTTP handler threads.
  // Never touch LVGL widgets directly; all work is queued onto the UI thread.
  void enqueue_web_refresh_ui();
  void enqueue_web_connect_profile(const std::string& profile_id);
  void enqueue_web_disconnect_profile();
  void enqueue_web_disconnect_profile_id(const std::string& profile_id);
  void enqueue_web_tags_changed();

  // Triggered by sidebar tabs, mount rows, or tests.
  void select_source(SourceKind kind);
  void select_mount_profile(const std::string& profile_id);
  void select_favorites_view();
  void select_tags_view(bool restore_saved = true);
  void open_stems_screen();
  void open_stems_for_entry(int entry_index);
  void return_from_stems_to_caller();
  void set_qlink_bank(QLinkBank bank);
  void toggle_qlink_bank();
  QLinkBank qlink_bank() const { return qlink_bank_; }
  void toggle_stem_discard(std::size_t idx);
  int stems_selected_index() const { return stems_selected_idx_; }
  void select_stem_for_test(int idx) { select_stem_row(idx); }
  void set_stems_staged_outputs_for_test(std::vector<StagedStem> stems);
  bool adjust_selected_stem_seek(int delta);
  bool adjust_selected_stem_start(int delta);
  bool adjust_selected_stem_end(int delta);
  bool adjust_selected_stem_zoom(int delta);
  static Result<StereoFloatBuffer> trim_stem_for_export(const StagedStem& stem);
  bool create_copy_dest_folder_for_test(const std::string& raw_name);
  void open_copy_dest_folder_for_test(const std::string& root_path,
                                       const std::string& label,
                                       const std::string& sub_dir = "");
  std::string copy_dest_error_for_test() const { return copy_dest_error_; }
  std::string copy_dest_cur_dir_for_test() const { return copy_dest_cur_dir_; }
  void record_last_save_dest_for_test() { record_last_save_dest(); }
  std::string copy_here_btn_text_for_test() const;
  bool kb_select_all_pending_for_test() const { return kb_select_all_pending_; }
  std::string kb_input_bar_text_for_test() const;
  void click_kb_clear_for_test();
  std::string qlink_bank_label_text_for_test() const;
  void open_qlink_overlay_for_test();
  void set_stems_source_info_for_test(const SampleMusicalInfo& info) {
    stems_source_info_ = info;
    stems_has_sample_ = true;
  }
  std::string detected_key_readout_for_test() const { return detected_key_readout(); }
  void begin_copy_dest_new_folder();
  void cancel_copy_dest_new_folder();
  void commit_copy_dest_new_folder();
  bool stems_has_unsaved_outputs() const;
  std::pair<float, float> stems_trim_markers() const {
    return {stems_start_ratio_, stems_end_ratio_};
  }
  std::pair<float, float> stems_zoom_window() const {
    return {stems_view_start_, stems_view_end_};
  }
  std::pair<float, float> browse_trim_markers() const {
    return {browse_start_ratio_, browse_end_ratio_};
  }
  void set_browse_trim_markers(float s, float e);
  void set_stems_markers_for_test(float s, float e);
  const std::vector<StagedStem>& stems_staged_outputs() const { return stems_outputs_; }
  void open_local_drive(const std::string& mount_path, const std::string& label);
  void toggle_favorite_for_entry(int entry_index);
  bool is_entry_favorited(const Node& n) const;
  void navigate_up();
  void navigate_to_dir(const std::string& dir_id);
  void refresh_listing();
  void open_selected();
  void trigger_preview_play_stop();
  void trigger_play_action();
  void trigger_stop_action();
  void trigger_copy_selected();
  void open_copy_destination_picker();
  void open_save_baked_destination_picker();
  void save_baked_sample_to_dest(bool is_local, const std::string& dest_id,
                                 const std::string& dest_label,
                                 const std::string& dest_subpath = {},
                                 const std::string& dest_root_id = {},
                                 const std::string& dest_root_label = {},
                                 const std::string& custom_filename = {});
  bool is_browser_save_enabled() const;
  void start_copy_to_destination(bool is_local, const std::string& dest_id,
                                 const std::string& dest_label, bool confirmed_overwrite,
                                 const std::string& dest_subpath = {});
  void trigger_add_selected_to_kit();
  void trigger_screenshot();
  void refresh_diagnostics();
  void refresh_web_page();

  // Saved mount profile management (config-only; never touches files on NAS).
  void connect_profile_by_id(const std::string& profile_id, bool fallback_on_fail = false);
  void disconnect_profile_by_id(const std::string& profile_id);
  void disconnect_active_mount();
  void edit_profile_by_id(const std::string& profile_id);
  void duplicate_profile_by_id(const std::string& profile_id);
  void delete_profile_by_id(const std::string& profile_id);
  void cancel_profile_edit();

  // Thread-safe peak + metadata cache entry (~1.1 KB per audio file).
  struct PeakCacheEntry {
    AudioMetadata meta{};
    std::vector<WaveformPeak> peaks;
    bool loaded = false;
    bool failed = false;
    float progress = 0.0f;
  };

  // Pure helpers for tests (sorting, breadcrumb deduplication, password preservation).
  static void sort_browser_entries(std::vector<Node>& entries);
  static std::string format_breadcrumb_text(const std::string& source_label,
                                            const std::string& dir_id);
  static std::string make_peak_cache_key(const std::string& source_key, const Node& n);
  void remember_session_password(const std::string& profile_id, const std::string& pass);
  std::string resolve_profile_password(const SourceProfile& profile,
                                       const std::string& typed_pass) const;

  bool is_initialized() const { return initialized_; }
  float preview_volume() const { return preview_volume_; }
  bool grid_view_enabled() const { return grid_view_; }
  bool loop_button_checked() const { return state_.settings.preview_loop; }
  bool key_button_enabled() const { return state_.settings.warp.bpm_warp_enabled; }
  bool key_button_checked() const {
    return state_.settings.warp.bpm_warp_enabled && state_.settings.warp.pitch_warp_enabled;
  }
  bool is_playback_or_loading() const;
  bool poll_indev_touch(int& out_x, int& out_y, bool& out_pressed);
  std::string loaded_waveform_node_id() const { return loaded_waveform_node_id_; }
  std::string detected_key_readout() const;
  std::string transport_button_text(const char* which) const;
  int pitch_override_semitones() const { return pitch_override_semitones_; }
  float seek_ratio() const { return seek_ratio_; }
  std::string current_source_label() const { return current_source_label_; }
  std::string current_dir_id() const { return current_dir_id_; }
  std::string connected_profile_id() const { return state_.health.connected_profile_id; }
  std::vector<std::string> connected_profile_ids() const { return state_.health.connected_profile_ids; }
  std::string last_warp_indicator() const { return warp_indicator_; }
  bool signalsmith_switch_offered() const { return offer_signalsmith_switch_; }
  std::string vault_notice() const;

 private:
  RemoteSource* current_browse_source() const;
  std::shared_ptr<RemoteSource> current_browse_source_shared() const;
  std::string current_source_cache_key() const;
  std::string boot_launcher_dir() const;
  void probe_boot_persistence_state();
  void apply_boot_persistence(bool enable_boot, bool allow_save);
  void persist_settings();
  void persist_settings_async();
  void stop_settings_io();
  void start_worker_thread();
  void stop_worker();
  void enqueue_worker_task(std::function<void()> fn);
  void enqueue_background_peaks_for_visible(int first_idx, int last_idx);
  void worker_loop();
  void start_audio_playback(double start_ratio = 0.0);
  void stop_audio_playback();
  void on_live_warp_param_changed(bool pitch_touched);
  void drain_ui_updates();
  void post_ui_update(std::function<void()> fn);

  void build_layout(std::uint32_t width, std::uint32_t height);
  void init_virtual_row_pool();
  void compute_row_layout();
  void update_virtual_rows();
  void invalidate_waveform_for_node(const std::string& node_id);
  void invalidate_waveform_strip_only(const std::string& node_id);
  void invalidate_stem_row_waveform(std::size_t idx);
  double selected_sample_duration_sec() const;
  void apply_stem_waveform_seek(std::size_t idx, float stem_ratio);
  void select_and_autoplay_row(int idx, bool immediate_play, bool from_zero = true);
  void handle_waveform_seek_ratio(int entry_index, float ratio);
  void open_bpm_dialog();
  void close_bpm_dialog();
  void apply_bpm_dialog();
  void sync_transport_from_sample(const AudioMetadata& meta, const SampleMusicalInfo& info);
  void trigger_encoder_click();
  void save_current_browse_spot();
  void rebuild_sidebar_drives();
  void rebuild_sidebar_mounts();
  void update_favorites_sidebar_visibility();
  void rebuild_favorites_entries();
  void open_favorite_entry(int idx);
  void rebuild_tags_entries();
  void open_tag_folder(const std::string& tag_key, const std::string& tag_name);
  void open_tagged_sample_entry(int idx, bool autoplay);
  void apply_browse_search_filter();
  void set_search_query(const std::string& q);
  void show_tag_picker_for_entry(int entry_index);
  void hide_tag_picker_modal();
  void rebuild_tag_picker_modal_contents();
  void show_tag_name_modal(bool is_rename,
                           const std::string& old_key = {},
                           const std::string& initial_text = {},
                           bool assign_to_picker_target = false);
  void hide_tag_name_modal();
  void apply_tag_name_modal();
  void show_tag_delete_confirm_modal(const std::string& tag_key, const std::string& tag_name);
  void hide_tag_delete_confirm_modal();
  void confirm_delete_tag();
  void persist_tags_and_schedule_sync(const std::string& affected_source_key = {});
  void schedule_local_sidecar_sync(const std::string& mount_path,
                                   const std::string& source_key,
                                   bool write_local_only = false);
  void schedule_smb_sidecar_sync(const std::string& profile_id,
                                 const std::shared_ptr<RemoteSource>& src,
                                 const std::string& source_key);
  std::string current_tag_source_key() const;
  std::string register_current_tag_source();
  void sample_source_and_rel_for_entry(int entry_index,
                                       std::string& out_source_key,
                                       std::string& out_rel_path,
                                       bool* out_is_local = nullptr,
                                       std::string* out_profile_id = nullptr,
                                       std::string* out_local_root = nullptr) const;
  void rebuild_copy_dest_modal_contents();
  void refresh_copy_dest_folders();
  void commit_copy_here();
  void stop_preview_for_navigation();
  void fallback_to_user_drive_or_favorites(const std::string& reason);
  void refresh_stems_manifest_async(bool silent_if_offline = true);
  void rebuild_file_list();
  void update_file_selection_visuals();
  void rebuild_breadcrumb_bar();
  void rebuild_mount_list();
  void update_sidebar_highlight();
  void update_transport_labels();
  void update_qlink_overlay();
  void update_copy_status_ui();
  void pump_next_copy_job();
  void show_exit_copy_guard_modal();
  void hide_exit_copy_guard_modal();
  void update_top_bar();
  void update_mount_form_mode();
  void set_guest_fields_disabled(bool is_guest);
  void reset_password_visibility(bool mount_pw, bool vault_pw);
  void clear_mount_inline_msg();
  void set_mount_inline_msg(const std::string& msg, bool is_error);
  void show_keyboard_for(void* textarea, bool prefer_numeric = false);
  void hide_keyboard();
  void sync_kb_input_bar();
  void apply_keyboard_char_filters();
  void select_all_textarea_for_edit(void* textarea);
  void show_copy_dest_modal();
  void hide_copy_dest_modal();
  void record_last_save_dest();
  void update_copy_here_btn_label();
  void move_copy_dest_focus(int step);
  void activate_copy_dest_focus();
  void sync_copy_dest_focus_for_row(void* row);
  void snapshot_save_modal_return_state();
  void restore_save_modal_return_state();
  void show_copy_overwrite_modal(const std::string& filename, const std::string& dest_label);
  void hide_copy_overwrite_modal();
  void update_back_button_state();
  void switch_center_panel(UiScreen screen);
  void record_conn_history(const std::string& line);

  // Stem separation & models workflow helpers.
  enum class CopyDestPurpose {
    CopyFile = 0,
    StemsSaveSingle = 1,
    StemsSaveAll = 2,
    BrowseSaveBaked = 3,
    SettingsExport = 4,
  };
  enum class PickerFilter {
    AudioSamples = 0,
    JsonFilesOnly = 1,
  };
  enum class StemsGuardAction {
    None = 0,
    ReturnToCaller = 1,
    SwitchScreen = 2,
    ChangeSample = 3,
    RerunSeparate = 4,
  };
  struct StemsCallerState {
    bool valid = false;
    UiScreen screen = UiScreen::Browse;
    bool viewing_favorites = false;
    bool viewing_tags = false;
    SourceKind active_kind = SourceKind::Local;
    std::string active_profile_id;
    std::string local_root_path;
    std::string current_dir_id;
    std::string source_label;
    int selected_index = -1;
    int scroll_y = 0;
    std::string search_query;
  };
  void capture_stems_caller_state();
  void load_stems_source_node(std::shared_ptr<RemoteSource> src,
                              std::string source_key,
                              std::string badge_label,
                              bool is_local,
                              std::string profile_id,
                              std::string local_root,
                              const Node& node);
  void start_stems_separation(bool bypass_long_guard = false);
  void cancel_stems_separation();
  void schedule_stems_rebake();
  void clear_stems_outputs();
  void rebuild_stems_output_list();
  void rebuild_stems_algo_dropdown();
  void update_stems_controls_ui();
  void play_stop_stem_solo(std::size_t idx);
  bool is_stem_selectable(std::size_t idx) const;
  void select_stem_row(int idx, bool clear_err = false);
  void ensure_valid_selected_stem();
  void update_stem_row_selection_visuals();
  bool commit_copy_dest_new_folder_name(const std::string& raw_name);
  void export_stem_single_to_dest(std::size_t idx, bool is_local,
                                  const std::string& dest_id,
                                  const std::string& dest_label,
                                  const std::string& dest_subpath,
                                  const std::string& custom_filename = {});
  void export_stems_all_to_dest(bool is_local,
                                const std::string& dest_id,
                                const std::string& dest_label,
                                const std::string& dest_subpath);
  void show_stems_models_modal();
  void hide_stems_models_modal();
  void rebuild_stems_models_modal();
  void start_stems_model_download(const std::string& model_id, bool skip_ram_warn = false);
  void cancel_stems_model_download();
  enum class StemsPickMode {
    RootList = 0,
    Favorites = 1,
    TagsFolders = 2,
    TagSamples = 3,
    LocalFolder = 4,
    SmbFolder = 5,
  };
  void show_stems_picker_modal();
  void hide_stems_picker_modal();
  void rebuild_stems_picker_contents();
  void open_stems_picker_folder(bool is_local, const std::string& root_id,
                                const std::string& label, const std::string& start_dir,
                                StemsPickMode return_mode = StemsPickMode::RootList,
                                const std::string& entry_dir = {});
  void open_stems_picker_resolved(bool is_local, const std::string& local_root,
                                  const std::string& profile_id, const std::string& label,
                                  const Node& chosen);
  void show_stems_confirm_modal(const std::string& msg, const std::string& ok_lbl,
                                StemsGuardAction guard_act, bool is_long_warn);
  void hide_stems_confirm_modal();
  void execute_stems_guard_continue();
  bool confirm_unsaved_stems_before(StemsGuardAction act, std::function<void()> pending_fn);
  void stop_stems_threads();
  void start_stems_rebake_worker();
  std::string make_sample_trim_key(const std::string& source_key, const std::string& node_id) const;
  std::string sample_trim_key_for_entry(int entry_index) const;
  void load_trim_for_selected_entry();
  void save_trim_for_selected_entry(bool immediate_persist = false);
  bool compute_browser_sample_save_dirty() const;

  void update_settings_ui();
  void refresh_reboot_mpc_modal();
  std::vector<LocalDriveInfo> discover_ui_drives() const;
  void stop_update_thread();

  AppState& state_;
  AppServices svc_;
  UiScreen active_screen_ = UiScreen::Browse;
  bool initialized_ = false;
  bool exit_requested_ = false;
  bool update_exit_requested_ = false;
  bool uninstall_exit_requested_ = false;
  bool uninstall_purge_ = false;
  bool uninstall_in_progress_ = false;
  bool overlay_mode_ = false;
  bool hide_requested_ = false;

  // Navigation / browse state (simultaneous multi-mount: local + N SMB mounts).
  std::shared_ptr<RemoteSource> local_source_;
  std::map<std::string, std::shared_ptr<RemoteSource>> mounted_sources_;
  std::string active_profile_id_;
  SourceKind active_kind_ = SourceKind::Local;
  std::string current_dir_id_;
  std::string current_source_label_ = "Local";
  std::string local_root_path_;
  std::map<std::string, BrowseSpot> browse_spots_;
  bool pending_restore_spot_ = false;
  int pending_restore_sel_ = -1;
  int pending_restore_scroll_y_ = 0;
  bool viewing_favorites_ = false;
  bool viewing_tags_ = false;
  std::string tags_active_tag_key_;
  std::string tags_active_tag_name_;
  std::vector<TagSummary> visible_tag_folders_;
  std::vector<TaggedSampleRef> tag_sample_refs_;
  std::vector<Node> unfiltered_entries_;
  std::vector<int> filtered_to_unfiltered_;
  std::string search_query_;
  std::string tag_picker_source_key_;
  std::string tag_picker_rel_path_;
  std::string tag_picker_name_;
  bool tag_picker_is_dir_ = false;
  std::uint64_t tag_picker_size_ = 0;
  std::int64_t tag_picker_mtime_ = 0;
  bool tag_name_modal_is_rename_ = false;
  bool tag_name_modal_assign_to_picker_ = false;
  std::string tag_name_modal_old_key_;
  std::string tag_delete_pending_key_;
  std::string pending_fav_jump_node_id_;
  std::string pending_select_name_;
  bool in_drive_fallback_ = false;
  bool indev_prev_pressed_ = false;
  bool pending_fav_autoplay_ = false;
  std::string pending_fav_dir_override_;
  bool has_pending_fav_dir_ = false;
  bool copy_step_folders_ = false;
  bool copy_dest_is_local_ = true;
  bool copy_dest_read_only_ = false;
  std::string copy_dest_root_id_;
  std::string copy_dest_label_;
  std::string copy_dest_cur_dir_;
  std::string copy_dest_selected_dir_;
  std::string copy_dest_last_tap_dir_;
  std::uint32_t copy_dest_last_tap_ms_ = 0;
  std::vector<Node> copy_dest_subdirs_;
  std::uint64_t copy_list_gen_ = 0;
  std::string pending_copy_dest_subpath_;
  std::vector<Node> entries_;
  int selected_index_ = -1;
  bool grid_view_ = false;
  std::uint32_t last_tap_index_ = 0xFFFFFFFFu;
  std::uint32_t last_tap_tick_ms_ = 0;
  std::uint32_t ui_clock_ms_ = 0;
  std::uint32_t last_diag_refresh_ms_ = 0;
  std::string status_text_;
  std::string warp_indicator_;
  std::string loaded_waveform_node_id_;
  bool offer_signalsmith_switch_ = false;
  float preview_volume_ = kDefaultPreviewVolume;
  bool preview_vol_save_pending_ = false;
  std::uint32_t preview_vol_save_due_ms_ = 0;
  float seek_ratio_ = 0.0f;
  int pitch_override_semitones_ = 0;
  int selected_kit_pad_ = 0;
  bool boot_auto_mount_ = false;
  bool boot_allow_save_ = true;
  bool web_bind_lan_ = false;
  bool mount_pass_visible_ = false;
  bool vault_pin_visible_ = false;
  bool copy_overwrite_modal_visible_ = false;
  bool preview_loading_ = false;
  bool playback_starting_ = false;
  bool last_is_playing_ = false;
  bool autoplay_pending_ = false;
  std::uint32_t autoplay_due_ms_ = 0;
  int autoplay_index_ = -1;
  double last_stopped_ratio_ = 0.0;
  std::uint32_t last_bpm_tap_ms_ = 0;
  int wf_press_slot_ = -1;
  int wf_press_x_ = 0;
  int wf_press_y_ = 0;
  bool wf_drag_decided_ = false;
  bool wf_is_horiz_seek_ = false;
  int stems_row_wf_idx_ = -1;
  int stems_row_press_x_ = 0;
  int stems_row_press_y_ = 0;
  bool stems_row_drag_decided_ = false;
  bool stems_row_is_seek_ = false;
  std::vector<std::string> last_drive_signature_;
  std::uint32_t next_drive_poll_ms_ = 2000u;
  bool drive_poll_inflight_ = false;
  int last_playhead_px_ = -1;
  int last_playhead_sec_ = -1;
  std::string editing_profile_id_;
  std::map<std::string, std::string> session_passwords_;
  Node pending_copy_node_{};
  bool pending_copy_dest_is_local_ = true;
  std::string pending_copy_dest_id_;
  std::string pending_copy_dest_label_;

  // Sequential FIFO copy queue state.
  struct CopyJob {
    RemoteSource* src = nullptr;
    Node node{};
    bool is_local_src = false;
    std::string src_local_root;
    bool is_local_dest = true;
    std::string dest_id;
    std::string dest_label;
    std::string dest_subpath;
    bool confirmed_overwrite = false;
  };
  std::deque<CopyJob> copy_queue_;
  bool copy_active_ = false;
  int copy_total_ = 0;
  int copy_done_ = 0;
  int copy_failed_ = 0;
  std::string copy_active_name_;
  float copy_active_ratio_ = 0.0f;
  std::atomic<bool> copy_cancel_requested_{false};
  bool exit_after_copies_ = false;
  bool qlink_overlay_visible_ = false;
  std::uint8_t qlink_touched_mask_ = 0;
  int qlink_pitch_accum_ = 0;
  std::uint32_t qlink_hide_due_ms_ = 0;
  std::uint32_t status_clear_due_ms_ = 0;
  bool status_is_error_ = false;
  static constexpr std::uint32_t kQlinkUiMinIntervalMs = 50u;
  bool transport_ui_dirty_ = false;
  bool qlink_overlay_dirty_ = false;
  bool waveform_seek_dirty_ = false;
  bool has_flushed_qlink_ui_ = false;
  std::uint32_t last_qlink_ui_flush_ms_ = 0;
  std::uint64_t qlink_ui_flush_count_ = 0;
  bool pending_seek_apply_ = false;
  float pending_seek_ratio_ = 0.0f;
  std::uint32_t last_seek_apply_ms_ = 0;
  std::uint32_t last_seek_settle_until_ms_ = 0;
  std::uint32_t last_copy_progress_ui_ms_ = 0;
  // Dirty-check caches so LVGL never redraws unchanged transport/overlay widgets.
  int last_ui_warp_on_ = -1;
  int last_ui_low_conf_ = -1;
  int last_ui_bpm_ = -999;
  int last_ui_pitch_ = -999;
  int last_ui_vol_pct_ = -999;
  int last_ui_playing_ = -1;
  int last_ui_loop_ = -1;
  int last_ui_key_warp_ = -1;
  int last_ui_save_enabled_ = -1;
  std::string last_ui_detected_key_ = "__UNINIT__";
  int last_ql_seek_ds_ = -999;
  int last_ql_bpm_ = -999;
  int last_ql_pitch_ = -999;
  int last_ql_vol_pct_ = -999;
  int last_ql_warp_on_ = -1;
  int last_ql_bank_ = -1;
  int last_ql_start_ds_ = -999;
  int last_ql_end_ds_ = -999;
  int last_ql_zoom_x10_ = -999;

  // Browser waveform S/E trim & zoom state (persisted per sample).
  float browse_start_ratio_ = 0.0f;
  float browse_end_ratio_ = 1.0f;
  float browse_view_start_ = 0.0f;
  float browse_view_end_ = 1.0f;
  StemsZoomAnchor browse_zoom_anchor_ = StemsZoomAnchor::Playhead;
  int browse_wave_drag_mode_ = 0;  // 0=none, 1=S, 2=E, 3=seek
  bool trim_save_pending_ = false;
  std::uint32_t trim_save_due_ms_ = 0;
  std::vector<WaveformPeak> stems_vis_peaks_;
  std::string stems_vis_peaks_node_id_;
  float stems_vis_peaks_vs_ = -1.0f;
  float stems_vis_peaks_ve_ = -1.0f;
  int stems_vis_peaks_bars_ = 0;
  float browse_pan_start_vs_ = 0.0f;
  int stems_press_x_ = 0;
  float stems_pan_start_vs_ = 0.0f;
  bool stems_pan_decided_ = false;
  std::string wf_draw_ck_;
  std::vector<WaveformPeak> wf_draw_peaks_;
  float wf_draw_file_peak_ = 0.0f;
  TickProfile last_tick_profile_{};
  bool stems_controls_dirty_ = false;
  bool stems_wave_dirty_ = false;
  bool stems_list_dirty_ = false;
  bool stems_rebake_pending_ = false;
  std::uint32_t stems_rebake_due_ms_ = 0;
  std::atomic<bool> stems_worker_running_{false};

  // Stems screen & separation state.
  struct SaveModalReturnState {
    bool valid = false;
    UiScreen active_screen = UiScreen::Browse;
    int selected_index = -1;
    int browse_scroll_y = 0;
    int stems_scroll_y = 0;
    float seek_ratio = 0.0f;
    double last_stopped_ratio = 0.0;
    float browse_start_ratio = 0.0f;
    float browse_end_ratio = 1.0f;
    float browse_view_start = 0.0f;
    float browse_view_end = 1.0f;
    float stems_start_ratio = 0.0f;
    float stems_end_ratio = 1.0f;
    float stems_view_start = 0.0f;
    float stems_view_end = 1.0f;
    std::vector<float> stem_playheads;
    QLinkBank qlink_bank = QLinkBank::Bank1;
    int stems_selected_idx = -1;
    void* focused_obj = nullptr;
  };
  SaveModalReturnState save_modal_return_{};
  int copy_dest_focus_idx_ = -1;
  bool copy_creating_folder_ = false;
  std::string copy_dest_error_;
  CopyDestPurpose copy_dest_purpose_ = CopyDestPurpose::CopyFile;
  std::size_t stems_save_target_idx_ = 0;
  int stems_selected_idx_ = -1;
  QLinkBank qlink_bank_ = QLinkBank::Bank1;
  StemsZoomAnchor stems_zoom_anchor_ = StemsZoomAnchor::Playhead;
  StemsCallerState stems_caller_{};
  std::shared_ptr<RemoteSource> stems_source_hold_;
  std::string stems_source_key_;
  std::string stems_badge_label_;
  bool stems_src_is_local_ = true;
  std::string stems_src_profile_id_;
  std::string stems_src_local_root_;
  Node stems_node_{};
  bool stems_has_sample_ = false;
  bool stems_decoding_ = false;
  bool stems_separating_ = false;
  bool stems_baking_ = false;
  bool stems_source_solo_ = true;
  std::string stems_playing_stem_id_;
  std::string stems_session_dir_;
  bool stems_need_reseparate_ = false;
  std::atomic<bool> stems_cancel_requested_{false};
  StereoFloatBuffer stems_source_decoded_{};
  AudioMetadata stems_source_meta_{};
  SampleMusicalInfo stems_source_info_{};
  std::vector<WaveformPeak> stems_source_peaks_;
  float stems_start_ratio_ = 0.0f;
  float stems_end_ratio_ = 1.0f;
  float stems_view_start_ = 0.0f;
  float stems_view_end_ = 1.0f;
  int stems_wave_drag_mode_ = 0;  // 0=none, 1=S, 2=E, 3=scrub
  std::vector<StemModelStatus> stems_model_catalog_;
  std::vector<StemModelSpec> stems_catalog_specs_;
  RuntimeLibrarySpec stems_runtime_spec_;
  StemModelStatus stems_runtime_status_;
  std::vector<std::string> stems_algo_ids_;
  std::vector<StagedStem> stems_outputs_;
  std::vector<void*> stems_row_widgets_;
  std::vector<void*> stems_wf_widgets_;
  int stems_row_drag_mode_ = 0;  // 0=seek/pan, 1=S, 2=E
  float stems_progress_ = 0.0f;
  std::string stems_progress_stage_;
  std::string stems_footer_status_;
  std::thread stem_worker_thread_;
  std::thread model_dl_thread_;
  std::thread manifest_fetch_thread_;
  std::thread update_worker_thread_;
  std::thread uninstall_thread_;
  std::atomic<bool> model_dl_active_{false};
  std::atomic<bool> model_dl_cancel_{false};
  std::atomic<bool> manifest_fetch_active_{false};
  std::atomic<bool> manifest_fetch_cancel_{false};
  std::atomic<bool> update_busy_{false};
  std::atomic<bool> update_cancel_{false};
  bool update_checked_once_ = false;
  bool update_available_ = false;
  bool update_downloading_ = false;
  bool update_staged_ready_ = false;
  bool update_reboot_mpc_req_ = false;
  bool update_rolled_back_ = false;
  float update_dl_progress_ = 0.0f;
  std::string update_status_text_ = "Up to date";
  std::optional<ReleaseInfo> latest_release_;
  bool stems_manifest_checked_once_ = false;
  std::string model_dl_active_id_;
  float model_dl_progress_ = 0.0f;
  std::string model_dl_status_;
  std::uint32_t last_stems_playhead_ms_ = 0;
  StemsGuardAction stems_guard_action_ = StemsGuardAction::None;
  bool stems_confirm_is_long_warn_ = false;
  std::string stems_pending_dl_model_id_;
  std::function<void()> stems_pending_nav_;

  StemsPickMode stems_pick_mode_ = StemsPickMode::RootList;
  StemsPickMode stems_pick_return_mode_ = StemsPickMode::RootList;
  PickerFilter picker_filter_ = PickerFilter::AudioSamples;
  std::string stems_pick_entry_dir_;
  bool stems_pick_folders_ = false;
  bool stems_pick_is_local_ = true;
  std::string stems_pick_root_id_;
  std::string stems_pick_label_;
  std::string stems_pick_cur_dir_;
  std::string stems_pick_tag_key_;
  std::string stems_pick_tag_name_;
  std::vector<Node> stems_pick_entries_;
  std::uint64_t stems_pick_gen_ = 0;
  std::string stems_pick_selected_id_;
  std::string stems_pick_last_tap_id_;
  std::uint32_t stems_pick_last_tap_ms_ = 0;

  // Lightweight inline waveform peak + metadata cache (~1.1 KB/file, capped).
  mutable std::mutex peak_mutex_;
  std::unordered_map<std::string, PeakCacheEntry> peak_cache_;
  std::deque<std::string> peak_lru_;
  static constexpr std::size_t kMaxPeakCacheEntries = 1024;

  // Serialized priority worker (single thread -> zero concurrent smb2_context* calls).
  // Separate audio_thread_ streams decoded RAM buffers to ALSA without blocking I/O.
  struct PeakJob {
    RemoteSource* source = nullptr;
    std::shared_ptr<RemoteSource> source_hold;
    std::string source_key;
    Node node;
    std::uint64_t generation = 0;
  };
  std::mutex ui_queue_mutex_;
  std::vector<std::function<void()>> ui_updates_;
  std::mutex worker_mutex_;
  std::condition_variable worker_cv_;
  std::deque<std::function<void()>> high_prio_jobs_;
  std::vector<PeakJob> peak_jobs_;
  bool worker_stop_ = false;
  std::atomic<bool> worker_busy_{false};
  std::atomic<std::uint64_t> nav_generation_{0};
  std::thread worker_thread_;
  std::thread audio_thread_;
  std::mutex settings_io_mutex_;
  std::condition_variable settings_io_cv_;
  std::optional<AppSettings> pending_async_settings_;
  std::string settings_io_path_;
  bool settings_io_stop_ = false;
  std::thread settings_io_thread_;

  // Virtualized list row pool (constant ~16 rows for 500+ audio files).
  struct RowSlot {
    void* btn = nullptr;
    void* icon = nullptr;
    void* name = nullptr;
    void* tags_lbl = nullptr;
    void* meta = nullptr;
    void* tag_btn = nullptr;
    void* stems_btn = nullptr;
    void* tag_ren_btn = nullptr;
    void* tag_del_btn = nullptr;
    void* star_btn = nullptr;
    void* wave_strip = nullptr;
    int bound_index = -1;
    std::string bound_node_id;
  };
  std::vector<RowSlot> row_pool_;
  std::vector<int> row_offsets_;
  std::vector<int> row_heights_;
  int total_list_height_ = 0;
  int last_first_visible_ = 0;
  int last_last_visible_ = 0;
  void* file_list_spacer_ = nullptr;

  // LVGL widget pointers (opaque in header so tests build without LVGL headers).
  std::vector<std::uint8_t> framebuffer_;
  void* lv_disp_ = nullptr;
  void* ind_ctx_ = nullptr;
  void* side_drives_box_ = nullptr;
  void* side_mounts_box_ = nullptr;
  void* side_btn_favorites_ = nullptr;
  void* side_btn_tags_ = nullptr;
  void* side_btn_stems_ = nullptr;
  void* side_btn_mounts_ = nullptr;
  void* side_btn_web_ = nullptr;
  void* side_btn_diag_ = nullptr;
  void* side_btn_settings_ = nullptr;
  void* side_settings_badge_ = nullptr;

  void* browse_breadcrumb_bar_ = nullptr;
  void* browse_view_btn_label_ = nullptr;
  void* back_btn_ = nullptr;
  void* tags_new_btn_ = nullptr;
  void* search_ta_ = nullptr;
  void* search_clear_btn_ = nullptr;
  void* copy_btn_ = nullptr;
  void* save_btn_ = nullptr;
  void* status_label_ = nullptr;
  void* copy_queue_label_ = nullptr;
  void* copy_progress_bar_ = nullptr;
  void* warp_label_ = nullptr;
  void* panel_browse_ = nullptr;
  void* panel_stems_ = nullptr;
  void* panel_mounts_ = nullptr;
  void* panel_web_ = nullptr;
  void* panel_diag_ = nullptr;
  void* panel_settings_ = nullptr;
  void* file_list_ = nullptr;
  void* mount_list_ = nullptr;
  void* mount_form_title_ = nullptr;
  void* mount_host_ta_ = nullptr;
  void* mount_share_ta_ = nullptr;
  void* mount_subpath_ta_ = nullptr;
  void* mount_user_ta_ = nullptr;
  void* mount_pass_ta_ = nullptr;
  void* mount_pass_eye_btn_ = nullptr;
  void* mount_pass_eye_label_ = nullptr;
  void* mount_kind_dd_ = nullptr;
  void* mount_guest_sw_ = nullptr;
  void* mount_save_btn_label_ = nullptr;
  void* mount_cancel_edit_btn_ = nullptr;
  void* mount_status_label_ = nullptr;
  void* vault_pin_ta_ = nullptr;
  void* vault_pin_eye_label_ = nullptr;
  void* vault_auto_sw_ = nullptr;
  void* vault_status_label_ = nullptr;
  void* boot_auto_sw_ = nullptr;
  void* boot_save_sw_ = nullptr;
  void* web_status_label_ = nullptr;
  void* web_url_label_ = nullptr;
  void* web_lan_label_ = nullptr;
  void* web_lan_sw_ = nullptr;
  void* diag_text_label_ = nullptr;
  void* diag_midi_label_ = nullptr;
  void* diag_conn_history_label_ = nullptr;
  void* settings_ver_label_ = nullptr;
  void* settings_status_label_ = nullptr;
  void* settings_prog_bar_ = nullptr;
  void* settings_check_btn_ = nullptr;
  void* settings_apply_btn_ = nullptr;
  void* settings_apply_btn_label_ = nullptr;
  void* settings_notif_sw_ = nullptr;
  void* settings_auto_sw_ = nullptr;
  void* settings_show_system_sw_ = nullptr;
  void* modal_uninstall_ = nullptr;
  void* modal_uninstall_msg_ = nullptr;
  void* modal_uninstall_bar_ = nullptr;
  void* modal_uninstall_keep_btn_ = nullptr;
  void* modal_uninstall_purge_btn_ = nullptr;
  void* modal_uninstall_cancel_btn_ = nullptr;
  void* modal_reboot_ = nullptr;
  void* play_btn_ = nullptr;
  void* play_btn_label_ = nullptr;
  void* loop_btn_ = nullptr;
  void* loop_btn_label_ = nullptr;
  void* key_btn_ = nullptr;
  void* key_btn_label_ = nullptr;
  void* detected_key_label_ = nullptr;
  void* warp_btn_ = nullptr;
  void* warp_btn_label_ = nullptr;
  void* bpm_label_ = nullptr;
  void* pitch_label_ = nullptr;
  void* vol_label_ = nullptr;
  void* bpm_arc_ = nullptr;
  void* pitch_arc_ = nullptr;
  void* vol_arc_ = nullptr;
  void* modal_bpm_ = nullptr;
  void* modal_bpm_ta_ = nullptr;
  void* keyboard_ = nullptr;
  void* kb_panel_ = nullptr;
  void* kb_input_ta_ = nullptr;
  void* kb_clear_btn_ = nullptr;
  bool kb_select_all_pending_ = false;
  void* active_kb_panel_ = nullptr;
  void* modal_copy_dest_ = nullptr;
  void* modal_copy_title_ = nullptr;
  void* modal_copy_path_ = nullptr;
  void* modal_copy_new_folder_btn_ = nullptr;
  void* modal_copy_back_btn_ = nullptr;
  void* modal_copy_here_btn_ = nullptr;
  void* modal_copy_dest_list_ = nullptr;
  void* modal_copy_name_ta_ = nullptr;
  void* modal_copy_folder_ta_ = nullptr;
  void* modal_copy_vault_chk_ = nullptr;
  void* modal_copy_overwrite_ = nullptr;
  void* modal_copy_overwrite_label_ = nullptr;
  void* modal_exit_copy_guard_ = nullptr;
  void* modal_exit_copy_guard_label_ = nullptr;
  void* modal_tag_picker_ = nullptr;
  void* modal_tag_picker_title_ = nullptr;
  void* modal_tag_picker_list_ = nullptr;
  void* modal_tag_name_ = nullptr;
  void* modal_tag_name_title_ = nullptr;
  void* modal_tag_name_ta_ = nullptr;
  void* modal_tag_del_confirm_ = nullptr;
  void* modal_tag_del_confirm_label_ = nullptr;
  void* qlink_overlay_ = nullptr;
  void* qlink_bank_label_ = nullptr;
  void* qlink_title_1_ = nullptr;
  void* qlink_title_2_ = nullptr;
  void* qlink_title_3_ = nullptr;
  void* qlink_title_4_ = nullptr;
  void* qlink_seek_arc_ = nullptr;
  void* qlink_seek_val_ = nullptr;
  void* qlink_bpm_arc_ = nullptr;
  void* qlink_bpm_val_ = nullptr;
  void* qlink_pitch_arc_ = nullptr;
  void* qlink_pitch_val_ = nullptr;
  void* qlink_vol_arc_ = nullptr;
  void* qlink_vol_val_ = nullptr;
  void* stems_back_btn_ = nullptr;
  void* stems_source_badge_ = nullptr;
  void* stems_sample_label_ = nullptr;
  void* stems_change_btn_ = nullptr;
  void* stems_wave_panel_ = nullptr;
  void* stems_algo_dd_ = nullptr;
  void* stems_models_btn_ = nullptr;
  void* stems_quality_btn_ = nullptr;
  void* stems_quality_btn_label_ = nullptr;
  void* stems_prog_bar_ = nullptr;
  void* stems_prog_lbl_ = nullptr;
  void* stems_cancel_btn_ = nullptr;
  void* stems_sep_btn_ = nullptr;
  void* stems_sep_btn_label_ = nullptr;
  void* stems_output_list_ = nullptr;
  void* stems_footer_status_lbl_ = nullptr;
  void* stems_save_all_btn_ = nullptr;
  void* modal_stems_models_ = nullptr;
  void* modal_stems_models_list_ = nullptr;
  void* modal_stems_models_status_ = nullptr;
  void* modal_stems_models_bar_ = nullptr;
  void* modal_stems_picker_ = nullptr;
  void* modal_stems_picker_title_ = nullptr;
  void* modal_stems_picker_path_ = nullptr;
  void* modal_stems_picker_back_btn_ = nullptr;
  void* modal_stems_picker_list_ = nullptr;
  void* modal_stems_confirm_ = nullptr;
  void* modal_stems_confirm_label_ = nullptr;
  void* modal_stems_confirm_ok_btn_ = nullptr;
  void* modal_stems_confirm_ok_lbl_ = nullptr;
};

}  // namespace cratebridge
