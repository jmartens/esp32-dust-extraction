#pragma once

#include "esp_err.h"

extern "C" esp_err_t nvs_flash_init_partition(const char *partition);
extern "C" esp_err_t nvs_flash_init();
extern "C" esp_err_t nvs_flash_erase_partition(const char *partition);
extern "C" esp_err_t nvs_flash_erase();
