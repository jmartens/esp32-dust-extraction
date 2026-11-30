#include <chrono>
#include <cmath>
#include <cstddef>
#include <limits>
#include <map>
#include <string>
#include <string_view>
#include <utility>

#include "open_extraction/controller_configuration_service/controller_configuration_service.hpp"
#include "open_extraction/machine_demand_source/machine_demand_source.hpp"
#include "unity.h"

namespace {

using open_extraction::controller_configuration_service::ConfigurationResult;
using open_extraction::controller_configuration_service::
    ControllerConfigurationService;
using open_extraction::controller_configuration_service::
    IMachineUnitProfileStorage;
using open_extraction::controller_configuration_service::MachineUnitIdentity;
using open_extraction::controller_configuration_service::MachineUnitProfile;
using open_extraction::controller_configuration_service::ProfileStorageResult;
using open_extraction::machine_demand_source::CalibrationState;
using open_extraction::machine_demand_source::IMachineDemandSource;
using open_extraction::machine_demand_source::MachineDemandDiagnostics;
using open_extraction::machine_demand_threshold::DemandThresholdEvaluator;
using open_extraction::machine_demand_threshold::DemandTransition;
using open_extraction::machine_demand_threshold::MachineDemandThresholdProfile;
using open_extraction::machine_demand_threshold::MonotonicClock;

const MachineDemandThresholdProfile valid_threshold{
    8.0F, 2.0F, std::chrono::milliseconds(50)};

class FakeMachineUnitProfileStorage final : public IMachineUnitProfileStorage {
public:
  [[nodiscard]] ProfileStorageResult
  load(const MachineUnitIdentity identity,
       MachineUnitProfile &profile) const override {
    ++load_calls;
    if (load_result == ProfileStorageResult::success) {
      const auto stored = profiles.find(
          {std::string(identity.device_uid), std::string(identity.unit_id)});
      if (stored == profiles.end()) {
        return ProfileStorageResult::not_found;
      }
      profile = stored->second;
      return ProfileStorageResult::success;
    }
    return load_result;
  }

  [[nodiscard]] ProfileStorageResult
  save(const MachineUnitIdentity identity,
       const MachineUnitProfile &profile) override {
    ++save_calls;
    if (save_result == ProfileStorageResult::success) {
      profiles[{std::string(identity.device_uid),
                std::string(identity.unit_id)}] = profile;
      return ProfileStorageResult::success;
    }
    return save_result;
  }

  mutable std::size_t load_calls{};
  std::size_t save_calls{};
  mutable ProfileStorageResult load_result{ProfileStorageResult::success};
  ProfileStorageResult save_result{ProfileStorageResult::success};
  std::map<std::pair<std::string, std::string>, MachineUnitProfile> profiles;
};

class FakeMachineDemandSource final : public IMachineDemandSource {
public:
  [[nodiscard]] bool demand_active() const override { return false; }
  [[nodiscard]] MachineDemandDiagnostics diagnostics() const override {
    return {};
  }
  [[nodiscard]] CalibrationState calibration() const override {
    return calibration_;
  }
  void apply_calibration(const CalibrationState &calibration) override {
    calibration_ = calibration;
    ++apply_calls;
  }

  [[nodiscard]] std::size_t calibration_applications() const {
    return apply_calls;
  }

private:
  CalibrationState calibration_{};
  std::size_t apply_calls{};
};

} // namespace

TEST_CASE("approval gates profile access by full identity and is revocable",
          "[controller_configuration_service]") {
  const MachineUnitIdentity first{"MACHINE-58BF25A77109", "saw"};
  const MachineUnitIdentity other_device{"MACHINE-112233445566", "saw"};
  const MachineUnitIdentity other_unit{"MACHINE-58BF25A77109", "planer"};
  const MachineUnitProfile saved{{true, 2.0F}, valid_threshold};
  FakeMachineUnitProfileStorage storage;
  ControllerConfigurationService service(storage);
  TEST_ASSERT_TRUE(service.save_machine_unit_profile(first, saved) ==
                   ConfigurationResult::success);
  MachineUnitProfile output{{true, 3.0F}, valid_threshold};
  FakeMachineDemandSource source;
  TEST_ASSERT_TRUE(service.load_machine_unit_profile(first, output) ==
                   ConfigurationResult::not_approved);
  TEST_ASSERT_TRUE(service.apply_machine_unit_profile(first, source) ==
                   ConfigurationResult::not_approved);
  TEST_ASSERT_EQUAL_size_t(0, storage.load_calls);
  TEST_ASSERT_EQUAL_size_t(0, source.calibration_applications());
  TEST_ASSERT_TRUE(output.calibration == (CalibrationState{true, 3.0F}));

  TEST_ASSERT_TRUE(service.approve_machine_unit(first) ==
                   ConfigurationResult::success);
  TEST_ASSERT_TRUE(service.load_machine_unit_profile(other_device, output) ==
                   ConfigurationResult::not_approved);
  TEST_ASSERT_TRUE(service.load_machine_unit_profile(other_unit, output) ==
                   ConfigurationResult::not_approved);
  TEST_ASSERT_EQUAL_size_t(0, storage.load_calls);
  TEST_ASSERT_TRUE(service.apply_machine_unit_profile(first, source) ==
                   ConfigurationResult::success);
  TEST_ASSERT_TRUE(source.calibration() == saved.calibration);
  TEST_ASSERT_EQUAL_size_t(1, storage.load_calls);
  TEST_ASSERT_EQUAL_size_t(1, source.calibration_applications());

  TEST_ASSERT_TRUE(service.revoke_machine_unit(first) ==
                   ConfigurationResult::success);
  TEST_ASSERT_TRUE(service.apply_machine_unit_profile(first, source) ==
                   ConfigurationResult::not_approved);
  TEST_ASSERT_EQUAL_size_t(1, storage.load_calls);
  TEST_ASSERT_EQUAL_size_t(1, source.calibration_applications());
}

TEST_CASE("approvals do not persist across service recreation",
          "[controller_configuration_service]") {
  const MachineUnitIdentity identity{"MACHINE-58BF25A77109", "saw"};
  FakeMachineUnitProfileStorage storage;
  {
    ControllerConfigurationService service(storage);
    TEST_ASSERT_TRUE(service.save_machine_unit_profile(
                         identity, {{true, 2.0F}, valid_threshold}) ==
                     ConfigurationResult::success);
    TEST_ASSERT_TRUE(service.approve_machine_unit(identity) ==
                     ConfigurationResult::success);
  }
  ControllerConfigurationService restored(storage);
  MachineUnitProfile output{};
  TEST_ASSERT_TRUE(restored.load_machine_unit_profile(identity, output) ==
                   ConfigurationResult::not_approved);
  TEST_ASSERT_EQUAL_size_t(0, storage.load_calls);
}

TEST_CASE("profile validation accepts positive finite factors for either state",
          "[controller_configuration_service]") {
  TEST_ASSERT_TRUE(open_extraction::controller_configuration_service::is_valid(
      MachineUnitProfile{{true, 2.5F}, valid_threshold}));
  TEST_ASSERT_TRUE(open_extraction::controller_configuration_service::is_valid(
      MachineUnitProfile{{false, 1.0F}, valid_threshold}));
  TEST_ASSERT_TRUE(open_extraction::controller_configuration_service::is_valid(
      MachineUnitProfile{{true, std::numeric_limits<float>::denorm_min()},
                         valid_threshold}));
}

TEST_CASE("profile validation rejects nonpositive and nonfinite factors",
          "[controller_configuration_service]") {
  const float invalid_factors[] = {
      0.0F,
      -1.0F,
      std::numeric_limits<float>::quiet_NaN(),
      std::numeric_limits<float>::infinity(),
      -std::numeric_limits<float>::infinity(),
  };

  for (const float factor : invalid_factors) {
    TEST_ASSERT_FALSE(
        open_extraction::controller_configuration_service::is_valid(
            MachineUnitProfile{{true, factor}, valid_threshold}));
  }
  TEST_ASSERT_FALSE(open_extraction::controller_configuration_service::is_valid(
      MachineUnitProfile{{false, 0.0F}, valid_threshold}));
}

TEST_CASE("profile rejects missing or invalid demand thresholds and debounce",
          "[controller_configuration_service]") {
  const MachineDemandThresholdProfile invalid[] = {
      {},
      {8.0F, 2.0F, std::nullopt},
      {8.0F, 2.0F, std::chrono::milliseconds(-1)},
      {2.0F, 2.0F, std::chrono::milliseconds(0)},
      {1.0F, 2.0F, std::chrono::milliseconds(0)},
      {8.0F, -1.0F, std::chrono::milliseconds(0)},
      {std::numeric_limits<float>::infinity(), 2.0F,
       std::chrono::milliseconds(0)},
      {8.0F, std::numeric_limits<float>::quiet_NaN(),
       std::chrono::milliseconds(0)},
  };
  for (const auto &threshold : invalid) {
    TEST_ASSERT_FALSE(
        open_extraction::controller_configuration_service::is_valid(
            MachineUnitProfile{{true, 1.0F}, threshold}));
  }
  TEST_ASSERT_TRUE(open_extraction::controller_configuration_service::is_valid(
      MachineUnitProfile{{true, 1.0F},
                         {8.0F, 0.0F, std::chrono::milliseconds(0)}}));
}

TEST_CASE("invalid demand profile is not saved or applied",
          "[controller_configuration_service]") {
  FakeMachineUnitProfileStorage storage;
  ControllerConfigurationService service(storage);
  const MachineUnitProfile invalid{{true, 2.0F}, {8.0F, 2.0F, std::nullopt}};
  TEST_ASSERT_TRUE(
      service.approve_machine_unit({"MACHINE-58BF25A77109", "saw"}) ==
      ConfigurationResult::success);
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ConfigurationResult::invalid_profile),
                        static_cast<int>(service.save_machine_unit_profile(
                            {"MACHINE-58BF25A77109", "saw"}, invalid)));
  TEST_ASSERT_EQUAL_size_t(0, storage.save_calls);

  storage.profiles.emplace(std::make_pair("MACHINE-58BF25A77109", "saw"),
                           invalid);
  MachineUnitProfile output{{true, 3.0F}, valid_threshold};
  FakeMachineDemandSource source;
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ConfigurationResult::invalid_profile),
                        static_cast<int>(service.load_machine_unit_profile(
                            {"MACHINE-58BF25A77109", "saw"}, output)));
  TEST_ASSERT_TRUE(output.calibration == (CalibrationState{true, 3.0F}));
  TEST_ASSERT_EQUAL_FLOAT(8.0F, output.threshold.start_threshold_amps);
  TEST_ASSERT_EQUAL_FLOAT(2.0F, output.threshold.stop_threshold_amps);
  TEST_ASSERT_TRUE(output.threshold.debounce_duration ==
                   std::chrono::milliseconds(50));
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ConfigurationResult::invalid_profile),
                        static_cast<int>(service.apply_machine_unit_profile(
                            {"MACHINE-58BF25A77109", "saw"}, source)));
  TEST_ASSERT_EQUAL_size_t(0, source.calibration_applications());
}

TEST_CASE("loaded per unit profile drives independent calibrated thresholds",
          "[controller_configuration_service]") {
  using namespace std::chrono_literals;
  FakeMachineUnitProfileStorage storage;
  ControllerConfigurationService service(storage);
  const MachineUnitProfile saw{{true, 2.0F}, {8.0F, 2.0F, 50ms}};
  const MachineUnitProfile planer{{true, 3.0F}, {5.0F, 1.0F, 0ms}};
  TEST_ASSERT_TRUE(
      service.approve_machine_unit({"MACHINE-58BF25A77109", "saw"}) ==
      ConfigurationResult::success);
  TEST_ASSERT_TRUE(
      service.approve_machine_unit({"MACHINE-58BF25A77109", "planer"}) ==
      ConfigurationResult::success);
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ConfigurationResult::success),
                        static_cast<int>(service.save_machine_unit_profile(
                            {"MACHINE-58BF25A77109", "saw"}, saw)));
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ConfigurationResult::success),
                        static_cast<int>(service.save_machine_unit_profile(
                            {"MACHINE-58BF25A77109", "planer"}, planer)));
  MachineUnitProfile loaded_saw{};
  MachineUnitProfile loaded_planer{};
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ConfigurationResult::success),
                        static_cast<int>(service.load_machine_unit_profile(
                            {"MACHINE-58BF25A77109", "saw"}, loaded_saw)));
  TEST_ASSERT_EQUAL_INT(
      static_cast<int>(ConfigurationResult::success),
      static_cast<int>(service.load_machine_unit_profile(
          {"MACHINE-58BF25A77109", "planer"}, loaded_planer)));
  TEST_ASSERT_TRUE(loaded_saw.calibration == saw.calibration);
  TEST_ASSERT_TRUE(loaded_planer.calibration == planer.calibration);
  TEST_ASSERT_EQUAL_FLOAT(8.0F, loaded_saw.threshold.start_threshold_amps);
  TEST_ASSERT_EQUAL_FLOAT(2.0F, loaded_saw.threshold.stop_threshold_amps);
  TEST_ASSERT_TRUE(loaded_saw.threshold.debounce_duration == 50ms);
  TEST_ASSERT_EQUAL_FLOAT(5.0F, loaded_planer.threshold.start_threshold_amps);
  TEST_ASSERT_EQUAL_FLOAT(1.0F, loaded_planer.threshold.stop_threshold_amps);
  TEST_ASSERT_TRUE(loaded_planer.threshold.debounce_duration == 0ms);

  auto saw_evaluator = DemandThresholdEvaluator::create(loaded_saw.threshold);
  auto planer_evaluator =
      DemandThresholdEvaluator::create(loaded_planer.threshold);
  TEST_ASSERT_TRUE(saw_evaluator.has_value());
  TEST_ASSERT_TRUE(planer_evaluator.has_value());
  const MonotonicClock::time_point now{};
  TEST_ASSERT_TRUE(planer_evaluator->evaluate(5.0F, now) ==
                   DemandTransition::started);
  TEST_ASSERT_TRUE(saw_evaluator->evaluate(5.0F, now) ==
                   DemandTransition::none);
  TEST_ASSERT_TRUE(saw_evaluator->evaluate(8.0F, now) ==
                   DemandTransition::none);
  TEST_ASSERT_TRUE(saw_evaluator->evaluate(8.0F, now + 50ms) ==
                   DemandTransition::started);
  TEST_ASSERT_TRUE(saw_evaluator->evaluate(2.0F, now + 51ms) ==
                   DemandTransition::none);
  TEST_ASSERT_TRUE(saw_evaluator->evaluate(2.0F, now + 101ms) ==
                   DemandTransition::stopped);
  TEST_ASSERT_TRUE(planer_evaluator->demand_active());
}

TEST_CASE("service saves valid calibration profiles independently per unit",
          "[controller_configuration_service]") {
  FakeMachineUnitProfileStorage storage;
  ControllerConfigurationService service(storage);

  const ConfigurationResult first_result = service.save_machine_unit_profile(
      {"MACHINE-58BF25A77109", "saw"},
      MachineUnitProfile{{true, 2.0F}, valid_threshold});
  const ConfigurationResult second_result = service.save_machine_unit_profile(
      {"MACHINE-58BF25A77109", "planer"},
      MachineUnitProfile{{true, 3.0F}, valid_threshold});

  TEST_ASSERT_EQUAL_INT(static_cast<int>(ConfigurationResult::success),
                        static_cast<int>(first_result));
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ConfigurationResult::success),
                        static_cast<int>(second_result));
  TEST_ASSERT_EQUAL_size_t(2, storage.save_calls);
  TEST_ASSERT_TRUE(
      storage.profiles.at({"MACHINE-58BF25A77109", "saw"}).calibration ==
      (CalibrationState{true, 2.0F}));
  TEST_ASSERT_TRUE(
      storage.profiles.at({"MACHINE-58BF25A77109", "planer"}).calibration ==
      (CalibrationState{true, 3.0F}));
}

TEST_CASE("service rejects invalid profile and empty unit before storage",
          "[controller_configuration_service]") {
  FakeMachineUnitProfileStorage storage;
  ControllerConfigurationService service(storage);
  const MachineUnitProfile valid_profile{{true, 2.0F}, valid_threshold};
  const MachineUnitProfile invalid_profile{{true, 0.0F}, valid_threshold};

  const ConfigurationResult empty_id = service.save_machine_unit_profile(
      {"MACHINE-58BF25A77109", ""}, valid_profile);
  const ConfigurationResult invalid = service.save_machine_unit_profile(
      {"MACHINE-58BF25A77109", "saw"}, invalid_profile);

  TEST_ASSERT_EQUAL_INT(static_cast<int>(ConfigurationResult::invalid_argument),
                        static_cast<int>(empty_id));
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ConfigurationResult::invalid_profile),
                        static_cast<int>(invalid));
  TEST_ASSERT_EQUAL_size_t(0, storage.save_calls);
  TEST_ASSERT_TRUE(storage.profiles.empty());
}

TEST_CASE("service reports storage failure when saving a valid profile",
          "[controller_configuration_service]") {
  FakeMachineUnitProfileStorage storage;
  storage.save_result = ProfileStorageResult::error;
  ControllerConfigurationService service(storage);

  const ConfigurationResult result = service.save_machine_unit_profile(
      {"MACHINE-58BF25A77109", "saw"},
      MachineUnitProfile{{true, 2.0F}, valid_threshold});

  TEST_ASSERT_EQUAL_INT(static_cast<int>(ConfigurationResult::storage_error),
                        static_cast<int>(result));
  TEST_ASSERT_EQUAL_size_t(1, storage.save_calls);
  TEST_ASSERT_TRUE(storage.profiles.empty());
}

TEST_CASE("service loads the requested unit profile into the output",
          "[controller_configuration_service]") {
  FakeMachineUnitProfileStorage storage;
  storage.profiles.emplace(std::make_pair("MACHINE-58BF25A77109", "saw"),
                           MachineUnitProfile{{true, 2.0F}, valid_threshold});
  storage.profiles.emplace(std::make_pair("MACHINE-58BF25A77109", "planer"),
                           MachineUnitProfile{{true, 3.0F}, valid_threshold});
  ControllerConfigurationService service(storage);
  TEST_ASSERT_TRUE(
      service.approve_machine_unit({"MACHINE-58BF25A77109", "planer"}) ==
      ConfigurationResult::success);
  MachineUnitProfile loaded{{false, 1.0F}, valid_threshold};

  const ConfigurationResult result = service.load_machine_unit_profile(
      {"MACHINE-58BF25A77109", "planer"}, loaded);

  TEST_ASSERT_EQUAL_INT(static_cast<int>(ConfigurationResult::success),
                        static_cast<int>(result));
  TEST_ASSERT_TRUE(loaded.calibration == (CalibrationState{true, 3.0F}));
  TEST_ASSERT_EQUAL_size_t(1, storage.load_calls);
}

TEST_CASE("missing profile leaves caller output unchanged",
          "[controller_configuration_service]") {
  FakeMachineUnitProfileStorage storage;
  ControllerConfigurationService service(storage);
  TEST_ASSERT_TRUE(
      service.approve_machine_unit({"MACHINE-58BF25A77109", "missing"}) ==
      ConfigurationResult::success);
  MachineUnitProfile loaded{{true, 2.5F}, valid_threshold};

  const ConfigurationResult result = service.load_machine_unit_profile(
      {"MACHINE-58BF25A77109", "missing"}, loaded);

  TEST_ASSERT_EQUAL_INT(static_cast<int>(ConfigurationResult::not_found),
                        static_cast<int>(result));
  TEST_ASSERT_TRUE(loaded.calibration == (CalibrationState{true, 2.5F}));
  TEST_ASSERT_EQUAL_FLOAT(8.0F, loaded.threshold.start_threshold_amps);
  TEST_ASSERT_EQUAL_FLOAT(2.0F, loaded.threshold.stop_threshold_amps);
  TEST_ASSERT_TRUE(loaded.threshold.debounce_duration ==
                   std::chrono::milliseconds(50));
  TEST_ASSERT_EQUAL_size_t(1, storage.load_calls);
}

TEST_CASE("storage load error leaves caller output unchanged",
          "[controller_configuration_service]") {
  FakeMachineUnitProfileStorage storage;
  storage.load_result = ProfileStorageResult::error;
  ControllerConfigurationService service(storage);
  TEST_ASSERT_TRUE(
      service.approve_machine_unit({"MACHINE-58BF25A77109", "saw"}) ==
      ConfigurationResult::success);
  MachineUnitProfile loaded{{true, 2.5F}, valid_threshold};

  const ConfigurationResult result = service.load_machine_unit_profile(
      {"MACHINE-58BF25A77109", "saw"}, loaded);

  TEST_ASSERT_EQUAL_INT(static_cast<int>(ConfigurationResult::storage_error),
                        static_cast<int>(result));
  TEST_ASSERT_TRUE(loaded.calibration == (CalibrationState{true, 2.5F}));
  TEST_ASSERT_EQUAL_FLOAT(8.0F, loaded.threshold.start_threshold_amps);
  TEST_ASSERT_EQUAL_FLOAT(2.0F, loaded.threshold.stop_threshold_amps);
  TEST_ASSERT_TRUE(loaded.threshold.debounce_duration ==
                   std::chrono::milliseconds(50));
  TEST_ASSERT_EQUAL_size_t(1, storage.load_calls);
}

TEST_CASE("invalid persisted profile is rejected without changing output",
          "[controller_configuration_service]") {
  FakeMachineUnitProfileStorage storage;
  storage.profiles.emplace(std::make_pair("MACHINE-58BF25A77109", "saw"),
                           MachineUnitProfile{{true, -1.0F}, valid_threshold});
  ControllerConfigurationService service(storage);
  TEST_ASSERT_TRUE(
      service.approve_machine_unit({"MACHINE-58BF25A77109", "saw"}) ==
      ConfigurationResult::success);
  MachineUnitProfile loaded{{true, 2.5F}, valid_threshold};

  const ConfigurationResult result = service.load_machine_unit_profile(
      {"MACHINE-58BF25A77109", "saw"}, loaded);

  TEST_ASSERT_EQUAL_INT(static_cast<int>(ConfigurationResult::invalid_profile),
                        static_cast<int>(result));
  TEST_ASSERT_TRUE(loaded.calibration == (CalibrationState{true, 2.5F}));
  TEST_ASSERT_EQUAL_size_t(1, storage.load_calls);
}

TEST_CASE("service applies persisted calibration for the requested unit",
          "[controller_configuration_service]") {
  FakeMachineUnitProfileStorage storage;
  storage.profiles.emplace(std::make_pair("MACHINE-58BF25A77109", "saw"),
                           MachineUnitProfile{{true, 2.5F}, valid_threshold});
  storage.profiles.emplace(std::make_pair("MACHINE-58BF25A77109", "planer"),
                           MachineUnitProfile{{true, 4.0F}, valid_threshold});
  ControllerConfigurationService service(storage);
  TEST_ASSERT_TRUE(
      service.approve_machine_unit({"MACHINE-58BF25A77109", "saw"}) ==
      ConfigurationResult::success);
  FakeMachineDemandSource demand_source;

  const ConfigurationResult result = service.apply_machine_unit_profile(
      {"MACHINE-58BF25A77109", "saw"}, demand_source);

  TEST_ASSERT_EQUAL_INT(static_cast<int>(ConfigurationResult::success),
                        static_cast<int>(result));
  TEST_ASSERT_TRUE(demand_source.calibration() ==
                   (CalibrationState{true, 2.5F}));
  TEST_ASSERT_EQUAL_size_t(1, demand_source.calibration_applications());
  TEST_ASSERT_EQUAL_size_t(1, storage.load_calls);
}

TEST_CASE("service recreation reapplies calibration from shared storage",
          "[controller_configuration_service]") {
  FakeMachineUnitProfileStorage storage;
  {
    ControllerConfigurationService before_restart(storage);
    const ConfigurationResult saved = before_restart.save_machine_unit_profile(
        {"MACHINE-58BF25A77109", "saw"},
        MachineUnitProfile{{true, 2.5F}, valid_threshold});
    TEST_ASSERT_EQUAL_INT(static_cast<int>(ConfigurationResult::success),
                          static_cast<int>(saved));
  }

  ControllerConfigurationService after_restart(storage);
  TEST_ASSERT_TRUE(
      after_restart.approve_machine_unit({"MACHINE-58BF25A77109", "saw"}) ==
      ConfigurationResult::success);
  FakeMachineDemandSource demand_source;
  const ConfigurationResult applied = after_restart.apply_machine_unit_profile(
      {"MACHINE-58BF25A77109", "saw"}, demand_source);

  TEST_ASSERT_EQUAL_INT(static_cast<int>(ConfigurationResult::success),
                        static_cast<int>(applied));
  TEST_ASSERT_TRUE(demand_source.calibration() ==
                   (CalibrationState{true, 2.5F}));
  TEST_ASSERT_EQUAL_size_t(1, demand_source.calibration_applications());
  TEST_ASSERT_EQUAL_size_t(1, storage.save_calls);
  TEST_ASSERT_EQUAL_size_t(1, storage.load_calls);
}

TEST_CASE("apply does not change demand source on missing invalid or storage "
          "errors",
          "[controller_configuration_service]") {
  FakeMachineUnitProfileStorage storage;
  storage.profiles.emplace(std::make_pair("MACHINE-58BF25A77109", "invalid"),
                           MachineUnitProfile{{true, 0.0F}, valid_threshold});
  ControllerConfigurationService service(storage);
  for (const auto unit : {"missing", "invalid", "saw"}) {
    TEST_ASSERT_TRUE(
        service.approve_machine_unit({"MACHINE-58BF25A77109", unit}) ==
        ConfigurationResult::success);
  }
  FakeMachineDemandSource demand_source;
  demand_source.apply_calibration({true, 1.5F});
  const CalibrationState initial_calibration = demand_source.calibration();

  const ConfigurationResult missing = service.apply_machine_unit_profile(
      {"MACHINE-58BF25A77109", "missing"}, demand_source);
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ConfigurationResult::not_found),
                        static_cast<int>(missing));
  TEST_ASSERT_TRUE(demand_source.calibration() == initial_calibration);
  TEST_ASSERT_EQUAL_size_t(1, demand_source.calibration_applications());

  const ConfigurationResult invalid = service.apply_machine_unit_profile(
      {"MACHINE-58BF25A77109", "invalid"}, demand_source);
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ConfigurationResult::invalid_profile),
                        static_cast<int>(invalid));
  TEST_ASSERT_TRUE(demand_source.calibration() == initial_calibration);
  TEST_ASSERT_EQUAL_size_t(1, demand_source.calibration_applications());

  storage.load_result = ProfileStorageResult::error;
  const ConfigurationResult storage_error = service.apply_machine_unit_profile(
      {"MACHINE-58BF25A77109", "saw"}, demand_source);
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ConfigurationResult::storage_error),
                        static_cast<int>(storage_error));
  TEST_ASSERT_TRUE(demand_source.calibration() == initial_calibration);
  TEST_ASSERT_EQUAL_size_t(1, demand_source.calibration_applications());

  storage.load_result = ProfileStorageResult::success;
  const ConfigurationResult invalid_id = service.apply_machine_unit_profile(
      {"MACHINE-58BF25A77109", ""}, demand_source);
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ConfigurationResult::invalid_argument),
                        static_cast<int>(invalid_id));
  TEST_ASSERT_TRUE(demand_source.calibration() == initial_calibration);
  TEST_ASSERT_EQUAL_size_t(1, demand_source.calibration_applications());
}

TEST_CASE("service rejects empty unit id without reading storage",
          "[controller_configuration_service]") {
  FakeMachineUnitProfileStorage storage;
  ControllerConfigurationService service(storage);
  MachineUnitProfile loaded{{true, 2.5F}, valid_threshold};

  const ConfigurationResult result =
      service.load_machine_unit_profile({"MACHINE-58BF25A77109", ""}, loaded);

  TEST_ASSERT_EQUAL_INT(static_cast<int>(ConfigurationResult::invalid_argument),
                        static_cast<int>(result));
  TEST_ASSERT_TRUE(loaded.calibration == (CalibrationState{true, 2.5F}));
  TEST_ASSERT_EQUAL_size_t(0, storage.load_calls);
}

TEST_CASE("service isolates same unit on distinct devices after recreation",
          "[controller_configuration_service]") {
  const MachineUnitIdentity first{"MACHINE-58BF25A77109", "saw"};
  const MachineUnitIdentity second{"MACHINE-112233445566", "saw"};
  const MachineUnitProfile first_profile{{true, 2.0F}, valid_threshold};
  const MachineUnitProfile second_profile{{true, 4.0F}, valid_threshold};
  FakeMachineUnitProfileStorage storage;
  {
    ControllerConfigurationService service(storage);
    TEST_ASSERT_EQUAL_INT(static_cast<int>(ConfigurationResult::success),
                          static_cast<int>(service.save_machine_unit_profile(
                              first, first_profile)));
    TEST_ASSERT_EQUAL_INT(static_cast<int>(ConfigurationResult::success),
                          static_cast<int>(service.save_machine_unit_profile(
                              second, second_profile)));
  }
  ControllerConfigurationService restored(storage);
  TEST_ASSERT_TRUE(restored.approve_machine_unit(first) ==
                   ConfigurationResult::success);
  TEST_ASSERT_TRUE(restored.approve_machine_unit(second) ==
                   ConfigurationResult::success);
  MachineUnitProfile loaded{};
  TEST_ASSERT_EQUAL_INT(
      static_cast<int>(ConfigurationResult::success),
      static_cast<int>(restored.load_machine_unit_profile(first, loaded)));
  TEST_ASSERT_TRUE(loaded.calibration == first_profile.calibration);
  TEST_ASSERT_EQUAL_INT(
      static_cast<int>(ConfigurationResult::success),
      static_cast<int>(restored.load_machine_unit_profile(second, loaded)));
  TEST_ASSERT_TRUE(loaded.calibration == second_profile.calibration);
  FakeMachineDemandSource first_source;
  FakeMachineDemandSource second_source;
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ConfigurationResult::success),
                        static_cast<int>(restored.apply_machine_unit_profile(
                            first, first_source)));
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ConfigurationResult::success),
                        static_cast<int>(restored.apply_machine_unit_profile(
                            second, second_source)));
  TEST_ASSERT_TRUE(first_source.calibration() == first_profile.calibration);
  TEST_ASSERT_TRUE(second_source.calibration() == second_profile.calibration);
}

TEST_CASE("service validates both identity components before storage",
          "[controller_configuration_service]") {
  const std::string too_long_unit(65536, 'x');
  const std::string too_long_device = std::string(65523, 'M') + "-58BF25A77109";
  const MachineUnitIdentity invalid[] = {
      {"", "saw"},
      {"MACHINE-58BF25A77109", ""},
      {"machine-58BF25A77109", "saw"},
      {too_long_device, "saw"},
      {"MACHINE-58BF25A77109", too_long_unit},
  };
  FakeMachineUnitProfileStorage storage;
  ControllerConfigurationService service(storage);
  const MachineUnitProfile before{{true, 2.0F}, valid_threshold};
  FakeMachineDemandSource source;
  for (const auto identity : invalid) {
    auto output = before;
    TEST_ASSERT_TRUE(service.approve_machine_unit(identity) ==
                     ConfigurationResult::invalid_argument);
    TEST_ASSERT_TRUE(service.revoke_machine_unit(identity) ==
                     ConfigurationResult::invalid_argument);
    TEST_ASSERT_EQUAL_INT(
        static_cast<int>(ConfigurationResult::invalid_argument),
        static_cast<int>(service.save_machine_unit_profile(identity, before)));
    TEST_ASSERT_EQUAL_INT(
        static_cast<int>(ConfigurationResult::invalid_argument),
        static_cast<int>(service.load_machine_unit_profile(identity, output)));
    TEST_ASSERT_EQUAL_INT(
        static_cast<int>(ConfigurationResult::invalid_argument),
        static_cast<int>(service.apply_machine_unit_profile(identity, source)));
    TEST_ASSERT_TRUE(output.calibration == before.calibration);
    TEST_ASSERT_EQUAL_FLOAT(before.threshold.start_threshold_amps,
                            output.threshold.start_threshold_amps);
    TEST_ASSERT_EQUAL_FLOAT(before.threshold.stop_threshold_amps,
                            output.threshold.stop_threshold_amps);
    TEST_ASSERT_TRUE(output.threshold.debounce_duration ==
                     before.threshold.debounce_duration);
  }
  TEST_ASSERT_EQUAL_size_t(0, storage.load_calls);
  TEST_ASSERT_EQUAL_size_t(0, storage.save_calls);
  TEST_ASSERT_EQUAL_size_t(0, source.calibration_applications());
}

TEST_CASE("service accepts maximum length unit identity",
          "[controller_configuration_service]") {
  const std::string unit(65535, 'u');
  const MachineUnitIdentity identity{"MACHINE-58BF25A77109", unit};
  const MachineUnitProfile expected{{true, 2.0F}, valid_threshold};
  FakeMachineUnitProfileStorage storage;
  ControllerConfigurationService service(storage);
  TEST_ASSERT_EQUAL_INT(
      static_cast<int>(ConfigurationResult::success),
      static_cast<int>(service.save_machine_unit_profile(identity, expected)));
  TEST_ASSERT_TRUE(service.approve_machine_unit(identity) ==
                   ConfigurationResult::success);
  MachineUnitProfile output{};
  TEST_ASSERT_EQUAL_INT(
      static_cast<int>(ConfigurationResult::success),
      static_cast<int>(service.load_machine_unit_profile(identity, output)));
  TEST_ASSERT_TRUE(output.calibration == expected.calibration);
}

TEST_CASE("service accepts maximum length device identity",
          "[controller_configuration_service]") {
  const std::string device = std::string(65522, 'M') + "-58BF25A77109";
  const MachineUnitIdentity identity{device, "saw"};
  const MachineUnitProfile expected{{true, 2.0F}, valid_threshold};
  FakeMachineUnitProfileStorage storage;
  ControllerConfigurationService service(storage);
  TEST_ASSERT_EQUAL_INT(
      static_cast<int>(ConfigurationResult::success),
      static_cast<int>(service.save_machine_unit_profile(identity, expected)));
  TEST_ASSERT_TRUE(service.approve_machine_unit(identity) ==
                   ConfigurationResult::success);
  MachineUnitProfile output{};
  TEST_ASSERT_EQUAL_INT(
      static_cast<int>(ConfigurationResult::success),
      static_cast<int>(service.load_machine_unit_profile(identity, output)));
  TEST_ASSERT_TRUE(output.calibration == expected.calibration);
}
