# Collector HTTP API (v1)

Minimal JSON API for manual collector control. The handler lives in
`firmware/components/collector_api` and is transport-agnostic
([ADR-0011](../adr/0011-transport-agnostic-business-logic.md)); the HTTP server
(#17) only routes requests to it.

Commands are requests, not state changes
([ADR-0009](../adr/0009-separate-event-bus-and-command-bus.md)). A start or
stop response therefore reports the state observed at response time, which may
still be the previous state until the resulting events are processed. Clients
should poll `GET /api/v1/collector`.

## Endpoints

| Method | Path                                   | Success | Description                       |
| ------ | -------------------------------------- | ------- | --------------------------------- |
| GET    | `/api/v1/collector`                    | 200     | Current collector state and mode  |
| POST   | `/api/v1/collector/start`              | 202     | Request that the collector start  |
| POST   | `/api/v1/collector/stop`               | 202     | Request that the collector stop   |
| POST   | `/api/v1/collector/mode/auto`          | 202     | Select automatic operation        |
| POST   | `/api/v1/collector/mode/forced-on`     | 202     | Force the collector output on     |
| POST   | `/api/v1/collector/mode/forced-off`    | 202     | Force output off and suppress demand |

## Collector resource

```json
{ "state": "stopped", "device_uid": "collector-01", "mode": "AUTO",
  "demand_active": false, "demand_suppressed": false }
```

`state` is one of `stopped`, `starting`, `running`, `stopping`, `faulted`.
`mode` is one of `AUTO`, `FORCED_ON`, or `FORCED_OFF`. A forced-off collector
continues to report active demand with `demand_active: true` and
`demand_suppressed: true`. `POST /api/v1/collector/mode/auto` immediately
starts the collector when demand is already active. New demand observed while
already in AUTO waits for the configured service start delay. Demand producers
feed updates through `CollectorService::update_demand()`; call
`CollectorService::process()` periodically to evaluate a pending start.
For the relay-backed Collector Unit, these states describe the commanded
relay/output state. `running` means the relay has been commanded on; it does
not confirm that the motor is physically running because no motor-feedback
sensor is present.

## Relay-backed Collector Unit

The production Collector Unit composes the collector state machine with the
relay driver. At startup it commands the relay off before accepting commands.
A permitted start commands the relay on and reports `running`; a permitted
stop commands it off and reports `stopped`. Requests rejected by the state
machine do not change the relay output.

Configure the relay under **Open Extraction** in `idf.py menuconfig`:

| Setting | Default | Description |
| ------- | ------- | ----------- |
| Collector relay GPIO pin | ESP32: GPIO26; ESP32-C6: GPIO23 | Output pin connected to the relay; C6 GPIO23 has an SDIO alternate function |
| Collector relay polarity | Active high | Select active high or active low for the actual relay wiring |
| Collector automatic start delay | 1000 ms | Delay for new demand while already in AUTO; returning to AUTO with active demand starts immediately |

Choose an output-capable pin that is not reserved by the board or flash
interface. The ESP relay driver presets the GPIO's off level before enabling
output mode, so active-low relays are not briefly energized during
initialization.

ESP32-C6 now defaults to GPIO23. Its SDIO alternate function means it must not
also be assigned to an active SDIO peripheral. The original ESP32 default remains
GPIO26; relay polarity remains active high on both targets. There are no new
confirmation switches or startup opt-ins.

**Existing sdkconfig:** saved settings override Kconfig defaults. An older C6
configuration containing GPIO26 is not automatically changed to GPIO23.
Review the relay setting in `menuconfig` or deliberately regenerate the
configuration, preserving any other board-specific settings you need.
The existing C6 GPIO24–30 flash guard still logs an explicit error and calls
unconditional `esp_system_abort` before GPIO access, including with `NDEBUG`.

Verify pin availability, electrical suitability and polarity against the actual
board and relay wiring before connecting equipment. Neither GPIO23 nor the
active-high default proves physical safety or confirms a motor is stopped.
The existing active-high hardware contract is GPIO low for commanded off and
high for commanded on. Verify that the actual relay module supports that
contract, and verify power-up/reset/boot behavior before connecting machinery.
The application's off-level preset does not guarantee safe levels before the
application takes control of the pin.

The focused relay host tests compile the real driver for both target
configurations, with and without `NDEBUG`, using fake GPIO, abort and error-check
functions. The `NDEBUG` error-check fake evaluates its argument without
aborting, matching ESP-IDF. In an ESP-IDF shell:

```sh
cmake -S firmware/components/esp_relay_driver/test/host \
  -B firmware/components/esp_relay_driver/test/host/build
cmake --build firmware/components/esp_relay_driver/test/host/build
ctest --test-dir firmware/components/esp_relay_driver/test/host/build \
  -V --no-tests=error --output-junit relay-tests.xml
```

The main host test script also runs these tests. Each C6 executable runs six
Unity tests; each ESP32 executable runs three (18 tests across four executables).
Five additional CTest cases run the real IDF `kconfgen` against the relay
Kconfig: both target defaults, explicit GPIO/polarity overrides on each target,
and preservation of an existing C6 GPIO26 setting. They validate generated
configuration rather than searching Kconfig source text.
The focused command above writes `relay-tests.xml` in the build directory.
These tests do not validate physical pin wiring or flash behavior on hardware.
GPIO23 exercises the adjacent non-reserved C6
boundary; there is no corresponding valid GPIO above GPIO30 on this target.

## Errors

Errors use the body `{ "error": "<message>" }`.

| Status | Meaning                                                   |
| ------ | --------------------------------------------------------- |
| 404    | Unknown path                                              |
| 405    | Method not supported for the path                         |
| 409    | Request not permitted in the current collector state      |

If the corresponding output command cannot be delivered, the API returns 409
and leaves the previous mode selected.

## Collector service

`firmware/components/collector_service` provides `CollectorService`, the
concrete `ICollectorControl` the API depends on. It:

- dispatches `StartCollector` / `StopCollector` (targeted at the collector
  Device UID) through the `CommandDispatcher`; `request_*` returns `true` only
  when the command was delivered, otherwise the API answers 409;
- rejects a request without dispatching when the observed state does not allow
  it (start only from `stopped`, stop only from `running`);
- reports `state()` from the `ICollectorUnit` and `device_uid()` from its
  configured Device UID;
- never changes state itself. Transitions happen only when the command
  recipient handles the command and the resulting events are processed
  ([ADR-0009](../adr/0009-separate-event-bus-and-command-bus.md)).
- publishes an immutable `CollectorFault` Domain Event through the
  `EventDispatcher` when `report_fault(reason)` is called. The event includes
  its reason in JSON serialization; state handling remains with event
  consumers.

Routing HTTP to `CollectorApi` and the startup wiring are described in
[HTTP Server](http-server.md).

## HTML control page

The page is a static file, `firmware/components/collector_page/web/index.html`
(no external assets). CMake compiles it into the firmware by generating a
source file at configure time, so it works on every target, including the
Linux host tests. Edit the HTML file directly; do not edit generated sources.

It shows the collector state and Device UID and offers Start and Stop actions.
It uses only the endpoints above and polls `GET /api/v1/collector` every two
seconds to show the reported output state. The page is served at `GET /` with
`Response::content_type = "text/html"` by the `http_routes` component.

The page is intentionally framework-free for the MVP. A richer UI is expected
later and will need a frontend framework and build step, which is out of scope
here.
