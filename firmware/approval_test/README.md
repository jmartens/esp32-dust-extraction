# On-device approval persistence test

This **separate test firmware** exercises the real Controller Configuration
Service, approval/profile codecs and ESP NVS adapter over a serial console.
It lets you save a fixture profile, approve it, restart the ESP32, inspect
restoration, revoke it, and restart again.

It is not the production Diagnostics Service or a Controller implementation.
It does not discover, authenticate, pair or register real devices. Its only
identity is the explicitly synthetic `MACHINE-000000000001/test-unit`.
Its profile (`calibrated=false`, factor `1`, start `2 A`, stop `1 A`,
debounce `100 ms`) is test data, not a suggested hardware calibration.
No sensing, demand producer, networking, command dispatcher or relay driver
is started or linked into this application.

## Board and storage isolation

Use a **spare development board, disconnected from equipment, sensors and
relay modules**. Flashing replaces its application and partition table.
This is not a safe in-place upgrade for an installed Controller or Collector;
back up anything you need before changing firmware.

The custom partition table requires at least 2 MB flash. It reserves a
dedicated NVS partition `oe_test_nvs` at `0x110000`, size `0x6000`, and uses
only its `fixture` namespace. The test never initializes or reads the normal
`nvs` partition. It never automatically erases any partition on an error.
Test state persists across ordinary flashes, software resets and power cycles
unless that flash region is erased or overwritten.

## Build and flash

The Firmware build workflow publishes an `approval-test-<target>-<commit>`
artifact for ESP32 and ESP32-C6. Download and extract the artifact for your
board, then run from the extracted directory:

```sh
python -m pip install esptool
python -m esptool --chip TARGET -p PORT -b 460800 --before default-reset --after hard-reset write-flash '@TARGET-flash_args'
```

Replace `TARGET` with `esp32` or `esp32c6` and `PORT` with the serial port.
The artifact's manifest records the source commit and image checksums.
CI uses the default console configuration; the ESP32-C6 build uses UART, not
native USB Serial/JTAG. Open a serial monitor at 115200 baud after flashing.

With a local ESP-IDF environment, from the repository root in PowerShell:

```powershell
Set-Location firmware\approval_test
idf.py set-target esp32
idf.py build
idf.py -p COM5 flash monitor
```

Replace `esp32` with your board's actual supported target (for example,
`esp32c6`) and `COM5` with its serial port. On ESP32-C6 using native USB,
select **USB Serial/JTAG Controller** under **Component config > ESP System
Settings > Channel for console output** in `idf.py menuconfig` before building.
The test uses ESP-IDF v6.1.1's configured stdio backend, including UART and USB
Serial/JTAG. For UART, use the board's USB-UART connection.

Alternatively, use the repository's pinned Docker environment:

```powershell
.\scripts\idf-docker.ps1 shell
```

Inside that Linux container shell, use a separate build directory:

```sh
cd /project/firmware/approval_test
idf.py -B /build/approval-test-esp32 set-target esp32
idf.py -B /build/approval-test-esp32 build
idf.py -B /build/approval-test-esp32 \
  -p 'rfc2217://host.docker.internal:4000?ign_set_control' flash monitor
```

The last command requires an RFC2217 serial bridge on the host, as described
in [the flashing guide](../FLASHING.md). For another target, change both
`set-target` and the test build-directory suffix. Do not use the production
wrapper's `flash` command: its build directory contains the Collector image.

## Exercise real restoration

At the `approval-test>` prompt, commands take **no arguments**:

1. Run `fixture-revoke` to start with an unapproved fixture (its saved profile
   is intentionally retained). Run `fixture-status`: expect `approved=no`
   and `profile=not_approved`.
2. Run `fixture-save`, then `fixture-status`. Expect `approved=no` and
   `profile=not_approved`: saving configuration alone grants no approval.
3. Run `fixture-approve`, then `fixture-restart`. After boot, expect
   `approved=yes`, `registry_size=1`, `profile=success`, and the synthetic
   profile values above. `fixture-status` repeats this read-only observation.
4. Power the disconnected board off and on. Expect the same restored result.
   No approval or profile is automatically written at startup.
5. Run `fixture-revoke`, then `fixture-restart`. Expect `approved=no`,
   `registry_size=0`, `profile=not_approved`. Power-cycle again to check that
   revocation, not just the in-memory block, survived.

`help` lists the commands. Neither restart nor status saves or approves the
fixture. Successful writes print `success (test partition only)`. The profile
remains stored after revocation, but the service prevents loading it until
the fixture is explicitly approved again.

If initialization or restoration fails, the console is not started and the
error is logged. Write failures are reported, not treated as success.
**A failed revocation blocks loads in the current service but may restore an
older approval after restart**; do not count it as durable revocation.
Conversely, a failed approval grants no new local access but may already have
reached flash and appear after restart. Retry approval to confirm it, or revoke
to cancel that intent, and require a successful result before relying on it.
Interrupted-write/power-loss robustness is not established by this test.

## What this does not unblock

Usable production Unit registration still requires a Controller startup
composition, a Device Registry with an authenticated pairing source,
authorization for configuration changes, and a producer lifecycle that stops
already-running producers on revocation. An arbitrary serial identifier, a
stored profile, or this fixture approval is not pairing and must never enable
live automation. This test deliberately provides none of those paths.

Host regression tests exercise the registered console callbacks with fake NVS
and recreate the actual service/storage instances. That checks composition and
error reporting, not physical flash durability. Run them through the
repository host-test workflow; execute the steps above on hardware separately.
