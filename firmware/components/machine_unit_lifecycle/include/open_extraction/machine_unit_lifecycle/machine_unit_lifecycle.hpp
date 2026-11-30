#pragma once

#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <utility>

#include "open_extraction/demand_aggregator/demand_aggregator.hpp"
#include "open_extraction/machine_demand_startup/machine_demand_startup.hpp"

namespace open_extraction::machine_unit_lifecycle {

using Identity = std::pair<std::string, std::string>;

enum class Registration { registered, unregistered, unavailable };

// Implemented by the Controller's authenticated device/unit registry.
class IRegisteredUnits {
public:
  virtual ~IRegisteredUnits() = default;
  [[nodiscard]] virtual Registration
  registration(const event::DeviceUid &device_uid,
               std::string_view unit_id) const = 0;
};

enum class AcquireStatus {
  success,
  already_acquired,
  sensor_in_use,
  revoked,
  demand_already_active,
  unregistered,
  registry_unavailable,
  monotonic_clock_unavailable,
  startup_failed
};

struct AcquireResult {
  AcquireStatus status;
  std::optional<machine_demand_startup::StartupStatus> startup_status;
};

struct RevokeResult {
  controller_configuration_service::ConfigurationResult configuration_status;
  bool demand_decision_required;
};

enum class DemandDecision { retain, remove };
enum class ResolutionStatus {
  resolved,
  not_pending,
  invalid_decision,
  contribution_missing
};

// All dependencies and acquired sensors outlive this owner. Calls on this
// owner serialize configuration access, sampling, and revocation. External
// access to configuration, dispatcher, sensors and aggregation must likewise
// be serialized by the Controller. Callbacks must not re-enter this owner.
class MachineUnitLifecycle final {
public:
  using MonotonicNow =
      std::function<machine_demand_threshold::MonotonicClock::time_point()>;

  MachineUnitLifecycle(
      controller_configuration_service::ControllerConfigurationService &config,
      const IRegisteredUnits &registry,
      demand_aggregator::DemandAggregator &aggregator,
      event::EventIdGenerator &ids,
      machine_demand_events::MachineDemandStartedEmitter::Clock event_clock,
      MonotonicNow monotonic_now, event_dispatcher::EventDispatcher &dispatcher,
      machine_sensor_fault_service::MachineSensorFaultService &sensor_faults);

  [[nodiscard]] controller_configuration_service::ConfigurationResult restore();
  [[nodiscard]] AcquireResult acquire(const event::DeviceUid &device_uid,
                                      std::string unit_id,
                                      current_sensor::ICurrentSensor &sensor);
  // Invoked by the Controller's scheduler; nullopt means not acquired.
  [[nodiscard]] std::optional<machine_demand_producer::SampleResult>
  sample(const event::DeviceUid &device_uid, std::string_view unit_id);
  [[nodiscard]] RevokeResult revoke(const event::DeviceUid &device_uid,
                                    std::string_view unit_id);
  [[nodiscard]] ResolutionStatus
  resolve_demand(const event::DeviceUid &device_uid, std::string_view unit_id,
                 DemandDecision decision);

private:
  controller_configuration_service::ControllerConfigurationService &config_;
  const IRegisteredUnits &registry_;
  demand_aggregator::DemandAggregator &aggregator_;
  event::EventIdGenerator &ids_;
  machine_demand_events::MachineDemandStartedEmitter::Clock event_clock_;
  MonotonicNow monotonic_now_;
  event_dispatcher::EventDispatcher &dispatcher_;
  machine_sensor_fault_service::MachineSensorFaultService &sensor_faults_;
  std::mutex mutex_;
  std::map<Identity, machine_demand_producer::MachineDemandProducer> producers_;
  std::map<Identity, current_sensor::ICurrentSensor *> sensors_;
  std::set<Identity> revoked_;
  std::set<Identity> pending_;
};

} // namespace open_extraction::machine_unit_lifecycle
