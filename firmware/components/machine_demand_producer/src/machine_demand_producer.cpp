#include "open_extraction/machine_demand_producer/machine_demand_producer.hpp"

#include <cmath>
#include <utility>

namespace open_extraction::machine_demand_producer {

std::optional<MachineDemandProducer> MachineDemandProducer::create(
    current_sensor::ICurrentSensor &sensor,
    const std::optional<machine_demand_threshold::MachineDemandThresholdProfile>
        &profile,
    const std::optional<machine_demand_source::CalibrationState> &calibration,
    event::DeviceUid device_uid, std::string unit_id,
    event::EventIdGenerator &id_generator,
    machine_demand_events::MachineDemandStartedEmitter::Clock clock,
    event_dispatcher::EventDispatcher &dispatcher,
    machine_sensor_fault_service::IMachineSensorObserver &sensor_observer) {
  auto evaluator =
      machine_demand_threshold::DemandThresholdEvaluator::create(profile);
  if (!evaluator || !calibration || !std::isfinite(calibration->factor) ||
      calibration->factor <= 0.0F || unit_id.empty() || !clock ||
      !sensor_observer.available()) {
    return std::nullopt;
  }

  sensor.apply_calibration(*calibration);
  return MachineDemandProducer(
      sensor,
      machine_demand_events::MachineDemandStartedEmitter(
          std::move(*evaluator), device_uid, unit_id, id_generator,
          std::move(clock), dispatcher),
      device_uid, unit_id, sensor_observer);
}

MachineDemandProducer::MachineDemandProducer(
    current_sensor::ICurrentSensor &sensor,
    machine_demand_events::MachineDemandStartedEmitter emitter,
    event::DeviceUid device_uid, std::string unit_id,
    machine_sensor_fault_service::IMachineSensorObserver &sensor_observer)
    : sensor_(sensor), emitter_(std::move(emitter)),
      device_uid_(std::move(device_uid)), unit_id_(std::move(unit_id)),
      sensor_observer_(sensor_observer) {}

SampleResult MachineDemandProducer::sample(
    const machine_demand_threshold::MonotonicClock::time_point now) {
  const auto transition = emitter_.evaluate(sensor_.read_current_rms(), now);
  if (!transition) {
    ++diagnostics_.read_error_count;
  } else if (*transition ==
             machine_demand_threshold::DemandTransition::started) {
    ++diagnostics_.demand_started_count;
  } else if (*transition ==
             machine_demand_threshold::DemandTransition::stopped) {
    ++diagnostics_.demand_stopped_count;
  }
  const auto observation = sensor_observer_.observe(
      device_uid_, unit_id_,
      transition ? machine_sensor_fault_service::SensorReadState::valid
                 : machine_sensor_fault_service::SensorReadState::failed);
  if (observation != machine_sensor_fault_service::ObservationResult::success) {
    return {SampleStatus::observation_failed, transition, observation};
  }
  return {transition ? SampleStatus::success : SampleStatus::sensor_read_failed,
          transition, observation};
}

bool MachineDemandProducer::demand_active() const {
  return emitter_.demand_active();
}

machine_demand_source::MachineDemandDiagnostics
MachineDemandProducer::diagnostics() const {
  return diagnostics_;
}

machine_demand_source::CalibrationState
MachineDemandProducer::calibration() const {
  return sensor_.calibration();
}

void MachineDemandProducer::apply_calibration(
    const machine_demand_source::CalibrationState &calibration) {
  sensor_.apply_calibration(calibration);
  (void)emitter_.evaluate(
      std::nullopt, machine_demand_threshold::MonotonicClock::time_point{});
}

} // namespace open_extraction::machine_demand_producer
