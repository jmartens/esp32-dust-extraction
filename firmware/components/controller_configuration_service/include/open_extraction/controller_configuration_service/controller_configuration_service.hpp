#pragma once

#include <set>
#include <string>
#include <string_view>
#include <utility>

#include "open_extraction/machine_demand_source/machine_demand_source.hpp"
#include "open_extraction/machine_demand_threshold/demand_threshold_evaluator.hpp"

namespace open_extraction::controller_configuration_service {

struct MachineUnitProfile {
  machine_demand_source::CalibrationState calibration;
  machine_demand_threshold::MachineDemandThresholdProfile threshold;
};

struct MachineUnitIdentity {
  std::string_view device_uid;
  std::string_view unit_id;
};

[[nodiscard]] bool is_valid(MachineUnitIdentity identity);

enum class ProfileStorageResult { success, not_found, error };

class IMachineUnitProfileStorage {
public:
  virtual ~IMachineUnitProfileStorage() = default;

  // Implementations must preserve saved profiles across Controller restarts.
  [[nodiscard]] virtual ProfileStorageResult
  load(MachineUnitIdentity identity, MachineUnitProfile &profile) const = 0;
  [[nodiscard]] virtual ProfileStorageResult
  save(MachineUnitIdentity identity, const MachineUnitProfile &profile) = 0;
};

enum class ConfigurationResult {
  success,
  not_found,
  invalid_argument,
  invalid_profile,
  storage_error,
  not_approved
};

[[nodiscard]] bool is_valid(const MachineUnitProfile &profile) noexcept;

class ControllerConfigurationService final {
public:
  explicit ControllerConfigurationService(IMachineUnitProfileStorage &storage);
  ControllerConfigurationService(const ControllerConfigurationService &) =
      delete;
  ControllerConfigurationService &
  operator=(const ControllerConfigurationService &) = delete;

  // In-memory seam only: approvals do not survive service recreation and do
  // not satisfy durable registration requirements. A trusted Controller caller
  // must explicitly approve the full identity. Approval does not sample.
  // Revocation prevents future loads; it does not stop existing producers.
  [[nodiscard]] ConfigurationResult
  approve_machine_unit(MachineUnitIdentity identity);
  [[nodiscard]] ConfigurationResult
  revoke_machine_unit(MachineUnitIdentity identity);

  [[nodiscard]] ConfigurationResult
  save_machine_unit_profile(MachineUnitIdentity identity,
                            const MachineUnitProfile &profile);
  [[nodiscard]] ConfigurationResult
  load_machine_unit_profile(MachineUnitIdentity identity,
                            MachineUnitProfile &profile) const;
  [[nodiscard]] ConfigurationResult apply_machine_unit_profile(
      MachineUnitIdentity identity,
      machine_demand_source::IMachineDemandSource &demand_source) const;

private:
  IMachineUnitProfileStorage &storage_;
  std::set<std::pair<std::string, std::string>> approved_units_;
};

} // namespace open_extraction::controller_configuration_service
