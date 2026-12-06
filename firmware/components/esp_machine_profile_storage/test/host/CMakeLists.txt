cmake_minimum_required(VERSION 3.16)
project(esp_machine_profile_storage_tests LANGUAGES C CXX)

if(NOT DEFINED ENV{IDF_PATH})
    message(FATAL_ERROR "IDF_PATH must point to the ESP-IDF installation")
endif()

set(COMPONENTS_DIR "${CMAKE_CURRENT_LIST_DIR}/../../..")
set(CONFIG_SERVICE_DIR
    "${COMPONENTS_DIR}/controller_configuration_service"
)
set(DEMAND_THRESHOLD_DIR
    "${COMPONENTS_DIR}/machine_demand_threshold"
)
set(IDF_COMPONENTS "$ENV{IDF_PATH}/components")
add_executable(esp_machine_profile_storage_tests
    runner.cpp
    ../test_esp_machine_profile_storage.cpp
    ../../src/esp_machine_profile_storage.cpp
    "${COMPONENTS_DIR}/../approval_test/main/main.cpp"
    "${COMPONENTS_DIR}/machine_profile_storage/src/machine_profile_storage.cpp"
    "${CONFIG_SERVICE_DIR}/src/controller_configuration_service.cpp"
    "${DEMAND_THRESHOLD_DIR}/src/demand_threshold_evaluator.cpp"
    "${COMPONENTS_DIR}/event/src/event.cpp"
    "${IDF_COMPONENTS}/unity/unity/src/unity.c"
)
target_compile_features(esp_machine_profile_storage_tests PRIVATE cxx_std_20)
target_compile_options(esp_machine_profile_storage_tests PRIVATE
    -Wall -Wextra -Werror
)
target_include_directories(esp_machine_profile_storage_tests PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}"
    "${COMPONENTS_DIR}/esp_machine_profile_storage/include"
    "${COMPONENTS_DIR}/machine_profile_storage/include"
    "${COMPONENTS_DIR}/controller_configuration_service/include"
    "${COMPONENTS_DIR}/machine_demand_source/include"
    "${COMPONENTS_DIR}/machine_demand_threshold/include"
    "${COMPONENTS_DIR}/event/include"
    "${IDF_COMPONENTS}"
    "${IDF_COMPONENTS}/nvs_flash/include"
    "${IDF_COMPONENTS}/esp_common/include"
)
enable_testing()
add_test(
    NAME esp_machine_profile_storage
    COMMAND esp_machine_profile_storage_tests
)
