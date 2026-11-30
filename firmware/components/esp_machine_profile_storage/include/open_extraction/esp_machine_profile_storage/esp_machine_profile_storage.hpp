#pragma once

#include <string>
#include <string_view>
#include <utility>

#include "open_extraction/machine_profile_storage/machine_profile_storage.hpp"

namespace open_extraction::esp_machine_profile_storage {

// The owner initializes the selected NVS partition before use.
class EspNvsProfileBlobStore final
    : public machine_profile_storage::IProfileBlobStore {
public:
  EspNvsProfileBlobStore(std::string partition, std::string name_space)
      : partition_(std::move(partition)), namespace_(std::move(name_space)) {}

  [[nodiscard]] machine_profile_storage::ProfileStorageResult
  read(std::string_view key, std::vector<std::uint8_t> &value) const override;
  [[nodiscard]] machine_profile_storage::ProfileStorageResult
  write(std::string_view key, const std::vector<std::uint8_t> &value) override;

private:
  std::string partition_;
  std::string namespace_;
};

} // namespace open_extraction::esp_machine_profile_storage
