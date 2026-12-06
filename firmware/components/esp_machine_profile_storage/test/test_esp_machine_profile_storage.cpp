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

// Host integration test of the actual approval-test application callbacks.
#include "esp_console.h"
#include "esp_system.h"
#include "nvs_flash.h"
#include "open_extraction/controller_configuration_service/controller_configuration_service.hpp"
#include "open_extraction/machine_profile_storage/machine_profile_storage.hpp"

#include <cstdarg>
#include <cstdio>
#if defined(_WIN32)
#include <io.h>
#define HOST_DUP _dup
#define HOST_DUP2 _dup2
#define HOST_CLOSE _close
#define HOST_FILENO _fileno
#else
#include <unistd.h>
#define HOST_DUP dup
#define HOST_DUP2 dup2
#define HOST_CLOSE close
#define HOST_FILENO fileno
#endif

extern "C" void app_main();

namespace {
struct FakeConsole {
  esp_err_t init_result{ESP_OK};
  std::vector<std::string> initialized_partitions;
  int default_init_calls{};
  int erase_calls{};
  int new_repl_calls{};
  int help_calls{};
  int start_calls{};
  int restart_calls{};
  std::string prompt;
  std::vector<std::string> logs;
  std::map<std::string, int (*)(int, char **)> commands;
  esp_console_repl_t repl{};
};

FakeConsole console;
using open_extraction::controller_configuration_service::ConfigurationResult;
using open_extraction::controller_configuration_service::
    ControllerConfigurationService;
using open_extraction::controller_configuration_service::MachineUnitIdentity;
using open_extraction::controller_configuration_service::MachineUnitProfile;
using open_extraction::machine_profile_storage::MachineProfileStorage;
using open_extraction::machine_profile_storage::MachineUnitApprovalStorage;
constexpr MachineUnitIdentity fixture{"MACHINE-000000000001", "test-unit"};

int invoke_fixture(const char *name, int argc = 1) {
  const auto found = console.commands.find(name);
  if (found == console.commands.end()) {
    return -1;
  }
  char command[] = "fixture";
  char argument[] = "unexpected";
  char other_argument[] = "other";
  char *args[]{command, argument, other_argument};
  return found->second(argc, args);
}

std::string status_output() {
  std::fflush(stdout);
  FILE *capture = std::tmpfile();
  if (!capture) {
    return {};
  }
  const int original = HOST_DUP(HOST_FILENO(stdout));
  if (original < 0 ||
      HOST_DUP2(HOST_FILENO(capture), HOST_FILENO(stdout)) < 0) {
    if (original >= 0) {
      HOST_CLOSE(original);
    }
    std::fclose(capture);
    return {};
  }
  const int result = invoke_fixture("fixture-status");
  std::fflush(stdout);
  const int restored = HOST_DUP2(original, HOST_FILENO(stdout));
  HOST_CLOSE(original);
  std::rewind(capture);
  std::string output;
  for (int c = std::fgetc(capture); c != EOF; c = std::fgetc(capture)) {
    output.push_back(static_cast<char>(c));
  }
  std::fclose(capture);
  return result == 0 && restored >= 0 ? output : std::string{};
}
} // namespace

void host_log(const char *, const char *format, ...) {
  char message[256];
  std::va_list args;
  va_start(args, format);
  std::vsnprintf(message, sizeof(message), format, args);
  va_end(args);
  console.logs.emplace_back(message);
}

extern "C" esp_err_t nvs_flash_init_partition(const char *partition) {
  console.initialized_partitions.emplace_back(partition);
  return console.init_result;
}

extern "C" esp_err_t nvs_flash_init() {
  ++console.default_init_calls;
  return ESP_OK;
}

extern "C" esp_err_t nvs_flash_erase_partition(const char *) {
  ++console.erase_calls;
  return ESP_OK;
}

extern "C" esp_err_t nvs_flash_erase() {
  ++console.erase_calls;
  return ESP_OK;
}

extern "C" const char *esp_err_to_name(esp_err_t) { return "host error"; }

extern "C" esp_err_t
esp_console_new_repl_stdio(const esp_console_repl_config_t *config,
                           esp_console_repl_t **repl) {
  ++console.new_repl_calls;
  console.prompt = config->prompt;
  *repl = &console.repl;
  return ESP_OK;
}

extern "C" esp_err_t esp_console_register_help_command() {
  ++console.help_calls;
  return ESP_OK;
}

extern "C" esp_err_t esp_console_cmd_register(const esp_console_cmd_t *cmd) {
  if (!cmd->func || cmd->func_w_context || cmd->context) {
    return ESP_FAIL;
  }
  return console.commands.emplace(cmd->command, cmd->func).second ? ESP_OK
                                                                  : ESP_FAIL;
}

extern "C" esp_err_t esp_console_start_repl(esp_console_repl_t *repl) {
  if (repl != &console.repl) {
    return ESP_FAIL;
  }
  ++console.start_calls;
  return ESP_OK;
}

extern "C" void esp_restart() { ++console.restart_calls; }

TEST_CASE("Approval console persists only explicit fixture approval",
          "[approval_test]") {
  FakeNvs nvs;
  active = &nvs;
  console = {};

  // Initialization and restore failures must not start a console or erase.
  console.init_result = ESP_FAIL;
  app_main();
  TEST_ASSERT_EQUAL_size_t(1, console.initialized_partitions.size());
  TEST_ASSERT_EQUAL_STRING("oe_test_nvs",
                           console.initialized_partitions[0].c_str());
  TEST_ASSERT_EQUAL_INT(0, console.default_init_calls);
  TEST_ASSERT_EQUAL_INT(0, console.erase_calls);
  TEST_ASSERT_EQUAL_INT(0, console.new_repl_calls);
  TEST_ASSERT_EQUAL_INT(0, console.start_calls);
  TEST_ASSERT_TRUE(console.commands.empty());
  TEST_ASSERT_TRUE(nvs.partition.empty());
  TEST_ASSERT_EQUAL_INT(0, nvs.set_calls);
  TEST_ASSERT_EQUAL_INT(0, nvs.commit_calls);

  console.init_result = ESP_OK;
  nvs.open_result = ESP_FAIL;
  app_main();
  TEST_ASSERT_EQUAL_INT(0, console.new_repl_calls);
  TEST_ASSERT_EQUAL_INT(0, console.help_calls);
  TEST_ASSERT_EQUAL_INT(0, console.start_calls);
  TEST_ASSERT_TRUE(console.commands.empty());
  TEST_ASSERT_EQUAL_INT(0, console.erase_calls);
  TEST_ASSERT_EQUAL_INT(0, nvs.set_calls);
  TEST_ASSERT_EQUAL_INT(0, nvs.commit_calls);

  nvs.open_result = ESP_OK;
  app_main();
  TEST_ASSERT_EQUAL_size_t(3, console.initialized_partitions.size());
  for (const auto &partition : console.initialized_partitions) {
    TEST_ASSERT_EQUAL_STRING("oe_test_nvs", partition.c_str());
  }
  TEST_ASSERT_EQUAL_INT(0, console.default_init_calls);
  TEST_ASSERT_EQUAL_INT(0, console.erase_calls);
  TEST_ASSERT_EQUAL_INT(1, console.new_repl_calls);
  TEST_ASSERT_EQUAL_INT(1, console.help_calls);
  TEST_ASSERT_EQUAL_INT(1, console.start_calls);
  TEST_ASSERT_EQUAL_STRING("approval-test>", console.prompt.c_str());
  TEST_ASSERT_EQUAL_size_t(5, console.commands.size());
  for (const char *name : {"fixture-status", "fixture-save", "fixture-approve",
                           "fixture-revoke", "fixture-restart"}) {
    TEST_ASSERT_TRUE(console.commands.count(name) == 1);
  }
  TEST_ASSERT_EQUAL_STRING("oe_test_nvs", nvs.partition.c_str());
  TEST_ASSERT_EQUAL_STRING("fixture", nvs.name_space.c_str());
  TEST_ASSERT_FALSE(nvs.namespace_exists);
  TEST_ASSERT_TRUE(nvs.values.empty());
  TEST_ASSERT_EQUAL_INT(0, nvs.set_calls);
  TEST_ASSERT_EQUAL_INT(0, nvs.commit_calls);

  // A fresh stack reads the same backing NVS, not the app's static service.
  {
    EspNvsProfileBlobStore blobs("oe_test_nvs", "fixture");
    MachineProfileStorage profiles(blobs);
    MachineUnitApprovalStorage approvals(blobs);
    ControllerConfigurationService service(profiles, approvals);
    TEST_ASSERT_EQUAL_INT(
        static_cast<int>(ConfigurationResult::success),
        static_cast<int>(service.restore_machine_unit_approvals()));
    TEST_ASSERT_TRUE(service.approved_machine_units().empty());
    MachineUnitProfile loaded{};
    TEST_ASSERT_EQUAL_INT(
        static_cast<int>(ConfigurationResult::not_approved),
        static_cast<int>(service.load_machine_unit_profile(fixture, loaded)));
  }
  TEST_ASSERT_TRUE(status_output().find(
                       "approved=no registry_size=0 profile=not_approved") !=
                   std::string::npos);
  for (const char *name : {"fixture-status", "fixture-save", "fixture-approve",
                           "fixture-revoke", "fixture-restart"}) {
    for (const int argc : {0, 2, 3}) {
      TEST_ASSERT_EQUAL_INT(1, invoke_fixture(name, argc));
    }
  }
  TEST_ASSERT_TRUE(nvs.values.empty());
  TEST_ASSERT_FALSE(nvs.namespace_exists);
  TEST_ASSERT_EQUAL_INT(0, nvs.set_calls);
  TEST_ASSERT_EQUAL_INT(0, nvs.commit_calls);
  TEST_ASSERT_EQUAL_INT(0, console.restart_calls);
  TEST_ASSERT_TRUE(status_output().find(
                       "approved=no registry_size=0 profile=not_approved") !=
                   std::string::npos);
  TEST_ASSERT_EQUAL_INT(0, invoke_fixture("fixture-save"));
  TEST_ASSERT_EQUAL_INT(1, nvs.set_calls);
  TEST_ASSERT_EQUAL_INT(1, nvs.commit_calls);
  TEST_ASSERT_EQUAL_size_t(1, nvs.values.size());
  TEST_ASSERT_TRUE(nvs.values.count("unit_approvals") == 0);
  TEST_ASSERT_TRUE(status_output().find(
                       "approved=no registry_size=0 profile=not_approved") !=
                   std::string::npos);
  {
    EspNvsProfileBlobStore blobs("oe_test_nvs", "fixture");
    MachineProfileStorage profiles(blobs);
    MachineUnitApprovalStorage approvals(blobs);
    ControllerConfigurationService service(profiles, approvals);
    TEST_ASSERT_EQUAL_INT(
        static_cast<int>(ConfigurationResult::success),
        static_cast<int>(service.restore_machine_unit_approvals()));
    TEST_ASSERT_TRUE(service.approved_machine_units().empty());
    MachineUnitProfile loaded{};
    TEST_ASSERT_EQUAL_INT(
        static_cast<int>(ConfigurationResult::not_approved),
        static_cast<int>(service.load_machine_unit_profile(fixture, loaded)));
  }

  TEST_ASSERT_EQUAL_INT(0, invoke_fixture("fixture-approve"));
  TEST_ASSERT_EQUAL_INT(2, nvs.set_calls);
  TEST_ASSERT_EQUAL_INT(2, nvs.commit_calls);
  TEST_ASSERT_EQUAL_size_t(2, nvs.values.size());
  TEST_ASSERT_TRUE(nvs.values.count("unit_approvals") == 1);
  {
    EspNvsProfileBlobStore blobs("oe_test_nvs", "fixture");
    MachineProfileStorage profiles(blobs);
    MachineUnitApprovalStorage approvals(blobs);
    ControllerConfigurationService service(profiles, approvals);
    TEST_ASSERT_EQUAL_INT(
        static_cast<int>(ConfigurationResult::success),
        static_cast<int>(service.restore_machine_unit_approvals()));
    TEST_ASSERT_EQUAL_size_t(1, service.approved_machine_units().size());
    TEST_ASSERT_TRUE(service.approved_machine_units().contains(
        {"MACHINE-000000000001", "test-unit"}));
    MachineUnitProfile loaded{};
    TEST_ASSERT_EQUAL_INT(
        static_cast<int>(ConfigurationResult::success),
        static_cast<int>(service.load_machine_unit_profile(fixture, loaded)));
    TEST_ASSERT_FALSE(loaded.calibration.calibrated);
    TEST_ASSERT_EQUAL_FLOAT(1.0F, loaded.calibration.factor);
    TEST_ASSERT_EQUAL_FLOAT(2.0F, loaded.threshold.start_threshold_amps);
    TEST_ASSERT_EQUAL_FLOAT(1.0F, loaded.threshold.stop_threshold_amps);
    TEST_ASSERT_TRUE(loaded.threshold.debounce_duration.has_value());
    TEST_ASSERT_EQUAL_INT64(100, loaded.threshold.debounce_duration->count());
  }
  const auto approved_status = status_output();
  TEST_ASSERT_TRUE(
      approved_status.find(
          "fixture=MACHINE-000000000001/test-unit approved=yes registry_size=1 "
          "profile=success") != std::string::npos);
  TEST_ASSERT_TRUE(
      approved_status.find(
          "synthetic profile: calibrated=no factor=1.0 start=2.0A stop=1.0A "
          "debounce=100ms") != std::string::npos);

  // Every registered callback rejects extra arguments without modifying NVS
  // or triggering a restart. Check live authorization as well as storage.
  const auto before_rejection = nvs.values;
  for (const char *name : {"fixture-status", "fixture-save", "fixture-approve",
                           "fixture-revoke", "fixture-restart"}) {
    for (const int argc : {0, 2, 3}) {
      TEST_ASSERT_EQUAL_INT(1, invoke_fixture(name, argc));
    }
  }
  TEST_ASSERT_TRUE(before_rejection == nvs.values);
  TEST_ASSERT_EQUAL_INT(2, nvs.set_calls);
  TEST_ASSERT_EQUAL_INT(2, nvs.commit_calls);
  TEST_ASSERT_EQUAL_INT(0, console.restart_calls);
  TEST_ASSERT_TRUE(
      status_output().find("approved=yes registry_size=1 profile=success") !=
      std::string::npos);

  TEST_ASSERT_EQUAL_INT(0, invoke_fixture("fixture-revoke"));
  TEST_ASSERT_EQUAL_INT(3, nvs.set_calls);
  TEST_ASSERT_EQUAL_INT(3, nvs.commit_calls);
  TEST_ASSERT_TRUE(status_output().find(
                       "approved=no registry_size=0 profile=not_approved") !=
                   std::string::npos);
  {
    EspNvsProfileBlobStore blobs("oe_test_nvs", "fixture");
    MachineProfileStorage profiles(blobs);
    MachineUnitApprovalStorage approvals(blobs);
    ControllerConfigurationService service(profiles, approvals);
    TEST_ASSERT_EQUAL_INT(
        static_cast<int>(ConfigurationResult::success),
        static_cast<int>(service.restore_machine_unit_approvals()));
    TEST_ASSERT_TRUE(service.approved_machine_units().empty());
    MachineUnitProfile loaded{};
    TEST_ASSERT_EQUAL_INT(
        static_cast<int>(ConfigurationResult::not_approved),
        static_cast<int>(service.load_machine_unit_profile(fixture, loaded)));
    TEST_ASSERT_EQUAL_INT(static_cast<int>(ProfileStorageResult::success),
                          static_cast<int>(profiles.load(fixture, loaded)));
    TEST_ASSERT_EQUAL_FLOAT(2.0F, loaded.threshold.start_threshold_amps);
  }

  // This fake fails before applying the commit: approval remains denied
  // locally and the previously committed registry stays unchanged.
  const auto revoked_values = nvs.values;
  nvs.commit_result = ESP_FAIL;
  console.logs.clear();
  TEST_ASSERT_EQUAL_INT(1, invoke_fixture("fixture-approve"));
  TEST_ASSERT_EQUAL_INT(4, nvs.set_calls);
  TEST_ASSERT_EQUAL_INT(4, nvs.commit_calls);
  TEST_ASSERT_TRUE(revoked_values == nvs.values);
  TEST_ASSERT_EQUAL_size_t(2, console.logs.size());
  TEST_ASSERT_EQUAL_STRING(
      "approval write unconfirmed; may appear after restart; retry approval or "
      "revoke to reconcile intent",
      console.logs[0].c_str());
  TEST_ASSERT_EQUAL_STRING("operation failed: storage_error",
                           console.logs[1].c_str());
  TEST_ASSERT_TRUE(status_output().find(
                       "approved=no registry_size=0 profile=not_approved") !=
                   std::string::npos);
  {
    EspNvsProfileBlobStore blobs("oe_test_nvs", "fixture");
    MachineProfileStorage profiles(blobs);
    MachineUnitApprovalStorage approvals(blobs);
    ControllerConfigurationService service(profiles, approvals);
    TEST_ASSERT_EQUAL_INT(
        static_cast<int>(ConfigurationResult::success),
        static_cast<int>(service.restore_machine_unit_approvals()));
    TEST_ASSERT_TRUE(service.approved_machine_units().empty());
    MachineUnitProfile loaded{};
    TEST_ASSERT_EQUAL_INT(
        static_cast<int>(ConfigurationResult::not_approved),
        static_cast<int>(service.load_machine_unit_profile(fixture, loaded)));
  }

  nvs.commit_result = ESP_OK;
  TEST_ASSERT_EQUAL_INT(0, invoke_fixture("fixture-approve"));
  TEST_ASSERT_EQUAL_INT(5, nvs.set_calls);
  TEST_ASSERT_EQUAL_INT(5, nvs.commit_calls);
  const auto approved_values = nvs.values;
  TEST_ASSERT_TRUE(approved_values != revoked_values);
  TEST_ASSERT_TRUE(
      status_output().find("approved=yes registry_size=1 profile=success") !=
      std::string::npos);

  // A failed revoke blocks the live service but the prior committed
  // approval can reappear when a new service restores it.
  nvs.commit_result = ESP_FAIL;
  console.logs.clear();
  TEST_ASSERT_EQUAL_INT(1, invoke_fixture("fixture-revoke"));
  TEST_ASSERT_EQUAL_INT(6, nvs.set_calls);
  TEST_ASSERT_EQUAL_INT(6, nvs.commit_calls);
  TEST_ASSERT_TRUE(approved_values == nvs.values);
  TEST_ASSERT_EQUAL_size_t(2, console.logs.size());
  TEST_ASSERT_EQUAL_STRING(
      "revocation blocked locally but may reappear after restart",
      console.logs[0].c_str());
  TEST_ASSERT_EQUAL_STRING("operation failed: storage_error",
                           console.logs[1].c_str());
  TEST_ASSERT_TRUE(status_output().find(
                       "approved=no registry_size=0 profile=not_approved") !=
                   std::string::npos);
  {
    EspNvsProfileBlobStore blobs("oe_test_nvs", "fixture");
    MachineProfileStorage profiles(blobs);
    MachineUnitApprovalStorage approvals(blobs);
    ControllerConfigurationService service(profiles, approvals);
    TEST_ASSERT_EQUAL_INT(
        static_cast<int>(ConfigurationResult::success),
        static_cast<int>(service.restore_machine_unit_approvals()));
    TEST_ASSERT_EQUAL_size_t(1, service.approved_machine_units().size());
    TEST_ASSERT_TRUE(service.approved_machine_units().contains(
        {"MACHINE-000000000001", "test-unit"}));
    MachineUnitProfile loaded{};
    TEST_ASSERT_EQUAL_INT(
        static_cast<int>(ConfigurationResult::success),
        static_cast<int>(service.load_machine_unit_profile(fixture, loaded)));
    TEST_ASSERT_EQUAL_FLOAT(2.0F, loaded.threshold.start_threshold_amps);
  }

  nvs.commit_result = ESP_OK;
  TEST_ASSERT_EQUAL_INT(0, invoke_fixture("fixture-revoke"));
  TEST_ASSERT_EQUAL_INT(7, nvs.set_calls);
  TEST_ASSERT_EQUAL_INT(7, nvs.commit_calls);
  TEST_ASSERT_TRUE(revoked_values == nvs.values);
  {
    EspNvsProfileBlobStore blobs("oe_test_nvs", "fixture");
    MachineProfileStorage profiles(blobs);
    MachineUnitApprovalStorage approvals(blobs);
    ControllerConfigurationService service(profiles, approvals);
    TEST_ASSERT_EQUAL_INT(
        static_cast<int>(ConfigurationResult::success),
        static_cast<int>(service.restore_machine_unit_approvals()));
    TEST_ASSERT_TRUE(service.approved_machine_units().empty());
    MachineUnitProfile loaded{};
    TEST_ASSERT_EQUAL_INT(
        static_cast<int>(ConfigurationResult::not_approved),
        static_cast<int>(service.load_machine_unit_profile(fixture, loaded)));
  }
  TEST_ASSERT_EQUAL_INT(0, console.erase_calls);
  TEST_ASSERT_EQUAL_INT(0, invoke_fixture("fixture-restart"));
  TEST_ASSERT_EQUAL_INT(1, console.restart_calls);
}
