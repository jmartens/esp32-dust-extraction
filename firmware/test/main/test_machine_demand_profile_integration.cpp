#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "adc/adc_sampler.hpp"
#include "open_extraction/controller_configuration_service/controller_configuration_service.hpp"
#include "open_extraction/current_transformer/current_transformer.hpp"
#include "open_extraction/event_dispatcher/event_dispatcher.hpp"
#include "open_extraction/machine_demand_startup/machine_demand_startup.hpp"
#include "open_extraction/machine_profile_storage/machine_profile_storage.hpp"
#include "unity.h"

namespace {

using namespace std::chrono_literals;
using open_extraction::adc::AdcConfig;
using open_extraction::adc::AdcSampler;
using open_extraction::controller_configuration_service::ConfigurationResult;
using open_extraction::controller_configuration_service::
    ControllerConfigurationService;
using open_extraction::controller_configuration_service::MachineUnitProfile;
using open_extraction::current_transformer::CurrentTransformer;
using open_extraction::current_transformer::CurrentTransformerConfig;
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
using open_extraction::machine_demand_startup::create_for_unit;
using open_extraction::machine_demand_startup::StartupStatus;
using open_extraction::machine_demand_threshold::DemandTransition;
using open_extraction::machine_demand_threshold::MonotonicClock;
using open_extraction::machine_profile_storage::IProfileBlobStore;
using open_extraction::machine_profile_storage::MachineProfileStorage;
using open_extraction::machine_profile_storage::MachineUnitApprovalStorage;
using open_extraction::machine_profile_storage::ProfileStorageResult;
using open_extraction::machine_sensor_fault_service::ObservationResult;

constexpr std::string_view kDeviceUid = "MACHINE-58BF25A77109";
constexpr std::string_view kOtherDeviceUid = "MACHINE-58BF25A7710A";

class FakeProfileBlobs final : public IProfileBlobStore {
public:
  ProfileStorageResult read(const std::string_view key,
                            std::vector<std::uint8_t> &value) const override {
    ++read_calls;
    if (fail_read) {
      return ProfileStorageResult::error;
    }
    const auto found = values.find(std::string(key));
    if (found == values.end()) {
      return ProfileStorageResult::not_found;
    }
    value = found->second;
    return ProfileStorageResult::success;
  }

  ProfileStorageResult write(const std::string_view key,
                             const std::vector<std::uint8_t> &value) override {
    if (fail_write) {
      return ProfileStorageResult::error;
    }
    values[std::string(key)] = value;
    return ProfileStorageResult::success;
  }

  bool fail_read{};
  bool fail_write{};
  mutable std::size_t read_calls{};
  std::map<std::string, std::vector<std::uint8_t>> values;
};

class FakeAdcSampler final : public AdcSampler {
public:
  using AdcSampler::read_raw;

  const AdcConfig &config() const override { return config_; }

  std::optional<std::uint16_t> read_raw() override {
    ++read_calls;
    if (samples_.empty()) {
      return std::nullopt;
    }
    const auto sample = samples_[next_sample_];
    next_sample_ = (next_sample_ + 1) % samples_.size();
    return sample;
  }

  void set_samples(std::vector<std::uint16_t> samples) {
    samples_ = std::move(samples);
    next_sample_ = 0;
  }

  std::size_t read_calls{};

private:
  AdcConfig config_{0, 1000};
  std::vector<std::uint16_t> samples_;
  std::size_t next_sample_{};
};

class TestIds final : public EventIdGenerator {
public:
  EventId generate() override {
    static constexpr const char *ids[] = {
        "ea290ba8-5255-4c7f-9fc6-9a1b94d5a742",
        "ea290ba8-5255-4c7f-9fc6-9a1b94d5a743",
        "ea290ba8-5255-4c7f-9fc6-9a1b94d5a744",
        "ea290ba8-5255-4c7f-9fc6-9a1b94d5a745",
    };
    return EventId::from_string(ids[next_id_++]).value();
  }

private:
  std::size_t next_id_{};
};

struct CapturedEvent {
  std::string type;
  std::string unit;
  std::string device;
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

MachineUnitProfile profile(const CalibrationState calibration,
                           const float start_threshold,
                           const float stop_threshold,
                           const std::chrono::milliseconds debounce) {
  return {calibration, {start_threshold, stop_threshold, debounce}};
}

void subscribe_to_demand_events(EventDispatcher &dispatcher,
                                std::vector<CapturedEvent> &events) {
  for (const char *type :
       {"machine_demand.started", "machine_demand.stopped"}) {
    (void)dispatcher.subscribe(
        EventType::from_string(type).value(), [&events](const Event &event) {
          events.push_back({std::string(event.event_type()),
                            std::string(event.unit_id().value()),
                            std::string(event.originating_device())});
        });
  }
}

} // namespace

TEST_CASE("startup requires approval and revocation only blocks future startup",
          "[machine_demand_profile_integration]") {
  FakeProfileBlobs blobs;
  MachineProfileStorage storage(blobs);
  TEST_ASSERT_TRUE(storage.save({kDeviceUid, "SAW"},
                                profile({true, 2.0F}, 8.0F, 4.0F, 0ms)) ==
                   ProfileStorageResult::success);
  blobs.read_calls = 0;
  ControllerConfigurationService configuration(storage);
  FakeAdcSampler adc;
  CurrentTransformer sensor(adc, {100.0, 10.0, 0.1, 2});
  EventDispatcher dispatcher;
  TestIds ids;
  open_extraction::machine_sensor_fault_service::MachineSensorFaultService
      sensor_faults(ids, [] { return Timestamp(1234ms); }, dispatcher);
  const auto create = [&](const std::string_view device) {
    return create_for_unit(
        configuration, sensor,
        DeviceUid::from_string(std::string(device)).value(), "SAW", ids,
        [] { return Timestamp(1234ms); }, dispatcher, sensor_faults);
  };
  const auto unapproved = create(kDeviceUid);
  TEST_ASSERT_TRUE(unapproved.status == StartupStatus::unit_not_approved);
  TEST_ASSERT_FALSE(unapproved.producer.has_value());
  TEST_ASSERT_EQUAL_size_t(0, blobs.read_calls);
  TEST_ASSERT_EQUAL_size_t(0, adc.read_calls);
  TEST_ASSERT_TRUE((sensor.calibration() == CalibrationState{false, 1.0F}));

  TEST_ASSERT_TRUE(configuration.approve_machine_unit({kDeviceUid, "SAW"}) ==
                   ConfigurationResult::success);
  TEST_ASSERT_EQUAL_size_t(0, adc.read_calls);
  const auto other_device = create(kOtherDeviceUid);
  TEST_ASSERT_TRUE(other_device.status == StartupStatus::unit_not_approved);
  TEST_ASSERT_EQUAL_size_t(0, blobs.read_calls);
  auto approved = create(kDeviceUid);
  TEST_ASSERT_TRUE(approved.status == StartupStatus::success);
  TEST_ASSERT_TRUE(approved.producer.has_value());
  TEST_ASSERT_EQUAL_size_t(1, blobs.read_calls);
  TEST_ASSERT_EQUAL_size_t(0, adc.read_calls);
  TEST_ASSERT_TRUE((sensor.calibration() == CalibrationState{true, 2.0F}));

  TEST_ASSERT_TRUE(configuration.revoke_machine_unit({kDeviceUid, "SAW"}) ==
                   ConfigurationResult::success);
  const auto revoked = create(kDeviceUid);
  TEST_ASSERT_TRUE(revoked.status == StartupStatus::unit_not_approved);
  TEST_ASSERT_FALSE(revoked.producer.has_value());
  TEST_ASSERT_EQUAL_size_t(1, blobs.read_calls);
  adc.set_samples({100, 110});
  TEST_ASSERT_TRUE(
      checked_sample(*approved.producer, MonotonicClock::time_point{}) ==
      DemandTransition::started);
  TEST_ASSERT_TRUE(adc.read_calls > 0);
}

TEST_CASE(
    "persisted approvals and profiles start independent producers after reboot",
    "[machine_demand_profile_integration]") {
  FakeProfileBlobs blobs;
  const auto saw_profile = profile({true, 2.0F}, 8.0F, 4.0F, 100ms);
  const auto drill_profile = profile({true, 1.5F}, 2.5F, 1.0F, 50ms);
  {
    MachineProfileStorage initial_storage(blobs);
    TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::success),
                          static_cast<int>(initial_storage.save(
                              {kDeviceUid, "SAW-01"}, saw_profile)));
    TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::success),
                          static_cast<int>(initial_storage.save(
                              {kDeviceUid, "DRILL-02"}, drill_profile)));
    MachineUnitApprovalStorage initial_approvals(blobs);
    ControllerConfigurationService initial(initial_storage, initial_approvals);
    TEST_ASSERT_TRUE(initial.restore_machine_unit_approvals() ==
                     ConfigurationResult::success);
    TEST_ASSERT_TRUE(initial.approve_machine_unit({kDeviceUid, "SAW-01"}) ==
                     ConfigurationResult::success);
    TEST_ASSERT_TRUE(initial.approve_machine_unit({kDeviceUid, "DRILL-02"}) ==
                     ConfigurationResult::success);
  }

  MachineProfileStorage restored_storage(blobs);
  MachineUnitApprovalStorage restored_approvals(blobs);
  ControllerConfigurationService configuration(restored_storage,
                                               restored_approvals);
  TEST_ASSERT_TRUE(configuration.restore_machine_unit_approvals() ==
                   ConfigurationResult::success);
  FakeAdcSampler saw_adc;
  FakeAdcSampler drill_adc;
  CurrentTransformer saw_sensor(saw_adc, {100.0, 10.0, 0.1, 2});
  CurrentTransformer drill_sensor(drill_adc, {100.0, 10.0, 0.1, 2});
  EventDispatcher dispatcher;
  TestIds ids;
  open_extraction::machine_sensor_fault_service::MachineSensorFaultService
      sensor_faults(ids, [] { return Timestamp(1234ms); }, dispatcher);
  std::vector<CapturedEvent> events;
  subscribe_to_demand_events(dispatcher, events);
  const auto device_uid =
      DeviceUid::from_string("MACHINE-58BF25A77109").value();
  auto saw_result = create_for_unit(
      configuration, saw_sensor, device_uid, "SAW-01", ids,
      [] { return Timestamp(1234ms); }, dispatcher, sensor_faults);
  auto drill_result = create_for_unit(
      configuration, drill_sensor, device_uid, "DRILL-02", ids,
      [] { return Timestamp(1234ms); }, dispatcher, sensor_faults);
  TEST_ASSERT_TRUE(saw_result.status == StartupStatus::success);
  TEST_ASSERT_TRUE(drill_result.status == StartupStatus::success);
  TEST_ASSERT_TRUE(saw_result.producer.has_value());
  TEST_ASSERT_TRUE(drill_result.producer.has_value());
  auto &saw = saw_result.producer;
  auto &drill = drill_result.producer;
  TEST_ASSERT_TRUE((saw_sensor.calibration() == CalibrationState{true, 2.0F}));
  TEST_ASSERT_TRUE(
      (drill_sensor.calibration() == CalibrationState{true, 1.5F}));

  const MonotonicClock::time_point start{};
  saw_adc.set_samples({100, 110});
  drill_adc.set_samples({100, 104});
  TEST_ASSERT_TRUE(checked_sample(*saw, start) == DemandTransition::none);
  TEST_ASSERT_TRUE(checked_sample(*drill, start) == DemandTransition::none);
  TEST_ASSERT_TRUE(checked_sample(*drill, start + 50ms) ==
                   DemandTransition::started);
  TEST_ASSERT_FALSE(saw->demand_active());
  TEST_ASSERT_TRUE(checked_sample(*saw, start + 100ms) ==
                   DemandTransition::started);
  TEST_ASSERT_TRUE(saw->demand_active());
  TEST_ASSERT_EQUAL_UINT32(2, events.size());
  TEST_ASSERT_EQUAL_STRING("machine_demand.started", events[0].type.c_str());
  TEST_ASSERT_EQUAL_STRING("DRILL-02", events[0].unit.c_str());
  TEST_ASSERT_EQUAL_STRING("SAW-01", events[1].unit.c_str());

  saw_adc.set_samples({100, 102});
  drill_adc.set_samples({100, 100});
  TEST_ASSERT_TRUE(checked_sample(*saw, start + 101ms) ==
                   DemandTransition::none);
  TEST_ASSERT_TRUE(checked_sample(*drill, start + 202ms) ==
                   DemandTransition::none);
  TEST_ASSERT_TRUE(checked_sample(*saw, start + 201ms) ==
                   DemandTransition::stopped);
  TEST_ASSERT_TRUE(checked_sample(*drill, start + 252ms) ==
                   DemandTransition::stopped);
  TEST_ASSERT_EQUAL_UINT32(4, events.size());
  TEST_ASSERT_EQUAL_STRING("machine_demand.stopped", events[2].type.c_str());
  TEST_ASSERT_EQUAL_STRING("SAW-01", events[2].unit.c_str());
  TEST_ASSERT_EQUAL_STRING("DRILL-02", events[3].unit.c_str());
  TEST_ASSERT_EQUAL_UINT32(1, saw->diagnostics().demand_started_count);
  TEST_ASSERT_EQUAL_UINT32(1, saw->diagnostics().demand_stopped_count);
  TEST_ASSERT_EQUAL_UINT32(1, drill->diagnostics().demand_started_count);
  TEST_ASSERT_EQUAL_UINT32(1, drill->diagnostics().demand_stopped_count);
}

TEST_CASE("missing invalid and unreadable profiles do not start producers",
          "[machine_demand_profile_integration]") {
  constexpr std::string_view unit_id = "SAW-01";
  FakeProfileBlobs blobs;
  MachineProfileStorage storage(blobs);
  ControllerConfigurationService configuration(storage);
  TEST_ASSERT_TRUE(
      configuration.approve_machine_unit({kDeviceUid, "MISSING"}) ==
      ConfigurationResult::success);
  TEST_ASSERT_TRUE(configuration.approve_machine_unit({kDeviceUid, unit_id}) ==
                   ConfigurationResult::success);
  FakeAdcSampler adc;
  CurrentTransformer sensor(adc, {100.0, 10.0, 0.1, 2});
  EventDispatcher dispatcher;
  TestIds ids;
  open_extraction::machine_sensor_fault_service::MachineSensorFaultService
      sensor_faults(ids, [] { return Timestamp(1234ms); }, dispatcher);
  const auto device_uid =
      DeviceUid::from_string("MACHINE-58BF25A77109").value();
  const auto create_from_profile = [&](const std::string_view id) {
    return create_for_unit(
        configuration, sensor, device_uid, std::string(id), ids,
        [] { return Timestamp(1234ms); }, dispatcher, sensor_faults);
  };

  const auto missing = create_from_profile("MISSING");
  TEST_ASSERT_TRUE(missing.status == StartupStatus::profile_not_found);
  TEST_ASSERT_FALSE(missing.producer.has_value());
  const auto empty_id = create_from_profile("");
  TEST_ASSERT_TRUE(empty_id.status == StartupStatus::unit_id_invalid);
  TEST_ASSERT_FALSE(empty_id.producer.has_value());
  const auto oversized_id = create_from_profile(std::string(65536, 'X'));
  TEST_ASSERT_TRUE(oversized_id.status == StartupStatus::unit_id_invalid);
  TEST_ASSERT_FALSE(oversized_id.producer.has_value());
  const auto oversized_device =
      DeviceUid::from_string(std::string(65536, 'M') + "-58BF25A77109").value();
  const auto invalid_device = create_for_unit(
      configuration, sensor, oversized_device, std::string(unit_id), ids,
      [] { return Timestamp(1234ms); }, dispatcher, sensor_faults);
  TEST_ASSERT_TRUE(invalid_device.status == StartupStatus::device_uid_invalid);
  TEST_ASSERT_FALSE(invalid_device.producer.has_value());

  const auto valid_profile = profile({true, 2.0F}, 8.0F, 4.0F, 100ms);
  TEST_ASSERT_EQUAL_INT(
      static_cast<int>(ProfileStorageResult::success),
      static_cast<int>(storage.save({kDeviceUid, unit_id}, valid_profile)));
  auto &record = blobs.values.begin()->second;
  const std::size_t start_threshold_offset =
      sizeof(std::uint8_t) + 2 * sizeof(std::uint16_t) + kDeviceUid.size() +
      unit_id.size() + sizeof(std::uint8_t) + sizeof(std::uint32_t);
  for (std::size_t index = start_threshold_offset;
       index < start_threshold_offset + sizeof(std::uint32_t); ++index) {
    record[index] = 0;
  }
  const auto invalid = create_from_profile(unit_id);
  TEST_ASSERT_TRUE(invalid.status == StartupStatus::profile_invalid);
  TEST_ASSERT_FALSE(invalid.producer.has_value());

  blobs.fail_read = true;
  const auto error = create_from_profile(unit_id);
  TEST_ASSERT_TRUE(error.status == StartupStatus::storage_error);
  TEST_ASSERT_FALSE(error.producer.has_value());
  TEST_ASSERT_TRUE((sensor.calibration() == CalibrationState{false, 1.0F}));
}

TEST_CASE("startup rejects an empty clock without applying calibration",
          "[machine_demand_profile_integration]") {
  FakeProfileBlobs blobs;
  MachineProfileStorage storage(blobs);
  ControllerConfigurationService configuration(storage);
  TEST_ASSERT_TRUE(configuration.approve_machine_unit({kDeviceUid, "SAW-01"}) ==
                   ConfigurationResult::success);
  TEST_ASSERT_EQUAL_INT(
      static_cast<int>(ProfileStorageResult::success),
      static_cast<int>(storage.save({kDeviceUid, "SAW-01"},
                                    profile({true, 2.0F}, 8.0F, 4.0F, 100ms))));
  FakeAdcSampler adc;
  CurrentTransformer sensor(adc, {100.0, 10.0, 0.1, 2});
  EventDispatcher dispatcher;
  TestIds ids;
  open_extraction::machine_sensor_fault_service::MachineSensorFaultService
      sensor_faults(ids, [] { return Timestamp(1234ms); }, dispatcher);
  const auto result =
      create_for_unit(configuration, sensor,
                      DeviceUid::from_string("MACHINE-58BF25A77109").value(),
                      "SAW-01", ids, {}, dispatcher, sensor_faults);
  TEST_ASSERT_TRUE(result.status == StartupStatus::producer_rejected);
  TEST_ASSERT_FALSE(result.producer.has_value());
  TEST_ASSERT_TRUE((sensor.calibration() == CalibrationState{false, 1.0F}));
}

TEST_CASE("startup preserves explicit uncalibrated profile without sampling",
          "[machine_demand_profile_integration]") {
  FakeProfileBlobs blobs;
  MachineProfileStorage storage(blobs);
  ControllerConfigurationService configuration(storage);
  TEST_ASSERT_TRUE(configuration.approve_machine_unit({kDeviceUid, "SAW-01"}) ==
                   ConfigurationResult::success);
  TEST_ASSERT_EQUAL_INT(
      static_cast<int>(ProfileStorageResult::success),
      static_cast<int>(storage.save(
          {kDeviceUid, "SAW-01"}, profile({false, 3.0F}, 8.0F, 4.0F, 100ms))));
  FakeAdcSampler adc;
  CurrentTransformer sensor(adc, {100.0, 10.0, 0.1, 2});
  EventDispatcher dispatcher;
  std::vector<CapturedEvent> events;
  subscribe_to_demand_events(dispatcher, events);
  TestIds ids;
  open_extraction::machine_sensor_fault_service::MachineSensorFaultService
      sensor_faults(ids, [] { return Timestamp(1234ms); }, dispatcher);
  const auto result = create_for_unit(
      configuration, sensor,
      DeviceUid::from_string("MACHINE-58BF25A77109").value(), "SAW-01", ids,
      [] { return Timestamp(1234ms); }, dispatcher, sensor_faults);
  TEST_ASSERT_TRUE(result.status == StartupStatus::success);
  TEST_ASSERT_TRUE(result.producer.has_value());
  TEST_ASSERT_TRUE((sensor.calibration() == CalibrationState{false, 3.0F}));
  TEST_ASSERT_FALSE(result.producer->demand_active());
  TEST_ASSERT_EQUAL_UINT32(0, result.producer->diagnostics().read_error_count);
  TEST_ASSERT_TRUE(events.empty());
}

TEST_CASE("Controller sensor fault owner survives producer reconstruction",
          "[machine_demand_profile_integration]") {
  FakeProfileBlobs blobs;
  MachineProfileStorage storage(blobs);
  ControllerConfigurationService configuration(storage);
  TEST_ASSERT_TRUE(configuration.approve_machine_unit({kDeviceUid, "SAW"}) ==
                   ConfigurationResult::success);
  TEST_ASSERT_TRUE(storage.save({kDeviceUid, "SAW"},
                                profile({true, 2.0F}, 8.0F, 4.0F, 100ms)) ==
                   ProfileStorageResult::success);
  FakeAdcSampler adc;
  CurrentTransformer sensor(adc, {100.0, 10.0, 0.1, 2});
  EventDispatcher dispatcher;
  TestIds ids;
  open_extraction::machine_sensor_fault_service::MachineSensorFaultService
      sensor_faults(ids, [] { return Timestamp(1234ms); }, dispatcher);
  std::vector<std::string> reports;
  for (const char *type :
       {"machine_sensor.fault", "machine_sensor.recovered"}) {
    (void)dispatcher.subscribe(
        EventType::from_string(type).value(),
        [&](const Event &event) { reports.emplace_back(event.event_type()); });
  }
  const auto device = DeviceUid::from_string(std::string(kDeviceUid)).value();
  const auto create = [&] {
    return create_for_unit(
        configuration, sensor, device, "SAW", ids,
        [] { return Timestamp(1234ms); }, dispatcher, sensor_faults);
  };
  auto first = create();
  TEST_ASSERT_TRUE(first.status == StartupStatus::success);
  TEST_ASSERT_TRUE(first.producer.has_value());
  TEST_ASSERT_EQUAL_size_t(0, adc.read_calls);
  TEST_ASSERT_TRUE(reports.empty());
  TEST_ASSERT_FALSE(sensor_faults.fault_active(device, "SAW"));
  const MonotonicClock::time_point start{};
  TEST_ASSERT_FALSE(checked_sample(*first.producer, start).has_value());
  TEST_ASSERT_TRUE(sensor_faults.fault_active(device, "SAW"));
  TEST_ASSERT_EQUAL_UINT32(1, reports.size());
  first.producer.reset();
  auto second = create();
  TEST_ASSERT_TRUE(second.status == StartupStatus::success);
  TEST_ASSERT_TRUE(second.producer.has_value());
  TEST_ASSERT_TRUE(sensor_faults.fault_active(device, "SAW"));
  TEST_ASSERT_FALSE(checked_sample(*second.producer, start + 1ms).has_value());
  TEST_ASSERT_EQUAL_UINT32(1, reports.size());
  adc.set_samples({100, 100});
  TEST_ASSERT_TRUE(checked_sample(*second.producer, start + 2ms) ==
                   DemandTransition::none);
  TEST_ASSERT_TRUE(checked_sample(*second.producer, start + 3ms) ==
                   DemandTransition::none);
  TEST_ASSERT_FALSE(sensor_faults.fault_active(device, "SAW"));
  TEST_ASSERT_EQUAL_UINT32(2, reports.size());
  TEST_ASSERT_EQUAL_STRING("machine_sensor.fault", reports[0].c_str());
  TEST_ASSERT_EQUAL_STRING("machine_sensor.recovered", reports[1].c_str());
}

TEST_CASE("startup rejects an unavailable Controller sensor fault owner",
          "[machine_demand_profile_integration]") {
  FakeProfileBlobs blobs;
  MachineProfileStorage storage(blobs);
  ControllerConfigurationService configuration(storage);
  TEST_ASSERT_TRUE(configuration.approve_machine_unit({kDeviceUid, "SAW"}) ==
                   ConfigurationResult::success);
  TEST_ASSERT_TRUE(storage.save({kDeviceUid, "SAW"},
                                profile({true, 2.0F}, 8.0F, 4.0F, 100ms)) ==
                   ProfileStorageResult::success);
  blobs.read_calls = 0;
  FakeAdcSampler adc;
  CurrentTransformer sensor(adc, {100.0, 10.0, 0.1, 2});
  EventDispatcher dispatcher;
  TestIds ids;
  open_extraction::machine_sensor_fault_service::MachineSensorFaultService
      unavailable(ids, {}, dispatcher);
  const auto result = create_for_unit(
      configuration, sensor,
      DeviceUid::from_string(std::string(kDeviceUid)).value(), "SAW", ids,
      [] { return Timestamp(1234ms); }, dispatcher, unavailable);
  TEST_ASSERT_TRUE(result.status ==
                   StartupStatus::sensor_fault_service_unavailable);
  TEST_ASSERT_FALSE(result.producer.has_value());
  TEST_ASSERT_EQUAL_size_t(0, adc.read_calls);
  TEST_ASSERT_EQUAL_size_t(0, blobs.read_calls);
  TEST_ASSERT_TRUE((sensor.calibration() == CalibrationState{false, 1.0F}));
}

TEST_CASE(
    "approved CT producer reports Controller faults while retaining demand",
    "[machine_demand_profile_integration]") {
  FakeProfileBlobs blobs;
  {
    MachineProfileStorage storage(blobs);
    TEST_ASSERT_TRUE(storage.save({kDeviceUid, "SAW"},
                                  profile({true, 2.0F}, 8.0F, 4.0F, 100ms)) ==
                     ProfileStorageResult::success);
  }
  MachineProfileStorage restored_storage(blobs);
  ControllerConfigurationService configuration(restored_storage);
  TEST_ASSERT_TRUE(configuration.approve_machine_unit({kDeviceUid, "SAW"}) ==
                   ConfigurationResult::success);
  FakeAdcSampler adc;
  CurrentTransformer sensor(adc, {100.0, 10.0, 0.1, 2});
  EventDispatcher dispatcher;
  TestIds ids;
  open_extraction::machine_sensor_fault_service::MachineSensorFaultService
      sensor_faults(ids, [] { return Timestamp(1234ms); }, dispatcher);
  struct Report {
    std::string type;
    std::string device;
    std::string unit;
    std::string id;
    Timestamp timestamp;
    std::string reason;
  };
  std::vector<Report> reports;
  for (const char *type :
       {"machine_demand.started", "machine_demand.stopped",
        "machine_sensor.fault", "machine_sensor.recovered"}) {
    (void)dispatcher.subscribe(
        EventType::from_string(type).value(), [&](const Event &event) {
          reports.push_back({std::string(event.event_type()),
                             std::string(event.originating_device()),
                             std::string(event.unit_id().value()),
                             std::string(event.event_id()), event.occurred_at(),
                             std::string(event.fault_reason().value_or(""))});
        });
  }
  const auto device = DeviceUid::from_string(std::string(kDeviceUid)).value();
  auto result = create_for_unit(
      configuration, sensor, device, "SAW", ids,
      [] { return Timestamp(1234ms); }, dispatcher, sensor_faults);
  TEST_ASSERT_TRUE(result.status == StartupStatus::success);
  TEST_ASSERT_TRUE(result.producer.has_value());
  TEST_ASSERT_EQUAL_size_t(0, adc.read_calls);
  TEST_ASSERT_TRUE(reports.empty());
  auto &producer = *result.producer;
  const MonotonicClock::time_point start{};
  adc.set_samples({100, 110});
  TEST_ASSERT_TRUE(checked_sample(producer, start) == DemandTransition::none);
  TEST_ASSERT_TRUE(checked_sample(producer, start + 100ms) ==
                   DemandTransition::started);
  adc.set_samples({});
  TEST_ASSERT_FALSE(checked_sample(producer, start + 101ms).has_value());
  TEST_ASSERT_FALSE(checked_sample(producer, start + 200ms).has_value());
  TEST_ASSERT_TRUE(producer.demand_active());
  TEST_ASSERT_TRUE(sensor_faults.fault_active(device, "SAW"));
  TEST_ASSERT_EQUAL_UINT32(2, producer.diagnostics().read_error_count);
  TEST_ASSERT_EQUAL_UINT32(0, producer.diagnostics().demand_stopped_count);
  TEST_ASSERT_EQUAL_UINT32(2, reports.size());
  TEST_ASSERT_EQUAL_STRING("machine_sensor.fault", reports[1].type.c_str());
  TEST_ASSERT_EQUAL_STRING("sensor_reading_unavailable",
                           reports[1].reason.c_str());
  adc.set_samples({100, 110});
  TEST_ASSERT_TRUE(checked_sample(producer, start + 201ms) ==
                   DemandTransition::none);
  TEST_ASSERT_TRUE(checked_sample(producer, start + 202ms) ==
                   DemandTransition::none);
  TEST_ASSERT_TRUE(producer.demand_active());
  TEST_ASSERT_FALSE(sensor_faults.fault_active(device, "SAW"));
  TEST_ASSERT_EQUAL_UINT32(3, reports.size());
  TEST_ASSERT_EQUAL_STRING("machine_sensor.recovered", reports[2].type.c_str());
  TEST_ASSERT_EQUAL_STRING("", reports[2].reason.c_str());
  adc.set_samples({100, 100});
  TEST_ASSERT_TRUE(checked_sample(producer, start + 203ms) ==
                   DemandTransition::none);
  TEST_ASSERT_TRUE(checked_sample(producer, start + 303ms) ==
                   DemandTransition::stopped);
  TEST_ASSERT_FALSE(producer.demand_active());
  TEST_ASSERT_EQUAL_UINT32(4, reports.size());
  TEST_ASSERT_EQUAL_STRING("machine_demand.started", reports[0].type.c_str());
  TEST_ASSERT_EQUAL_STRING("machine_demand.stopped", reports[3].type.c_str());
  for (std::size_t i = 0; i < reports.size(); ++i) {
    TEST_ASSERT_EQUAL_STRING("MACHINE-58BF25A77109", reports[i].device.c_str());
    TEST_ASSERT_EQUAL_STRING("SAW", reports[i].unit.c_str());
    TEST_ASSERT_TRUE(EventId::from_string(reports[i].id).has_value());
    TEST_ASSERT_TRUE(reports[i].timestamp == Timestamp(1234ms));
    for (std::size_t j = 0; j < i; ++j) {
      TEST_ASSERT_TRUE(reports[i].id != reports[j].id);
    }
  }
}

TEST_CASE(
    "same unit id on different devices restores isolated producer profiles",
    "[machine_demand_profile_integration]") {
  FakeProfileBlobs blobs;
  const auto first_profile = profile({true, 2.0F}, 8.0F, 4.0F, 100ms);
  const auto second_profile = profile({true, 1.5F}, 2.5F, 1.0F, 50ms);
  {
    MachineProfileStorage storage(blobs);
    TEST_ASSERT_EQUAL_INT(
        static_cast<int>(ProfileStorageResult::success),
        static_cast<int>(storage.save({kDeviceUid, "SAW"}, first_profile)));
    TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::success),
                          static_cast<int>(storage.save(
                              {kOtherDeviceUid, "SAW"}, second_profile)));
  }
  MachineProfileStorage storage(blobs);
  ControllerConfigurationService configuration(storage);
  TEST_ASSERT_TRUE(configuration.approve_machine_unit({kDeviceUid, "SAW"}) ==
                   ConfigurationResult::success);
  TEST_ASSERT_TRUE(
      configuration.approve_machine_unit({kOtherDeviceUid, "SAW"}) ==
      ConfigurationResult::success);
  FakeAdcSampler first_adc;
  FakeAdcSampler second_adc;
  CurrentTransformer first_sensor(first_adc, {100.0, 10.0, 0.1, 2});
  CurrentTransformer second_sensor(second_adc, {100.0, 10.0, 0.1, 2});
  EventDispatcher dispatcher;
  TestIds ids;
  open_extraction::machine_sensor_fault_service::MachineSensorFaultService
      sensor_faults(ids, [] { return Timestamp(1234ms); }, dispatcher);
  std::vector<CapturedEvent> events;
  subscribe_to_demand_events(dispatcher, events);
  auto first = create_for_unit(
      configuration, first_sensor,
      DeviceUid::from_string(std::string(kDeviceUid)).value(), "SAW", ids,
      [] { return Timestamp(1234ms); }, dispatcher, sensor_faults);
  auto second = create_for_unit(
      configuration, second_sensor,
      DeviceUid::from_string(std::string(kOtherDeviceUid)).value(), "SAW", ids,
      [] { return Timestamp(1234ms); }, dispatcher, sensor_faults);
  TEST_ASSERT_TRUE(first.status == StartupStatus::success);
  TEST_ASSERT_TRUE(second.status == StartupStatus::success);
  TEST_ASSERT_TRUE(first.producer.has_value());
  TEST_ASSERT_TRUE(second.producer.has_value());
  TEST_ASSERT_TRUE(
      (first_sensor.calibration() == CalibrationState{true, 2.0F}));
  TEST_ASSERT_TRUE(
      (second_sensor.calibration() == CalibrationState{true, 1.5F}));

  const MonotonicClock::time_point now{};
  first_adc.set_samples({100, 104});
  second_adc.set_samples({100, 104});
  TEST_ASSERT_TRUE(checked_sample(*first.producer, now) ==
                   DemandTransition::none);
  TEST_ASSERT_TRUE(checked_sample(*second.producer, now) ==
                   DemandTransition::none);
  TEST_ASSERT_TRUE(checked_sample(*second.producer, now + 50ms) ==
                   DemandTransition::started);
  TEST_ASSERT_TRUE(checked_sample(*first.producer, now + 100ms) ==
                   DemandTransition::none);
  TEST_ASSERT_FALSE(first.producer->demand_active());
  first_adc.set_samples({100, 110});
  TEST_ASSERT_TRUE(checked_sample(*first.producer, now + 101ms) ==
                   DemandTransition::none);
  TEST_ASSERT_TRUE(checked_sample(*first.producer, now + 201ms) ==
                   DemandTransition::started);
  TEST_ASSERT_EQUAL_UINT32(2, events.size());
  TEST_ASSERT_EQUAL_STRING("SAW", events[0].unit.c_str());
  TEST_ASSERT_EQUAL_STRING("SAW", events[1].unit.c_str());
  TEST_ASSERT_EQUAL_STRING("MACHINE-58BF25A7710A", events[0].device.c_str());
  TEST_ASSERT_EQUAL_STRING("MACHINE-58BF25A77109", events[1].device.c_str());
}

TEST_CASE("startup does not apply another device profile with the same unit id",
          "[machine_demand_profile_integration]") {
  FakeProfileBlobs blobs;
  MachineProfileStorage storage(blobs);
  TEST_ASSERT_EQUAL_INT(
      static_cast<int>(ProfileStorageResult::success),
      static_cast<int>(storage.save({kDeviceUid, "SAW"},
                                    profile({true, 2.0F}, 8.0F, 4.0F, 100ms))));
  ControllerConfigurationService configuration(storage);
  TEST_ASSERT_TRUE(
      configuration.approve_machine_unit({kOtherDeviceUid, "SAW"}) ==
      ConfigurationResult::success);
  FakeAdcSampler adc;
  CurrentTransformer sensor(adc, {100.0, 10.0, 0.1, 2});
  EventDispatcher dispatcher;
  TestIds ids;
  open_extraction::machine_sensor_fault_service::MachineSensorFaultService
      sensor_faults(ids, [] { return Timestamp(1234ms); }, dispatcher);
  const auto result = create_for_unit(
      configuration, sensor,
      DeviceUid::from_string(std::string(kOtherDeviceUid)).value(), "SAW", ids,
      [] { return Timestamp(1234ms); }, dispatcher, sensor_faults);
  TEST_ASSERT_TRUE(result.status == StartupStatus::profile_not_found);
  TEST_ASSERT_FALSE(result.producer.has_value());
  TEST_ASSERT_TRUE((sensor.calibration() == CalibrationState{false, 1.0F}));
}
