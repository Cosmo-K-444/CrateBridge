#include "transfer/transfer_queue.hpp"

#include <filesystem>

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
    target_name = compute_unique_name(item.dest_dir, item.dest_name);
    target_path = fs::path(item.dest_dir) / target_name;
  }

  item.final_dest_path = target_path.string();
  item.state = TransferState::Running;
  fs::path part_path = target_path.string() + ".part";

  Error err = source.download(
      item.source_node, part_path.string(),
      [&item](const ProgressInfo& info) {
        item.bytes_done = info.bytes_done;
        item.bytes_total = info.bytes_total;
        return true;
      });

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
