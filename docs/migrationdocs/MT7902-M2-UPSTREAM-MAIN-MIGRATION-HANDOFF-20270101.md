# MT7902 M2 Upstream `main` Migration Handoff — Ready for Gate W1 Hardware Test

- **Date**: 2027-01-01, Asia/Manila
- **Branch**: `port/mt7902-upstream-20261205`
- **Base `HEAD` (pushed in M0 / Phase 0.5)**: `4731337191dadf5063251853b9b68ecbd55dc9f5` (`origin/port/mt7902-upstream-20261205` matches `4731337`)
- **Local Backup Tag**: `mt7902-p5b-proposal-e-pass-4731337` → `4731337191dadf5063251853b9b68ecbd55dc9f5`
- **Retained Upstream Ref**: `refs/remotes/review-upstream/main-20270101` → `b3f1a1d8ed1f973fe1634cdb21348868dbfb46ac` (`v2.4.8` + 3 commits; identical to `origin/main` and `https://github.com/Arxusion/AirportMtkWlan.git` `main`)
- **Working Tree State**: Audited merge of `b3f1a1d` into `port/mt7902-upstream-20261205` (`git merge --no-commit --no-ff b3f1a1d`, **zero conflict markers**, **uncommitted** awaiting Gate W1 hardware validation & user commit request)
- **Parent Plan & Audit**:
  - [MT7902-UPSTREAM-MAIN-BT-CONTINUITY-IMPLEMENTATION-PLAN-20270101.md](MT7902-UPSTREAM-MAIN-BT-CONTINUITY-IMPLEMENTATION-PLAN-20270101.md)
  - [MT7902-M1-UPSTREAM-DELTA-AND-BT-AUDIT-20270101.md](MT7902-M1-UPSTREAM-DELTA-AND-BT-AUDIT-20270101.md)
  - [MT7902-P5B-SIXTH-BOOT-PROPOSAL-E-PASS-HANDOFF-20270101.md](MT7902-P5B-SIXTH-BOOT-PROPOSAL-E-PASS-HANDOFF-20270101.md)
- **Target Chipset**: MediaTek MT7902 (`14c3:7902`, subsystem `1a3b:6040`; companion USB Bluetooth `13d3:3596`), preserving full MT7921/MT7922/MT7920 parity

---

## 1. Completed Milestones (M0 → M2)

| Phase | Outcome | Key Evidence / Artifacts |
|---|---|---|
| **M0 (Phase 0.5)** | **DONE** | Pushed `9ce5010..4731337` (5 atomic commits) to `origin/port/mt7902-upstream-20261205` via Gemini Helium (Low), preserving Proposal E checkpoint on GitHub. |
| **M1 (Dual Audit)** | **DONE** | Safely fetched upstream `main` (`b3f1a1d`, 78 commits / 125 files ahead of `c475fa0`), updated `AGENTS.md` `Read first`, mapped exact 17-file overlap, and captured live USB BT identity (`Wireless_Device@00100000`, `0x13D3:0x3596`, `bcdDevice=0x0100`, no MediaTek BT kext loaded). |
| **M2 (Wi-Fi Core Migration)** | **HOST & BUILD PASS** | Executed Strategy A (Audited Merge of `b3f1a1d`), resolved all 9 conflicting files, fixed 6 subtle merge interactions caught by host harnesses, passed **15/15** MT7902 host tests, **12/12** upstream tests, and **4/4** retained kext builds (`B1–B4`). **Awaiting Gate W1 hardware pass.** |

---

## 2. Key Reconciliations & Merge Fixes Verified in M2

1. **Identity, Plists & Embedded Firmware**:
   - `SimpleMtkWlan/Info.plist` & `AirportMtkWlan/WCL/Info.plist`: kept all 5 upstream PCI IDs (including newly added MT7920 `0x792014c3`) + `0x790214c3` (6 PCI IDs total).
   - `include/FwBinary.cpp`: reconstructed cleanly from `b3f1a1d` + pinned MT7902 arrays (`fwNumber = 8`); all 8 firmware blobs verified byte-for-byte against exact SHA-256 hashes (MT7921, MT7922, MT7920 `1a`, and MT7902).
2. **AWDL Parity Gate (Kept Safe-Off for M2)**:
   - Preserved MT7902 AWDL rejection across Tahoe and Sequoia `#if defined(MTK_NATIVE_AWDL) && defined(AIRPORT_WCL)` paths in `AirportItlwmSkywalkInterface.cpp` and `AirportItlwmV2.cpp` (including `registerAwdlInterface()`).
3. **HAL (`SimpleMtkWlan/hal_mwx/MtkMwx.cpp`) Reconciliation**:
   - Inherited upstream `v2.4.3–v2.4.8+3` wins: MT7920 support (`eb7c5df`), cold-boot Wi-Fi/BT patch semaphore retry (`432451c`), `sc_mcu_lock` + generation-gated MCU/DMA/BA/S3 hardening (`57eb78f`), `BTCOEX_PROFILE` ioctls (`227e51a`), `WF_RF_PIN_CTRL` 2.4 GHz antenna routing (`1f5d8af`), and Sequoia/Tahoe AWDL + `llw0` stack.
   - Preserved all MT7902 chip gates: TX15/TX16/RX0-512/prefetch, STA init/RX filter/WCID/WTBL, default-on `SET_RX_PATH` with opt-out, scan/WCL lifecycle, minimal first-fault telemetry, and Proposal E Hunks E1 (WFDMA park), E2 (`MT_CONN_ON_MISC` settle), and E3 (FLR escalation).
   - **Subtle merge bugs caught and fixed by host tests**:
     - `mwx_mcu_rx_event()`: replaced bare `break;` inside strict `SET_RX_PATH` rejection with `valid = false;` so upstream's `sc_mcu_lock` is never leaked (prevented deadlock).
     - `mwx_init_hw()`: hoisted `bool wtbl_after_dev = false;` above `goto warm_fail;` to satisfy C++ jump-over-initialization rules.
     - `mwx_intr()`: moved `if (mask == 0) { sc->sc_intr_pending = 0; return 0; }` ahead of `if (sc->sc_suspended || sc->sc_dma_resetting)` so parked adapters always clear `sc_intr_pending` even after a failed reset.
     - `mwx_stop()`: drained `sc_nswq` before `mwx_stop_begin()` (tracked via zero-default `ctx.nswq_busy` / `ctx.nswq_drained`) so an in-flight `mwx_newstate_task` BSS teardown completes before `mwx_stop_prepare_gated` decides whether to send DEAUTH.
     - `mwx_init()`: guarded upstream's `ic->ic_wcl_mac_reconfig = false;` on `rv != 0` with `!sc->sc_iface_changing` so transactional MAC-change rollback events still route through `AirportWCL::consumeMacReconfiguration()`.
     - `mwx_sys_suspend()`: kept `sc_sys_suspended = 1` across `mwx_syspm_quiesce_gated` (clearing it only if FW-own rollback fully succeeds) and skipped `mwx_mcu_set_deep_sleep(sc, 0)` rollback on MT7902.
4. **Host Tests & Retained Builder Manifest**:
   - Updated `tools/mt7902-build-retained.py`, `tests/mt7902/test-pci-match.py`, and `tests/mt7902/test-firmware.py` for upstream MT7920 (`0x792014c3` + `mt7961_1a` FW blobs).
   - Confirmed via `tests/mt7902/test-mcu-transport-schedules.py` that upstream `57eb78f` resolved 2 of the 4 historical MCU transport gaps (`retryAcrossReset` and `oldWaiterConsumesNewResult`); updated `--expect-current-gaps` per-schedule expectations to record the 2 fixed + 2 remaining known gaps accurately.

---

## 3. Verification Receipts & Built Kext Identities

### Host Verification (Exact Final Working Tree)
- **MT7902 Host Suite (`run8`)**: **15 / 15 PASS** (including all negative mutation controls)
  - Log dir: `/Users/rog/.gemini/antigravity/brain/8891fefa-8892-45cf-82f4-e2aaa950012b/scratch/m2-host-tests/run8`
- **Upstream Regression Suites**: **12 / 12 PASS**
  - `tests/lifecycle/test-power-cycle.py`, `test-queue.py`, `test-detach.py`, `test-firmware-semaphore.py`
  - `tests/throughput/test_dma_allocation.py`, `test-rx-raw-ring.py`, `test-recovery-phase1.py`, `test-perf-fixes.py`, `test_tx_wtbl_ba.py`
  - `tests/awdl/test-sequoia-awdl-guard.py`
  - `tests/diagnostics/test-mt7902-monitor.py`, `test-mt7902-efi-install.py`

### Retained macOS Kext Builds (`m2-b3f1a1d-v1`, `RESULT: PASS`, `SOURCE PASS`)
Output root: `/Users/rog/.gemini/antigravity/brain/8891fefa-8892-45cf-82f4-e2aaa950012b/scratch/m2-builds/m2-b3f1a1d-v1`

| Build | Target | UUID | Path |
|---|---|---|---|
| **B1 (Gate W1 Candidate)** | `AirportMtkWlan.kext` Tahoe (`__MAC_26_0`) Release, `WIFI_ONLY=1` | **`FAD51C5D-3FF0-3C53-ACF9-0906959D4514`** | `.../m2-b3f1a1d-v1/B1/AirportMtkWlan.kext` |
| **B2** | `AirportMtkWlan.kext` Sequoia (`__MAC_15_2`) Release, `WIFI_ONLY=1` | `DCCD16AC-15CE-375F-B683-880DCE2EB1D8` | `.../m2-b3f1a1d-v1/B2/AirportMtkWlan.kext` |
| **B3** | `SimpleMtkWlan.kext` Release | `F17B64A5-CE8A-37F0-B3E2-CA5BF91548B7` | `.../m2-b3f1a1d-v1/B3/SimpleMtkWlan.kext` |
| **B4** | `AirportMtkWlan.kext` Tahoe (`__MAC_26_0`) Release, `WIFI_ONLY=0` | `B87226FC-BBB4-378A-B4E5-FAB87A60FD11` | `.../m2-b3f1a1d-v1/B4/AirportMtkWlan.kext` |

- **Known-Good Rollback (Currently Installed in Boot EFI)**: `AirportMtkWlan.kext` Tahoe B1 Release (Proposal E, `2.4.2`), UUID **`CDBC5F15-D55B-3469-B44C-B2F00526A156`**, boot-args `mtk_cc=PH`.

---

## 4. User Action Required: Gate W1 Hardware Test Procedure

1. **Dry-run preview**:
   ```sh
   sudo tools/mt7902-efi-install.sh \
     --boot-efi \
     --kext /Users/rog/.gemini/antigravity/brain/8891fefa-8892-45cf-82f4-e2aaa950012b/scratch/m2-builds/m2-b3f1a1d-v1/B1/AirportMtkWlan.kext \
     --cc PH
   ```
2. **Apply to Boot EFI** (automatically backs up current `CDBC5F15-...` kext + `config.plist` to Desktop):
   ```sh
   sudo tools/mt7902-efi-install.sh \
     --boot-efi \
     --kext /Users/rog/.gemini/antigravity/brain/8891fefa-8892-45cf-82f4-e2aaa950012b/scratch/m2-builds/m2-b3f1a1d-v1/B1/AirportMtkWlan.kext \
     --cc PH \
     --apply
   ```
   *(Rollback if needed: `sudo tools/mt7902-efi-install.sh --boot-efi --restore <Desktop_backup_dir> --apply`)*
3. **Reboot & verify loaded UUID** (`FAD51C5D-3FF0-3C53-ACF9-0906959D4514`, version `2.4.8`):
   ```sh
   kmutil showloaded | grep -i AirportMtkWlan
   ```
4. **Capture Gate W1 run** across 2 consecutive sleep/wake cycles (~3 min sleep #1, ~5–10+ min sleep #2, plus optional Wi-Fi Off→On toggle):
   ```sh
   tools/mt7902-live-monitor.sh --bind-wifi
   ```
   Press **Ctrl-C** when done to generate `DIGEST.md` in `~/Desktop/mt7902-monitor-<timestamp>/`.
5. **Gate W1 Pass Criteria**:
   - Loaded UUID `FAD51C5D-3FF0-3C53-ACF9-0906959D4514` (`2.4.8`), `mtk_cc=PH`
   - `MTKSysPMSuspends / Resumes / FwReloads` increment cleanly (`0 → 2`)
   - `MTKSysPMFailures = 0`, `MTKSysPMLastError = 0`
   - `MTKWiFiMCUTimeouts = 0`, `MTKWiFiDMAStalls = 0`, `MTKWiFiRxDeafResets = 0`
   - `ierr = 0`, `oerr = 0`, `RxFillFail = 0`
   - Attempt-1 wake reset (~150 ms) with WFDMA parked (`glo=0x5030b870`), clean auto-rejoin, 0% non-DHCP-gap packet loss.

---

## 5. Starting Point for Next Session (After Gate W1 Capture)

1. **Read `DIGEST.md` first** from the user's new `~/Desktop/mt7902-monitor-*` capture (per `AGENTS.md` monitor-log rules) and verify **Gate W1 PASS**.
2. **Git housekeeping (only when user requests)**:
   - Remember two compiled upstream host-test binaries remain untracked (`tests/lifecycle/test-firmware-semaphore`, `tests/throughput/test-rx-raw-ring`) and `tests/throughput/test-rx-raw-ring.cpp` was regenerated by running that upstream test — do **not** delete files and do **not** stage generated test binaries into commits.
   - Commit the audited merge + M2 test/manifest updates cleanly when requested by the user.
3. **Proceed to M3 (MT7902 Bluetooth `0x13D3:0x3596` Bring-Up — Concrete Proposal First)**:
   - Source, verify provenance/SHA-256, and embed `BT_RAM_CODE_MT7902_1_1_hdr.bin` into `bluetooth/AirportMtkBtFw/FwBinary.cpp`.
   - Add chip-gated `0x13D3:0x3596` matching in `bluetooth/AirportMtkBtFw/Info.plist` and BAM remap in `bluetooth/AirportMtkBtPatcher/MtkBtIds.hpp` (preserving all MT7921/MT7922/MT7920 IDs).
   - Add `0x7902` device-ID support in `bluetooth/AirportMtkBtFw/BtMtk.cpp` (confirming live `devId`/`fwVersion`/`fwFlavor` readback).
   - Build `BT1` (`AirportMtkBtFw.kext`) and `BT2` (`AirportMtkBtPatcher.kext`) via a new **non-deleting retained BT build adapter** (do **not** run `bluetooth/build-bluetooth.sh` unchanged due to `rm -rf`).
   - Run **Gate B1** hardware test (BT init, pairing, BLE, Wi-Fi+BT coexistence, sleep/wake).
4. **Proceed to M4 (Continuity Validation)**:
   - **M4a / Gate C1**: BLE + Wi-Fi STA Continuity (Handoff, Universal Clipboard, AirDrop BLE discovery, Instant Hotspot signaling) with AWDL still safe-off.
   - **M4b / Gate C2**: Concrete opt-in boot-arg proposal to test MT7902 AWDL / `llw0` Continuity (AirDrop transfer, Continuity Camera, Sidecar, Mirroring) on `B4` (`WIFI_ONLY=0`).
