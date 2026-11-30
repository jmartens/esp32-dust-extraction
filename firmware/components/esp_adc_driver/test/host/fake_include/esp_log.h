#pragma once

void fake_esp_log_error(const char *tag, const char *format, ...);

#define ESP_LOGE(...) fake_esp_log_error(__VA_ARGS__)
