idf_component_register(
    SRCS "src/collector_automation.cpp"
    INCLUDE_DIRS "include"
    REQUIRES collector_api collector_service demand_aggregator event
)
