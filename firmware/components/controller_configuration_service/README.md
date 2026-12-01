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
approve a Unit. The one-argument constructor retains in-memory-only approvals.
The two-argument constructor accepts `IMachineUnitApprovalStorage` and requires
`restore_machine_unit_approvals` before approvals, revocations or profile loads.
A missing registry restores as empty; other restore failures block these
operations. `MachineUnitApprovalStorage` stores a separate, versioned complete
registry through the blob adapter, never inferring approvals from profiles.

With approval storage, successful approval and revocation writes survive
service recreation. Failed approval writes do not grant new runtime approval, but
may already be persisted and appear after restart. Callers must reconcile
intent by retrying approval or explicitly revoking it. Revocation
blocks future loads locally even on a write failure, but a failed durable
revocation may restore an older approval after restart; callers must handle
`storage_error`. Revocation does not stop or disable a producer already
constructed. The owner must serialize service access and manage producer
lifecycle; the unwired `machine_unit_lifecycle` component provides an
injectable owner without selecting active-demand revocation policy.
Power-loss robustness, authenticated device pairing and trusted
Controller authorization are still required for production.

The caller can load a validated profile and pass its threshold and calibration
to a per-Unit producer. `machine_demand_startup::create_for_unit` performs this
composition with explicit error statuses and checks Unit approval;
it does not verify provisioning or
schedule sampling. `apply_machine_unit_profile` only applies calibration; it
does not configure an evaluator. The demand source and sensing abstractions do
not own persistence. NVS-backed storage exists, but production Controller
startup and Unit provisioning are not implemented. The separate
[on-device approval persistence test](../../approval_test/README.md) provides
a serial workflow for a synthetic fixture in a dedicated NVS test partition;
it neither pairs real devices nor controls equipment.

The service is hardware-independent. A platform storage implementation owns
the durable medium; tests use an in-memory fake implementing the same storage
interface.
