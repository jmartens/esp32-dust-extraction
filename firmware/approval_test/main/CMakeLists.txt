idf_component_register(
    SRCS "main.cpp"
    PRIV_REQUIRES
        console
        nvs_flash
        esp_system
        controller_configuration_service
        machine_profile_storage
        esp_machine_profile_storage
)
