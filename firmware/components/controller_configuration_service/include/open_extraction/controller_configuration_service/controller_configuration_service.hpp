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

using ApprovedMachineUnits = std::set<std::pair<std::string, std::string>>;

class IMachineUnitApprovalStorage {
public:
  virtual ~IMachineUnitApprovalStorage() = default;
  [[nodiscard]] virtual ProfileStorageResult
  load(ApprovedMachineUnits &units) const = 0;
  // Replace the complete registry; success means committed across restart.
  // An error may be indeterminate: the replacement may already be persisted.
  [[nodiscard]] virtual ProfileStorageResult
  save(const ApprovedMachineUnits &units) = 0;
};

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
  ControllerConfigurationService(IMachineUnitProfileStorage &storage,
                                 IMachineUnitApprovalStorage &approvals);
  ControllerConfigurationService(const ControllerConfigurationService &) =
      delete;
  ControllerConfigurationService &
  operator=(const ControllerConfigurationService &) = delete;

  // Call once during startup before automatic operation. Missing storage is an
  // empty registry; other failures block approval and profile loads.
  [[nodiscard]] ConfigurationResult restore_machine_unit_approvals();
  [[nodiscard]] const ApprovedMachineUnits &approved_machine_units() const {
    return approved_units_;
  }

  // The one-argument constructor retains the in-memory seam. With approval
  // storage, restore is required and changes are persisted. Only trusted
  // Controller callers may approve. Revocation blocks future profile loads
  // even on write failure, but does not stop existing producers. A failed
  // revoke may reappear after reboot. A failed approval does not grant runtime
  // access, but may appear after reboot if the backend applied the write before
  // reporting failure. Callers must handle storage_error and reconcile intent.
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
  IMachineUnitApprovalStorage *approval_storage_{};
  bool approvals_restored_{true};
  ApprovedMachineUnits approved_units_;
};

} // namespace open_extraction::controller_configuration_service
