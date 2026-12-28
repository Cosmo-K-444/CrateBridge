#include "transfer/transfer_queue.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>

#include "core/path_safety.hpp"

namespace cratebridge {

namespace fs = std::filesystem;

std::string TransferQueue::compute_unique_name(const std::string& dir,
                                               const std::string& name) {
  fs::path p(name);
  std::string stem = p.stem().string();
  std::string ext = p.extension().string();
  for (int i = 1; i < 10000; ++i) {
    std::string candidate = stem + " (" + std::to_string(i) + ")" + ext;
    std::error_code ec;
    if (!fs::exists(fs::path(dir) / candidate, ec)) {
      return candidate;
    }
  }
  return stem + "_copy" + ext;
}

void TransferQueue::enqueue_copy(const Node& source_node,
                                 const std::string& local_dest_dir,
                                 const std::string& dest_name) {
  TransferItem item;
  item.id = "tx-" + std::to_string(next_id_++);
  item.source_node = source_node;
  item.dest_dir = local_dest_dir;
  item.dest_name = dest_name.empty() ? source_node.name : dest_name;
  item.bytes_total = source_node.size;
  items_.push_back(std::move(item));
}

void TransferQueue::execute_item(RemoteSource& source, TransferItem& item,
                                 ClashPolicy policy) {
  auto valid = validate_single_filename(item.dest_name);
  if (!valid.ok()) {
    item.state = TransferState::Failed;
    item.error_message = valid.error.message;
    return;
  }

  std::error_code ec;
  fs::create_directories(item.dest_dir, ec);
  if (ec) {
    item.state = TransferState::Failed;
    item.error_message = "Cannot create destination folder";
    return;
  }

  std::string target_name = item.dest_name;
  fs::path target_path = fs::path(item.dest_dir) / target_name;
  if (fs::exists(target_path, ec)) {
    if (policy == ClashPolicy::Skip) {
      item.state = TransferState::Skipped;
      item.final_dest_path = target_path.string();
      return;
    }
    if (policy == ClashPolicy::RenameIncoming) {
      target_name = compute_unique_name(item.dest_dir, item.dest_name);
      target_path = fs::path(item.dest_dir) / target_name;
    }
    // ClashPolicy::Overwrite proceeds to write .part then atomically rename over target.
  }

  item.final_dest_path = target_path.string();
  item.state = TransferState::Running;
  fs::path part_path = target_path.string() + ".part";

  Error err = source.read_to_file(item.source_node, part_path.string(), item.source_node.size);

  if (!err.ok()) {
    item.state = (err.code == ErrorCode::Cancelled) ? TransferState::Cancelled
                                                    : TransferState::Failed;
    item.error_message = err.message;
    item.partial_left_behind = fs::exists(part_path, ec);
    return;
  }

  // Size verification when source reported a non-zero size.
  auto copied_size = fs::file_size(part_path, ec);
  if (!ec && item.source_node.size > 0 && copied_size != item.source_node.size) {
    item.state = TransferState::Failed;
    item.error_message = "Size mismatch after copy";
    item.partial_left_behind = true;
    return;
  }

  // Commit local temporary .part file to final destination (never mutates source).
  fs::rename(part_path, target_path, ec);
  if (ec) {
    item.state = TransferState::Failed;
    item.error_message = "Failed finalizing destination file";
    item.partial_left_behind = fs::exists(part_path, ec);
    return;
  }

  item.bytes_done = copied_size;
  item.bytes_total = copied_size;
  item.partial_left_behind = false;
  item.state = TransferState::Completed;
}

void TransferQueue::run_all_copies(RemoteSource& source, ClashPolicy policy) {
  for (auto& item : items_) {
    if (item.state == TransferState::Pending) {
      execute_item(source, item, policy);
    }
  }
}

void TransferQueue::retry_failed(RemoteSource& source, ClashPolicy policy) {
  for (auto& item : items_) {
    if (item.state == TransferState::Failed || item.state == TransferState::Cancelled) {
      item.error_message.clear();
      execute_item(source, item, policy);
    }
  }
}

void TransferQueue::clear_completed() {
  std::vector<TransferItem> keep;
  for (auto& it : items_) {
    if (it.state != TransferState::Completed && it.state != TransferState::Skipped) {
      keep.push_back(std::move(it));
    }
  }
  items_ = std::move(keep);
}

Error TransferQueue::copy_to_local(RemoteSource& source, const Node& source_node,
                                   const std::string& local_dest_dir,
                                   const std::string& dest_name, bool overwrite) {
  std::string fname = dest_name.empty() ? source_node.name : dest_name;
  auto valid = validate_single_filename(fname);
  if (!valid.ok()) return valid.error;

  std::error_code ec;
  fs::create_directories(local_dest_dir, ec);
  if (ec) {
    return Error::make(ErrorCode::IoError, "Cannot create destination folder");
  }

  fs::path target_path = fs::path(local_dest_dir) / fname;
  if (fs::exists(target_path, ec) && !overwrite) {
    return Error::make(ErrorCode::AlreadyExists, "Destination file already exists");
  }

  fs::path part_path = target_path.string() + ".part";
  Error err = source.read_to_file(source_node, part_path.string(), source_node.size);
  if (!err.ok()) {
    fs::remove(part_path, ec);
    return err;
  }

  auto copied_size = fs::file_size(part_path, ec);
  if (!ec && source_node.size > 0 && copied_size != source_node.size) {
    fs::remove(part_path, ec);
    return Error::make(ErrorCode::IoError, "Size mismatch after copy");
  }

  fs::rename(part_path, target_path, ec);
  if (ec) {
    // Some filesystems (e.g. Windows/vfat quirks) reject rename over existing file.
    if (overwrite) {
      ec.clear();
      fs::remove(target_path, ec);
      ec.clear();
      fs::rename(part_path, target_path, ec);
    }
    if (ec) {
      fs::remove(part_path, ec);
      return Error::make(ErrorCode::IoError, "Failed finalizing destination file");
    }
  }
  return Error::success();
}

Error TransferQueue::copy_local_to_local(const std::string& src_path,
                                         const std::string& local_dest_dir,
                                         const std::string& dest_name, bool overwrite) {
  auto valid = validate_single_filename(dest_name);
  if (!valid.ok()) return valid.error;

  std::error_code ec;
  if (!fs::exists(src_path, ec) || !fs::is_regular_file(src_path, ec)) {
    return Error::make(ErrorCode::NotFound, "Source file not found");
  }
  std::uint64_t expected_size = fs::file_size(src_path, ec);
  if (ec) expected_size = 0;

  fs::create_directories(local_dest_dir, ec);
  if (ec) {
    return Error::make(ErrorCode::IoError, "Cannot create destination folder");
  }

  fs::path target_path = fs::path(local_dest_dir) / dest_name;
  if (fs::exists(target_path, ec) && !overwrite) {
    return Error::make(ErrorCode::AlreadyExists, "Destination file already exists");
  }

  fs::path part_path = target_path.string() + ".part";
  {
    std::ifstream ifs(src_path, std::ios::binary);
    if (!ifs) return Error::make(ErrorCode::NotFound, "Cannot open source file");
    std::ofstream ofs(part_path, std::ios::binary | std::ios::trunc);
    if (!ofs) return Error::make(ErrorCode::IoError, "Cannot open destination temp file");
    char buf[65536];
    while (ifs) {
      ifs.read(buf, sizeof(buf));
      std::streamsize got = ifs.gcount();
      if (got <= 0) break;
      ofs.write(buf, got);
      if (!ofs) {
        ofs.close();
        fs::remove(part_path, ec);
        return Error::make(ErrorCode::IoError, "Failed writing destination temp file");
      }
    }
  }

  auto copied_size = fs::file_size(part_path, ec);
  if (!ec && expected_size > 0 && copied_size != expected_size) {
    fs::remove(part_path, ec);
    return Error::make(ErrorCode::IoError, "Size mismatch after copy");
  }

  fs::rename(part_path, target_path, ec);
  if (ec) {
    if (overwrite) {
      ec.clear();
      fs::remove(target_path, ec);
      ec.clear();
      fs::rename(part_path, target_path, ec);
    }
    if (ec) {
      fs::remove(part_path, ec);
      return Error::make(ErrorCode::IoError, "Failed finalizing destination file");
    }
  }
  return Error::success();
}

Error TransferQueue::copy_to_remote(RemoteSource& source, const Node& source_node,
                                    RemoteSource& dest_source, const Node& dest_dir,
                                    const std::string& dest_name, bool overwrite) {
  std::string fname = dest_name.empty() ? source_node.name : dest_name;
  auto valid = validate_single_filename(fname);
  if (!valid.ok()) return valid.error;

  std::error_code ec;
  auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  fs::path tmp_path = fs::temp_directory_path(ec) /
                      ("cb_copy_" + std::to_string(stamp) + ".tmp");
  if (ec) {
    return Error::make(ErrorCode::IoError, "Cannot resolve temp staging directory");
  }

  Error read_err = source.read_to_file(source_node, tmp_path.string(), source_node.size);
  if (!read_err.ok()) {
    fs::remove(tmp_path, ec);
    return read_err;
  }

  Error up_err = dest_source.upload_from_file(dest_dir, fname, tmp_path.string(), overwrite);
  fs::remove(tmp_path, ec);
  return up_err;
}

Error TransferQueue::network_save(RemoteSource& source, const Node& target_dir,
                                  const std::string& file_name,
                                  const std::vector<std::uint8_t>& data,
                                  bool overwrite, ProgressCallback progress) {
  if (!has_capability(source.capabilities(), CapabilityFlags::SaveWithOverwrite)) {
    return Error::make(ErrorCode::Unsupported,
                       "Selected source does not support Network Save");
  }
  return source.upload_save(target_dir, file_name, data, overwrite, std::move(progress));
}

}  // namespace cratebridge
