#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "core/capabilities.hpp"
#include "core/remote_source.hpp"
#include "core/types.hpp"

namespace cratebridge {

struct SourceDescriptor {
  SourceKind kind = SourceKind::Local;
  std::string name;
  CapabilityFlags capabilities = CapabilityFlags::None;
  bool requires_credentials = false;
  bool available = true;
  std::string unavailable_reason;
  std::function<std::unique_ptr<RemoteSource>()> factory;
};

class SourceRegistry {
 public:
  void register_source(SourceDescriptor descriptor);
  std::vector<SourceDescriptor> list() const;
  std::unique_ptr<RemoteSource> create(SourceKind kind) const;
  bool has(SourceKind kind) const;

  static SourceRegistry create_default();

 private:
  std::vector<SourceDescriptor> entries_;
};

}  // namespace cratebridge
