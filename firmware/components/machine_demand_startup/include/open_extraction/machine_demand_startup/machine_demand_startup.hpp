#pragma once

#include <optional>
#include <string>

#include "open_extraction/controller_configuration_service/controller_configuration_service.hpp"
#include "open_extraction/machine_demand_producer/machine_demand_producer.hpp"

namespace open_extraction::machine_demand_startup {

enum class StartupStatus {
  success,
  unit_id_invalid,
  device_uid_invalid,
  unit_not_approved,
  profile_not_found,
  profile_invalid,
  storage_error,
  sensor_fault_service_unavailable,
  producer_rejected,
  unexpected_configuration_result,
};

struct StartupResult {
  StartupStatus status;
  std::optional<machine_demand_producer::MachineDemandProducer> producer;
};

// The Controller configuration service must approve this device/unit identity.
// This only constructs a producer; it does not schedule sampling or enable it.
// The sensor, event ID generator, dispatcher and Controller-owned sensor fault
// service must outlive the producer. This does not construct a hidden owner.
[[nodiscard]] StartupResult create_for_unit(
    const controller_configuration_service::ControllerConfigurationService
        &configuration,
    current_sensor::ICurrentSensor &sensor, event::DeviceUid device_uid,
    std::string unit_id, event::EventIdGenerator &id_generator,
    machine_demand_events::MachineDemandStartedEmitter::Clock clock,
    event_dispatcher::EventDispatcher &dispatcher,
    machine_sensor_fault_service::MachineSensorFaultService &sensor_faults);

} // namespace open_extraction::machine_demand_startup
