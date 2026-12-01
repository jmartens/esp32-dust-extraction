#pragma once

#include <cstdint>
#include <string_view>
#include <vector>

#include "open_extraction/controller_configuration_service/controller_configuration_service.hpp"

namespace open_extraction::machine_profile_storage {

using controller_configuration_service::ProfileStorageResult;

// A successful write replaces one complete value and persists it across
// restart.
class IProfileBlobStore {
public:
  virtual ~IProfileBlobStore() = default;
  [[nodiscard]] virtual ProfileStorageResult
  read(std::string_view key, std::vector<std::uint8_t> &value) const = 0;
  [[nodiscard]] virtual ProfileStorageResult
  write(std::string_view key, const std::vector<std::uint8_t> &value) = 0;
};

class MachineProfileStorage final
    : public controller_configuration_service::IMachineUnitProfileStorage {
public:
  explicit MachineProfileStorage(IProfileBlobStore &blobs) : blobs_(blobs) {}

  [[nodiscard]] ProfileStorageResult
  load(controller_configuration_service::MachineUnitIdentity identity,
       controller_configuration_service::MachineUnitProfile &profile)
      const override;
  [[nodiscard]] ProfileStorageResult
  save(controller_configuration_service::MachineUnitIdentity identity,
       const controller_configuration_service::MachineUnitProfile &profile)
      override;

private:
  IProfileBlobStore &blobs_;
};

// Separate versioned registry, never inferred from saved profile keys.
class MachineUnitApprovalStorage final
    : public controller_configuration_service::IMachineUnitApprovalStorage {
public:
  explicit MachineUnitApprovalStorage(IProfileBlobStore &blobs)
      : blobs_(blobs) {}

  [[nodiscard]] ProfileStorageResult
  load(controller_configuration_service::ApprovedMachineUnits &units)
      const override;
  [[nodiscard]] ProfileStorageResult
  save(const controller_configuration_service::ApprovedMachineUnits &units)
      override;

private:
  IProfileBlobStore &blobs_;
};

} // namespace open_extraction::machine_profile_storage
