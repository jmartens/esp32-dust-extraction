cmake_minimum_required(VERSION 3.16)

file(MAKE_DIRECTORY "${TEST_DIR}")
if(CHIP_TARGET STREQUAL esp32c6)
    set(c6_default y)
    set(expected_pin 23)
else()
    set(c6_default n)
    set(expected_pin 26)
endif()
file(WRITE "${TEST_DIR}/Kconfig"
    "config IDF_TARGET_ESP32C6\n"
    "    bool\n"
    "    default ${c6_default}\n\n"
    "source \"${RELAY_KCONFIG}\"\n"
)

set(expected_polarity ACTIVE_HIGH)
set(other_polarity ACTIVE_LOW)
set(saved_config "")
if(SCENARIO STREQUAL override)
    set(expected_pin 22)
    set(expected_polarity ACTIVE_LOW)
    set(other_polarity ACTIVE_HIGH)
    set(saved_config
        "CONFIG_OPEN_EXTRACTION_COLLECTOR_RELAY_GPIO=22\n"
        "# CONFIG_OPEN_EXTRACTION_COLLECTOR_RELAY_ACTIVE_HIGH is not set\n"
        "CONFIG_OPEN_EXTRACTION_COLLECTOR_RELAY_ACTIVE_LOW=y\n"
    )
elseif(SCENARIO STREQUAL legacy)
    set(expected_pin 26)
    set(saved_config
        "CONFIG_OPEN_EXTRACTION_COLLECTOR_RELAY_GPIO=26\n"
        "CONFIG_OPEN_EXTRACTION_COLLECTOR_RELAY_ACTIVE_HIGH=y\n"
    )
elseif(NOT SCENARIO STREQUAL defaults)
    message(FATAL_ERROR "Unknown relay Kconfig scenario: ${SCENARIO}")
endif()
string(JOIN "" saved_config ${saved_config})
file(WRITE "${TEST_DIR}/sdkconfig" "${saved_config}")
file(REMOVE "${TEST_DIR}/sdkconfig.h")

execute_process(
    COMMAND "${IDF_PYTHON}" -m kconfgen
        --kconfig "${TEST_DIR}/Kconfig"
        --config "${TEST_DIR}/sdkconfig"
        --output header "${TEST_DIR}/sdkconfig.h"
    RESULT_VARIABLE config_status
    OUTPUT_VARIABLE config_output
    ERROR_VARIABLE config_error
)
if(NOT config_status EQUAL 0)
    message(FATAL_ERROR
        "IDF Kconfig generation failed (${config_status}):\n"
        "${config_output}\n${config_error}"
    )
endif()
file(STRINGS "${TEST_DIR}/sdkconfig.h" pin_setting
    REGEX "^#define CONFIG_OPEN_EXTRACTION_COLLECTOR_RELAY_GPIO "
)
if(NOT pin_setting STREQUAL
    "#define CONFIG_OPEN_EXTRACTION_COLLECTOR_RELAY_GPIO ${expected_pin}")
    message(FATAL_ERROR "Unexpected relay GPIO: ${pin_setting}")
endif()
set(relay_symbol "CONFIG_OPEN_EXTRACTION_COLLECTOR_RELAY")
file(STRINGS "${TEST_DIR}/sdkconfig.h" polarity_setting
    REGEX "^#define ${relay_symbol}_${expected_polarity} "
)
set(expected_setting "#define ${relay_symbol}_${expected_polarity} 1")
if(NOT polarity_setting STREQUAL expected_setting)
    message(FATAL_ERROR "Unexpected relay polarity: ${polarity_setting}")
endif()
file(STRINGS "${TEST_DIR}/sdkconfig.h" wrong_polarity
    REGEX "^#define ${relay_symbol}_${other_polarity} "
)
if(wrong_polarity)
    message(FATAL_ERROR "Unexpected second relay polarity: ${wrong_polarity}")
endif()
message(STATUS
    "${CHIP_TARGET}/${SCENARIO}: GPIO${expected_pin}, ${expected_polarity}"
)
