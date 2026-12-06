# Pairing bench firmware

This is a **temporary, unauthenticated development test**, not production
pairing. Discovery and acceptance can be spoofed; the controller AP is open.
Do not connect either board to equipment, relays, sensors or a shop network.
No collector automation or real sensor readings are implemented.

The dependent CI artifact change publishes separate
`pairing-bench-controller-<target>-<commit>` and
`pairing-bench-sensor-<target>-<commit>` artifacts from the same successful
Firmware build run. Choose `esp32` or `esp32c6` to match each board. Flashing
replaces the board's application and partition table; back up needed data.
Extract each artifact into its own directory and from that directory run:

```sh
python -m pip install esptool
python -m esptool --chip TARGET -p PORT -b 460800 --before default-reset --after hard-reset write-flash '@TARGET-flash_args'
```

Replace `TARGET` with `esp32` or `esp32c6`, and `PORT` with the board serial
port. The manifest contains checksums and the source commit. Connect a 115200
baud UART monitor to the sensor. ESP32-C6 builds use UART, not native USB.

1. Power both disconnected boards. The simulated sensor announces its MAC
   address over ESP-NOW on channel 6 every two seconds.
2. Connect a phone or computer to the controller's open
   `OpenExtraction-BENCH` Wi-Fi network. Visit `http://192.168.4.1/`.
3. The discovered sensor appears on the page. Select **Accept**. The UI shows
   that the controller accepted it, and the sensor's serial log reports the
   acceptance. Discovery alone does not accept a sensor.
4. Restart the controller and sensor. The controller retains accepted MAC
   addresses in its NVS and re-sends acceptance when a sensor announces.

The controller stores up to eight accepted addresses and displays up to eight
announced addresses per boot. A successful UI acceptance means controller-side
storage succeeded, not a verified or secure remote identity. The sensor logs
receipt but does not persist trust. There is no revocation UI in this fixture.
The messages are specific to this bench experiment, not the production
protocol, and they cannot interoperate with collector or sensor firmware.
