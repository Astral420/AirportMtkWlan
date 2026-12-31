# MT7902 Phase 5a Third-Boot Handoff — End-to-End Wi-Fi Verified, Warm-Reboot Boot Timeout, `SET_RX_PATH` Default & 5 GHz Plan

- **Date**: 2026-12-31
- **Branch**: `port/mt7902-upstream-20261205`
- **Base `HEAD`**: `9ce5010131915d0b9b55ac91d6a3c00477629d13` (uncommitted Phase 4 + `systemPower()` in-gate fix + `ieee80211_setmode()` channel-table fix and tests in working tree)
- **Previous handoff**: `docs/migrationdocs/MT7902-P5A-SECOND-BOOT-SCAN-HANDOFF-20261231.md`
- **Hardware captures analyzed**:
  - `mtk7902rxpath=1`: `/Users/rog/Desktop/mt7902-monitor-20261231-153532`
  - `mtk7902rxpath=0`: `/Users/rog/Desktop/mt7902-monitor-20261231-154405`
- **Installed Boot EFI build**: `disk1s1` → `EFI/OC/Kexts/AirportMtkWlan.kext`, Tahoe B1 Release, UUID `C70A21E2-30ED-3DE1-B6D9-689C2E790934`
- **Target chipset**: MediaTek MT7902 (`14c3:7902`, subsystem `1a3b:6040`), preserving MT7921/MT7922 parity

---

## 1. Executive Summary

1. **End-to-end MT7902 Wi-Fi is now working on real hardware (Tahoe `26.5.2` / `25F84`).**
   - The `ieee80211_setmode()` channel-table fix resolved all three Boot #2 scan blockers simultaneously:
     - `APPLE80211_IOC_CHANNELS_INFO` returns `GOOD:0:0x0` (`6/6`).
     - `is_rx_badchan` (`input packets with invalid channel`) dropped from 100% to **`0`**.
     - Repeated WCL hardware scans run cleanly (`45` scan requests / `40` completions).
   - Auto-join to home Wi-Fi (`DYWIFI`, 2.4 GHz ch 11, HT20, WPA2-CCMP) and manual join to a 2.4 GHz hotspot (`Oks`, ch 11, WPA2-CCMP) both completed full `SCAN -> AUTH -> ASSOC -> RUN -> 4-way handshake -> key install -> DHCP -> 1.1.1.1 ping` with RX/TX Block Ack (`win=64`, `amsdu=1`), HT MCS7 SGI/STBC/LDPC, and **zero driver/firmware errors** (`MCUTimeouts=0`, `FullResets=0`, `DMAStalls=0`, `RxDeafResets=0`, `RxFillFail=0`, `ierr=0`, `oerr=0`).
2. **Capture #2 (`mtk7902rxpath=0`, `154405`) failure was NOT caused by `rxpath=0`.**
   - `mwx_mt7902_start_rx_path()` (`mtk7902rxpath`) never ran because the adapter failed earlier during **Phase 2 boot firmware load** (`mwx_preinit()`): `MCU_CMD_PATCH_SEM_CONTROL` (`cmd 0x10`, `seq=1`) timed out after 3.1 s (`error=60`).
   - `mwx_init_hardware()` ran its recovery DMA/WFSYS reset and returned `EAGAIN` (`35`), but `mwx_preinit()` does not retry `EAGAIN`, leaving `fw_loaded=0` and causing `AirportItlwmSkywalkInterface::init()` to fail (`Skywalk interface init fail`, no `en1` created).
3. **Three structured next actions (Proposals A, B, C in Section 4) are ready for user approval:**
   - **Proposal A**: Default-enable `SET_RX_PATH` on MT7902 (matching Linux `mt76`), keeping `mtk7902rxpath=0` as an opt-out diagnostic override.
   - **Proposal B**: Add a bounded MT7902-gated retry in `mwx_preinit()` when `mwx_init_hardware()` returns `EAGAIN` (plus lightweight fault-register logging on patch-semaphore timeout) so warm-reboot ROM/MCU hiccups recover cleanly instead of dropping `en1`.
   - **Proposal C**: Evidence-first 5 GHz verification plan (in `153532`, all 8 5 GHz-only scans of 27 channels completed with `mdrdy_sum=0`; confirm whether a 5 GHz AP is in range before touching any 5 GHz code).
4. **Status**: No driver-source edits have been made for Section 4 yet. All proposals await user approval before modifying driver code.

---

## 2. Changes Completed & Verified in This Session

### 2.1 Implemented Fix: MT7902 Active Channel-Set Initialization (`ieee80211_setmode()`)

- **`SimpleMtkWlan/hal_mwx/MtkMwx.cpp:4003-4008`** (`mwx_preinit()`):
  - Placed strictly MT7902-gated `ieee80211_setmode(ic, (enum ieee80211_phymode)ic->ic_curmode)` right **after** `ieee80211_media_init(ifp)` (with an `ic_modecaps` fallback to `IEEE80211_MODE_AUTO` for `-nohe`).
  - Placement after `ieee80211_media_init(ifp)` guarantees the newly allocated `ic->ic_bss->ni_chan` from `ieee80211_node_lateattach()` is initialized via `ieee80211_reset_scan()` alongside `ic_chan_active`, `ic_chan_scan`, and `ic_ibss_chan`.
- **`SimpleMtkWlan/hal_mwx/MtkMwx.cpp:1613-1628`** (`mwx_init_hw()`):
  - Inside `#ifdef AIRPORT_WCL` `MWX_HW_MT7902` deferred-scan block: resets `ic_curmode = IEEE80211_MODE_AUTO` when `IFM_AUTO`, calls `ieee80211_setmode()`, and zeroes `ic_scan_count`.
  - Zero shared-path changes; MT7921/MT7922 behavior is completely untouched.
- **Test harnesses updated**:
  - `tests/mt7902/scan-lifecycle-checks.cpp` & `tests/mt7902/test-scan-lifecycle.py`: added `setmode` tracking, `media_init -> setmode` ordering check, `-nohe`/missing-modecap fallback check, deferred-init AUTO vs fixed-mode checks, MT7921/MT7922 non-interference checks, and 2 new mutation controls (`drop-preinit-setmode`, `drop-deferred-init-setmode`).
  - `tests/mt7902/iface-mac-host.hpp`, `tests/mt7902/iface-mac-hardware.hpp`, `tests/lifecycle/test-power-cycle.py`: added `enum ieee80211_phymode`, `ifmedia`, `ic_curmode`, `ic_scan_count`, and `ieee80211_setmode` stubs.

### 2.2 Pre-Boot Verification Results (All PASS)

| Gate | Retained Output | Result |
|---|---|---|
| MT7902 host tests (14 suites) | `/Users/rog/.gemini/antigravity/brain/6fda1164-9ae1-4dbf-88aa-ffb214fb28a3/scratch/p5a-host-tests-setmode-1/summary.txt` | **14/14 PASS** (8/8 scan-lifecycle mutation controls `DETECTED`) |
| Upstream regression suite (29 suites) | `/Users/rog/.gemini/antigravity/brain/6fda1164-9ae1-4dbf-88aa-ffb214fb28a3/scratch/p5a-upstream-tests-setmode-1` | **29/29 PASS** |
| Release kext matrix (B1–B4) | `/Users/rog/.gemini/antigravity/brain/6fda1164-9ae1-4dbf-88aa-ffb214fb28a3/scratch/p5a-b1-b4-setmode-1/summary.txt` | **B1–B4 PASS** (`SOURCE PASS`) |

Build UUIDs from `p5a-b1-b4-setmode-1`:
- **B1** (Tahoe Wi-Fi-only `AirportMtkWlan.kext`): `C70A21E2-30ED-3DE1-B6D9-689C2E790934` (**installed on `disk1s1`**)
- **B2** (Sequoia Wi-Fi-only): `B5407937-D811-3E8E-BFF7-9F9B98FE9187`
- **B3** (`SimpleMtkWlan`): `0AC1FD5F-6702-35CC-B94C-F27BB435748D`
- **B4** (Tahoe Wi-Fi+AWDL): `CAEB1CC4-FD25-3B61-A223-42EB67A6CE76`

Boot EFI backup created at `/Users/rog/Desktop/mt7902-efi-backups/20261231-142002` (and `EFI/OC/_mt7902-backups/20261231-142002` on `disk1s1`).

---

## 3. Real-Hardware Boot #3 Comparison (`153532` vs `154405`)

| Observation | `mtk7902rxpath=1` (`153532`) | `mtk7902rxpath=0` (`154405`) |
|---|---|---|
| Loaded Kext UUID | `C70A21E2-30ED-3DE1-B6D9-689C2E790934` | `C70A21E2-30ED-3DE1-B6D9-689C2E790934` |
| PCI / BAR / MSI / ASPM / WFSYS attach | OK (`0.333s -> 0.391s`) | OK (`0.331s -> 0.389s`) |
| Phase 2 `mwx_preinit()` firmware load | **OK** (`0.401s -> 0.551s`, MAC `50:bb:b5:30:d0:d0`, `2ghz=1 5ghz=2 6ghz=1 streams=1 antenna_mask=0x1`) | **FAIL** at `0.455s -> 3.560s`: `command 10 timeout (seq=1)` (`MCU_CMD_PATCH_SEM_CONTROL`, `error=60`) → recovery DMA reset → `preinit hardware init failed error=35` (`EAGAIN`) |
| Skywalk interface (`en1`) | Registered cleanly (`en1`) | **Absent** (`Skywalk interface init fail`, `fw_loaded=0`, no MAC from `GET_NIC_CAPAB`) |
| `APPLE80211_IOC_CHANNELS_INFO` | **`GOOD:0:0x0`** (`6/6`) | N/A (no interface) |
| `is_rx_badchan` drops | **`0`** | N/A |
| Hardware scans executed | `45` requests / `40` completions (`nodes_before=1..6`, 2.4 GHz beacons/probes OK; all 8 5 GHz scans returned `mdrdy_sum=0`) | N/A |
| Associations & 4-way handshakes | - `DYWIFI` (2.4 GHz ch 11, HT20, WPA2-CCMP + TKIP GTK): joined & re-joined cleanly (`192.168.100.221`)<br>- `Oks` (2.4 GHz ch 11 hotspot, WPA2-CCMP): joined cleanly (`192.168.235.54`)<br>- `dd-wrt` (2.4 GHz ch 6, TKIP-only pairwise): AP sent Deauth reason 14; driver cleanly left and re-joined `DYWIFI` | N/A |
| Data path / Block Ack / Ping | `7` RX BA + `8` TX BA agreements (`win=64`, `amsdu=1`), HT MCS7 SGI/STBC/LDPC, `rx_norm=428`, `rx_norm_mcu=1236`, `rx_fail=0`, `ierr=0`, `oerr=0`; `1.1.1.1` pings: **53/53** + **53/53** + **14/14** + **5/5** (`min 4.68 ms`, avg `40.90 ms`; remaining failures were `no_ipv4_address` during network switching / Wi-Fi OFF) | N/A |
| Health / first-fault counters | `FFFirstErrPhase=0`, `FFLastPhase=3`, `LastMCUCmd=0`, `MCUTimeouts=0`, `FullResets=0`, `DMAStalls=0`, `RxDeafResets=0` | `ff gen=2 phase=2 rv=35` (Phase 2 `preinit` `EAGAIN`) |

---

## 4. Concrete Proposals (Awaiting User Approval Before Source Edits)

### Proposal A — Default-Enable `SET_RX_PATH` on MT7902 (`mtk7902rxpath=0` Opt-Out)

#### Rationale
- On MT7921/MT7922, STA-mode `mwx_init_hw()` does not send `MCU_EXT_CMD_SET_RX_PATH` (disabled under `#if 0` at `MtkMwx.cpp:1433-1438`).
- On MT7902, `mwx_mt7902_start_rx_path()` (`MtkMwx.cpp:8872-8945`) implements Linux `mt76`'s unconditional `mt7921_mcu_set_chan_info(..., MCU_EXT_CMD_SET_RX_PATH)` at STA init, gated behind `mtk7902rxpath=1` only as a bring-up guard.
- Real-hardware testing (`131346` and `153532`) has now verified `SET_RX_PATH` (`RX path ok ... control=1`) through full scanning, WPA2 association, Block Ack, and sustained ping traffic with zero errors. Making it default-on removes the need for a mandatory boot-arg on MT7902 while preserving `mtk7902rxpath=0` as an explicit diagnostic opt-out.

#### Driver Change (`SimpleMtkWlan/hal_mwx/MtkMwx.cpp:8865-8908`, Strictly MT7902-Gated)
```cpp
/*
 * MT7902 startup SET_RX_PATH (Linux mt7921_mcu_set_chan_info for the primary
 * PHY at its initial 20 MHz channel).  Enabled by default on MT7902 STA; set
 * boot-arg mtk7902rxpath=0 to disable for diagnostics.  The reply is matched
 * strictly (sc_rx_path_strict, mwx_mcu_rx_event); a send, wait, validation or
 * firmware status failure is returned to the caller.
 */
...
	int enabled = 1, seq = 0, rv;
...
	if (sc->sc_hwtype != MWX_HW_MT7902 || ic->ic_opmode != IEEE80211_M_STA)
		return 0;
	PE_parse_boot_argn("mtk7902rxpath", &enabled, sizeof(enabled));
	if (enabled == 0) {
		MWX_DEV_LOG(sc, "RX path disabled boot_arg=%d\n", enabled);
		return 0;
	}
```
- **Semantics**:
  - `mtk7902rxpath` absent → **enabled** (default).
  - `mtk7902rxpath=1` (or any non-zero value) → **enabled**.
  - `mtk7902rxpath=0` → **disabled** (returns `0` without sending MCU command).
  - MT7921/MT7922 and monitor mode → **untouched no-op** (`return 0` before boot-arg parse).

#### Test & Tooling Updates
- **`tests/mt7902/init-bytes-checks.cpp:340-395`**:
  - Update the S6 selection matrix:
    - Boot-arg absent → **enabled** (sends 76-byte `0x4eed` command and waits strictly).
    - Boot-arg `=1` → **enabled**.
    - Boot-arg `=0` → **disabled** (nothing sent, `waitCalls == 0`).
    - Keep chip (`MWX_HW_MT7921`, `MWX_HW_MT7922`), mode (`IEEE80211_M_MONITOR`), 2 GHz / 5 GHz payload byte checks, error propagation, and invalid channel/stream mask rejection intact.
- **`tests/mt7902/test-init-bytes.py:84`**:
  - Update mutation control `rx-path-always-on` anchor from `"if (enabled != 1) {"` to `"if (enabled == 0) {"` so deleting the `mtk7902rxpath=0` opt-out is still caught.
- **`tools/mt7902-efi-install.sh:81`**:
  - Update help text for `--rxpath` to note that `SET_RX_PATH` is now enabled by default on MT7902 (`--rxpath 0` to disable, `--rxpath remove` to drop legacy boot-arg).

---

### Proposal B — Bounded Boot-Time `EAGAIN` Retry in `mwx_preinit()` (Warm-Reboot `patch semaphore` Recovery)

#### Root Cause Trace (`154405`)
1. On warm reboot (`154405`), `mwx_attach()` succeeded through PCIe ASPM disable, `mwx_ensure_drv_own()`, `mwx_wfsys_reset()`, MSI establish, and DMA allocation (`0.331s -> 0.399s`).
2. `mwx_attach_hook()` called `mwx_preinit()` → `mwx_init_hardware()`:
   - `mwx_dma_reset(sc, 1)` succeeded (`0.454s`).
   - `mt7921_mcu_init()` got driver-own (`0.454s`) and sent `MCU_CMD_PATCH_SEM_CONTROL` (`cmd 0x10`, `seq=1`) on `q_reg=0x000d43f0` (`0.455s`).
   - Zero MSI/RX events arrived for 3.1 s → `mwx0: command 10 timeout (seq=1)` → `patch semaphore acquire failed error=60` (`3.560s`).
3. `mwx_init_hardware()` jumped to `fail:` (`MtkMwx.cpp:7180-7189`), executed `mwx_dma_reset(sc, 1)` (which disables WFDMA, runs a full `mwx_wfsys_reset(sc)`, rebuilds all 6 DMA rings, re-enables WFDMA, and re-arms MCU/FWDL interrupts), and returned **`EAGAIN` (`35`)**.
4. **Bug**: `mwx_preinit()` (`MtkMwx.cpp:3889-3892`) immediately returned `EAGAIN` without retrying. `mwx_attach_hook()` finished with `sc_fw_loaded = 0` and all-zero `ic_myaddr`, causing `AirportItlwmSkywalkInterface::init()` (`AirportItlwmSkywalkInterface.cpp:357-360`) to fail (`Skywalk interface init fail`) and abort driver attach with no `en1`.

#### Driver Changes (`SimpleMtkWlan/hal_mwx/MtkMwx.cpp`, Strictly MT7902-Gated)

1. **Bounded retry in `mwx_preinit()` (`MtkMwx.cpp:~3889`)**:
   ```cpp
	for (int attempt = 0; ; attempt++) {
		rv = mwx_init_hardware(sc);
		if (rv == 0)
			break;
		if (sc->sc_hwtype != MWX_HW_MT7902 || rv != EAGAIN ||
		    attempt >= 1 || sc->sc_detaching) {
			MWX_DEV_LOG(sc, "preinit hardware init failed error=%d\n", rv);
			return rv;
		}
		MWX_DEV_LOG(sc,
		    "preinit hardware init returned EAGAIN on MT7902; re-establishing ownership and retrying (%d/1)\n",
		    attempt + 1);
		mwx_intr_publish(sc, 0);
		if (mwx_ensure_drv_own(sc, "preinit-retry") != 0)
			return EIO;
		mwx_set(sc, MT_MCU2HOST_SW_INT_ENA,
		    MT_MCU_CMD_WAKE_RX_PCIE | MT_MCU_CMD_STOP_DMA |
		    MT_MCU_CMD_STOP_DMA_FW_RELOAD);
		mwx_write(sc, MT_PCIE_MAC_INT_ENABLE, 0xff);
	}
   ```
   - **Safety guarantees**:
     - Strictly gated to `sc->sc_hwtype == MWX_HW_MT7902`: MT7921/MT7922 execute `mwx_init_hardware(sc)` once, unchanged.
     - Retries **only** on `rv == EAGAIN` (the exact return code `mwx_init_hardware()` emits after completing its recovery `mwx_dma_reset(sc, 1)` + `mwx_wfsys_reset(sc)`), never on fatal `EIO`/`ENXIO`/`EINVAL` or when `sc->sc_detaching` is set.
     - Strictly bounded to **1 retry** (2 attempts total; worst-case boot delay bounded to ~6.5 s).
     - Re-runs `mwx_ensure_drv_own(sc, "preinit-retry")` (which escalates `drv_pmctrl -> WFSYS reset -> PCIe FLR` if LPCTL wedged during warm reboot) and re-arms `MT_MCU2HOST_SW_INT_ENA` / `MT_PCIE_MAC_INT_ENABLE` before the second `mwx_init_hardware()` call.

2. **Lightweight fault-state log on MT7902 patch-semaphore failure (`MtkMwx.cpp:~7328`)**:
   ```cpp
	rv = mwx_mcu_patch_sem_ctrl(sc, 1);
	if (rv != 0) {
		if (sc->sc_hwtype == MWX_HW_MT7902) {
			MWX_DEV_LOG(sc,
			    "patch semaphore acquire failed error=%d sta=0x%08x ena=0x%08x lpctl=0x%08x misc=0x%08x\n",
			    rv, mwx_read(sc, MT_WFDMA0_HOST_INT_STA),
			    mwx_read(sc, MT_WFDMA0_HOST_INT_ENA),
			    mwx_read(sc, MT_CONN_ON_LPCTL),
			    mwx_read(sc, MT_CONN_ON_MISC));
		} else {
			MWX_DEV_LOG(sc, "patch semaphore acquire failed error=%d\n", rv);
		}
		goto fail;
	}
   ```
   - Zero extra traffic on the healthy path; only reads 4 status registers on the error path (and only when `sc->sc_memh` is valid during active firmware load) so any future warm-reboot timeout immediately reveals whether the IRQ bit was latched (missed MSI), `ena` was cleared, `lpctl` dropped driver-own, or `misc` showed stale `FW_N9_RDY`.

#### Test & Harness Updates
- **`tests/mt7902/scan-lifecycle-checks.cpp` & `tests/mt7902/test-scan-lifecycle.py`** (already extracts real `mwx_preinit()`):
  - Make `mwx_init_hardware()` stub scriptable (return sequence of error codes + call counter) and track `mwx_ensure_drv_own()` calls.
  - Add regression checks:
    1. `MWX_HW_MT7902`: `mwx_init_hardware` returns `{EAGAIN, 0}` → `mwx_preinit()` retries once (`initHwCalls == 2`, `ensureDrvOwnCalls == 1`) and returns `0` with `sc_fw_loaded == 1`.
    2. `MWX_HW_MT7902`: persistent `{EAGAIN, EAGAIN}` → stops after 1 retry (`initHwCalls == 2`) and returns `EAGAIN` with `sc_fw_loaded == 0`.
    3. `MWX_HW_MT7902`: non-`EAGAIN` error (`EIO`) or `sc_detaching == true` → no retry (`initHwCalls == 1`).
    4. `MWX_HW_MT7902`: `mwx_ensure_drv_own()` fails on retry → stops immediately (`initHwCalls == 1`) and returns `EIO`.
    5. `MWX_HW_MT7921` and `MWX_HW_MT7922`: `EAGAIN` does **not** retry (`initHwCalls == 1`, `ensureDrvOwnCalls == 0`) — preserves exact upstream behavior.
  - Add mutation control `drop-preinit-eagain-retry` in `tests/mt7902/test-scan-lifecycle.py`.
- **`tests/mt7902/iface-mac-hardware.hpp` & `tests/mt7902/test-firmware.py`**:
  - Verify stub compile compatibility (`test-firmware.py` extracts `mwx_load_firmware()` — check if `MT_WFDMA0_HOST_INT_STA`, `MT_WFDMA0_HOST_INT_ENA`, `MT_CONN_ON_LPCTL`, `MT_CONN_ON_MISC` are already defined in `test-firmware.py`; add stubs if missing).

---

### Proposal C — 5 GHz Scan Investigation & Verification Plan (Evidence-First)

#### Current Evidence from Capture #1 (`153532`)
- NIC capability reported by MT7902 firmware at attach (`00-startup/mtkdebuglog.txt:133`):
  ```text
  preinit capability 2ghz=1 5ghz=2 6ghz=1 streams=1 antenna_mask=0x1
  ```
- During `153532`, firmware executed 8 dedicated 5 GHz scans (`seq=5, 8, 10, 12, 14, 21, 25, 27`, `channels=27 2g=0 5g=27 primary=27 ext=0`), each dwelling ~3.36 s (~124 ms/ch) and completing with `complete_ch=27 state=7 version=4`, yet **every single one returned `beacon_scan=0 probe_sum=0 mdrdy_sum=0`**.
- Meanwhile, 2.4 GHz scans in the exact same session consistently returned `beacon_scan=8..14`, `mdrdy_sum=33..181`, and joined `DYWIFI` and `Oks` cleanly.

#### Step 1 — Controlled Hardware Verification (Before Any 5 GHz Code Changes)
On Capture #4, test with a **confirmed active 5 GHz AP or 5 GHz mobile hotspot** (non-DFS channel first, e.g., UNII-1 ch `36/40/44/48` or UNII-3 ch `149/153/157/161`) in close proximity:
1. Check whether the 5 GHz SSID appears in macOS Wi-Fi list and whether `scan done` logs `beacon_scan > 0` / `mdrdy_sum > 0`.
2. If visible: attempt join (WPA2/WPA3), check VHT/HE negotiation (`80 MHz`, `1SS`), Block Ack, and `1.1.1.1` ping.
3. Also record whether `mtk_cc=PH` vs `mtk_cc=US` changes 5 GHz visibility (note `153532` had `MTKWiFiCountry="PH"` via boot-arg override while nearby 2.4 GHz beacons advertised 11d `"GB"`).

#### Step 2 — Code Audit Checklist (Only If a Confirmed Nearby 5 GHz AP Still Yields `mdrdy_sum=0`)
If a known-good nearby 5 GHz AP still yields `mdrdy_sum=0` on MT7902, investigate these four specific driver paths against Linux `mt76` (`mt7921` / `mt7902`) in order:
1. **`mt7921_mcu_set_rate_txpower()` (`MtkMwx.cpp:8524-8570`)**:
   - Currently sends `MT_TX_PWR_BAND_6GHZ` because `sc->sc_capa.has_6ghz == 1`, while `mt7921_mcu_set_channel_domain()` sends `n_6ch = 0`. Check whether MT7902 firmware expects 6 GHz TX power or whether SKU/band power limits differ for 5 GHz on MT7902.
2. **`mt7921_mcu_set_channel_domain()` (`MtkMwx.cpp:8202-8290`)**:
   - Inspect `alpha2` (`"PH"` vs `"00"`/`"US"`), `bw_5g = 2`, `channel->hw_value`, and `channel->flags` (currently all `0`) against Linux `mt7921_mcu_set_chan_domain()` for MT7902.
3. **`mt7921_mcu_hw_scan()` (`MtkMwx.cpp:7901-8065`)**:
   - Check `chan->band = 2`, `channel_type = 4`, `scan_type`, `probe_req_num`, and `SCAN_FUNC_SPLIT_SCAN` on 5 GHz-only scans vs Linux `mt76_connac_mcu_hw_scan()`.
4. **`mwx_mt7902_start_rx_path()` (`MtkMwx.cpp:8872-8945`) & `mt7921_mcu_get_nic_capability()` (`MtkMwx.cpp:7768-7780`)**:
   - Verify `antenna_mask = 0x1` (`streams = 1`), `rx_streams`, and whether MT7902 has separate 2.4 GHz / 5 GHz antenna/RF-path bits or EEPROM calibration settings in Linux `mt76`.

---

## 5. Phase 5b Validation & Commit-Hygiene Roadmap

Once Proposals A & B are implemented and Capture #4 confirms 5 GHz + warm-reboot reliability:
1. **H1–H4 Hardware Reliability Validation (Phase 5b)**:
   - **H1 (Startup / Enumeration)**: Multiple consecutive warm reboots + ordinary cold boots confirming `en1` registers every time (and logging any `preinit` `EAGAIN` retry hit).
   - **H2 (Sustained Connected Traffic)**: >15 min (then 2 h) interface-bound traffic + leave/rejoin cycles across 2.4 GHz and 5 GHz.
   - **H3 (Sleep / Wake)**: System sleep/wake cycles verifying `MtkMwx::systemPower()`, `MTKSysPM*` counters, and post-wake scan/rejoin/ping.
   - **H4 (Natural Fault Capture)**: Keep `MTKWiFiFF*` first-fault properties intact; never trigger synthetic crashes.
2. **Atomic Commit Splitting (Only When User Requests Commit/Push)**:
   - Split current working tree cleanly into logical atomic commits by function before any requested push:
     1. Phase 4 scan lifecycle, WCL deferral, dwell/timeout, completion guards + `scan-lifecycle` tests
     2. WCL/LQM/AWDL MT7902 gating + `wcl-lqm-awdl` tests
     3. `MtkMwx::systemPower()` in-gate `commandSleep` fix + `syspm` tests
     4. MT7902 `mwx_preinit` / deferred `mwx_init_hw` `ieee80211_setmode()` + `SET_RX_PATH` default + `preinit` `EAGAIN` retry + tests
     5. Diagnostics, EFI installer, live monitor, and migration handoff docs (separate from driver commits)

---

## 6. Next-Session Execution Runbook

1. **Obtain user approval** for Proposal A (`SET_RX_PATH` default-on on MT7902) and Proposal B (`mwx_preinit` bounded `EAGAIN` retry + patch-sem timeout fault logging).
2. **Implement Proposals A & B** with strictly MT7902-gated changes and updated host tests + mutation controls.
3. **Run full verification matrix**:
   - `tools/mt7902-run-host-tests.sh` → expect **14/14 PASS**
   - `tools/mt7902-test-retained.py --baseline upstream` → expect **29/29 PASS**
   - `tools/mt7902-run-b1-b3.sh --with-b4` → expect **B1–B4 PASS** (`SOURCE PASS`)
4. **Install fresh Tahoe B1 kext to Boot EFI** (user-controlled / when requested; can now drop explicit `mtk7902rxpath=1` with `--rxpath remove` to verify default-on behavior):
   ```bash
   sudo tools/mt7902-efi-install.sh --boot-efi --os tahoe --rxpath remove --kext <B1/AirportMtkWlan.kext> --apply
   ```
5. **User reboots and runs Capture #4**:
   ```bash
   tools/mt7902-live-monitor.sh --bind-wifi
   ```
   - Verify `RX path ok ... control=1` fires automatically without `mtk7902rxpath=1` in boot-args.
   - Test with a confirmed 5 GHz AP/hotspot in range (Proposal C Step 1).
   - Perform 2–3 consecutive warm reboots to confirm `en1` enumerates reliably (and observe whether `preinit` `EAGAIN` retry triggers and recovers cleanly).
   - Optionally test a sleep/wake cycle (Phase 5b H3 preview).
