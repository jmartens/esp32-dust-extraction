# ESP ADC Driver

`EspAdcDriver` is the ESP-IDF (`adc_oneshot`) adapter for the portable
`adc::AdcSampler` interface. Consumers depend only on `adc::AdcSampler`, which
exposes the configured channel and sample rate and returns raw, unscaled
samples (`read_raw()` for one sample, `read_raw(buffer, count)` for a block
paced at the configured sample rate).

Configure the ADC unit, channel, attenuation and sample rate (1 Hz to 1 MHz)
through `EspAdcConfig`. Block reads are paced by busy-wait delays, so
achievable rates are limited by oneshot conversion time.

Drivers configured for distinct channels on the same ADC unit share one
ESP-IDF oneshot unit handle. The unit stays allocated until its last driver is
destroyed. A channel can have only one live `EspAdcDriver` owner; attempting
to configure that channel again fails with `ESP_ERR_INVALID_STATE` rather than
silently replacing its attenuation. ESP-IDF calls that initialize, configure,
read, or delete an oneshot unit retain their documented error behavior.
Ownership sharing applies only to `EspAdcDriver` instances; other code that
claims the same ESP-IDF ADC unit can still conflict during initialization.

This follows the ESP-IDF 6.1 oneshot contract: one handle represents a claimed
ADC unit, and `adc_oneshot_config_channel()` can configure multiple channels
on that handle. The API reference also documents thread safety for unit
creation, channel configuration, reads, and deletion:
[ESP-IDF 6.1 ADC oneshot driver](https://docs.espressif.com/projects/esp-idf/en/v6.1/esp32/api-reference/peripherals/adc/adc_oneshot.html).

The ownership and error-path tests use fake ESP-IDF calls and synthetic unit
and channel identifiers, so they do not select or require physical ADC
hardware. The host target defines `NDEBUG` and substitutes the system-abort
function to assert that fatal paths retain their error codes:

```sh
cmake -S firmware/components/esp_adc_driver/test/host -B firmware/build/esp-adc-host
cmake --build firmware/build/esp-adc-host --config Debug
ctest --test-dir firmware/build/esp-adc-host -C Debug --output-on-failure
```

The main host test script also runs these tests.

## Hardware testing

`test/test_esp_adc_driver.cpp` targets the original ESP32 with an analog
source on ADC1 channel 6 (GPIO34). On ESP32-C6, ADC1 channel 6 maps to
GPIO6 instead; the test has not been validated on that target. It is not part
of the Linux host build.
