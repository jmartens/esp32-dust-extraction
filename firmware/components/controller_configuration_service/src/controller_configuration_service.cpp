#include "open_extraction/controller_configuration_service/controller_configuration_service.hpp"

#include <cmath>
#include <cstdint>
#include <limits>
#include <string>

#include "open_extraction/event/event.hpp"

namespace open_extraction::controller_configuration_service {
namespace {

[[nodiscard]] constexpr ConfigurationResult
to_configuration_result(const ProfileStorageResult result) noexcept {
  return result == ProfileStorageResult::not_found
             ? ConfigurationResult::not_found
             : ConfigurationResult::storage_error;
}

} // namespace

bool is_valid(const MachineUnitProfile &profile) noexcept {
  return std::isfinite(profile.calibration.factor) &&
         profile.calibration.factor > 0.0F &&
         machine_demand_threshold::is_valid(profile.threshold);
}

bool is_valid(const MachineUnitIdentity identity) {
  constexpr auto max_length = std::numeric_limits<std::uint16_t>::max();
  return !identity.device_uid.empty() && !identity.unit_id.empty() &&
         identity.device_uid.size() <= max_length &&
         identity.unit_id.size() <= max_length &&
         event::DeviceUid::from_string(std::string(identity.device_uid))
             .has_value();
}

ControllerConfigurationService::ControllerConfigurationService(
    IMachineUnitProfileStorage &storage)
    : storage_(storage) {}

ControllerConfigurationService::ControllerConfigurationService(
    IMachineUnitProfileStorage &storage, IMachineUnitApprovalStorage &approvals)
    : storage_(storage), approval_storage_(&approvals),
      approvals_restored_(false) {}

ConfigurationResult
ControllerConfigurationService::restore_machine_unit_approvals() {
  if (approvals_restored_) {
    return ConfigurationResult::success;
  }
  ApprovedMachineUnits loaded;
  const auto result = approval_storage_->load(loaded);
  if (result == ProfileStorageResult::not_found) {
    loaded.clear();
  } else if (result != ProfileStorageResult::success) {
    return ConfigurationResult::storage_error;
  }
  for (const auto &[device_uid, unit_id] : loaded) {
    if (!is_valid({device_uid, unit_id})) {
      return ConfigurationResult::storage_error;
    }
  }
  approved_units_ = std::move(loaded);
  approvals_restored_ = true;
  return ConfigurationResult::success;
}

ConfigurationResult ControllerConfigurationService::approve_machine_unit(
    const MachineUnitIdentity identity) {
  if (!is_valid(identity)) {
    return ConfigurationResult::invalid_argument;
  }
  if (!approvals_restored_) {
    return ConfigurationResult::storage_error;
  }
  auto updated = approved_units_;
  updated.emplace(std::string(identity.device_uid),
                  std::string(identity.unit_id));
  if (approval_storage_ &&
      approval_storage_->save(updated) != ProfileStorageResult::success) {
    return ConfigurationResult::storage_error;
  }
  approved_units_ = std::move(updated);
  return ConfigurationResult::success;
}

ConfigurationResult ControllerConfigurationService::revoke_machine_unit(
    const MachineUnitIdentity identity) {
  if (!is_valid(identity)) {
    return ConfigurationResult::invalid_argument;
  }
  if (!approvals_restored_) {
    return ConfigurationResult::storage_error;
  }
  approved_units_.erase(
      {std::string(identity.device_uid), std::string(identity.unit_id)});
  if (approval_storage_ && approval_storage_->save(approved_units_) !=
                               ProfileStorageResult::success) {
    return ConfigurationResult::storage_error;
  }
  return ConfigurationResult::success;
}

ConfigurationResult ControllerConfigurationService::save_machine_unit_profile(
    const MachineUnitIdentity identity, const MachineUnitProfile &profile) {
  if (!is_valid(identity)) {
    return ConfigurationResult::invalid_argument;
  }
  if (!is_valid(profile)) {
    return ConfigurationResult::invalid_profile;
  }
  return storage_.save(identity, profile) == ProfileStorageResult::success
             ? ConfigurationResult::success
             : ConfigurationResult::storage_error;
}

ConfigurationResult ControllerConfigurationService::load_machine_unit_profile(
    const MachineUnitIdentity identity, MachineUnitProfile &profile) const {
  if (!is_valid(identity)) {
    return ConfigurationResult::invalid_argument;
  }

  if (!approvals_restored_) {
    return ConfigurationResult::storage_error;
  }
  if (approved_units_.find(
          {std::string(identity.device_uid), std::string(identity.unit_id)}) ==
      approved_units_.end()) {
    return ConfigurationResult::not_approved;
  }

  MachineUnitProfile loaded{{false, 0.0F}, {}};
  const ProfileStorageResult result = storage_.load(identity, loaded);
  if (result != ProfileStorageResult::success) {
    return to_configuration_result(result);
  }
  if (!is_valid(loaded)) {
    return ConfigurationResult::invalid_profile;
  }

  profile = loaded;
  return ConfigurationResult::success;
}

ConfigurationResult ControllerConfigurationService::apply_machine_unit_profile(
    const MachineUnitIdentity identity,
    machine_demand_source::IMachineDemandSource &demand_source) const {
  MachineUnitProfile profile{};
  const ConfigurationResult result =
      load_machine_unit_profile(identity, profile);
  if (result == ConfigurationResult::success) {
    demand_source.apply_calibration(profile.calibration);
  }
  return result;
}

} // namespace open_extraction::controller_configuration_service
