#include "core/source_registry.hpp"

#include "afp/afp_source.hpp"
#include "core/fake_source.hpp"
#include "local/local_source.hpp"
#if CRATEBRIDGE_HAVE_LIBSMB2
#include "smb/smb_source.hpp"
#endif

namespace cratebridge {

void SourceRegistry::register_source(SourceDescriptor descriptor) {
  for (auto& existing : entries_) {
    if (existing.kind == descriptor.kind) {
      existing = std::move(descriptor);
      return;
    }
  }
  entries_.push_back(std::move(descriptor));
}

std::vector<SourceDescriptor> SourceRegistry::list() const {
  return entries_;
}

std::unique_ptr<RemoteSource> SourceRegistry::create(SourceKind kind) const {
  for (const auto& e : entries_) {
    if (e.kind == kind && e.factory) {
      return e.factory();
    }
  }
  return nullptr;
}

bool SourceRegistry::has(SourceKind kind) const {
  for (const auto& e : entries_) {
    if (e.kind == kind) return true;
  }
  return false;
}

SourceRegistry SourceRegistry::create_default() {
  SourceRegistry reg;

  reg.register_source(SourceDescriptor{
      SourceKind::Local,
      "Local Storage",
      CapabilityFlags::Browse | CapabilityFlags::RangeRead |
          CapabilityFlags::SearchLocalIndex | CapabilityFlags::OfflineCache,
      false,
      true,
      {},
      [] { return std::make_unique<LocalSource>(); },
  });

#if CRATEBRIDGE_HAVE_LIBSMB2
  reg.register_source(SourceDescriptor{
      SourceKind::Smb,
      "SMB2/3 Network Share",
      CapabilityFlags::Browse | CapabilityFlags::RangeRead |
          CapabilityFlags::SearchLocalIndex | CapabilityFlags::OfflineCache |
          CapabilityFlags::SaveWithOverwrite | CapabilityFlags::ShareDiscovery,
      true,
      true,
      {},
      [] { return std::make_unique<SmbSource>(); },
  });
#else
  reg.register_source(SourceDescriptor{
      SourceKind::Smb,
      "SMB2/3 Network Share",
      CapabilityFlags::None,
      true,
      false,
      "Built without libsmb2",
      nullptr,
  });
#endif

  reg.register_source(SourceDescriptor{
      SourceKind::Afp,
      "AFP Network Share (Helper)",
      CapabilityFlags::Browse | CapabilityFlags::RangeRead |
          CapabilityFlags::SearchLocalIndex | CapabilityFlags::OfflineCache |
          CapabilityFlags::SaveWithOverwrite,
      true,
      true,
      "Requires cratebridge-afp-helper (Netatalk/netatalk-client GPL-2.0) over Unix domain socket",
      [] { return std::make_unique<AfpSource>(); },
  });

  // Cloud OAuth sources (Google Drive, Dropbox, OneDrive) are intentionally
  // deferred to an expansion stage per docs/DECISIONS.md (D11).
  return reg;
}

}  // namespace cratebridge
