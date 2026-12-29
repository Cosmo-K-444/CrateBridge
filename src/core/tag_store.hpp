#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "core/error.hpp"

namespace cratebridge {

inline constexpr const char* kTagSidecarFilename = ".cratebridge-tags.json";

struct TagCatalogEntry {
  std::string name;
  bool active = true;
  std::int64_t updated_ms = 0;
};

struct TagAssignment {
  bool active = true;
  std::int64_t updated_ms = 0;
};

struct TaggedSampleRecord {
  std::string rel_path;
  std::string name;
  bool is_dir = false;
  std::uint64_t size = 0;
  std::int64_t modified_unix = 0;
  std::map<std::string, TagAssignment> tags;  // keyed by normalized tag key
};

struct TagSourceRecord {
  std::string source_key;
  bool is_local = false;
  std::string host;
  std::string share;
  std::string drive_label;
  std::string last_local_root;
  std::string store_id;
  std::map<std::string, TaggedSampleRecord> entries;  // keyed strictly by relative path
};

struct TagSummary {
  std::string key;
  std::string name;
  std::size_t sample_count = 0;
};

struct TaggedSampleRef {
  std::string source_key;
  bool is_local = false;
  std::string host;
  std::string share;
  std::string drive_label;
  std::string last_local_root;
  std::string store_id;
  std::string rel_path;
  std::string name;
  bool is_dir = false;
  std::uint64_t size = 0;
  std::int64_t modified_unix = 0;
  std::vector<std::string> active_tags;
};

struct TagFavoriteFolder {
  std::string tag_key;
  std::string folder_name;
  std::vector<TaggedSampleRef> samples;
};

struct TagImportStats {
  std::size_t tags_merged = 0;
  std::size_t entries_merged = 0;
  std::size_t paths_rejected = 0;
};

// Multi-MPC conflict-free tag store with last-write-wins timestamps, tombstones,
// portable relative-path sidecars (.cratebridge-tags.json), and search matching.
class TagStore {
 public:
  static const std::vector<std::string>& starter_presets();

  static std::string normalize_tag_display(const std::string& raw);
  static std::string normalize_tag_key(const std::string& raw);
  static std::string make_local_source_key(const std::string& drive_id_or_root);
  static std::string make_smb_source_key(const std::string& host, const std::string& share);
  static std::string generate_store_id();

  void ensure_presets_seeded(std::int64_t timestamp_ms = 0);

  // Source registration & resolution (never keyed by volatile local mount paths when store_id/UUID exists).
  std::string resolve_or_register_source(const std::string& preferred_key,
                                         bool is_local,
                                         const std::string& host,
                                         const std::string& share,
                                         const std::string& drive_label,
                                         const std::string& last_local_root,
                                         const std::string& sidecar_store_id = {});

  // Tag catalog CRUD (explicit timestamp_ms > 0 is primarily for deterministic tests).
  Result<std::string> create_tag(const std::string& raw_name, std::int64_t timestamp_ms = 0);
  Error rename_tag(const std::string& old_name_or_key,
                   const std::string& new_raw_name,
                   std::int64_t timestamp_ms = 0);
  Error delete_tag(const std::string& name_or_key, std::int64_t timestamp_ms = 0);

  // Assign / remove tag on a sample keyed by source_key + relative path.
  Error set_sample_tag(const std::string& source_key,
                       const std::string& rel_path,
                       const std::string& tag_name,
                       bool active,
                       const std::string& sample_name = {},
                       bool is_dir = false,
                       std::uint64_t size = 0,
                       std::int64_t modified_unix = 0,
                       std::int64_t timestamp_ms = 0);

  Error toggle_sample_tag(const std::string& source_key,
                          const std::string& rel_path,
                          const std::string& tag_name,
                          const std::string& sample_name = {},
                          bool is_dir = false,
                          std::uint64_t size = 0,
                          std::int64_t modified_unix = 0,
                          std::int64_t timestamp_ms = 0);

  // Queries for UI, VFS, and search filtering.
  std::vector<TagSummary> list_all_tags() const;
  std::vector<TagFavoriteFolder> list_non_empty_tag_folders() const;
  std::vector<TaggedSampleRef> list_samples_for_tag(const std::string& name_or_key) const;
  std::vector<std::string> tags_for_sample(const std::string& source_key,
                                           const std::string& rel_path) const;
  std::string format_tags_inline(const std::string& source_key,
                                 const std::string& rel_path) const;
  bool sample_has_tag(const std::string& source_key,
                      const std::string& rel_path,
                      const std::string& tag_name_or_key) const;
  bool matches_search(const std::string& source_key,
                      const std::string& rel_path,
                      const std::string& item_name,
                      const std::string& query) const;

  // Local cache persistence (<persist_dir>/cratebridge-tags.json).
  Error save_to_file(const std::string& path) const;
  static Result<TagStore> load_from_file(const std::string& path);

  // Portable per-source sidecar sync (.cratebridge-tags.json at SMB share / drive root).
  std::string export_sidecar_json(const std::string& source_key) const;
  Result<bool> merge_sidecar_json(const std::string& source_key,
                                  const std::string& json_str,
                                  bool* out_local_changed = nullptr);

  // Full portable export / import for Web Companion (:8765).
  std::string export_bundle_json() const;
  Result<TagImportStats> import_bundle_json(const std::string& json_str);

  const std::map<std::string, TagCatalogEntry>& catalog() const { return catalog_; }
  const std::map<std::string, TagSourceRecord>& sources() const { return sources_; }
  bool presets_seeded() const { return presets_seeded_; }

 private:
  std::int64_t next_timestamp_ms(std::int64_t explicit_ms);
  void merge_catalog_entry(const std::string& raw_key,
                           const std::string& raw_name,
                           bool active,
                           std::int64_t updated_ms);
  void merge_assignment(TagSourceRecord& src,
                        const std::string& rel_path,
                        const std::string& sample_name,
                        bool is_dir,
                        std::uint64_t size,
                        std::int64_t modified_unix,
                        const std::string& tag_key,
                        const std::string& tag_display_hint,
                        bool active,
                        std::int64_t updated_ms);

  bool presets_seeded_ = false;
  std::int64_t max_seen_ts_ms_ = 0;
  std::map<std::string, TagCatalogEntry> catalog_;
  std::map<std::string, TagSourceRecord> sources_;
};

}  // namespace cratebridge
