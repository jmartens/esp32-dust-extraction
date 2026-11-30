#include <chrono>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "unity.h"

#include "open_extraction/collector_automation/collector_automation.hpp"
#include "open_extraction/collector_commands/reset_collector.hpp"
#include "open_extraction/collector_commands/start_collector.hpp"
#include "open_extraction/collector_commands/stop_collector.hpp"

namespace {

using namespace open_extraction;
using collector_unit::CollectorState;
using event::DeviceUid;
using event::EventId;
using event::Timestamp;

class Unit final : public collector_unit::ICollectorUnit {
public:
  bool start() override {
    current = CollectorState::running;
    return true;
  }
  bool stop() override {
    current = CollectorState::stopped;
    return true;
  }
  bool reset() override {
    current = CollectorState::stopped;
    return true;
  }
  CollectorState state() const override { return current; }
  collector_unit::CollectorDiagnostics diagnostics() const override {
    return {};
  }
  std::span<const collector_unit::CollectorCapability>
  capabilities() const override {
    return {};
  }

  CollectorState current = CollectorState::stopped;
};

class Ids final : public event::EventIdGenerator {
public:
  EventId generate() override {
    return EventId::from_string("ea290ba8-5255-4c7f-9fc6-9a1b94d5a742").value();
  }
};

struct Fixture {
  const DeviceUid collector =
      DeviceUid::from_string("COLLECTOR-58BF25A77109").value();
  const DeviceUid machine1 =
      DeviceUid::from_string("MACHINE-58BF25A77101").value();
  const DeviceUid machine2 =
      DeviceUid::from_string("MACHINE-58BF25A77102").value();
  command_dispatcher::CommandDispatcher dispatcher;
  event_dispatcher::EventDispatcher events;
  Unit unit;
  Ids ids;
  Timestamp now{std::chrono::milliseconds(0)};
  std::vector<std::string> commands;
  bool fail_start = false;
  collector_service::CollectorService service{dispatcher,
                                              events,
                                              unit,
                                              collector,
                                              ids,
                                              [this] { return now; },
                                              std::chrono::milliseconds(1000),
                                              std::chrono::milliseconds(10000)};
  collector_automation::CollectorAutomation control{service};

  Fixture() {
    TEST_ASSERT_TRUE(dispatcher.register_recipient(
        collector, [this](const command::Command &command) {
          commands.emplace_back(command.command_type());
          if (command.command_type() ==
              collector_commands::StartCollector::kCommandType) {
            return !fail_start && unit.start();
          }
          if (command.command_type() ==
              collector_commands::StopCollector::kCommandType) {
            return unit.stop();
          }
          if (command.command_type() ==
              collector_commands::ResetCollector::kCommandType) {
            return unit.reset();
          }
          return false;
        }));
  }
};

} // namespace

TEST_CASE("automation aggregates distinct machine units and applies timers",
          "[collector_automation]") {
  Fixture f;
  TEST_ASSERT_TRUE(f.control.demand_started(f.machine1, "saw"));
  TEST_ASSERT_TRUE(f.control.demand_started(f.machine2, "saw"));
  TEST_ASSERT_TRUE(f.control.demand_started(f.machine1, "saw"));
  f.now += std::chrono::milliseconds(999);
  TEST_ASSERT_TRUE(f.control.process());
  TEST_ASSERT_EQUAL_UINT(0, f.commands.size());
  f.now += std::chrono::milliseconds(1);
  TEST_ASSERT_TRUE(f.control.process());
  TEST_ASSERT_EQUAL_UINT(1, f.commands.size());
  TEST_ASSERT_EQUAL_STRING("collector.start", f.commands[0].c_str());

  TEST_ASSERT_TRUE(f.control.demand_stopped(f.machine1, "saw"));
  TEST_ASSERT_TRUE(f.control.demand_stopped(f.machine1, "saw"));
  f.now += std::chrono::milliseconds(20000);
  TEST_ASSERT_TRUE(f.control.process());
  TEST_ASSERT_TRUE(f.control.demand_active());
  TEST_ASSERT_EQUAL_UINT(1, f.commands.size());

  TEST_ASSERT_TRUE(f.control.demand_stopped(f.machine2, "saw"));
  f.now += std::chrono::milliseconds(9999);
  TEST_ASSERT_TRUE(f.control.process());
  TEST_ASSERT_EQUAL_UINT(1, f.commands.size());
  f.now += std::chrono::milliseconds(1);
  TEST_ASSERT_TRUE(f.control.process());
  TEST_ASSERT_EQUAL_UINT(2, f.commands.size());
  TEST_ASSERT_EQUAL_STRING("collector.stop", f.commands[1].c_str());
  TEST_ASSERT_EQUAL_INT(static_cast<int>(CollectorState::stopped),
                        static_cast<int>(f.control.state()));
}

TEST_CASE("renewed demand cancels a pending stop and restarts run-on",
          "[collector_automation]") {
  Fixture f;
  TEST_ASSERT_TRUE(f.control.demand_started(f.machine1, "saw"));
  f.now += std::chrono::milliseconds(1000);
  TEST_ASSERT_TRUE(f.control.process());
  TEST_ASSERT_TRUE(f.control.demand_stopped(f.machine1, "saw"));
  f.now += std::chrono::milliseconds(9000);
  TEST_ASSERT_TRUE(f.control.demand_started(f.machine1, "sander"));
  f.now += std::chrono::milliseconds(20000);
  TEST_ASSERT_TRUE(f.control.process());
  TEST_ASSERT_EQUAL_UINT(1, f.commands.size());
  TEST_ASSERT_TRUE(f.control.demand_stopped(f.machine1, "sander"));
  f.now += std::chrono::milliseconds(10000);
  TEST_ASSERT_TRUE(f.control.process());
  TEST_ASSERT_EQUAL_UINT(2, f.commands.size());
}

TEST_CASE("override keeps demand and resumes automatic operation",
          "[collector_automation]") {
  Fixture f;
  TEST_ASSERT_TRUE(
      f.control.request_mode(collector_unit::CollectorMode::forced_off));
  TEST_ASSERT_TRUE(f.control.demand_started(f.machine1, "saw"));
  TEST_ASSERT_TRUE(f.control.demand_suppressed());
  TEST_ASSERT_EQUAL_UINT(0, f.commands.size());
  TEST_ASSERT_TRUE(
      f.control.request_mode(collector_unit::CollectorMode::automatic));
  TEST_ASSERT_EQUAL_UINT(1, f.commands.size());
  TEST_ASSERT_FALSE(f.control.demand_suppressed());
}

TEST_CASE("ended demand cancels delayed start", "[collector_automation]") {
  Fixture f;
  TEST_ASSERT_TRUE(f.control.demand_started(f.machine1, "saw"));
  f.now += std::chrono::milliseconds(500);
  TEST_ASSERT_TRUE(f.control.demand_stopped(f.machine1, "saw"));
  f.now += std::chrono::milliseconds(1000);
  TEST_ASSERT_TRUE(f.control.process());
  TEST_ASSERT_EQUAL_UINT(0, f.commands.size());
}

TEST_CASE("automation latches failure until reset and reevaluates demand",
          "[collector_automation]") {
  Fixture f;
  f.fail_start = true;
  TEST_ASSERT_TRUE(f.control.demand_started(f.machine1, "saw"));
  f.now += std::chrono::milliseconds(1000);
  TEST_ASSERT_FALSE(f.control.process());
  TEST_ASSERT_EQUAL_INT(static_cast<int>(CollectorState::faulted),
                        static_cast<int>(f.control.state()));
  TEST_ASSERT_EQUAL_UINT(1, f.commands.size());
  f.fail_start = false;
  for (int i = 0; i < 5; ++i) {
    TEST_ASSERT_FALSE(f.control.process());
  }
  TEST_ASSERT_EQUAL_UINT(1, f.commands.size());
  TEST_ASSERT_TRUE(f.control.request_reset());
  TEST_ASSERT_EQUAL_UINT(3, f.commands.size());
  TEST_ASSERT_EQUAL_STRING("collector.reset", f.commands[1].c_str());
  TEST_ASSERT_EQUAL_STRING("collector.start", f.commands[2].c_str());
  TEST_ASSERT_EQUAL_INT(static_cast<int>(CollectorState::running),
                        static_cast<int>(f.control.state()));
}
