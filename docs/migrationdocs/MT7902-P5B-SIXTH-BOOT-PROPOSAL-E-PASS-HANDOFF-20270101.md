# MT7902 Phase 5b Sixth-Boot Minor Handoff — Proposal E Hardware Pass & Atomic Local Commits

- **Date**: 2027-01-01
- **Branch**: `port/mt7902-upstream-20261205`
- **Current `HEAD`**: `4731337191dadf5063251853b9b68ecbd55dc9f5` (5 local atomic commits ahead of `origin/port/mt7902-upstream-20261205` at `9ce5010131915d0b9b55ac91d6a3c00477629d13`; **not pushed**)
- **Previous handoff**: `docs/migrationdocs/MT7902-P5B-FIFTH-BOOT-WAKE-RESET-HANDOFF-20261231.md`
- **Installed Boot EFI build**: `AirportMtkWlan.kext` Tahoe B1 Release (Proposal E), UUID `CDBC5F15-D55B-3469-B44C-B2F00526A156`, boot-args `mtk_cc=PH`
- **Hardware captures analyzed (on Proposal E UUID `CDBC5F15-D55B-3469-B44C-B2F00526A156`)**:
  - `/Users/rog/Desktop/mt7902-monitor-20261231-232807` (Wake #1, ~3 min sleep)
  - `/Users/rog/Desktop/mt7902-monitor-20261231-233559` (Wake #2, ~20.4 min sleep gap in ~25.5 min capture, same boot)
- **Target chipset**: MediaTek MT7902 (`14c3:7902`, subsystem `1a3b:6040`), preserving MT7921/MT7922 parity

---

## 1. Proposal E Real-Hardware Validation Result: PASS (2/2 Clean First-Attempt Wakes)

Both consecutive sleep/wake cycles on the same boot (`macOS 26.5.2 / 25F84`, `mtk_cc=PH` only) met every Proposal E acceptance criterion:

| Metric | `232807` (Wake #1, ~3 min sleep) | `233559` (Wake #2, ~20.4 min sleep) |
|---|---|---|
| `MTKSysPMSuspends / Resumes / FwReloads` | `0 -> 1` / `0 -> 1` / `0 -> 1` | `1 -> 2` / `1 -> 2` / `1 -> 2` |
| `MTKSleepSuspendStatus` / `MTKWakeResumeStatus` | `0` / `0` | `0` / `0` |
| `MTKSysPMFailures` / `MTKSysPMLastError` | `0` / `0` | `0` / `0` |
| `MTKWiFiMCUTimeouts` / `DMAStalls` / `RxDeafResets` | `0` / `0` / `0` | `0` / `0` / `0` |
| `dma state (before full reset)` | `glo=0x5030b870` (TX/RX parked) | `glo=0x5030b870` (TX/RX parked) |
| Full Reset Duration & Attempt | `151 ms` (`[436.172 -> 436.323]`, Attempt 1) | `149 ms` (`[610.036 -> 610.185]`, Attempt 1) |
| Patch Sem / FW Ready | `2 ms` / `89 ms` | `2 ms` / `87 ms` |
| `RX path ok` / Auto-Rejoin (`DYWIFI` ch 11) | `control=1` / `LINK_STATE_IS_UP` in `3.8 s` | `control=1` / `LINK_STATE_IS_UP` in `4.1 s` |
| Pre-Sleep / Post-Wake Pings (`1.1.1.1`) | `169/169` / `75/75` (4 s wake DHCP gap) | `62/62` / `216/216` (4 s wake DHCP gap) |
| RX/TX Errors (`ierr` / `oerr` / `RxFillFail`) | `0` / `0` / `0` | `0` / `0` / `0` |

- **Hunk E1 (WFDMA park on legacy suspend)**: Verified on hardware (`glo=0x5030b870` before reset on both wakes vs `0x5030b875` pre-E).
- **Hunk E2 (`MT_CONN_ON_MISC` post-WFSYS settle)**: Zero stale `firmware already downloaded status=0x00000003` skips, zero `GET_NIC_CAPAB response size error`, zero `command 10` timeouts.
- **Hunk E3 (PCIe FLR escalation)**: Not needed on either wake (Attempt 1 succeeded in ~150 ms); remains active as fallback.
- **H2 (LANless connected experience)**: User confirmed consistent LANless Wi-Fi stability across all experiments, backed by 100% non-DHCP-gap ping pass and zero driver errors across `173321`, `232807`, and `233559` (formal plan coverage targets in `MT7902-SELECTIVE-UPSTREAM-OVERALL-IMPLEMENTATION-PLAN-20261205-SOL61HIGH.md` remain optional bookkeeping milestones).

---

## 2. Local Atomic Commit Stack (`port/mt7902-upstream-20261205`, Not Pushed)

Committed cleanly via 5 function-focused commits (verified byte-for-byte identical to the pre-commit verified working tree):

1. `dbb282dc594297799e39284c3182879ffd4656b4` — `Add MT7902 WCL/LQM/AWDL gating and minimal first-fault telemetry`
2. `791785bb1bee3233af054bb6e191da2a86a23db0` — `Harden MT7902 scan lifecycle, WCL deferral, and startup preinit`
3. `012fecde9c5f9079db1d7082af0355cb014b71b0` — `Default MT7902 startup SET_RX_PATH on with opt-out boot-arg`
4. `008d64d42300822211f063246a1d7ffc5ccb33ed` — `Fix systemPower gate wait and MT7902 sleep/wake reload path`
5. `4731337191dadf5063251853b9b68ecbd55dc9f5` — `Add MT7902 diagnostics, EFI installer tooling, and migration docs`

---

## 3. Starting State for Next Conversation

- **No open MT7902 driver bugs or pending source fixes.**
- **Working tree**: Clean aside from this new untracked minor handoff doc (`docs/migrationdocs/MT7902-P5B-SIXTH-BOOT-PROPOSAL-E-PASS-HANDOFF-20270101.md`).
- **Awaiting user direction** on the next phase/plan (e.g. pushing the commit stack, optional 5 GHz / extended H1–H3 soak, packaging/release prep, or next roadmap item).
