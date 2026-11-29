#include "open_extraction/collector_automation/collector_automation.hpp"

namespace open_extraction::collector_automation {

CollectorAutomation::CollectorAutomation(
    collector_service::CollectorService &service)
    : service_(service) {}

std::string CollectorAutomation::unit_key(const event::DeviceUid &device_uid,
                                          std::string_view unit_id) {
  const auto device = device_uid.value();
  return std::to_string(device.size()) + ":" + std::string(device) +
         std::string(unit_id);
}

bool CollectorAutomation::demand_started(const event::DeviceUid &device_uid,
                                         std::string_view unit_id) {
  const std::lock_guard lock(mutex_);
  (void)demands_.start(unit_key(device_uid, unit_id));
  return service_.update_demand(demands_.has_demand());
}

bool CollectorAutomation::demand_stopped(const event::DeviceUid &device_uid,
                                         std::string_view unit_id) {
  const std::lock_guard lock(mutex_);
  (void)demands_.stop(unit_key(device_uid, unit_id));
  return service_.update_demand(demands_.has_demand());
}

bool CollectorAutomation::process() {
  const std::lock_guard lock(mutex_);
  return service_.process();
}

collector_unit::CollectorState CollectorAutomation::state() const {
  const std::lock_guard lock(mutex_);
  return service_.state();
}

collector_unit::CollectorMode CollectorAutomation::mode() const {
  const std::lock_guard lock(mutex_);
  return service_.mode();
}

std::string CollectorAutomation::device_uid() const {
  const std::lock_guard lock(mutex_);
  return service_.device_uid();
}

bool CollectorAutomation::demand_active() const {
  const std::lock_guard lock(mutex_);
  return service_.demand_active();
}

bool CollectorAutomation::demand_suppressed() const {
  const std::lock_guard lock(mutex_);
  return service_.demand_suppressed();
}

bool CollectorAutomation::request_start() {
  const std::lock_guard lock(mutex_);
  return service_.request_start();
}

bool CollectorAutomation::request_stop() {
  const std::lock_guard lock(mutex_);
  return service_.request_stop();
}

bool CollectorAutomation::request_reset() {
  const std::lock_guard lock(mutex_);
  return service_.request_reset();
}

bool CollectorAutomation::request_mode(collector_unit::CollectorMode mode) {
  const std::lock_guard lock(mutex_);
  return service_.request_mode(mode);
}

} // namespace open_extraction::collector_automation
