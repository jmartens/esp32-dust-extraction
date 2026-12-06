idf_component_register(
    SRCS "main.cpp"
    PRIV_REQUIRES
        console
        current_sensor
        event
        event_dispatcher
        event_id_generator
        machine_demand_producer
        machine_demand_threshold
        machine_sensor_fault_service
        log
)
