#include "open_extraction/esp_adc_driver/esp_adc_driver.hpp"

#include <cstdio>
#include <map>
#include <mutex>
#include <set>

#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_system.h"
#include "esp_timer.h"

namespace open_extraction::esp_adc_driver {

struct EspAdcUnitState {
  adc_oneshot_unit_handle_t handle = nullptr;
  std::size_t owner_count = 0;
  std::set<adc_channel_t> owned_channels;
};

namespace {

struct UnitRegistry {
  std::mutex mutex;
  std::map<adc_unit_t, EspAdcUnitState> owners;
};

constexpr char tag[] = "esp_adc_driver";

UnitRegistry &unit_registry() {
  static UnitRegistry registry;
  return registry;
}

void log_error(const char *operation, const esp_err_t error) {
  ESP_LOGE(tag, "%s failed: %s (0x%x)", operation, esp_err_to_name(error),
           static_cast<unsigned int>(error));
}

[[noreturn]] void fail_stop(const char *operation, const esp_err_t error) {
  char details[160];
  std::snprintf(details, sizeof(details), "%s failed: %s (0x%x)", operation,
                esp_err_to_name(error), static_cast<unsigned int>(error));
  ESP_LOGE(tag, "%s", details);
  esp_system_abort(details);
}

} // namespace

EspAdcDriver::EspAdcDriver(const EspAdcConfig config)
    : esp_config_(config), config_{static_cast<std::uint8_t>(config.channel),
                                   config.sample_rate_hz} {
  if (!adc::is_valid(config_)) {
    fail_stop("adc::is_valid", ESP_ERR_INVALID_ARG);
  }

  UnitRegistry &registry = unit_registry();
  const std::lock_guard lock(registry.mutex);
  const auto [unit_it, new_unit] =
      registry.owners.try_emplace(esp_config_.unit);
  EspAdcUnitState &unit = unit_it->second;

  if (new_unit) {
    const adc_oneshot_unit_init_cfg_t unit_config{
        .unit_id = esp_config_.unit,
        .clk_src = static_cast<adc_oneshot_clk_src_t>(0),
        .ulp_mode = ADC_ULP_MODE_DISABLE,
    };
    const esp_err_t error = adc_oneshot_new_unit(&unit_config, &unit.handle);
    if (error != ESP_OK) {
      registry.owners.erase(unit_it);
      fail_stop("adc_oneshot_new_unit", error);
    }
  }

  if (unit.owned_channels.contains(esp_config_.channel)) {
    fail_stop("duplicate ADC unit channel owner", ESP_ERR_INVALID_STATE);
  }

  const adc_oneshot_chan_cfg_t channel_config{
      .atten = esp_config_.attenuation,
      .bitwidth = ADC_BITWIDTH_DEFAULT,
  };
  const esp_err_t error = adc_oneshot_config_channel(
      unit.handle, esp_config_.channel, &channel_config);
  if (error != ESP_OK) {
    if (new_unit) {
      const esp_err_t delete_error = adc_oneshot_del_unit(unit.handle);
      if (delete_error != ESP_OK) {
        log_error("adc_oneshot_config_channel", error);
        registry.owners.erase(unit_it);
        fail_stop("adc_oneshot_del_unit after channel configuration failure",
                  delete_error);
      }
      registry.owners.erase(unit_it);
    }
    fail_stop("adc_oneshot_config_channel", error);
  }

  unit.owned_channels.insert(esp_config_.channel);
  ++unit.owner_count;
  unit_owner_ = &unit;
}

EspAdcDriver::~EspAdcDriver() {
  UnitRegistry &registry = unit_registry();
  const std::lock_guard lock(registry.mutex);
  const auto unit_it = registry.owners.find(esp_config_.unit);
  if (unit_it == registry.owners.end() || &unit_it->second != unit_owner_ ||
      unit_it->second.owner_count == 0) {
    fail_stop("invalid ADC unit owner during destruction",
              ESP_ERR_INVALID_STATE);
  }

  EspAdcUnitState &unit = unit_it->second;
  const auto channel_it = unit.owned_channels.find(esp_config_.channel);
  if (channel_it == unit.owned_channels.end()) {
    fail_stop("missing ADC channel owner during destruction",
              ESP_ERR_INVALID_STATE);
  }
  unit.owned_channels.erase(channel_it);
  --unit.owner_count;
  if (unit.owner_count == 0) {
    const esp_err_t error = adc_oneshot_del_unit(unit.handle);
    if (error != ESP_OK) {
      fail_stop("adc_oneshot_del_unit", error);
    }
    registry.owners.erase(unit_it);
  }
  unit_owner_ = nullptr;
}

const adc::AdcConfig &EspAdcDriver::config() const { return config_; }

std::optional<std::uint16_t> EspAdcDriver::read_raw() {
  int raw = 0;
  if (adc_oneshot_read(unit_owner_->handle, esp_config_.channel, &raw) !=
      ESP_OK) {
    return std::nullopt;
  }
  return static_cast<std::uint16_t>(raw);
}

std::size_t EspAdcDriver::read_raw(std::uint16_t *buffer,
                                   const std::size_t count) {
  const std::int64_t period_us = adc::sample_period_us(config_);
  std::int64_t next_us = esp_timer_get_time();
  std::size_t stored = 0;

  while (buffer != nullptr && stored < count) {
    const auto sample = read_raw();
    if (!sample) {
      break;
    }
    buffer[stored++] = *sample;

    next_us += period_us;
    const std::int64_t wait_us = next_us - esp_timer_get_time();
    if (stored < count && wait_us > 0) {
      esp_rom_delay_us(static_cast<std::uint32_t>(wait_us));
    }
  }
  return stored;
}

} // namespace open_extraction::esp_adc_driver
