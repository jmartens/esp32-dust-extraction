#include "open_extraction/machine_unit_lifecycle/machine_unit_lifecycle.hpp"

namespace open_extraction::machine_unit_lifecycle {
namespace {
Identity key(const event::DeviceUid &device_uid, std::string_view unit_id) {
  return {std::string(device_uid.value()), std::string(unit_id)};
}
} // namespace

MachineUnitLifecycle::MachineUnitLifecycle(
    controller_configuration_service::ControllerConfigurationService &config,
    const IRegisteredUnits &registry,
    demand_aggregator::DemandAggregator &aggregator,
    event::EventIdGenerator &ids,
    machine_demand_events::MachineDemandStartedEmitter::Clock event_clock,
    MonotonicNow monotonic_now, event_dispatcher::EventDispatcher &dispatcher,
    machine_sensor_fault_service::MachineSensorFaultService &sensor_faults)
    : config_(config), registry_(registry), aggregator_(aggregator), ids_(ids),
      event_clock_(std::move(event_clock)),
      monotonic_now_(std::move(monotonic_now)), dispatcher_(dispatcher),
      sensor_faults_(sensor_faults) {}

controller_configuration_service::ConfigurationResult
MachineUnitLifecycle::restore() {
  const std::lock_guard lock(mutex_);
  return config_.restore_machine_unit_approvals();
}

AcquireResult
MachineUnitLifecycle::acquire(const event::DeviceUid &device_uid,
                              std::string unit_id,
                              current_sensor::ICurrentSensor &sensor) {
  const std::lock_guard lock(mutex_);
  const auto identity = key(device_uid, unit_id);
  if (revoked_.count(identity)) {
    return {AcquireStatus::revoked, std::nullopt};
  }
  if (producers_.count(identity)) {
    return {AcquireStatus::already_acquired, std::nullopt};
  }
  for (const auto &entry : sensors_) {
    if (entry.second == &sensor) {
      return {AcquireStatus::sensor_in_use, std::nullopt};
    }
  }
  if (aggregator_.is_active(device_uid.value(), unit_id)) {
    return {AcquireStatus::demand_already_active, std::nullopt};
  }
  const auto registration = registry_.registration(device_uid, unit_id);
  if (registration != Registration::registered) {
    return {registration == Registration::unregistered
                ? AcquireStatus::unregistered
                : AcquireStatus::registry_unavailable,
            std::nullopt};
  }
  if (!monotonic_now_) {
    return {AcquireStatus::monotonic_clock_unavailable, std::nullopt};
  }
  auto result = machine_demand_startup::create_for_unit(
      config_, sensor, device_uid, std::move(unit_id), ids_, event_clock_,
      dispatcher_, sensor_faults_);
  if (!result.producer) {
    return {AcquireStatus::startup_failed, result.status};
  }
  producers_.emplace(identity, std::move(*result.producer));
  sensors_.emplace(identity, &sensor);
  return {AcquireStatus::success, result.status};
}

std::optional<machine_demand_producer::SampleResult>
MachineUnitLifecycle::sample(const event::DeviceUid &device_uid,
                             std::string_view unit_id) {
  const std::lock_guard lock(mutex_);
  const auto found = producers_.find(key(device_uid, unit_id));
  if (found == producers_.end()) {
    return std::nullopt;
  }
  auto result = found->second.sample(monotonic_now_());
  if (result.transition ==
      machine_demand_threshold::DemandTransition::started) {
    (void)aggregator_.start(device_uid.value(), unit_id);
  } else if (result.transition ==
             machine_demand_threshold::DemandTransition::stopped) {
    (void)aggregator_.stop(device_uid.value(), unit_id);
  }
  return result;
}

RevokeResult MachineUnitLifecycle::revoke(const event::DeviceUid &device_uid,
                                          std::string_view unit_id) {
  const std::lock_guard lock(mutex_);
  if (!controller_configuration_service::is_valid(
          {device_uid.value(), unit_id})) {
    return {
        controller_configuration_service::ConfigurationResult::invalid_argument,
        false};
  }
  const auto identity = key(device_uid, unit_id);
  producers_.erase(identity);
  sensors_.erase(identity);
  revoked_.insert(identity);
  const auto status =
      config_.revoke_machine_unit({device_uid.value(), unit_id});
  if (aggregator_.is_active(device_uid.value(), unit_id)) {
    pending_.insert(identity);
  }
  return {status, pending_.count(identity) != 0};
}

ResolutionStatus
MachineUnitLifecycle::resolve_demand(const event::DeviceUid &device_uid,
                                     std::string_view unit_id,
                                     DemandDecision decision) {
  const std::lock_guard lock(mutex_);
  const auto identity = key(device_uid, unit_id);
  if (!pending_.count(identity)) {
    return ResolutionStatus::not_pending;
  }
  if (decision != DemandDecision::retain &&
      decision != DemandDecision::remove) {
    return ResolutionStatus::invalid_decision;
  }
  if (decision == DemandDecision::remove) {
    if (!aggregator_.remove(device_uid.value(), unit_id)) {
      return ResolutionStatus::contribution_missing;
    }
  }
  pending_.erase(identity);
  return ResolutionStatus::resolved;
}

} // namespace open_extraction::machine_unit_lifecycle
