# MT7902 M3 Bluetooth (`0x13D3:0x3596`) Host PASS & Gate B1 Hardware Handoff

- **Date**: 2027-01-01, Asia/Manila
- **Branch**: `port/mt7902-upstream-20261205`
- **Current `HEAD` (pushed to `origin/port/mt7902-upstream-20261205`)**: `6dae62b1fdf6c8e49f956fb148c0dc68f7bb8d73` (`6dae62b`)
- **Uncommitted M3 Work (Do Not Commit/Push Until User Requests)**: Deliverables 1–6 + BT EFI Installer + Continuous BT Live Monitor/Summarizer + all host tests (zero Wi-Fi driver source files modified).
- **Backup Tag**: `mt7902-p5b-proposal-e-pass-4731337` → `4731337191dadf5063251853b9b68ecbd55dc9f5`
- **Retained Upstream Ref**: `refs/remotes/review-upstream/main-20270101` → `b3f1a1d8ed1f973fe1634cdb21348868dbfb46ac` (`v2.4.8` + 3 commits)
- **Validated Boot EFI Wi-Fi Kext (Keep Untouched)**: `AirportMtkWlan.kext` Tahoe B1 Release (`WIFI_ONLY=1`, `2.4.8`), UUID **`FAD51C5D-3FF0-3C53-ACF9-0906959D4514`**, boot-args `mtk_cc=PH`
- **Known-Good Wi-Fi Rollback Kext**: Proposal E `AirportMtkWlan.kext` (`2.4.2`), UUID **`CDBC5F15-D55B-3469-B44C-B2F00526A156`**
- **Status**: **M3 HOST & BUILD PASS** — ready for user-controlled **Gate B1** hardware validation.
- **Parent Plan & Prior Handoff**:
  - [MT7902-UPSTREAM-MAIN-BT-CONTINUITY-IMPLEMENTATION-PLAN-20270101.md](MT7902-UPSTREAM-MAIN-BT-CONTINUITY-IMPLEMENTATION-PLAN-20270101.md)
  - [MT7902-M2-GATE-W1-PASS-AND-M3-BT-APPROVED-HANDOFF-20270101.md](MT7902-M2-GATE-W1-PASS-AND-M3-BT-APPROVED-HANDOFF-20270101.md)

---

## 1. M3 Implementation Summary & Pinned Artifacts

### Firmware Provenance & Parity
- **File**: `bluetooth/AirportMtkBtFw/fw/BT_RAM_CODE_MT7902_1_1_hdr.bin`
- **Upstream Source**: `linux-firmware` `main` (`mediatek/BT_RAM_CODE_MT7902_1_1_hdr.bin`), `WHENCE` entry `Driver: mt7902 - MediaTek MT7902 bluetooth chipset`, Version `20250826211444`, Licence `Redistributable (LICENCE.mediatek / SPDX: LicenseRef-LICENCE.mediatek)`.
- **Raw Size / SHA-256**: `509,320` B — `4f53b5e02fbd933172e18caf952bda410a877eaad00561781528cb4aff58dc38`
- **Header & Sections**: `datetime = "20250826211444"`, `platform = "ALPS"`, `hwver = 0x008a`, `swver = 0x008a`, `magic = 0xffffffff`, `section_num = 3` (`sec[0]` `0x15440` B @ `0x900000`, `sec[1]` `0x66fc0` B @ `0x917800`, `sec[2]` metadata `dlsize = 0x0`).
- **Embedded Array (`bluetooth/AirportMtkBtFw/FwBinary.cpp`)**: `BT_RAM_CODE_MT7902_1_1_hdr_bin` (`zlib(9)` = `509,349` B, `fwNumber = 4`). All 3 existing upstream blobs remain byte-for-byte unchanged:
  - `BT_RAM_CODE_MT7922_1_1_hdr.bin`: `515,478` B — `da48eb99e63b13f7630f5e3bfb542e4faf7a6c17a9671116ff0d67089ae70fee`
  - `BT_RAM_CODE_MT7961_1_2_hdr.bin`: `532,910` B — `5eaa24adfccaac37daffec8c591e31e7b4a4860e4d6baf6a62d5aae3bfa4f853`
  - `BT_RAM_CODE_MT7961_1a_2_hdr.bin`: `494,321` B — `42b9acd8b18835c7e06b5288f1d80638ba8cb0206319187be4b8fbac615c9dd1`

### Driver, Builder & Diagnostic Tooling Surface (Uncommitted in Working Tree)

| Group | File(s) | Purpose |
|---|---|---|
| **BT1 Firmware & Driver** | `bluetooth/AirportMtkBtFw/fw/BT_RAM_CODE_MT7902_1_1_hdr.bin`, `FwBinary.cpp`, `Info.plist`, `BtMtk.h`, `BtMtk.cpp` | Canonical MT7902 BT firmware (`fwNumber = 4`), explicit `AirportMtkBtFw_MT7902_13d3_3596` (`5075:13718`) personality (all 51 upstream personalities preserved), `FIRMWARE_MT7902`, `case 0x7902:` in `setupUsb()`, explicit `path=7902-connac2-usb` ConnAC2 USB UHW reset sequence in `subsystemReset()` matching upstream Linux `btmtk_usb_subsys_reset()`. |
| **BT2 Patcher** | `bluetooth/AirportMtkBtPatcher/MtkBtIds.hpp`, `AirportMtkBtPatcher.cpp` | Dedicated `kNonBamMt7902Ids[] = {{ 0x13D3, 0x3596 }}` table + `isNonBamMt7902()`, `shouldRemapBamUsbId(..., bool allowMt7902 = true)` remapping to BAM `SRS_7922` (`0x13D3:0x3568`), diagnostic opt-out `-mtkbtno7902srs` (`gSkipMt7902Srs`). All MT7921/MT7922/MT7920 IDs, native-BAM exclusions, and Tahoe `bluetoothd` patches (3b/3c/3d) untouched. |
| **Retained Builder** | `tools/mt7902-build-bt-retained.py` | Non-deleting retained builder for `BT1`/`BT2` (refuses pre-existing `--out-root/<run-id>`, verifies `bluetooth/build-bluetooth.sh` SHA-256, `plutil`, `file`, `lipo`, `otool`, `nm`, `dwarfdump --uuid`, and all 4 embedded BT blobs). Never runs `bluetooth/build-bluetooth.sh`. |
| **BT EFI Installer** | `tools/mt7902-bt-efi-install.sh`, `tests/diagnostics/test-mt7902-bt-efi-install.py` | Dry-run-by-default OpenCore EFI installer for `BT1`/`BT2` with Wi-Fi installer parity (Desktop full backups, lightweight config-only EFI backups, free-space guard, staged copy + rollback, Lilu ordering check, conflict disabling, Tahoe BAM SRS NVRAM/boot-args, `--restore`, `--uninstall`). |
| **BT Live Monitor** | `tools/mt7902-bt-live-monitor.sh`, `tools/mt7902-bt-summarize-capture.py`, `tests/diagnostics/test-mt7902-bt-monitor.py` | Continuous Ctrl-C-terminated Bluetooth monitor logging IORegistry paths/properties + ring-wrap `MtkBtFwLog`/`MtkBtPatcherLog` deltas, stack & daemon state (`bluetoothd` PID restarts, `SPBluetooth`, NVRAM, XHCI port, sleep/wake), and HCI wire protocol stream + opcode/WMT/PKLG decoding into `DIGEST.md`. |
| **MT7902 BT Host Suite** | `tests/mt7902/test-bt-mt7902.py` | Verifies `Info.plist`, `MtkBtIds.hpp` (ASan/UBSan), `AirportMtkBtPatcher.cpp`, production `BtMtk.cpp` (`0x7902` + `0x7922`/`0x7961` parity under ASan/UBSan), `FwBinary.cpp` decompression/structure/SHA-256, and 5 negative mutation checks. |

### Preserved Pre-Existing Working-Tree Items (Untouched — Do Not Delete)
- `M tests/throughput/test-rx-raw-ring.cpp`
- `?? tests/lifecycle/test-firmware-semaphore`
- `?? tests/throughput/test-rx-raw-ring`
- `?? docs/migrationdocs/MT7902-M2-GATE-W1-PASS-AND-M3-BT-APPROVED-HANDOFF-20270101.md`
- `?? docs/migrationdocs/MT7902-M3-BT-HOST-PASS-AND-GATE-B1-HANDOFF-20270101.md` (this handoff)

---

## 2. Retained `BT1` / `BT2` Build Artifacts & Host Verification Receipts

- **Build Run Directory**: `/Users/rog/.gemini/antigravity/brain/30f0a883-2407-4f26-8154-f9d8a814d9fb/scratch/m3-bt-builds/m3-bt-7902-v1`
- **Manifest**: `/Users/rog/.gemini/antigravity/brain/30f0a883-2407-4f26-8154-f9d8a814d9fb/scratch/m3-bt-builds/m3-bt-7902-v1/manifest.json` (`status = PASS`)

| Target | Bundle ID / Version | x86_64 UUID | Executable SHA-256 | Retained Bundle Path |
|---|---|---|---|---|
| **BT1** | `com.arxusion.AirportMtkBtFw` (`2.4.8`) | **`B14BF806-1F28-33E1-9090-2F8B3F10D7D7`** | `8cb8449dff6517bb7da7e1a640f7acb3492bb691b69c6b229e09cf441b51ae19` | `.../m3-bt-7902-v1/BT1/AirportMtkBtFw.kext` |
| **BT2** | `com.arxusion.AirportMtkBtPatcher` (`2.4.8`) | **`C1F38AF1-1C50-317E-B8CD-6CEAB7FD3309`** | `ba399c2dadf8964a41fed2331cd03c55fdb3ad9973f705cea8c7f993e0105a41` | `.../m3-bt-7902-v1/BT2/AirportMtkBtPatcher.kext` |

### Host Verification Summary (All PASS)
| Suite / Check | Result |
|---|---|
| 7 upstream `tests/bluetooth/*.py` suites (`test-patcher-ids`, `test-handoff`, `test-patcher-s3-wake`, `test-device-request`, `test-interrupt`, `test-shutdown`, `test-installer-conflicts`) | **7/7 PASS** (`live_tahoe_binary=True`) |
| `tests/mt7902/test-bt-mt7902.py` | **PASS** (`52` personalities, `4` FW blobs, `5/5` negative mutations `DETECTED`; receipt in `scratch/m3-bt-tests-v1/results.json`) |
| `tools/mt7902-build-bt-retained.py` non-overwrite refusal | **PASS** (`File exists` refused on existing `m3-bt-7902-v1`) |
| `tests/diagnostics/test-mt7902-bt-efi-install.py` | **10/10 PASS** (incl. `--no-nvram-bt` + explicit diag boot-arg regression test) |
| `tests/diagnostics/test-mt7902-bt-monitor.py` | **6/6 PASS** (incl. `0x13D3` webcam exclusion, child-interface dedup, `IOUSBHostDevice` `MtkBtFwLog` live polling, Tahoe BT boot-args) |
| Real `BT1`/`BT2` dry-run against synthetic EFI | **PASS** (verified both UUIDs + Tahoe config plan) |
| Real 3.5s live Tahoe capture with active stack + HCI `/usr/bin/log stream` | **PASS** (`exit=0` on `SIGINT`, zero predicate errors, detected live `0x13D3:0x3596`, `114`-line `DIGEST.md` in `scratch/bt-monitor-live-verify/`) |

---

## 3. Gate B1 Hardware Test Protocol (User-Controlled)

### Phase 0 — Install `BT1` & `BT2` to Boot EFI
1. **Dry-run preview first** (writes nothing to EFI):
   ```sh
   sudo ./tools/mt7902-bt-efi-install.sh --boot-efi --os tahoe \
     --bt-dir /Users/rog/.gemini/antigravity/brain/30f0a883-2407-4f26-8154-f9d8a814d9fb/scratch/m3-bt-builds/m3-bt-7902-v1
   ```
   Confirm the preview shows:
   - `BT1 UUID: B14BF806-1F28-33E1-9090-2F8B3F10D7D7`, `BT2 UUID: C1F38AF1-1C50-317E-B8CD-6CEAB7FD3309`
   - `AirportMtkBtPatcher.kext` then `AirportMtkBtFw.kext` inserted after `Lilu.kext`
   - `AirportMtkWlan.kext` untouched, `mtk_cc=PH` preserved, `bt_pcie_srs=1 bt-transport-override=0` appended, `bluetoothInternalControllerInfo` & `bluetoothExternalDongleFailed` added to NVRAM `Add` + `Delete`
2. **Apply to Boot EFI**:
   ```sh
   sudo ./tools/mt7902-bt-efi-install.sh --boot-efi --os tahoe \
     --bt-dir /Users/rog/.gemini/antigravity/brain/30f0a883-2407-4f26-8154-f9d8a814d9fb/scratch/m3-bt-builds/m3-bt-7902-v1 --apply
   ```
3. **Manual Reboot**:
   - Note the Desktop backup path printed by the installer (`~/Desktop/mt7902-bt-efi-backups/<timestamp>`).
   - If OpenCore `NVRAM -> Delete` did not already contain `boot-args`, run **Reset NVRAM** once in the OpenCore picker so `bt_pcie_srs=1 bt-transport-override=0` take effect.

### Phase 1 — Cold/First-Boot Bring-Up Verification
Run immediately after login:
```sh
./tools/bt-warm-diag.sh > ~/Desktop/gate-b1-warm-diag.txt
system_profiler SPBluetoothDataType > ~/Desktop/gate-b1-spbluetooth.txt
```
Confirm:
- `kmutil showloaded` lists `AirportMtkBtFw` (`B14BF806-...`), `AirportMtkBtPatcher` (`C1F38AF1-...`), and `AirportMtkWlan` (`FAD51C5D-...`).
- `MtkBtFwLog`: `MediaTek dev_id=0x7902`, `BT_RAM_CODE_MT7902_1_1_hdr.bin` loaded, `HCI handoff verified`, `MtkBtFwStatus = ok`, `FirmwareLoaded = Yes`.
- `MtkBtPatcherLog`: BAM remap `0x13d3:0x3596 -> 0x13d3:0x3568`.
- `SPBluetoothDataType`: `State: On`, real non-NULL/non-FF `Address` (BD_ADDR), `Chipset` / `Transport: USB`.

### Phase 2 — Continuous Monitor + Functional, Coexistence & Sleep/Wake Soak
Open **two terminals** so both Bluetooth and Wi-Fi telemetry are captured simultaneously:
- **Terminal 1 (Bluetooth live monitor)**:
  ```sh
  ./tools/mt7902-bt-live-monitor.sh
  ```
- **Terminal 2 (Wi-Fi live monitor)**:
  ```sh
  ./tools/mt7902-live-monitor.sh --bind-wifi
  ```
While both monitors are running, execute these 5 checks in order (wait ~15–20 s between steps so timestamps separate cleanly):
1. **BT Discovery (Classic + BLE)**: Open System Settings → Bluetooth; verify nearby BLE and Classic devices appear within 10–15 s.
2. **Pairing & Active Peripheral**: Pair and actively use at least one Classic audio device (A2DP playback for ≥2 min, check audio smoothness/no dropouts) and/or one BLE HID/peripheral (mouse/keyboard/phone).
3. **Concurrent Wi-Fi + BT Coexistence**: While BT audio/HID is actively streaming/connected, run sustained Wi-Fi traffic (e.g., download/upload or speed test for 1–2 min) while `mt7902-live-monitor.sh` pings `1.1.1.1`.
4. **Sleep/Wake Cycle #1 & #2 (≥2 consecutive cycles)**:
   - Put the Mac to sleep for ≥2–3 min → wake → wait ~30 s → verify both Wi-Fi (`en1` auto-rejoin) and BT (`State: On`, paired device reconnects or re-pairs cleanly without `bluetoothd` zombie/HCI `STATUS 1205`).
   - Repeat for a 2nd sleep/wake cycle (≥2–3 min sleep) → verify audio/HID + Wi-Fi pings recover again.
5. **Warm Reboot Check (optional but high-value)**: After stopping both monitors with `Ctrl-C`, do a warm restart and run `./tools/bt-warm-diag.sh > ~/Desktop/gate-b1-post-warm-reboot.txt` to confirm `systemWillShutdown()` leaves the MT7902 BT core clean for warm boot (zero 8× USB dead-loop).

Stop both monitors with `Ctrl-C` and keep the generated `~/Desktop/mt7902-bt-monitor-*` and `~/Desktop/mt7902-monitor-*` folders (each auto-generates `DIGEST.md`).

### Gate B1 Pass / Fail Criteria
| Criterion | PASS | FAIL / Stop & Triage |
|---|---|---|
| Controller init & BAM remap | `dev_id=0x7902`, `FirmwareLoaded=Yes`, `MtkBtFwStatus=ok`, `0x13d3:0x3596 -> 0x13d3:0x3568`, real BD_ADDR, `State: On` | `fail-*`, `reset-for-reenum` loop, NULL BD_ADDR, or `State: Off` |
| Discovery & pairing | Classic + BLE devices discovered; audio/HID connects and stays usable | Zero scan reports (capture with `-mtkbtextscan`), immediate disconnect, or silent A2DP |
| Concurrent Wi-Fi + BT | Smooth BT + steady Wi-Fi pings; `MTKWiFiMCUTimeouts=0`, `DMAStalls=0`, `RxDeafResets=0`, `oerr=0` | Wi-Fi MCU/DMA stall, high packet loss, or BT disconnect under Wi-Fi load |
| Sleep/wake (≥2 cycles) | Both Wi-Fi (`MTKSysPMFailures=0`, Attempt-1 resets) and BT recover cleanly across ≥2 wakes | `bluetoothd` zombie (`STATUS 1205`), dead USB port after wake, or Wi-Fi PM regression |

### Instant Rollback to Gate W1 Wi-Fi-Only State
```sh
# Option A: Restore pre-BT Desktop backup created by the installer
sudo ./tools/mt7902-bt-efi-install.sh --boot-efi --restore ~/Desktop/mt7902-bt-efi-backups/<timestamp> --apply

# Option B: Uninstall BT entries & Tahoe BT NVRAM keys directly (preserves Wi-Fi)
sudo ./tools/mt7902-bt-efi-install.sh --boot-efi --uninstall --remove-bt-nvram --apply
```

---

## 4. Next-Session Execution Checklist

1. Start fresh session by reading this handoff (`docs/migrationdocs/MT7902-M3-BT-HOST-PASS-AND-GATE-B1-HANDOFF-20270101.md`).
2. Read `DIGEST.md` first from the user's Gate B1 captures (`~/Desktop/mt7902-bt-monitor-*` and `~/Desktop/mt7902-monitor-*`), plus `gate-b1-warm-diag.txt` and `gate-b1-spbluetooth.txt` (do **not** read `raw/*` wholesale).
3. Render **Gate B1 verdict**:
   - **If Gate B1 PASS**:
     1. Wait for user request before splitting M3 into atomic commits and pushing (suggested split: (a) BT firmware + `BtFw` `0x7902` support, (b) `BtPatcher` chip-gated `0x13D3:0x3596` BAM remap + `-mtkbtno7902srs`, (c) `tests/mt7902/test-bt-mt7902.py`, (d) retained BT builder + BT EFI installer + BT live monitor/summarizer + diagnostics tests, (e) migration handoff docs).
     2. Proceed to **M4a / Gate C1** (BLE + Wi-Fi STA Continuity validation with AWDL still safe-off: Handoff, Universal Clipboard, AirDrop BLE discovery, Instant Hotspot signaling).
     3. After Gate C1 PASS, draft concrete opt-in boot-arg proposal for **M4b / Gate C2** (MT7902 AWDL / `llw0` Continuity on Tahoe `B4` `WIFI_ONLY=0`).
   - **If Gate B1 FAIL / partial**:
     - Triage exact failure phase from `DIGEST.md`, `live/mtkbtfwlog-delta.log`, `live/mtkbtpatcherlog-delta.log`, `live/bt-stack-events.log`, and `live/hci-wire-events.log`.
     - Diagnostic toggles already built in (user-controlled via `--no-7902-srs`, `--ext-scan-diag`, `--2m-phy`, `--fw-reset-off` in `tools/mt7902-bt-efi-install.sh`) before proposing any driver source fix.
