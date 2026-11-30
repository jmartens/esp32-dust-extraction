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

**ESP32-C6:** Do not use the default collector relay GPIO 26 on this target;
GPIO24–30 are reserved for SPI flash. The relay driver rejects this entire range
with an explicit error and aborts before setting a GPIO level or enabling output.
It does not choose a replacement pin; the ESP32 default remains GPIO26.
Select and verify a board-appropriate relay pin and polarity before running the
firmware. The current sensing hardware
and ESP32-C6 operation have not been physically validated. See Espressif's
[GPIO documentation](https://docs.espressif.com/projects/esp-idf/en/v6.1/esp32c6/api-reference/peripherals/gpio.html)
and the [CT fixture notes](docs/implementation/ct-test-fixture.md).

## Status

Architecture and documentation are currently being developed.

Firmware implementation begins after the architecture specification has been completed.

## License

Apache 2.0
