#include <algorithm>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "nvs.h"
#include "open_extraction/esp_machine_profile_storage/esp_machine_profile_storage.hpp"
#include "unity.h"

namespace {

using open_extraction::esp_machine_profile_storage::EspNvsProfileBlobStore;
using open_extraction::machine_profile_storage::ProfileStorageResult;

struct FakeNvs {
  bool namespace_exists{};
  esp_err_t open_result{ESP_OK};
  esp_err_t set_result{ESP_OK};
  esp_err_t commit_result{ESP_OK};
  int fail_get_call{};
  int get_calls{};
  int set_calls{};
  int commit_calls{};
  int close_calls{};
  std::string partition;
  std::string name_space;
  std::string pending_key;
  std::vector<std::uint8_t> pending_value;
  std::map<std::string, std::vector<std::uint8_t>> values;
};

FakeNvs *active;
} // namespace

extern "C" esp_err_t nvs_open_from_partition(const char *partition,
                                             const char *name_space,
                                             nvs_open_mode_t mode,
                                             nvs_handle_t *handle) {
  active->partition = partition;
  active->name_space = name_space;
  if (active->open_result != ESP_OK) {
    return active->open_result;
  }
  if (mode == NVS_READONLY && !active->namespace_exists) {
    return ESP_ERR_NVS_NOT_FOUND;
  }
  active->namespace_exists = true;
  *handle = 1;
  return ESP_OK;
}

extern "C" esp_err_t nvs_get_blob(nvs_handle_t, const char *key, void *data,
                                  std::size_t *size) {
  if (++active->get_calls == active->fail_get_call) {
    return ESP_FAIL;
  }
  const auto found = active->values.find(key);
  if (found == active->values.end()) {
    return ESP_ERR_NVS_NOT_FOUND;
  }
  if (data != nullptr) {
    if (*size < found->second.size()) {
      return ESP_ERR_NVS_INVALID_LENGTH;
    }
    std::copy(found->second.begin(), found->second.end(),
              static_cast<std::uint8_t *>(data));
  }
  *size = found->second.size();
  return ESP_OK;
}

extern "C" esp_err_t nvs_set_blob(nvs_handle_t, const char *key,
                                  const void *data, std::size_t size) {
  ++active->set_calls;
  if (active->set_result != ESP_OK) {
    return active->set_result;
  }
  active->pending_key = key;
  const auto *bytes = static_cast<const std::uint8_t *>(data);
  active->pending_value.assign(bytes, bytes + size);
  return ESP_OK;
}

extern "C" esp_err_t nvs_commit(nvs_handle_t) {
  ++active->commit_calls;
  if (active->commit_result != ESP_OK) {
    return active->commit_result;
  }
  active->values[active->pending_key] = active->pending_value;
  return ESP_OK;
}

extern "C" void nvs_close(nvs_handle_t) { ++active->close_calls; }

namespace {

void assert_bytes(const std::vector<std::uint8_t> &expected,
                  const std::vector<std::uint8_t> &actual) {
  TEST_ASSERT_EQUAL_size_t(expected.size(), actual.size());
  TEST_ASSERT_EQUAL_UINT8_ARRAY(expected.data(), actual.data(),
                                expected.size());
}

} // namespace

TEST_CASE("NVS blob store commits and reads after store recreation",
          "[esp_machine_profile_storage]") {
  FakeNvs nvs;
  active = &nvs;
  const std::vector<std::uint8_t> expected{1, 2, 3, 4};
  {
    EspNvsProfileBlobStore before("profile_partition", "profiles");
    TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::success),
                          static_cast<int>(before.write("unit", expected)));
  }
  EspNvsProfileBlobStore after("profile_partition", "profiles");
  std::vector<std::uint8_t> loaded{9};
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::success),
                        static_cast<int>(after.read("unit", loaded)));
  assert_bytes(expected, loaded);
  TEST_ASSERT_EQUAL_STRING("profile_partition", nvs.partition.c_str());
  TEST_ASSERT_EQUAL_STRING("profiles", nvs.name_space.c_str());
  TEST_ASSERT_EQUAL_INT(1, nvs.commit_calls);
  TEST_ASSERT_EQUAL_INT(2, nvs.close_calls);
}

TEST_CASE(
    "NVS blob store reports missing namespace and key without output change",
    "[esp_machine_profile_storage]") {
  FakeNvs nvs;
  active = &nvs;
  EspNvsProfileBlobStore store("partition", "profiles");
  const std::vector<std::uint8_t> original{7, 8};
  auto output = original;
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::not_found),
                        static_cast<int>(store.read("missing", output)));
  TEST_ASSERT_EQUAL_INT(0, nvs.close_calls);
  assert_bytes(original, output);
  nvs.namespace_exists = true;
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::not_found),
                        static_cast<int>(store.read("missing", output)));
  TEST_ASSERT_EQUAL_INT(1, nvs.close_calls);
  assert_bytes(original, output);
}

TEST_CASE("NVS blob store propagates open and both read failures",
          "[esp_machine_profile_storage]") {
  FakeNvs nvs;
  nvs.namespace_exists = true;
  nvs.values["unit"] = {1, 2, 3};
  active = &nvs;
  EspNvsProfileBlobStore store("partition", "profiles");
  const std::vector<std::uint8_t> original{7, 8};
  auto output = original;
  nvs.open_result = ESP_FAIL;
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::error),
                        static_cast<int>(store.read("unit", output)));
  TEST_ASSERT_EQUAL_INT(0, nvs.close_calls);
  assert_bytes(original, output);
  nvs.open_result = ESP_OK;
  nvs.fail_get_call = 1;
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::error),
                        static_cast<int>(store.read("unit", output)));
  assert_bytes(original, output);
  nvs.get_calls = 0;
  nvs.fail_get_call = 2;
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::error),
                        static_cast<int>(store.read("unit", output)));
  TEST_ASSERT_EQUAL_INT(2, nvs.close_calls);
  assert_bytes(original, output);
}

TEST_CASE("NVS blob store does not commit after failed set",
          "[esp_machine_profile_storage]") {
  FakeNvs nvs;
  nvs.set_result = ESP_FAIL;
  active = &nvs;
  EspNvsProfileBlobStore store("partition", "profiles");
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::error),
                        static_cast<int>(store.write("unit", {1, 2})));
  TEST_ASSERT_EQUAL_INT(1, nvs.set_calls);
  TEST_ASSERT_EQUAL_INT(0, nvs.commit_calls);
  TEST_ASSERT_EQUAL_INT(1, nvs.close_calls);
}

TEST_CASE("NVS blob store propagates write open failure",
          "[esp_machine_profile_storage]") {
  FakeNvs nvs;
  nvs.open_result = ESP_FAIL;
  active = &nvs;
  EspNvsProfileBlobStore store("partition", "profiles");
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::error),
                        static_cast<int>(store.write("unit", {1, 2})));
  TEST_ASSERT_EQUAL_INT(0, nvs.set_calls);
  TEST_ASSERT_EQUAL_INT(0, nvs.commit_calls);
  TEST_ASSERT_EQUAL_INT(0, nvs.close_calls);
}

TEST_CASE("NVS blob store propagates commit failure and closes handle",
          "[esp_machine_profile_storage]") {
  FakeNvs nvs;
  nvs.commit_result = ESP_FAIL;
  active = &nvs;
  EspNvsProfileBlobStore store("partition", "profiles");
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::error),
                        static_cast<int>(store.write("unit", {1, 2})));
  TEST_ASSERT_EQUAL_INT(1, nvs.set_calls);
  TEST_ASSERT_EQUAL_INT(1, nvs.commit_calls);
  TEST_ASSERT_EQUAL_INT(1, nvs.close_calls);
}
