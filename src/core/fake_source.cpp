#include "core/fake_source.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>

#include "core/path_safety.hpp"

namespace cratebridge {

FakeSource::FakeSource(std::string label) : label_(std::move(label)) {
  add_directory("");
}

std::string FakeSource::parent_of(const std::string& path) {
  auto pos = path.find_last_of('/');
  if (pos == std::string::npos) return "";
  return path.substr(0, pos);
}

std::string FakeSource::basename_of(const std::string& path) {
  auto pos = path.find_last_of('/');
  if (pos == std::string::npos) return path;
  return path.substr(pos + 1);
}

void FakeSource::add_directory(const std::string& path, bool hidden) {
  auto norm = normalize_relative_path(path);
  if (!norm.ok()) return;
  const std::string& id = norm.value;
  Entry e;
  e.node.id = id;
  e.node.name = id.empty() ? label_ : basename_of(id);
  e.node.parent_id = id.empty() ? "" : parent_of(id);
  e.node.kind = id.empty() ? NodeKind::Root : NodeKind::Directory;
  e.node.hidden = hidden;
  entries_[id] = std::move(e);
}

void FakeSource::add_file(const std::string& path,
                          std::vector<std::uint8_t> bytes, bool hidden) {
  auto norm = normalize_relative_path(path);
  if (!norm.ok() || norm.value.empty()) return;
  const std::string& id = norm.value;
  std::string par = parent_of(id);
  if (entries_.find(par) == entries_.end()) {
    add_directory(par);
  }
  Entry e;
  e.node.id = id;
  e.node.name = basename_of(id);
  e.node.parent_id = par;
  e.node.kind = NodeKind::File;
  e.node.size = bytes.size();
  e.node.hidden = hidden;
  e.data = std::move(bytes);
  entries_[id] = std::move(e);
}

void FakeSource::set_fail_next(Error error) { injected_error_ = std::move(error); }
void FakeSource::set_connected_auth(AuthState state) { auth_ = state; }
void FakeSource::set_smb1_refused(bool refuse) { refuse_smb1_ = refuse; }

Error FakeSource::consume_injected_error() {
  if (!injected_error_.ok()) {
    Error e = std::move(injected_error_);
    injected_error_ = Error::success();
    return e;
  }
  return Error::success();
}

CapabilityFlags FakeSource::capabilities() const {
  return CapabilityFlags::Browse | CapabilityFlags::RangeRead |
         CapabilityFlags::SearchLocalIndex | CapabilityFlags::OfflineCache |
         CapabilityFlags::SaveWithOverwrite;
}

Error FakeSource::connect(const SourceProfile&, const ConnectionCredentials&) {
  Error inj = consume_injected_error();
  if (!inj.ok()) return inj;
  if (refuse_smb1_) {
    return Error::make(ErrorCode::Smb1Refused, "SMB1-only server refused by policy");
  }
  auth_ = AuthState::Ready;
  return Error::success();
}

void FakeSource::disconnect() { auth_ = AuthState::SignedOut; }

Result<ListResult> FakeSource::list(const Node& node, const ListOptions& options) {
  Error inj = consume_injected_error();
  if (!inj.ok()) return Result<ListResult>::failure(inj);
  if (auth_ != AuthState::Ready) {
    return Result<ListResult>::failure(
        Error::make(ErrorCode::AuthFailed, "Not connected"));
  }
  auto norm = normalize_relative_path(node.id);
  if (!norm.ok()) return Result<ListResult>::failure(norm.error);
  auto it = entries_.find(norm.value);
  if (it == entries_.end() ||
      (it->second.node.kind != NodeKind::Directory &&
       it->second.node.kind != NodeKind::Root)) {
    return Result<ListResult>::failure(
        Error::make(ErrorCode::NotFound, "Directory not found"));
  }

  std::vector<Node> all;
  for (const auto& kv : entries_) {
    if (kv.first.empty()) continue;
    if (kv.second.node.parent_id != norm.value) continue;
    if (kv.second.node.hidden && !options.show_hidden) continue;
    all.push_back(kv.second.node);
  }
  ListResult res;
  std::size_t start = std::min(options.offset, all.size());
  std::size_t end = std::min(start + options.limit, all.size());
  res.entries.assign(all.begin() + static_cast<std::ptrdiff_t>(start),
                     all.begin() + static_cast<std::ptrdiff_t>(end));
  res.has_more = end < all.size();
  return Result<ListResult>::success(std::move(res));
}

Result<NodeMetadata> FakeSource::stat(const Node& node) {
  Error inj = consume_injected_error();
  if (!inj.ok()) return Result<NodeMetadata>::failure(inj);
  auto norm = normalize_relative_path(node.id);
  if (!norm.ok()) return Result<NodeMetadata>::failure(norm.error);
  auto it = entries_.find(norm.value);
  if (it == entries_.end()) {
    return Result<NodeMetadata>::failure(
        Error::make(ErrorCode::NotFound, "Node not found"));
  }
  NodeMetadata meta;
  meta.node = it->second.node;
  return Result<NodeMetadata>::success(std::move(meta));
}

Result<std::vector<Node>> FakeSource::search(const std::string& query,
                                             const Node& scope,
                                             std::size_t max_results) {
  Error inj = consume_injected_error();
  if (!inj.ok()) return Result<std::vector<Node>>::failure(inj);
  auto norm = normalize_relative_path(scope.id);
  if (!norm.ok()) return Result<std::vector<Node>>::failure(norm.error);
  std::string q = query;
  std::transform(q.begin(), q.end(), q.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  std::vector<Node> out;
  for (const auto& kv : entries_) {
    if (kv.first.empty()) continue;
    if (!norm.value.empty() && kv.first.rfind(norm.value, 0) != 0) continue;
    std::string lower_name = kv.second.node.name;
    std::transform(lower_name.begin(), lower_name.end(), lower_name.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (q.empty() || lower_name.find(q) != std::string::npos) {
      out.push_back(kv.second.node);
      if (out.size() >= max_results) break;
    }
  }
  return Result<std::vector<Node>>::success(std::move(out));
}

Result<std::vector<std::uint8_t>> FakeSource::read_range(
    const Node& node, std::uint64_t offset, std::size_t length) {
  Error inj = consume_injected_error();
  if (!inj.ok()) return Result<std::vector<std::uint8_t>>::failure(inj);
  auto norm = normalize_relative_path(node.id);
  if (!norm.ok()) return Result<std::vector<std::uint8_t>>::failure(norm.error);
  auto it = entries_.find(norm.value);
  if (it == entries_.end() || it->second.node.kind != NodeKind::File) {
    return Result<std::vector<std::uint8_t>>::failure(
        Error::make(ErrorCode::NotFound, "File not found"));
  }
  const auto& data = it->second.data;
  if (offset >= data.size()) {
    return Result<std::vector<std::uint8_t>>::success({});
  }
  std::size_t avail = static_cast<std::size_t>(
      std::min<std::uint64_t>(length, data.size() - offset));
  return Result<std::vector<std::uint8_t>>::success(
      std::vector<std::uint8_t>(data.begin() + static_cast<std::ptrdiff_t>(offset),
                                data.begin() + static_cast<std::ptrdiff_t>(offset + avail)));
}

Error FakeSource::download(const Node& node, const std::string& local_dest_path,
                           ProgressCallback progress) {
  Error inj = consume_injected_error();
  if (!inj.ok()) return inj;
  auto norm = normalize_relative_path(node.id);
  if (!norm.ok()) return norm.error;
  auto it = entries_.find(norm.value);
  if (it == entries_.end() || it->second.node.kind != NodeKind::File) {
    return Error::make(ErrorCode::NotFound, "File not found");
  }
  std::ofstream ofs(local_dest_path, std::ios::binary);
  if (!ofs) return Error::make(ErrorCode::IoError, "Cannot open destination file");
  const auto& d = it->second.data;
  ofs.write(reinterpret_cast<const char*>(d.data()),
            static_cast<std::streamsize>(d.size()));
  if (progress) {
    progress(ProgressInfo{d.size(), d.size(), node.name});
  }
  return ofs.good() ? Error::success()
                    : Error::make(ErrorCode::IoError, "Failed writing destination");
}

Error FakeSource::upload_save(const Node& target_dir,
                              const std::string& file_name,
                              const std::vector<std::uint8_t>& data,
                              bool overwrite, ProgressCallback progress) {
  Error inj = consume_injected_error();
  if (!inj.ok()) return inj;
  auto name_ok = validate_single_filename(file_name);
  if (!name_ok.ok()) return name_ok.error;
  auto dir_norm = normalize_relative_path(target_dir.id);
  if (!dir_norm.ok()) return dir_norm.error;
  std::string path = dir_norm.value.empty() ? file_name : (dir_norm.value + "/" + file_name);
  auto it = entries_.find(path);
  if (it != entries_.end() && !overwrite) {
    return Error::make(ErrorCode::AlreadyExists,
                       "File exists and overwrite is false");
  }
  add_file(path, data);
  if (progress) {
    progress(ProgressInfo{data.size(), data.size(), file_name});
  }
  return Error::success();
}

}  // namespace cratebridge
