#include "fake_idf.hpp"

#include <algorithm>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <stdexcept>
#include <utility>

#include "esp_rom_sys.h"
#include "esp_timer.h"

namespace {

std::mutex fake_mutex;
esp_adc_driver_test::FakeIdfState state;
std::map<adc_unit_t, FakeAdcUnit> units;
std::map<adc_oneshot_unit_handle_t, std::set<adc_channel_t>> channels;
std::string system_abort_log_path;

} // namespace

namespace esp_adc_driver_test {

void reset_fake_idf() {
  const std::lock_guard lock(fake_mutex);
  if (!units.empty()) {
    throw std::runtime_error("Fake ADC units remain owned");
  }
  state = {};
  channels.clear();
}

FakeIdfState fake_idf_state() {
  const std::lock_guard lock(fake_mutex);
  return state;
}

void set_next_new_unit_error(const esp_err_t error) {
  const std::lock_guard lock(fake_mutex);
  state.next_new_unit_error = error;
}

void set_next_config_channel_error(const esp_err_t error) {
  const std::lock_guard lock(fake_mutex);
  state.next_config_channel_error = error;
}

void set_next_read_error(const esp_err_t error) {
  const std::lock_guard lock(fake_mutex);
  state.next_read_error = error;
}

void set_next_delete_unit_error(const esp_err_t error) {
  const std::lock_guard lock(fake_mutex);
  state.next_delete_unit_error = error;
}

void set_system_abort_log_path(std::string path) {
  system_abort_log_path = std::move(path);
}

} // namespace esp_adc_driver_test

void fake_esp_log_error(const char *tag, const char *format, ...) {
  std::fprintf(stderr, "%s: ", tag);
  va_list args;
  va_start(args, format);
  std::vfprintf(stderr, format, args);
  va_end(args);
  std::fputc('\n', stderr);
  std::fflush(stderr);
}

extern "C" const char *esp_err_to_name(const esp_err_t error) {
  switch (error) {
  case ESP_OK:
    return "ESP_OK";
  case ESP_ERR_INVALID_ARG:
    return "ESP_ERR_INVALID_ARG";
  case ESP_ERR_INVALID_STATE:
    return "ESP_ERR_INVALID_STATE";
  case ESP_ERR_NOT_FOUND:
    return "ESP_ERR_NOT_FOUND";
  case ESP_ERR_TIMEOUT:
    return "ESP_ERR_TIMEOUT";
  default:
    return "ESP_ERR_FAKE";
  }
}

extern "C" esp_err_t
adc_oneshot_new_unit(const adc_oneshot_unit_init_cfg_t *config,
                     adc_oneshot_unit_handle_t *unit) {
  const std::lock_guard lock(fake_mutex);
  ++state.new_unit_calls;
  if (state.next_new_unit_error != ESP_OK) {
    const esp_err_t error = state.next_new_unit_error;
    state.next_new_unit_error = ESP_OK;
    return error;
  }
  if (config == nullptr || unit == nullptr || units.contains(config->unit_id)) {
    return ESP_ERR_NOT_FOUND;
  }

  const auto [unit_it, inserted] =
      units.emplace(config->unit_id, FakeAdcUnit{config->unit_id});
  if (!inserted) {
    return ESP_ERR_NOT_FOUND;
  }
  *unit = &unit_it->second;
  channels.emplace(*unit, std::set<adc_channel_t>{});
  ++state.active_units;
  return ESP_OK;
}

extern "C" esp_err_t
adc_oneshot_config_channel(const adc_oneshot_unit_handle_t unit,
                           const adc_channel_t channel,
                           const adc_oneshot_chan_cfg_t *config) {
  const std::lock_guard lock(fake_mutex);
  ++state.config_channel_calls;
  if (state.next_config_channel_error != ESP_OK) {
    const esp_err_t error = state.next_config_channel_error;
    state.next_config_channel_error = ESP_OK;
    return error;
  }
  const auto unit_it = channels.find(unit);
  if (unit_it == channels.end() || config == nullptr) {
    return ESP_ERR_INVALID_ARG;
  }
  unit_it->second.insert(channel);
  ++unit->configured_channel_count;
  return ESP_OK;
}

extern "C" esp_err_t adc_oneshot_read(const adc_oneshot_unit_handle_t unit,
                                      const adc_channel_t channel, int *raw) {
  const std::lock_guard lock(fake_mutex);
  ++state.read_calls;
  if (state.next_read_error != ESP_OK) {
    const esp_err_t error = state.next_read_error;
    state.next_read_error = ESP_OK;
    return error;
  }
  const auto unit_it = channels.find(unit);
  if (unit_it == channels.end() || !unit_it->second.contains(channel) ||
      raw == nullptr) {
    return ESP_ERR_INVALID_ARG;
  }
  *raw = 900 + static_cast<int>(channel);
  return ESP_OK;
}

extern "C" esp_err_t
adc_oneshot_del_unit(const adc_oneshot_unit_handle_t unit) {
  const std::lock_guard lock(fake_mutex);
  ++state.delete_unit_calls;
  if (state.next_delete_unit_error != ESP_OK) {
    const esp_err_t error = state.next_delete_unit_error;
    state.next_delete_unit_error = ESP_OK;
    return error;
  }
  const auto unit_it =
      std::find_if(units.begin(), units.end(),
                   [unit](const auto &entry) { return &entry.second == unit; });
  if (unit_it == units.end()) {
    return ESP_ERR_NOT_FOUND;
  }
  channels.erase(unit);
  units.erase(unit_it);
  --state.active_units;
  return ESP_OK;
}

extern "C" std::int64_t esp_timer_get_time(void) {
  return std::chrono::duration_cast<std::chrono::microseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

extern "C" void esp_rom_delay_us(const std::uint32_t) {}

[[noreturn]] void esp_system_abort(const char *details) {
  if (!system_abort_log_path.empty()) {
    std::ofstream log_file(system_abort_log_path, std::ios::trunc);
    log_file << details << '\n';
  }
  throw esp_adc_driver_test::SystemAbort(details);
}
