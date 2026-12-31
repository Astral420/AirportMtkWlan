# MT7902 Phase 5b Fifth-Boot Handoff — Long-Sleep Capture Analysis & Proposal E (MT7902 DMA Park, `MT_CONN_ON_MISC` Settle & FLR Escalation)

- **Date**: 2026-12-31
- **Branch**: `port/mt7902-upstream-20261205`
- **Base `HEAD`**: `9ce5010131915d0b9b55ac91d6a3c00477629d13` (uncommitted Phase 4 + `systemPower()` in-gate fix + `ieee80211_setmode()` + Proposals A, B, D, **E** + hardened EFI installer and tests in working tree)
- **Previous handoff**: `docs/migrationdocs/MT7902-P5B-FOURTH-BOOT-5GHZ-SLEEP-SYSPM-HANDOFF-20261231.md`
- **Hardware capture analyzed (on Proposal D build UUID `A2B73FE5-C9A4-3F03-8089-7174212450B1`)**:
  - Long-sleep capture (~30 min sleep, H1 warm-reboot & H3 sleep/wake): `/Users/rog/Desktop/mt7902-monitor-20261231-173321`
  - User also confirmed survival across H1 warm reboots and an additional ~1-hour sleep cycle with Wi-Fi rejoining cleanly.
- **Currently installed Boot EFI build**: `disk1s1` → `EFI/OC/Kexts/AirportMtkWlan.kext`, Tahoe B1 Release (Proposal D), UUID `A2B73FE5-C9A4-3F03-8089-7174212450B1`, boot-args `mtk_cc=PH`
- **Newly built & verified Proposal E release kext (ready to install)**:
  - **B1** (Tahoe Wi-Fi-only `AirportMtkWlan.kext`): `/Users/rog/.gemini/antigravity/brain/84fbcc0e-dc9e-47d7-8f30-10b18442f0c2/scratch/p5b-e-b1-b4-1/B1/AirportMtkWlan.kext` (UUID `CDBC5F15-D55B-3469-B44C-B2F00526A156`)
- **Target chipset**: MediaTek MT7902 (`14c3:7902`, subsystem `1a3b:6040`), preserving MT7921/MT7922 parity

---

## 1. Executive Summary

1. **Proposal D eliminated suspend-side `HIF_CTRL` timeouts and survived H1 + long sleep cycles on real hardware (`26.5.2` / `25F84`).**
   - Booted cleanly with `mtk_cc=PH` only (`A2B73FE5-C9A4-3F03-8089-7174212450B1`), survived H1 warm reboots, ran **523/523 (100%)** pre-sleep `1.1.1.1` pings, and entered a ~30-minute sleep (`17:42:38`) with **zero `cmd 0x20007` (`MCU_UNI_CMD_HIF_CTRL`) timeouts** (`MTKSysPMSuspends=1`, `MTKSysPMFailures=0`, `MTKWiFiMCUTimeouts=0` at suspend).
   - After wake recovery, rejoined `DYWIFI` (2.4 GHz ch 11, WPA2-CCMP + TX/RX BA `win=64 amsdu=1`, `RX path ok control=1`), passed **157/157 (100%)** consecutive pings including a ~6k-packet burst (`oerr=0`, `DMAStalls=0`, `RxDeafResets=0`), and later survived another ~1-hour sleep cycle with Wi-Fi rejoining.
2. **Wake-side root cause identified from `173321` (matching `164416` & `165004`) → Proposal E implemented & verified.**
   - Across **all 3** real-hardware wake captures (`164416`, `165004`, `173321`), `mwx_wfsys_reset()` returned as soon as `WFSYS_SW_INIT_DONE` asserted (~55 ms), **before** MT7902 cleared `MT_CONN_ON_MISC` (`0x7c0600f0`).
   - On `173321` Wake #1 (`18:12:36`, `1217.378s`):
     - `mwx_suspend_legacy()` had left WFDMA active (`glo=0x5030b875`) and `MT_CONN_ON_MISC=0x3`.
     - **Attempt 1** of `mwx_fullreset()` saw stale `MT_CONN_ON_MISC=0x3` immediately after `mwx_wfsys_reset()`, skipped firmware download (`firmware already downloaded status=0x00000003`), failed `GET_NIC_CAPAB` (`response size error`, `EINVAL`), and triggered recovery `mwx_dma_reset(1)`.
     - **Attempt 2** ran a 3rd back-to-back WFSYS reset; `MT_CONN_ON_MISC` was still stuck at `0x00000001` (`FW_PWR_ON` only) and `mwx_mcu_patch_sem_ctrl(1)` (`command 10`, `seq=14`) timed out after 3.3 s (captured by Proposal B's 4-register fault log: `sta=0x08000000 ena=0x26000001 lpctl=0x00000000 misc=0x00000001`).
     - `setPowerState(0 -> 1)` returned `0xe00002d8` (`kIOReturnNotReady`), leaving `isDriverAvailable=0` until a second power cycle 56 s later (`1277.065s -> 1278.617s`) found `glo=0x5030b870` and `misc=0x00000000`, where `full reset 2` acquired the patch semaphore in **1 ms** and booted firmware in **88 ms**.
   - **Proposal E** (approved by user) fixes all three links strictly under `sc->sc_hwtype == MWX_HW_MT7902`:
     - **E1**: Park WFDMA TX/RX (`MT_WFDMA0_GLO_CFG`) in `mwx_suspend_legacy()` after gate-synchronized `mwx_intr_publish(sc, 0)`.
     - **E2**: Poll `MT_CONN_ON_MISC` (`MT_TOP_MISC2_FW_N9_RDY`) to settle to `0` (up to 200 ms) right after `mwx_dma_reset(sc, 1)` in `mwx_init_hardware()`, failing fast (`EAGAIN` + `mwx_dma_disable(1)`, or `EIO` on `UINT32_MAX`) if stuck instead of burning 3.3 s on `command 10`.
     - **E3**: On `mwx_fullreset()` retry when `MT_CONN_ON_MISC` is still non-zero (and `!= UINT32_MAX`), disable DMA, escalate to `mwx_pci_flr()`, and re-establish driver ownership via `mwx_ensure_drv_own("fullreset-retry")` before Attempt 2.
3. **Full verification passed on the final Proposal E tree**: **15/15** MT7902 host suites (including new `test-init-hardware` with 2/2 mutation controls `DETECTED` and 49/49 `test-syspm` checks), **29/29** upstream regression suites, **11/11** diagnostics/installer tests, and **B1–B4** Release kext builds (`SOURCE PASS`).

---

## 2. Real-Hardware Evidence Summary (`mt7902-monitor-20261231-173321`)

| Metric | Value in `173321` (Proposal D Build `A2B73FE5-C9A4-3F03-8089-7174212450B1`) |
|---|---|
| Session Window / OS | `17:33:22 -> 18:17:26` (~44 min capture including ~30 min sleep) / macOS `26.5.2 (25F84)` |
| Boot-Args | `mtk_cc=PH` (no `mtk7902rxpath`, no `amtk_syspm`) |
| Pre-Sleep Traffic (`17:33:29–17:42:41`) | **523/523 (100%)** `1.1.1.1` pings OK (`4.8–136.6 ms`), `oerr=0`, `ierr=0`, `MCUTimeouts=0`, `FullResets=0` |
| Suspend (`17:42:38`, `1215.9s`) | Clean legacy stop (`leave BSS: bss_off=0 sta_remove=0`), **zero `cmd 0x20007` timeout**, `MTKSysPMSuspends=1`, `MTKSysPMFailures=0` |
| Wake #1 (`18:12:36`, `1217.378s`) | `glo=0x5030b875`, `misc=0x3` → Attempt 1 stale `FW_N9_RDY=0x3` + `GET_NIC_CAPAB` `EINVAL` → Attempt 2 `misc=0x1` + `command 10` timeout (`error=60`) → `setPowerState(0->1)` returned `0xe00002d8`, `sc_syspm_recovery=1`, `MTKSysPMFailures: 0->1` |
| Power Cycle #2 (`18:14:29`, `1277.065s -> 1278.617s`) | `setPowerStateOff` saw `sc_syspm_recovery=1` → `EIO` (`MTKSysPMLastError=5`, `MTKSleepSuspendStatus=0xe00002ca`, `MTKSysPMFailures: 1->2`); 1.55 s later `setPowerStateOn` saw `glo=0x5030b870` & `misc=0x0` → `full reset 2` acquired patch sem in **1 ms**, booted FW in **88 ms**, `MTKWakeResumeStatus=0`, `RX path ok control=1` |
| Post-Wake Traffic (`18:14:39–18:17:24`) | Auto-rejoined `DYWIFI` ch 11 (`192.168.100.221`), WPA2 + TX/RX BA `win=64 amsdu=1`, **157/157 (100%)** consecutive pings OK, ~6k-pkt burst (`18:15:36–18:15:43`), `oerr=0`, `DMAStalls=0`, `RxDeafResets=0`, `RxFillFail=0` |

Cross-capture stale-`MT_CONN_ON_MISC` pattern (3/3 wakes before Proposal E):
- `164416` (~1.5 min sleep): Attempt 1 hit stale `misc=0x3` + `GET_NIC_CAPAB` error → Proposal B retry cleared it.
- `165004` (~7 min sleep): Attempt 1 hit stale `misc=0x3` + `GET_NIC_CAPAB` error → Proposal B retry cleared it.
- `173321` (~30 min sleep): Attempt 1 hit stale `misc=0x3` + `GET_NIC_CAPAB` error → Attempt 2 hit `misc=0x1` + `command 10` timeout → recovered cleanly once `misc` settled to `0x0`.

---

## 3. Changes Completed & Verified in This Session (Proposal E)

### 3.1 Driver Changes (`SimpleMtkWlan/hal_mwx/MtkMwx.cpp`, Strictly MT7902-Gated)

1. **Hunk E1 — Park WFDMA TX/RX on MT7902 Legacy Suspend (`MtkMwx.cpp:13133-13157`)**:
   - After gate-synchronized `mwx_intr_publish(sc, 0)` in `mwx_suspend_legacy()`, when `sc->sc_hwtype == MWX_HW_MT7902`, read `MT_WFDMA0_GLO_CFG`; if `!= UINT32_MAX`, clear `MT_WFDMA0_GLO_CFG_TX_DMA_EN | MT_WFDMA0_GLO_CFG_RX_DMA_EN` with `mwx_barrier(sc)`.
   - MT7921/MT7922 paths remain byte-for-byte unchanged.
2. **Hunk E2 — Post-WFSYS `MT_CONN_ON_MISC` Settle in `mwx_init_hardware()` (`MtkMwx.cpp:7160-7197`)**:
   - Right after `mwx_dma_reset(sc, 1)` succeeds, when `sc->sc_hwtype == MWX_HW_MT7902`:
     - If `MT_CONN_ON_MISC == UINT32_MAX`, return `EIO` immediately (no extra MMIO/reset to an inaccessible BAR).
     - If `(misc & MT_TOP_MISC2_FW_N9_RDY) != 0`, call `mwx_poll(sc, MT_CONN_ON_MISC, 0, MT_TOP_MISC2_FW_N9_RDY, 200)`.
     - If still non-zero after 200 ms, log stale `misc`, park DMA with `(void)mwx_dma_disable(sc, 1)`, and return `EAGAIN` fast (skipping `GET_NIC_CAPAB` / 3.3 s `command 10` timeout).
   - Cold boots (`misc == 0`) add zero poll delay; `mwx_wfsys_reset()` and `mwx_load_firmware()` contracts remain untouched; MT7921/MT7922 skip the block completely.
3. **Hunk E3 — Stale-`misc` PCIe FLR Escalation + `mwx_ensure_drv_own` in `mwx_fullreset()` (`MtkMwx.cpp:4678-4703`)**:
   - When Attempt 1 of `mwx_init_hardware(sc)` fails on `MWX_HW_MT7902` (`!sc->sc_detaching`):
     - If `MT_CONN_ON_MISC != UINT32_MAX && (misc & MT_TOP_MISC2_FW_N9_RDY) != 0 && sc->sc_tag`, log escalation, call `(void)mwx_dma_disable(sc, 1)` and `(void)mwx_pci_flr(sc, sc->sc_tag)`.
     - Re-establish driver ownership via `mwx_ensure_drv_own(sc, "fullreset-retry")`; skip Attempt 2 and return the ownership error if that fails.
   - Never triggers FLR on `misc == 0`, `misc == UINT32_MAX`, or MT7921/MT7922.

### 3.2 Host Test & Runner Updates

- **`tests/mt7902/syspm-host.hpp` & `tests/mt7902/syspm-checks.cpp`**: Added `mt7902ProposalESuspendParkAndFlrEscalation()` verifying Hunk E1 (MT7902 WFDMA park, `UINT32_MAX` no-write safety, MT7921/MT7922 untouched DMA parity) and Hunk E3 (MT7902 DMA-off-before-FLR escalation on stale `misc`, no FLR on `misc == 0` or `UINT32_MAX`, ownership-failure abort, and MT7921/MT7922 non-FLR parity).
- **`tests/mt7902/test-init-hardware.py` (new) & `tools/mt7902-run-host-tests.sh`**: Extracts real `mwx_init_hardware()` and verifies cold boot (`misc=0`), wake settle (`0x3->0x0`, `0x1->0x0`), stuck `0x3`/`0x1` fast-`EAGAIN` + DMA park, inaccessible `UINT32_MAX` `EIO`, MT7921/MT7922 parity, plus 2 mutation controls (`drop-misc-settle` and `broaden-to-792x`, both `DETECTED`).

### 3.3 Full Verification Results (All PASS on Final Proposal E Tree)

| Gate | Retained Output | Result |
|---|---|---|
| MT7902 host tests (15 suites) | `/Users/rog/.gemini/antigravity/brain/84fbcc0e-dc9e-47d7-8f30-10b18442f0c2/scratch/p5b-e-host-tests-2/summary.txt` | **15/15 PASS** (`test-syspm`: 49/49 PASS; `test-init-hardware`: PASS + 2/2 mutations `DETECTED`) |
| Upstream regression suite (29 suites) | `/Users/rog/.gemini/antigravity/brain/84fbcc0e-dc9e-47d7-8f30-10b18442f0c2/scratch/p5b-e-upstream-tests-1/manifest.json` | **29/29 PASS** |
| Release kext matrix (B1–B4) | `/Users/rog/.gemini/antigravity/brain/84fbcc0e-dc9e-47d7-8f30-10b18442f0c2/scratch/p5b-e-b1-b4-1/summary.txt` | **B1–B4 PASS** (`SOURCE PASS`) |
| Diagnostics & EFI installer tests | `tests/diagnostics/test-mt7902-efi-install.py` + `test-mt7902-monitor.py` | **11/11 PASS** (7/7 EFI installer + 4/4 monitor) |

Final Proposal E Build UUIDs (`p5b-e-b1-b4-1`):
- **B1** (Tahoe Wi-Fi-only `AirportMtkWlan.kext`): `CDBC5F15-D55B-3469-B44C-B2F00526A156`
- **B2** (Sequoia Wi-Fi-only): `233C4F71-FEF3-38CF-8695-4AEA30B99C03`
- **B3** (`SimpleMtkWlan`): `690BCE18-8DF7-39C4-8285-A68944ACBB89`
- **B4** (Tahoe Wi-Fi+AWDL): `67972448-6344-399F-BFB7-B98935B7A53A`

---

## 4. Next-Session Runbook (Proposal E Hardware Validation)

1. **Install the new Proposal E Tahoe B1 kext** (no boot-arg changes needed; `mtk_cc=PH` only):
   ```bash
   sudo tools/mt7902-efi-install.sh --boot-efi --os tahoe \
     --kext /Users/rog/.gemini/antigravity/brain/84fbcc0e-dc9e-47d7-8f30-10b18442f0c2/scratch/p5b-e-b1-b4-1/B1/AirportMtkWlan.kext \
     --apply
   ```
2. **Reboot & confirm identity**:
   - Confirm `en1` is active and loaded UUID is `CDBC5F15-D55B-3469-B44C-B2F00526A156`.
3. **H3 — Verify clean first-attempt wake (Proposal E)**:
   - Run `tools/mt7902-live-monitor.sh --bind-wifi` (LAN disconnected), run 1–2 sleep/wake cycles (including one >= 15–30 min sleep), stop with `Ctrl+C`, and verify in `DIGEST.md`:
     - `MTKSleepSuspendStatus = 0` and `MTKWakeResumeStatus = 0`
     - `MTKSysPMSuspends == MTKSysPMResumes == MTKSysPMFwReloads >= 1`
     - **`MTKSysPMFailures = 0`** and **`MTKWiFiMCUTimeouts = 0`**
     - In `MtkDebugLog`: `dma state (before full reset)` shows `glo=0x5030b870` (TX/RX DMA parked on suspend), zero `firmware already downloaded status=0x00000003` skip, zero `GET_NIC_CAPAB response size error`, and either clean Attempt 1 reload (after `MT_CONN_ON_MISC` settle) or fast single-FLR Attempt 2 recovery (< 1 s) without needing a second power cycle.
4. **H2 — Passive daily soak**: Normal daily Wi-Fi usage across sleeps to confirm zero drift/leaks.

---

## 5. Atomic Commit Split Plan (Execute Only When User Requests Commit/Push)

Current working tree (`git status --short` against `9ce5010131915d0b9b55ac91d6a3c00477629d13`) should be split into logically atomic commits by function before any requested push:

1. **Commit 1 — Phase 4 scan lifecycle, WCL deferral, dwell/timeout, completion guards & channel-set init**:
   - `SimpleMtkWlan/hal_mwx/MtkMwx.cpp` (scan/WCL deferral, dwell=0, ASCAN mask, short-event/duplicate guard, no redundant MT7902 cancel, `ieee80211_setmode()` in `mwx_preinit`/`mwx_init_hw`)
   - `tests/mt7902/scan-lifecycle-checks.cpp`, `tests/mt7902/test-scan-lifecycle.py`, `tests/mt7902/newstate-checks.cpp`, `tests/mt7902/iface-mac-hardware.hpp`, `tests/mt7902/iface-mac-host.hpp`, `tests/lifecycle/test-power-cycle.py`, `tests/throughput/test-perf-fixes.py`, `tools/mt7902-run-host-tests.sh`
2. **Commit 2 — WCL/LQM/AWDL MT7902 gating & capability reporting**:
   - `AirportMtkWlan/AirportItlwmSkywalkInterface.cpp`, `AirportMtkWlan/AirportItlwmV2.cpp`, `AirportMtkWlan/AirportItlwmV2.hpp`, `AirportMtkWlan/WCL/WCL.cpp`, `SimpleMtkWlan/hal_mwx/MtkMwx.hpp`, `include/HAL/MtkHalService.hpp`
   - `tests/mt7902/wcl-lqm-awdl-checks.cpp`, `tests/mt7902/test-wcl-lqm-awdl.py`
3. **Commit 3 — MT7902 startup `SET_RX_PATH` default-on & `mwx_preinit` bounded `EAGAIN` retry**:
   - `SimpleMtkWlan/hal_mwx/MtkMwx.cpp` (`mwx_mt7902_start_rx_path`, `mwx_preinit` retry, `mwx_load_firmware` patch-sem fault log)
   - `tests/mt7902/init-bytes-checks.cpp`, `tests/mt7902/test-init-bytes.py`, `tests/mt7902/scan-lifecycle-checks.cpp`, `tests/mt7902/test-scan-lifecycle.py`
4. **Commit 4 — `MtkMwx::systemPower()` in-gate fix, MT7902 default legacy stop+reload `syspm`, DMA park, `MT_CONN_ON_MISC` settle & FLR wake escalation**:
   - `SimpleMtkWlan/hal_mwx/MtkMwx.cpp` (`MtkMwx::systemPower`, `mwx_syspm_enabled`, `mwx_suspend_legacy`, `mwx_init_hardware`, `mwx_fullreset`)
   - `tests/mt7902/test-syspm.py`, `tests/mt7902/syspm-host.hpp`, `tests/mt7902/syspm-checks.cpp`, `tests/mt7902/test-init-hardware.py`, `tools/mt7902-run-host-tests.sh`
5. **Commit 5 — Diagnostics, live monitor, hardened EFI installer & agent/migration docs** (separate from driver code):
   - `tools/mt7902-efi-install.sh`, `tools/mt7902-live-monitor.sh`, `tools/mt7902-summarize-capture.py`, `tools/mt7902_retained.py`
   - `tests/diagnostics/test-mt7902-efi-install.py`, `tests/diagnostics/test-mt7902-monitor.py`
   - `AGENTS.md`, `docs/MT7902-INSTALL-AND-FLAGS.md`, `docs/migrationdocs/MT7902-P5*-HANDOFF-20261231.md`
