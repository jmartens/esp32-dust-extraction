#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <span>
#include <string>

#include "esp_log.h"
#include "esp_mac.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#include "open_extraction/collector_api/collector_api.hpp"
#include "open_extraction/collector_automation/collector_automation.hpp"
#include "open_extraction/collector_commands/reset_collector.hpp"
#include "open_extraction/collector_commands/start_collector.hpp"
#include "open_extraction/collector_commands/stop_collector.hpp"
#include "open_extraction/collector_service/collector_service.hpp"
#include "open_extraction/collector_unit/relay_backed_collector_unit.hpp"
#include "open_extraction/command_dispatcher/command_dispatcher.hpp"
#include "open_extraction/esp_relay_driver/esp_relay_driver.hpp"
#include "open_extraction/event_dispatcher/event_dispatcher.hpp"
#include "open_extraction/event_id_generator/esp_event_id_generator.hpp"
#include "open_extraction/http_routes/http_routes.hpp"
#include "open_extraction/http_server/http_server.hpp"

namespace {

using namespace open_extraction;
using esp_relay_driver::RelayPolarity;

constexpr const char *kTag = "app_main";
constexpr TickType_t kAutomationPeriod = pdMS_TO_TICKS(50);

constexpr RelayPolarity collector_relay_polarity() {
#if defined(CONFIG_OPEN_EXTRACTION_COLLECTOR_RELAY_ACTIVE_LOW) &&              \
    CONFIG_OPEN_EXTRACTION_COLLECTOR_RELAY_ACTIVE_LOW
  return RelayPolarity::active_low;
#else
  return RelayPolarity::active_high;
#endif
}

std::string device_uid_string() {
  std::array<std::uint8_t, 6> mac{};
  (void)esp_read_mac(mac.data(), ESP_MAC_WIFI_STA);
  char text[32];
  std::snprintf(text, sizeof(text), "COLLECTOR-%02X%02X%02X%02X%02X%02X",
                mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
  return text;
}

} // namespace

extern "C" void app_main(void) {
  static esp_relay_driver::EspRelayDriver relay({
      .gpio_pin =
          static_cast<gpio_num_t>(CONFIG_OPEN_EXTRACTION_COLLECTOR_RELAY_GPIO),
      .polarity = collector_relay_polarity(),
  });
  static collector_unit::RelayBackedCollectorUnit unit(relay);
  static command_dispatcher::CommandDispatcher dispatcher;
  static event_dispatcher::EventDispatcher event_dispatcher;
  static event_id_generator::EspEventIdGenerator ids;

  const auto uid = event::DeviceUid::from_string(device_uid_string());
  if (!uid) {
    ESP_LOGE(kTag, "invalid device uid");
    return;
  }

  const bool registered =
      dispatcher.register_recipient(*uid, [](const command::Command &command) {
        if (command.command_type() ==
            collector_commands::StartCollector::kCommandType) {
          return unit.start();
        }
        if (command.command_type() ==
            collector_commands::StopCollector::kCommandType) {
          return unit.stop();
        }
        if (command.command_type() ==
            collector_commands::ResetCollector::kCommandType) {
          return unit.reset();
        }
        return false;
      });
  if (!registered) {
    ESP_LOGE(kTag, "failed to register collector command recipient");
    return;
  }

  static collector_service::CollectorService service(
      dispatcher, event_dispatcher, unit, *uid, ids,
      [] {
        return std::chrono::time_point_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now());
      },
      std::chrono::milliseconds{
          CONFIG_OPEN_EXTRACTION_COLLECTOR_START_DELAY_MS},
      std::chrono::milliseconds{CONFIG_OPEN_EXTRACTION_COLLECTOR_RUN_ON_MS});
  static collector_automation::CollectorAutomation automation(service);
  const BaseType_t task_created = xTaskCreate(
      [](void *context) {
        auto &control =
            *static_cast<collector_automation::CollectorAutomation *>(context);
        bool failure_reported = false;
        for (;;) {
          if (control.process()) {
            failure_reported = false;
          } else if (!failure_reported) {
            ESP_LOGE(kTag, "collector automation command failed");
            failure_reported = true;
          }
          vTaskDelay(kAutomationPeriod > 0 ? kAutomationPeriod : 1);
        }
      },
      "collector_auto", 4096, &automation, 5, nullptr);
  if (task_created != pdPASS) {
    ESP_LOGE(kTag, "failed to start collector automation task");
    return;
  }
  static collector_api::CollectorApi api(automation);
  static http_server::HttpServer server(
      {.port = static_cast<std::uint16_t>(CONFIG_OPEN_EXTRACTION_HTTP_PORT)},
      http_routes::make_request_handler(api));

  const std::string error = server.start();
  if (!error.empty()) {
    ESP_LOGE(kTag, "HTTP server failed to start: %s", error.c_str());
    return;
  }
  ESP_LOGI(kTag, "HTTP server listening on port %u",
           static_cast<unsigned>(server.port()));
}
