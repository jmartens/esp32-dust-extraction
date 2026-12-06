#include <chrono>
#include <cstdio>

#include "esp_console.h"
#include "esp_log.h"
#include "esp_system.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

#include "open_extraction/controller_configuration_service/controller_configuration_service.hpp"
#include "open_extraction/esp_machine_profile_storage/esp_machine_profile_storage.hpp"
#include "open_extraction/machine_profile_storage/machine_profile_storage.hpp"

namespace {

using namespace open_extraction;
using controller_configuration_service::ConfigurationResult;
using controller_configuration_service::ControllerConfigurationService;
using controller_configuration_service::MachineUnitProfile;

constexpr const char *kTag = "approval_test";
constexpr const char *kPartition = "oe_test_nvs";
constexpr const char *kNamespace = "fixture";
constexpr controller_configuration_service::MachineUnitIdentity kFixture{
    "MACHINE-000000000001", "test-unit"};
const MachineUnitProfile kProfile{{false, 1.0F},
                                  {2.0F, 1.0F, std::chrono::milliseconds{100}}};

ControllerConfigurationService *service{};

const char *result_name(ConfigurationResult result) {
  switch (result) {
  case ConfigurationResult::success:
    return "success";
  case ConfigurationResult::not_found:
    return "not_found";
  case ConfigurationResult::invalid_argument:
    return "invalid_argument";
  case ConfigurationResult::invalid_profile:
    return "invalid_profile";
  case ConfigurationResult::storage_error:
    return "storage_error";
  case ConfigurationResult::not_approved:
    return "not_approved";
  }
  return "unknown";
}

bool no_arguments(int argc) {
  if (argc != 1) {
    ESP_LOGE(kTag, "fixture commands take no arguments");
    return false;
  }
  return true;
}

int report(ConfigurationResult result) {
  if (result != ConfigurationResult::success) {
    ESP_LOGE(kTag, "operation failed: %s", result_name(result));
    return 1;
  }
  std::puts("success (test partition only)");
  return 0;
}

int fixture_status(int argc, char **) {
  if (!no_arguments(argc)) {
    return 1;
  }
  const auto &units = service->approved_machine_units();
  const bool approved = units.contains(
      {std::string(kFixture.device_uid), std::string(kFixture.unit_id)});
  MachineUnitProfile profile{};
  const auto result = service->load_machine_unit_profile(kFixture, profile);
  std::printf("fixture=MACHINE-000000000001/test-unit approved=%s "
              "registry_size=%u profile=%s\n",
              approved ? "yes" : "no", static_cast<unsigned>(units.size()),
              result_name(result));
  if (result == ConfigurationResult::success) {
    std::printf(
        "synthetic profile: calibrated=%s factor=%.1f "
        "start=%.1fA stop=%.1fA debounce=%lldms\n",
        profile.calibration.calibrated ? "yes" : "no",
        static_cast<double>(profile.calibration.factor),
        static_cast<double>(profile.threshold.start_threshold_amps),
        static_cast<double>(profile.threshold.stop_threshold_amps),
        static_cast<long long>(profile.threshold.debounce_duration->count()));
  }
  if (result != ConfigurationResult::success &&
      result != ConfigurationResult::not_found &&
      result != ConfigurationResult::not_approved) {
    ESP_LOGE(kTag, "profile load failed: %s", result_name(result));
    return 1;
  }
  return 0;
}

int fixture_save(int argc, char **) {
  return no_arguments(argc)
             ? report(service->save_machine_unit_profile(kFixture, kProfile))
             : 1;
}

int fixture_approve(int argc, char **) {
  if (!no_arguments(argc)) {
    return 1;
  }
  const auto result = service->approve_machine_unit(kFixture);
  if (result == ConfigurationResult::storage_error) {
    ESP_LOGE(kTag, "approval write unconfirmed; may appear after restart; "
                   "retry approval or revoke to reconcile intent");
  }
  return report(result);
}

int fixture_revoke(int argc, char **) {
  if (!no_arguments(argc)) {
    return 1;
  }
  const auto result = service->revoke_machine_unit(kFixture);
  if (result == ConfigurationResult::storage_error) {
    ESP_LOGE(kTag, "revocation blocked locally but may reappear after restart");
  }
  return report(result);
}

int fixture_restart(int argc, char **) {
  if (!no_arguments(argc)) {
    return 1;
  }
  std::puts("Restarting; next boot restores test approvals from NVS.");
  std::fflush(stdout);
  esp_restart();
  return 0;
}

} // namespace

extern "C" void app_main(void) {
  ESP_LOGW(kTag, "TEST FIRMWARE: synthetic fixture only; no pairing, sensing, "
                 "networking or relay control");
  const auto initialized = nvs_flash_init_partition(kPartition);
  if (initialized != ESP_OK) {
    ESP_LOGE(kTag, "test NVS initialization failed: %s; no partition erased",
             esp_err_to_name(initialized));
    return;
  }

  static esp_machine_profile_storage::EspNvsProfileBlobStore blobs(kPartition,
                                                                   kNamespace);
  static machine_profile_storage::MachineProfileStorage profiles(blobs);
  static machine_profile_storage::MachineUnitApprovalStorage approvals(blobs);
  static ControllerConfigurationService configuration(profiles, approvals);
  const auto restored = configuration.restore_machine_unit_approvals();
  if (restored != ConfigurationResult::success) {
    ESP_LOGE(kTag, "restore failed: %s; console not started",
             result_name(restored));
    return;
  }
  service = &configuration;
  (void)fixture_status(1, nullptr);

  esp_console_repl_t *repl = nullptr;
  esp_console_repl_config_t repl_config = ESP_CONSOLE_REPL_CONFIG_DEFAULT();
  repl_config.prompt = "approval-test>";
  ESP_ERROR_CHECK(esp_console_new_repl_stdio(&repl_config, &repl));

  const esp_console_cmd_t commands[] = {
      {.command = "fixture-status",
       .help = "Read restored synthetic fixture approval and profile",
       .hint = nullptr,
       .func = fixture_status,
       .argtable = nullptr,
       .func_w_context = nullptr,
       .context = nullptr},
      {.command = "fixture-save",
       .help = "Save synthetic profile only; does not approve",
       .hint = nullptr,
       .func = fixture_save,
       .argtable = nullptr,
       .func_w_context = nullptr,
       .context = nullptr},
      {.command = "fixture-approve",
       .help = "Persist approval of the synthetic fixture only (not pairing)",
       .hint = nullptr,
       .func = fixture_approve,
       .argtable = nullptr,
       .func_w_context = nullptr,
       .context = nullptr},
      {.command = "fixture-revoke",
       .help = "Persist fixture revocation; leaves its profile stored",
       .hint = nullptr,
       .func = fixture_revoke,
       .argtable = nullptr,
       .func_w_context = nullptr,
       .context = nullptr},
      {.command = "fixture-restart",
       .help = "Restart to exercise actual NVS restoration",
       .hint = nullptr,
       .func = fixture_restart,
       .argtable = nullptr,
       .func_w_context = nullptr,
       .context = nullptr},
  };
  ESP_ERROR_CHECK(esp_console_register_help_command());
  for (const auto &command : commands) {
    ESP_ERROR_CHECK(esp_console_cmd_register(&command));
  }
  ESP_ERROR_CHECK(esp_console_start_repl(repl));
}
