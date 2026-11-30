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

ConfigurationResult ControllerConfigurationService::approve_machine_unit(
    const MachineUnitIdentity identity) {
  if (!is_valid(identity)) {
    return ConfigurationResult::invalid_argument;
  }
  approved_units_.emplace(std::string(identity.device_uid),
                          std::string(identity.unit_id));
  return ConfigurationResult::success;
}

ConfigurationResult ControllerConfigurationService::revoke_machine_unit(
    const MachineUnitIdentity identity) {
  if (!is_valid(identity)) {
    return ConfigurationResult::invalid_argument;
  }
  approved_units_.erase(
      {std::string(identity.device_uid), std::string(identity.unit_id)});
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
