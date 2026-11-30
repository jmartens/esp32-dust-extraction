#include <chrono>
#include <condition_variable>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <utility>

#include "open_extraction/machine_unit_lifecycle/machine_unit_lifecycle.hpp"
#include "unity.h"

namespace {
using namespace std::chrono_literals;
using namespace open_extraction;
using namespace machine_unit_lifecycle;
using controller_configuration_service::ConfigurationResult;
using controller_configuration_service::MachineUnitIdentity;
using controller_configuration_service::MachineUnitProfile;
using controller_configuration_service::ProfileStorageResult;

const auto device_a =
    event::DeviceUid::from_string("MACHINE-58BF25A77109").value();
const auto device_b =
    event::DeviceUid::from_string("MACHINE-58BF25A7710A").value();

class Storage final
    : public controller_configuration_service::IMachineUnitProfileStorage,
      public controller_configuration_service::IMachineUnitApprovalStorage {
public:
  ProfileStorageResult load(MachineUnitIdentity identity,
                            MachineUnitProfile &profile) const override {
    if (fail_profile_load) {
      return ProfileStorageResult::error;
    }
    const auto it = profiles.find(
        {std::string(identity.device_uid), std::string(identity.unit_id)});
    if (it == profiles.end()) {
      return ProfileStorageResult::not_found;
    }
    profile = it->second;
    return ProfileStorageResult::success;
  }
  ProfileStorageResult save(MachineUnitIdentity identity,
                            const MachineUnitProfile &profile) override {
    profiles[{std::string(identity.device_uid),
              std::string(identity.unit_id)}] = profile;
    return ProfileStorageResult::success;
  }
  ProfileStorageResult
  load(controller_configuration_service::ApprovedMachineUnits &units)
      const override {
    if (fail_approval_load) {
      return ProfileStorageResult::error;
    }
    units = approvals;
    return ProfileStorageResult::success;
  }
  ProfileStorageResult
  save(const controller_configuration_service::ApprovedMachineUnits &units)
      override {
    if (fail_approval_save) {
      return ProfileStorageResult::error;
    }
    approvals = units;
    return ProfileStorageResult::success;
  }
  std::map<Identity, MachineUnitProfile> profiles;
  controller_configuration_service::ApprovedMachineUnits approvals;
  bool fail_profile_load{};
  bool fail_approval_load{};
  bool fail_approval_save{};
};

class Registry final : public IRegisteredUnits {
public:
  Registration registration(const event::DeviceUid &device,
                            std::string_view unit) const override {
    if (unavailable) {
      return Registration::unavailable;
    }
    return units.count({std::string(device.value()), std::string(unit)})
               ? Registration::registered
               : Registration::unregistered;
  }
  std::set<Identity> units;
  bool unavailable{};
};

class Sensor final : public current_sensor::ICurrentSensor {
public:
  std::optional<float> read_current_rms() override {
    ++reads;
    return value;
  }
  machine_demand_source::CalibrationState calibration() const override {
    return calibration_;
  }
  void apply_calibration(
      const machine_demand_source::CalibrationState &calibration) override {
    calibration_ = calibration;
  }
  std::optional<float> value{10.0F};
  int reads{};
  machine_demand_source::CalibrationState calibration_{};
};

class BlockingSensor final : public current_sensor::ICurrentSensor {
public:
  std::optional<float> read_current_rms() override {
    std::unique_lock lock(mutex);
    ++reads;
    entered = true;
    condition.notify_all();
    condition.wait(lock, [this] { return released; });
    return 10.0F;
  }
  machine_demand_source::CalibrationState calibration() const override {
    return calibration_;
  }
  void apply_calibration(
      const machine_demand_source::CalibrationState &calibration) override {
    calibration_ = calibration;
  }
  std::mutex mutex;
  std::condition_variable condition;
  bool entered{};
  bool released{};
  int reads{};
  machine_demand_source::CalibrationState calibration_{};
};

class Ids final : public event::EventIdGenerator {
public:
  event::EventId generate() override {
    return event::EventId::from_string("ea290ba8-5255-4c7f-9fc6-9a1b94d5a742")
        .value();
  }
};

struct Fixture {
  Storage storage;
  controller_configuration_service::ControllerConfigurationService config{
      storage, storage};
  Registry registry;
  demand_aggregator::DemandAggregator aggregator;
  Ids ids;
  event_dispatcher::EventDispatcher dispatcher;
  machine_sensor_fault_service::MachineSensorFaultService faults{
      ids, [] { return event::Timestamp(1ms); }, dispatcher};
  machine_demand_threshold::MonotonicClock::time_point now{};
  MachineUnitLifecycle lifecycle{config,
                                 registry,
                                 aggregator,
                                 ids,
                                 [] { return event::Timestamp(1ms); },
                                 [this] { return now; },
                                 dispatcher,
                                 faults};

  void persist(const event::DeviceUid &device, std::string_view unit) {
    const Identity identity{std::string(device.value()), std::string(unit)};
    storage.approvals.insert(identity);
    storage.profiles.emplace(
        identity, MachineUnitProfile{{true, 2.0F}, {8.0F, 4.0F, 0ms}});
    registry.units.insert(identity);
  }
};
} // namespace

TEST_CASE("lifecycle restores approvals but requires registered full identity",
          "[machine_unit_lifecycle]") {
  Sensor sensor;
  Fixture f;
  f.persist(device_a, "SAW");
  f.registry.units.clear();
  TEST_ASSERT_TRUE(f.lifecycle.restore() == ConfigurationResult::success);
  TEST_ASSERT_TRUE(f.lifecycle.acquire(device_a, "SAW", sensor).status ==
                   AcquireStatus::unregistered);
  f.registry.unavailable = true;
  TEST_ASSERT_TRUE(f.lifecycle.acquire(device_a, "SAW", sensor).status ==
                   AcquireStatus::registry_unavailable);
  f.registry.unavailable = false;
  f.registry.units.insert({std::string(device_b.value()), "SAW"});
  TEST_ASSERT_TRUE(
      f.lifecycle.acquire(device_b, "SAW", sensor).startup_status ==
      machine_demand_startup::StartupStatus::unit_not_approved);
  f.registry.units.insert({std::string(device_a.value()), "SAW"});
  TEST_ASSERT_TRUE(f.lifecycle.acquire(device_a, "SAW", sensor).status ==
                   AcquireStatus::success);
  TEST_ASSERT_TRUE((sensor.calibration() ==
                    machine_demand_source::CalibrationState{true, 2.0F}));
  TEST_ASSERT_EQUAL_INT(0, sensor.reads);
  f.persist(device_b, "SAW");
  TEST_ASSERT_TRUE(f.lifecycle.acquire(device_b, "SAW", sensor).status ==
                   AcquireStatus::sensor_in_use);
}

TEST_CASE("lifecycle revocation preserves other identities and requires demand "
          "decision",
          "[machine_unit_lifecycle]") {
  Sensor a;
  Sensor b;
  Sensor other_unit;
  Fixture f;
  f.persist(device_a, "SAW");
  f.persist(device_b, "SAW");
  f.persist(device_a, "ROUTER");
  TEST_ASSERT_TRUE(f.lifecycle.restore() == ConfigurationResult::success);
  TEST_ASSERT_TRUE(f.lifecycle.acquire(device_a, "SAW", a).status ==
                   AcquireStatus::success);
  TEST_ASSERT_TRUE(f.lifecycle.acquire(device_b, "SAW", b).status ==
                   AcquireStatus::success);
  TEST_ASSERT_TRUE(f.lifecycle.acquire(device_a, "ROUTER", other_unit).status ==
                   AcquireStatus::success);
  int stops = 0;
  (void)f.dispatcher.subscribe(
      event::EventType::from_string("machine_demand.stopped").value(),
      [&stops](const event::Event &) { ++stops; });
  TEST_ASSERT_TRUE(f.lifecycle.sample(device_a, "SAW").has_value());
  TEST_ASSERT_TRUE(f.lifecycle.sample(device_b, "SAW").has_value());
  TEST_ASSERT_TRUE(f.lifecycle.sample(device_a, "ROUTER").has_value());
  TEST_ASSERT_EQUAL_size_t(3, f.aggregator.active_count());
  const auto revoked = f.lifecycle.revoke(device_a, "SAW");
  TEST_ASSERT_TRUE(revoked.configuration_status ==
                   ConfigurationResult::success);
  TEST_ASSERT_TRUE(revoked.demand_decision_required);
  TEST_ASSERT_FALSE(f.lifecycle.sample(device_a, "SAW").has_value());
  TEST_ASSERT_EQUAL_INT(1, a.reads);
  TEST_ASSERT_TRUE(f.lifecycle.acquire(device_a, "SAW", a).status ==
                   AcquireStatus::revoked);
  TEST_ASSERT_TRUE(f.aggregator.is_active(device_a.value(), "SAW"));
  TEST_ASSERT_TRUE(
      f.lifecycle.resolve_demand(device_a, "SAW", DemandDecision::remove) ==
      ResolutionStatus::resolved);
  TEST_ASSERT_FALSE(f.aggregator.is_active(device_a.value(), "SAW"));
  TEST_ASSERT_TRUE(f.aggregator.is_active(device_b.value(), "SAW"));
  TEST_ASSERT_TRUE(f.aggregator.is_active(device_a.value(), "ROUTER"));
  TEST_ASSERT_EQUAL_size_t(2, f.aggregator.active_count());
  TEST_ASSERT_EQUAL_INT(0, stops);
  TEST_ASSERT_TRUE(f.lifecycle.sample(device_b, "SAW").has_value());
  TEST_ASSERT_TRUE(
      f.lifecycle.resolve_demand(device_a, "SAW", DemandDecision::remove) ==
      ResolutionStatus::not_pending);
}

TEST_CASE("lifecycle retains active demand only on explicit decision",
          "[machine_unit_lifecycle]") {
  Sensor sensor;
  Fixture f;
  f.persist(device_a, "SAW");
  TEST_ASSERT_TRUE(f.lifecycle.restore() == ConfigurationResult::success);
  TEST_ASSERT_TRUE(f.lifecycle.acquire(device_a, "SAW", sensor).status ==
                   AcquireStatus::success);
  TEST_ASSERT_TRUE(f.lifecycle.sample(device_a, "SAW").has_value());
  TEST_ASSERT_TRUE(
      f.lifecycle.revoke(device_a, "SAW").demand_decision_required);
  TEST_ASSERT_TRUE(f.lifecycle.resolve_demand(
                       device_a, "SAW", static_cast<DemandDecision>(-1)) ==
                   ResolutionStatus::invalid_decision);
  TEST_ASSERT_TRUE(f.aggregator.is_active(device_a.value(), "SAW"));
  TEST_ASSERT_TRUE(
      f.lifecycle.resolve_demand(device_a, "SAW", DemandDecision::retain) ==
      ResolutionStatus::resolved);
  TEST_ASSERT_TRUE(f.aggregator.is_active(device_a.value(), "SAW"));
  MachineUnitLifecycle next_owner{f.config,
                                  f.registry,
                                  f.aggregator,
                                  f.ids,
                                  [] { return event::Timestamp(1ms); },
                                  [&f] { return f.now; },
                                  f.dispatcher,
                                  f.faults};
  TEST_ASSERT_TRUE(next_owner.acquire(device_a, "SAW", sensor).status ==
                   AcquireStatus::demand_already_active);
}

TEST_CASE("lifecycle reports a missing contribution during resolution",
          "[machine_unit_lifecycle]") {
  Sensor sensor;
  Fixture f;
  f.persist(device_a, "SAW");
  TEST_ASSERT_TRUE(f.lifecycle.restore() == ConfigurationResult::success);
  TEST_ASSERT_TRUE(f.lifecycle.acquire(device_a, "SAW", sensor).status ==
                   AcquireStatus::success);
  TEST_ASSERT_TRUE(f.lifecycle.sample(device_a, "SAW").has_value());
  TEST_ASSERT_TRUE(
      f.lifecycle.revoke(device_a, "SAW").demand_decision_required);
  TEST_ASSERT_TRUE(f.aggregator.remove(device_a.value(), "SAW"));
  TEST_ASSERT_TRUE(
      f.lifecycle.resolve_demand(device_a, "SAW", DemandDecision::remove) ==
      ResolutionStatus::contribution_missing);
  TEST_ASSERT_TRUE(
      f.lifecycle.resolve_demand(device_a, "SAW", DemandDecision::retain) ==
      ResolutionStatus::resolved);
}

TEST_CASE("scheduled samples use injected time and measured stops clear demand",
          "[machine_unit_lifecycle]") {
  Sensor sensor;
  Fixture f;
  f.persist(device_a, "SAW");
  f.storage.profiles.at({std::string(device_a.value()), "SAW"})
      .threshold.debounce_duration = 100ms;
  TEST_ASSERT_TRUE(f.lifecycle.restore() == ConfigurationResult::success);
  TEST_ASSERT_TRUE(f.lifecycle.acquire(device_a, "SAW", sensor).status ==
                   AcquireStatus::success);
  TEST_ASSERT_TRUE(f.lifecycle.sample(device_a, "SAW").has_value());
  TEST_ASSERT_FALSE(f.aggregator.has_demand());
  f.now += 100ms;
  TEST_ASSERT_TRUE(f.lifecycle.sample(device_a, "SAW").has_value());
  TEST_ASSERT_TRUE(f.aggregator.has_demand());
  sensor.value = 0.0F;
  TEST_ASSERT_TRUE(f.lifecycle.sample(device_a, "SAW").has_value());
  f.now += 100ms;
  TEST_ASSERT_TRUE(f.lifecycle.sample(device_a, "SAW").has_value());
  TEST_ASSERT_FALSE(f.aggregator.has_demand());
  const auto revoked = f.lifecycle.revoke(device_a, "SAW");
  TEST_ASSERT_TRUE(revoked.configuration_status ==
                   ConfigurationResult::success);
  TEST_ASSERT_FALSE(revoked.demand_decision_required);
}

TEST_CASE("failed sensor readings preserve active demand and report error",
          "[machine_unit_lifecycle]") {
  Sensor sensor;
  Fixture f;
  f.persist(device_a, "SAW");
  TEST_ASSERT_TRUE(f.lifecycle.restore() == ConfigurationResult::success);
  TEST_ASSERT_TRUE(f.lifecycle.acquire(device_a, "SAW", sensor).status ==
                   AcquireStatus::success);
  TEST_ASSERT_TRUE(f.lifecycle.sample(device_a, "SAW").has_value());
  sensor.value = std::nullopt;
  const auto failed = f.lifecycle.sample(device_a, "SAW");
  TEST_ASSERT_TRUE(failed.has_value());
  TEST_ASSERT_TRUE(failed->status ==
                   machine_demand_producer::SampleStatus::sensor_read_failed);
  TEST_ASSERT_TRUE(f.aggregator.is_active(device_a.value(), "SAW"));
}

TEST_CASE("lifecycle exposes restore profile and revocation storage failures",
          "[machine_unit_lifecycle]") {
  Sensor sensor;
  Fixture f;
  f.persist(device_a, "SAW");
  f.storage.fail_approval_load = true;
  TEST_ASSERT_TRUE(f.lifecycle.restore() == ConfigurationResult::storage_error);
  TEST_ASSERT_TRUE(
      f.lifecycle.acquire(device_a, "SAW", sensor).startup_status ==
      machine_demand_startup::StartupStatus::storage_error);
  f.storage.fail_approval_load = false;
  TEST_ASSERT_TRUE(f.lifecycle.restore() == ConfigurationResult::success);
  f.storage.fail_profile_load = true;
  TEST_ASSERT_TRUE(
      f.lifecycle.acquire(device_a, "SAW", sensor).startup_status ==
      machine_demand_startup::StartupStatus::storage_error);
  f.storage.fail_profile_load = false;
  TEST_ASSERT_TRUE(f.lifecycle.acquire(device_a, "SAW", sensor).status ==
                   AcquireStatus::success);
  TEST_ASSERT_TRUE(f.lifecycle.sample(device_a, "SAW").has_value());
  f.storage.fail_approval_save = true;
  const auto result = f.lifecycle.revoke(device_a, "SAW");
  TEST_ASSERT_TRUE(result.configuration_status ==
                   ConfigurationResult::storage_error);
  TEST_ASSERT_TRUE(result.demand_decision_required);
  TEST_ASSERT_FALSE(f.lifecycle.sample(device_a, "SAW").has_value());
  TEST_ASSERT_TRUE(f.lifecycle.acquire(device_a, "SAW", sensor).status ==
                   AcquireStatus::revoked);
  TEST_ASSERT_TRUE(
      f.storage.approvals.count({std::string(device_a.value()), "SAW"}) == 1);
}

TEST_CASE("revocation serializes with a sample already in progress",
          "[machine_unit_lifecycle]") {
  BlockingSensor sensor;
  Fixture f;
  f.persist(device_a, "SAW");
  TEST_ASSERT_TRUE(f.lifecycle.restore() == ConfigurationResult::success);
  TEST_ASSERT_TRUE(f.lifecycle.acquire(device_a, "SAW", sensor).status ==
                   AcquireStatus::success);
  std::thread sample_thread([&] { (void)f.lifecycle.sample(device_a, "SAW"); });
  {
    std::unique_lock lock(sensor.mutex);
    sensor.condition.wait(lock, [&] { return sensor.entered; });
  }
  RevokeResult result{ConfigurationResult::invalid_argument, false};
  std::thread revoke_thread(
      [&] { result = f.lifecycle.revoke(device_a, "SAW"); });
  {
    std::lock_guard lock(sensor.mutex);
    sensor.released = true;
    sensor.condition.notify_all();
  }
  sample_thread.join();
  revoke_thread.join();
  TEST_ASSERT_TRUE(result.configuration_status == ConfigurationResult::success);
  TEST_ASSERT_TRUE(result.demand_decision_required);
  TEST_ASSERT_FALSE(f.lifecycle.sample(device_a, "SAW").has_value());
  TEST_ASSERT_EQUAL_INT(1, sensor.reads);
}
