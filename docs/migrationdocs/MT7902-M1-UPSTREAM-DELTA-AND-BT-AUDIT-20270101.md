# MT7902 M1 Audited Delta Receipt, Live BT/Continuity Probe & M2 Migration Proposal

- **Date**: 2027-01-01, Asia/Manila
- **Branch**: `port/mt7902-upstream-20261205` (HEAD `4731337191dadf5063251853b9b68ecbd55dc9f5`, pushed to `origin/port/mt7902-upstream-20261205`)
- **Parent Plan**: [MT7902-UPSTREAM-MAIN-BT-CONTINUITY-IMPLEMENTATION-PLAN-20270101.md](MT7902-UPSTREAM-MAIN-BT-CONTINUITY-IMPLEMENTATION-PLAN-20270101.md)
- **Status**: **M1 Discovery Complete (zero driver/test source edits performed); awaiting M2 approval**

---

## 1. Upstream Fetch Receipt (Safe, Non-Pruning, Retained Ref)

- **Source URL**: `https://github.com/Arxusion/AirportMtkWlan.git` (`refs/heads/main`)
- **Retained local ref**: `refs/remotes/review-upstream/main-20270101`
- **Fetch flags**: `git -c gc.auto=0 -c maintenance.auto=false fetch --no-auto-maintenance --no-tags` (no prune, no force)
- **Fetched upstream tip SHA**: `b3f1a1d8ed1f973fe1634cdb21348868dbfb46ac`
- **`origin/main` check (`git ls-remote origin refs/heads/main`)**: `b3f1a1d8ed1f973fe1634cdb21348868dbfb46ac` (identical to upstream `Arxusion/AirportMtkWlan` `main`)
- **Prior audited upstream pin**: `c475fa034353fa105ff265844b156774ada505da` (`v2.4.2`)
- **Delta span (`c475fa0..b3f1a1d`)**: **78 commits**, **125 files changed** (`+93,500 / -1,441`, of which `+75,282` lines are MT7920 firmware in `include/FwBinary.cpp`), advancing upstream from `v2.4.2` to `v2.4.8` + 3 commits (`b3f1a1d`).
- **MT7902 upstream presence**: None (`README.md` still lists `MT7902 / MT7902LEN` as unsupported).

---

## 2. Live Hardware Bluetooth & Continuity Snapshot (Read-Only on Target Mac)

Captured on the target MT7902 Hackintosh (`macOS 26.5.2 / 25F84`, boot-args: `keepsyms=1 npci=0x3000 alcid=11 rhv_enable_svm=1 rhv_allow_users=1 rhv_hv=1 mtk_cc=PH`):

| Component | Observed Live State |
|---|---|
| Companion USB Bluetooth device | `Wireless_Device@00100000` (`IOUSBHostDevice`, `USB Vendor Name = "MediaTek Inc."`), **`idVendor = 0x13D3` (`5075`)**, **`idProduct = 0x3596` (`13718`)**, **`bcdDevice = 0x0100` (`256`)**, class `0xEF / 0x02 / 0x01` (Composite), interfaces `BT_ACL_If@0`, `BT_SCO_If@1`, `BT_ISO_If@2`. Bound only to generic `AppleUSBHostCompositeDevice`. |
| Loaded relevant kexts (`kmutil showloaded`) | `as.vit9696.Lilu (1.7.1)`, `com.dhinakg.USBToolBox.kext (1.2.0)`, `com.apple.iokit.IOBluetoothFamily (9.0.0)`, `com.apple.iokit.IO80211Family (1200.13.1)`, `com.flxxxxddd.AirportMtkWlan (2.4.2)` UUID `CDBC5F15-D55B-3469-B44C-B2F00526A156`. **No `AirportMtkBtFw` or `AirportMtkBtPatcher` loaded.** |
| `system_profiler SPBluetoothDataType` | `Address: NULL`, `State: Off`, `Chipset: BCM_4350C2`, `Firmware Version: v0 c0`, `Transport: UART`, `Vendor ID: 0x004C (Apple)` (macOS fallback placeholder because no driver claims `13D3:3596`). |

---

## 3. High-Impact Upstream `main` Changes (`v2.4.2` → `v2.4.8+3`)

Key upstream changes directly relevant to MT7902 migration, Bluetooth, and Continuity:

1. **MT7920 (`14c3:7920`) Wi-Fi & Bluetooth support (`eb7c5df`, `9c08108`)**:
   - Adds `0x792014c3` to both Wi-Fi plists, `MT7920` detection in `MtkMwx.cpp`, and `WIFI_*_MT7961_1a` firmware pair to `include/FwBinary.cpp`.
   - **Impact on M2**: `tools/mt7902-build-retained.py`, `tests/mt7902/test-pci-match.py`, and `tests/mt7902/test-firmware.py` must be updated to expect the 5 upstream PCI IDs + MT7920 firmware blobs alongside MT7902 (6 PCI IDs total).
2. **Cold-boot Wi-Fi/BT patch semaphore contention fix (`432451c`, `da2d60b`)**:
   - Retries `mwx_mcu_patch_sem_ctrl()` on `EAGAIN` (10×200 ms), handles `PATCH_IS_DL`, and retries `mwx_init_hardware()` in `mwx_preinit()`.
   - **Impact on M2**: Keep this fix for Wi-Fi/BT coexistence, while preserving Proposal E's MT7902 Hunk E2 (`MT_CONN_ON_MISC` settle) so wake resets never hit false `PATCH_IS_DL`.
3. **Lifecycle, MCU, DMA, BA & S3 rollback hardening (`57eb78f`, `3764f6f`, `06e3366`)**:
   - Serializes MCU/FWDL enqueue, completion cleanup, and DMA ring reset under `sc_mcu_lock` + generation gating; binds MCU sequence slots to explicit owners/generations; gates scan completion by scan generation; preserves S3 power state on resume/reload failure; quiesces `_task` workers before detach; fixes `#56` UAF, `#65` HomeOnly RX filter, and `wme_ac` enum ABI.
   - **Impact on M2**: Major stability win for shared paths; must be reconciled carefully with MT7902 ring routing, strict `SET_RX_PATH` reply validation, scan deferral, and Proposal E Hunks E1/E2/E3 in `MtkMwx.cpp`. Also inspect whether `test-mcu-transport-schedules` gaps are now resolved by upstream's `sc_mcu_lock` / generation gating.
4. **Wi-Fi ↔ Bluetooth Coexistence (`227e51a`, `1f5d8af`)**:
   - Acknowledges `APPLE80211_IOC_BTCOEX_PROFILE` / `BT_COEX_FLAGS` ioctls so `bluetoothd` does not abort BT bring-up.
   - Sends `MCU_EXT_CMD_WF_RF_PIN_CTRL(INIT)` gated on `MT_NIC_CAP_CHIP_CAP` bit 3 to route the shared 2.4 GHz antenna to BT (fixing BT RX deafness without wedging chips lacking bit 3).
5. **Bluetooth Stack & Continuity/AWDL Overhaul (`v2.4.4`–`v2.4.8`, PRs `#60`, `#61`, `#66`, `#68`, `#69`)**:
   - `bluetooth/`: Tahoe S3 wake USB reset race & zombie recovery (`46422b1`), clean WMT `FUNC_CTRL=0` disable on shutdown (`5744579`/`2b459f4`), signature-valid `bluetoothd` decmpfs patching (`fd2132f`/`1fd49ac`), LE Extended Advertising Report fix for BLE Continuity/AirDrop discovery (`90902e4`/`3794a2a`), AirPods AAC-LC & `HCI_Read_Clock` (`4f466cf`/`f455fda`), BT NVRAM auto-config (`05c098c`).
   - `AWDL / Continuity Camera`: Multi-channel Strategy B off-channel engine (`MtkMwxOffchannel.*`), Sequoia + Tahoe AWDL bring-up (`MTK_AWDL_HAL`), and opt-in `llw0` companion interface (`MtkLLWInterface.cpp`) for Continuity Camera (`PR #60`).
   - `build-macos.sh`: **Unchanged** between `c475fa0` and `b3f1a1d` (`UPSTREAM_RECIPE` hash in `tools/mt7902-build-retained.py` still matches!).

---

## 4. Exact Overlap & Conflict Map (`HEAD 4731337` vs. `b3f1a1d`)

Out of 125 files changed upstream, **108 files have zero overlap** with our branch (including all of `bluetooth/`, `installer/`, `mtk80211/`, `include/Airport/`, `include/HAL/Awdl/`, `MtkAwdlInterface.*`, `MtkLLWInterface.*`, `MtkMwxOffchannel.*`, and our `SimpleMtkWlan/SimpleMtkWlan.{hpp,cpp}`, `SimpleMtkWlan/pm.cpp`, `AirportMtkWlan/AirportItlwmEthernetInterface.cpp`).

Only **17 files overlap** (11 driver/firmware files + 6 upstream test files):

| File | Ours hunks | Upstream hunks | Near overlaps | Resolution plan for M2 |
|---|---:|---:|---:|---|
| `SimpleMtkWlan/Info.plist` | 2 | 2 | 4 | Keep `2.4.8` + upstream MT7920 (`0x792014c3`) + retain MT7902 (`0x790214c3`) — 6 IDs total. |
| `AirportMtkWlan/WCL/Info.plist` | 2 | 2 | 4 | Same as above: keep upstream 5 IDs + retain `0x790214c3`. |
| `include/FwBinary.cpp` | 4 | 3 | 5 | Keep all upstream arrays including new MT7920 (`mt7961_1a`) + append pinned MT7902 pair & table entries untouched. |
| `include/HAL/MtkHalService.hpp` | 1 | 3 | 0 | Clean merge (`isMT7902()` + upstream AWDL virtual methods). |
| `SimpleMtkWlan/hal_mwx/if_mwxreg.h` | 2 | 2 | 0 | Clean merge (MT7902 ring/filter defines + upstream `WF_RF_PIN_CTRL`/`MT_NIC_CAP_CHIP_CAP`). |
| `SimpleMtkWlan/hal_mwx/MtkMwx.hpp` | 4 | 4 | 1 | Trivial header merge (`MTK_AWDL_HAL` + `resetBtSubsystem` + `isMT7902()`/MT7902 helpers). |
| `AirportMtkWlan/AirportItlwmV2.hpp` | 7 | 6 | 1 | Trivial header merge. |
| `AirportMtkWlan/AirportItlwmSkywalkInterface.cpp` | 3 | 7 | 3 | Keep upstream AWDL/Sequoia guards; preserve `isMT7902()` AWDL rejection gate during M2 parity. |
| `AirportMtkWlan/WCL/WCL.cpp` | 4 | 56 | 1 | Keep upstream 802.1X/DPS/WCL fixes; reconcile 1 overlap in `finishWCLJoin`. |
| `AirportMtkWlan/AirportItlwmV2.cpp` | 72 | 42 | 28 (8 funcs) | Reconcile 8 overlapping functions (`init`, `start`, `setLinkStateGated`, `setHardwareAddress`, `getCARD_CAPABILITIES`, `setPOWER`, `setPowerStateOff`, `setPowerStateOn`), preserving upstream Sequoia/Tahoe fixes + MT7902 link/MAC/power/AWDL gates. |
| `SimpleMtkWlan/hal_mwx/MtkMwx.cpp` | 218 | 436 | 104 (34 contexts) | Careful function-by-function reconciliation preserving upstream `sc_mcu_lock`/generation safety, MT7920, patch-sem retry, `WF_RF_PIN_CTRL`, and AWDL engine while keeping every MT7902 chip-gate (identity, FW, TX15/RX0/prefetch, STA init/RX filter/WCID/WTBL, default-on `SET_RX_PATH`, scan lifecycle, Proposal E E1/E2/E3, minimal telemetry). |
| `tests/awdl/mcu-timeout.cpp`, `tests/lifecycle/test-detach.py`, `tests/lifecycle/test-queue.py` | 5 | 28 | 0 | Clean merge. |
| `tests/lifecycle/test-power-cycle.py`, `tests/throughput/test-perf-fixes.py`, `tests/throughput/test-recovery-phase1.py` | 37 | 39 | 30 | Reconcile stub struct fields (`mwx_softc` / `ieee80211com`) so both upstream and MT7902 assertions compile and pass without weakening any oracle. |

Plus additive MT7902 manifest updates required in M2:
- `tools/mt7902-build-retained.py`, `tests/mt7902/test-pci-match.py`, `tests/mt7902/test-firmware.py`: update expected upstream PCI IDs (add `0x792014c3`) and expected upstream firmware blobs (add MT7920 `mt7961_1a` pair), keeping MT7902 hashes pinned identically.
- `tests/mt7902/*` extractors: reconcile any stub/signature updates from `MtkMwx.cpp` (e.g., `sc_mcu_lock`, `MTK_AWDL_HAL`, new `mwx_softc` fields) without weakening any assertion.

---

## 5. Strategy Recommendation for M2: Strategy A (Audited Merge)

**Recommendation**: **Strategy A — Audited Merge of `b3f1a1d` into `port/mt7902-upstream-20261205`** (after tagging a local backup ref `mt7902-p5b-proposal-e-pass-4731337` at `4731337`).

**Why Strategy A is preferred over Strategy B here**:
1. Upstream preserved the entire repository directory layout; **108 of 125 upstream files merge with zero conflicts**, including the entire `bluetooth/` and `AWDL/LLW` subtrees.
2. Actual substantive C++ conflict resolution is concentrated in just **2 files** (`MtkMwx.cpp` and `AirportItlwmV2.cpp`), plus 7 straightforward header/plist/FW/WCL merges and 3 test-stub merges.
3. `4731337` is already pushed to `origin/port/mt7902-upstream-20261205`; Strategy A preserves linear pushed ancestry with **no force-push required**.

---

## 6. M3 (Bluetooth) & M4 (Continuity) Feasibility Preview

- **M3 — Bluetooth (`13D3:3596`)**:
  - `0x13D3:0x3596` is **not** in upstream `b3f1a1d`'s `bluetooth/AirportMtkBtFw/Info.plist` or `bluetooth/AirportMtkBtPatcher/MtkBtIds.hpp`.
  - `BtMtk.cpp` `switch (devId)` handles `0x7922` and `0x7961` only, and `bluetooth/AirportMtkBtFw/fw/` contains `MT7922_1_1`, `MT7961_1_2`, and `MT7961_1a_2` only.
  - Per Linux `btusb`/`btmtk` mainline support, MT7902 (`13D3:3596`) requires:
    1. Matching `0x13D3:0x3596` in `AirportMtkBtFw/Info.plist` and remapping to Apple BAM `13D3:3568` in `MtkBtIds.hpp` (gated cleanly without altering MT7921/MT7922/MT7920 IDs).
    2. Adding the `0x7902` device-ID case in `BtMtk.cpp` (confirming exact live `devId` / `fwVersion` / `fwFlavor` readback during M3).
    3. Sourcing, hash-pinning, and embedding `BT_RAM_CODE_MT7902_1_1_hdr.bin` (with provenance/license check) into `AirportMtkBtFw/FwBinary.cpp`.
    4. Building `AirportMtkBtFw.kext` (`BT1`) and `AirportMtkBtPatcher.kext` (`BT2`) via a new non-deleting retained build adapter.
- **M4 — Continuity (Tier 1 BLE+STA, then Tier 2 AWDL+LLW)**:
  - Upstream `b3f1a1d` already brings BLE Extended Advertising fixes, `BTCOEX_PROFILE` ioctls, `WF_RF_PIN_CTRL` 2.4 GHz antenna routing, Tahoe/Sequoia AWDL Strategy B, and `llw0` Continuity Camera.
  - Once **W1** (M2 Wi-Fi parity) and **B1** (M3 Bluetooth) pass, **M4a (C1)** tests BLE+STA Continuity with AWDL still safe-off, and **M4b (C2)** evaluates MT7902 AWDL/`llw0` behind an explicit opt-in boot-arg on `B4` (`WIFI_ONLY=0`).

---

## 7. Approval Requested to Proceed to M2

Approve:
1. Freezing target upstream `main` at **`b3f1a1d8ed1f973fe1634cdb21348868dbfb46ac`** (`v2.4.8+3`).
2. Executing **Strategy A (Audited Merge)** on `port/mt7902-upstream-20261205` (with local backup tag/ref at `4731337`), reconciling the 11 overlapping driver/firmware files + 6 upstream test files + MT7902 build/test manifests while keeping MT7902 AWDL gated off for M2 parity.
3. Running the full host test suite (`tools/mt7902-run-host-tests.sh` + upstream tests) and retained builds `B1–B4` (`tools/mt7902-run-b1-b3.sh --with-b4`) to prepare the **Gate W1** candidate (user controls EFI install & reboot).
