#include "unity.h"

void setUp() {}
void tearDown() {}

int main() {
  UNITY_BEGIN();
  for (const auto &test : registered_tests()) {
    UnityDefaultTestRun(test.function, test.name, test.line);
  }
  return UNITY_END();
}
