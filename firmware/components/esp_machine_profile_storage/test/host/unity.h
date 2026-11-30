#pragma once

#include "unity/unity/src/unity.h"

#include <vector>

struct TestEntry {
  const char *name;
  void (*function)();
  int line;
};

inline std::vector<TestEntry> &registered_tests() {
  static std::vector<TestEntry> entries;
  return entries;
}

struct TestRegistration {
  TestRegistration(const char *name, void (*function)(), int line) {
    registered_tests().push_back({name, function, line});
  }
};

#define CONCAT_IMPL(a, b) a##b
#define CONCAT(a, b) CONCAT_IMPL(a, b)
#define TEST_CASE(name, tags)                                                  \
  static void CONCAT(test_, __LINE__)();                                       \
  static TestRegistration CONCAT(registration_, __LINE__)(                     \
      name, CONCAT(test_, __LINE__), __LINE__);                                \
  static void CONCAT(test_, __LINE__)()
