#pragma once

#include <optional>
#include <string>

#include "open_extraction/current_sensor/current_sensor.hpp"
#include "open_extraction/machine_demand_events/machine_demand_started_emitter.hpp"
#include "open_extraction/machine_demand_source/machine_demand_source.hpp"
#include "open_extraction/machine_sensor_fault_service/machine_sensor_fault_service.hpp"

namespace open_extraction::machine_demand_producer {

enum class SampleStatus { success, sensor_read_failed, observation_failed };

struct SampleResult {
  SampleStatus status;
  std::optional<machine_demand_threshold::DemandTransition> transition;
  machine_sensor_fault_service::ObservationResult observation_result;
};

class MachineDemandProducer final
    : public machine_demand_source::IMachineDemandSource {
public:
  // The sensor, generator, dispatcher and explicit Controller-owned observer
  // must outlive the producer.
  [[nodiscard]] static std::optional<MachineDemandProducer> create(
      current_sensor::ICurrentSensor &sensor,
      const std::optional<
          machine_demand_threshold::MachineDemandThresholdProfile> &profile,
      const std::optional<machine_demand_source::CalibrationState> &calibration,
      event::DeviceUid device_uid, std::string unit_id,
      event::EventIdGenerator &id_generator,
      machine_demand_events::MachineDemandStartedEmitter::Clock clock,
      event_dispatcher::EventDispatcher &dispatcher,
      machine_sensor_fault_service::IMachineSensorObserver &sensor_observer);

  MachineDemandProducer(const MachineDemandProducer &) = delete;
  MachineDemandProducer &operator=(const MachineDemandProducer &) = delete;
  MachineDemandProducer(MachineDemandProducer &&) = default;
  MachineDemandProducer &operator=(MachineDemandProducer &&) = delete;

  // Call serially with monotonic timestamps. A failed or invalid reading
  // has no transition, cancels debounce and leaves current demand unchanged.
  // Retention on sensor failure is provisional pending workshop testing.
  // Every read reports its validity and identity to the Controller-owned
  // observer. The producer does not elevate errors or own fault state.
  // Reporting failure is distinct from sensor failure. Any demand transition,
  // event and diagnostics update have already occurred and are not rolled back.
  [[nodiscard]] SampleResult
  sample(machine_demand_threshold::MonotonicClock::time_point now);

  [[nodiscard]] bool demand_active() const override;
  [[nodiscard]] machine_demand_source::MachineDemandDiagnostics
  diagnostics() const override;
  [[nodiscard]] machine_demand_source::CalibrationState
  calibration() const override;
  void apply_calibration(
      const machine_demand_source::CalibrationState &calibration) override;

private:
  MachineDemandProducer(
      current_sensor::ICurrentSensor &sensor,
      machine_demand_events::MachineDemandStartedEmitter emitter,
      event::DeviceUid device_uid, std::string unit_id,
      machine_sensor_fault_service::IMachineSensorObserver &sensor_observer);

  current_sensor::ICurrentSensor &sensor_;
  machine_demand_events::MachineDemandStartedEmitter emitter_;
  machine_demand_source::MachineDemandDiagnostics diagnostics_{};
  event::DeviceUid device_uid_;
  std::string unit_id_;
  machine_sensor_fault_service::IMachineSensorObserver &sensor_observer_;
};

} // namespace open_extraction::machine_demand_producer
