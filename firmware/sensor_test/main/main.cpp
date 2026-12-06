#include <chrono>
#include <cstdio>
#include <optional>

#include "esp_console.h"
#include "esp_err.h"
#include "esp_log.h"

#include "open_extraction/current_sensor/current_sensor.hpp"
#include "open_extraction/event_dispatcher/event_dispatcher.hpp"
#include "open_extraction/event_id_generator/esp_event_id_generator.hpp"
#include "open_extraction/machine_demand_producer/machine_demand_producer.hpp"
#include "open_extraction/machine_demand_threshold/demand_threshold_evaluator.hpp"
#include "open_extraction/machine_sensor_fault_service/machine_sensor_fault_service.hpp"

namespace {

using namespace open_extraction;
using machine_demand_source::CalibrationState;
using machine_demand_threshold::DemandTransition;
using machine_demand_threshold::MonotonicClock;
using machine_demand_producer::SampleStatus;
using namespace std::chrono_literals;

constexpr const char *kTag = "sensor_test";

class SyntheticSensor final : public current_sensor::ICurrentSensor {
public:
  std::optional<float> read_current_rms() override { return reading; }
  CalibrationState calibration() const override { return calibration_; }
  void apply_calibration(const CalibrationState &value) override {
    calibration_ = value;
  }

  std::optional<float> reading{0.0F};

private:
  CalibrationState calibration_{};
};

SyntheticSensor sensor;
machine_demand_producer::MachineDemandProducer *producer{};

int sample(int argc, std::optional<float> reading) {
  if (argc != 1) {
    ESP_LOGE(kTag, "commands take no arguments");
    return 1;
  }
  sensor.reading = reading;
  const auto result = producer->sample(MonotonicClock::now());
  if (result.status == SampleStatus::observation_failed) {
    ESP_LOGE(kTag, "sensor observation failed: %d",
             static_cast<int>(result.observation_result));
    return 1;
  }
  if (result.status == SampleStatus::sensor_read_failed) {
    std::printf("synthetic read failed; demand=%s (retained)\n",
                producer->demand_active() ? "active" : "inactive");
    return 0;
  }
  const char *transition = "none";
  if (result.transition == DemandTransition::started) {
    transition = "started";
  } else if (result.transition == DemandTransition::stopped) {
    transition = "stopped";
  }
  std::printf("synthetic current=%.1f A transition=%s demand=%s\n",
              static_cast<double>(*reading), transition,
              producer->demand_active() ? "active" : "inactive");
  return 0;
}

int sensor_start(int argc, char **) { return sample(argc, 3.0F); }
int sensor_stop(int argc, char **) { return sample(argc, 0.0F); }
int sensor_fault(int argc, char **) { return sample(argc, std::nullopt); }

} // namespace

extern "C" void app_main(void) {
  ESP_LOGW(kTag, "SYNTHETIC TEST ONLY: no ADC, networking or relay control");
  static event_dispatcher::EventDispatcher dispatcher;
  static event_id_generator::EspEventIdGenerator ids;
  const auto clock = [] {
    return std::chrono::time_point_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now());
  };
  static machine_sensor_fault_service::MachineSensorFaultService faults(
      ids, clock, dispatcher);
  const auto uid = event::DeviceUid::from_string("MACHINE-000000000001");
  if (!uid) {
    ESP_LOGE(kTag, "invalid synthetic device identity");
    return;
  }
  static auto created = machine_demand_producer::MachineDemandProducer::create(
      sensor, machine_demand_threshold::MachineDemandThresholdProfile{
                  2.0F, 1.0F, 0ms},
      CalibrationState{true, 1.0F}, *uid, "test-unit", ids, clock, dispatcher,
      faults);
  if (!created) {
    ESP_LOGE(kTag, "failed to initialize synthetic demand producer");
    return;
  }
  producer = &*created;
  esp_console_repl_t *repl = nullptr;
  esp_console_repl_config_t config = ESP_CONSOLE_REPL_CONFIG_DEFAULT();
  config.prompt = "sensor-test>";
  ESP_ERROR_CHECK(esp_console_new_repl_stdio(&config, &repl));
  const esp_console_cmd_t commands[] = {
      {.command = "sensor-start",
       .help = "Simulate 3 A and start demand",
       .hint = nullptr,
       .func = sensor_start,
       .argtable = nullptr,
       .func_w_context = nullptr,
       .context = nullptr},
      {.command = "sensor-stop",
       .help = "Simulate 0 A and stop demand",
       .hint = nullptr,
       .func = sensor_stop,
       .argtable = nullptr,
       .func_w_context = nullptr,
       .context = nullptr},
      {.command = "sensor-fault",
       .help = "Simulate a failed sensor read",
       .hint = nullptr,
       .func = sensor_fault,
       .argtable = nullptr,
       .func_w_context = nullptr,
       .context = nullptr},
  };
  ESP_ERROR_CHECK(esp_console_register_help_command());
  for (const auto &command : commands) {
    ESP_ERROR_CHECK(esp_console_cmd_register(&command));
  }
  ESP_ERROR_CHECK(esp_console_start_repl(repl));
}
