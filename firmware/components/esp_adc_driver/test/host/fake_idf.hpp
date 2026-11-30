#pragma once

#include <cstddef>
#include <stdexcept>
#include <string>

#include "esp_adc/adc_oneshot.h"

namespace esp_adc_driver_test {

struct FakeIdfState {
  std::size_t new_unit_calls = 0;
  std::size_t config_channel_calls = 0;
  std::size_t read_calls = 0;
  std::size_t delete_unit_calls = 0;
  std::size_t active_units = 0;
  esp_err_t next_new_unit_error = ESP_OK;
  esp_err_t next_config_channel_error = ESP_OK;
  esp_err_t next_read_error = ESP_OK;
  esp_err_t next_delete_unit_error = ESP_OK;
};

class SystemAbort final : public std::runtime_error {
public:
  explicit SystemAbort(const char *details)
      : std::runtime_error(details), details_(details) {}

  [[nodiscard]] const std::string &details() const { return details_; }

private:
  std::string details_;
};

void reset_fake_idf();
[[nodiscard]] FakeIdfState fake_idf_state();
void set_next_new_unit_error(esp_err_t error);
void set_next_config_channel_error(esp_err_t error);
void set_next_read_error(esp_err_t error);
void set_next_delete_unit_error(esp_err_t error);
void set_system_abort_log_path(std::string path);

} // namespace esp_adc_driver_test

struct FakeAdcUnit {
  adc_unit_t unit;
  std::size_t configured_channel_count = 0;
};
