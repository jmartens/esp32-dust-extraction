#pragma once

#include <cstdint>

using gpio_num_t = int;
constexpr gpio_num_t GPIO_NUM_2 = 2;
constexpr gpio_num_t GPIO_NUM_4 = 4;
constexpr int GPIO_LEVEL_LOW = 0;
constexpr int GPIO_LEVEL_HIGH = 1;
constexpr int GPIO_MODE_OUTPUT = 1;
constexpr int GPIO_PULLUP_DISABLE = 0;
constexpr int GPIO_PULLDOWN_DISABLE = 0;
constexpr int GPIO_INTR_DISABLE = 0;

struct gpio_config_t {
  std::uint64_t pin_bit_mask;
  int mode;
  int pull_up_en;
  int pull_down_en;
  int intr_type;
};

int gpio_set_level(gpio_num_t pin, std::uint32_t level);
int gpio_config(const gpio_config_t *config);
int gpio_get_level(gpio_num_t pin);
