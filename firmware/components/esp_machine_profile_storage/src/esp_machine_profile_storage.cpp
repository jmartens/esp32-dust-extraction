#include "open_extraction/esp_machine_profile_storage/esp_machine_profile_storage.hpp"

#include "nvs.h"

namespace open_extraction::esp_machine_profile_storage {
using machine_profile_storage::ProfileStorageResult;

ProfileStorageResult
EspNvsProfileBlobStore::read(const std::string_view key,
                             std::vector<std::uint8_t> &value) const {
  nvs_handle_t handle;
  const esp_err_t opened = nvs_open_from_partition(
      partition_.c_str(), namespace_.c_str(), NVS_READONLY, &handle);
  if (opened == ESP_ERR_NVS_NOT_FOUND) {
    return ProfileStorageResult::not_found;
  }
  if (opened != ESP_OK) {
    return ProfileStorageResult::error;
  }
  const std::string key_string(key);
  std::size_t size = 0;
  esp_err_t result = nvs_get_blob(handle, key_string.c_str(), nullptr, &size);
  if (result == ESP_OK) {
    std::vector<std::uint8_t> loaded(size);
    result = nvs_get_blob(handle, key_string.c_str(), loaded.data(), &size);
    if (result == ESP_OK && size == loaded.size()) {
      value = std::move(loaded);
    } else {
      result = ESP_FAIL;
    }
  }
  nvs_close(handle);
  return result == ESP_OK                  ? ProfileStorageResult::success
         : result == ESP_ERR_NVS_NOT_FOUND ? ProfileStorageResult::not_found
                                           : ProfileStorageResult::error;
}

ProfileStorageResult
EspNvsProfileBlobStore::write(const std::string_view key,
                              const std::vector<std::uint8_t> &value) {
  nvs_handle_t handle;
  if (nvs_open_from_partition(partition_.c_str(), namespace_.c_str(),
                              NVS_READWRITE, &handle) != ESP_OK) {
    return ProfileStorageResult::error;
  }
  const std::string key_string(key);
  esp_err_t result =
      nvs_set_blob(handle, key_string.c_str(), value.data(), value.size());
  if (result == ESP_OK) {
    result = nvs_commit(handle);
  }
  nvs_close(handle);
  return result == ESP_OK ? ProfileStorageResult::success
                          : ProfileStorageResult::error;
}

} // namespace open_extraction::esp_machine_profile_storage
