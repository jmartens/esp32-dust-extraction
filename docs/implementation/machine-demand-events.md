# Machine demand started events

`MachineDemandStartedEmitter` owns a threshold evaluator for one Machine Unit.
Call `evaluate` with each calibrated RMS reading and a monotonic timestamp. A
debounced inactive-to-active transition publishes `machine_demand.started` to
the event dispatcher with a newly generated Event ID, wall-clock timestamp,
Device UID and Unit Identifier (`unit_id` in JSON). Invalid readings and
unchanged or stopped transitions do not publish a started event. The returned
transition remains available to the caller.

The emitter is a hardware-independent building block. The production app does
not yet provide a sampling scheduler or connect a Machine Unit sensor to the
producer. Physical sensor and end-to-end event delivery therefore require
hardware integration and validation.

## Sensor-backed producer

`MachineDemandProducer` implements `IMachineDemandSource` for one Unit. Startup
must load and validate that Unit's persistent profile, then pass its explicit
thresholds, debounce and calibration to `create`, along with its stable Unit ID,
Device UID, sensor, event ID generator, wall clock, dispatcher and an explicit
Controller-owned sensor observer. Creation
fails for a missing or invalid profile or calibration, an empty Unit ID, or an
empty clock; do not start sampling on failure. The sensor, generator and
dispatcher and observer must outlive the producer, and each Unit needs its own
sensor and producer. The Controller remains responsible for validating and persisting
profile changes; the producer does not write configuration.

Call `sample` serially with a monotonic timestamp for every sensor reading.
Its `SampleResult` distinguishes success, a failed or invalid sensor reading,
and a failed observation report. It also includes the optional demand
transition and the exact observation result. If reporting fails, its status
takes precedence; any demand transition and event have already occurred and
are not rolled back. Callers must handle reporting failures explicitly.
Sensor errors increment the read-error count, cancel pending debounce and retain
the last demand state, including active demand. This is a provisional Controller policy
pending workshop testing and usage, not a physical safety guarantee. After
readings resume, a stop requires a fresh full debounce interval. Events are
published synchronously, with one event per debounced
transition. Diagnostic transition counts are updated after publication, so
observers should read them after `sample` returns. Do not re-enter the producer
from an event subscriber or access it concurrently without external
synchronization. Apply only Controller-validated calibration through
`apply_calibration`; this forwards it to the sensor and cancels pending
debounce without changing active demand. The sensor must signal unusable
calibration or reading failures via `nullopt`.

The producer reports each reading's validity and full device/Unit identity to
the Controller-owned `MachineSensorFaultService`. That service owns volatile
per-identity fault state: the first failed or invalid reading emits
`machine_sensor.fault` with reason `sensor_reading_unavailable`; subsequent
failures do not emit duplicates. The first valid reading emits
`machine_sensor.recovered` and clears that fault; later valid readings do not
repeat it. These are synchronous domain events with Device UID, Unit
Identifier, Event ID and timestamp. Recovery means only that a valid reading
was observed, not that physical safety has been established.

The service and event dependencies must outlive producers and be accessed
serially. Active fault state survives producer reconstruction while the
service remains alive, but not service recreation or restart. The Controller
must own the service and subscribe its consumers; absence of an active fault
after recreation does not establish sensor health. There is no production
transport or fault history here. A demand transition from a valid sample is
published before the corresponding recovery notification.

The producer forwards and reports the caller's calibration state unchanged,
including an uncalibrated state with a non-unity factor. The existing
`CurrentTransformer` uses unity for its calculation while uncalibrated; it
does not replace the supplied profile value.

`machine_demand_startup::create_for_unit` requires explicit Controller
Configuration Service approval for the full Device UID and Unit Identifier,
then loads and validates that Unit's persisted profile before constructing a
producer. Unit Identifiers are unique only within their Physical Device.
Unapproved identities fail before reading storage or applying calibration.
The one-argument Configuration Service constructor keeps approval in memory.
For persistent registration, use the two-argument constructor and restore the
separate approval registry as described below; profiles never imply approval.
Revocation blocks subsequent loads and startup, but does not stop an existing
producer. Callers must manage producer lifetime and serialize service access.
The lower-level producer factory does not enforce approval.

Startup statuses distinguish unapproved identities, missing and invalid
profiles, storage errors, invalid identities and producer rejection. The
Controller must establish the Unit's existence, select its hardware and supply
all dependencies. Construction does not start sampling or establish that an
uncalibrated sensor is suitable for operation.

No sampling scheduler, profile reload policy, startup wiring, hardware sensor
validation or transport delivery is provided here. In particular, a failed
sensor while demand is active does not generate an automatic stop; system-level
fault handling remains unspecified.

## Persistent Machine Unit approvals

`machine_profile_storage::MachineUnitApprovalStorage` uses the existing
`IProfileBlobStore` seam, including `EspNvsProfileBlobStore`, to commit a complete
registry of approved `(device UID, unit ID)` pairs. The version-1
`unit_approvals` blob is independent of profile blobs. It contains a little-endian
16-bit entry count and 16-bit length-prefixed device/Unit strings; duplicate,
invalid, truncated, trailing and unsupported-version records fail restoration
without publishing partial approvals. There is no legacy migration.

Startup integration, after initializing the existing configuration NVS
partition without erasing it:

```cpp
machine_profile_storage::MachineProfileStorage profiles(blobs);
machine_profile_storage::MachineUnitApprovalStorage approvals(blobs);
controller_configuration_service::ControllerConfigurationService config(
    profiles, approvals);
const auto result = config.restore_machine_unit_approvals();
// Handle any result other than ConfigurationResult::success as startup failure.
```

The referenced `blobs`, storage adapters and service must outlive their users.
Restore is startup-only and idempotent after success. A missing registry is an
empty first-run registry; I/O or malformed data returns `storage_error`, leaves
the registry empty, and blocks approvals, revocations and profile loads until a
restore retry succeeds. `approved_machine_units()` exposes owned identity pairs
for Controller startup enumeration; do not retain references across mutations.
For each known hardware Unit, use the existing
`machine_demand_startup::create_for_unit` with `config`; no per-boot approval call
is needed. Approval still requires a trusted Controller caller and does not
discover hardware, authenticate a device, configure sensors or begin sampling.
An approved Unit without a valid saved profile still cannot start.

`approve_machine_unit` commits the updated registry before granting access;
failure returns `storage_error` without granting new approval in the current
service. A backend can apply or commit the replacement and then report failure,
so the failed grant **may appear after service recreation or reboot**. Repeated
restore in the current service does not grant it. A storage error does not
establish whether the old or new registry is durable.
`revoke_machine_unit` removes runtime approval first and commits the remaining
registry, including an empty registry. Failure returns `storage_error` and blocks
future loads in this service, but the old approval may return after reboot.
Retry revocation and handle errors explicitly; repeated restore in the same
service does not undo runtime revocation. Existing producers are unaffected and
must be stopped or destroyed by their owner.

After an indeterminate grant, a trusted Controller caller should reconcile
intent: retry approval if it is still intended, or explicitly revoke and require
a successful commit if it is cancelled. Revoking an identity absent from the
current runtime set still writes the complete registry, allowing that
reconciliation. A compensating write can also fail or be interrupted, so this
API cannot guarantee that a failed grant remains absent after reboot. Do not
treat a storage error as a durable cancellation or rely on reboot to resolve it.

Writes replace one complete blob through the backend; the NVS adapter reports
success only after `nvs_commit`. Backend integrity and power-loss behavior remain
backend responsibilities. This API does **not** guarantee durable revocation or
durable absence of a failed grant if power fails before commit finishes or a
write reports failure. Hardware power-cut validation is not provided.
Access must be serialized externally (one Controller
owner); concurrent writers or service instances are not supported. Registry size
is limited by the 16-bit count/identity lengths and actual backend capacity;
exhaustion returns a storage error. This is a minimal Machine Unit approval
registry, not the complete Device Registry, discovery or provisioning system.
