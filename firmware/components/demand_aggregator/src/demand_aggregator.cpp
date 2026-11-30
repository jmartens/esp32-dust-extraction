#include "open_extraction/demand_aggregator/demand_aggregator.hpp"

namespace open_extraction::demand_aggregator {

bool DemandAggregator::start(std::string_view unit_id) {
  return start("", unit_id);
}

bool DemandAggregator::start(std::string_view device_uid,
                             std::string_view unit_id) {
  const std::lock_guard lock(mutex_);
  return active_.emplace(device_uid, unit_id).second;
}

bool DemandAggregator::stop(std::string_view unit_id) {
  return stop("", unit_id);
}

bool DemandAggregator::stop(std::string_view device_uid,
                            std::string_view unit_id) {
  return remove(device_uid, unit_id);
}

bool DemandAggregator::remove(std::string_view device_uid,
                              std::string_view unit_id) {
  const std::lock_guard lock(mutex_);
  const auto it = active_.find({std::string(device_uid), std::string(unit_id)});
  if (it == active_.end()) {
    return false;
  }
  active_.erase(it);
  return true;
}

bool DemandAggregator::has_demand() const {
  const std::lock_guard lock(mutex_);
  return !active_.empty();
}

std::size_t DemandAggregator::active_count() const {
  const std::lock_guard lock(mutex_);
  return active_.size();
}

bool DemandAggregator::is_active(std::string_view unit_id) const {
  return is_active("", unit_id);
}

bool DemandAggregator::is_active(std::string_view device_uid,
                                 std::string_view unit_id) const {
  const std::lock_guard lock(mutex_);
  return active_.find({std::string(device_uid), std::string(unit_id)}) !=
         active_.end();
}

} // namespace open_extraction::demand_aggregator
