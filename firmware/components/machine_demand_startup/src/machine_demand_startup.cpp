#include "open_extraction/machine_demand_startup/machine_demand_startup.hpp"

#include <utility>

namespace open_extraction::machine_demand_startup {

StartupResult create_for_unit(
    const controller_configuration_service::ControllerConfigurationService
        &configuration,
    current_sensor::ICurrentSensor &sensor, event::DeviceUid device_uid,
    std::string unit_id, event::EventIdGenerator &id_generator,
    machine_demand_events::MachineDemandStartedEmitter::Clock clock,
    event_dispatcher::EventDispatcher &dispatcher,
    machine_sensor_fault_service::MachineSensorFaultService &sensor_faults) {
  if (!sensor_faults.available()) {
    return {StartupStatus::sensor_fault_service_unavailable, std::nullopt};
  }
  using controller_configuration_service::ConfigurationResult;
  controller_configuration_service::MachineUnitProfile profile{};
  const auto result = configuration.load_machine_unit_profile(
      {device_uid.value(), unit_id}, profile);
  switch (result) {
  case ConfigurationResult::not_approved:
    return {StartupStatus::unit_not_approved, std::nullopt};
  case ConfigurationResult::not_found:
    return {StartupStatus::profile_not_found, std::nullopt};
  case ConfigurationResult::invalid_argument:
    return {
        controller_configuration_service::is_valid({device_uid.value(), "x"})
            ? StartupStatus::unit_id_invalid
            : StartupStatus::device_uid_invalid,
        std::nullopt};
  case ConfigurationResult::invalid_profile:
    return {StartupStatus::profile_invalid, std::nullopt};
  case ConfigurationResult::storage_error:
    return {StartupStatus::storage_error, std::nullopt};
  case ConfigurationResult::success:
    break;
  default:
    return {StartupStatus::unexpected_configuration_result, std::nullopt};
  }

  auto producer = machine_demand_producer::MachineDemandProducer::create(
      sensor, profile.threshold, profile.calibration, std::move(device_uid),
      std::move(unit_id), id_generator, std::move(clock), dispatcher,
      sensor_faults);
  if (!producer) {
    return {StartupStatus::producer_rejected, std::nullopt};
  }
  return {StartupStatus::success, std::move(producer)};
}

} // namespace open_extraction::machine_demand_startup
