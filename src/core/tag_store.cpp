#include "core/tag_store.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <random>
#include <set>

#include "core/file_atomic.hpp"
#include "core/path_safety.hpp"

namespace cratebridge {

namespace {
using json = nlohmann::json;
namespace fs = std::filesystem;

constexpr std::size_t kMaxTagJsonBytes = 8u * 1024u * 1024u;
constexpr std::size_t kMaxTagNameLen = 48u;

std::string to_lower_ascii(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

std::string trim_ascii(const std::string& s) {
  std::size_t b = 0;
  while (b < s.size() && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
  std::size_t e = s.size();
  while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
  return s.substr(b, e - b);
}

std::int64_t wall_clock_ms() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

std::string basename_of_rel(const std::string& rel) {
  auto slash = rel.find_last_of('/');
  return (slash == std::string::npos) ? rel : rel.substr(slash + 1);
}

std::string canonical_subpath_clean(std::string s) {
  std::replace(s.begin(), s.end(), '\\', '/');
  while (!s.empty() && s.front() == '/') s.erase(s.begin());
  while (!s.empty() && s.back() == '/') s.pop_back();
  return s;
}

}  // namespace

const std::vector<std::string>& TagStore::starter_presets() {
  static const std::vector<std::string> kPresets = {
      "Drums", "Kicks", "Snares", "Hats", "Bass",
      "Loops", "Chords", "Vocals", "FX",
  };
  return kPresets;
}

std::string TagStore::normalize_tag_display(const std::string& raw) {
  std::string out;
  out.reserve(raw.size());
  bool prev_space = true;
  for (unsigned char ch : raw) {
    if (ch < 0x20 || ch == 0x7F) continue;
    if (std::isspace(ch)) {
      if (!prev_space) {
        out.push_back(' ');
        prev_space = true;
      }
      continue;
    }
    if (out.empty() && ch == '#') {
      continue;
    }
    out.push_back(static_cast<char>(ch));
    prev_space = false;
  }
  while (!out.empty() && out.back() == ' ') out.pop_back();
  if (out.size() > kMaxTagNameLen) {
    out.resize(kMaxTagNameLen);
    while (!out.empty() && out.back() == ' ') out.pop_back();
  }
  return out;
}

std::string TagStore::normalize_tag_key(const std::string& raw) {
  return to_lower_ascii(normalize_tag_display(raw));
}

std::string TagStore::make_local_source_key(const std::string& drive_id_or_root) {
  std::string clean = trim_ascii(drive_id_or_root);
  return "local:" + clean;
}

std::string TagStore::make_smb_source_key(const std::string& host, const std::string& share) {
  return "smb:" + to_lower_ascii(trim_ascii(host)) + "/" +
         canonical_subpath_clean(share);
}

std::string TagStore::generate_store_id() {
  std::random_device rd;
  std::mt19937_64 rng(
      (static_cast<std::uint64_t>(rd()) << 32) ^
      static_cast<std::uint64_t>(
          std::chrono::steady_clock::now().time_since_epoch().count()));
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%016llx",
                static_cast<unsigned long long>(rng()));
  return std::string(buf);
}

std::int64_t TagStore::next_timestamp_ms(std::int64_t explicit_ms) {
  if (explicit_ms > 0) {
    if (explicit_ms > max_seen_ts_ms_) max_seen_ts_ms_ = explicit_ms;
    return explicit_ms;
  }
  std::int64_t now = wall_clock_ms();
  if (now <= max_seen_ts_ms_) now = max_seen_ts_ms_ + 1;
  max_seen_ts_ms_ = now;
  return now;
}

void TagStore::ensure_presets_seeded(std::int64_t timestamp_ms) {
  if (presets_seeded_) return;
  const std::int64_t ts = (timestamp_ms > 0) ? timestamp_ms : next_timestamp_ms(0);
  if (ts > max_seen_ts_ms_) max_seen_ts_ms_ = ts;
  for (const auto& name : starter_presets()) {
    const std::string key = normalize_tag_key(name);
    if (key.empty()) continue;
    if (catalog_.find(key) == catalog_.end()) {
      catalog_[key] = TagCatalogEntry{name, true, ts};
    }
  }
  presets_seeded_ = true;
}

std::string TagStore::resolve_or_register_source(const std::string& preferred_key,
                                                 bool is_local,
                                                 const std::string& host,
                                                 const std::string& share,
                                                 const std::string& drive_label,
                                                 const std::string& last_local_root,
                                                 const std::string& sidecar_store_id) {
  std::string matched_key;
  if (!sidecar_store_id.empty()) {
    for (const auto& kv : sources_) {
      if (!kv.second.store_id.empty() && kv.second.store_id == sidecar_store_id) {
        matched_key = kv.first;
        break;
      }
    }
  }
  if (matched_key.empty() && !preferred_key.empty()) {
    matched_key = preferred_key;
  }
  if (matched_key.empty()) {
    matched_key = is_local ? make_local_source_key(last_local_root)
                           : make_smb_source_key(host, share);
  }
  TagSourceRecord& rec = sources_[matched_key];
  rec.source_key = matched_key;
  rec.is_local = is_local;
  if (!host.empty()) rec.host = host;
  if (!share.empty()) rec.share = share;
  if (!drive_label.empty()) rec.drive_label = drive_label;
  if (!last_local_root.empty()) rec.last_local_root = last_local_root;
  if (!sidecar_store_id.empty()) rec.store_id = sidecar_store_id;
  else if (rec.store_id.empty()) rec.store_id = generate_store_id();
  return matched_key;
}

void TagStore::merge_catalog_entry(const std::string& raw_key,
                                   const std::string& raw_name,
                                   bool active,
                                   std::int64_t updated_ms) {
  std::string display = normalize_tag_display(raw_name.empty() ? raw_key : raw_name);
  std::string key = normalize_tag_key(raw_key.empty() ? display : raw_key);
  if (key.empty() || display.empty()) return;
  if (updated_ms > max_seen_ts_ms_) max_seen_ts_ms_ = updated_ms;

  auto it = catalog_.find(key);
  if (it == catalog_.end()) {
    catalog_[key] = TagCatalogEntry{display, active, updated_ms};
    return;
  }
  if (updated_ms > it->second.updated_ms ||
      (updated_ms == it->second.updated_ms && !active && it->second.active)) {
    it->second.name = display;
    it->second.active = active;
    it->second.updated_ms = updated_ms;
  }
}

void TagStore::merge_assignment(TagSourceRecord& src,
                                const std::string& rel_path,
                                const std::string& sample_name,
                                bool is_dir,
                                std::uint64_t size,
                                std::int64_t modified_unix,
                                const std::string& tag_key,
                                const std::string& tag_display_hint,
                                bool active,
                                std::int64_t updated_ms) {
  if (rel_path.empty() || tag_key.empty()) return;
  if (updated_ms > max_seen_ts_ms_) max_seen_ts_ms_ = updated_ms;

  TaggedSampleRecord& sr = src.entries[rel_path];
  sr.rel_path = rel_path;
  if (!sample_name.empty()) sr.name = sample_name;
  else if (sr.name.empty()) sr.name = basename_of_rel(rel_path);
  sr.is_dir = is_dir;
  if (size > 0) sr.size = size;
  if (modified_unix > 0) sr.modified_unix = modified_unix;

  auto it = sr.tags.find(tag_key);
  if (it == sr.tags.end() || updated_ms > it->second.updated_ms ||
      (updated_ms == it->second.updated_ms && !active && it->second.active)) {
    sr.tags[tag_key] = TagAssignment{active, updated_ms};
  }

  if (active) {
    auto cit = catalog_.find(tag_key);
    std::string disp = normalize_tag_display(tag_display_hint.empty() ? tag_key : tag_display_hint);
    if (disp.empty()) disp = tag_key;
    if (cit == catalog_.end()) {
      catalog_[tag_key] = TagCatalogEntry{disp, true, updated_ms};
    } else if (!cit->second.active && updated_ms > cit->second.updated_ms) {
      cit->second.active = true;
      cit->second.updated_ms = updated_ms;
    }
  }
}

Result<std::string> TagStore::create_tag(const std::string& raw_name, std::int64_t timestamp_ms) {
  std::string disp = normalize_tag_display(raw_name);
  std::string key = normalize_tag_key(disp);
  if (key.empty()) {
    return Result<std::string>::failure(
        Error::make(ErrorCode::InvalidPath, "Tag name cannot be empty"));
  }
  const std::int64_t ts = next_timestamp_ms(timestamp_ms);
  presets_seeded_ = true;
  auto it = catalog_.find(key);
  if (it != catalog_.end() && it->second.active) {
    return Result<std::string>::success(it->second.name);
  }
  catalog_[key] = TagCatalogEntry{disp, true, ts};
  return Result<std::string>::success(disp);
}

Error TagStore::rename_tag(const std::string& old_name_or_key,
                           const std::string& new_raw_name,
                           std::int64_t timestamp_ms) {
  const std::string old_key = normalize_tag_key(old_name_or_key);
  const std::string new_disp = normalize_tag_display(new_raw_name);
  const std::string new_key = normalize_tag_key(new_disp);
  if (old_key.empty() || new_key.empty()) {
    return Error::make(ErrorCode::InvalidPath, "Invalid tag name");
  }
  auto oit = catalog_.find(old_key);
  if (oit == catalog_.end() || !oit->second.active) {
    return Error::make(ErrorCode::NotFound, "Tag not found");
  }
  const std::int64_t ts = next_timestamp_ms(timestamp_ms);
  if (old_key == new_key) {
    oit->second.name = new_disp;
    oit->second.updated_ms = ts;
    return Error::success();
  }

  oit->second.active = false;
  oit->second.updated_ms = ts;
  catalog_[new_key] = TagCatalogEntry{new_disp, true, ts};

  for (auto& skv : sources_) {
    for (auto& ekv : skv.second.entries) {
      auto& tmap = ekv.second.tags;
      auto ait = tmap.find(old_key);
      if (ait != tmap.end()) {
        const bool was_active = ait->second.active;
        ait->second.active = false;
        ait->second.updated_ms = ts;
        if (was_active) {
          tmap[new_key] = TagAssignment{true, ts};
        }
      }
    }
  }
  return Error::success();
}

Error TagStore::delete_tag(const std::string& name_or_key, std::int64_t timestamp_ms) {
  const std::string key = normalize_tag_key(name_or_key);
  if (key.empty()) {
    return Error::make(ErrorCode::InvalidPath, "Tag name cannot be empty");
  }
  const std::int64_t ts = next_timestamp_ms(timestamp_ms);
  auto it = catalog_.find(key);
  if (it != catalog_.end()) {
    it->second.active = false;
    it->second.updated_ms = ts;
  } else {
    catalog_[key] = TagCatalogEntry{normalize_tag_display(name_or_key), false, ts};
  }
  for (auto& skv : sources_) {
    for (auto& ekv : skv.second.entries) {
      auto ait = ekv.second.tags.find(key);
      if (ait != ekv.second.tags.end() && ait->second.active) {
        ait->second.active = false;
        ait->second.updated_ms = ts;
      }
    }
  }
  return Error::success();
}

Error TagStore::set_sample_tag(const std::string& source_key,
                               const std::string& rel_path,
                               const std::string& tag_name,
                               bool active,
                               const std::string& sample_name,
                               bool is_dir,
                               std::uint64_t size,
                               std::int64_t modified_unix,
                               std::int64_t timestamp_ms) {
  if (source_key.empty()) {
    return Error::make(ErrorCode::InvalidPath, "Source key required");
  }
  auto norm = normalize_relative_path(rel_path);
  if (!norm.ok() || norm.value.empty()) {
    return Error::make(ErrorCode::InvalidPath, "Valid relative sample path required");
  }
  const std::string disp = normalize_tag_display(tag_name);
  const std::string tkey = normalize_tag_key(disp);
  if (tkey.empty()) {
    return Error::make(ErrorCode::InvalidPath, "Tag name cannot be empty");
  }
  const std::int64_t ts = next_timestamp_ms(timestamp_ms);
  presets_seeded_ = true;

  TagSourceRecord& src = sources_[source_key];
  src.source_key = source_key;
  if (src.store_id.empty()) src.store_id = generate_store_id();

  auto cit = catalog_.find(tkey);
  std::string hint = (cit != catalog_.end() && cit->second.active) ? cit->second.name : disp;
  if (active && (cit == catalog_.end() || !cit->second.active)) {
    catalog_[tkey] = TagCatalogEntry{hint, true, ts};
  }
  merge_assignment(src, norm.value, sample_name, is_dir, size, modified_unix,
                   tkey, hint, active, ts);
  return Error::success();
}

Error TagStore::toggle_sample_tag(const std::string& source_key,
                                  const std::string& rel_path,
                                  const std::string& tag_name,
                                  const std::string& sample_name,
                                  bool is_dir,
                                  std::uint64_t size,
                                  std::int64_t modified_unix,
                                  std::int64_t timestamp_ms) {
  bool currently_has = sample_has_tag(source_key, rel_path, tag_name);
  return set_sample_tag(source_key, rel_path, tag_name, !currently_has,
                        sample_name, is_dir, size, modified_unix, timestamp_ms);
}

bool TagStore::sample_has_tag(const std::string& source_key,
                              const std::string& rel_path,
                              const std::string& tag_name_or_key) const {
  const std::string tkey = normalize_tag_key(tag_name_or_key);
  if (source_key.empty() || tkey.empty()) return false;
  auto cit = catalog_.find(tkey);
  if (cit == catalog_.end() || !cit->second.active) return false;

  auto norm = normalize_relative_path(rel_path);
  if (!norm.ok() || norm.value.empty()) return false;

  auto sit = sources_.find(source_key);
  if (sit == sources_.end()) return false;
  auto eit = sit->second.entries.find(norm.value);
  if (eit == sit->second.entries.end()) return false;
  auto ait = eit->second.tags.find(tkey);
  return ait != eit->second.tags.end() && ait->second.active;
}

std::vector<std::string> TagStore::tags_for_sample(const std::string& source_key,
                                                   const std::string& rel_path) const {
  std::vector<std::string> out;
  if (source_key.empty()) return out;
  auto norm = normalize_relative_path(rel_path);
  if (!norm.ok() || norm.value.empty()) return out;

  auto sit = sources_.find(source_key);
  if (sit == sources_.end()) return out;
  auto eit = sit->second.entries.find(norm.value);
  if (eit == sit->second.entries.end()) return out;

  for (const auto& tkv : eit->second.tags) {
    if (!tkv.second.active) continue;
    auto cit = catalog_.find(tkv.first);
    if (cit != catalog_.end() && cit->second.active) {
      out.push_back(cit->second.name);
    }
  }
  std::sort(out.begin(), out.end(), [](const std::string& a, const std::string& b) {
    std::string la = to_lower_ascii(a);
    std::string lb = to_lower_ascii(b);
    return (la != lb) ? (la < lb) : (a < b);
  });
  return out;
}

std::string TagStore::format_tags_inline(const std::string& source_key,
                                         const std::string& rel_path) const {
  auto tags = tags_for_sample(source_key, rel_path);
  std::string out;
  for (std::size_t i = 0; i < tags.size(); ++i) {
    if (i > 0) out += "  ";
    out.push_back('#');
    out += tags[i];
  }
  return out;
}

std::vector<TagSummary> TagStore::list_all_tags() const {
  std::map<std::string, std::size_t> counts;
  for (const auto& ckv : catalog_) {
    if (ckv.second.active) counts[ckv.first] = 0;
  }
  for (const auto& skv : sources_) {
    for (const auto& ekv : skv.second.entries) {
      for (const auto& tkv : ekv.second.tags) {
        if (!tkv.second.active) continue;
        auto it = counts.find(tkv.first);
        if (it != counts.end()) {
          ++(it->second);
        }
      }
    }
  }
  std::vector<TagSummary> out;
  out.reserve(counts.size());
  for (const auto& kv : counts) {
    auto cit = catalog_.find(kv.first);
    if (cit == catalog_.end() || !cit->second.active) continue;
    out.push_back(TagSummary{kv.first, cit->second.name, kv.second});
  }
  std::sort(out.begin(), out.end(), [](const TagSummary& a, const TagSummary& b) {
    std::string la = to_lower_ascii(a.name);
    std::string lb = to_lower_ascii(b.name);
    return (la != lb) ? (la < lb) : (a.name < b.name);
  });
  return out;
}

std::vector<TagFavoriteFolder> TagStore::list_non_empty_tag_folders() const {
  std::vector<TagFavoriteFolder> out;
  for (const auto& ts : list_all_tags()) {
    if (ts.sample_count == 0) continue;
    auto samples = list_samples_for_tag(ts.key);
    if (samples.empty()) continue;
    TagFavoriteFolder f;
    f.tag_key = ts.key;
    f.folder_name = ts.name;
    f.samples = std::move(samples);
    out.push_back(std::move(f));
  }
  return out;
}

std::vector<TaggedSampleRef> TagStore::list_samples_for_tag(const std::string& name_or_key) const {
  std::vector<TaggedSampleRef> out;
  const std::string tkey = normalize_tag_key(name_or_key);
  if (tkey.empty()) return out;
  auto cit = catalog_.find(tkey);
  if (cit == catalog_.end() || !cit->second.active) return out;

  for (const auto& skv : sources_) {
    const auto& src = skv.second;
    for (const auto& ekv : src.entries) {
      const auto& rec = ekv.second;
      auto ait = rec.tags.find(tkey);
      if (ait == rec.tags.end() || !ait->second.active) continue;

      TaggedSampleRef r;
      r.source_key = src.source_key;
      r.is_local = src.is_local;
      r.host = src.host;
      r.share = src.share;
      r.drive_label = src.drive_label;
      r.last_local_root = src.last_local_root;
      r.store_id = src.store_id;
      r.rel_path = rec.rel_path;
      r.name = rec.name.empty() ? basename_of_rel(rec.rel_path) : rec.name;
      r.is_dir = rec.is_dir;
      r.size = rec.size;
      r.modified_unix = rec.modified_unix;
      r.active_tags = tags_for_sample(src.source_key, rec.rel_path);
      out.push_back(std::move(r));
    }
  }
  std::sort(out.begin(), out.end(), [](const TaggedSampleRef& a, const TaggedSampleRef& b) {
    std::string la = to_lower_ascii(a.name);
    std::string lb = to_lower_ascii(b.name);
    if (la != lb) return la < lb;
    return a.rel_path < b.rel_path;
  });
  return out;
}

bool TagStore::matches_search(const std::string& source_key,
                              const std::string& rel_path,
                              const std::string& item_name,
                              const std::string& query) const {
  std::string q = trim_ascii(query);
  if (q.empty()) return true;

  auto tags = tags_for_sample(source_key, rel_path);
  if (q[0] == '#') {
    std::string want = normalize_tag_key(q.substr(1));
    if (want.empty()) return !tags.empty();
    for (const auto& t : tags) {
      if (normalize_tag_key(t) == want) return true;
    }
    return false;
  }

  const std::string qlow = to_lower_ascii(q);
  if (to_lower_ascii(item_name).find(qlow) != std::string::npos) {
    return true;
  }
  for (const auto& t : tags) {
    if (to_lower_ascii(t).find(qlow) != std::string::npos) return true;
  }
  return false;
}

namespace {

json catalog_to_json(const std::map<std::string, TagCatalogEntry>& catalog) {
  json jcat = json::object();
  for (const auto& kv : catalog) {
    jcat[kv.first] = {
        {"name", kv.second.name},
        {"active", kv.second.active},
        {"updated_ms", kv.second.updated_ms},
    };
  }
  return jcat;
}

json entries_to_json(const std::map<std::string, TaggedSampleRecord>& entries) {
  json jent = json::object();
  for (const auto& ekv : entries) {
    if (ekv.second.tags.empty()) continue;
    json jtags = json::object();
    for (const auto& tkv : ekv.second.tags) {
      jtags[tkv.first] = {
          {"active", tkv.second.active},
          {"updated_ms", tkv.second.updated_ms},
      };
    }
    jent[ekv.first] = {
        {"name", ekv.second.name},
        {"is_dir", ekv.second.is_dir},
        {"size", ekv.second.size},
        {"modified_unix", ekv.second.modified_unix},
        {"tags", std::move(jtags)},
    };
  }
  return jent;
}

}  // namespace

Error TagStore::save_to_file(const std::string& path) const {
  return atomic_write_text_file(path, export_bundle_json());
}

Result<TagStore> TagStore::load_from_file(const std::string& path) {
  std::ifstream ifs(path);
  if (!ifs) {
    return Result<TagStore>::failure(
        Error::make(ErrorCode::NotFound, "Tags file not found"));
  }
  std::string body((std::istreambuf_iterator<char>(ifs)),
                   std::istreambuf_iterator<char>());
  TagStore store;
  auto res = store.import_bundle_json(body);
  if (!res.ok()) {
    return Result<TagStore>::failure(res.error);
  }
  return Result<TagStore>::success(std::move(store));
}

std::string TagStore::export_sidecar_json(const std::string& source_key) const {
  json j;
  j["version"] = 1;
  auto sit = sources_.find(source_key);
  j["store_id"] = (sit != sources_.end()) ? sit->second.store_id : std::string{};
  j["catalog"] = catalog_to_json(catalog_);
  j["entries"] = (sit != sources_.end()) ? entries_to_json(sit->second.entries) : json::object();
  return j.dump(2) + '\n';
}

Result<bool> TagStore::merge_sidecar_json(const std::string& source_key,
                                          const std::string& json_str,
                                          bool* out_local_changed) {
  if (out_local_changed) *out_local_changed = false;
  if (source_key.empty()) {
    return Result<bool>::failure(Error::make(ErrorCode::InvalidPath, "Source key required"));
  }
  if (json_str.size() > kMaxTagJsonBytes) {
    return Result<bool>::failure(Error::make(ErrorCode::ProtocolError, "Tag sidecar too large"));
  }
  json j = json::parse(json_str, nullptr, false);
  if (j.is_discarded() || !j.is_object()) {
    return Result<bool>::failure(Error::make(ErrorCode::ProtocolError, "Invalid tag sidecar JSON"));
  }

  TagSourceRecord& src = sources_[source_key];
  src.source_key = source_key;
  if (j.contains("store_id") && j["store_id"].is_string()) {
    const std::string sid = trim_ascii(j["store_id"].get<std::string>());
    if (!sid.empty()) src.store_id = sid;
  }
  if (src.store_id.empty()) src.store_id = generate_store_id();

  const std::string before = export_bundle_json();

  if (j.contains("catalog") && j["catalog"].is_object()) {
    for (auto it = j["catalog"].begin(); it != j["catalog"].end(); ++it) {
      if (!it.value().is_object()) continue;
      merge_catalog_entry(it.key(),
                          it.value().value("name", it.key()),
                          it.value().value("active", true),
                          it.value().value("updated_ms", static_cast<std::int64_t>(0)));
    }
    presets_seeded_ = true;
  }

  if (j.contains("entries") && j["entries"].is_object()) {
    for (auto eit = j["entries"].begin(); eit != j["entries"].end(); ++eit) {
      if (!eit.value().is_object()) continue;
      auto norm = normalize_relative_path(eit.key());
      if (!norm.ok() || norm.value.empty()) continue;

      const std::string& rel = norm.value;
      const std::string sname = eit.value().value("name", basename_of_rel(rel));
      const bool is_dir = eit.value().value("is_dir", false);
      const std::uint64_t fsz = eit.value().value("size", static_cast<std::uint64_t>(0));
      const std::int64_t fmt = eit.value().value("modified_unix", static_cast<std::int64_t>(0));
      if (eit.value().contains("tags") && eit.value()["tags"].is_object()) {
        const auto& jt = eit.value()["tags"];
        for (auto tit = jt.begin(); tit != jt.end(); ++tit) {
          if (!tit.value().is_object()) continue;
          std::string tkey = normalize_tag_key(tit.key());
          if (tkey.empty()) continue;
          merge_assignment(src, rel, sname, is_dir, fsz, fmt,
                           tkey, tit.key(),
                           tit.value().value("active", true),
                           tit.value().value("updated_ms", static_cast<std::int64_t>(0)));
        }
      }
    }
  }

  const std::string after = export_bundle_json();
  if (out_local_changed) *out_local_changed = (before != after);

  // Remote needs update whenever local merged catalog/entries differ from what
  // was just read from remote sidecar (compare canonical parsed objects).
  json local_sidecar = json::parse(export_sidecar_json(source_key), nullptr, false);
  bool remote_needs_write = true;
  if (!local_sidecar.is_discarded()) {
    // Compare catalog + entries + store_id cleanly.
    remote_needs_write =
        (local_sidecar["catalog"] != j.value("catalog", json::object())) ||
        (local_sidecar["entries"] != j.value("entries", json::object())) ||
        (local_sidecar["store_id"] != j.value("store_id", std::string{}));
  }
  return Result<bool>::success(remote_needs_write);
}

std::string TagStore::export_bundle_json() const {
  json j;
  j["version"] = 1;
  j["presets_seeded"] = presets_seeded_;
  j["catalog"] = catalog_to_json(catalog_);
  j["sources"] = json::object();
  for (const auto& skv : sources_) {
    j["sources"][skv.first] = {
        {"is_local", skv.second.is_local},
        {"host", skv.second.host},
        {"share", skv.second.share},
        {"drive_label", skv.second.drive_label},
        {"last_local_root", skv.second.last_local_root},
        {"store_id", skv.second.store_id},
        {"entries", entries_to_json(skv.second.entries)},
    };
  }
  return j.dump(2) + '\n';
}

Result<TagImportStats> TagStore::import_bundle_json(const std::string& json_str) {
  if (json_str.size() > kMaxTagJsonBytes) {
    return Result<TagImportStats>::failure(
        Error::make(ErrorCode::ProtocolError, "Tags JSON exceeds maximum size"));
  }
  json j = json::parse(json_str, nullptr, false);
  if (j.is_discarded() || !j.is_object()) {
    return Result<TagImportStats>::failure(
        Error::make(ErrorCode::ProtocolError, "Invalid tags JSON"));
  }

  TagImportStats stats;
  if (j.value("presets_seeded", false)) {
    presets_seeded_ = true;
  }

  if (j.contains("catalog") && j["catalog"].is_object()) {
    for (auto it = j["catalog"].begin(); it != j["catalog"].end(); ++it) {
      if (!it.value().is_object()) continue;
      merge_catalog_entry(it.key(),
                          it.value().value("name", it.key()),
                          it.value().value("active", true),
                          it.value().value("updated_ms", static_cast<std::int64_t>(0)));
      ++stats.tags_merged;
    }
    presets_seeded_ = true;
  }

  if (j.contains("sources") && j["sources"].is_object()) {
    for (auto sit = j["sources"].begin(); sit != j["sources"].end(); ++sit) {
      if (sit.key().empty() || !sit.value().is_object()) continue;
      const auto& js = sit.value();
      const std::string target_key = resolve_or_register_source(
          sit.key(),
          js.value("is_local", false),
          js.value("host", std::string{}),
          js.value("share", std::string{}),
          js.value("drive_label", std::string{}),
          js.value("last_local_root", std::string{}),
          js.value("store_id", std::string{}));
      TagSourceRecord& src = sources_[target_key];
      if (!js.contains("entries") || !js["entries"].is_object()) continue;
      const auto& jent = js["entries"];
      for (auto eit = jent.begin(); eit != jent.end(); ++eit) {
        if (!eit.value().is_object()) continue;
        auto norm = normalize_relative_path(eit.key());
        if (!norm.ok() || norm.value.empty()) {
          ++stats.paths_rejected;
          continue;
        }
        const std::string& rel = norm.value;
        const std::string sname = eit.value().value("name", basename_of_rel(rel));
        const bool is_dir = eit.value().value("is_dir", false);
        const std::uint64_t fsz = eit.value().value("size", static_cast<std::uint64_t>(0));
        const std::int64_t fmt = eit.value().value("modified_unix", static_cast<std::int64_t>(0));
        if (eit.value().contains("tags") && eit.value()["tags"].is_object()) {
          const auto& jt = eit.value()["tags"];
          for (auto tit = jt.begin(); tit != jt.end(); ++tit) {
            if (!tit.value().is_object()) continue;
            std::string tkey = normalize_tag_key(tit.key());
            if (tkey.empty()) continue;
            merge_assignment(src, rel, sname, is_dir, fsz, fmt,
                             tkey, tit.key(),
                             tit.value().value("active", true),
                             tit.value().value("updated_ms", static_cast<std::int64_t>(0)));
            ++stats.entries_merged;
          }
        }
      }
    }
  }
  return Result<TagImportStats>::success(stats);
}

}  // namespace cratebridge
