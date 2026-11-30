#pragma once

#include <string>
#include <string_view>
#include <utility>

#include "open_extraction/command/command.hpp"

namespace open_extraction::collector_commands {

class ResetCollector final : public command::Command {
public:
  static constexpr std::string_view kCommandType{"collector.reset"};

  ResetCollector(command::CommandId id, command::DeviceUid target,
                 command::Timestamp timestamp)
      : Command({.id = std::move(id),
                 .type = command::CommandType::from_string(
                             std::string(kCommandType))
                             .value(),
                 .target = std::move(target),
                 .timestamp = timestamp}) {}

  [[nodiscard]] command::SerializedPayload serialize_payload() const override {
    return {};
  }
};

} // namespace open_extraction::collector_commands
