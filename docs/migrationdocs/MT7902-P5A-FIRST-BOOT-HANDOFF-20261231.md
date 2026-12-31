# MT7902 Phase 4 Completion & First Real-Hardware Boot Handoff

- **Date**: 2026-12-31
- **Branch**: `port/mt7902-upstream-20261205`
- **Base `HEAD`**: `9ce5010131915d0b9b55ac91d6a3c00477629d13` (working tree contains verified uncommitted Phase 4 driver changes, new host tests, and install/monitor tooling)
- **First hardware capture**: `/Users/rog/Desktop/mt7902-monitor-20261231-125010`
- **Target chipset**: MediaTek MT7902 (`14c3:7902`, subsystem `1a3b:6040`), preserving MT7921/MT7922 parity

---

## 1. Executive Summary

1. **Phase 4 implementation (P4-1 through P4-7) is complete and verified** across **14/14** MT7902 host tests (including 9 new mutation controls), **29/29** upstream regression tests, and **4/4** Release macOS kext builds (**B1–B4**).
2. **First real-hardware MT7902 boot succeeded through full PCI bring-up, DMA ring setup, firmware boot (88 ms), MAC/EEPROM read (`50:bb:b5:30:d0:d0`), and `en1` interface registration** on macOS 26.5.2 (Tahoe, `25F84`).
3. **Wi-Fi power-on toggle currently fails immediately (`-536870184` / `0xe00002d8` / `kIOReturnNotReady`)**, causing macOS to flip the Wi-Fi toggle back to **Off**.
4. **Root cause is 100% proven from the hardware logs and source code**: on real macOS, `IO80211Controller` invokes `AirportItlwm::setPOWER(1)` **while holding the controller workloop gate** (`_fWorkloop->inGate() == true`, `onThread() == false`). `setPOWER(1)` calls `hal->systemPower(false)` before `enableAdapter()`, and `MtkMwx::systemPower()` has a blanket `if (loop->inGate()) return kIOReturnNotReady;` check at `SimpleMtkWlan/hal_mwx/MtkMwx.cpp:12960-12961`. That unconditionally rejects `setPOWER(1)` before checking whether the adapter is already awake and before ever calling `enableAdapter()` / `mwx_init_hw()`.
5. **Status**: No driver-source edits have been made for this bug yet. Section 5 contains the concrete, minimal fix proposal ready for user approval.

---

## 2. Repository State & Verified Pre-Hardware Gates

### 2.1 Uncommitted Working Tree Inventory (on top of `9ce5010131915d0b9b55ac91d6a3c00477629d13`)

**Phase 4 driver changes (approved & verified):**
- `SimpleMtkWlan/hal_mwx/MtkMwx.cpp`, `SimpleMtkWlan/hal_mwx/MtkMwx.hpp`, `include/HAL/MtkHalService.hpp`:
  - **P4-1**: `mwx_preinit()` clears stale `MWX_FLAG_SCANNING | MWX_FLAG_BGSCAN` on `MWX_HW_MT7902`.
  - **P4-2 (shared all-chip)**: `mwx_scan()` / `mwx_bgscan()` guard against `!IFF_RUNNING || sc_detaching || sc_suspended || !sc_fw_loaded`.
  - **P4-3**: Under `#ifdef AIRPORT_WCL`, `mwx_init_hw()` and `mwx_newstate_task()` defer unsolicited initial scan (`INIT -> SCAN`) on `MWX_HW_MT7902` (`ic_wcl_scan_idle = true`) until `ic_wcl_scan_requested || ic_wcl_join_requested`.
  - **P4-4**: `mt7921_mcu_hw_scan()` zeroes `timeout_value`, `channel_min_dwell_time`, and `channel_dwell_time` on `MWX_HW_MT7902` only; `mwx_newstate_task()` masks/restores `IEEE80211_F_ASCAN` around `sc->sc_newstate()` while `MWX_FLAG_SCANNING` in `S_SCAN` on `MWX_HW_MT7902`.
  - **P4-5**: `mt7921_mcu_scan_event()` validates `m != NULL && mbuf_len(m) >= sizeof(*event)` on all chips; skips redundant `mt7921_mcu_hw_scan_cancel()` after valid completion on `MWX_HW_MT7902` only.
  - **P4-6b**: Added null-safe `isMT7902()` across HAL/controller; explicitly disabled/rejected AWDL auto-arm (`MtkAwdlDisableReason="unsupported-chip"`), AWDL `CARD_CAPABILITIES` bits, `AWDL_RSDB_CAPS`, `VIRTUAL_IF_CREATE`, and `createVirtualInterface` for MT7902.
  - **P4-7**: Added bounded first-fault telemetry (`struct mwx_first_fault` / `sc_ff`, 64-record budget per generation, zero extra MMIO/MCU traffic) wired into `mwx_attach`, `mwx_attach_hook`, `mwx_init`, `mwx_reset_task`, and published via `publishHealthDiagnostics()` (`MTKWiFiFF*` keys, preserving `MTKWiFiLastMCUCmd`).
- `AirportMtkWlan/WCL/WCL.cpp`, `AirportMtkWlan/AirportItlwmV2.hpp`, `AirportMtkWlan/AirportItlwmV2.cpp`, `AirportMtkWlan/AirportItlwmSkywalkInterface.cpp`:
  - **P4-6a**: Preserved upstream Tahoe `0x1dc` / Sequoia `0x150` LQM builders; added WCL beacon/LQM/BSS state resets on join failure, `leaveWCLNetwork`, `IEEE80211_EVT_DRIVER_STOPPED`, and `IEEE80211_EVT_STA_DEAUTH`.
  - **P4-6b**: Wired MT7902 AWDL disablement in controller and Skywalk interface.

**New tests & test harness updates:**
- `tests/mt7902/test-scan-lifecycle.py` + `tests/mt7902/scan-lifecycle-checks.cpp` (real extracted bodies in both `AIRPORT_WCL` and standalone modes + 6 mutation controls).
- `tests/mt7902/test-wcl-lqm-awdl.py` + `tests/mt7902/wcl-lqm-awdl-checks.cpp` (Tahoe `0x1dc` / Sequoia `0x150` LQM, WCL resets, AWDL gates, real P4-7 first-fault bodies + 3 mutation controls).
- `tools/mt7902-run-host-tests.sh` (runs all 14 suites) and stub/field updates in `tests/mt7902/{newstate-checks.cpp,syspm-host.hpp,iface-mac-host.hpp,iface-mac-hardware.hpp}`, `tests/lifecycle/test-power-cycle.py`, `tests/throughput/test-perf-fixes.py`.

**User tooling & docs:**
- `tools/mt7902-live-monitor.sh` — continuous Bash 3.2-compatible IORegistry / Wi-Fi / kernel-log / ping logger until `Ctrl-C`.
- `tools/mt7902-efi-install.sh` — lossless OpenCore EFI installer (`--dry-run` default, `--apply`, `--boot-efi`, `--mount-boot-efi`, `--restore`, dual backups on EFI + Desktop).
- `tools/mt7902_retained.py` — added Python 3.9 fallback for `hashlib.file_digest`.
- `docs/MT7902-INSTALL-AND-FLAGS.md` — plain-English install and boot-arg reference.
- `AGENTS.md` — pre-existing user local modification (do not revert).

### 2.2 Pre-Hardware Verification Results (All PASS)

| Gate | Command / Suite | Result |
|---|---|---|
| MT7902 host tests | `tools/mt7902-run-host-tests.sh` (`p4-run-2`) | **14/14 PASS** (all 9 new mutation controls `DETECTED`) |
| Upstream regression suite | `tools/mt7902-test-retained.py --baseline upstream` (`p4-upstream-tests-2`) | **29/29 PASS** |
| Release kext matrix | `tools/mt7902-run-b1-b3.sh --with-b4` (`p4-b1-b4-1`) | **B1 PASS, B2 PASS, B3 PASS, B4 PASS** |

---

## 3. First Real MT7902 Hardware Boot Results

**Capture directory**: `/Users/rog/Desktop/mt7902-monitor-20261231-125010`  
**Window**: `2026-12-31 12:50:10+0800` → `12:50:56+0800` (46 s, clean `SIGINT` exit)

### 3.1 Platform & Loaded Binary

| Item | Observed Value |
|---|---|
| Host / OS | `Rogs-Mac-Pro.local`, macOS `26.5.2` (`25F84`), `Darwin 25.5.0 x86_64` |
| Boot time | `2026-12-31 12:43:37+0800` |
| PCI device | `pci14c3,7902` (`LN00@0`, `pcidebug 10:0:0`, subsystem `1a3b:6040`) under AMD bridge (`vendor 0x1022`) |
| Loaded kext | `com.flxxxxddd.AirportMtkWlan (2.4.2)`, UUID `A31D52CE-132D-368A-A74B-3C07613EFACD` (fresh B1 Tahoe Wi-Fi-only build) |
| Active `boot-args` | `keepsyms=1 npci=0x3000 alcid=11 rhv_enable_svm=1 rhv_allow_users=1 rhv_hv=1 mtk_cc=PH mtk7902rxpath=1` |

### 3.2 What Worked on Real MT7902 Hardware (Phases 0–2 + Attach Verified)

From `00-startup/ioreg-properties.txt` (`MtkDebugLog`) and `00-startup/ioreg-paths.txt`:

1. **PCI & ASPM bring-up**: Probed `0x790214c3`, identified `MT7902`, mapped 1 MB BAR, allocated MSI interrupt, skipped AMD parent bridge ASPM (`vendor 0x1022`), disabled endpoint ASPM (`LNKCTL 0x0042 -> 0x0040`).
2. **Chip ownership & reset**: MCU power control succeeded, read `chip id=0x7902 hwrev=0x00`, WFSYS reset succeeded.
3. **MT7902 DMA ring layout**: Allocated exact MT7902 rings cleanly:
   - `txwi=4096`
   - `txq` at `0xd4300` (2048), `txmcuq` at `0xd43f0` (ring 15, 256), `txfwdlq` at `0xd4400` (ring 16, 16)
   - `rxq` at `0xd4520` (1536), inert `rxmcuq` at `0xd4540` (256), shared event RX0 at `0xd4500` (512)
4. **Firmware download & boot (88 ms total, `0.454s` → `0.542s`)**:
   - Patch `mwx-mt7902_patch_mcu_1_1_hdr` (`119328` bytes, `build=20251212032046a`): semaphore acquired, scatter downloaded, patch started OK.
   - WM RAM `mwx-mt7902_ram_code_1` (`716944` bytes, `build=20251212032127`, 4 regions): downloaded, started OK, `firmware loaded and ready`.
5. **NIC capability & EEPROM**:
   - NIC capability (`0x0004008a`) and EEPROM (`0x000021ed`) succeeded.
   - Factory MAC read: `50:bb:b5:30:d0:d0`.
   - Reported capabilities: `2ghz=1 5ghz=2 6ghz=1 streams=1 antenna_mask=0x1`.
6. **Attach & `en1` registration**:
   - `preinit complete`, `ff gen=1 phase=2 rv=0`, `ff gen=1 phase=1 rv=0`, `attach complete`.
   - `AirportItlwm`, `AirportItlwmSkywalkInterface`, and `AirportItlwmEthernetInterface` (`en1`) registered cleanly (`IO80211InterfaceRole = Infrastructure`, `IO80211CountryCode = PH`, `IO80211HardwareVersion = MT7902`, `IO80211DriverVersion = itlwm: 2.4.29ce5010 fw: MT7902`).
   - `en1` is visible in `ifconfig`, `networksetup`, `system_profiler SPAirPortDataType`, and `wdutil info` with `Power: Off`.

### 3.3 Not Yet Exercised on Hardware (Blocked Behind Power-On)

Because `AirportItlwm::setPOWER(1)` returned before calling `enableAdapter()`, **none** of `MtkMwx::enable()` / `mwx_init()` / `mwx_init_hw()` has executed on hardware yet:
- Phase 3 STA init (`SET_RX_FILTER`, `DEV+BSS -> WTBL`, `SET_RX_PATH` with `mtk7902rxpath=1`, rate power).
- `IEEE80211_EVT_DRIVER_READY` publication to `IO80211SkywalkInterface` (`isDriverAvailable` stayed `0`).
- Phase 4 scan (`mt7921_mcu_hw_scan`, scan events, WCL scan deferral), association/join, LQM reporting, data TX/RX, DHCP, and ping.

---

## 4. Proven Root Cause: Wi-Fi Power-On Toggle Reverts to Off

### 4.1 Observed Failure Evidence

In `/Users/rog/Desktop/mt7902-monitor-20261231-125010/live/kernel-wifi-stream.log` (repeated at `12:50:23.388`, `12:50:24.417`, `12:50:26`, `12:50:38.910`, `12:50:41.271`):
- `airportd` invokes `Apple80211SetPower` (`state[1]`) on `en1`.
- The kernel fails in **~127–149 µs** with **`-536870184` (`0xe00002d8` = `kIOReturnNotReady`)**:
  ```text
  EXTERNAL: Set type=<APPLE80211_IOC_POWER> Int=<Infrastructure> isDriverAvailable=<0> res=<FAIL:-536870184:0xe00002d8> handler=1
  ```
- `airportd` logs `Failed to set Wi-Fi power, returned error code -536870184` and flips the UI toggle back to **Off**.
- `HAL enable begin` **never** appears in `MtkDebugLog`.

### 4.2 Irrefutable Before/After IORegistry Proof

Comparing `00-startup/ioreg-properties.txt` (before user toggled Wi-Fi) vs `99-finish/ioreg-properties.txt` (after user toggled Wi-Fi):
- **Startup (`00-startup`)**: **No** `MTKSysPM*` properties exist on `AirportItlwm`.
- **Finish (`99-finish`)**: All `MTKSysPM*` properties suddenly exist on `AirportItlwm`, all zero:
  `MTKSysPMSuspends=0`, `MTKSysPMResumes=0`, `MTKSysPMFailures=0`, `MTKSysPMLastError=0`, `MTKSysPMSuspended=0`, `MTKSysPMDmaBusy=0`, `MTKSysPMDmaReinit=0`, `MTKSysPMFwReloads=0`.

The **only** path reached during `setPOWER(1)` that calls `publishSystemPowerStats(hal)` and returns `kIOReturnNotReady` without reaching `enableAdapter()` is `AirportItlwm::setPOWER()` lines `2022-2030` → `MtkMwx::systemPower(false)` lines `12951-12961`.

### 4.3 Exact Code Trace

1. `IO80211Controller` / `IO80211SkywalkInterface` invokes `AirportItlwm::setPOWER()` **while holding `_fWorkloop`'s gate** (`_fWorkloop->inGate() == true`, on the caller ioctl thread so `_fWorkloop->onThread() == false`).
2. `MtkMwxFrontendCall` (`AirportMtkWlan/AirportItlwmV2.cpp:2004`) calls `MtkMwx::beginFrontendCall()` (`SimpleMtkWlan/hal_mwx/MtkMwx.cpp:11419-11433`), which checks `ih->workloop->onThread()` (`false`) and succeeds.
3. On power-on (`pd->power_state[0] != 0`), `AirportItlwm::setPOWER()` (`AirportMtkWlan/AirportItlwmV2.cpp:2022-2034`) executes:
   ```cpp
   IOReturn status = kIOReturnSuccess;
   if (auto *hal = OSDynamicCast(MtkMwx, fHalService)) {
       status = hal->systemPower(false);
       publishSystemPowerStats(hal);
   }
   if (status != kIOReturnSuccess)
       return status;
   if (!(ic->ic_ac.ac_if.if_flags & IFF_RUNNING)) {
       status = enableAdapter(bsdInterface);
       if (status != kIOReturnSuccess)
           return status;
   }
   ```
4. Inside `MtkMwx::systemPower(bool doSuspend)` (`SimpleMtkWlan/hal_mwx/MtkMwx.cpp:12951-12972`):
   ```cpp
   IOWorkLoop *loop = ih->workloop;
   if (loop->inGate())
       return kIOReturnNotReady;
   ```
5. Because `ih->workloop` **is** `_fWorkloop`, `loop->inGate()` is **always `true`** inside `AirportItlwm::setPOWER()` on real macOS.
6. `systemPower(false)` returns `kIOReturnNotReady` (`0xe00002d8`) unconditionally — before even reaching `mwx_syspm_submit_gated()` (which checks `if (!suspend && !sc->sc_sys_suspended && !sc->sc_suspended && !sc->sc_syspm_recovery) return kIOReturnSuccess;`).
7. `publishSystemPowerStats(hal)` writes the all-zero `MTKSysPM*` keys, and `setPOWER()` aborts with `kIOReturnNotReady`, never calling `enableAdapter(bsdInterface)` → `MtkMwx::enable()` → `mwx_init_hw()`.

### 4.4 Contrast With `MtkMwx::enable()` & Why Unit Tests Missed It

- `MtkMwx::enable()` (`MtkMwx.cpp:11495-11518`) already works cleanly when invoked from `setPOWER()` under `_fWorkloop`'s gate: it does **not** reject `loop->inGate()`, and instead waits via `work->gate->commandSleep(work, deadline, THREAD_UNINT)` in `mwx_sync_wait_gated()` (`MtkMwx.cpp:11383`), which atomically drops and reacquires the recursive workloop gate while the `sc_nswq` worker runs.
- `tests/mt7902/syspm-checks.cpp` (`airportWakeFailure`, `airportEnableFailureRetry`, etc.) invoked `controller.setPOWER(nullptr, &request)` **without** holding `workloop`'s gate (`gatedDepth == 0`), so the host harness never exercised the real macOS `IO80211Controller` calling convention (`inGate() == true && !onThread()`).
- **Chipset scope note**: This is a shared `AIRPORT_WCL` regression from the P2b `systemPower()` / `setPOWER()` integration affecting all chips (MT7902, MT7921, and MT7922) under `AIRPORT_WCL`, not MT7902-specific hardware behavior.

---

## 5. Concrete Fix Proposal (Awaiting User Approval Before Source Edits)

### 5.1 Driver Change (`SimpleMtkWlan/hal_mwx/MtkMwx.cpp`)

Update `MtkMwx::systemPower(bool doSuspend)` (`SimpleMtkWlan/hal_mwx/MtkMwx.cpp:12951-12972`) to follow the exact same recursive-gate pattern already used by `mwx_sync_wait_gated()` (`MtkMwx.cpp:11365-11388`) and `MtkMwx::drainFrontendCalls()` (`MtkMwx.cpp:11474-11491`):

1. Replace the blanket `if (loop->inGate()) return kIOReturnNotReady;` with:
   - Record `const bool heldGate = loop->inGate();`.
   - If `heldGate && !loop->onThread()` and `getMainCommandGate() == NULL`, return `kIOReturnNotReady` before submitting work.
2. Call `loop->runAction(mwx_syspm_submit_gated, ih, sc, &doSuspend, &legacy)` as before:
   - **Fast path (adapter already awake on `setPOWER(1)`)**: `mwx_syspm_submit_gated` sees `!suspend && !sc_sys_suspended && !sc_suspended && !sc_syspm_recovery` and returns `kIOReturnSuccess` immediately with zero sleeping.
   - **Workloop event thread (`loop->onThread()`)**: `mwx_syspm_submit_gated` preserves its exact existing behavior (queues `MWX_SYSPM_REQUEST_ABANDONED` and returns `kIOReturnNotReady` without ever sleeping on the event thread).
   - **Error / busy-rejection path**: returns `status` immediately.
3. When `status == kIOReturnBusy` (the adapter *is* suspended or in recovery and `mwx_syspm_task` is queued on `sc_nswq`):
   - **Off-gate callers (`!heldGate`, e.g., PM thread `setPowerStateOn`/`Off`)**: keep the exact existing 600 × 10 ms `mwxSleepNsec()` + `mwx_syspm_collect_gated()` loop unchanged.
   - **In-gate callers (`heldGate`, e.g., `AirportItlwm::setPOWER(1)`)**: wait inside `IOCommandGate *gate = getMainCommandGate()` with one 6000 ms absolute deadline:
     ```cpp
     uint64_t deadline;
     clock_interval_to_deadline(6000, kMillisecondScale, &deadline);
     for (;;) {
         status = mwx_syspm_collect_gated(NULL, sc, NULL, NULL, NULL);
         if (status != kIOReturnBusy)
             return status;
         if (gate->commandSleep(sc, deadline, THREAD_UNINT) != THREAD_AWAKENED) {
             status = mwx_syspm_collect_gated(NULL, sc, NULL, NULL, NULL);
             if (status != kIOReturnBusy)
                 return status;
             return mwx_syspm_collect_gated(NULL, sc, &doSuspend, NULL, NULL);
         }
     }
     ```
     - `commandSleep(sc, deadline, THREAD_UNINT)` atomically releases `_fWorkloop`'s recursive gate so `mwx_syspm_task` and IRQs execute freely without deadlock, and reacquires `_fWorkloop`'s gate before returning.
     - `mwx_syspm_complete_gated()` already calls `wakeup(sc)` (`MtkMwx.cpp:12872`), which wakes `commandSleep(sc, ...)` on XNU (as documented in `include/HAL/MtkHalService.cpp:73` and already relied upon by `drainFrontendCalls()`). We will also verify/wire `commandWakeup(sc)` or `wakeup(sc)` cleanly in `tests/mt7902/syspm-host.hpp`.
4. **No changes to `AirportItlwm::setPOWER()`**, no changes to `MtkMwx::enable()` / `disable()`, and **full MT7921/MT7922 parity preserved** (and actually fixes the same `AIRPORT_WCL` `setPOWER(1)` bug for MT7921/MT7922 too).

### 5.2 Regression & Mutation Tests to Add (`tests/mt7902/syspm-checks.cpp`, `tests/mt7902/syspm-host.hpp`, `tests/mt7902/test-syspm.py`)

1. **In-gate `setPOWER(1)` while awake (MT7902 + MT7922)**: hold `workloop` gate (`gatedDepth > 0`, `onEventThread == false`), call `controller.setPOWER(nullptr, &onReq)` → must return `kIOReturnSuccess`, reach `enableAdapter()` / `inits == 1`, set `power_state == 1`, and post `APPLE80211_M_POWER_CHANGED`.
2. **In-gate `setPOWER(1)` while suspended (MT7902 + MT7922)**: hold `workloop` gate, call `controller.setPOWER(nullptr, &onReq)` → must release gate during `commandSleep`, run `mwx_syspm_task` resume + `mwx_syspm_complete_gated`, reacquire gate, then call `enableAdapter()`.
3. **In-gate timeout / abandonment**: verify `commandSleep` timeout abandons via `mwx_syspm_collect_gated(..., &doSuspend)` and leaves gate reacquired.
4. **Preserve all existing `test-syspm.py` checks** (including off-gate PM threads, `onEventThread` rejection, overlapping wakes, and all mutation controls).

---

## 6. Secondary Observations (Non-Blocking)

1. **`mwx0: unhandled interrupt 08000000` (15× during patch download, `0.457s–0.459s`)**:
   - In `SimpleMtkWlan/hal_mwx/if_mwxreg.h:204`, `0x08000000` = `1U << 27` = `HOST_TX_DONE_INT_STS17` (MCU/FWDL TX done status bit).
   - It is not enabled in `MT_WFDMA0_HOST_INT_ENA`, so it does not trigger interrupts on its own; it stays latched in `MT_WFDMA0_HOST_INT_STA` while RX0/MCU IRQs fire until `intr_unhandled_log_count` hits its 16-message cap.
   - Firmware download completed cleanly in 88 ms with zero errors. Track as a low-priority cleanup item after Wi-Fi bring-up succeeds.
2. **Monitor Poll #6 transient `mtk_pci_nodes=0` (`12:50:51`)**:
   - `99-finish/ioreg-paths.txt` captured 3 seconds later (`12:50:54`) shows `LN00@0` (`id 0x1000002e0`, retain count 11) and `en1` completely intact. This was a transient `ioreg` snapshot/parser glitch, not a PCI link drop.

---

## 7. Next-Session Execution & Hardware Re-Test Runbook

1. **Get user approval** for the concrete fix proposal in Section 5.
2. **Implement Section 5** (`MtkMwx::systemPower` + `tests/mt7902/syspm-checks.cpp` / `syspm-host.hpp`).
3. **Re-run full verification matrix**:
   - `tools/mt7902-run-host-tests.sh` (expect **14/14 PASS** including the new in-gate `setPOWER(1)` checks)
   - `tools/mt7902-test-retained.py --baseline upstream` (expect **29/29 PASS**)
   - `tools/mt7902-run-b1-b3.sh --with-b4` (expect **B1–B4 PASS**)
4. **User installs & reboots** (user-controlled):
   ```bash
   sudo tools/mt7902-efi-install.sh --boot-efi --os tahoe --rxpath 1 --apply
   ```
5. **User runs live monitor and toggles Wi-Fi ON**:
   ```bash
   tools/mt7902-live-monitor.sh --bind-wifi
   ```
   - Toggle Wi-Fi **ON** in macOS Control Center / System Settings.
   - Wait 10–15 seconds to see scan results; if SSIDs appear, attempt joining a known AP and verify DHCP + `1.1.1.1` ping; press `Ctrl-C` to save the capture.
6. **Next hardware milestones to inspect in Capture #2**:
   - `HAL enable begin` → `mwx_init_hw` → Phase 3 STA init (`SET_RX_FILTER`, `DEV+BSS -> WTBL`, `SET_RX_PATH` with `mtk7902rxpath=1`, rate power).
   - `isDriverAvailable=<1>` and `APPLE80211_IOC_POWER` returning `kIOReturnSuccess` (`0`).
   - Phase 4 scan (`mt7921_mcu_hw_scan`, `mt7921_mcu_scan_event`), SSID discovery, association/join, LQM updates, and data-path ping.
   - `MTKWiFiFF*` first-fault properties in `99-finish/ioreg-properties.txt` if any Phase 3/4 MCU step returns an error.
