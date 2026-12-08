# MT7902 upstream integration proposal — 2026-12-03

Status: planning and host tests only. No production edits, merge, installation, commit or push authorized. Preserve working changes and all evidence; never delete files. User controls hardware actions.

## Pinned evidence

Fresh fetch of Arxusion/AirportMtkWlan main: c475fa034353fa105ff265844b156774ada505da, retained as refs/remotes/review-upstream/main-20261203-recheck. Earlier reviewed main was 7a1f402de3e712e66bf708db4faf873bd110b93d. New commits b177428 and c475fa0 cover Bluetooth installer/route conflicts and Sequoia WCL AWDL capability/virtual-interface guards. They do not modify MtkMwx.cpp and are not newly proven MT7902 recovery fixes. No MT7902 references found in upstream SimpleMtkWlan or AirportMtkWlan source trees.

Upstream c786560 contains the Tahoe beacon validity correction; b06e039 ownership/cleanup and 9bc7ad0 ASPM/FLR/RX changes remain plausible recovery improvements. Some fixes address upstream-only regressions. Do not equate upstream release claims with MT7902 validation.

Today's Desktop capture is 0030 by loaded UUID despite its 0029 folder name: nohome=1, single successful join, active approximately ten minutes in driver observations, fresh beacons at end; radio traffic continues approximately fourteen minutes after association. This supports the connected-state correction. Repeated startup, warm reboot, sleep/wake, and power-drain-only recovery are still unverified.

## Proposed integration sequence

1. Inventory the experiment, mt7902-enablement and packaging branches plus uncommitted 0030. Map every functional MT7902 change to current upstream equivalents, dependencies and deliberate chip exceptions. Separate diagnostic experiments from required functionality. Preserve a source identity manifest and raw evidence.
2. Establish host baselines before integration: existing local functional tests, beacon byte-layout tests, applicable upstream unit/regression tests, and focused new MT7902 behavior tests. Audit scripts for deletion before running. Retain generated fixtures and binaries. Distinguish unsupported upstream MT7902 from actual regressions and harness failures.
3. Present a concrete per-file port proposal for approval. Preferred direction: reviewed MT7902 extension onto pinned current upstream, avoiding a whole experimental-branch merge. Decide exact subset and dependency order from the inventory; do not blindly replay patches 0001–0030.
4. Only after approval, prepare an isolated integration checkout through supported tooling, preserve current workspace, and port small coherent units: PCI/chip/firmware identification; MCU and DMA ring contracts; channel/rate-power/startup behavior; native WCL integration. Keep upstream lifecycle implementations where compatible and reconcile MT7902 exceptions explicitly. Avoid duplicating 0030 where upstream already provides the valid LQM report.
5. Run MT7902 host checks and upstream non-MT7902 regression tests, then Tahoe and Sequoia build checks using audited non-deleting commands. Failures must be classified and resolved rather than tests weakened. Keep packaging and Bluetooth changes out of the initial Wi-Fi functional port unless a concrete dependency requires them.
6. Deliver a reviewable package and identities only after source review and passing applicable checks. User performs installation and hardware validation: sustained join, traffic, reconnect, repeated boots, warm reboot, sleep/wake, and separate recovery observations. Retain current known-working package. Host tests do not certify RF behavior or power recovery.

## Test interpretation before results

Current implemented behavior should pass its regression tests. Deliberately broken fixture variants should be rejected: the overall negative-control test passes when it catches the defect. Unmodified upstream lacks MT7902, so extension-presence/behavior probes may report unsupported or an explicitly expected baseline failure. No failed hardware-recovery result should be invented from a mock. Record unexpected failures, expected failures, skips and untested cases separately.

Sol 6.1 Medium is assigned test inventory/creation only, then one independent GPT-6 Luna High child to execute the finalized safe commands and report exit codes and artifacts. Results are pending; do not claim a test run passed before its report. No polling requested.
