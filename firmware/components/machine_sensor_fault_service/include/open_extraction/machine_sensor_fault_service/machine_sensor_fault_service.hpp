#pragma once

#include <functional>
#include <set>
#include <string>
#include <string_view>
#include <utility>

#include "open_extraction/event/event.hpp"
#include "open_extraction/event_dispatcher/event_dispatcher.hpp"

namespace open_extraction::machine_sensor_fault_service {

enum class SensorReadState { failed, valid };

enum class ObservationResult {
  success,
  clock_unavailable,
  invalid_unit_id,
  invalid_read_state,
};

class IMachineSensorObserver {
public:
  virtual ~IMachineSensorObserver() = default;
  [[nodiscard]] virtual bool available() const = 0;
  [[nodiscard]] virtual ObservationResult
  observe(const event::DeviceUid &device_uid, std::string_view unit_id,
          SensorReadState state) = 0;
};

// Controller-owned policy: elevate the first failed read, clear on the first
// valid read. This state is volatile and says nothing about physical safety.
class MachineSensorFaultService final : public IMachineSensorObserver {
public:
  using Clock = std::function<event::Timestamp()>;

  // Dependencies must outlive the service. An empty clock makes it unavailable.
  // Observations are rejected without state changes while unavailable. The
  // service must outlive its producers. Invoke observations serially on the
  // Controller.
  MachineSensorFaultService(event::EventIdGenerator &id_generator, Clock clock,
                            event_dispatcher::EventDispatcher &dispatcher);
  MachineSensorFaultService(const MachineSensorFaultService &) = delete;
  MachineSensorFaultService &
  operator=(const MachineSensorFaultService &) = delete;
  MachineSensorFaultService(MachineSensorFaultService &&) = delete;
  MachineSensorFaultService &operator=(MachineSensorFaultService &&) = delete;

  [[nodiscard]] bool available() const override;
  [[nodiscard]] ObservationResult observe(const event::DeviceUid &device_uid,
                                          std::string_view unit_id,
                                          SensorReadState state) override;
  [[nodiscard]] bool fault_active(const event::DeviceUid &device_uid,
                                  std::string_view unit_id) const;

private:
  event::EventIdGenerator &id_generator_;
  Clock clock_;
  event_dispatcher::EventDispatcher &dispatcher_;
  std::set<std::pair<std::string, std::string>> active_faults_;
};

} // namespace open_extraction::machine_sensor_fault_service
