#include "open_extraction/esp_relay_driver/esp_relay_driver.hpp"

#include <cstdint>

#include "esp_check.h"
#include "esp_log.h"
#include "esp_system.h"
#include "sdkconfig.h"

namespace open_extraction::esp_relay_driver {

EspRelayDriver::EspRelayDriver(const EspRelayConfig config) : config_(config) {
#if defined(CONFIG_IDF_TARGET_ESP32C6) && CONFIG_IDF_TARGET_ESP32C6
  if (config_.gpio_pin >= 24 && config_.gpio_pin <= 30) {
    ESP_LOGE("esp_relay_driver",
             "Relay GPIO %d is reserved for ESP32-C6 SPI flash (GPIO24-30); "
             "configure a board-verified relay GPIO before starting firmware",
             static_cast<int>(config_.gpio_pin));
    esp_system_abort(
        "Relay GPIO conflicts with ESP32-C6 SPI flash (GPIO24-30)");
  }
#endif

  const bool off_level = config_.polarity == RelayPolarity::active_low;
  ESP_ERROR_CHECK(gpio_set_level(config_.gpio_pin, off_level ? 1 : 0));

  const gpio_config_t gpio_configuration{
      .pin_bit_mask = 1ULL << static_cast<std::uint32_t>(config_.gpio_pin),
      .mode = GPIO_MODE_OUTPUT,
      .pull_up_en = GPIO_PULLUP_DISABLE,
      .pull_down_en = GPIO_PULLDOWN_DISABLE,
      .intr_type = GPIO_INTR_DISABLE,
  };

  ESP_ERROR_CHECK(gpio_config(&gpio_configuration));
  state_ = relay::RelayState::off;
}

void EspRelayDriver::on() { set_state(relay::RelayState::on); }

void EspRelayDriver::off() { set_state(relay::RelayState::off); }

relay::RelayState EspRelayDriver::state() const { return state_; }

void EspRelayDriver::set_state(const relay::RelayState state) {
  const bool is_active = state == relay::RelayState::on;
  const bool output_high =
      config_.polarity == RelayPolarity::active_high ? is_active : !is_active;

  ESP_ERROR_CHECK(gpio_set_level(config_.gpio_pin, output_high ? 1 : 0));
  state_ = state;
}

} // namespace open_extraction::esp_relay_driver
