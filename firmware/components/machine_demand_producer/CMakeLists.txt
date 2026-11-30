idf_component_register(
    SRCS "src/machine_demand_producer.cpp"
    INCLUDE_DIRS "include"
    REQUIRES
        current_sensor
        machine_demand_source
        machine_demand_events
        machine_demand_threshold
        machine_sensor_fault_service
)
