# MT7902 Phase 3 implementation plan (P3a functional init, P3b RX_PATH)

2026-12-16, updated 2026-12-17 (sections 3, 7 and 8 revised after comparing this document with the repo plan's P3a/P3b rows and after implementing the remaining items). Branch `port/mt7902-upstream-20261205`, head `32862f7` at time of writing. Scope approved by the user on 2026-12-16 ("Yes I do approve"), with execution requested after this document. This document refines the P3a/P3b rows of the [overall plan](MT7902-SELECTIVE-UPSTREAM-OVERALL-IMPLEMENTATION-PLAN-20261205-SOL61HIGH.md); where they differ, the overall plan's gates still apply.

Rules carried from `AGENTS.md`: no file deletions; no commit or push unless the user asks; installation, EFI, boot arguments, reboots and power drains stay with the user. Deliverables are patch files, not commits.

## 1. Phase 2 verification (read-only, host-side)

Evidence gathered before this plan. Environment limit: Linux sandbox with `g++` standing in for `clang`; no `xcrun`, so the retained runner and builds B1-B4 could not run.

| Check | Result |
|---|---|
| PCI IDs in both Info.plists (`0x790214c3` present, other four unchanged) | Present |
| HAL identity, firmware pair selection, `mwx_hw_name` | Present |
| MCU TX ring = MT7902 base; event ring RX0 depth 512; WM2 and TX-done-MCU masked; TX15 interrupt enabled | Present |
| Prefetch layout RX0-3 `0x0/0x40/0x80/0xc0`, TX0-6 `0x100..0x280`, TX15 `0x2c0`, TX16 `0x300` | Present, matches plan |
| Deep-sleep enable skipped on MT7902 | Present |
| Host tests: pci-match (`--expect-mt7902`), firmware, dma-routing, mcu-envelope, syspm, wfsys-reset, iface-mac, link-publication | PASS; wrong-ring and wrong-patch mutation controls detected |
| Upstream: dma_allocation, rx-raw-ring, recovery-phase1, power-cycle, queue, detach | PASS |
| mcu-transport-schedules (`--expect-current-gaps`), detach-drain (`--expect-current-gaps`) | 4 known gaps and 4 expected failures, as documented |
| `awdl/test-mcu-timeout.py` | Fails to compile under `g++ -Werror` (environment artifact, not a driver result) |

Stale document: `docs/context/MAIN-CONTEXT.md` still says no implementation has occurred on this branch. It is not changed by this plan.

## 2. MCU transport gaps (decision recorded)

Four timing gaps exist in `mwx_dma_tx_enqueue`, `mwx_mcu_send_mbuf`, `mwx_mcu_wait_resp_int`, `mwx_dma_rx_done` and `mwx_dma_reset`. Those function bodies are byte-identical to the upstream pin `c475fa0`; they are inherited, not introduced by the port.

Decision: **leave as expected failures through Phase 3; track; decide at P5a.**

- Phase 3 commands run in the single init sequence with no reset in flight; the gaps need a concurrent sender or a reset in the middle of a command.
- Step S0 adds a host check that no new Phase 3 command is issued after a failed step or while a reset is pending, so Phase 3 does not widen the exposure.
- At the P5a gate, re-decide: if first-fault evidence shows en1 loss or a recovery failure around a reset, a small reset-generation fix (own diff, own approval) becomes a blocker.
- The existing `--expect-current-gaps` tests stay in place and must keep reporting the same four gaps.

## 3. Steps

Every step is its own diff and its own test change. Steps run in order. A step is not done until its test passes, the MT7921/22 golden sequence is unchanged, and the previously passing suites still pass.

| Step | Change (MT7902 only unless stated) | Files / functions | Host test |
|---|---|---|---|
| S0 | Init-sequence harness (new): compile the real `mwx_init_hw` body with recording stubs. Golden STA/monitor sequences for MT7921/22 recorded. MT7902 baseline recorded. Check: failure injection at each stub step returns the error and sends nothing afterwards. | `tests/mt7902/test-init-sequence.py`, `init-sequence-checks.cpp` (new) | Passes on current code; wrong-order mutation detected |
| S1 | Do not send `MCU_UNI_CMD_SNIFFER` disable in STA init. No new fail-fast for MT7921/22 (upstream policy kept). | `mwx_init_hw` | 7902: no sniffer command; 792x: unchanged |
| S2 | Add `mt7921_mcu_set_rx_filter` (68-byte payload, command `0x0004000a`) and `MCU_CE_CMD_SET_RX_FILTER`. On MT7902 STA init, send filter mode 1, `fif=BIT(31)`, no drop bits, return its error; stop writing `MT_WF_RFCR` and stop setting `DROP_OTHER_UC` for MT7902. | `if_mwxreg.h`, `mwx_init_hw`, new helper | Exact bytes and length; error propagation; no RFCR write on 7902; 792x unchanged |
| S3 | DEV then BSS must both succeed before the WTBL update on MT7902; initial STA enable sends BSS WCID fields (`bmc_tx_wlan_idx`, `sta_idx`) as 0; any non-zero return from the DEV command stops before BSS (positive Darwin errors included). Node WCID and all disable/monitor/792x paths untouched. | `mwx_init_hw`, `mt7921_mcu_uni_add_dev` | Command order; field bytes; failure at DEV, at BSS; WTBL not called on failure; 792x order unchanged |
| S4 | Channel validation: on MT7902, `mt7921_mcu_set_chan_info` returns `EINVAL` for a missing/invalid channel instead of using `ic_channels[6]`. (The INIT-state default-20 MHz rule originally in this step was removed again in S7, see below.) | `mt7921_mcu_set_chan_info` | Invalid, default, AP, width matrix; exact bytes; 792x fallback unchanged |
| S5 | Power table tail: MT7902 writes the real channel count in the tail record; 792x bytes unchanged. Exact 8/16 final-message semantics are not changed (needs independent evidence). | `mt7921_mcu_rate_txpower_band` | Byte-for-byte 792x parity; 7902 tail `n_chan` |
| S6 | P3b RX_PATH: guarded 76-byte `SET_RX_PATH` after the channel domain and before rate power, STA only, selected by boot-arg `mtk7902rxpath` (absent = disabled, as historically). Reply matched strictly by sequence, command ID, status and length; failures propagate; no success is synthesized. | `MtkMwx.cpp` wait-slot struct, `mwx_mcu_send_mbuf` registration, `mwx_mcu_rx_event`, new `mwx_mt7902_start_rx_path` | 76-byte payload and position; enabled/disabled; wrong CID/length/status/timeout; slot reuse; monitor and 792x unchanged |

| S7 | **Correction to S4.** Removed the MT7902 "INIT state: PHY default at 20 MHz" rule. The focused newstate harness (S8) showed an INIT-to-AUTH task would tune the PHY default channel instead of the selected AP. Nothing in this branch calls the optional initial tune that rule was written for. | `mt7921_mcu_set_chan_info` | `test-init-bytes.py`: INIT-state call with a selected AP uses the AP; unset BSS channel uses the PHY default |
| S8 | Focused `mwx_newstate_task` harness (new) running the real `mwx_newstate_task`, `mt7921_set_channel`, `mt7921_mcu_set_chan_info`: selected-AP AUTH tune (from SCAN, INIT and RUN), AUTH tune failure, RUN width switch (20/80 MHz), MT7902 RUN-width failure. **Then** the change: a failed MT7902 RUN width switch takes the common failure path (reset requested, no success callback, no association commands). MT7921/22 keep the upstream behaviour (log and continue). | `mwx_newstate_task`; `tests/mt7902/test-newstate.py` (new) | Red before the change on exactly two MT7902 checks (INIT-to-AUTH tune, RUN-width failure); green after; 4 mutation controls detected |
| S9 | Wrong-ring case for the guarded `RX_PATH` reply: `mwx_dma_rx_done` records the ring being drained in `sc_rx_ring` (saved and restored around `mwx_dma_rx_process`); the strict branch accepts a reply only when that ring is the shared event ring RX0. Anything else is dropped (fail closed; the waiter times out). | `mwx_dma_rx_done`, `mwx_mcu_rx_event`, softc | Envelope matrix (WM2, data ring, no ring), dispatcher test (real `mwx_dma_rx_process`/`mwx_mcu_rx_event`; reply completes from RX0 only), static check that the harness stub matches the production bookkeeping |

### Deferred (not done in this pass)

- **Stopped-scan guard (repo plan row 0006, labelled P3-P4).** A proposed shared lifecycle change affecting all chips ("stopped scan submits nothing, with truthful request completion/retry bookkeeping"). Deferred to Phase 4 with the rest of the scan/WCL work; needs your explicit approval of its shared scope and whole-request tests (T05/T06) before any code.
- **8/16 power final-message semantics.** Unchanged; needs protocol evidence (the repo plan defers the exact change).

### Explicitly not in Phase 3

Scan and WCL changes (Phase 4), **including the proposed shared stopped-scan guard** (repo plan row 0006 is labelled P3-P4; see above), the optional initial home-channel command (and with it the INIT default channel rule), `mtk_skip`, diagnostic patches 0003-0029, installer/Bluetooth, any packaging, any boot-argument change.

## 4. RX_PATH default (decision for the user)

The overall plan proposes `rxpath=1` for the first reference-comparable candidate but does not assert a product default. This implementation keeps the selection explicit: absent boot-arg means disabled. To run the comparable candidate the user sets `mtk7902rxpath=1` (user-controlled). Flipping the source default is a separate decision and is not made here.

## 5. Feasibility in plain terms

- Phase 3 gives the card its MT7902-specific set-up. After Phase 3 alone the driver is expected to load and bring up `en1`, but scanning still follows the older path until Phase 4, so Phase 3 is not an installable candidate.
- First meaningful end-to-end test (scan, join, traffic) is after Phase 4, as in the overall plan.
- Everything below is checked on a host with stubs. It does not prove firmware, ring or PCI behaviour on real hardware.

## 6. Limits of this pass

- Host tests compiled with `g++` on Linux, not the macOS toolchain. Builds B1-B4 are **not run** and must be run on the user's machine before any installation.
- No hardware was used. No hardware result is claimed.
- Source changes are delivered as patch files against `32862f7`; nothing is committed or pushed.

## 7. Implementation record (2026-12-16, same session)

Delivered as one patch per step against `32862f7` (not committed). The seven patches were applied in order to a pristine copy and each step's tests were run at that step. The S1-S3 and S6 sequence tests fail on the pristine tree; S2-S6 byte-level behaviour is proved by mutation controls that reintroduce the old behaviour (all detected). The final stacked tree is byte-identical to the working tree.

| Step | Result | Test evidence |
|---|---|---|
| S0 | Harness added; MT7921/22 STA and monitor goldens pinned; failure-injection table; two harness mutation controls detected | `test-init-sequence.py` |
| S1 | Sniffer disable skipped on MT7902 STA only | sequence test |
| S2 | `mt7921_mcu_set_rx_filter` (68 bytes, `0x0004000a`, mode 1, `BIT(31)`, no reply wait); MT7902 STA no longer writes `MT_WF_RFCR` or sets `DROP_OTHER_UC`; error returned | sequence + `test-init-bytes.py` |
| S3 | MT7902 STA: WTBL update after DEV+BSS succeed; initial BSS enable WCID fields 0; any non-zero DEV enable result stops before BSS | sequence + bytes |
| S4 | MT7902: invalid initial channel returns `EINVAL` (no channel-6 fallback); INIT uses the PHY default at 20 MHz | bytes (real `mt7921_mcu_set_chan_info`) |
| S5 | MT7902 tail power record carries its real channel count; MT7921/22 bytes identical (function diff is only the added block) | bytes (real `mt7921_mcu_rate_txpower_band`) |
| S6 | Guarded `mwx_mt7902_start_rx_path` (76 bytes) called for MT7902 STA between channel domain and rate power; strict reply completion in `mwx_mcu_rx_event` while armed | sequence + bytes + `test-mcu-envelope.py` (reply matrix; 3 production mutations detected) |

| S7 | Removed the INIT-default channel rule (correction to S4) | `test-init-bytes.py` |
| S8 | Newstate harness and MT7902 RUN-width propagation (above) | `test-newstate.py` (4 mutation controls) |
| S9 | RX_PATH wrong-ring case via `sc_rx_ring` | envelope, dispatcher test, static stub-contract check; ring-check and plumbing mutations detected |

Regression: all MT7902 host tests, `lifecycle` (power-cycle, queue, detach, detach-drain with `--expect-current-gaps`) and `throughput` (dma allocation, raw ring, recovery phase 1) pass. The four transport gaps and the detach-drain expected failures are unchanged. Stub sets in `test-power-cycle.py`, `iface-mac-hardware.hpp`, `test-dma-routing.py` and `test-mcu-envelope.py` gained the new helper/field.

### Deviations from the plan text (each deliberate)

1. **WTBL reorder and BSS-field zeroing apply to MT7902 STA only.** Monitor keeps its current order. The DEV-failure early stop applies to MT7902 enable in every mode.
2. **RX_PATH strictness uses an armed softc flag (`sc_rx_path_strict`), not a new field in the wait slot and not a changed `mwx_mcu_send_mbuf` signature.** This keeps the shared transport allocator and every other command untouched; the monitor-mode `SET_RX_PATH` keeps its legacy completion. Slot reuse is covered because the strict branch also requires the slot's command and an unfinished slot.
3. **Shared ring is now enforced (S9).** The first pass relied on the Phase 2 routing alone. `mwx_dma_rx_done` now records the ring being drained in a softc pointer (a two-line change in shared code, consumed only by the strict branch), and the strict branch requires RX0. This adds one shared-code touch point to what the repo plan asked for.
4. **INIT-default channel rule removed (S7).** The repo plan row 0010 mentions an INIT default; the harness showed it can only misfire here (no caller of the optional initial tune exists), so it was removed rather than carried.
5. **Compile fix found by the new test:** `.mode = (uint8_t)(fif ? 1 : 2)` (non-constant narrowing in a braced initializer).

### Not done / still open

- **8/16 power final-message semantics** and the **stopped-scan guard**: not done, as described under Deferred.
- **RX_PATH default:** boot-arg `mtk7902rxpath` absent means disabled. The comparable candidate needs `mtk7902rxpath=1` set by the user.
- **Builds B1-B4 and any hardware run:** not run. `test-iface-mac` and others compile the real HAL bodies with clang (zig-bundled), not the macOS SDK/kext build.
- Phase 4 (scan/WCL) is untouched; Phase 3 output is not an installable candidate.

## 8. Coverage against the repo plan's Phase 3 rows (2026-12-17)

Checked against `MT7902-SELECTIVE-UPSTREAM-OVERALL-IMPLEMENTATION-PLAN-20261205-SOL61HIGH.md`.

| Repo plan item | Status |
|---|---|
| 0001 sniffer exception | Done (S1) |
| 0006 68-byte RX filter and error handling | Done (S2) |
| 0006 shared stopped-scan guard (P3-P4) | **Deferred to Phase 4, needs your approval** |
| 0010 channel validation, no channel-6 fallback | Done (S4); INIT-default part deliberately dropped (S7) |
| 0012 stop at first DEV/BSS failure | Done (S3) |
| 0019 WTBL after DEV+BSS; 0020 initial BSS WCID fields 0 | Done (S3) |
| P3a "AUTH/RUN error": selected-AP AUTH tune independent of the optional initial tune; RUN-width error reaches the caller | Done and tested (S8) |
| 0023 real tail `n_chan`; exact 8/16 marker change | Tail count done (S5); 8/16 deferred by the plan |
| 0022 / P3b guarded `RX_PATH`: wrong CID/status/length/ring/timeout, slot reuse | Done (S6, S9) |
| Builds B1-B3 | **Not run.** A macOS runner on the Hackintosh, reached through an MCP server, is planned for these |
