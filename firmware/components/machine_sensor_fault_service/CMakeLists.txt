idf_component_register(
    SRCS "src/machine_sensor_fault_service.cpp"
    INCLUDE_DIRS "include"
    REQUIRES event event_dispatcher machine_demand_events
)
