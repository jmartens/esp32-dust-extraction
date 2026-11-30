#pragma once

constexpr int ESP_OK = 0;
constexpr int ESP_ERR_INVALID_ARG = 0x102;

struct EspError {
  int code;
};

#if defined(NDEBUG)
#define ESP_ERROR_CHECK(expression) (void)(expression)
#else
#define ESP_ERROR_CHECK(expression)                                            \
  do {                                                                         \
    const int error = (expression);                                            \
    if (error != ESP_OK) {                                                     \
      throw EspError{error};                                                   \
    }                                                                          \
  } while (false)
#endif
