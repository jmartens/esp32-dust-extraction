cmake_minimum_required(VERSION 3.16)
project(esp_relay_startup_tests LANGUAGES C CXX)

if(NOT DEFINED ENV{IDF_PATH})
    message(FATAL_ERROR "IDF_PATH must point to the ESP-IDF installation")
endif()

set(COMPONENTS_DIR "${CMAKE_CURRENT_LIST_DIR}/../../..")
set(IDF_COMPONENTS "$ENV{IDF_PATH}/components")

enable_testing()
foreach(variant esp32c6 esp32c6_ndebug esp32 esp32_ndebug)
    string(REGEX REPLACE "_ndebug$" "" target "${variant}")
    set(test_name relay_startup_${variant})
    add_executable(${test_name}
        runner.cpp
        test_relay_startup.cpp
        ../test_esp_relay_driver.cpp
        ../../src/esp_relay_driver.cpp
        "${IDF_COMPONENTS}/unity/unity/src/unity.c"
    )
    target_compile_features(${test_name} PRIVATE cxx_std_20)
    target_compile_options(${test_name} PRIVATE -Wall -Wextra -Werror)
    target_compile_definitions(${test_name} PRIVATE
        CONFIG_IDF_TARGET_ESP32C6=$<STREQUAL:${target},esp32c6>
        CONFIG_IDF_TARGET_ESP32=$<STREQUAL:${target},esp32>
    )
    if(variant MATCHES "_ndebug$")
        target_compile_definitions(${test_name} PRIVATE NDEBUG)
    else()
        target_compile_options(${test_name} PRIVATE -UNDEBUG)
    endif()
    target_include_directories(${test_name} PRIVATE
        "${CMAKE_CURRENT_LIST_DIR}"
        "${COMPONENTS_DIR}/esp_relay_driver/include"
        "${COMPONENTS_DIR}/relay/include"
        "${IDF_COMPONENTS}"
    )
    add_test(NAME ${test_name} COMMAND ${test_name})
endforeach()
