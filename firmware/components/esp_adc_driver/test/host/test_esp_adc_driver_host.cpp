#include <array>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <latch>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <utility>

#ifdef _WIN32
#include <process.h>
#endif

#include "fake_idf.hpp"
#include "open_extraction/esp_adc_driver/esp_adc_driver.hpp"

#ifndef NDEBUG
#error "ADC error-path tests must verify behavior with NDEBUG enabled"
#endif

namespace {

using esp_adc_driver_test::fake_idf_state;
using esp_adc_driver_test::FakeIdfState;
using esp_adc_driver_test::reset_fake_idf;
using esp_adc_driver_test::SystemAbort;
using open_extraction::esp_adc_driver::EspAdcConfig;
using open_extraction::esp_adc_driver::EspAdcDriver;

const adc_unit_t unit_a = static_cast<adc_unit_t>(41);
const adc_unit_t unit_b = static_cast<adc_unit_t>(42);
const adc_channel_t channel_a = static_cast<adc_channel_t>(71);
const adc_channel_t channel_b = static_cast<adc_channel_t>(72);
const adc_channel_t channel_c = static_cast<adc_channel_t>(73);
const adc_atten_t attenuation = static_cast<adc_atten_t>(11);

EspAdcConfig config(const adc_unit_t unit, const adc_channel_t channel,
                    const std::uint32_t sample_rate_hz = 1000) {
  return {unit, channel, attenuation, sample_rate_hz};
}

void require(const bool condition, const char *message) {
  if (!condition) {
    throw std::runtime_error(message);
  }
}

template <typename Callback>
void require_fail_stop(const esp_err_t expected, const char *operation,
                       Callback &&callback) {
  try {
    std::forward<Callback>(callback)();
  } catch (const SystemAbort &error) {
    std::ostringstream error_code;
    error_code << "0x" << std::hex << static_cast<unsigned int>(expected);
    require(error.details().find(operation) != std::string::npos,
            "Fail-stop diagnostic did not identify the operation");
    require(error.details().find(error_code.str()) != std::string::npos,
            "Fail-stop diagnostic did not preserve the ESP error code");
    return;
  }
  throw std::runtime_error("Expected fail-stop handling did not occur");
}

void distinct_channels_share_unit_until_final_owner() {
  reset_fake_idf();
  auto first = std::make_unique<EspAdcDriver>(config(unit_a, channel_a));
  auto second = std::make_unique<EspAdcDriver>(config(unit_a, channel_b));

  FakeIdfState state = fake_idf_state();
  require(state.new_unit_calls == 1, "Expected one ADC unit allocation");
  require(state.config_channel_calls == 2,
          "Expected both channels to be configured");
  require(state.active_units == 1, "Expected one active ADC unit");
  require(first->read_raw() == 900 + static_cast<int>(channel_a),
          "First channel did not read through the shared unit");
  require(second->read_raw() == 900 + static_cast<int>(channel_b),
          "Second channel did not read through the shared unit");

  first.reset();
  state = fake_idf_state();
  require(state.delete_unit_calls == 0,
          "Unit was deleted while another channel still owned it");
  require(state.active_units == 1, "Shared ADC unit was not retained");

  second.reset();
  state = fake_idf_state();
  require(state.delete_unit_calls == 1,
          "Unit was not deleted after its final owner was released");
  require(state.active_units == 0, "ADC unit remained allocated");
}

void duplicate_channel_is_rejected_without_affecting_existing_owner() {
  reset_fake_idf();
  auto first = std::make_unique<EspAdcDriver>(config(unit_a, channel_a));

  require_fail_stop(
      ESP_ERR_INVALID_STATE, "duplicate ADC unit channel owner", [&] {
        EspAdcDriver duplicate(
            {unit_a, channel_a, static_cast<adc_atten_t>(12), 1000});
      });

  const FakeIdfState state = fake_idf_state();
  require(state.new_unit_calls == 1, "Duplicate created a second unit");
  require(state.config_channel_calls == 1,
          "Duplicate silently reconfigured its channel");
  require(state.active_units == 1,
          "Duplicate failure released the existing unit");
  require(first->read_raw() == 900 + static_cast<int>(channel_a),
          "Existing owner stopped reading after duplicate rejection");
  first.reset();
  require(fake_idf_state().delete_unit_calls == 1,
          "Existing unit was not released after its owner was destroyed");
}

void different_units_have_independent_lifetimes() {
  reset_fake_idf();
  auto first = std::make_unique<EspAdcDriver>(config(unit_a, channel_a));
  auto second = std::make_unique<EspAdcDriver>(config(unit_b, channel_b));
  require(fake_idf_state().active_units == 2,
          "Distinct ADC units were not allocated independently");

  first.reset();
  FakeIdfState state = fake_idf_state();
  require(state.delete_unit_calls == 1 && state.active_units == 1,
          "Releasing one ADC unit affected the other");
  require(second->read_raw() == 900 + static_cast<int>(channel_b),
          "Remaining ADC unit stopped reading");
  second.reset();
  require(fake_idf_state().delete_unit_calls == 2,
          "Both independent ADC units were not released");
}

void unit_initialization_error_is_preserved_and_retryable() {
  reset_fake_idf();
  constexpr esp_err_t injected_error = 0x721;
  esp_adc_driver_test::set_next_new_unit_error(injected_error);

  require_fail_stop(injected_error, "adc_oneshot_new_unit",
                    [] { EspAdcDriver driver(config(unit_a, channel_a)); });
  FakeIdfState state = fake_idf_state();
  require(state.config_channel_calls == 0 && state.active_units == 0,
          "Initialization failure left partial unit state");

  {
    EspAdcDriver retry(config(unit_a, channel_a));
    state = fake_idf_state();
    require(state.new_unit_calls == 2 && state.active_units == 1,
            "Unit could not be acquired after an initialization failure");
  }
  require(fake_idf_state().delete_unit_calls == 1,
          "Retried unit was not released");
}

void first_channel_configuration_error_cleans_up_new_unit() {
  reset_fake_idf();
  constexpr esp_err_t injected_error = 0x722;
  esp_adc_driver_test::set_next_config_channel_error(injected_error);

  require_fail_stop(injected_error, "adc_oneshot_config_channel",
                    [] { EspAdcDriver driver(config(unit_a, channel_a)); });
  FakeIdfState state = fake_idf_state();
  require(state.new_unit_calls == 1 && state.config_channel_calls == 1,
          "Expected unit initialization and channel configuration attempts");
  require(state.delete_unit_calls == 1 && state.active_units == 0,
          "Failed first-channel configuration leaked the unit");

  {
    EspAdcDriver retry(config(unit_a, channel_a));
    state = fake_idf_state();
    require(state.new_unit_calls == 2 && state.active_units == 1,
            "Unit could not be acquired after configuration failure");
  }
  require(fake_idf_state().delete_unit_calls == 2,
          "Retried unit was not released");
}

void additional_channel_configuration_error_preserves_current_owner() {
  reset_fake_idf();
  auto first = std::make_unique<EspAdcDriver>(config(unit_a, channel_a));
  constexpr esp_err_t injected_error = 0x723;
  esp_adc_driver_test::set_next_config_channel_error(injected_error);

  require_fail_stop(injected_error, "adc_oneshot_config_channel",
                    [] { EspAdcDriver second(config(unit_a, channel_b)); });
  FakeIdfState state = fake_idf_state();
  require(state.new_unit_calls == 1 && state.active_units == 1,
          "Failed additional channel changed the shared unit lifetime");
  require(state.delete_unit_calls == 0,
          "Failed additional channel deleted the existing unit");
  require(first->read_raw() == 900 + static_cast<int>(channel_a),
          "Existing owner stopped reading after configuration failure");

  {
    EspAdcDriver retry(config(unit_a, channel_b));
    require(retry.read_raw() == 900 + static_cast<int>(channel_b),
            "Failed channel could not be configured on retry");
  }
  first.reset();
  state = fake_idf_state();
  require(state.new_unit_calls == 1 && state.config_channel_calls == 3 &&
              state.delete_unit_calls == 1 && state.active_units == 0,
          "Channel retry did not preserve shared unit ownership");
}

void read_error_returns_empty_without_releasing_shared_unit() {
  reset_fake_idf();
  auto first = std::make_unique<EspAdcDriver>(config(unit_a, channel_a));
  auto second = std::make_unique<EspAdcDriver>(config(unit_a, channel_b));
  esp_adc_driver_test::set_next_read_error(ESP_ERR_TIMEOUT);

  require(!first->read_raw().has_value(),
          "ADC read failure did not produce an empty result");
  require(second->read_raw() == 900 + static_cast<int>(channel_b),
          "ADC read failure affected the other channel");
  FakeIdfState state = fake_idf_state();
  require(state.active_units == 1 && state.delete_unit_calls == 0,
          "ADC read failure changed shared unit ownership");

  first.reset();
  second.reset();
  state = fake_idf_state();
  require(state.delete_unit_calls == 1 && state.active_units == 0,
          "Shared unit was not released after read failure");
}

void concurrent_channel_owners_initialize_one_unit() {
  reset_fake_idf();
  std::latch start(1);
  std::array<std::unique_ptr<EspAdcDriver>, 2> drivers;
  std::array<std::exception_ptr, 2> errors;
  std::thread first([&] {
    start.wait();
    try {
      drivers[0] = std::make_unique<EspAdcDriver>(config(unit_a, channel_a));
    } catch (...) {
      errors[0] = std::current_exception();
    }
  });
  std::thread second([&] {
    start.wait();
    try {
      drivers[1] = std::make_unique<EspAdcDriver>(config(unit_a, channel_c));
    } catch (...) {
      errors[1] = std::current_exception();
    }
  });

  start.count_down();
  first.join();
  second.join();
  if (errors[0] != nullptr) {
    std::rethrow_exception(errors[0]);
  }
  if (errors[1] != nullptr) {
    std::rethrow_exception(errors[1]);
  }

  const FakeIdfState state = fake_idf_state();
  require(state.new_unit_calls == 1 && state.config_channel_calls == 2 &&
              state.active_units == 1,
          "Concurrent channel owners did not share one initialized unit");
  drivers[0].reset();
  drivers[1].reset();
  require(fake_idf_state().delete_unit_calls == 1,
          "Concurrent owners did not release their shared unit once");
}

void invalid_sample_rate_does_not_claim_unit() {
  reset_fake_idf();
  require_fail_stop(ESP_ERR_INVALID_ARG, "adc::is_valid",
                    [] { EspAdcDriver invalid(config(unit_a, channel_a, 0)); });
  const FakeIdfState state = fake_idf_state();
  require(state.new_unit_calls == 0 && state.active_units == 0,
          "Invalid configuration touched ADC unit ownership");
}

void destructor_delete_error_fails_stop_with_error_code(
    const char *executable_path) {
  constexpr esp_err_t injected_error = 0x724;
  const std::filesystem::path log_path =
      std::filesystem::path(executable_path).parent_path() /
      "adc_destructor_fail_stop.log";

#ifdef _WIN32
  const int result = _spawnl(_P_WAIT, executable_path, executable_path,
                             "--probe-destructor-delete-error",
                             log_path.string().c_str(), nullptr);
#else
  const std::string command = "\"" + std::string(executable_path) +
                              "\" --probe-destructor-delete-error \"" +
                              log_path.string() + "\"";
  const int result = std::system(command.c_str());
#endif
  require(result != 0, "Destructor error did not stop the probe process");

  std::ifstream log_file(log_path);
  const std::string output{std::istreambuf_iterator<char>(log_file),
                           std::istreambuf_iterator<char>()};
  log_file.close();
  std::filesystem::remove(log_path);
  require(output.find("adc_oneshot_del_unit") != std::string::npos,
          "Destructor fail-stop diagnostic omitted the failed operation");
  require(output.find("0x724") != std::string::npos,
          "Destructor fail-stop diagnostic omitted the ESP error code");
}

} // namespace

int main(const int argc, char **argv) {
  if (argc == 3 &&
      std::string_view(argv[1]) == "--probe-destructor-delete-error") {
    esp_adc_driver_test::set_system_abort_log_path(argv[2]);
    esp_adc_driver_test::set_next_delete_unit_error(0x724);
    EspAdcDriver driver(config(unit_a, channel_a));
    return 0;
  }

  const std::array<std::pair<std::string_view, std::function<void()>>, 10>
      cases{{
          {"DistinctChannelsOnOneUnit_ShareHandleUntilFinalOwner",
           distinct_channels_share_unit_until_final_owner},
          {"DuplicateChannelConfiguration_ReportsInvalidState",
           duplicate_channel_is_rejected_without_affecting_existing_owner},
          {"DifferentUnits_KeepIndependentLifetimes",
           different_units_have_independent_lifetimes},
          {"UnitInitializationFailure_PreservesErrorAndAllowsRetry",
           unit_initialization_error_is_preserved_and_retryable},
          {"FirstChannelConfigurationFailure_CleansUpAndAllowsRetry",
           first_channel_configuration_error_cleans_up_new_unit},
          {"AdditionalChannelConfigurationFailure_PreservesExistingOwner",
           additional_channel_configuration_error_preserves_current_owner},
          {"ReadError_ReturnsEmptyAndPreservesUnitOwnership",
           read_error_returns_empty_without_releasing_shared_unit},
          {"ConcurrentChannelOwners_InitializeOneUnit",
           concurrent_channel_owners_initialize_one_unit},
          {"InvalidSampleRate_DoesNotClaimUnit",
           invalid_sample_rate_does_not_claim_unit},
          {"DestructorDeleteFailure_NDEBUGFailsStopWithErrorCode",
           [argv] {
             destructor_delete_error_fails_stop_with_error_code(argv[0]);
           }},
      }};

  std::size_t failures = 0;
  for (const auto &[name, run] : cases) {
    try {
      run();
      std::cout << "[PASS] " << name << '\n';
    } catch (const std::exception &error) {
      ++failures;
      std::cerr << "[FAIL] " << name << ": " << error.what() << '\n';
    }
  }
  std::cout << cases.size() - failures << '/' << cases.size()
            << " ADC ownership cases passed\n";
  return failures == 0 ? 0 : 1;
}
