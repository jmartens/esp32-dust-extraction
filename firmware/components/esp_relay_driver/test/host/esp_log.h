#pragma once

void record_error(const char *tag, const char *format, ...);

#define ESP_LOGE(...) record_error(__VA_ARGS__)
