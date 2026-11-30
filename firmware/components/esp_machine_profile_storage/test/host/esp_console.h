#pragma once

#include "esp_err.h"
#include <cstddef>
#include <cstdint>
#include <cstdlib>

#undef ESP_ERROR_CHECK
#define ESP_ERROR_CHECK(expression)                                            \
  do {                                                                         \
    if ((expression) != ESP_OK) {                                              \
      std::abort();                                                            \
    }                                                                          \
  } while (false)

typedef struct esp_console_repl_t {
  int unused;
} esp_console_repl_t;

typedef struct {
  std::uint32_t max_history_len;
  const char *history_save_path;
  std::uint32_t task_stack_size;
  std::uint32_t task_priority;
  std::int32_t task_core_id;
  const char *prompt;
  std::size_t max_cmdline_length;
  std::size_t max_cmdline_args;
} esp_console_repl_config_t;

typedef int (*esp_console_cmd_func_t)(int, char **);
typedef int (*esp_console_cmd_func_with_context_t)(void *, int, char **);

typedef struct {
  const char *command;
  const char *help;
  const char *hint;
  esp_console_cmd_func_t func;
  void *argtable;
  esp_console_cmd_func_with_context_t func_w_context;
  void *context;
} esp_console_cmd_t;

#define ESP_CONSOLE_REPL_CONFIG_DEFAULT()                                      \
  {32, nullptr, 4096, 2, -1, nullptr, 0, 0}

extern "C" esp_err_t
esp_console_new_repl_stdio(const esp_console_repl_config_t *,
                           esp_console_repl_t **);
extern "C" esp_err_t esp_console_register_help_command();
extern "C" esp_err_t esp_console_cmd_register(const esp_console_cmd_t *);
extern "C" esp_err_t esp_console_start_repl(esp_console_repl_t *);
