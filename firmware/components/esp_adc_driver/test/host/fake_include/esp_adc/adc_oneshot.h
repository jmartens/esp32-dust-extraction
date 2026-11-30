#pragma once

#include "esp_err.h"

enum adc_unit_t : int {};
enum adc_channel_t : int {};
enum adc_atten_t : int {};
enum adc_oneshot_clk_src_t : int {};
enum adc_ulp_mode_t : int {};
enum adc_bitwidth_t : int {};

inline constexpr adc_ulp_mode_t ADC_ULP_MODE_DISABLE =
    static_cast<adc_ulp_mode_t>(0);
inline constexpr adc_bitwidth_t ADC_BITWIDTH_DEFAULT =
    static_cast<adc_bitwidth_t>(0);

struct FakeAdcUnit;
using adc_oneshot_unit_handle_t = FakeAdcUnit *;

struct adc_oneshot_unit_init_cfg_t {
  adc_unit_t unit_id;
  adc_oneshot_clk_src_t clk_src;
  adc_ulp_mode_t ulp_mode;
};

struct adc_oneshot_chan_cfg_t {
  adc_atten_t atten;
  adc_bitwidth_t bitwidth;
};

extern "C" esp_err_t
adc_oneshot_new_unit(const adc_oneshot_unit_init_cfg_t *config,
                     adc_oneshot_unit_handle_t *unit);
extern "C" esp_err_t
adc_oneshot_config_channel(adc_oneshot_unit_handle_t unit,
                           adc_channel_t channel,
                           const adc_oneshot_chan_cfg_t *config);
extern "C" esp_err_t adc_oneshot_read(adc_oneshot_unit_handle_t unit,
                                      adc_channel_t channel, int *raw);
extern "C" esp_err_t adc_oneshot_del_unit(adc_oneshot_unit_handle_t unit);
