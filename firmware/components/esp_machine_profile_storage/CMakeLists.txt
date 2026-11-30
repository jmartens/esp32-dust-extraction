idf_component_register(
    SRCS "src/esp_machine_profile_storage.cpp"
    INCLUDE_DIRS "include"
    REQUIRES machine_profile_storage
    PRIV_REQUIRES nvs_flash
)
