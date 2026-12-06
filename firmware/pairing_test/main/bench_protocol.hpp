#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace bench {

using Address = std::array<std::uint8_t, 6>;
inline constexpr std::size_t kPacketSize = 11;
inline constexpr std::uint8_t kDiscover = 1;
inline constexpr std::uint8_t kAccepted = 2;

inline std::array<std::uint8_t, kPacketSize> packet(std::uint8_t type,
                                                   const Address &destination) {
  std::array<std::uint8_t, kPacketSize> result{'O', 'E', 'B', 1, type};
  for (std::size_t i = 0; i < destination.size(); ++i) {
    result[5 + i] = destination[i];
  }
  return result;
}

inline bool valid(std::span<const std::uint8_t> data, std::uint8_t type) {
  return data.size() == kPacketSize && data[0] == 'O' && data[1] == 'E' &&
         data[2] == 'B' && data[3] == 1 && data[4] == type;
}

inline bool addressed_to(std::span<const std::uint8_t> data,
                         const Address &destination) {
  if (!valid(data, kAccepted)) {
    return false;
  }
  for (std::size_t i = 0; i < destination.size(); ++i) {
    if (data[5 + i] != destination[i]) {
      return false;
    }
  }
  return true;
}

} // namespace bench
