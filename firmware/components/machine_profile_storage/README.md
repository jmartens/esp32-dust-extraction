# Machine profile storage

`MachineProfileStorage` persists each profile as a versioned blob through
`IProfileBlobStore`. Version 1 stores the full Device UID and Unit Identifier,
calibration state and
factor, calibrated start and stop thresholds, and the explicit debounce in
milliseconds. Missing, truncated, future-version or mismatched-ID records are
never interpreted as defaults. The Configuration Service validates loaded
values before applying them.

The NVS-compatible key is a 56-bit hash of both length-delimited identity
components. Both are stored in the record and checked before reads and writes,
so a collision is reported as an error rather than overwriting another Unit.
The Device UID must satisfy the event Device UID format, and both components
must be nonempty and no longer than 65535 bytes. Identity matching is exact;
the provisioning owner must supply the same Device UID spelling each time.
Access to the same namespace must be
serialized by its owner, including across storage instances.

`esp_machine_profile_storage::EspNvsProfileBlobStore` is an ESP-IDF NVS
implementation. Its owner supplies an initialized partition and a dedicated
namespace and handles NVS initialization and errors; it never erases or
reinitializes storage. A failed write or commit is reported as an error and
does not imply the old value is still present. Power-loss behavior must be
validated for the chosen partition and device.

See the [NVS adapter test instructions](../esp_machine_profile_storage/README.md).

There is currently no Controller startup, Unit registry or provisioning path
in the production firmware. The Configuration Service's explicit in-memory
approval is a fail-closed seam, not a durable registry or provisioning system.
A Controller composition root must restore trusted approvals, enumerate its
required Units, construct these adapters, restore and validate every required
profile, and prevent automatic operation on missing, invalid or storage errors.
The Collector-only `app_main` does not do this.

The blob API alone is not a durable approval registry: it has no registration
enumeration or durable revocation contract, and after a failed commit it cannot
guarantee that a previous approval is no longer present. Do not infer approval
from the existence of a profile.
