#include <chrono>
#include <utility>

#include "unity.h"

#include "open_extraction/collector_events/collector_fault.hpp"
#include "open_extraction/event/event.hpp"
#include "open_extraction/event_json/event_json_codec.hpp"
#include "open_extraction/machine_demand_events/machine_demand_stopped.hpp"
#include "open_extraction/machine_demand_events/machine_sensor_fault.hpp"
#include "open_extraction/machine_demand_events/machine_sensor_recovered.hpp"

namespace {

using open_extraction::event::DeviceUid;
using open_extraction::event::Event;
using open_extraction::event::EventId;
using open_extraction::event::EventMetadata;
using open_extraction::event::EventType;
using open_extraction::event::Timestamp;
using open_extraction::event_json::EventJsonCodec;

class TestEvent final : public Event {
public:
  explicit TestEvent(EventMetadata metadata) : Event(std::move(metadata)) {}
};

TestEvent create_event() {
  return TestEvent({
      .id =
          EventId::from_string("ea290ba8-5255-4c7f-9fc6-9a1b94d5a742").value(),
      .type = EventType::from_string("collector.started").value(),
      .occurred_at = Timestamp(std::chrono::milliseconds(1'726'258'400'123)),
      .originating_device =
          DeviceUid::from_string("CONTROLLER-58BF25A77109").value(),
  });
}

} // namespace

TEST_CASE("the event JSON codec serializes event metadata", "[event_json]") {
  const auto serialized = EventJsonCodec::serialize(create_event());

  TEST_ASSERT_TRUE(serialized.has_value());
  TEST_ASSERT_EQUAL_STRING(
      "{\"event_id\":\"ea290ba8-5255-4c7f-9fc6-9a1b94d5a742\","
      "\"event_type\":\"collector.started\","
      "\"occurred_at_unix_ms\":1726258400123,"
      "\"originating_device\":\"CONTROLLER-58BF25A77109\"}",
      serialized->c_str());
}

TEST_CASE("the event JSON codec serializes collector fault reason",
          "[event_json]") {
  const open_extraction::collector_events::CollectorFault fault(
      EventId::from_string("ea290ba8-5255-4c7f-9fc6-9a1b94d5a742").value(),
      Timestamp(std::chrono::milliseconds(1'726'258'400'123)),
      DeviceUid::from_string("COLLECTOR-58BF25A77109").value(),
      "motor overload");
  const auto serialized = EventJsonCodec::serialize(fault);

  TEST_ASSERT_TRUE(serialized.has_value());
  TEST_ASSERT_EQUAL_STRING(
      "{\"event_id\":\"ea290ba8-5255-4c7f-9fc6-9a1b94d5a742\","
      "\"event_type\":\"collector.fault\","
      "\"occurred_at_unix_ms\":1726258400123,"
      "\"originating_device\":\"COLLECTOR-58BF25A77109\","
      "\"reason\":\"motor overload\"}",
      serialized->c_str());
}

TEST_CASE("the event JSON codec serializes the originating unit identifier",
          "[event_json]") {
  const open_extraction::machine_demand_events::MachineDemandStopped stopped(
      EventId::from_string("ea290ba8-5255-4c7f-9fc6-9a1b94d5a742").value(),
      Timestamp(std::chrono::milliseconds(1'726'258'400'123)),
      DeviceUid::from_string("MACHINE-58BF25A77109").value(), "saw-1");
  const auto serialized = EventJsonCodec::serialize(stopped);

  TEST_ASSERT_TRUE(serialized.has_value());
  TEST_ASSERT_EQUAL_STRING(
      "{\"event_id\":\"ea290ba8-5255-4c7f-9fc6-9a1b94d5a742\","
      "\"event_type\":\"machine_demand.stopped\","
      "\"occurred_at_unix_ms\":1726258400123,"
      "\"originating_device\":\"MACHINE-58BF25A77109\","
      "\"unit_id\":\"saw-1\"}",
      serialized->c_str());
}

TEST_CASE("sensor fault and recovery JSON retain device and unit identity",
          "[event_json]") {
  const auto id =
      EventId::from_string("ea290ba8-5255-4c7f-9fc6-9a1b94d5a742").value();
  const auto timestamp =
      Timestamp(std::chrono::milliseconds(1'726'258'400'123));
  const auto device = DeviceUid::from_string("MACHINE-58BF25A77109").value();
  const open_extraction::machine_demand_events::MachineSensorFault fault(
      id, timestamp, device, "saw-1");
  const open_extraction::machine_demand_events::MachineSensorRecovered
      recovered(id, timestamp, device, "saw-1");
  const auto fault_json = EventJsonCodec::serialize(fault);
  const auto recovered_json = EventJsonCodec::serialize(recovered);
  TEST_ASSERT_TRUE(fault_json.has_value());
  TEST_ASSERT_TRUE(recovered_json.has_value());
  TEST_ASSERT_EQUAL_STRING(
      "{\"event_id\":\"ea290ba8-5255-4c7f-9fc6-9a1b94d5a742\","
      "\"event_type\":\"machine_sensor.fault\","
      "\"occurred_at_unix_ms\":1726258400123,"
      "\"originating_device\":\"MACHINE-58BF25A77109\","
      "\"unit_id\":\"saw-1\",\"reason\":\"sensor_reading_unavailable\"}",
      fault_json->c_str());
  TEST_ASSERT_EQUAL_STRING(
      "{\"event_id\":\"ea290ba8-5255-4c7f-9fc6-9a1b94d5a742\","
      "\"event_type\":\"machine_sensor.recovered\","
      "\"occurred_at_unix_ms\":1726258400123,"
      "\"originating_device\":\"MACHINE-58BF25A77109\","
      "\"unit_id\":\"saw-1\"}",
      recovered_json->c_str());
}
