#include <array>
#include <cstdio>
#include <cstring>
#include <span>
#include <string>

#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_now.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

#include "bench_protocol.hpp"

namespace {

constexpr const char *kTag = "pairing_bench";
constexpr std::uint8_t kChannel = 6;
constexpr bench::Address kBroadcast{0xff, 0xff, 0xff, 0xff, 0xff, 0xff};

esp_err_t send_packet(std::uint8_t type, const bench::Address &destination) {
  const auto data = bench::packet(type, destination);
  return esp_now_send(kBroadcast.data(), data.data(), data.size());
}

#if CONFIG_BENCH_PAIRING_CONTROLLER

constexpr std::size_t kMaxDevices = 8;
portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
std::array<bench::Address, kMaxDevices> discovered{};
std::array<bench::Address, kMaxDevices> paired{};
std::size_t discovered_count{};
std::size_t paired_count{};

bool contains(const std::array<bench::Address, kMaxDevices> &list,
              std::size_t count, const bench::Address &address) {
  for (std::size_t i = 0; i < count; ++i) {
    if (list[i] == address) {
      return true;
    }
  }
  return false;
}

void receive(const esp_now_recv_info_t *info, const std::uint8_t *data,
             int length) {
  if (!info || !info->src_addr || !data || length < 0 ||
      !bench::valid(std::span(data, static_cast<std::size_t>(length)),
                    bench::kDiscover)) {
    return;
  }
  bench::Address address{};
  std::memcpy(address.data(), info->src_addr, address.size());
  bool accepted;
  portENTER_CRITICAL(&lock);
  if (!contains(discovered, discovered_count, address) &&
      discovered_count < discovered.size()) {
    discovered[discovered_count++] = address;
  }
  accepted = contains(paired, paired_count, address);
  portEXIT_CRITICAL(&lock);
  if (accepted && send_packet(bench::kAccepted, address) != ESP_OK) {
    ESP_LOGW(kTag, "could not send acceptance; will retry on next announcement");
  }
}

esp_err_t load_paired() {
  nvs_handle_t nvs{};
  esp_err_t err = nvs_open("bench_pairing", NVS_READONLY, &nvs);
  if (err == ESP_ERR_NVS_NOT_FOUND) {
    return ESP_OK;
  }
  if (err != ESP_OK) {
    return err;
  }
  std::size_t length = sizeof(paired);
  err = nvs_get_blob(nvs, "paired", paired.data(), &length);
  nvs_close(nvs);
  if (err == ESP_ERR_NVS_NOT_FOUND) {
    return ESP_OK;
  }
  if (err != ESP_OK || length > sizeof(paired) ||
      length % sizeof(bench::Address) != 0) {
    return err == ESP_OK ? ESP_ERR_INVALID_SIZE : err;
  }
  paired_count = length / sizeof(bench::Address);
  return ESP_OK;
}

esp_err_t save_paired(const std::array<bench::Address, kMaxDevices> &list,
                      std::size_t count) {
  nvs_handle_t nvs{};
  esp_err_t err = nvs_open("bench_pairing", NVS_READWRITE, &nvs);
  if (err != ESP_OK) {
    return err;
  }
  err = nvs_set_blob(nvs, "paired", list.data(), count * sizeof(bench::Address));
  if (err == ESP_OK) {
    err = nvs_commit(nvs);
  }
  nvs_close(nvs);
  return err;
}

esp_err_t root(httpd_req_t *request) {
  std::array<bench::Address, kMaxDevices> devices{};
  std::array<bench::Address, kMaxDevices> accepted{};
  std::size_t count;
  std::size_t accepted_count;
  portENTER_CRITICAL(&lock);
  devices = discovered;
  accepted = paired;
  count = discovered_count;
  accepted_count = paired_count;
  portEXIT_CRITICAL(&lock);

  std::string html =
      "<!doctype html><meta name='viewport' content='width=device-width'>"
      "<meta http-equiv='refresh' content='5'><title>Pairing bench</title>"
      "<h1>Pairing bench controller</h1><p><strong>Development only: "
      "unencrypted, unauthenticated, open network. Do not connect equipment."
      "</strong></p><p>Discovery does not imply acceptance.</p>";
  if (count == 0) {
    html += "<p>No sensor announcements received yet.</p>";
  }
  for (std::size_t i = 0; i < count; ++i) {
    const auto &a = devices[i];
    char mac[13];
    std::snprintf(mac, sizeof(mac), "%02X%02X%02X%02X%02X%02X",
                  static_cast<unsigned>(a[0]), static_cast<unsigned>(a[1]),
                  static_cast<unsigned>(a[2]), static_cast<unsigned>(a[3]),
                  static_cast<unsigned>(a[4]), static_cast<unsigned>(a[5]));
    html += "<p>Sensor ";
    html += mac;
    if (contains(accepted, accepted_count, a)) {
      html += " - accepted on controller</p>";
    } else {
      html += "<form method='post' action='/accept'>"
              "<input type='hidden' name='mac' value='";
      html += mac;
      html += "'><button type='submit'>Accept</button></form></p>";
    }
  }
  return httpd_resp_send(request, html.c_str(), HTTPD_RESP_USE_STRLEN);
}

esp_err_t accept(httpd_req_t *request) {
  if (request->content_len != 16) {
    return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Invalid request");
  }
  char body[17]{};
  int received = 0;
  while (received < request->content_len) {
    const int n = httpd_req_recv(request, body + received,
                                 request->content_len - received);
    if (n <= 0) {
      return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Read failed");
    }
    received += n;
  }
  for (int i = 4; i < request->content_len; ++i) {
    if (!((body[i] >= '0' && body[i] <= '9') ||
          (body[i] >= 'A' && body[i] <= 'F'))) {
      return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Invalid address");
    }
  }
  unsigned int bytes[6]{};
  int consumed{};
  if (std::sscanf(body, "mac=%2x%2x%2x%2x%2x%2x%n", &bytes[0],
                  &bytes[1], &bytes[2], &bytes[3], &bytes[4], &bytes[5],
                  &consumed) != 6 || consumed != request->content_len) {
    return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Invalid address");
  }
  bench::Address address{};
  for (std::size_t i = 0; i < address.size(); ++i) {
    address[i] = static_cast<std::uint8_t>(bytes[i]);
  }
  std::array<bench::Address, kMaxDevices> next{};
  std::size_t count;
  bool found;
  portENTER_CRITICAL(&lock);
  found = contains(discovered, discovered_count, address);
  next = paired;
  count = paired_count;
  portEXIT_CRITICAL(&lock);
  if (!found) {
    return httpd_resp_send_err(request, HTTPD_404_NOT_FOUND, "Device not discovered");
  }
  if (!contains(next, count, address)) {
    if (count == next.size()) {
      return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                 "Pairing list full");
    }
    next[count++] = address;
    if (save_paired(next, count) != ESP_OK) {
      return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                 "Could not persist acceptance");
    }
    portENTER_CRITICAL(&lock);
    paired = next;
    paired_count = count;
    portEXIT_CRITICAL(&lock);
  }
  if (send_packet(bench::kAccepted, address) != ESP_OK) {
    ESP_LOGW(kTag, "acceptance send failed; next announcement will retry");
  }
  httpd_resp_set_status(request, "303 See Other");
  httpd_resp_set_hdr(request, "Location", "/");
  return httpd_resp_send(request, nullptr, 0);
}

esp_err_t start_ui() {
  httpd_config_t config = HTTPD_DEFAULT_CONFIG();
  httpd_handle_t server{};
  esp_err_t err = httpd_start(&server, &config);
  if (err != ESP_OK) {
    return err;
  }
  httpd_uri_t home{};
  home.uri = "/";
  home.method = HTTP_GET;
  home.handler = root;
  httpd_uri_t accept_uri{};
  accept_uri.uri = "/accept";
  accept_uri.method = HTTP_POST;
  accept_uri.handler = accept;
  err = httpd_register_uri_handler(server, &home);
  if (err == ESP_OK) {
    err = httpd_register_uri_handler(server, &accept_uri);
  }
  if (err != ESP_OK) {
    httpd_stop(server);
  }
  return err;
}

#else

bench::Address local_address{};
bool announced_acceptance{};

void receive(const esp_now_recv_info_t *, const std::uint8_t *data, int length) {
  if (!data || length < 0 ||
      !bench::addressed_to(std::span(data, static_cast<std::size_t>(length)),
                           local_address)) {
    return;
  }
  if (!announced_acceptance) {
    announced_acceptance = true;
    ESP_LOGW(kTag, "controller accepted this sensor (UNAUTHENTICATED TEST)");
  }
}

void announce(void *) {
  for (;;) {
    if (send_packet(bench::kDiscover, {}) != ESP_OK) {
      ESP_LOGW(kTag, "announcement failed");
    }
    vTaskDelay(pdMS_TO_TICKS(2000));
  }
}

#endif

} // namespace

extern "C" void app_main() {
  ESP_LOGW(kTag, "INSECURE BENCH TEST ONLY; disconnect equipment");
  ESP_ERROR_CHECK(nvs_flash_init());
#if CONFIG_BENCH_PAIRING_CONTROLLER
  ESP_ERROR_CHECK(load_paired());
#endif
  ESP_ERROR_CHECK(esp_netif_init());
  ESP_ERROR_CHECK(esp_event_loop_create_default());
#if CONFIG_BENCH_PAIRING_CONTROLLER
  if (!esp_netif_create_default_wifi_ap()) {
    ESP_LOGE(kTag, "failed to create AP interface");
    return;
  }
#else
  if (!esp_netif_create_default_wifi_sta()) {
    ESP_LOGE(kTag, "failed to create station interface");
    return;
  }
#endif
  wifi_init_config_t wifi_init = WIFI_INIT_CONFIG_DEFAULT();
  ESP_ERROR_CHECK(esp_wifi_init(&wifi_init));
  ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
#if CONFIG_BENCH_PAIRING_CONTROLLER
  ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));
  wifi_config_t config{};
  std::memcpy(config.ap.ssid, "OpenExtraction-BENCH", sizeof("OpenExtraction-BENCH"));
  config.ap.ssid_len = sizeof("OpenExtraction-BENCH") - 1;
  config.ap.channel = kChannel;
  config.ap.max_connection = 4;
  config.ap.authmode = WIFI_AUTH_OPEN;
  ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &config));
#else
  ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
#endif
  ESP_ERROR_CHECK(esp_wifi_start());
#if !CONFIG_BENCH_PAIRING_CONTROLLER
  ESP_ERROR_CHECK(esp_wifi_set_channel(kChannel, WIFI_SECOND_CHAN_NONE));
  ESP_ERROR_CHECK(esp_wifi_get_mac(WIFI_IF_STA, local_address.data()));
#endif
  ESP_ERROR_CHECK(esp_now_init());
  esp_now_peer_info_t peer{};
  std::memcpy(peer.peer_addr, kBroadcast.data(), kBroadcast.size());
  peer.channel = kChannel;
#if CONFIG_BENCH_PAIRING_CONTROLLER
  peer.ifidx = WIFI_IF_AP;
#else
  peer.ifidx = WIFI_IF_STA;
#endif
  ESP_ERROR_CHECK(esp_now_add_peer(&peer));
  ESP_ERROR_CHECK(esp_now_register_recv_cb(receive));
#if CONFIG_BENCH_PAIRING_CONTROLLER
  ESP_ERROR_CHECK(start_ui());
  ESP_LOGW(kTag, "Connect to open OpenExtraction-BENCH, visit http://192.168.4.1/");
#else
  if (xTaskCreate(announce, "announce", 3072, nullptr, 5, nullptr) != pdPASS) {
    ESP_LOGE(kTag, "failed to start announcements");
    return;
  }
  ESP_LOGI(kTag, "announcing simulated sensor on channel %u", kChannel);
#endif
}
