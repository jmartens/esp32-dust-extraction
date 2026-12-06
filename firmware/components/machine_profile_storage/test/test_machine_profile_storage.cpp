#include <chrono>
#include <map>
#include <string>
#include <vector>

#include "open_extraction/machine_profile_storage/machine_profile_storage.hpp"
#include "unity.h"

namespace {
using namespace open_extraction;
using controller_configuration_service::ApprovedMachineUnits;
using controller_configuration_service::ConfigurationResult;
using controller_configuration_service::ControllerConfigurationService;
using controller_configuration_service::MachineUnitIdentity;
using controller_configuration_service::MachineUnitProfile;
using machine_profile_storage::MachineProfileStorage;
using machine_profile_storage::MachineUnitApprovalStorage;
using machine_profile_storage::ProfileStorageResult;

constexpr MachineUnitIdentity saw_id{"MACHINE-58BF25A77109", "saw"};
constexpr MachineUnitIdentity planer_id{"MACHINE-58BF25A77109", "planer"};

class FakeBlobs final : public machine_profile_storage::IProfileBlobStore {
public:
  ProfileStorageResult read(std::string_view key,
                            std::vector<std::uint8_t> &value) const override {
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
  ProfileStorageResult write(std::string_view key,
                             const std::vector<std::uint8_t> &value) override {
    if (fail_write) {
      return ProfileStorageResult::error;
    }
    values[std::string(key)] = value;
    return fail_after_write ? ProfileStorageResult::error
                            : ProfileStorageResult::success;
  }
  bool fail_read{};
  bool fail_write{};
  bool fail_after_write{};
  std::map<std::string, std::vector<std::uint8_t>> values;
};

MachineUnitProfile profile(float factor, float start, float stop, int delay) {
  return {{true, factor}, {start, stop, std::chrono::milliseconds{delay}}};
}

void assert_profile(const MachineUnitProfile &expected,
                    const MachineUnitProfile &actual) {
  TEST_ASSERT_EQUAL(expected.calibration.calibrated,
                    actual.calibration.calibrated);
  TEST_ASSERT_EQUAL_FLOAT(expected.calibration.factor,
                          actual.calibration.factor);
  TEST_ASSERT_EQUAL_FLOAT(expected.threshold.start_threshold_amps,
                          actual.threshold.start_threshold_amps);
  TEST_ASSERT_EQUAL_FLOAT(expected.threshold.stop_threshold_amps,
                          actual.threshold.stop_threshold_amps);
  TEST_ASSERT_TRUE(actual.threshold.debounce_duration.has_value());
  TEST_ASSERT_EQUAL_INT64(expected.threshold.debounce_duration->count(),
                          actual.threshold.debounce_duration->count());
}
} // namespace

TEST_CASE(
    "profile blobs restore all fields independently after adapter recreation",
    "[machine_profile_storage]") {
  FakeBlobs blobs;
  const auto saw = profile(2.5F, 4.0F, 2.0F, 125);
  const auto planer = profile(3.0F, 8.0F, 1.0F, 0);
  {
    MachineProfileStorage storage(blobs);
    TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::success),
                          static_cast<int>(storage.save(saw_id, saw)));
    TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::success),
                          static_cast<int>(storage.save(planer_id, planer)));
  }
  MachineProfileStorage restored(blobs);
  MachineUnitProfile loaded{};
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::success),
                        static_cast<int>(restored.load(saw_id, loaded)));
  assert_profile(saw, loaded);
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::success),
                        static_cast<int>(restored.load(planer_id, loaded)));
  assert_profile(planer, loaded);
}

TEST_CASE("profile blob storage does not write invalid or incomplete profiles",
          "[machine_profile_storage]") {
  FakeBlobs blobs;
  MachineProfileStorage storage(blobs);
  auto invalid = profile(1.0F, 2.0F, 1.0F, 0);
  invalid.threshold.debounce_duration.reset();
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::error),
                        static_cast<int>(storage.save(saw_id, invalid)));
  TEST_ASSERT_TRUE(blobs.values.empty());
}

TEST_CASE("profile updates propagate blob write failure and allow retry",
          "[machine_profile_storage]") {
  FakeBlobs blobs;
  MachineProfileStorage storage(blobs);
  const auto original = profile(1.0F, 2.0F, 1.0F, 10);
  const auto replacement = profile(3.0F, 5.0F, 3.0F, 50);
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::success),
                        static_cast<int>(storage.save(saw_id, original)));
  blobs.fail_write = true;
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::error),
                        static_cast<int>(storage.save(saw_id, replacement)));
  MachineUnitProfile loaded{};
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::success),
                        static_cast<int>(storage.load(saw_id, loaded)));
  assert_profile(original, loaded);
  blobs.fail_write = false;
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::success),
                        static_cast<int>(storage.save(saw_id, replacement)));
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::success),
                        static_cast<int>(storage.load(saw_id, loaded)));
  assert_profile(replacement, loaded);
}

TEST_CASE("profile blob missing and I O failures leave output unchanged",
          "[machine_profile_storage]") {
  FakeBlobs blobs;
  MachineProfileStorage storage(blobs);
  const auto before = profile(1.0F, 2.0F, 1.0F, 7);
  auto output = before;
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::not_found),
                        static_cast<int>(storage.load(saw_id, output)));
  blobs.fail_read = true;
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::error),
                        static_cast<int>(storage.load(saw_id, output)));
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::error),
                        static_cast<int>(storage.save(saw_id, before)));
  blobs.fail_read = false;
  blobs.fail_write = true;
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::error),
                        static_cast<int>(storage.save(saw_id, before)));
  assert_profile(before, output);
  TEST_ASSERT_TRUE(blobs.values.empty());
}

TEST_CASE("profile blobs reject mismatched identity and malformed records",
          "[machine_profile_storage]") {
  FakeBlobs blobs;
  MachineProfileStorage storage(blobs);
  const auto original = profile(1.0F, 2.0F, 1.0F, 7);
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::success),
                        static_cast<int>(storage.save(saw_id, original)));
  auto &record = blobs.values.begin()->second;
  const auto saved = record;
  auto output = original;
  record[3] = 'x';
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::error),
                        static_cast<int>(storage.load(saw_id, output)));
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::error),
                        static_cast<int>(storage.save(saw_id, original)));
  TEST_ASSERT_EQUAL_UINT8('x', record[3]);
  record = saved;
  record[0] = 127;
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::error),
                        static_cast<int>(storage.load(saw_id, output)));
  record = saved;
  record.pop_back();
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::error),
                        static_cast<int>(storage.load(saw_id, output)));
  assert_profile(original, output);
}

TEST_CASE("invalid persisted thresholds are rejected by configuration service",
          "[machine_profile_storage]") {
  FakeBlobs blobs;
  MachineProfileStorage storage(blobs);
  const auto original = profile(1.0F, 2.0F, 1.0F, 7);
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::success),
                        static_cast<int>(storage.save(saw_id, original)));
  auto &record = blobs.values.begin()->second;
  // The start threshold follows both length-prefixed identity parts.
  constexpr std::size_t start_offset =
      1 + 2 + saw_id.device_uid.size() + 2 + saw_id.unit_id.size() + 1 + 4;
  for (std::size_t i = start_offset; i < start_offset + 4; ++i) {
    record[i] = 0;
  }
  controller_configuration_service::ControllerConfigurationService service(
      storage);
  TEST_ASSERT_EQUAL_INT(
      static_cast<int>(
          controller_configuration_service::ConfigurationResult::success),
      static_cast<int>(service.approve_machine_unit(saw_id)));
  auto loaded = original;
  TEST_ASSERT_EQUAL_INT(
      static_cast<int>(controller_configuration_service::ConfigurationResult::
                           invalid_profile),
      static_cast<int>(service.load_machine_unit_profile(saw_id, loaded)));
  assert_profile(original, loaded);
}

TEST_CASE("same unit on different devices survives storage recreation",
          "[machine_profile_storage]") {
  const MachineUnitIdentity other{"MACHINE-112233445566", "saw"};
  const auto first = profile(2.0F, 4.0F, 1.0F, 10);
  const auto second = profile(3.0F, 8.0F, 2.0F, 20);
  FakeBlobs blobs;
  {
    MachineProfileStorage storage(blobs);
    TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::success),
                          static_cast<int>(storage.save(saw_id, first)));
    TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::success),
                          static_cast<int>(storage.save(other, second)));
  }
  TEST_ASSERT_EQUAL_size_t(2, blobs.values.size());
  MachineProfileStorage restored(blobs);
  MachineUnitProfile loaded{};
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::success),
                        static_cast<int>(restored.load(saw_id, loaded)));
  assert_profile(first, loaded);
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::success),
                        static_cast<int>(restored.load(other, loaded)));
  assert_profile(second, loaded);
}

TEST_CASE("storage rejects invalid identities without changing output or blobs",
          "[machine_profile_storage]") {
  const std::string too_long_unit(65536, 'x');
  const std::string too_long_device = std::string(65523, 'M') + "-58BF25A77109";
  const MachineUnitIdentity invalid[] = {
      {"", "saw"},
      {"MACHINE-58BF25A77109", ""},
      {"machine-58BF25A77109", "saw"},
      {too_long_device, "saw"},
      {"MACHINE-58BF25A77109", too_long_unit},
  };
  FakeBlobs blobs;
  MachineProfileStorage storage(blobs);
  const auto before = profile(1.0F, 2.0F, 1.0F, 7);
  for (const auto identity : invalid) {
    auto output = before;
    TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::error),
                          static_cast<int>(storage.save(identity, before)));
    TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::error),
                          static_cast<int>(storage.load(identity, output)));
    assert_profile(before, output);
  }
  TEST_ASSERT_TRUE(blobs.values.empty());
}

TEST_CASE("storage accepts maximum length unit identity",
          "[machine_profile_storage]") {
  const std::string unit(65535, 'u');
  const MachineUnitIdentity identity{"MACHINE-58BF25A77109", unit};
  const auto expected = profile(2.0F, 4.0F, 1.0F, 7);
  FakeBlobs blobs;
  MachineProfileStorage storage(blobs);
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::success),
                        static_cast<int>(storage.save(identity, expected)));
  MachineUnitProfile loaded{};
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::success),
                        static_cast<int>(storage.load(identity, loaded)));
  assert_profile(expected, loaded);
}

TEST_CASE("storage accepts maximum length device identity",
          "[machine_profile_storage]") {
  const std::string device = std::string(65522, 'M') + "-58BF25A77109";
  const MachineUnitIdentity identity{device, "saw"};
  const auto expected = profile(2.0F, 4.0F, 1.0F, 7);
  FakeBlobs blobs;
  MachineProfileStorage storage(blobs);
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::success),
                        static_cast<int>(storage.save(identity, expected)));
  MachineUnitProfile loaded{};
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::success),
                        static_cast<int>(storage.load(identity, loaded)));
  assert_profile(expected, loaded);
}

TEST_CASE("stored device and unit mismatches protect colliding keys",
          "[machine_profile_storage]") {
  FakeBlobs blobs;
  MachineProfileStorage storage(blobs);
  const auto stored = profile(1.0F, 2.0F, 1.0F, 7);
  const auto before = profile(3.0F, 5.0F, 2.0F, 9);
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::success),
                        static_cast<int>(storage.save(saw_id, stored)));
  auto &record = blobs.values.begin()->second;
  const auto valid_record = record;
  const std::size_t device_offset = 3;
  const std::size_t unit_offset = 1 + 2 + saw_id.device_uid.size() + 2;
  for (const auto offset : {device_offset, unit_offset}) {
    record = valid_record;
    record[offset] ^= 1;
    const auto collision = record;
    auto output = before;
    TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::error),
                          static_cast<int>(storage.load(saw_id, output)));
    assert_profile(before, output);
    TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::error),
                          static_cast<int>(storage.save(saw_id, before)));
    TEST_ASSERT_TRUE(record == collision);
  }
}

TEST_CASE("unsupported versions and malformed records preserve output",
          "[machine_profile_storage]") {
  FakeBlobs blobs;
  MachineProfileStorage storage(blobs);
  const auto stored = profile(1.0F, 2.0F, 1.0F, 7);
  const auto before = profile(3.0F, 5.0F, 2.0F, 9);
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::success),
                        static_cast<int>(storage.save(saw_id, stored)));
  auto &record = blobs.values.begin()->second;
  const auto valid_record = record;
  const std::size_t state_offset =
      1 + 2 + saw_id.device_uid.size() + 2 + saw_id.unit_id.size();
  for (int kind = 0; kind < 5; ++kind) {
    record = valid_record;
    switch (kind) {
    case 0:
      record[0] = 0;
      break;
    case 1:
      record[0] = 2;
      break;
    case 2:
      record.pop_back();
      break;
    case 3:
      record.push_back(0);
      break;
    default:
      record[state_offset] = 2;
      break;
    }
    const auto malformed = record;
    auto output = before;
    TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::error),
                          static_cast<int>(storage.load(saw_id, output)));
    assert_profile(before, output);
    TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::error),
                          static_cast<int>(storage.save(saw_id, before)));
    TEST_ASSERT_TRUE(record == malformed);
  }
}

TEST_CASE(
    "persistent approvals restore full identities without profile inference",
    "[machine_profile_storage]") {
  FakeBlobs blobs;
  MachineProfileStorage profiles(blobs);
  MachineUnitApprovalStorage approvals(blobs);
  const MachineUnitIdentity other_device{"MACHINE-112233445566", "saw"};
  const auto expected = profile(2.0F, 4.0F, 1.0F, 10);
  for (const auto identity : {saw_id, planer_id, other_device}) {
    TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::success),
                          static_cast<int>(profiles.save(identity, expected)));
  }
  {
    ControllerConfigurationService service(profiles, approvals);
    TEST_ASSERT_EQUAL_INT(
        static_cast<int>(ConfigurationResult::storage_error),
        static_cast<int>(service.approve_machine_unit(saw_id)));
    TEST_ASSERT_EQUAL_INT(
        static_cast<int>(ConfigurationResult::success),
        static_cast<int>(service.restore_machine_unit_approvals()));
    for (const auto identity : {saw_id, planer_id}) {
      TEST_ASSERT_EQUAL_INT(
          static_cast<int>(ConfigurationResult::success),
          static_cast<int>(service.approve_machine_unit(identity)));
    }
  }
  MachineUnitApprovalStorage recreated_approvals(blobs);
  ControllerConfigurationService restored(profiles, recreated_approvals);
  auto output = expected;
  TEST_ASSERT_EQUAL_INT(
      static_cast<int>(ConfigurationResult::storage_error),
      static_cast<int>(restored.load_machine_unit_profile(saw_id, output)));
  TEST_ASSERT_EQUAL_INT(
      static_cast<int>(ConfigurationResult::success),
      static_cast<int>(restored.restore_machine_unit_approvals()));
  const ApprovedMachineUnits registered{
      {std::string(saw_id.device_uid), "saw"},
      {std::string(planer_id.device_uid), "planer"}};
  TEST_ASSERT_TRUE(restored.approved_machine_units() == registered);
  TEST_ASSERT_EQUAL_INT(
      static_cast<int>(ConfigurationResult::success),
      static_cast<int>(restored.load_machine_unit_profile(saw_id, output)));
  assert_profile(expected, output);
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ConfigurationResult::not_approved),
                        static_cast<int>(restored.load_machine_unit_profile(
                            other_device, output)));
}

TEST_CASE("persistent revocation survives recreation and keeps other approvals",
          "[machine_profile_storage]") {
  FakeBlobs blobs;
  MachineProfileStorage profiles(blobs);
  MachineUnitApprovalStorage approvals(blobs);
  ControllerConfigurationService service(profiles, approvals);
  TEST_ASSERT_EQUAL_INT(
      static_cast<int>(ConfigurationResult::success),
      static_cast<int>(service.restore_machine_unit_approvals()));
  for (const auto identity : {saw_id, planer_id}) {
    TEST_ASSERT_EQUAL_INT(
        static_cast<int>(ConfigurationResult::success),
        static_cast<int>(service.approve_machine_unit(identity)));
  }
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ConfigurationResult::success),
                        static_cast<int>(service.revoke_machine_unit(saw_id)));
  ControllerConfigurationService restored(profiles, approvals);
  TEST_ASSERT_EQUAL_INT(
      static_cast<int>(ConfigurationResult::success),
      static_cast<int>(restored.restore_machine_unit_approvals()));
  const ApprovedMachineUnits expected{
      {std::string(planer_id.device_uid), "planer"}};
  TEST_ASSERT_TRUE(restored.approved_machine_units() == expected);
  MachineUnitProfile output{};
  TEST_ASSERT_EQUAL_INT(
      static_cast<int>(ConfigurationResult::not_approved),
      static_cast<int>(restored.load_machine_unit_profile(saw_id, output)));
  TEST_ASSERT_EQUAL_INT(
      static_cast<int>(ConfigurationResult::success),
      static_cast<int>(restored.revoke_machine_unit(planer_id)));
  ControllerConfigurationService empty(profiles, approvals);
  TEST_ASSERT_EQUAL_INT(
      static_cast<int>(ConfigurationResult::success),
      static_cast<int>(empty.restore_machine_unit_approvals()));
  TEST_ASSERT_TRUE(empty.approved_machine_units().empty());
}

TEST_CASE(
    "approval storage failures fail closed and expose nondurable revocation",
    "[machine_profile_storage]") {
  FakeBlobs blobs;
  MachineProfileStorage profiles(blobs);
  MachineUnitApprovalStorage approvals(blobs);
  ControllerConfigurationService service(profiles, approvals);
  MachineUnitProfile output{};
  blobs.fail_read = true;
  TEST_ASSERT_EQUAL_INT(
      static_cast<int>(ConfigurationResult::storage_error),
      static_cast<int>(service.restore_machine_unit_approvals()));
  TEST_ASSERT_TRUE(service.approved_machine_units().empty());
  TEST_ASSERT_EQUAL_INT(
      static_cast<int>(ConfigurationResult::storage_error),
      static_cast<int>(service.load_machine_unit_profile(saw_id, output)));
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ConfigurationResult::storage_error),
                        static_cast<int>(service.revoke_machine_unit(saw_id)));
  blobs.fail_read = false;
  TEST_ASSERT_EQUAL_INT(
      static_cast<int>(ConfigurationResult::success),
      static_cast<int>(service.restore_machine_unit_approvals()));
  blobs.fail_write = true;
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ConfigurationResult::storage_error),
                        static_cast<int>(service.approve_machine_unit(saw_id)));
  TEST_ASSERT_EQUAL_INT(
      static_cast<int>(ConfigurationResult::not_approved),
      static_cast<int>(service.load_machine_unit_profile(saw_id, output)));
  blobs.fail_write = false;
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ConfigurationResult::success),
                        static_cast<int>(service.approve_machine_unit(saw_id)));
  blobs.fail_write = true;
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ConfigurationResult::storage_error),
                        static_cast<int>(service.revoke_machine_unit(saw_id)));
  TEST_ASSERT_EQUAL_INT(
      static_cast<int>(ConfigurationResult::not_approved),
      static_cast<int>(service.load_machine_unit_profile(saw_id, output)));
  // Restore is startup-only: it must not undo a failed runtime revocation.
  TEST_ASSERT_EQUAL_INT(
      static_cast<int>(ConfigurationResult::success),
      static_cast<int>(service.restore_machine_unit_approvals()));
  TEST_ASSERT_TRUE(service.approved_machine_units().empty());
  ControllerConfigurationService rebooted(profiles, approvals);
  TEST_ASSERT_EQUAL_INT(
      static_cast<int>(ConfigurationResult::success),
      static_cast<int>(rebooted.restore_machine_unit_approvals()));
  const ApprovedMachineUnits old_approval{
      {std::string(saw_id.device_uid), "saw"}};
  TEST_ASSERT_TRUE(rebooted.approved_machine_units() == old_approval);
  blobs.fail_write = false;
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ConfigurationResult::success),
                        static_cast<int>(service.revoke_machine_unit(saw_id)));
  ControllerConfigurationService retried(profiles, approvals);
  TEST_ASSERT_EQUAL_INT(
      static_cast<int>(ConfigurationResult::success),
      static_cast<int>(retried.restore_machine_unit_approvals()));
  TEST_ASSERT_TRUE(retried.approved_machine_units().empty());
}

TEST_CASE(
    "indeterminate approval write denies runtime but can grant after reboot",
    "[machine_profile_storage]") {
  FakeBlobs blobs;
  MachineProfileStorage profiles(blobs);
  MachineUnitApprovalStorage approvals(blobs);
  const auto expected_profile = profile(2.0F, 4.0F, 1.0F, 10);
  TEST_ASSERT_EQUAL_INT(
      static_cast<int>(ProfileStorageResult::success),
      static_cast<int>(profiles.save(saw_id, expected_profile)));
  ControllerConfigurationService service(profiles, approvals);
  TEST_ASSERT_EQUAL_INT(
      static_cast<int>(ConfigurationResult::success),
      static_cast<int>(service.restore_machine_unit_approvals()));
  TEST_ASSERT_EQUAL_INT(
      static_cast<int>(ConfigurationResult::success),
      static_cast<int>(service.approve_machine_unit(planer_id)));
  blobs.fail_after_write = true;
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ConfigurationResult::storage_error),
                        static_cast<int>(service.approve_machine_unit(saw_id)));
  const ApprovedMachineUnits runtime_units{
      {std::string(planer_id.device_uid), "planer"}};
  TEST_ASSERT_TRUE(service.approved_machine_units() == runtime_units);
  auto output = expected_profile;
  TEST_ASSERT_EQUAL_INT(
      static_cast<int>(ConfigurationResult::not_approved),
      static_cast<int>(service.load_machine_unit_profile(saw_id, output)));
  assert_profile(expected_profile, output);
  TEST_ASSERT_EQUAL_INT(
      static_cast<int>(ConfigurationResult::success),
      static_cast<int>(service.restore_machine_unit_approvals()));
  TEST_ASSERT_TRUE(service.approved_machine_units() == runtime_units);

  MachineUnitApprovalStorage restored_approvals(blobs);
  ControllerConfigurationService rebooted(profiles, restored_approvals);
  TEST_ASSERT_EQUAL_INT(
      static_cast<int>(ConfigurationResult::success),
      static_cast<int>(rebooted.restore_machine_unit_approvals()));
  const ApprovedMachineUnits persisted_units{
      {std::string(planer_id.device_uid), "planer"},
      {std::string(saw_id.device_uid), "saw"}};
  TEST_ASSERT_TRUE(rebooted.approved_machine_units() == persisted_units);
  TEST_ASSERT_EQUAL_INT(
      static_cast<int>(ConfigurationResult::success),
      static_cast<int>(rebooted.load_machine_unit_profile(saw_id, output)));
  assert_profile(expected_profile, output);

  blobs.fail_after_write = false;
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ConfigurationResult::success),
                        static_cast<int>(service.revoke_machine_unit(saw_id)));
  ControllerConfigurationService reconciled(profiles, approvals);
  TEST_ASSERT_EQUAL_INT(
      static_cast<int>(ConfigurationResult::success),
      static_cast<int>(reconciled.restore_machine_unit_approvals()));
  TEST_ASSERT_TRUE(reconciled.approved_machine_units() == runtime_units);
}

TEST_CASE("malformed approval registries never restore partial approvals",
          "[machine_profile_storage]") {
  FakeBlobs blobs;
  MachineProfileStorage profiles(blobs);
  MachineUnitApprovalStorage approvals(blobs);
  const ApprovedMachineUnits expected{{std::string(saw_id.device_uid), "saw"}};
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::success),
                        static_cast<int>(approvals.save(expected)));
  auto &record = blobs.values.at("unit_approvals");
  const auto valid_record = record;
  for (int kind = 0; kind < 6; ++kind) {
    record = valid_record;
    switch (kind) {
    case 0:
      record[0] = 2;
      break;
    case 1:
      record.pop_back();
      break;
    case 2:
      record.push_back(0);
      break;
    case 3:
      record[5] = 'm';
      break;
    case 4:
      record[1] = 2;
      record.insert(record.end(), valid_record.begin() + 3, valid_record.end());
      break;
    default:
      record[3] = 255;
      record[4] = 255;
      break;
    }
    auto output = expected;
    TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::error),
                          static_cast<int>(approvals.load(output)));
    TEST_ASSERT_TRUE(output == expected);
    ControllerConfigurationService service(profiles, approvals);
    TEST_ASSERT_EQUAL_INT(
        static_cast<int>(ConfigurationResult::storage_error),
        static_cast<int>(service.restore_machine_unit_approvals()));
    TEST_ASSERT_TRUE(service.approved_machine_units().empty());
    TEST_ASSERT_EQUAL_INT(
        static_cast<int>(ConfigurationResult::storage_error),
        static_cast<int>(service.approve_machine_unit(saw_id)));
  }
}

TEST_CASE("approval registry rejects invalid identities without overwriting",
          "[machine_profile_storage]") {
  FakeBlobs blobs;
  MachineUnitApprovalStorage approvals(blobs);
  const ApprovedMachineUnits original{{std::string(saw_id.device_uid), "saw"}};
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::success),
                        static_cast<int>(approvals.save(original)));
  const auto saved = blobs.values;
  const std::string too_long(65536, 'u');
  for (const auto &invalid :
       {ApprovedMachineUnits{{"bad-device", "saw"}},
        ApprovedMachineUnits{{std::string(saw_id.device_uid), ""}},
        ApprovedMachineUnits{{std::string(saw_id.device_uid), too_long}}}) {
    TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::error),
                          static_cast<int>(approvals.save(invalid)));
    TEST_ASSERT_TRUE(blobs.values == saved);
  }
  MachineProfileStorage profiles(blobs);
  ControllerConfigurationService service(profiles, approvals);
  TEST_ASSERT_EQUAL_INT(
      static_cast<int>(ConfigurationResult::success),
      static_cast<int>(service.restore_machine_unit_approvals()));
  TEST_ASSERT_EQUAL_INT(
      static_cast<int>(ConfigurationResult::invalid_argument),
      static_cast<int>(service.approve_machine_unit({"bad", "saw"})));
  TEST_ASSERT_EQUAL_INT(
      static_cast<int>(ConfigurationResult::invalid_argument),
      static_cast<int>(service.revoke_machine_unit({saw_id.device_uid, ""})));
  TEST_ASSERT_TRUE(blobs.values == saved);
}
