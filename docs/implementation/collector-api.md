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
| POST   | `/api/v1/collector/reset`              | 202     | Reset a latched collector fault    |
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
already in AUTO waits for the configured service start delay. `CollectorAutomation`
aggregates demand by Device UID and Unit Identifier, and the firmware processes
the service timers approximately every 50 ms.

Automatic control based on machine demand is the scope of issue #33. The
timer-focused PR #154 implements #30 and #31 and explicitly does not complete
issue #33. The bridge work in PR #167 is preparatory: machine-demand events
are not yet connected to `CollectorAutomation`. Once the started/stopped event
types and producer from #28 and #29 are available on the collector integration
branch, the remaining #33 integration is to subscribe to both event types,
forward each event's Device UID and Unit Identifier to `demand_started()` or
`demand_stopped()`, and connect the production sampling path to the event
producer. Until that is wired, physical machine demand does not trigger
automatic collector operation. In AUTO, the collector keeps running for the configured
run-on period after the last demand ends; new demand cancels the pending stop.
For the relay-backed Collector Unit, these states describe the commanded
relay/output state. `running` means the relay has been commanded on; it does
not confirm that the motor is physically running because no motor-feedback
sensor is present.

Workshop validation remains outstanding: a human must verify the configured
start delay, multiple machine demands, renewed demand during run-on, and the
final output-off command after run-on. These checks do not prove motor state
without independent feedback.

## Relay-backed Collector Unit

The production Collector Unit composes the collector state machine with the
relay driver. At startup it commands the relay off before accepting commands.
A permitted start commands the relay on and reports `running`; a permitted
stop commands it off and reports `stopped`. Requests rejected by the state
machine do not change the relay output.

Configure the relay under **Open Extraction** in `idf.py menuconfig`:

| Setting | Default | Description |
| ------- | ------- | ----------- |
| Collector relay GPIO pin | GPIO 26 | Output pin connected to the relay |
| Collector relay polarity | Active high | Select active high or active low |
| Collector automatic start delay | 1000 ms | Delay for new demand while already in AUTO; returning to AUTO with active demand starts immediately |
| Collector run-on duration | 10000 ms | How long AUTO keeps the collector running after the last demand ends; 0 stops immediately |

Choose an output-capable pin that is not reserved by the board or flash
interface. The ESP relay driver presets the GPIO's off level before enabling
output mode, so active-low relays are not briefly energized during
initialization.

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
- reports the unit's output state unless a service-owned fault is latched,
  and `device_uid()` from its configured Device UID;
- changes the output only through commands handled by the unit
  ([ADR-0009](../adr/0009-separate-event-bus-and-command-bus.md)).
- latches a fault and publishes an immutable `CollectorFault` Domain Event
  when a start or stop command cannot be delivered, or `report_fault(reason)`
  is called. While latched it rejects manual and automatic commands without
  retrying. `POST /api/v1/collector/reset` explicitly requests a reset;
  the collector must return to the stopped output state before the service
  clears the fault and reevaluates demand and the current mode.

The reset may immediately command a start when demand or forced-on mode is
active. Output state is not motor feedback; independent electrical and motor
protection remains necessary. The current relay driver does not report GPIO
errors as recoverable faults.

Routing HTTP to `CollectorApi` and the startup wiring are described in
[HTTP Server](http-server.md).

## HTML control page

The page is a static file, `firmware/components/collector_page/web/index.html`
(no external assets). CMake compiles it into the firmware by generating a
source file at configure time, so it works on every target, including the
Linux host tests. Edit the HTML file directly; do not edit generated sources.

It shows the collector state and Device UID and offers Start, Stop and Reset
fault actions.
It uses only the endpoints above and polls `GET /api/v1/collector` every two
seconds to show the reported output state. The page is served at `GET /` with
`Response::content_type = "text/html"` by the `http_routes` component.

The page is intentionally framework-free for the MVP. A richer UI is expected
later and will need a frontend framework and build step, which is out of scope
here.
