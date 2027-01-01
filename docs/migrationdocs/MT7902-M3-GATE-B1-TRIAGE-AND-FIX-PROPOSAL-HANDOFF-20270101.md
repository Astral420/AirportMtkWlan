# MT7902 M3 Gate B1 Triage & Fix Proposal Handoff

- **Date**: 2027-01-01, Asia/Manila
- **Branch**: `port/mt7902-upstream-20261205`
- **Current `HEAD` (pushed to `origin/port/mt7902-upstream-20261205`)**: `6dae62b1fdf6c8e49f956fb148c0dc68f7bb8d73` (`6dae62b`)
- **Uncommitted M3 Tree (Preserved Untouched — Zero Source Edits Made in This Session)**: M3 Deliverables 1–6 (`bluetooth/AirportMtkBtFw/*`, `bluetooth/AirportMtkBtPatcher/*`, `tools/mt7902-build-bt-retained.py`, `tools/mt7902-bt-efi-install.sh`, `tools/mt7902-bt-live-monitor.sh`, `tools/mt7902-bt-summarize-capture.py`, `tests/mt7902/test-bt-mt7902.py`, `tests/diagnostics/test-mt7902-bt-*.py`) + pre-existing untouched working-tree files.
- **Tested Boot EFI Kexts (macOS Tahoe `26.5.2` / `25F84`, boot-args `mtk_cc=PH bt_pcie_srs=1 bt-transport-override=0`)**:
  - `AirportMtkWlan.kext` (`2.4.8`, Tahoe B1 Release `WIFI_ONLY=1`), UUID **`FAD51C5D-3FF0-3C53-ACF9-0906959D4514`**
  - `AirportMtkBtFw.kext` (`2.4.8`), UUID **`B14BF806-1F28-33E1-9090-2F8B3F10D7D7`**
  - `AirportMtkBtPatcher.kext` (`2.4.8`), UUID **`C1F38AF1-1C50-317E-B8CD-6CEAB7FD3309`**
- **Known-Good Wi-Fi Rollback Kext**: Proposal E `AirportMtkWlan.kext` (`2.4.2`), UUID **`CDBC5F15-D55B-3469-B44C-B2F00526A156`**
- **Prior Handoff**: [MT7902-M3-BT-HOST-PASS-AND-GATE-B1-HANDOFF-20270101.md](MT7902-M3-BT-HOST-PASS-AND-GATE-B1-HANDOFF-20270101.md)
- **Gate B1 Verdict**: **FAIL (Partial — Cold-Boot BT Bring-Up, Classic+BLE Discovery & A2DP Audio PASS; 2.4 GHz Wi-Fi+BT Coexistence & Wi-Fi Post-Reset Recovery FAIL)**

---

## 1. Evidence Reviewed (Two Hardware Trials)

| Trial | Boot Type | Captures / Logs | Outcome Summary |
|---|---|---|---|
| **Trial 1** | Warm boot (from macOS, prior stale BT RAM FW) | `/Users/rog/Desktop/gate-b1-warm-diag.txt`, `/Users/rog/Desktop/gate-b1-spbluetooth.txt`, `/Users/rog/Desktop/mt7902-bt-monitor-20270101-232104`, `/Users/rog/Desktop/mt7902-monitor-20270101-232109` | BT came up with stale `HCI Revision: 2610, LMP Subrevision: 2412` (`WMT op=0x01 -> status=3` skipped FW download); BLE RX received 4 background beacons (`-71..-102 dBm`), but 6 Classic Inquiry runs found 0 devices (phone & JBL Speaker missed). Opening Bluetooth Settings triggered Classic Inquiry (`0x0401`) at `23:21:20.9`, causing 2.4 GHz Wi-Fi ch 11 ping RTT to spike (`4.9 → 47.8 → 468.6 ms → 100% loss`), `TX STALL` (`txq_stuck=4`), hard reset (`236.487s`), a **6.000 s `sc_nswq` self-deadlock** (`237.530 → 243.530s`), and permanent `sc_mac_repair=true` Wi-Fi lockout (`0xe00002d8` on all scans & power-ON toggles). |
| **Trial 2** | **Cold boot** (full power cycle) | `/Users/rog/Desktop/mt7902-bt-monitor-20270101-234923`, `/Users/rog/Desktop/mt7902-monitor-20270101-234931` | **BT Cold-Boot PASS:** `AirportMtkBtFw` uploaded all 106 chunks of `BT_RAM_CODE_MT7902_1_1_hdr.bin` (`HCI Revision: 2621, LMP Subrevision: 2508`), BAM remapped `0x13D3:0x3568` (`SRS_7922`), discovered phone and `JBL Xtreme` (`FC:A8:9A:AB:C8:0A`, `-42 dBm`), paired/connected Classic A2DP+HFP+AVRCP, and streamed music cleanly (`HCIerrs=0`, `btdRestarts=0` across 8 min). **Wi-Fi Coexistence & Recovery FAIL:** Two 2.4 GHz Wi-Fi TX stalls occurred — first during BT discovery/pairing (`t=163..172s`) and second 15 s after A2DP streaming started (`23:50:17.2` `A2DP: 1` → `23:50:24` ping loss → `t=328..330s` `TX STALL`). Both `mwx_reset_task` hard resets failed MT7902 FW reload (`patch semaphore acquire failed error=60`, `rv=35`, `fw_loaded=0`). After manual Wi-Fi OFF/ON recovery (`t=536..550s`), `deaf RX` triggered `mwx_fullreset` (`t=575.886s`), which reloaded FW cleanly (`t=576.114s`) and immediately hit the **exact same 6.000 s `sc_nswq` self-deadlock** (`t=577.038 → 583.038s` → `t=583.051s` `DriverAvailable ready=0` → permanent `0xe00002d8` scan/enable lockout). |

### Gate B1 Criteria Matrix

| Criterion | Status | Notes |
|---|---|---|
| Controller init & BAM remap (`0x13D3:0x3596 -> 0x13D3:0x3568`) | **PASS (Cold Boot)** / **WARN (Stale Warm Boot)** | Cold boot loads `BT_RAM_CODE_MT7902_1_1_hdr.bin` (`2621/2508`), real BD_ADDR `50:BB:B5:30:D0:D1`, `State: On`, `btdRestarts=0`. Stale warm boot skipped FW upload (`2610/2412`). |
| Classic + BLE discovery & A2DP playback | **PASS (Cold Boot)** | Phone + `JBL Xtreme` discovered, paired, and streamed A2DP music with `HCIerrs=0`. (`Server.A2DP: Failed to read BT clock` logged 3× on Tahoe, non-blocking.) |
| Concurrent 2.4 GHz Wi-Fi + BT | **FAIL** | 3/3 TX stalls on 2.4 GHz ch 11 (`DYWIFI`, 1×1 `antenna_mask=0x1`) triggered within 7–15 s of BT Classic Inquiry or A2DP streaming; escalated into MCU timeouts (`cmd 20002 timeout`). |
| Post-stall Wi-Fi recovery & power toggle | **FAIL** | Two distinct Wi-Fi driver bugs prevent self-recovery: (1) `mwx_reset_task` fails MT7902 FW reload (`rv=35`, no FLR escalation), and (2) `mwx_reset_task` / `mwx_fullreset` self-deadlock `sc_nswq` for 6 s and permanently lock out Wi-Fi via `sc_mac_repair=true`. |
| Sleep/wake (≥2 cycles) | **NOT RUN** | Blocked by Wi-Fi coexistence/recovery failures above. |

---

## 2. Verified Root Causes (4 Distinct Mechanisms)

### RC-1 (P0 — Proven 2/2 Captures): `sc_nswq` Self-Deadlock During Reset → Permanent `sc_mac_repair` Wi-Fi Lockout
This is the exact mechanism behind **"stopped looking for networks and does not let me toggle Wi-Fi back on"** in both Trial 1 (`[237.530 → 243.530 → 243.544]`) and Trial 2 (`[577.038 → 583.038 → 583.051]`):

1. `mwx_reset_task()` ([MtkMwx.cpp:5351](../../SimpleMtkWlan/hal_mwx/MtkMwx.cpp)) and `mwx_fullreset_task()` ([MtkMwx.cpp:5259](../../SimpleMtkWlan/hal_mwx/MtkMwx.cpp)) both execute on the single-threaded workqueue **`sc->sc_nswq`** with `sc->sc_resetting = 1`.
2. **`mwx_init_hw()` clears `sc->sc_resetting = 0` at [MtkMwx.cpp:1743](../../SimpleMtkWlan/hal_mwx/MtkMwx.cpp)** (and `mwx_fullreset()` also clears `sc->sc_resetting = 0` at [MtkMwx.cpp:5249](../../SimpleMtkWlan/hal_mwx/MtkMwx.cpp)) **before** `mwx_init()` emits `IEEE80211_EVT_DRIVER_READY` at [MtkMwx.cpp:1424-1426](../../SimpleMtkWlan/hal_mwx/MtkMwx.cpp) while still running on `sc->sc_nswq`.
3. `handleWCLEvent(IEEE80211_EVT_DRIVER_READY)` ([WCL.cpp:1064-1068](../../AirportMtkWlan/WCL/WCL.cpp)) synchronously posts `ResetInterface(1)`. macOS WCL immediately re-enters `AirportItlwm::setHardwareAddress()` ([AirportItlwmV2.cpp:1823](../../AirportMtkWlan/AirportItlwmV2.cpp)) for Private MAC rotation.
4. Because `sc->sc_resetting` is already `0`, `mwx_mac_reserve_gated()` ([MtkMwx.cpp:12521](../../SimpleMtkWlan/hal_mwx/MtkMwx.cpp)) admits the MAC change instead of returning `kIOReturnBusy`. `setHardwareAddress()` calls `stopInterfaceOwned()` → `mwx_sync_wait_gated()` ([MtkMwx.cpp:12798-12814](../../SimpleMtkWlan/hal_mwx/MtkMwx.cpp)), which queues `mwx_sync_task` onto **`sc->sc_nswq`** and sleeps for **6000 ms** — deadlocking against itself on `sc->sc_nswq`.
5. After exactly **6.000 s**, `mwx_sync_wait_gated()` times out (`work->abandoned = true`), `setHardwareAddress()` leaves `sc_mac_finish_pending = true`, and `mwx_reset_task`/`mwx_fullreset_task` exits `sc->sc_nswq`.
6. **13–14 ms later**, the abandoned `mwx_sync_task` executes on `sc->sc_nswq`, tears down the newly-initialized hardware (`mt7921_mcu_uni_add_dev cmd 20002/20001`), sets `sc->sc_mac_cleanup_repair = true` → **`sc->sc_mac_repair = true`** ([MtkMwx.cpp:12581](../../SimpleMtkWlan/hal_mwx/MtkMwx.cpp)), clears `IFF_UP | IFF_RUNNING`, and emits `IEEE80211_EVT_DRIVER_STOPPED` (`DriverAvailable ready=0 reason=0xe0821804`).
7. Because `mwx_iface_change_gated()` ([MtkMwx.cpp:12277](../../SimpleMtkWlan/hal_mwx/MtkMwx.cpp)) rejects `enable()` whenever `(change->enable && sc->sc_mac_repair)` is true, every subsequent `APPLE80211_IOC_SCAN_REQ` and `APPLE80211_IOC_POWER (1)` fails with **`kIOReturnNotReady` (`0xe00002d8`)** until reboot.

*(Why Gate W1 sleep/wake never tripped this: `mwx_syspm_complete_gated()` at [MtkMwx.cpp:14346](../../SimpleMtkWlan/hal_mwx/MtkMwx.cpp) emits `DRIVER_READY` while `sc_syspm_request != MWX_SYSPM_REQUEST_IDLE`, so `mwx_mac_reserve_gated()` cleanly rejects synchronous `setHardwareAddress()` with `kIOReturnBusy`.)*

---

### RC-2 (P0 — Proven in Trial 2): `mwx_reset_task` Fails MT7902 Firmware Reload After MCU-Wedged TX Stall (Missing FLR Fallback)
In Trial 2, **both** TX-stall hard resets (`t=172.114..182.544s` and `t=330.054..342.872s`) failed firmware reload and left Wi-Fi dead (`fw_loaded=0`, `DriverAvailable ready=0`) until manual OFF/ON:

- `mwx_debug_poll()` ([MtkMwx.cpp:17402-17403](../../SimpleMtkWlan/hal_mwx/MtkMwx.cpp)) calls `sc->sc_hard_reset = 1; mwx_reset(sc);` (which dispatches `mwx_reset_task()` → `mwx_preinit()`), **not** `mwx_request_fullreset(sc, ...)` (which dispatches `mwx_fullreset()`).
- During both Trial 2 stalls, `mwx_stop()` hit `mwx0: command 20002 timeout` (`rv=60`), indicating the Wi-Fi MCU was wedged.
- `mwx_preinit()` ([MtkMwx.cpp:4398-4426](../../SimpleMtkWlan/hal_mwx/MtkMwx.cpp)) retried `mwx_init_hardware()` (WFSYS reset) twice, both failing with `patch semaphore acquire failed error=60 sta=0x08000000 ena=0x26000001 lpctl=0x00000000 misc=0x00000001` (`rv=35 EAGAIN`), because `mwx_preinit()` lacks Proposal E's **MT7902 PCIe FLR escalation** (which currently lives only in `mwx_fullreset()` at [MtkMwx.cpp:5214-5225](../../SimpleMtkWlan/hal_mwx/MtkMwx.cpp)).
- By contrast, `mwx_fullreset()` at `t=575.886s` reloaded MT7902 firmware cleanly on Attempt 1 (`t=576.114s`).

---

### RC-3 (P1 — Reproduced 3/3 Times): 2.4 GHz Single-Chain Wi-Fi TX Stalls Under Active BT Classic Inquiry / A2DP Streaming
All three Wi-Fi TX stalls across both captures occurred on **2.4 GHz ch 11 (`DYWIFI`)** on MT7902 (`streams=1`, `antenna_mask=0x1`, `chip_cap=0x0000000000000003` → `WF_RF_PIN_CTRL=0`) immediately after heavy Classic BT RF activity began:

1. **Trial 1 (`t=232.985s`):** 9.7 s after Classic Inquiry (`0x0401`) started at `23:21:20.9` (`txq cpu=819 dma=577`, RSSI `-61 → -95 dBm`).
2. **Trial 2 (`t=163.111s → 172.114s`):** During Classic discovery/pairing of phone + `JBL Xtreme` (`txq cpu=991 dma=585`, followed by `command 20002 timeout`).
3. **Trial 2 (`t=328.053s → 330.054s`):** 15 s after A2DP streaming started (`23:50:17.2` `setBluetoothConnectionReport: A2DP: 1` & `MtkBtCoexProfileActive=<0000000002000000>` → `23:50:24` ping failure → `txq cpu=1817 dma=1777`, followed by `command 20002 timeout`).

Key open question to answer via Linux `mt76`/`mt7921`/`mt7902` source audit + controlled 5 GHz vs. 2.4 GHz test:
- Does Linux `mt7921`/`mt7902` send any PTA / BT-coexistence MCU command (`MT_NIC_CAP_COEX`, `MCU_UNI_CMD` PTA/coex config, or antenna/TDD params) that `SimpleMtkWlan` currently omits (currently `setBTCOEX_PROFILE` / `setBTCOEX_PROFILE_ACTIVE` in [AirportItlwmSkywalkInterface.hpp:380-415](../../AirportMtkWlan/AirportItlwmSkywalkInterface.hpp) only log and store IORegistry properties)?
- Why did the TX stall in Trial 2 also wedge the Wi-Fi MCU (`command 20002 timeout`), whereas in Trial 1 `txmcu` remained responsive? That indicates either firmware PTA deadlock on 2.4 GHz when A2DP + Wi-Fi TX collide, or `mwx_debug_poll`'s 4-second `txq_stuck >= 4` threshold firing prematurely during transient antenna starvation before escalating.

---

### RC-4 (P1/P2 — Bluetooth Warm-Boot Stale FW & Minor Tahoe A2DP Clock Log)
1. **Stale Warm-Boot BT Firmware (`2610/2412` vs `2621/2508`):**
   - Trial 1 warm-booted from a macOS session that had never initialized BT (leaving stale `HCI Revision: 2610, LMP Subrevision: 2412` in MT7902 RAM from an earlier non-macOS boot). Because `BtMtk::setupFirmware79xx()` saw `WMT op=0x01 -> status=3` (`BTMTK_WMT_PATCH_DONE`), it skipped downloading `BT_RAM_CODE_MT7902_1_1_hdr.bin`, leaving Classic Inquiry deaf.
   - Trial 2 cold-booted cleanly, uploaded `BT_RAM_CODE_MT7902_1_1_hdr.bin` (`HCI Revision: 2621, LMP Subrevision: 2508`), and both Classic + BLE discovery and A2DP playback worked with `HCIerrs=0`.
   - **Verification needed:** Confirm whether a **macOS → macOS warm reboot directly after a clean `2621/2508` cold boot** preserves Classic discovery (via `AirportMtkBtFw::systemWillShutdown()`). Only add chip-gated `0x7902` warm-boot reset/version-check logic in `BtMtk.cpp` if macOS→macOS warm reboot fails or if cross-OS warm boot (`2610/2412` → `2621/2508`) needs automatic `subsystemReset(0x7902)`.
2. **Minor Tahoe A2DP Clock Log (`Server.A2DP: Failed to read BT clock` ×3):**
   - `gFixA2dpClock` in [AirportMtkBtPatcher.cpp:458](../../bluetooth/AirportMtkBtPatcher/AirportMtkBtPatcher.cpp) is currently gated `< KernelVersion::Tahoe`. In Trial 2, `bluetoothd` logged `Failed to read BT clock` 3× during JBL Xtreme playback, though audio still played cleanly. Keep deferred unless audio glitches or AirPods/AAC-ELD issues appear during longer A2DP soak.

---

## 3. Decision & Concrete Ordered Implementation Plan (Requires User Approval Before Driver Source Edits)

### Decision
1. **Hold Gate B1 as FAIL** — do **not** proceed to M4a/Gate C1 or commit/push M3 until Wi-Fi recovery and Wi-Fi+BT coexistence pass Gate B1.
2. **Keep `BT1` (`AirportMtkBtFw`) and `BT2` (`AirportMtkBtPatcher`) unchanged for now** — cold-boot BT bring-up, Classic+BLE discovery, and A2DP audio already passed (`HCIerrs=0`, `btdRestarts=0`). Validate macOS→macOS warm reboot cleanly after Wi-Fi is fixed.
3. **Prioritize Wi-Fi hardening in two tight, testable increments:**
   - **Increment B1-Fix-1 (Wi-Fi Reset & Recovery — Concrete Proposal Ready for Immediate Approval)**
   - **Increment B1-Fix-2 (MT7902 2.4 GHz Wi-Fi+BT Coexistence Audit — Research First, Then Propose If Driver Change Needed)**

---

### Concrete Proposal for Approval: Increment B1-Fix-1 (Wi-Fi Reset Deadlock & MT7902 Stall Recovery)

| File | Proposed Change | Chip Scope & Parity |
|---|---|---|
| `SimpleMtkWlan/hal_mwx/MtkMwx.cpp` | **Fix 1A (Eliminate `sc_nswq` self-deadlock / permanent `sc_mac_repair` lockout):**<br>1. Remove the premature `sc->sc_resetting = 0;` inside `mwx_init_hw()` (line 1743) and before `mwx_init()` in `mwx_fullreset()` (line 5249).<br>2. Keep `sc->sc_resetting = 1` across `mwx_init()` (including its synchronous `IEEE80211_EVT_DRIVER_READY` → `ResetInterface(1)` callback) in both `mwx_reset_task()` and `mwx_fullreset()`, clearing `sc->sc_resetting = 0` only **after** `mwx_init()` returns (under/matching reset completion), so any synchronous `setHardwareAddress()` from WCL cleanly receives `kIOReturnBusy` from `mwx_mac_reserve_gated()` instead of deadlocking `sc->sc_nswq` for 6 s and setting `sc->sc_mac_repair = true`.<br>3. Verify all callers of `mwx_init()` / `mwx_init_hw()` (normal `enable()`, `setHardwareAddress()`, `mwx_sys_resume_work()`, `mwx_reset_task()`, `mwx_fullreset()`) so `sc_resetting` is never leaked as `1` on any error or early-return path. | **Shared-path bugfix** (fixes the same latent upstream `v2.4.8` deadlock on MT7921/MT7922/MT7902). Verified by existing 7921/7922 + MT7902 lifecycle/iface-mac tests. |
| `SimpleMtkWlan/hal_mwx/MtkMwx.cpp` | **Fix 1B (MT7902 TX-stall recovery FLR escalation):**<br>1. In `mwx_debug_poll()` (line 17402), on `sc->sc_hwtype == MWX_HW_MT7902`, route `DMA stall detected` recovery through `mwx_request_fullreset(sc, "TX/MCU DMA stall", MWX_FULLRESET_DMA_DISABLED)` (or an explicit `MWX_FULLRESET_DMA_STALL` reason) instead of bare `mwx_reset(sc)`, AND/OR add Proposal E's chip-gated MT7902 stale-`misc` / `EAGAIN` PCIe FLR fallback to `mwx_preinit()`'s retry path.<br>2. Ensure an MCU-wedged TX stall escalates cleanly to WFSYS reset → PCIe FLR instead of aborting at `patch semaphore acquire failed error=60` (`fw_loaded=0`). | **Explicitly chip-gated to `sc->sc_hwtype == MWX_HW_MT7902`**; MT7921/MT7922 `mwx_debug_poll` and `mwx_preinit` paths remain untouched. |
| `tests/mt7902/iface-mac-checks.cpp`, `tests/mt7902/test-wfsys-reset.py` | Add targeted host regression tests:<br>1. `mwx_reset_task` / `mwx_fullreset` emitting `IEEE80211_EVT_DRIVER_READY` while on `sc_nswq` with a synchronous `setHardwareAddress()` re-entry must return `kIOReturnBusy` (zero deadlock, `sc_mac_repair == false`, `IFF_RUNNING` preserved, subsequent `enable()`/`disable()` healthy).<br>2. MT7902 TX-stall recovery / `mwx_preinit` FLR escalation unit test + MT7921/MT7922 parity check. | Additive tests; zero weakening of existing tests. |

### Concurrent Research Scope (Zero Source Edits): Increment B1-Fix-2 (MT7902 2.4 GHz Wi-Fi+BT Coexistence)
Before modifying any TX-stall threshold or Wi-Fi/BT coex path:
1. Audit upstream Linux `mt76`/`mt7921` (`mt7921/mcu.c`, `mt792x_core.c`, `mt7921/main.c`) and MT7902 backport patches for any **BT coexistence / PTA MCU commands** (e.g., `MCU_UNI_CMD_PTA`, `MT_NIC_CAP_COEX`, `mt7921_mcu_set_coex` / `WF_RF_PIN_CTRL`, TDD/BT-priority config) and compare against `SimpleMtkWlan/hal_mwx/MtkMwx.cpp`.
2. Check whether `txq` stalls under BT A2DP are specific to **2.4 GHz Wi-Fi** (shared 1×1 RF chain) vs. **5 GHz Wi-Fi** (separate RF band), and inspect the exact `TX STALL` TXWI/descriptor (`w=02000082 80026804`, `ctrl=0x40400000`) to determine whether WFDMA actually wedged or whether BT PTA starved TX longer than 4 s.
3. Deliver a separate concrete chip-gated proposal for B1-Fix-2 if a missing MT7902 coex/PTA command or watchdog adjustment is identified.

---

## 4. Next-Session Execution Checklist

1. **Read this handoff first** (`docs/migrationdocs/MT7902-M3-GATE-B1-TRIAGE-AND-FIX-PROPOSAL-HANDOFF-20270101.md`).
2. **Await explicit user approval** for Increment B1-Fix-1 (`MtkMwx.cpp` Fix 1A + Fix 1B + regression tests) and Increment B1-Fix-2 Linux coex audit.
3. **Run Linux `mt76`/`mt7921`/`mt7902` BT coex/PTA audit (B1-Fix-2 research)** — check if MT7902 needs a chip-gated coex MCU command alongside B1-Fix-1 so we can fold it in (if approved) before rebuilding Wi-Fi, minimizing reboot cycles.
4. **Implement approved Wi-Fi fix(es) + regression tests** (keep MT7921/MT7922 parity intact).
5. **Run host verification suites (non-deleting, fresh output root):**
   - `tools/mt7902-run-host-tests.sh --source /Volumes/Storage/DevShit/AirportMtkWlan --out-root <FRESH_OUT_ROOT> --run-id <RUN_ID>`
   - Applicable `tests/lifecycle/*` (`test-power-cycle.py`, `test-queue.py`, `test-detach.py`, `test-detach-drain.py`) and `tests/bluetooth/*.py` + `tests/mt7902/test-bt-mt7902.py`.
6. **Build retained Wi-Fi kext (`B1` Tahoe Release `WIFI_ONLY=1` + `B2`/`B3` parity)** via `tools/mt7902-run-b1-b3.sh` into a fresh output directory (keep `FAD51C5D` and `CDBC5F15` intact as rollback).
7. **User-controlled EFI install & Gate B1 Re-Test Protocol:**
   - Install updated `AirportMtkWlan.kext` via `tools/mt7902-efi-install.sh` (keeping `BT1`/`BT2` untouched).
   - **Cold boot** → start both monitors (`./tools/mt7902-bt-live-monitor.sh` + `./tools/mt7902-live-monitor.sh --bind-wifi`).
   - Test **A2DP music streaming to JBL Xtreme + Wi-Fi traffic** (first on 2.4 GHz `DYWIFI`, and if available also on 5 GHz to compare coexistence behavior).
   - Verify: zero permanent Wi-Fi lockouts (`0xe00002d8`), clean recovery if any stall occurs, ≥2 sleep/wake cycles restoring both Wi-Fi and BT cleanly.
   - Follow with a **macOS → macOS warm reboot** from the clean `2621/2508` cold-boot state and confirm `SPBluetooth` still reports `2621/2508` and Classic discovery works without needing a cold boot.
8. **Only after Gate B1 PASS:** wait for user request to split M3 + B1-Fix commits atomically and push, then advance to **M4a / Gate C1** (BLE + Wi-Fi STA Continuity).
