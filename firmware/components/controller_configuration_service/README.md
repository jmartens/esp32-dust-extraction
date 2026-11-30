# Controller Configuration Service

`ControllerConfigurationService` owns Machine Unit profiles and delegates
persistence to an injected `IMachineUnitProfileStorage`. Each profile contains
the Unit's `CalibrationState` and `MachineDemandThresholdProfile`, including
calibrated RMS start/stop thresholds and an explicit debounce duration.
Every operation requires the full `(Device UID, Unit Identifier)` identity:
Unit Identifiers are unique only within their Physical Device.

Profiles are validated before they are stored or applied. A missing profile is
reported as `not_found` and is never replaced with an implicit calibration.
Invalid profiles are reported as `invalid_profile`, storage failures as
`storage_error`, and an invalid Device UID, empty Unit ID, or identity
component longer than 65535 bytes as `invalid_argument`. Failed loads leave
the output unchanged; failed applications do not change the demand source.
No thresholds or debounce values are supplied implicitly.

`approve_machine_unit` explicitly registers the full identity for profile
loading and application. Unapproved identities return `not_approved` without
accessing storage or applying calibration; saving a profile alone does not
approve a Unit. Approval is in memory only and is lost when the service is
recreated: a trusted Controller must reapprove Units, and durable registration
and authorization are still required for production. Revocation blocks future
loads and startup, but does not stop or disable a producer already constructed.
The owner must serialize service access and manage producer lifecycle.

The existing profile blob interface cannot safely restore durable approvals: it
does not enumerate registrations or guarantee the outcome of a failed commit.
In particular, an unsuccessful durable revocation could leave an older
approval effective after restart. A durable approval contract must address
revocation failures and power loss and supply a trusted identity source.

The caller can load a validated profile and pass its threshold and calibration
to a per-Unit producer. `machine_demand_startup::create_for_unit` performs this
composition with explicit error statuses and checks this in-memory approval;
it does not verify provisioning or
schedule sampling. `apply_machine_unit_profile` only applies calibration; it
does not configure an evaluator. The demand source and sensing abstractions do
not own persistence. NVS-backed storage exists, but production Controller
startup and Unit provisioning are not implemented.

The service is hardware-independent. A platform storage implementation owns
the durable medium; tests use an in-memory fake implementing the same storage
interface.
