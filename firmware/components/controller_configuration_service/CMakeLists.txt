idf_component_register(
    SRCS "src/controller_configuration_service.cpp"
    INCLUDE_DIRS "include"
    REQUIRES machine_demand_source machine_demand_threshold
    PRIV_REQUIRES event
)
