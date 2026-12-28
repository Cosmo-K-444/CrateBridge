#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/error.hpp"
#include "core/remote_source.hpp"

namespace cratebridge {

enum class ClashPolicy {
  Skip,
  RenameIncoming,
  Overwrite,  // Allowed only after explicit user Overwrite/Cancel confirmation in Copy to ...
};

enum class TransferState {
  Pending,
  Running,
  Completed,
  Skipped,
  Failed,
  Cancelled,
};

struct TransferItem {
  std::string id;
  Node source_node;
  std::string dest_dir;
  std::string dest_name;
  std::string final_dest_path;
  TransferState state = TransferState::Pending;
  std::uint64_t bytes_done = 0;
  std::uint64_t bytes_total = 0;
  std::string error_message;
  bool partial_left_behind = false;
};

// Handles Copy/Import (to explicit local destination, never mutating source,
// skip/rename-incoming on clash) AND Network Save/Load (with overwrite;
// explicitly NO rename, NO move, NO delete).
class TransferQueue {
 public:
  void enqueue_copy(const Node& source_node, const std::string& local_dest_dir,
                    const std::string& dest_name = {});
  const std::vector<TransferItem>& items() const { return items_; }

  void run_all_copies(RemoteSource& source, ClashPolicy policy);
  void retry_failed(RemoteSource& source, ClashPolicy policy);
  void clear_completed();

  // Explicit Copy to ... helpers (never mutate source; overwrite only after confirmation).
  static Error copy_to_local(RemoteSource& source, const Node& source_node,
                             const std::string& local_dest_dir,
                             const std::string& dest_name, bool overwrite,
                             ProgressCallback progress = nullptr);
  static Error copy_local_to_local(const std::string& src_path,
                                   const std::string& local_dest_dir,
                                   const std::string& dest_name, bool overwrite,
                                   ProgressCallback progress = nullptr);
  static Error copy_to_remote(RemoteSource& source, const Node& source_node,
                              RemoteSource& dest_source, const Node& dest_dir,
                              const std::string& dest_name, bool overwrite,
                              ProgressCallback progress = nullptr);

  // Explicit Network Save helper (allows overwrite; no rename/move/delete).
  static Error network_save(RemoteSource& source, const Node& target_dir,
                            const std::string& file_name,
                            const std::vector<std::uint8_t>& data,
                            bool overwrite,
                            ProgressCallback progress = nullptr);

  static std::string compute_unique_name(const std::string& dir,
                                         const std::string& name);

 private:
  void execute_item(RemoteSource& source, TransferItem& item, ClashPolicy policy);
  std::vector<TransferItem> items_;
  std::uint64_t next_id_ = 1;
};

}  // namespace cratebridge
