cmake_minimum_required(VERSION 3.16)
project(esp_adc_driver_host_tests LANGUAGES CXX)

enable_testing()

add_executable(esp_adc_driver_host_tests
    ../../src/esp_adc_driver.cpp
    fake_idf.cpp
    test_esp_adc_driver_host.cpp
)
target_include_directories(esp_adc_driver_host_tests BEFORE PRIVATE
    fake_include
    ../../include
    ../../../adc/include
)
target_compile_features(esp_adc_driver_host_tests PRIVATE cxx_std_20)
target_compile_definitions(esp_adc_driver_host_tests PRIVATE NDEBUG)

add_test(NAME esp_adc_driver_host_tests COMMAND esp_adc_driver_host_tests)
