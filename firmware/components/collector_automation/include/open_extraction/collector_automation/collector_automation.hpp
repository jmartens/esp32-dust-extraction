#pragma once

#include <mutex>
#include <string>
#include <string_view>

#include "open_extraction/collector_service/collector_service.hpp"
#include "open_extraction/demand_aggregator/demand_aggregator.hpp"

namespace open_extraction::collector_automation {

// Serializes collector requests, demand transitions, and timer processing.
class CollectorAutomation final : public collector_api::ICollectorControl {
public:
  explicit CollectorAutomation(collector_service::CollectorService &service);

  // The Device UID and Unit Identifier together identify a machine Unit.
  [[nodiscard]] bool demand_started(const event::DeviceUid &device_uid,
                                    std::string_view unit_id);
  [[nodiscard]] bool demand_stopped(const event::DeviceUid &device_uid,
                                    std::string_view unit_id);
  [[nodiscard]] bool process();

  [[nodiscard]] collector_unit::CollectorState state() const override;
  [[nodiscard]] collector_unit::CollectorMode mode() const override;
  [[nodiscard]] std::string device_uid() const override;
  [[nodiscard]] bool demand_active() const override;
  [[nodiscard]] bool demand_suppressed() const override;
  [[nodiscard]] bool request_start() override;
  [[nodiscard]] bool request_stop() override;
  [[nodiscard]] bool request_reset() override;
  [[nodiscard]] bool request_mode(collector_unit::CollectorMode mode) override;

private:
  [[nodiscard]] static std::string unit_key(const event::DeviceUid &device_uid,
                                            std::string_view unit_id);

  collector_service::CollectorService &service_;
  demand_aggregator::DemandAggregator demands_;
  mutable std::mutex mutex_;
};

} // namespace open_extraction::collector_automation
