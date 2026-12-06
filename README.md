# OpenExtraction

> Distributed ESP32-based dust extraction automation for woodworking shops.

## Overview

OpenExtraction is an open-source automation system for central dust extraction systems.

Unlike many hobby solutions, OpenExtraction is designed as a distributed embedded system rather than a collection of independent ESP sketches.

The project consists of:

- A central Controller node
- Machine nodes
- Blast gate nodes
- Optional sensor nodes
- An embedded web interface
- Optional Home Assistant integration

The system continues to operate when Wi-Fi or Home Assistant is unavailable.

## Design Goals

- Controller is the only decision maker.
- Real-time communication using ESP-NOW.
- No runtime dependency on Home Assistant.
- Modular architecture.
- Secure device pairing.
- Signed messages.
- Automatic device discovery.
- Simple hardware.
- Easy replacement of failed devices.
- Professional software architecture.

## Features (Planned)

- Automatic dust collector control
- Automatic blast gate control
- Manual machine overrides
- Manual collector override
- Configurable run-on timer
- Embedded web interface
- Device discovery
- Device pairing
- Secure communication
- OTA firmware updates
- Event logging
- Native unit tests

## Repository Structure

See [REPOSITORY_LAYOUT.md](REPOSITORY_LAYOUT.md) for the repository structure,
architecture constraints, development workflow, and planned areas.

## Building

Build and run host tests without a local ESP-IDF install (Docker only):

```sh
# Windows PowerShell
./scripts/idf-docker.ps1 build
./scripts/idf-docker.ps1 test

# Linux / macOS
make build
make test
```
See [docs/implementation/build-system.md](docs/implementation/build-system.md).

For a disconnected spare board, the separate
[approval persistence test firmware](firmware/approval_test/README.md) provides
a serial save/approve/restart/revoke workflow using real NVS and isolated
synthetic fixture state. It is not device pairing or production automation.

**ESP32-C6:** The collector relay defaults to GPIO23 (an SDIO alternate-function
pin); do not use that pin simultaneously for SDIO. Original ESP32 keeps GPIO26.
Polarity remains active high by default on both targets: verify the actual relay
wiring, module compatibility and boot/reset behavior before connecting equipment;
change the pin/polarity in `menuconfig` as needed. These defaults are not a
physical-safety guarantee.
Existing `sdkconfig` values take precedence; an old C6 GPIO26 setting is not
automatically migrated. The committed GPIO24–30 flash guard still aborts before
GPIO access, including with `NDEBUG`.
See the [relay setup notes](docs/implementation/collector-api.md#relay-backed-collector-unit).
The current sensing hardware
and ESP32-C6 operation have not been physically validated. See Espressif's
[GPIO documentation](https://docs.espressif.com/projects/esp-idf/en/v6.1/esp32c6/api-reference/peripherals/gpio.html)
and the [CT fixture notes](docs/implementation/ct-test-fixture.md).

## Status

Architecture and documentation are currently being developed.

Firmware implementation begins after the architecture specification has been completed.

## License

Apache 2.0
