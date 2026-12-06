# Synthetic sensor bench test

This standalone test firmware exercises the machine-demand producer with a
synthetic current sensor. It has **no ADC input, networking, pairing or relay
control**; it cannot communicate with the collector image. It is not a
sensor-node implementation or a hardware calibration.

Use a spare ESP32 or ESP32-C6 disconnected from sensors, relay modules and
equipment. Flashing replaces the application and partition table.

Download and extract the `sensor-test-<target>-<commit>` CI artifact for your
board. From the extracted directory:

```sh
python -m pip install esptool
python -m esptool --chip TARGET -p PORT -b 460800 --before default-reset --after hard-reset write-flash '@TARGET-flash_args'
```

Replace `TARGET` with `esp32` or `esp32c6` and `PORT` with the serial port.
Connect a 115200 baud UART serial monitor. The ESP32-C6 build uses UART, not
native USB Serial/JTAG. At the `sensor-test>` prompt run:

1. `sensor-start`: simulates 3 A and reports demand started.
2. `sensor-fault`: simulates a read failure and reports retained demand.
3. `sensor-stop`: simulates 0 A, recovers the read and reports demand stopped.

The thresholds and zero debounce are synthetic test values, not hardware
configuration. The manifest identifies the source commit and image checksums.
