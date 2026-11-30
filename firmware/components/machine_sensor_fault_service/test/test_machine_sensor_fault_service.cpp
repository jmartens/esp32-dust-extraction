#include <chrono>
#include <string>
#include <vector>

#include "open_extraction/machine_sensor_fault_service/machine_sensor_fault_service.hpp"
#include "unity.h"

namespace {

using open_extraction::event::DeviceUid;
using open_extraction::event::Event;
using open_extraction::event::EventId;
using open_extraction::event::EventIdGenerator;
using open_extraction::event::EventType;
using open_extraction::event::Timestamp;
using open_extraction::event_dispatcher::EventDispatcher;
using open_extraction::machine_sensor_fault_service::MachineSensorFaultService;
using open_extraction::machine_sensor_fault_service::ObservationResult;
using open_extraction::machine_sensor_fault_service::SensorReadState;

class TestIds final : public EventIdGenerator {
public:
  EventId generate() override {
    auto value = std::string("ea290ba8-5255-4c7f-9fc6-9a1b94d5a740");
    value.back() = static_cast<char>('0' + ++count);
    return EventId::from_string(value).value();
  }
  int count{};
};

struct Report {
  std::string type;
  std::string device;
  std::string unit;
  std::string id;
  std::string reason;
  Timestamp timestamp;
};

struct Fixture {
  EventDispatcher dispatcher;
  TestIds ids;
  MachineSensorFaultService service{
      ids, [] { return Timestamp(std::chrono::milliseconds(1234)); },
      dispatcher};
  std::vector<Report> reports;

  Fixture() {
    for (const char *type :
         {"machine_sensor.fault", "machine_sensor.recovered"}) {
      (void)dispatcher.subscribe(
          EventType::from_string(type).value(), [this](const Event &event) {
            const auto device =
                DeviceUid::from_string(std::string(event.originating_device()))
                    .value();
            TEST_ASSERT_EQUAL(
                event.event_type() == "machine_sensor.fault",
                service.fault_active(device, event.unit_id().value()));
            reports.push_back({std::string(event.event_type()),
                               std::string(event.originating_device()),
                               std::string(event.unit_id().value()),
                               std::string(event.event_id()),
                               std::string(event.fault_reason().value_or("")),
                               event.occurred_at()});
          });
    }
  }
};

} // namespace

TEST_CASE(
    "Controller sensor fault service elevates and clears once per episode",
    "[machine_sensor_fault_service]") {
  Fixture f;
  const auto device = DeviceUid::from_string("MACHINE-58BF25A77109").value();
  TEST_ASSERT_TRUE(f.service.observe(device, "SAW", SensorReadState::valid) ==
                   ObservationResult::success);
  TEST_ASSERT_TRUE(f.reports.empty());
  TEST_ASSERT_TRUE(f.service.observe(device, "SAW", SensorReadState::failed) ==
                   ObservationResult::success);
  TEST_ASSERT_TRUE(f.service.observe(device, "SAW", SensorReadState::failed) ==
                   ObservationResult::success);
  TEST_ASSERT_TRUE(f.service.fault_active(device, "SAW"));
  TEST_ASSERT_EQUAL_UINT32(1, f.reports.size());
  TEST_ASSERT_EQUAL_STRING("machine_sensor.fault", f.reports[0].type.c_str());
  TEST_ASSERT_EQUAL_STRING("sensor_reading_unavailable",
                           f.reports[0].reason.c_str());
  TEST_ASSERT_TRUE(f.service.observe(device, "SAW", SensorReadState::valid) ==
                   ObservationResult::success);
  TEST_ASSERT_TRUE(f.service.observe(device, "SAW", SensorReadState::valid) ==
                   ObservationResult::success);
  TEST_ASSERT_FALSE(f.service.fault_active(device, "SAW"));
  TEST_ASSERT_EQUAL_UINT32(2, f.reports.size());
  TEST_ASSERT_EQUAL_STRING("machine_sensor.recovered",
                           f.reports[1].type.c_str());
  TEST_ASSERT_EQUAL_STRING("", f.reports[1].reason.c_str());
  TEST_ASSERT_TRUE(f.service.observe(device, "SAW", SensorReadState::failed) ==
                   ObservationResult::success);
  TEST_ASSERT_TRUE(f.service.observe(device, "SAW", SensorReadState::valid) ==
                   ObservationResult::success);
  TEST_ASSERT_EQUAL_UINT32(4, f.reports.size());
  TEST_ASSERT_EQUAL_STRING("machine_sensor.fault", f.reports[2].type.c_str());
  TEST_ASSERT_EQUAL_STRING("machine_sensor.recovered",
                           f.reports[3].type.c_str());
  TEST_ASSERT_EQUAL_INT(4, f.ids.count);
  for (std::size_t i = 0; i < f.reports.size(); ++i) {
    TEST_ASSERT_EQUAL_STRING("MACHINE-58BF25A77109",
                             f.reports[i].device.c_str());
    TEST_ASSERT_EQUAL_STRING("SAW", f.reports[i].unit.c_str());
    TEST_ASSERT_TRUE(f.reports[i].timestamp ==
                     Timestamp(std::chrono::milliseconds(1234)));
    if (i != 0) {
      TEST_ASSERT_TRUE(f.reports[i - 1].id != f.reports[i].id);
    }
  }
}

TEST_CASE("Controller sensor faults isolate both device and unit identity",
          "[machine_sensor_fault_service]") {
  Fixture f;
  const auto first = DeviceUid::from_string("MACHINE-58BF25A77109").value();
  const auto second = DeviceUid::from_string("MACHINE-58BF25A77110").value();
  TEST_ASSERT_TRUE(f.service.observe(first, "SAW", SensorReadState::failed) ==
                   ObservationResult::success);
  TEST_ASSERT_TRUE(f.service.observe(first, "DRILL", SensorReadState::failed) ==
                   ObservationResult::success);
  TEST_ASSERT_TRUE(f.service.observe(second, "SAW", SensorReadState::failed) ==
                   ObservationResult::success);
  TEST_ASSERT_TRUE(f.service.observe(second, "SAW", SensorReadState::valid) ==
                   ObservationResult::success);
  TEST_ASSERT_TRUE(f.service.fault_active(first, "SAW"));
  TEST_ASSERT_TRUE(f.service.fault_active(first, "DRILL"));
  TEST_ASSERT_FALSE(f.service.fault_active(second, "SAW"));
  TEST_ASSERT_TRUE(f.service.observe(first, "SAW", SensorReadState::failed) ==
                   ObservationResult::success);
  TEST_ASSERT_EQUAL_UINT32(4, f.reports.size());
  TEST_ASSERT_EQUAL_STRING("DRILL", f.reports[1].unit.c_str());
  TEST_ASSERT_EQUAL_STRING("MACHINE-58BF25A77110", f.reports[2].device.c_str());
  TEST_ASSERT_TRUE(f.service.observe(first, "DRILL", SensorReadState::valid) ==
                   ObservationResult::success);
  TEST_ASSERT_TRUE(f.service.fault_active(first, "SAW"));
  TEST_ASSERT_FALSE(f.service.fault_active(first, "DRILL"));
  TEST_ASSERT_EQUAL_UINT32(5, f.reports.size());
}

TEST_CASE("Controller sensor fault service rejects an unavailable clock",
          "[machine_sensor_fault_service]") {
  Fixture f;
  MachineSensorFaultService unavailable(f.ids, {}, f.dispatcher);
  const auto device = DeviceUid::from_string("MACHINE-58BF25A77109").value();
  TEST_ASSERT_FALSE(unavailable.available());
  TEST_ASSERT_TRUE(
      unavailable.observe(device, "SAW", SensorReadState::failed) ==
      ObservationResult::clock_unavailable);
  TEST_ASSERT_TRUE(unavailable.observe(device, "SAW", SensorReadState::valid) ==
                   ObservationResult::clock_unavailable);
  TEST_ASSERT_FALSE(unavailable.fault_active(device, "SAW"));
  TEST_ASSERT_TRUE(f.reports.empty());
  TEST_ASSERT_EQUAL_INT(0, f.ids.count);
}

TEST_CASE(
    "invalid sensor read state cannot elevate or clear a Controller fault",
    "[machine_sensor_fault_service]") {
  Fixture f;
  const auto device = DeviceUid::from_string("MACHINE-58BF25A77109").value();
  const auto invalid = static_cast<SensorReadState>(99);
  TEST_ASSERT_TRUE(f.service.observe(device, "SAW", invalid) ==
                   ObservationResult::invalid_read_state);
  TEST_ASSERT_FALSE(f.service.fault_active(device, "SAW"));
  TEST_ASSERT_TRUE(f.reports.empty());
  TEST_ASSERT_TRUE(f.service.observe(device, "SAW", SensorReadState::failed) ==
                   ObservationResult::success);
  TEST_ASSERT_TRUE(f.service.observe(device, "SAW", invalid) ==
                   ObservationResult::invalid_read_state);
  TEST_ASSERT_TRUE(f.service.fault_active(device, "SAW"));
  TEST_ASSERT_EQUAL_UINT32(1, f.reports.size());
  TEST_ASSERT_EQUAL_INT(1, f.ids.count);
  TEST_ASSERT_TRUE(f.service.observe(device, "SAW", SensorReadState::valid) ==
                   ObservationResult::success);
  TEST_ASSERT_FALSE(f.service.fault_active(device, "SAW"));
  TEST_ASSERT_EQUAL_UINT32(2, f.reports.size());
}

TEST_CASE("Controller sensor observations reject empty unit identities",
          "[machine_sensor_fault_service]") {
  Fixture f;
  const auto device = DeviceUid::from_string("MACHINE-58BF25A77109").value();
  TEST_ASSERT_TRUE(f.service.observe(device, "", SensorReadState::failed) ==
                   ObservationResult::invalid_unit_id);
  TEST_ASSERT_TRUE(f.service.observe(device, "", SensorReadState::valid) ==
                   ObservationResult::invalid_unit_id);
  TEST_ASSERT_FALSE(f.service.fault_active(device, ""));
  TEST_ASSERT_TRUE(f.reports.empty());
  TEST_ASSERT_EQUAL_INT(0, f.ids.count);
}
