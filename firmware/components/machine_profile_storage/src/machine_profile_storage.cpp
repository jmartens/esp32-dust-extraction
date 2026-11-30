#include "open_extraction/machine_profile_storage/machine_profile_storage.hpp"

#include <bit>
#include <chrono>
#include <cstdio>
#include <limits>
#include <string>

namespace open_extraction::machine_profile_storage {
namespace {

using controller_configuration_service::MachineUnitIdentity;
using controller_configuration_service::MachineUnitProfile;
using Bytes = std::vector<std::uint8_t>;

static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559);
static_assert(sizeof(std::chrono::milliseconds::rep) >= sizeof(std::int64_t));

std::string key_for(const MachineUnitIdentity identity) {
  std::uint64_t hash = 14695981039346656037ULL;
  const auto add_byte = [&hash](const std::uint8_t byte) {
    hash ^= byte;
    hash *= 1099511628211ULL;
  };
  for (const auto part : {identity.device_uid, identity.unit_id}) {
    add_byte(static_cast<std::uint8_t>(part.size() & 0xffU));
    add_byte(static_cast<std::uint8_t>(part.size() >> 8U));
    for (const char c : part) {
      add_byte(static_cast<std::uint8_t>(c));
    }
  }
  char key[16];
  std::snprintf(key, sizeof(key), "p%014llx",
                static_cast<unsigned long long>(hash & 0x00ffffffffffffffULL));
  return key;
}

void append(Bytes &bytes, std::uint64_t value, const unsigned count) {
  for (unsigned i = 0; i < count; ++i) {
    bytes.push_back(static_cast<std::uint8_t>(value & 0xffU));
    value >>= 8U;
  }
}

bool take(const Bytes &bytes, std::size_t &offset, const unsigned count,
          std::uint64_t &value) {
  if (offset > bytes.size() || bytes.size() - offset < count) {
    return false;
  }
  value = 0;
  for (unsigned i = 0; i < count; ++i) {
    value |= static_cast<std::uint64_t>(bytes[offset++]) << (8U * i);
  }
  return true;
}

bool decode(const Bytes &bytes, const MachineUnitIdentity identity,
            MachineUnitProfile &profile) {
  std::size_t offset = 0;
  std::uint64_t version, size, calibrated, factor, start, stop, debounce;
  if (!take(bytes, offset, 1, version) || version != 1) {
    return false;
  }
  for (const auto part : {identity.device_uid, identity.unit_id}) {
    if (!take(bytes, offset, 2, size) || size != part.size() ||
        size > bytes.size() - offset) {
      return false;
    }
    for (const char c : part) {
      if (bytes[offset++] != static_cast<std::uint8_t>(c)) {
        return false;
      }
    }
  }
  if (!take(bytes, offset, 1, calibrated) || calibrated > 1 ||
      !take(bytes, offset, 4, factor) || !take(bytes, offset, 4, start) ||
      !take(bytes, offset, 4, stop) || !take(bytes, offset, 8, debounce) ||
      debounce > static_cast<std::uint64_t>(
                     std::numeric_limits<std::int64_t>::max()) ||
      offset != bytes.size()) {
    return false;
  }
  profile = {{calibrated != 0,
              std::bit_cast<float>(static_cast<std::uint32_t>(factor))},
             {std::bit_cast<float>(static_cast<std::uint32_t>(start)),
              std::bit_cast<float>(static_cast<std::uint32_t>(stop)),
              std::chrono::milliseconds{static_cast<std::int64_t>(debounce)}}};
  return true;
}

} // namespace

ProfileStorageResult
MachineProfileStorage::load(const MachineUnitIdentity identity,
                            MachineUnitProfile &profile) const {
  if (!controller_configuration_service::is_valid(identity)) {
    return ProfileStorageResult::error;
  }
  Bytes bytes;
  const auto result = blobs_.read(key_for(identity), bytes);
  if (result != ProfileStorageResult::success) {
    return result;
  }
  MachineUnitProfile decoded{};
  if (!decode(bytes, identity, decoded)) {
    return ProfileStorageResult::error;
  }
  profile = decoded;
  return ProfileStorageResult::success;
}

ProfileStorageResult
MachineProfileStorage::save(const MachineUnitIdentity identity,
                            const MachineUnitProfile &profile) {
  if (!controller_configuration_service::is_valid(identity) ||
      !controller_configuration_service::is_valid(profile)) {
    return ProfileStorageResult::error;
  }
  const auto key = key_for(identity);
  Bytes existing;
  const auto result = blobs_.read(key, existing);
  if (result == ProfileStorageResult::success) {
    MachineUnitProfile ignored{};
    if (!decode(existing, identity, ignored)) {
      return ProfileStorageResult::error;
    }
  } else if (result != ProfileStorageResult::not_found) {
    return ProfileStorageResult::error;
  }

  Bytes bytes;
  bytes.reserve(26 + identity.device_uid.size() + identity.unit_id.size());
  append(bytes, 1, 1);
  for (const auto part : {identity.device_uid, identity.unit_id}) {
    append(bytes, part.size(), 2);
    for (const char c : part) {
      bytes.push_back(static_cast<std::uint8_t>(c));
    }
  }
  append(bytes, profile.calibration.calibrated ? 1 : 0, 1);
  append(bytes, std::bit_cast<std::uint32_t>(profile.calibration.factor), 4);
  append(bytes,
         std::bit_cast<std::uint32_t>(profile.threshold.start_threshold_amps),
         4);
  append(bytes,
         std::bit_cast<std::uint32_t>(profile.threshold.stop_threshold_amps),
         4);
  append(
      bytes,
      static_cast<std::uint64_t>(profile.threshold.debounce_duration->count()),
      8);
  return blobs_.write(key, bytes);
}

ProfileStorageResult MachineUnitApprovalStorage::load(
    controller_configuration_service::ApprovedMachineUnits &units) const {
  Bytes bytes;
  const auto result = blobs_.read("unit_approvals", bytes);
  if (result != ProfileStorageResult::success) {
    return result;
  }
  std::size_t offset = 0;
  std::uint64_t version, count;
  if (!take(bytes, offset, 1, version) || version != 1 ||
      !take(bytes, offset, 2, count)) {
    return ProfileStorageResult::error;
  }
  controller_configuration_service::ApprovedMachineUnits loaded;
  for (std::uint64_t i = 0; i < count; ++i) {
    std::string parts[2];
    for (auto &part : parts) {
      std::uint64_t size;
      if (!take(bytes, offset, 2, size) || size > bytes.size() - offset) {
        return ProfileStorageResult::error;
      }
      part.assign(bytes.begin() + offset, bytes.begin() + offset + size);
      offset += size;
    }
    if (!controller_configuration_service::is_valid({parts[0], parts[1]}) ||
        !loaded.emplace(parts[0], parts[1]).second) {
      return ProfileStorageResult::error;
    }
  }
  if (offset != bytes.size()) {
    return ProfileStorageResult::error;
  }
  units = std::move(loaded);
  return ProfileStorageResult::success;
}

ProfileStorageResult MachineUnitApprovalStorage::save(
    const controller_configuration_service::ApprovedMachineUnits &units) {
  if (units.size() > std::numeric_limits<std::uint16_t>::max()) {
    return ProfileStorageResult::error;
  }
  Bytes bytes;
  append(bytes, 1, 1);
  append(bytes, units.size(), 2);
  for (const auto &[device_uid, unit_id] : units) {
    if (!controller_configuration_service::is_valid({device_uid, unit_id})) {
      return ProfileStorageResult::error;
    }
    for (const auto &part : {device_uid, unit_id}) {
      append(bytes, part.size(), 2);
      bytes.insert(bytes.end(), part.begin(), part.end());
    }
  }
  return blobs_.write("unit_approvals", bytes);
}

} // namespace open_extraction::machine_profile_storage
