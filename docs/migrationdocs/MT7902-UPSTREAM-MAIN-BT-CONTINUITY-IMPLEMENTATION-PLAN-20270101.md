# MT7902 upstream `main` migration, Bluetooth & Continuity: implementation plan

2027-01-01, Asia/Manila. **Proposal for approval; documentation only.** Branch `port/mt7902-upstream-20261205`, HEAD `4731337191dadf5063251853b9b68ecbd55dc9f5` (pushed to `origin/port/mt7902-upstream-20261205` in Phase 0.5). Prior audited upstream pin: `c475fa034353fa105ff265844b156774ada505da` (`v2.4.2`).

Migrate the verified MT7902 (`14c3:7902`, subsystem `1a3b:6040`) Wi-Fi driver work onto the latest upstream `main` version of `AirportMtkWlan` **while continuing work on `port/mt7902-upstream-20261205`**, then evaluate, enable where required, and validate **Bluetooth connectivity** and **macOS Continuity features** (BLE + Wi-Fi STA tier first, AWDL tier second). Preserve every verified MT7902 Wi-Fi and Proposal E sleep/wake contract alongside full MT7921/MT7922 parity.

This document authorizes **no** driver or test source edits, no upstream fetch/merge/rebase, no commits or pushes, and no installation, EFI, boot-argument, reboot, or power actions. Rules carried from [AGENTS.md](../../AGENTS.md): preserve all working changes, evidence, and generated artifacts; never delete files; keep MT7902 behavior explicitly chip-gated; obtain concrete per-file approval before modifying driver source.

---

## 1. Evidence, pinned baselines and limits

Read order: [Sixth-Boot Proposal E Handoff](MT7902-P5B-SIXTH-BOOT-PROPOSAL-E-PASS-HANDOFF-20270101.md) → [Overall Selective Upstream Plan](MT7902-SELECTIVE-UPSTREAM-OVERALL-IMPLEMENTATION-PLAN-20261205-SOL61HIGH.md) → [Phase 3 Plan](MT7902-PHASE3-IMPLEMENTATION-PLAN-20261216.md) → [Upstream Branch Setup Receipt](MT7902-UPSTREAM-BRANCH-SETUP-20261205.md).

### Pinned identities at plan creation

| Artifact / Ref | Identity | Notes |
|---|---|---|
| Current branch & `HEAD` | `port/mt7902-upstream-20261205` @ `4731337191dadf5063251853b9b68ecbd55dc9f5` | 23 commits above `c475fa0`; 5 atomic tip commits (`9ce5010..4731337`) pushed to `origin` in Phase 0.5. |
| Prior audited upstream pin | `c475fa034353fa105ff265844b156774ada505da` (`v2.4.2`) | Matched by `origin/main` and `refs/remotes/review-upstream/main-20261205-port-setup` before M1 fetch. |
| Target upstream source | `https://github.com/Arxusion/AirportMtkWlan.git` (`main`) / `origin/main` | **Unfetched / provisional** until M1 records exact fetched SHA, ref, and delta receipt. |
| Untracked working tree file | `docs/migrationdocs/MT7902-P5B-SIXTH-BOOT-PROPOSAL-E-PASS-HANDOFF-20270101.md` | Preserved untouched; not committed in Phase 0.5. |
| Installed rollback EFI kext | `AirportMtkWlan.kext` Tahoe B1 Release (Proposal E), UUID `CDBC5F15-D55B-3469-B44C-B2F00526A156` | Boot-args `mtk_cc=PH`; retain intact as known-good rollback across all migration and BT/Continuity trials. |

### Evidence boundaries (separate verified facts from open unknowns)

| Evidence | What it establishes | What it does not establish |
|---|---|---|
| Sixth-boot Proposal E captures (`232807`, `233559`) on `CDBC5F15-D55B-3469-B44C-B2F00526A156` (`macOS 26.5.2 / 25F84`, `mtk_cc=PH`) | 2/2 clean consecutive sleep/wake cycles (~3 min and ~20.4 min sleep); Attempt-1 full reset (~150 ms); WFDMA parked (`glo=0x5030b870`); zero `MTKWiFiMCUTimeouts`/`DMAStalls`/`RxDeafResets`/`SysPMFailures`/`ierr`/`oerr`; clean auto-rejoin on 2.4 GHz (`DYWIFI` ch 11); 100% non-DHCP-gap ping pass. | Compatibility with upstream `main` commits after `c475fa0`; 5 GHz extended soak; Bluetooth functionality or Wi-Fi/BT coexistence; BLE or AWDL Continuity functionality. |
| Current `bluetooth/` tree on `c475fa0` (`AirportMtkBtFw`, `AirportMtkBtPatcher`, `MtkBtIds.hpp`) | Contains MT7921/MT7961 and MT7922 USB VID:PID tables and BAM remap to `13D3:3568`; **zero** MT7902 references on `c475fa0`. | Whether latest upstream `main` added MT7902 BT/USB support or newer BT/BAM fixes; what exact USB VID:PID, BCD/ROM version, and firmware the target machine's MT7902 companion BT controller exposes. |
| Commit `dbb282d` MT7902 AWDL gate (`AirportItlwmV2.cpp`, `AirportItlwmSkywalkInterface.cpp`) | Explicitly disables AWDL on MT7902 (`MtkAwdlDisableReason = unsupported-chip`) so Tahoe STA/WCL stability is unaffected by unvalidated AWDL paths. | Whether MT7902 hardware/firmware supports upstream `main`'s AWDL channel-switch/sync/action-frame/VIF contracts, or whether enabling AWDL regresses STA/sleep-wake stability. |

**Rule carried from the overall plan:** treat any fetched `main` tip as provisional until M1 records source URL, retained ref, full SHA, file-by-file delta, and test/build manifest equivalence. No old line anchor or host test result silently certifies a changed upstream tip.

---

## 2. Product boundary and preserved contracts

Scope remains **MT7902 (`14c3:7902`) support only**, preserving existing MT7921/MT7922 behavior, APIs/ABI, firmware selection, and regression suites. Existing-chip tests must never be weakened to accommodate MT7902.

### Preserved Wi-Fi contracts (must survive migration to latest `main` unchanged in behavior)

| Contract | Concrete requirement on latest `main` | Verification |
|---|---|---|
| PCI & HAL identity | `0x790214c3` in both `Info.plist` files; explicit `isMT7902()` / HAL matcher / hardware enum / labels ahead of 7921 fallback; `7961/0608/7922/0616` mappings untouched. | `test-pci-match --expect-mt7902`, `test-firmware` |
| Pinned MT7902 Wi-Fi firmware pair | Retain exact embedded lookup entries without modifying 792x arrays: `mwx-mt7902_patch_mcu_1_1_hdr` (`119328` B, SHA-256 `d73ba9e982f781221a2b9f10c42031f20a9dce046929fc0d55c791a417efe30a`) and `mwx-mt7902_ram_code_1` (`716944` B, SHA-256 `b5958ac72c71fb8405e080f52d378d02b484812b9f1010c8843727056bbfc998`). | `test-firmware`, retained build manifest |
| DMA / IRQ / MCU transport | TX15 MCU, TX16 FWDL, shared RX0/512 event ring, WM2 masked, MT7902 prefetch layout (`RX0–3: 0x0..0xc0`, `TX0–6: 0x100..0x280`, `TX15: 0x2c0`, `TX16: 0x300`), shared-ring strict `SET_RX_PATH` reply validation. | `test-dma-routing`, `test-mcu-envelope`, `test-mcu-transport-schedules --expect-current-gaps` |
| STA init, channel, power & `SET_RX_PATH` | No MT7902 STA `SNIFFER` disable; 68-byte MCU RX filter; DEV+BSS before WTBL; initial BSS WCID fields 0; validated channel (no ch-6 fallback); RUN-width error propagation; real tail power `n_chan`; default-on startup `SET_RX_PATH` with opt-out boot-arg (`012fecd`). | `test-init-sequence`, `test-init-bytes`, `test-init-hardware`, `test-newstate` |
| Scan, WCL, LQM & minimal telemetry | Requested-scan deferral, stopped-scan guard, MT7902 scan dwell/timeout/cancel/probe suppression, startup preinit hardening (`791785b`), WCL/LQM parity, minimal first-fault telemetry (`dbb282d`). | `test-scan-lifecycle`, `test-iface-mac`, `test-link-publication`, `test-wcl-lqm-awdl` |
| Lifecycle & Proposal E sleep/wake | MT7902 deep-sleep-enable exception, `systemPower` gate wait fix, Hunk E1 (WFDMA park on legacy suspend), Hunk E2 (`MT_CONN_ON_MISC` post-WFSYS settle), Hunk E3 (PCIe FLR fallback) (`008d64d`). | `test-syspm`, `test-wfsys-reset`, `lifecycle/*`, Hardware Gate W1 |

### New target contracts (Bluetooth & Continuity)

| Contract | Concrete requirement | Boundary / gate |
|---|---|---|
| Bluetooth connectivity (`AirportMtkBtFw` + `AirportMtkBtPatcher`) | Detect and initialize the MT7902 companion USB Bluetooth controller (using upstream support if present on latest `main`, or explicitly chip-gated MT7902 VID:PID / firmware / BAM remap additions if absent). Preserve all MT7921/MT7922 USB IDs and BAM remap rules. | M1 live hardware + upstream audit → M3 concrete proposal & Hardware Gate B1 |
| Continuity Tier 1 (BLE + Wi-Fi STA) | Handoff, Universal Clipboard, AirDrop BLE discovery, Instant Hotspot signaling, and Auto Unlock (where supported by SMBIOS/Apple ID) functioning with Wi-Fi STA + Bluetooth active, independent of AWDL. | M4a / Hardware Gate C1 |
| Continuity Tier 2 (AWDL / Wi-Fi P2P) | AirDrop file transfers, Continuity Camera, Sidecar, iPhone Mirroring. Evaluate latest `main`'s AWDL path for MT7902 behind an **explicit opt-in boot-arg first** so default STA + Proposal E sleep/wake stability cannot silently regress; promote default only after separate hardware pass and user approval. | M4b / Hardware Gate C2 |

---

## 3. Current MT7902 branch surface and upstream reconciliation rules

Our branch delta (`c475fa0..4731337`) touches **15 driver/firmware source files**, plus MT7902-specific tests, diagnostics/retained build tools, and migration docs. None of the MT7902-only tests/tools/docs are expected to conflict with upstream `main`; conflict risk concentrates in the 15 driver/firmware files below.

| File(s) | Current MT7902 scope on `4731337` | Upstream conflict risk | Reconciliation rule during M1/M2 |
|---|---|---|---|
| `SimpleMtkWlan/Info.plist`, `AirportMtkWlan/WCL/Info.plist` | Adds `0x790214c3` PCI match ID; preserves 7961/0608/7922/0616. | Low–Medium (version bumps, OS keys) | Keep upstream version/ABI/dependency keys; retain `0x790214c3` in both plists. |
| `include/FwBinary.cpp` | Appends pinned MT7902 patch + RAM arrays and lookup table entries. | Low–Medium (new upstream FW blobs) | Preserve all upstream FW arrays/updates; keep exact pinned MT7902 pair hashes unchanged. |
| `include/HAL/MtkHalService.hpp`, `SimpleMtkWlan/hal_mwx/if_mwxreg.h`, `SimpleMtkWlan/hal_mwx/MtkMwx.hpp` | `isMT7902()` virtual hook, ring/RX-filter constants, softc fields for strict `RX_PATH`, sysPM/sleep/wake, first-fault telemetry. | Medium | Adapt to any upstream struct/virtual API changes; verify zero ABI breaks for `SimpleMtkWlan` and `AirportMtkWlan`. |
| `SimpleMtkWlan/hal_mwx/MtkMwx.cpp` | Core MT7902 HAL: identity, FW select, TX15/TX16/RX0/prefetch, STA init, RX filter, channel/power, guarded `SET_RX_PATH` (default-on w/ opt-out), scan lifecycle, deep-sleep exception, Proposal E E1/E2/E3, minimal telemetry. | **High** | Audit every upstream hunk in `c475fa0..<latest-main>` line-by-line. Adopt upstream improvements for shared/792x paths; verify every MT7902 chip-gate still applies at all lifecycle/reset/resume/scan entries. |
| `SimpleMtkWlan/SimpleMtkWlan.hpp`, `SimpleMtkWlan/SimpleMtkWlan.cpp`, `SimpleMtkWlan/pm.cpp` | `systemPower` gate wait fix (`008d64d`), startup preinit/scan deferral hooks, MT7902 PM plumbing. | **High** | Compare `pm.cpp` and `SimpleMtkWlan.cpp` carefully against upstream `main`; do not drop `008d64d` gate-wait or wake-reload fixes unless upstream provably supersedes them with an equivalent tested contract. |
| `AirportMtkWlan/AirportItlwmV2.hpp`, `AirportMtkWlan/AirportItlwmV2.cpp`, `AirportMtkWlan/AirportItlwmSkywalkInterface.cpp`, `AirportMtkWlan/AirportItlwmEthernetInterface.cpp`, `AirportMtkWlan/WCL/WCL.cpp` | `isMT7902()` delegation, WCL/scan deferral, link-down/MAC rollback, Tahoe LQM compatibility, `dbb282d` MT7902 AWDL gate. | **High** (especially if upstream evolved AWDL/WCL/Tahoe) | Keep upstream WCL/Skywalk/AWDL fixes for MT7921/22 intact. Keep MT7902 AWDL gated off during M2 parity pass; separately evaluate opt-in MT7902 AWDL in M4b. |
| `bluetooth/AirportMtkBtFw/*`, `bluetooth/AirportMtkBtPatcher/*` | Untouched on `4731337` (pure `c475fa0`). | Low (clean upstream fast-forward) | Take latest upstream `main` wholesale in M2; audit in M1 and propose chip-gated MT7902 additions only in M3 if needed. |
| `tests/mt7902/*`, `tests/diagnostics/*`, `tools/mt7902-*`, `docs/migrationdocs/*` | MT7902 host harnesses, retained build scripts, live monitor/summarizer, handoffs. | Low (additive paths) | Keep all existing files and evidence; update test extractors/build manifests only to match new upstream signatures/source lists without weakening any oracle. |

---

## 4. Branch migration strategy (staying on `port/mt7902-upstream-20261205`)

Two branch realities govern how we move `port/mt7902-upstream-20261205` onto latest `main`:
1. `4731337` is already **pushed** to `origin/port/mt7902-upstream-20261205` (Phase 0.5), giving us a preserved remote checkpoint of the verified `v2.4.2` + Proposal E state.
2. `c475fa0..4731337` contains **23 non-linear commits**, including an early snapshot (`10245b1`), a merge commit (`a8204a7`), and historical restore/fixup commits (`c855986`, `3c51343`, `627ddb0`, `b1e0749`). **Blindly running `git rebase` across all 23 commits is rejected** — it would trigger redundant mid-history conflicts on superseded commits and rewrite pushed history unnecessarily.

Instead, M1's delta audit will select between two explicit, safe strategies on `port/mt7902-upstream-20261205` (requiring user approval before execution in M2):

| Strategy | Mechanics on `port/mt7902-upstream-20261205` | When to choose | Pros / Trade-offs |
|---|---|---|---|
| **Strategy A — Audited Merge (default preference while pushed)** | Record local backup ref at `4731337`, merge frozen `<latest-main>` into `port/mt7902-upstream-20261205`, resolve each conflicted file per the approved M1 map, then add small function-focused compatibility commits for any upstream API/test/build updates. | Upstream delta `c475fa0..<latest-main>` is incremental or localized (file layout intact, manageable conflicts). | Preserves pushed history (no force-push), retains full Proposal E commit ancestry, clean fast-forward of untouched upstream subtrees (`bluetooth/`, `installer/`, etc.). |
| **Strategy B — Preserved Checkpoint Ref + Clean Atomic Replay** | Create a permanent local backup branch/tag at `4731337`, reset `port/mt7902-upstream-20261205` to frozen `<latest-main>`, and reapply the MT7902 work as a fresh, ordered atomic commit stack (identity/FW → DMA/rings/MCU → init/channel/power/`RX_PATH` → scan/WCL/telemetry → PM/Proposal E → tests/tools/docs). | Upstream `main` heavily refactored `MtkMwx.cpp`, `AirportItlwmV2.cpp`, or directory structure such that a 3-way merge is noisier than a clean per-function port. | Produces a linear, PR-ready atomic stack directly on latest `main`, but requires an explicitly user-authorized `--force-with-lease` if later pushed to `origin/port/mt7902-upstream-20261205`. |

---

## 5. Small increments and decision gates (M0 → M4)

Every phase records a retained receipt (exact SHAs, file diffs, command outputs, test/build logs). A gate fails on any unexplained regression, extraction/compile error, or broken MT7921/MT7922 parity. Hardware-unavailable items are recorded as `NOT RUN`, never `PASS`.

| Phase | Work and order | Exact host / build acceptance | Hardware acceptance / gate |
|---|---|---|---|
| **M0 (Done — Phase 0.5)** | Push verified Proposal E stack (`9ce5010..4731337`) to `origin/port/mt7902-upstream-20261205` via Gemini Helium Low without modifying working tree. | Verified exit 0 (`9ce5010..4731337` on `origin`); `MT7902-P5B-SIXTH-BOOT-PROPOSAL-E-PASS-HANDOFF-20270101.md` untouched. | Already backed by Sixth-Boot Proposal E PASS (`CDBC5F15-...`). |
| **M1: Dual discovery audit (zero source edits)** | 1. Safely fetch `https://github.com/Arxusion/AirportMtkWlan.git` `main` (and check `origin/main`) into a retained ref (`refs/remotes/review-upstream/main-20270101`, using `gc.auto=0`, `maintenance.auto=false`, `--no-auto-maintenance`, `--no-tags`, no prune/force).<br>2. Audit `c475fa0..<latest-main>` across Wi-Fi (`SimpleMtkWlan/`, `AirportMtkWlan/`, `WCL/`, AWDL), `bluetooth/`, `tests/`, and build scripts; map overlaps against the 15 touched files.<br>3. On the target Hackintosh (read-only), capture companion MT7902 USB Bluetooth `VID:PID`, BCD/ROM rev, loaded BT kexts, `system_profiler SPBluetoothDataType`, and Continuity capability properties.<br>4. Deliver an audited delta receipt + concrete per-file M2 migration proposal (with Strategy A vs. B recommendation) + M3/M4 feasibility findings. | Reproducible fetch receipt (URL, ref, full SHA), complete overlap matrix, live read-only BT/Continuity inventory. Zero tracked source edits. | None. **Gate:** explicit user approval of frozen target SHA, Strategy A/B, and concrete M2 per-file diff scope before touching source. |
| **M2: Wi-Fi migration onto latest `main` (parity gate)** | 1. Create local backup ref at `4731337`.<br>2. Execute approved Strategy A or B on `port/mt7902-upstream-20261205` to transfer all MT7902 Wi-Fi + Proposal E changes onto frozen `<latest-main>`. Keep MT7902 AWDL gate safe-off during parity validation.<br>3. Reconcile `tests/mt7902/*`, upstream `tests/*`, and `tools/mt7902-build-retained.py` manifest with latest `main` without weakening any oracle or 792x golden.<br>4. Run full host test suites and retained macOS builds `B1–B4`. | All MT7902 host tests (`tools/mt7902-run-host-tests.sh`) PASS (same preserved `--expect-current-gaps` where applicable); all applicable upstream non-MT7902 tests PASS; builds `B1–B4` PASS with verified UUID, plist, ABI, and pinned FW hashes. | **Hardware Gate W1 (user-controlled EFI install & reboot, keeping `CDBC5F15-...` as rollback):** verify PCI/HAL attach, `en1` up, scan/join/traffic, and ≥2 consecutive sleep/wake cycles via `tools/mt7902-live-monitor.sh` + `DIGEST.md` with zero MCU/DMA/PM/ierr/oerr regressions vs. Sixth Boot. |
| **M3: Bluetooth connectivity & coexistence gate** | 1. Compare M1 live MT7902 USB BT hardware data against latest `main`'s `bluetooth/` (`AirportMtkBtFw`, `AirportMtkBtPatcher`, `MtkBtIds.hpp`).<br>2. If MT7902 BT is not yet covered upstream, present a concrete, chip-gated BT source proposal (USB VID:PID match/remap table, firmware pair/loader if required, BAM remap) preserving every MT7921/MT7922 ID and path.<br>3. Add a **retained, non-deleting Bluetooth build adapter** (`BT1`/`BT2`, refusing existing output dirs; do **not** run `bluetooth/build-bluetooth.sh` unchanged because it runs `rm -rf` on fixed `build/Release` paths) plus host checks for VID:PID tables and bundle plists. | Host VID:PID / remap / plist / kext validation checks PASS (including 7921/7922 parity); retained `BT1` (`AirportMtkBtFw.kext`) and `BT2` (`AirportMtkBtPatcher.kext`) builds PASS with verified `plutil`, x86_64 KEXTBUNDLE, symbols, and UUIDs. | **Hardware Gate B1 (user-controlled EFI install & reboot):** BT controller appears and initializes cleanly; firmware downloads without USB/HCI stall; classic + BLE pairing and active audio/HID link succeed; simultaneous Wi-Fi + BT traffic runs without Wi-Fi DMA/MCU stalls; ≥2 sleep/wake cycles restore both Wi-Fi and BT cleanly. |
| **M4a: Continuity Tier 1 (BLE + Wi-Fi STA)** | With M2 (Wi-Fi) + M3 (BT) passing and AWDL still at safe default, validate BLE + STA Continuity stack and inspect macOS Continuity/Handoff/AirDrop IORegistry and system capability flags. | Confirm zero driver regressions; document macOS Continuity capability flags (`Bluetooth` LE advertising, Handoff/Continuity support bits, Wi-Fi STA state). | **Hardware Gate C1:** verify Handoff, Universal Clipboard, AirDrop BLE discovery (device visibility), Instant Hotspot signaling, and Auto Unlock (if paired Watch/SMBIOS supports it) across wake cycles. |
| **M4b: Continuity Tier 2 (AWDL evaluation & opt-in)** | 1. Audit latest `main`'s AWDL architecture (`MtkAWDLInterface`, `AirportItlwmV2.cpp`, `AirportItlwmSkywalkInterface.cpp`, `WCL.cpp`, `MtkMwx.cpp` AWDL/channel/action paths) against MT7902 hardware/firmware contracts and our `dbb282d` gate.<br>2. Present a concrete proposal to test MT7902 AWDL behind an **explicit opt-in boot-arg** (keeping default safe-off until proven) with unit/host tests covering both default-off and opt-in-on paths plus MT7921/22 parity.<br>3. Build `B4` (`--wifi-only 0`, Tahoe Full-Suite) via retained builder. | `test-wcl-lqm-awdl` and upstream `awdl/*` suites PASS; default MT7902 behavior unchanged without opt-in flag; `B1–B4` builds PASS. | **Hardware Gate C2 (user-controlled boot-arg opt-in):** verify `awdl0` bring-up without panic/MCU timeout; test AirDrop file transfer (send & receive), Continuity Camera, Sidecar, and iPhone Mirroring; verify STA traffic + sleep/wake still pass cleanly. Any default-enablement change is a separate follow-on decision. |

---

## 6. Exact validation commands, build contract and hardware acceptance matrix

### Host test commands (non-deleting, fresh output root outside source tree)

```sh
tools/mt7902-run-host-tests.sh --source /Volumes/Storage/DevShit/AirportMtkWlan --out-root <FRESH_OUT_ROOT> --run-id <RUN_ID>
```

Additional upstream suites (audited for non-deletion before execution; never run deleting `tests/run-all.sh`):
- `tests/throughput/` (`test_dma_allocation.py`, `test-rx-raw-ring.py`, `test-recovery-phase1.py`, `test-perf-fixes.py`, `test_tx_wtbl_ba.py`, `test_amsdu_*.py`)
- `tests/lifecycle/` (`test-power-cycle.py`, `test-queue.py`, `test-detach.py`, `test-detach-drain.py`)
- `tests/awdl/` (`test-sequoia-awdl-guard.py`, `test-mcu-timeout.py`, plus any new upstream AWDL/Continuity tests added after `c475fa0`)
- `tests/diagnostics/` (`test-mt7902-monitor.py`, `test-mt7902-efi-install.py`)
- Any new `tests/bluetooth/` or M3 MT7902 Bluetooth VID:PID / remap host tests introduced during migration.

### Retained build contract

**Wi-Fi builds (`B1–B4`)** via existing non-deleting retained runner (never run `build-macos.sh` directly):

```sh
tools/mt7902-run-b1-b3.sh --source /Volumes/Storage/DevShit/AirportMtkWlan --out-root <FRESH_OUT_ROOT> --run-id <RUN_ID> --with-b4
```

- `B1`: `AirportMtkWlan`, Tahoe (`__MAC_26_0`), Release, `WIFI_ONLY=1`
- `B2`: `AirportMtkWlan`, Sequoia (`__MAC_15_2`), Release, `WIFI_ONLY=1`
- `B3`: `SimpleMtkWlan`, Release
- `B4`: `AirportMtkWlan`, Tahoe (`__MAC_26_0`), Release, `WIFI_ONLY=0` (Full-Suite / AWDL comparator & M4b test target)

**Bluetooth builds (`BT1–BT2`, M3 deliverable):**
- `bluetooth/build-bluetooth.sh` currently runs `rm -rf` against fixed `build/Release/obj-*` and `build/Release/*.kext` paths and **must not be executed unchanged**.
- In M3, add a retained non-deleting Bluetooth build mode (extending `tools/mt7902-build-retained.py` or a companion `tools/mt7902-build-bt-retained.py`) that refuses existing output directories, compiles `BT1` (`AirportMtkBtFw.kext`) and `BT2` (`AirportMtkBtPatcher.kext`) into fresh timestamped directories, and verifies `plutil`, x86_64 KEXTBUNDLE Mach-O, `_kmod_info`, Lilu/IOKit imports, UUID, and manifest hashes.

### Hardware acceptance matrix (captured via `tools/mt7902-live-monitor.sh` + `DIGEST.md`)

Every result must be recorded strictly as `PASS`, `XFAIL` (with exact oracle), `UNSUPPORTED`, `NOT RUN`, or `ERROR/BLOCKED`.

| Gate | Target area | Pass criteria | Failure / stop condition |
|---|---|---|---|
| **W1** | Migrated Wi-Fi + Proposal E parity (`M2`) | Clean PCI/HAL attach & `en1` up; scan + join + steady pings; ≥2 consecutive sleep/wake cycles with Attempt-1 reset, `MTKSysPMFailures=0`, `MTKWiFiMCUTimeouts=0`, `DMAStalls=0`, `RxDeafResets=0`, `ierr=0`, `oerr=0`, clean auto-rejoin. | Any regression vs. Sixth-Boot Proposal E (`CDBC5F15-...`) blocks M3/M4 until isolated and fixed in M2. |
| **B1** | Bluetooth connectivity & coexistence (`M3`) | MT7902 USB BT enumerates, loads firmware, enables Bluetooth in macOS; pairs classic + BLE peripherals; sustains concurrent Wi-Fi + BT activity without Wi-Fi MCU/DMA stalls or BT disconnects; ≥2 sleep/wake cycles recover both Wi-Fi and BT cleanly. | USB/HCI hang, Lilu/BAM panic, firmware load failure, or Wi-Fi coexistence regression stops progression to M4 until resolved. |
| **C1** | Continuity Tier 1 — BLE + STA (`M4a`) | Handoff, Universal Clipboard, AirDrop BLE discovery, and Instant Hotspot signaling work bidirectionally with a companion Apple device, and survive sleep/wake. | Distinguish macOS account/SMBIOS/BLE-advertising issues from driver/BT issues using logs and IORegistry before proposing driver edits. |
| **C2** | Continuity Tier 2 — AWDL opt-in (`M4b`) | Under explicit opt-in boot-arg on `B4` (`WIFI_ONLY=0`), `awdl0` comes up cleanly; AirDrop file transfer (send/receive) and applicable AWDL Continuity features (Continuity Camera / Sidecar / Mirroring) complete; STA Wi-Fi and sleep/wake remain zero-error. | Kernel panic, `wifip2pd` crash, MCU timeout, STA drop, or wake failure under AWDL keeps MT7902 AWDL disabled by default and records exact first-fault capture. |

---

## 7. Preservation, rollback and approval boundary

- **Preserved checkpoints:**
  - Remote `origin/port/mt7902-upstream-20261205` @ `4731337191dadf5063251853b9b68ecbd55dc9f5` (pushed in Phase 0.5).
  - Local backup ref to be created at `4731337` before any M2 branch operation.
  - Known-good EFI rollback kext: Proposal E `AirportMtkWlan.kext` (UUID `CDBC5F15-D55B-3469-B44C-B2F00526A156`).
  - All existing `docs/migrationdocs/*`, `tests/*`, `tools/*`, and desktop captures remain preserved in place; zero deletions.
- **Commit and push policy:**
  - No commits or pushes occur without explicit user request.
  - Before any future requested push, work is split into logically atomic, function-focused commits with matching tests and separated docs/tooling (never a catch-all commit).
- **Explicit approval boundaries required before proceeding:**
  1. **M1 approval (next immediate step):** authorize safe read-only fetch of upstream `https://github.com/Arxusion/AirportMtkWlan.git` `main` (and `origin/main` check) into a retained ref, plus read-only local `ioreg` / `system_profiler` Bluetooth & Continuity inspection on this machine.
  2. **M2 approval (after M1 report):** approve the frozen target `main` SHA, Strategy A vs. Strategy B on `port/mt7902-upstream-20261205`, and the concrete per-file Wi-Fi migration diff scope.
  3. **M3 approval (after W1 pass):** approve any concrete chip-gated MT7902 Bluetooth source changes (if not already present in latest `main`) and the retained BT build adapter.
  4. **M4b approval (after B1 + C1 pass):** approve any concrete opt-in MT7902 AWDL boot-arg / source scope before testing AWDL-backed Continuity.
