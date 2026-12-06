idf_component_register(
    SRCS "main.cpp"
    PRIV_REQUIRES esp_wifi esp_event esp_netif esp_http_server nvs_flash
                  esp_timer freertos log
)
