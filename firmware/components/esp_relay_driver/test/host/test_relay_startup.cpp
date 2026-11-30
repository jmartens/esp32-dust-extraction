#include <array>
#include <cstdarg>
#include <cstdio>
#include <string>

#include "esp_check.h"
#include "esp_system.h"
#include "sdkconfig.h"
#include "unity.h"

#include "open_extraction/esp_relay_driver/esp_relay_driver.hpp"

namespace {

using open_extraction::esp_relay_driver::EspRelayDriver;
using open_extraction::esp_relay_driver::RelayPolarity;

int level_writes;
int configurations;
std::array<int, 64> levels{};
gpio_config_t last_configuration{};
std::string error_message;

void assert_initialized(const gpio_num_t pin) {
  EspRelayDriver relay({pin, RelayPolarity::active_low});

  TEST_ASSERT_TRUE(relay.is_off());
  TEST_ASSERT_EQUAL_INT(1, level_writes);
  TEST_ASSERT_EQUAL_INT(1, configurations);
  TEST_ASSERT_EQUAL_INT(1, gpio_get_level(pin));
  TEST_ASSERT_EQUAL_UINT64(std::uint64_t{1} << pin,
                           last_configuration.pin_bit_mask);
  TEST_ASSERT_EQUAL_INT(GPIO_MODE_OUTPUT, last_configuration.mode);
  TEST_ASSERT_TRUE(error_message.empty());
}

#if CONFIG_IDF_TARGET_ESP32C6
void assert_rejected_before_gpio(const gpio_num_t pin) {
  bool rejected = false;
  try {
    EspRelayDriver relay({pin, RelayPolarity::active_high});
  } catch (const EspAbort &error) {
    rejected = true;
    TEST_ASSERT_EQUAL_STRING(
        "Relay GPIO conflicts with ESP32-C6 SPI flash (GPIO24-30)",
        error.details);
  }

  TEST_ASSERT_TRUE(rejected);
  TEST_ASSERT_EQUAL_INT(0, level_writes);
  TEST_ASSERT_EQUAL_INT(0, configurations);
  const std::string expected =
      "Relay GPIO " + std::to_string(pin) +
      " is reserved for ESP32-C6 SPI flash (GPIO24-30); "
      "configure a board-verified relay GPIO before starting firmware";
  TEST_ASSERT_EQUAL_STRING(expected.c_str(), error_message.c_str());
}
#endif

} // namespace

void setUp() {
  level_writes = 0;
  configurations = 0;
  levels.fill(0);
  last_configuration = {};
  error_message.clear();
}

void tearDown() {}

void esp_system_abort(const char *details) { throw EspAbort{details}; }

int gpio_set_level(const gpio_num_t pin, const std::uint32_t level) {
  ++level_writes;
  levels.at(pin) = static_cast<int>(level);
  return ESP_OK;
}

int gpio_config(const gpio_config_t *config) {
  ++configurations;
  last_configuration = *config;
  return ESP_OK;
}

int gpio_get_level(const gpio_num_t pin) { return levels.at(pin); }

void record_error(const char *, const char *format, ...) {
  char text[256];
  va_list args;
  va_start(args, format);
  std::vsnprintf(text, sizeof(text), format, args);
  va_end(args);
  error_message = text;
}

#if CONFIG_IDF_TARGET_ESP32C6
TEST_CASE("C6 rejects GPIO24 before relay initialization",
          "[esp_relay_startup]") {
  assert_rejected_before_gpio(24);
}

TEST_CASE("C6 rejects GPIO30 before relay initialization",
          "[esp_relay_startup]") {
  assert_rejected_before_gpio(30);
}

TEST_CASE("C6 rejects interior flash GPIOs before relay initialization",
          "[esp_relay_startup]") {
  for (gpio_num_t pin = 25; pin < 30; ++pin) {
    setUp();
    assert_rejected_before_gpio(pin);
  }
}

TEST_CASE("C6 initializes GPIO23 below reserved range", "[esp_relay_startup]") {
  assert_initialized(23);
}

#else
TEST_CASE("ESP32 preserves relay initialization on GPIO24 through GPIO30",
          "[esp_relay_startup]") {
  for (gpio_num_t pin = 24; pin <= 30; ++pin) {
    setUp();
    assert_initialized(pin);
  }
}
#endif
