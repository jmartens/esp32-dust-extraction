#include <chrono>
#include <map>
#include <string>
#include <vector>

#include "open_extraction/machine_profile_storage/machine_profile_storage.hpp"
#include "unity.h"

namespace {
using namespace open_extraction;
using controller_configuration_service::MachineUnitIdentity;
using controller_configuration_service::MachineUnitProfile;
using machine_profile_storage::MachineProfileStorage;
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
    return ProfileStorageResult::success;
  }
  bool fail_read{};
  bool fail_write{};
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
