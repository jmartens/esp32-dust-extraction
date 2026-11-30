#include "open_extraction/machine_sensor_fault_service/machine_sensor_fault_service.hpp"

#include "open_extraction/machine_demand_events/machine_sensor_fault.hpp"
#include "open_extraction/machine_demand_events/machine_sensor_recovered.hpp"

namespace open_extraction::machine_sensor_fault_service {

MachineSensorFaultService::MachineSensorFaultService(
    event::EventIdGenerator &id_generator, Clock clock,
    event_dispatcher::EventDispatcher &dispatcher)
    : id_generator_(id_generator), clock_(std::move(clock)),
      dispatcher_(dispatcher) {}

bool MachineSensorFaultService::available() const {
  return static_cast<bool>(clock_);
}

ObservationResult
MachineSensorFaultService::observe(const event::DeviceUid &device_uid,
                                   const std::string_view unit_id,
                                   const SensorReadState state) {
  if (!available()) {
    return ObservationResult::clock_unavailable;
  }
  if (unit_id.empty()) {
    return ObservationResult::invalid_unit_id;
  }
  if (state != SensorReadState::failed && state != SensorReadState::valid) {
    return ObservationResult::invalid_read_state;
  }
  const auto identity =
      std::make_pair(std::string(device_uid.value()), std::string(unit_id));
  if (state == SensorReadState::failed) {
    if (active_faults_.insert(identity).second) {
      const machine_demand_events::MachineSensorFault fault(
          id_generator_.generate(), clock_(), device_uid, std::string(unit_id));
      dispatcher_.publish(fault);
    }
  } else if (active_faults_.erase(identity) != 0) {
    const machine_demand_events::MachineSensorRecovered recovered(
        id_generator_.generate(), clock_(), device_uid, std::string(unit_id));
    dispatcher_.publish(recovered);
  }
  return ObservationResult::success;
}

bool MachineSensorFaultService::fault_active(
    const event::DeviceUid &device_uid, const std::string_view unit_id) const {
  return active_faults_.contains(
      {std::string(device_uid.value()), std::string(unit_id)});
}

} // namespace open_extraction::machine_sensor_fault_service
