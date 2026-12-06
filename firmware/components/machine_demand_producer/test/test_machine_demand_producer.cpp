#include <chrono>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "open_extraction/machine_demand_producer/machine_demand_producer.hpp"
#include "unity.h"

namespace {

using namespace std::chrono_literals;
using open_extraction::current_sensor::ICurrentSensor;
using open_extraction::event::DeviceUid;
using open_extraction::event::Event;
using open_extraction::event::EventId;
using open_extraction::event::EventIdGenerator;
using open_extraction::event::EventType;
using open_extraction::event::Timestamp;
using open_extraction::event_dispatcher::EventDispatcher;
using open_extraction::machine_demand_producer::MachineDemandProducer;
using open_extraction::machine_demand_producer::SampleStatus;
using open_extraction::machine_demand_source::CalibrationState;
using open_extraction::machine_demand_source::IMachineDemandSource;
using open_extraction::machine_demand_threshold::DemandTransition;
using open_extraction::machine_demand_threshold::MachineDemandThresholdProfile;
using open_extraction::machine_demand_threshold::MonotonicClock;
using open_extraction::machine_sensor_fault_service::IMachineSensorObserver;
using open_extraction::machine_sensor_fault_service::ObservationResult;
using open_extraction::machine_sensor_fault_service::SensorReadState;

class FakeSensor final : public ICurrentSensor {
public:
  std::optional<float> read_current_rms() override {
    ++reads;
    return reading;
  }
  CalibrationState calibration() const override { return current_calibration; }
  void apply_calibration(const CalibrationState &value) override {
    current_calibration = value;
    ++applications;
  }

  std::optional<float> reading;
  CalibrationState current_calibration{};
  int reads{};
  int applications{};
};

class TestIds final : public EventIdGenerator {
public:
  EventId generate() override {
    ++count;
    auto value = std::string("ea290ba8-5255-4c7f-9fc6-9a1b94d5a740");
    value.back() = static_cast<char>('1' + count);
    return EventId::from_string(value).value();
  }
  int count{};
};

struct CapturedEvent {
  std::string type;
  std::string unit;
  std::string device;
  std::string id;
  Timestamp timestamp;
};

struct Fixture {
  FakeSensor sensor;
  EventDispatcher dispatcher;
  TestIds ids;
  std::vector<CapturedEvent> events;
  int clock_calls{};
  open_extraction::machine_sensor_fault_service::MachineSensorFaultService
      sensor_faults{ids,
                    [this] {
                      ++clock_calls;
                      return Timestamp(1234ms);
                    },
                    dispatcher};

  Fixture() {
    for (const char *type :
         {"machine_demand.started", "machine_demand.stopped"}) {
      (void)dispatcher.subscribe(
          EventType::from_string(type).value(), [this](const Event &event) {
            events.push_back({std::string(event.event_type()),
                              std::string(event.unit_id().value()),
                              std::string(event.originating_device()),
                              std::string(event.event_id()),
                              event.occurred_at()});
          });
    }
  }

  std::optional<MachineDemandProducer>
  create(const std::optional<MachineDemandThresholdProfile> &profile =
             MachineDemandThresholdProfile{8.0F, 2.0F, 100ms},
         const std::optional<CalibrationState> &calibration =
             CalibrationState{true, 2.5F},
         std::string unit = "SAW-01") {
    return MachineDemandProducer::create(
        sensor, profile, calibration,
        DeviceUid::from_string("MACHINE-58BF25A77109").value(), std::move(unit),
        ids,
        [this] {
          ++clock_calls;
          return Timestamp(1234ms);
        },
        dispatcher, sensor_faults);
  }
};

std::optional<DemandTransition> checked_sample(MachineDemandProducer &producer,
                                               MonotonicClock::time_point now) {
  const auto result = producer.sample(now);
  TEST_ASSERT_TRUE(result.observation_result == ObservationResult::success);
  TEST_ASSERT_TRUE(result.status == (result.transition
                                         ? SampleStatus::success
                                         : SampleStatus::sensor_read_failed));
  return result.transition;
}

} // namespace

TEST_CASE("producer rejects incomplete or invalid configuration before "
          "applying calibration",
          "[machine_demand_producer]") {
  Fixture fixture;
  TEST_ASSERT_FALSE(fixture.create(std::nullopt).has_value());
  TEST_ASSERT_FALSE(
      fixture.create(MachineDemandThresholdProfile{2.0F, 3.0F, 100ms})
          .has_value());
  TEST_ASSERT_FALSE(
      fixture.create(MachineDemandThresholdProfile{8.0F, 2.0F, std::nullopt})
          .has_value());
  const MachineDemandThresholdProfile profile{8.0F, 2.0F, 100ms};
  TEST_ASSERT_FALSE(fixture.create(profile, std::nullopt).has_value());
  TEST_ASSERT_FALSE(
      fixture.create(profile, CalibrationState{true, 0.0F}).has_value());
  TEST_ASSERT_FALSE(
      fixture
          .create(
              profile,
              CalibrationState{false, std::numeric_limits<float>::quiet_NaN()})
          .has_value());
  TEST_ASSERT_FALSE(
      fixture.create(profile, CalibrationState{true, 1.0F}, "").has_value());
  TEST_ASSERT_FALSE(MachineDemandProducer::create(
                        fixture.sensor, profile, CalibrationState{true, 1.0F},
                        DeviceUid::from_string("MACHINE-58BF25A77109").value(),
                        "SAW-01", fixture.ids, {}, fixture.dispatcher,
                        fixture.sensor_faults)
                        .has_value());
  TEST_ASSERT_EQUAL_INT(0, fixture.sensor.applications);
}

TEST_CASE("producer emits debounced unit transitions and diagnostics",
          "[machine_demand_producer]") {
  Fixture fixture;
  auto producer = fixture.create();
  TEST_ASSERT_TRUE(producer.has_value());
  IMachineDemandSource &source = *producer;
  TEST_ASSERT_TRUE((source.calibration() == CalibrationState{true, 2.5F}));
  const MonotonicClock::time_point start{};

  fixture.sensor.reading = 8.0F;
  TEST_ASSERT_TRUE(checked_sample(*producer, start) == DemandTransition::none);
  TEST_ASSERT_TRUE(checked_sample(*producer, start + 99ms) ==
                   DemandTransition::none);
  TEST_ASSERT_TRUE(checked_sample(*producer, start + 100ms) ==
                   DemandTransition::started);
  TEST_ASSERT_TRUE(source.demand_active());
  fixture.sensor.reading = 5.0F;
  TEST_ASSERT_TRUE(checked_sample(*producer, start + 101ms) ==
                   DemandTransition::none);
  fixture.sensor.reading = 2.0F;
  TEST_ASSERT_TRUE(checked_sample(*producer, start + 102ms) ==
                   DemandTransition::none);
  TEST_ASSERT_TRUE(checked_sample(*producer, start + 202ms) ==
                   DemandTransition::stopped);
  TEST_ASSERT_FALSE(source.demand_active());
  TEST_ASSERT_TRUE(checked_sample(*producer, start + 203ms) ==
                   DemandTransition::none);

  TEST_ASSERT_EQUAL_INT(7, fixture.sensor.reads);
  TEST_ASSERT_EQUAL_UINT32(1, source.diagnostics().demand_started_count);
  TEST_ASSERT_EQUAL_UINT32(1, source.diagnostics().demand_stopped_count);
  TEST_ASSERT_EQUAL_UINT32(0, source.diagnostics().read_error_count);
  TEST_ASSERT_EQUAL_INT(2, fixture.ids.count);
  TEST_ASSERT_EQUAL_INT(2, fixture.clock_calls);
  TEST_ASSERT_EQUAL_UINT32(2, fixture.events.size());
  TEST_ASSERT_EQUAL_STRING("machine_demand.started",
                           fixture.events[0].type.c_str());
  TEST_ASSERT_EQUAL_STRING("machine_demand.stopped",
                           fixture.events[1].type.c_str());
  TEST_ASSERT_EQUAL_STRING("SAW-01", fixture.events[0].unit.c_str());
  TEST_ASSERT_EQUAL_STRING("SAW-01", fixture.events[1].unit.c_str());
  TEST_ASSERT_EQUAL_STRING("MACHINE-58BF25A77109",
                           fixture.events[0].device.c_str());
  TEST_ASSERT_EQUAL_STRING("MACHINE-58BF25A77109",
                           fixture.events[1].device.c_str());
  TEST_ASSERT_EQUAL_STRING("ea290ba8-5255-4c7f-9fc6-9a1b94d5a742",
                           fixture.events[0].id.c_str());
  TEST_ASSERT_EQUAL_STRING("ea290ba8-5255-4c7f-9fc6-9a1b94d5a743",
                           fixture.events[1].id.c_str());
  TEST_ASSERT_TRUE(fixture.events[0].timestamp == Timestamp(1234ms));
  TEST_ASSERT_TRUE(fixture.events[1].timestamp == Timestamp(1234ms));
}

TEST_CASE("producer counts failures and restarts pending debounce without "
          "stopping demand",
          "[machine_demand_producer]") {
  Fixture fixture;
  auto producer = fixture.create();
  TEST_ASSERT_TRUE(producer.has_value());
  const MonotonicClock::time_point start{};
  fixture.sensor.reading = 8.0F;
  TEST_ASSERT_TRUE(checked_sample(*producer, start) == DemandTransition::none);
  fixture.sensor.reading = std::nullopt;
  TEST_ASSERT_FALSE(checked_sample(*producer, start + 50ms).has_value());
  fixture.sensor.reading = 8.0F;
  TEST_ASSERT_TRUE(checked_sample(*producer, start + 100ms) ==
                   DemandTransition::none);
  TEST_ASSERT_TRUE(checked_sample(*producer, start + 200ms) ==
                   DemandTransition::started);
  fixture.sensor.reading = 2.0F;
  TEST_ASSERT_TRUE(checked_sample(*producer, start + 201ms) ==
                   DemandTransition::none);
  fixture.sensor.reading = std::numeric_limits<float>::quiet_NaN();
  TEST_ASSERT_FALSE(checked_sample(*producer, start + 250ms).has_value());
  fixture.sensor.reading = -1.0F;
  TEST_ASSERT_FALSE(checked_sample(*producer, start + 251ms).has_value());
  TEST_ASSERT_TRUE(producer->demand_active());
  fixture.sensor.reading = 2.0F;
  TEST_ASSERT_TRUE(checked_sample(*producer, start + 300ms) ==
                   DemandTransition::none);
  TEST_ASSERT_TRUE(checked_sample(*producer, start + 399ms) ==
                   DemandTransition::none);
  TEST_ASSERT_TRUE(checked_sample(*producer, start + 400ms) ==
                   DemandTransition::stopped);
  TEST_ASSERT_EQUAL_UINT32(3, producer->diagnostics().read_error_count);
  TEST_ASSERT_EQUAL_UINT32(1, producer->diagnostics().demand_started_count);
  TEST_ASSERT_EQUAL_UINT32(1, producer->diagnostics().demand_stopped_count);
  TEST_ASSERT_EQUAL_UINT32(2, fixture.events.size());
}

TEST_CASE("producer applies caller calibration and cancels pending debounce",
          "[machine_demand_producer]") {
  Fixture fixture;
  auto producer = fixture.create();
  TEST_ASSERT_TRUE(producer.has_value());
  IMachineDemandSource &source = *producer;
  const MonotonicClock::time_point start{};
  fixture.sensor.reading = 8.0F;
  TEST_ASSERT_TRUE(checked_sample(*producer, start) == DemandTransition::none);
  source.apply_calibration({true, 3.0F});
  TEST_ASSERT_TRUE((source.calibration() == CalibrationState{true, 3.0F}));
  TEST_ASSERT_EQUAL_INT(2, fixture.sensor.applications);
  TEST_ASSERT_TRUE(checked_sample(*producer, start + 100ms) ==
                   DemandTransition::none);
  TEST_ASSERT_TRUE(checked_sample(*producer, start + 200ms) ==
                   DemandTransition::started);
  TEST_ASSERT_EQUAL_UINT32(0, source.diagnostics().read_error_count);
}

TEST_CASE("active demand survives repeated sensor failures until a fresh stop "
          "debounce",
          "[machine_demand_producer]") {
  Fixture fixture;
  auto producer = fixture.create();
  TEST_ASSERT_TRUE(producer.has_value());
  const MonotonicClock::time_point start{};

  fixture.sensor.reading = 8.0F;
  TEST_ASSERT_TRUE(checked_sample(*producer, start) == DemandTransition::none);
  TEST_ASSERT_TRUE(checked_sample(*producer, start + 100ms) ==
                   DemandTransition::started);
  fixture.sensor.reading = 2.0F;
  TEST_ASSERT_TRUE(checked_sample(*producer, start + 101ms) ==
                   DemandTransition::none);
  fixture.sensor.reading = std::nullopt;
  TEST_ASSERT_FALSE(checked_sample(*producer, start + 150ms).has_value());
  TEST_ASSERT_FALSE(checked_sample(*producer, start + 500ms).has_value());
  TEST_ASSERT_TRUE(producer->demand_active());
  TEST_ASSERT_EQUAL_UINT32(2, producer->diagnostics().read_error_count);
  TEST_ASSERT_EQUAL_UINT32(0, producer->diagnostics().demand_stopped_count);
  TEST_ASSERT_EQUAL_UINT32(1, fixture.events.size());
  TEST_ASSERT_EQUAL_STRING("machine_demand.started",
                           fixture.events[0].type.c_str());

  fixture.sensor.reading = 2.0F;
  TEST_ASSERT_TRUE(checked_sample(*producer, start + 501ms) ==
                   DemandTransition::none);
  TEST_ASSERT_TRUE(checked_sample(*producer, start + 600ms) ==
                   DemandTransition::none);
  TEST_ASSERT_TRUE(producer->demand_active());
  TEST_ASSERT_TRUE(checked_sample(*producer, start + 601ms) ==
                   DemandTransition::stopped);
  TEST_ASSERT_FALSE(producer->demand_active());
  TEST_ASSERT_EQUAL_UINT32(1, producer->diagnostics().demand_stopped_count);
  TEST_ASSERT_EQUAL_UINT32(2, fixture.events.size());
  TEST_ASSERT_EQUAL_STRING("machine_demand.stopped",
                           fixture.events[1].type.c_str());
}

TEST_CASE(
    "producer preserves uncalibrated non-unity factors on creation and update",
    "[machine_demand_producer]") {
  Fixture fixture;
  const CalibrationState initial{false, 3.0F};
  auto producer =
      fixture.create(MachineDemandThresholdProfile{8.0F, 2.0F, 100ms}, initial);
  TEST_ASSERT_TRUE(producer.has_value());
  IMachineDemandSource &source = *producer;
  TEST_ASSERT_TRUE(fixture.sensor.current_calibration == initial);
  TEST_ASSERT_TRUE(source.calibration() == initial);
  TEST_ASSERT_EQUAL_INT(1, fixture.sensor.applications);

  const CalibrationState updated{false, 4.0F};
  source.apply_calibration(updated);
  TEST_ASSERT_TRUE(fixture.sensor.current_calibration == updated);
  TEST_ASSERT_TRUE(source.calibration() == updated);
  TEST_ASSERT_EQUAL_INT(2, fixture.sensor.applications);
}

TEST_CASE("producers keep unit state and debounce independent",
          "[machine_demand_producer]") {
  Fixture first;
  FakeSensor second_sensor;
  auto saw = first.create();
  auto drill = MachineDemandProducer::create(
      second_sensor, MachineDemandThresholdProfile{4.0F, 1.0F, 50ms},
      CalibrationState{false, 1.0F},
      DeviceUid::from_string("MACHINE-58BF25A77109").value(), "DRILL-02",
      first.ids, [] { return Timestamp(1234ms); }, first.dispatcher,
      first.sensor_faults);
  TEST_ASSERT_TRUE(saw.has_value());
  TEST_ASSERT_TRUE(drill.has_value());
  const MonotonicClock::time_point start{};
  first.sensor.reading = 8.0F;
  second_sensor.reading = 4.0F;
  TEST_ASSERT_TRUE(checked_sample(*saw, start) == DemandTransition::none);
  TEST_ASSERT_TRUE(checked_sample(*drill, start) == DemandTransition::none);
  TEST_ASSERT_TRUE(checked_sample(*drill, start + 50ms) ==
                   DemandTransition::started);
  TEST_ASSERT_FALSE(saw->demand_active());
  TEST_ASSERT_TRUE(checked_sample(*saw, start + 100ms) ==
                   DemandTransition::started);
  TEST_ASSERT_EQUAL_UINT32(2, first.events.size());
  TEST_ASSERT_EQUAL_STRING("DRILL-02", first.events[0].unit.c_str());
  TEST_ASSERT_EQUAL_STRING("SAW-01", first.events[1].unit.c_str());
  TEST_ASSERT_EQUAL_UINT32(1, saw->diagnostics().demand_started_count);
  TEST_ASSERT_EQUAL_UINT32(1, drill->diagnostics().demand_started_count);
}

TEST_CASE("producer accepts zero debounce for immediate transitions",
          "[machine_demand_producer]") {
  Fixture fixture;
  auto producer =
      fixture.create(MachineDemandThresholdProfile{8.0F, 2.0F, 0ms});
  TEST_ASSERT_TRUE(producer.has_value());
  const MonotonicClock::time_point start{};
  fixture.sensor.reading = 8.0F;
  TEST_ASSERT_TRUE(checked_sample(*producer, start) ==
                   DemandTransition::started);
  fixture.sensor.reading = 2.0F;
  TEST_ASSERT_TRUE(checked_sample(*producer, start + 1ms) ==
                   DemandTransition::stopped);
  TEST_ASSERT_EQUAL_UINT32(2, fixture.events.size());
}

TEST_CASE("sensor fault and recovery are dispatched once per state transition",
          "[machine_demand_producer]") {
  Fixture fixture;
  std::vector<CapturedEvent> reports;
  std::vector<std::string> reasons;
  for (const char *type :
       {"machine_sensor.fault", "machine_sensor.recovered"}) {
    (void)fixture.dispatcher.subscribe(
        EventType::from_string(type).value(), [&](const Event &event) {
          reports.push_back({std::string(event.event_type()),
                             std::string(event.unit_id().value()),
                             std::string(event.originating_device()),
                             std::string(event.event_id()),
                             event.occurred_at()});
          reasons.emplace_back(event.fault_reason().value_or(""));
        });
  }
  auto producer = fixture.create();
  TEST_ASSERT_TRUE(producer.has_value());
  const MonotonicClock::time_point start{};
  fixture.sensor.reading = 8.0F;
  TEST_ASSERT_TRUE(checked_sample(*producer, start) == DemandTransition::none);
  TEST_ASSERT_TRUE(checked_sample(*producer, start + 100ms) ==
                   DemandTransition::started);

  fixture.sensor.reading = std::nullopt;
  TEST_ASSERT_FALSE(checked_sample(*producer, start + 101ms).has_value());
  fixture.sensor.reading = std::numeric_limits<float>::quiet_NaN();
  TEST_ASSERT_FALSE(checked_sample(*producer, start + 102ms).has_value());
  fixture.sensor.reading = -1.0F;
  TEST_ASSERT_FALSE(checked_sample(*producer, start + 103ms).has_value());
  TEST_ASSERT_TRUE(producer->demand_active());
  TEST_ASSERT_EQUAL_UINT32(3, producer->diagnostics().read_error_count);
  TEST_ASSERT_EQUAL_UINT32(1, reports.size());
  TEST_ASSERT_EQUAL_STRING("machine_sensor.fault", reports[0].type.c_str());
  TEST_ASSERT_EQUAL_STRING("sensor_reading_unavailable", reasons[0].c_str());

  producer->apply_calibration({true, 3.0F});
  TEST_ASSERT_EQUAL_UINT32(1, reports.size());
  fixture.sensor.reading = 2.0F;
  TEST_ASSERT_TRUE(checked_sample(*producer, start + 104ms) ==
                   DemandTransition::none);
  TEST_ASSERT_TRUE(checked_sample(*producer, start + 203ms) ==
                   DemandTransition::none);
  TEST_ASSERT_TRUE(producer->demand_active());
  TEST_ASSERT_EQUAL_UINT32(2, reports.size());
  TEST_ASSERT_EQUAL_STRING("machine_sensor.recovered", reports[1].type.c_str());
  TEST_ASSERT_EQUAL_STRING("", reasons[1].c_str());
  TEST_ASSERT_TRUE(checked_sample(*producer, start + 204ms) ==
                   DemandTransition::stopped);
  TEST_ASSERT_FALSE(producer->demand_active());
  TEST_ASSERT_EQUAL_UINT32(2, reports.size());

  fixture.sensor.reading = std::numeric_limits<float>::infinity();
  TEST_ASSERT_FALSE(checked_sample(*producer, start + 205ms).has_value());
  fixture.sensor.reading = 5.0F;
  TEST_ASSERT_TRUE(checked_sample(*producer, start + 206ms) ==
                   DemandTransition::none);
  TEST_ASSERT_TRUE(checked_sample(*producer, start + 207ms) ==
                   DemandTransition::none);
  TEST_ASSERT_EQUAL_UINT32(4, reports.size());
  TEST_ASSERT_EQUAL_STRING("machine_sensor.fault", reports[2].type.c_str());
  TEST_ASSERT_EQUAL_STRING("machine_sensor.recovered", reports[3].type.c_str());
  for (const auto &report : reports) {
    TEST_ASSERT_EQUAL_STRING("SAW-01", report.unit.c_str());
    TEST_ASSERT_EQUAL_STRING("MACHINE-58BF25A77109", report.device.c_str());
    TEST_ASSERT_TRUE(report.timestamp == Timestamp(1234ms));
  }
  TEST_ASSERT_TRUE(reports[0].id != reports[1].id);
  TEST_ASSERT_TRUE(reports[0].id != reports[2].id);
  TEST_ASSERT_TRUE(reports[2].id != reports[3].id);
  TEST_ASSERT_EQUAL_INT(6, fixture.ids.count);
  TEST_ASSERT_EQUAL_INT(6, fixture.clock_calls);
}

TEST_CASE("sensor fault reporting distinguishes device scoped unit identities",
          "[machine_demand_producer]") {
  Fixture fixture;
  FakeSensor other_sensor;
  std::vector<std::string> devices;
  std::vector<std::string> units;
  (void)fixture.dispatcher.subscribe(
      EventType::from_string("machine_sensor.fault").value(),
      [&](const Event &event) {
        devices.emplace_back(event.originating_device());
        units.emplace_back(event.unit_id().value());
      });
  auto first = fixture.create();
  auto second = MachineDemandProducer::create(
      other_sensor, MachineDemandThresholdProfile{8.0F, 2.0F, 100ms},
      CalibrationState{true, 1.0F},
      DeviceUid::from_string("MACHINE-58BF25A77110").value(), "SAW-01",
      fixture.ids, [] { return Timestamp(1234ms); }, fixture.dispatcher,
      fixture.sensor_faults);
  TEST_ASSERT_TRUE(first.has_value());
  TEST_ASSERT_TRUE(second.has_value());
  TEST_ASSERT_FALSE(
      checked_sample(*first, MonotonicClock::time_point{}).has_value());
  TEST_ASSERT_FALSE(
      checked_sample(*second, MonotonicClock::time_point{}).has_value());
  TEST_ASSERT_EQUAL_UINT32(2, devices.size());
  TEST_ASSERT_EQUAL_STRING("MACHINE-58BF25A77109", devices[0].c_str());
  TEST_ASSERT_EQUAL_STRING("MACHINE-58BF25A77110", devices[1].c_str());
  TEST_ASSERT_EQUAL_STRING("SAW-01", units[0].c_str());
  TEST_ASSERT_EQUAL_STRING("SAW-01", units[1].c_str());
}

TEST_CASE("producer reports every read to its explicit Controller observer",
          "[machine_demand_producer]") {
  using open_extraction::machine_sensor_fault_service::IMachineSensorObserver;
  using open_extraction::machine_sensor_fault_service::SensorReadState;
  class Observer final : public IMachineSensorObserver {
  public:
    bool available() const override { return true; }
    open_extraction::machine_sensor_fault_service::ObservationResult
    observe(const DeviceUid &device_uid, std::string_view unit_id,
            SensorReadState state) override {
      devices.emplace_back(device_uid.value());
      units.emplace_back(unit_id);
      states.push_back(state);
      return open_extraction::machine_sensor_fault_service::ObservationResult::
          success;
    }
    std::vector<std::string> devices;
    std::vector<std::string> units;
    std::vector<SensorReadState> states;
  } observer;
  Fixture f;
  std::size_t reports{};
  for (const char *type :
       {"machine_sensor.fault", "machine_sensor.recovered"}) {
    (void)f.dispatcher.subscribe(EventType::from_string(type).value(),
                                 [&](const Event &) { ++reports; });
  }
  auto producer = MachineDemandProducer::create(
      f.sensor, MachineDemandThresholdProfile{8.0F, 2.0F, 0ms},
      CalibrationState{true, 1.0F},
      DeviceUid::from_string("MACHINE-58BF25A77109").value(), "SAW", f.ids,
      [] { return Timestamp(1234ms); }, f.dispatcher, observer);
  TEST_ASSERT_TRUE(producer.has_value());
  TEST_ASSERT_EQUAL_INT(0, f.sensor.reads);
  TEST_ASSERT_TRUE(observer.states.empty());
  const MonotonicClock::time_point start{};
  f.sensor.reading = 8.0F;
  TEST_ASSERT_TRUE(checked_sample(*producer, start) ==
                   DemandTransition::started);
  f.sensor.reading = std::nullopt;
  TEST_ASSERT_FALSE(checked_sample(*producer, start + 1ms).has_value());
  TEST_ASSERT_FALSE(checked_sample(*producer, start + 2ms).has_value());
  TEST_ASSERT_TRUE(producer->demand_active());
  producer->apply_calibration({true, 2.0F});
  TEST_ASSERT_EQUAL_UINT32(3, observer.states.size());
  f.sensor.reading = 5.0F;
  TEST_ASSERT_TRUE(checked_sample(*producer, start + 3ms) ==
                   DemandTransition::none);
  TEST_ASSERT_TRUE(checked_sample(*producer, start + 4ms) ==
                   DemandTransition::none);
  TEST_ASSERT_EQUAL_UINT32(5, observer.states.size());
  TEST_ASSERT_TRUE(observer.states[0] == SensorReadState::valid);
  TEST_ASSERT_TRUE(observer.states[1] == SensorReadState::failed);
  TEST_ASSERT_TRUE(observer.states[2] == SensorReadState::failed);
  TEST_ASSERT_TRUE(observer.states[3] == SensorReadState::valid);
  TEST_ASSERT_TRUE(observer.states[4] == SensorReadState::valid);
  for (std::size_t i = 0; i < observer.states.size(); ++i) {
    TEST_ASSERT_EQUAL_STRING("MACHINE-58BF25A77109",
                             observer.devices[i].c_str());
    TEST_ASSERT_EQUAL_STRING("SAW", observer.units[i].c_str());
  }
  TEST_ASSERT_EQUAL_UINT32(0, reports);
  TEST_ASSERT_EQUAL_INT(1, f.ids.count);
}

TEST_CASE("producer rejects an unavailable Controller sensor fault observer",
          "[machine_demand_producer]") {
  Fixture f;
  open_extraction::machine_sensor_fault_service::MachineSensorFaultService
      unavailable(f.ids, {}, f.dispatcher);
  auto producer = MachineDemandProducer::create(
      f.sensor, MachineDemandThresholdProfile{8.0F, 2.0F, 0ms},
      CalibrationState{true, 1.0F},
      DeviceUid::from_string("MACHINE-58BF25A77109").value(), "SAW", f.ids,
      [] { return Timestamp(1234ms); }, f.dispatcher, unavailable);
  TEST_ASSERT_FALSE(producer.has_value());
  TEST_ASSERT_EQUAL_INT(0, f.sensor.applications);
  TEST_ASSERT_EQUAL_INT(0, f.sensor.reads);
  TEST_ASSERT_EQUAL_INT(0, f.ids.count);
}

TEST_CASE("producer surfaces observation failure without rolling back demand",
          "[machine_demand_producer]") {
  class RejectingObserver final : public IMachineSensorObserver {
  public:
    bool available() const override { return accepting; }
    ObservationResult observe(const DeviceUid &, std::string_view,
                              SensorReadState) override {
      ++calls;
      return accepting ? ObservationResult::success
                       : ObservationResult::clock_unavailable;
    }
    bool accepting{true};
    int calls{};
  } observer;
  Fixture f;
  auto producer = MachineDemandProducer::create(
      f.sensor, MachineDemandThresholdProfile{8.0F, 2.0F, 0ms},
      CalibrationState{true, 1.0F},
      DeviceUid::from_string("MACHINE-58BF25A77109").value(), "SAW", f.ids,
      [] { return Timestamp(1234ms); }, f.dispatcher, observer);
  TEST_ASSERT_TRUE(producer.has_value());
  observer.accepting = false;
  const MonotonicClock::time_point start{};
  f.sensor.reading = 8.0F;
  const auto started = producer->sample(start);
  TEST_ASSERT_TRUE(started.status == SampleStatus::observation_failed);
  TEST_ASSERT_TRUE(started.observation_result ==
                   ObservationResult::clock_unavailable);
  TEST_ASSERT_TRUE(started.transition == DemandTransition::started);
  TEST_ASSERT_TRUE(producer->demand_active());
  TEST_ASSERT_EQUAL_UINT32(1, producer->diagnostics().demand_started_count);
  TEST_ASSERT_EQUAL_UINT32(1, f.events.size());
  TEST_ASSERT_EQUAL_STRING("machine_demand.started", f.events[0].type.c_str());

  f.sensor.reading = std::nullopt;
  const auto sensor_and_reporting_failure = producer->sample(start + 1ms);
  TEST_ASSERT_TRUE(sensor_and_reporting_failure.status ==
                   SampleStatus::observation_failed);
  TEST_ASSERT_TRUE(sensor_and_reporting_failure.observation_result ==
                   ObservationResult::clock_unavailable);
  TEST_ASSERT_FALSE(sensor_and_reporting_failure.transition.has_value());
  TEST_ASSERT_TRUE(producer->demand_active());
  TEST_ASSERT_EQUAL_UINT32(1, producer->diagnostics().read_error_count);
  TEST_ASSERT_EQUAL_UINT32(1, f.events.size());

  f.sensor.reading = 2.0F;
  const auto stopped = producer->sample(start + 2ms);
  TEST_ASSERT_TRUE(stopped.status == SampleStatus::observation_failed);
  TEST_ASSERT_TRUE(stopped.observation_result ==
                   ObservationResult::clock_unavailable);
  TEST_ASSERT_TRUE(stopped.transition == DemandTransition::stopped);
  TEST_ASSERT_FALSE(producer->demand_active());
  TEST_ASSERT_EQUAL_UINT32(1, producer->diagnostics().demand_stopped_count);
  TEST_ASSERT_EQUAL_UINT32(2, f.events.size());
  TEST_ASSERT_EQUAL_STRING("machine_demand.stopped", f.events[1].type.c_str());

  const auto unchanged = producer->sample(start + 3ms);
  TEST_ASSERT_TRUE(unchanged.status == SampleStatus::observation_failed);
  TEST_ASSERT_TRUE(unchanged.observation_result ==
                   ObservationResult::clock_unavailable);
  TEST_ASSERT_TRUE(unchanged.transition == DemandTransition::none);
  TEST_ASSERT_EQUAL_UINT32(2, f.events.size());
  observer.accepting = true;
  const auto restored_reporting = producer->sample(start + 4ms);
  TEST_ASSERT_TRUE(restored_reporting.status == SampleStatus::success);
  TEST_ASSERT_TRUE(restored_reporting.observation_result ==
                   ObservationResult::success);
  TEST_ASSERT_TRUE(restored_reporting.transition == DemandTransition::none);
  f.sensor.reading = std::nullopt;
  const auto sensor_failure = producer->sample(start + 5ms);
  TEST_ASSERT_TRUE(sensor_failure.status == SampleStatus::sensor_read_failed);
  TEST_ASSERT_TRUE(sensor_failure.observation_result ==
                   ObservationResult::success);
  TEST_ASSERT_FALSE(sensor_failure.transition.has_value());
  TEST_ASSERT_EQUAL_INT(6, observer.calls);
  TEST_ASSERT_EQUAL_UINT32(2, producer->diagnostics().read_error_count);
  TEST_ASSERT_EQUAL_UINT32(2, f.events.size());
}
