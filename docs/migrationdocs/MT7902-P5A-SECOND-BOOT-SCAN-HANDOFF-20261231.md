# MT7902 Phase 5a Second-Boot Handoff — Wi-Fi Power-On Verified & Scan Channel-Table Root Cause

- **Date**: 2026-12-31
- **Branch**: `port/mt7902-upstream-20261205`
- **Base `HEAD`**: `9ce5010131915d0b9b55ac91d6a3c00477629d13` (uncommitted Phase 4 + in-gate `systemPower()` fix and tests in working tree)
- **Previous handoff**: `docs/migrationdocs/MT7902-P5A-FIRST-BOOT-HANDOFF-20261231.md`
- **Hardware captures analyzed**:
  - `mtk7902rxpath=1`: `/Users/rog/Desktop/mt7902-monitor-20261231-131346`
  - `mtk7902rxpath=0`: `/Users/rog/Desktop/mt7902-monitor-20261231-132019`
- **Installed Boot EFI build**: `disk1s1` → `EFI/OC/Kexts/AirportMtkWlan.kext`, Tahoe B1 Release, UUID `B181F196-A4A5-33FE-BA89-AEBC6B21C06D`
- **Target chipset**: MediaTek MT7902 (`14c3:7902`, subsystem `1a3b:6040`), preserving MT7921/MT7922 parity

---

## 1. Executive Summary

1. **First-boot blocker (`MtkMwx::systemPower()` in-gate rejection) is fixed, verified, and confirmed working on real MT7902 hardware.**
   - Wi-Fi power-on toggle in macOS 26.5.2 (Tahoe, `25F84`) now succeeds cleanly (`APPLE80211_IOC_POWER` returns `0`, `isDriverAvailable` transitions `0 -> 1`), and full Phase 3 STA init (`mwx_init_hw` → `MAC_INIT_CTRL`, `SET_CHAN_DOMAIN`, `SET_RX_PATH`, `RATE_TXPOWER`, `UNI_ADD_DEV` + `WTBL` `wcid=19`, `SET_TX`, `SET_RX_FILTER`) completes with **zero errors** (`MTKWiFiFFFirstErrPhase=0`, `MTKWiFiFFLastPhase=3`, `MTKWiFiLastMCUCmd=0`).
2. **Real-hardware RF RX and hardware scanning work on BOTH `mtk7902rxpath=1` and `mtk7902rxpath=0`!**
   - Firmware completes hardware scans (`MCU_CE_CMD_START_HW_SCAN` → `scan done ... state=7 version=4`) and delivers real over-the-air beacons (`subtype=0x80`) and probe responses (`subtype=0x50`) with strong RSSI (down to `-33 dBm` on `rxpath=1` and `-31 dBm` on `rxpath=0`, `rx_fail=0`).
3. **Scanning and joining currently show zero networks due to one single, 100% proven root cause**:
   - Because Phase 4 P4-3 deferred `ieee80211_begin_scan(ifp)` in `mwx_init_hw()` on `MWX_HW_MT7902` without calling `ieee80211_setmode()`, **`ic->ic_chan_active` and `ic->ic_chan_scan` remain all-zero**.
   - As a direct result:
     1. **`ieee80211_recv_mgmt()` drops 100% of all received beacons and probe responses as `is_rx_badchan` (`input packets with invalid channel`)** (`16/16` → `26/26` on `rxpath=1`; `3/3` → `12/12` → `20/20` on `rxpath=0`), leaving `nodes_before=0` and `scanResultsCount=0`.
     2. **`APPLE80211_IOC_CHANNELS_INFO` (`copyWCLChannels`) fails on every call with `kIOReturnNotReady` (`-536870184` / `0xe00002d8`)** because zero bits are set in `ic->ic_chan_active`.
     3. **Every WCL scan after Scan #1 completes in 0 ms without issuing an MCU scan**, because `beginWCLScan()` → `ic_wcl_scan_idle` → `ieee80211_next_scan()` loops over an all-zero `ic->ic_chan_scan` and immediately calls `ieee80211_end_scan()` → `ieee80211_reset_scan()`.
4. **Status**: No driver-source edits have been made for the `ic_chan_active` bug yet. Section 5 contains the concrete, minimal, MT7902-gated fix proposal awaiting user approval.

---

## 2. Changes Completed & Verified in This Session

### 2.1 Implemented Fix: In-Gate `MtkMwx::systemPower()`

- **`SimpleMtkWlan/hal_mwx/MtkMwx.cpp:12950-12989`**:
  - Replaced blanket `if (loop->inGate()) return kIOReturnNotReady;` with `const bool heldGate = loop->inGate();` and `if (heldGate && !loop->onThread() && gate == NULL) return kIOReturnNotReady;`.
  - Preserved the immediate awake fast path (`!suspend && !sc_sys_suspended && !sc_suspended && !sc_syspm_recovery`), `onThread()` non-sleeping abandonment, and off-gate 600 × 10 ms polling loop.
  - Added the in-gate wait loop using `getMainCommandGate()->commandSleep(sc, deadline, THREAD_UNINT)` with a single 6000 ms absolute deadline and clean timeout abandonment via `mwx_syspm_collect_gated(NULL, sc, &doSuspend, NULL, NULL)`.
- **`tests/mt7902/syspm-host.hpp` & `tests/mt7902/syspm-checks.cpp`**:
  - Added 5 regression checks:
    1. `inGateSetPowerAwake(7902)` and `inGateSetPowerAwake(7922)`
    2. `inGateSetPowerSuspended(7902)` and `inGateSetPowerSuspended(7922)` (proves gate release during `commandSleep` and resilience against spurious wakeups on `sc`)
    3. `inGateSetPowerTimeoutAndNullGate()` (proves timeout abandonment with gate reacquisition and null-gate pre-submission rejection)

### 2.2 Pre-Boot Verification Results (All PASS)

| Gate | Retained Output | Result |
|---|---|---|
| MT7902 host tests (14 suites) | `/Users/rog/.gemini/antigravity/brain/be0f07ca-639c-4c73-8058-5cc8cdb1abd5/scratch/p5a-host-tests-1` | **14/14 PASS** |
| Upstream regression suite (29 suites) | `/Users/rog/.gemini/antigravity/brain/be0f07ca-639c-4c73-8058-5cc8cdb1abd5/scratch/p5a-upstream-tests-1` | **29/29 PASS** |
| Release kext matrix (B1–B4) | `/Users/rog/.gemini/antigravity/brain/be0f07ca-639c-4c73-8058-5cc8cdb1abd5/scratch/p5a-b1-b4-1` | **B1–B4 PASS** (`SOURCE PASS`) |

Build UUIDs from `p5a-b1-b4-1`:
- **B1** (Tahoe Wi-Fi-only `AirportMtkWlan.kext`): `B181F196-A4A5-33FE-BA89-AEBC6B21C06D` (**installed on `disk1s1`**)
- **B2** (Sequoia Wi-Fi-only): `3A834877-6B89-3D47-8321-DD4D4CF9C43A`
- **B3** (`SimpleMtkWlan`): `CE5C38B5-753D-3E97-A665-6C3963423345`
- **B4** (Tahoe Wi-Fi+AWDL): `B390940E-3CD2-34DC-A71B-AB6849BADE60`

Boot EFI install backup created at `/Users/rog/Desktop/mt7902-efi-backups/20261231-130756` (and `EFI/OC/_mt7902-backups/20261231-130756` on `disk1s1`).

---

## 3. Real-Hardware Boot #2 Comparison (`rxpath=1` vs `rxpath=0`)

| Observation | `mtk7902rxpath=1` (`131346`) | `mtk7902rxpath=0` (`132019`) |
|---|---|---|
| PCI / DMA / Firmware boot | OK (~88 ms, MAC `50:bb:b5:30:d0:d0`) | OK (~88 ms, MAC `50:bb:b5:30:d0:d0`) |
| `setPOWER(1)` / `isDriverAvailable` | `GOOD:0:0x0`, `isDriverAvailable=<1>` | `GOOD:0:0x0`, `isDriverAvailable=<1>` |
| Phase 3 `mwx_init_hw` | `RX path ok control=1`, `ff phase=3 rv=0` | `RX path disabled boot_arg=0`, `ff phase=3 rv=0` |
| First-fault / health counters | `FFFirstErrPhase=0`, `LastMCUCmd=0`, `MCUTimeouts=0`, `FullResets=0`, `RxDeafScans=0` | `FFFirstErrPhase=0`, `LastMCUCmd=0`, `MCUTimeouts=0`, `FullResets=0`, `RxDeafScans=0` |
| MAC randomization re-init | Clean (`IOMACAddress = <4ade1cfad6b9>`) | Clean (`IOMACAddress = <5210c5719afd>`) |
| Hardware scans executed (1 per Wi-Fi ON toggle) | Scan #1: 41 ch (14 2G + 27 5G) → 16 frames (`ch 2,3,4,6,8,11,12`, best `-33 dBm`)<br>Scan #2: 14 ch → 10 frames<br>Scan #3: 14 ch → 11 frames<br>Total `MTKWiFiRxNormalMCUPackets=37`, `rx_fail=0` | Scan #1: 1 ch → 3 frames (`ch 11`, `-63 dBm`)<br>Scan #2: 14 ch → 9 frames (`ch 1,4,6,10,11,12`, best `-31 dBm`)<br>Scan #3: 14 ch → 8 frames<br>Total `MTKWiFiRxNormalMCUPackets=20`, `rx_fail=0` |
| `net80211_ifstats` drops | `16` then `26 input packets with invalid channel`; `0 active scans started` | `3` then `12` then `20 input packets with invalid channel`; `0 active scans started` |
| `nodes_before` / `scanResultsCount` | `nodes_before=0`, `scanResultsCount=0` | `nodes_before=0`, `scanResultsCount=0` |
| `APPLE80211_IOC_CHANNELS_INFO` | `-536870184` (`0xe00002d8`, `kIOReturnNotReady`) on every call | `-536870184` (`0xe00002d8`, `kIOReturnNotReady`) |
| Subsequent WCL scans before toggle | ~20× `ieee80211_reset_scan` in 0 ms, zero MCU scan requests; `poll state=1 chan=255` | Repeated `ieee80211_reset_scan` in 0 ms, zero MCU scan requests; `poll state=1 chan=255` |

### Key Takeaway on `mtk7902rxpath`
- **Both `rxpath=1` and `rxpath=0` cleanly receive beacons and probe responses on real MT7902 hardware** (`rx_fail=0`).
- Once `ic_chan_active` is fixed, we can compare 2.4 GHz + 5 GHz scan coverage and throughput across `rxpath=1` vs `rxpath=0`.

---

## 4. Proven Root Cause: Empty `ic->ic_chan_active` / `ic->ic_chan_scan` on MT7902

### Exact Code Trace

1. **Attach order (`SimpleMtkWlan/hal_mwx/MtkMwx.cpp:4363`)**:
   - `mwx_attach()` calls `ieee80211_ifattach()` *before* `mwx_attach_hook()` → `mwx_preinit()` loads firmware and reads EEPROM/NIC capabilities (`2ghz=1 5ghz=2`).
   - Inside `ieee80211_ifattach()` (`mtk80211/openbsd/net80211/ieee80211.c:258`), `ieee80211_setmode()` runs while `ic->ic_channels[]` is still empty, leaving `ic->ic_chan_active` all-zero.
2. **Preinit (`SimpleMtkWlan/hal_mwx/MtkMwx.cpp:3974-3982`)**:
   - `mwx_preinit()` populates `ic->ic_channels[1..14]` and `ic->ic_channels[36..165]`, then calls `ieee80211_channel_init(ifp)`.
   - `ieee80211_channel_init()` (`mtk80211/openbsd/net80211/ieee80211.c:180-226`) populates `ic->ic_chan_avail` and `ic->ic_modecaps` **only** — it never populates `ic->ic_chan_active` or `ic->ic_chan_scan`. Only `ieee80211_setmode()` (`ieee80211.c:1182-1264`) populates `ic->ic_chan_active` and calls `ieee80211_reset_scan()` (which copies `ic_chan_active` → `ic_chan_scan`).
3. **MT7921/MT7922 vs MT7902 divergence in `mwx_init_hw()` (`SimpleMtkWlan/hal_mwx/MtkMwx.cpp:1613-1625`)**:
   - On **MT7921/MT7922**, `mwx_init_hw()` immediately calls `ieee80211_begin_scan(ifp)` (`ieee80211_node.c:870-916`), which resets `ic_curmode = IEEE80211_MODE_AUTO` (when `IFM_AUTO`) and calls **`ieee80211_setmode(ic, ic->ic_curmode)`**, populating `ic->ic_chan_active` and `ic->ic_chan_scan`.
   - On **MT7902**, Phase 4 P4-3 deferred `ieee80211_begin_scan(ifp)` under `#ifdef AIRPORT_WCL` without calling `ieee80211_setmode()`.
4. **Cascade of all observed failures**:
   - **Channel info IOCTL failure**: `AirportItlwmSkywalkInterface::copyWCLChannels()` (`AirportMtkWlan/WCL/WCL.cpp:1183-1201`), `getWCL_CHANNELS_INFO()` (`WCL.cpp:1149-1171`), and `getWCL_VALID_CHANNEL_COUNT()` (`WCL.cpp:1035-1044`) all filter by `isset(ic->ic_chan_active, i)`. With `ic_chan_active` empty, `copyWCLChannels()` returns `kIOReturnNotReady` (`-536870184`).
   - **100% beacon/probe-response drop**: When macOS issues Scan #1, `beginWCLScan()` (`WCL.cpp:355-363`) sees `ic_state == IEEE80211_S_INIT` and calls `ic->ic_newstate(ic, IEEE80211_S_SCAN, -1)` directly (never calling `ieee80211_begin_scan()` or `ieee80211_setmode()`). Inside `mwx_scan()` (`MtkMwx.cpp:2221`), `if (IFM_MODE(...) != IFM_AUTO) ieee80211_setmode(...)` is skipped because media mode is already `IFM_AUTO`. Firmware scans `ic->ic_channels[]` and delivers real frames, but `ieee80211_recv_mgmt()` (`mtk80211/openbsd/net80211/ieee80211_input.c:1915-1926`) checks `isclr(ic->ic_chan_active, chan)` (true for every channel) and drops every frame into `ic->ic_stats.is_rx_badchan++`.
   - **Subsequent WCL scans dead-loop in 0 ms**: After Scan #1 finishes (`ic_state == IEEE80211_S_SCAN`, `ic_wcl_scan_idle == true`), `beginWCLScan()` (`WCL.cpp:364-368`) calls `ieee80211_next_scan(&ic->ic_if)` (`ieee80211_node.c:923-953`). Because `ic->ic_chan_scan` is all-zero (copied from all-zero `ic->ic_chan_active`), the scan-channel loop finds zero set bits, wraps back to `ic->ic_bss->ni_chan`, and immediately calls `ieee80211_end_scan()` → `ieee80211_reset_scan()` → `ic_wcl_scan_idle = true` without ever calling `ieee80211_new_state(ic, IEEE80211_S_SCAN, -1)` or `mwx_scan()`.

---

## 5. Concrete Fix Proposal (Awaiting User Approval Before Source Edits)

### 5.1 Driver Changes (`SimpleMtkWlan/hal_mwx/MtkMwx.cpp`, Strictly MT7902-Gated)

1. **In `mwx_preinit()` (`SimpleMtkWlan/hal_mwx/MtkMwx.cpp:~3981`)**, right after `ieee80211_channel_init(ifp)` and the `-nohe` adjustment:
   ```cpp
   if (sc->sc_hwtype == MWX_HW_MT7902)
   	ieee80211_setmode(ic, (enum ieee80211_phymode)ic->ic_curmode);
   ```
   - Populates `ic->ic_chan_active`, `ic->ic_chan_scan`, and `ic->ic_ibss_chan` as soon as firmware capabilities populate `ic->ic_channels[]` (matching `ieee80211_ifattach()`'s post-`ieee80211_channel_init` invariant and fixing `APPLE80211_IOC_CHANNELS_INFO` / `getWCL_VALID_CHANNEL_COUNT` immediately).
2. **In `mwx_init_hw()` (`SimpleMtkWlan/hal_mwx/MtkMwx.cpp:~1613-1623`)**, inside the `#ifdef AIRPORT_WCL` MT7902 deferred-scan block:
   ```cpp
   #ifdef AIRPORT_WCL
   	if (sc->sc_hwtype == MWX_HW_MT7902 &&
   	    !ic->ic_wcl_scan_requested && !ic->ic_wcl_join_requested) {
   		if (ic->ic_media.ifm_cur != NULL &&
   		    IFM_MODE(ic->ic_media.ifm_cur->ifm_media) == IFM_AUTO)
   			ic->ic_curmode = IEEE80211_MODE_AUTO;
   		ieee80211_setmode(ic, (enum ieee80211_phymode)ic->ic_curmode);
   		ic->ic_scan_count = 0;
   		ic->ic_wcl_scan_idle = true;
   		MWX_DEV_LOG(sc,
   		    "init deferred initial scan on MT7902 until WCL request (state=%d flags=0x%x)\n",
   		    ic->ic_state, ifp->if_flags);
   		return 0;
   	}
   #endif
   ```
   - Mirrors the mode/channel reset half of `ieee80211_begin_scan(ifp)` without triggering an unsolicited scan, ensuring `ic_chan_active` and `ic_chan_scan` are restored to `IEEE80211_MODE_AUTO` across enable/disable cycles and post-association re-inits.
3. **MT7921/MT7922 parity**: Zero shared-path changes; both calls are gated to `sc->sc_hwtype == MWX_HW_MT7902`.

### 5.2 Tests & Harness Stub Updates

- **`tests/mt7902/scan-lifecycle-checks.cpp` & `tests/mt7902/test-scan-lifecycle.py`**:
  - Track `ieee80211_setmode` calls and last requested mode in the stub (currently a no-op at `scan-lifecycle-checks.cpp:285`).
  - Add checks + mutation controls verifying:
    1. `mwx_preinit()` invokes `ieee80211_setmode()` on `MWX_HW_MT7902` and does **not** alter `MWX_HW_MT7922` / `MWX_HW_MT7921`.
    2. Deferred `mwx_init_hw()` under `AIRPORT_WCL` resets `ic_curmode` to `IEEE80211_MODE_AUTO` when `IFM_AUTO`, calls `ieee80211_setmode()`, and zeroes `ic_scan_count` on `MWX_HW_MT7902` while leaving `MWX_HW_MT7922` on the `ieee80211_begin_scan()` path.
- **Other harnesses that extract `mwx_preinit` / `mwx_init_hw` (check for stub compile compatibility)**:
  - `tests/mt7902/iface-mac-host.hpp` / `iface-mac-hardware.hpp` (`test-iface-mac.py` extracts both `mwx_preinit` and `mwx_init_hw` in WCL and non-WCL modes — will need `ieee80211_setmode`, `ic_curmode`, `ic_scan_count`, `ic_media`, `IFM_MODE`, `IFM_AUTO`, `IEEE80211_MODE_AUTO` stubs if absent).
  - `tests/lifecycle/test-power-cycle.py` (extracts `mwx_init_hw` with `#define AIRPORT_WCL 1` — check same stubs).
  - `tests/mt7902/init-sequence-checks.cpp` (extracts `mwx_init_hw` without `AIRPORT_WCL` — unaffected by `#ifdef AIRPORT_WCL` block).

---

## 6. Secondary Observations to Monitor in Capture #3 (Not Fixing Yet)

1. **5 GHz scan results**: In Capture #1 Scan #1 (`channels=41 2g=14 5g=27`, `18.937s → 20.765s`), the first ~1.2 s scanned 27 5 GHz channels with 0 frames logged, and the last ~0.6 s scanned 14 2.4 GHz channels with 16 frames logged; Scan #2 and Scan #3 only scanned `2g=14 5g=0` (likely influenced by `APPLE80211_IOC_CHANNELS_INFO` failing). Re-evaluate 5 GHz visibility after the `ic_chan_active` fix before changing any dwell/channel-domain parameters.
2. **`mwx0: unhandled interrupt 08000000`** (`HOST_TX_DONE_INT_STS17` during patch download): Non-blocking; tracked as low-priority cleanup after Wi-Fi association + data path work.

---

## 7. Next-Session Execution & Hardware Re-Test Runbook

1. **Obtain user approval** for Section 5 (`mwx_preinit` + deferred `mwx_init_hw` `ieee80211_setmode` fix).
2. **Implement Section 5** and update host test harnesses + mutation controls.
3. **Run full verification matrix**:
   - `tools/mt7902-run-host-tests.sh` → expect **14/14 PASS**
   - `tools/mt7902-test-retained.py --baseline upstream` → expect **29/29 PASS**
   - `tools/mt7902-run-b1-b3.sh --with-b4` → expect **B1–B4 PASS**
4. **Install fresh Tahoe B1 kext to Boot EFI** (user-controlled / when requested):
   ```bash
   sudo tools/mt7902-efi-install.sh --boot-efi --os tahoe --rxpath 1 --kext <B1/AirportMtkWlan.kext> --apply
   ```
5. **User reboots and runs Capture #3**:
   ```bash
   tools/mt7902-live-monitor.sh --bind-wifi
   ```
   - Toggle Wi-Fi **ON**, observe SSID list populating in Control Center / System Settings, join a known network, verify IPv4/DHCP + `1.1.1.1` ping, and test both 2.4 GHz and 5 GHz if available.
6. **Expected milestones in Capture #3**:
   - `APPLE80211_IOC_CHANNELS_INFO` returns `GOOD:0:0x0`.
   - `is_rx_badchan` (`input packets with invalid channel`) drops to `0`, `nodes_before > 0`, and macOS reports `scanResultsCount > 0`.
   - Repeated scans issue fresh `MCU_CE_CMD_START_HW_SCAN` commands instead of 0 ms `ieee80211_reset_scan` loops.
   - Association progresses through `SCAN -> AUTH -> ASSOC -> RUN`, key install (`LINK_STATE_UP`), DHCP, and `1.1.1.1` ping.
