# Machine Unit lifecycle

This unwired Controller-owned slice restores approvals through the configuration
service and acquires a producer only after an injected authenticated registry
confirms the full Device UID and Unit ID. Persisted approval is not trust.
Sensors, event clock, monotonic clock and scheduler calls are supplied by the
Controller; no transport or hardware is selected here. A sensor instance can
only be acquired by one Unit at a time because its calibration is mutable.

The scheduler calls `sample` on this owner. Calls on the owner are serialized:
revocation waits for an in-flight sample, destroys the producer, blocks later
samples and reacquisition for that identity in this owner, and persists the
revocation. The sample result preserves sensor and observer failures. The
owner updates the injected aggregator from measured transitions, using the
full identity. Measured events are dispatched by the producer; administrative
removal never publishes a machine-stopped event. Event handlers run before the
owner applies the transition to the aggregator, so they must not assume the
aggregate has already changed when handling that event.

Revocation returns both the configuration result and whether active demand
needs a decision. It never removes that demand automatically, including on a
storage error. The caller must explicitly call `resolve_demand` with `retain`
or `remove`. Other contributions remain untouched. Reacquisition is also
blocked while a contribution is already active. If removal finds no
contribution, it reports `contribution_missing` and leaves the decision
pending. Pending decisions, tombstones
and aggregation are volatile; this is not a restart-safe safety policy. A
failed durable revocation can reappear after restart and requires reconciliation.
The owner cannot prevent callers from bypassing it or guarantee trust in the
registry implementation.

All dependencies and acquired sensors must outlive the owner. The Controller
must serialize external access to the configuration service, dispatcher,
sensors and aggregator with owner calls, and callbacks must not re-enter the
owner. A registry change must be accompanied by explicit revocation; no
continuous authentication or production startup wiring is implemented.
