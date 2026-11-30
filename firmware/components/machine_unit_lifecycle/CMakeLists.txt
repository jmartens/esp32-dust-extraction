idf_component_register(
    SRCS "src/machine_unit_lifecycle.cpp"
    INCLUDE_DIRS "include"
    REQUIRES machine_demand_startup demand_aggregator
)
