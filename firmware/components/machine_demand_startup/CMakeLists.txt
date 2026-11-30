idf_component_register(
    SRCS "src/machine_demand_startup.cpp"
    INCLUDE_DIRS "include"
    REQUIRES controller_configuration_service machine_demand_producer
        machine_sensor_fault_service
)
