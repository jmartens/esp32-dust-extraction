# ESP NVS profile storage

The host test links the adapter against fake NVS functions. It is included in
`firmware/test/run_coverage.sh`, but does not measure flash durability.

To run it independently from the repository root with `IDF_PATH` set:

```sh
cmake -S firmware/components/esp_machine_profile_storage/test/host -B firmware/test/build-nvs-host
cmake --build firmware/test/build-nvs-host
ctest --test-dir firmware/test/build-nvs-host --output-on-failure --no-tests=error
```
