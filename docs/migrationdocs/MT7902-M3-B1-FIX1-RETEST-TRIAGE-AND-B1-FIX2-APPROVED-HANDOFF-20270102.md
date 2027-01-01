# MT7902 M3 B1-Fix-1 Re-Test Triage & Approved Increment B1-Fix-2 Handoff

- **Date**: 2027-01-02, Asia/Manila
- **Branch**: `port/mt7902-upstream-20261205`
- **Current `HEAD` (pushed to `origin/port/mt7902-upstream-20261205`)**: `6dae62b1fdf6c8e49f956fb148c0dc68f7bb8d73` (`6dae62b`)
- **Uncommitted Working Tree (Preserved Untouched — Do Not Commit/Push Until User Requests)**:
  - **M3 BT Deliverables 1–6**: `bluetooth/AirportMtkBtFw/*`, `bluetooth/AirportMtkBtPatcher/*`, `tools/mt7902-build-bt-retained.py`, `tools/mt7902-bt-efi-install.sh`, `tools/mt7902-bt-live-monitor.sh`, `tools/mt7902-bt-summarize-capture.py`, `tests/mt7902/test-bt-mt7902.py`, `tests/diagnostics/test-mt7902-bt-*.py`
  - **Increment B1-Fix-1 (implemented, host-verified, hardware-verified PASS)**: `SimpleMtkWlan/hal_mwx/MtkMwx.cpp`, `tests/mt7902/iface-mac-checks.cpp`, `tests/mt7902/iface-mac-hardware.hpp`, `tests/mt7902/iface-mac-host.hpp`, `tests/mt7902/test-iface-mac.py`, `tests/mt7902/scan-lifecycle-checks.cpp`, `tests/mt7902/syspm-checks.cpp`
  - **Pre-existing untouched working-tree files**: `tests/throughput/test-rx-raw-ring.cpp`, `tests/throughput/test-rx-raw-ring`, `tests/lifecycle/test-firmware-semaphore`, `docs/migrationdocs/MT7902-M2-GATE-W1-PASS-AND-M3-BT-APPROVED-HANDOFF-20270101.md`, `docs/migrationdocs/MT7902-M3-BT-HOST-PASS-AND-GATE-B1-HANDOFF-20270101.md`, `docs/migrationdocs/MT7902-M3-GATE-B1-TRIAGE-AND-FIX-PROPOSAL-HANDOFF-20270101.md`, `docs/migrationdocs/MT7902-M3-B1-FIX1-BUILT-AND-GATE-B1-RETEST-HANDOFF-20270102.md`
- **Active Tested Boot EFI Kexts (macOS Tahoe `26.5.2` / `25F84`, boot-args `mtk_cc=PH bt_pcie_srs=1 bt-transport-override=0`)**:
  - `AirportMtkWlan.kext` (**B1-Fix-1**, `2.4.8` Tahoe B1 Release `WIFI_ONLY=1`), UUID **`93268CDA-FB05-3A4A-97EB-E1332F71E607`**
    - Retained bundle: `/Volumes/Storage/DevShit/mt7902-b1-fix1-builds/b1-fix1-20270102-01/B1/AirportMtkWlan.kext`
  - `AirportMtkBtFw.kext` (`2.4.8`), UUID **`B14BF806-1F28-33E1-9090-2F8B3F10D7D7`**
  - `AirportMtkBtPatcher.kext` (`2.4.8`), UUID **`C1F38AF1-1C50-317E-B8CD-6CEAB7FD3309`**
- **Rollback Kexts & Backups (Preserved Intact)**:
  - Pre-B1-Fix-1 Wi-Fi EFI backup (`FAD51C5D-3FF0-3C53-ACF9-0906959D4514`): `/Users/rog/Desktop/mt7902-efi-backups/20270102-001949`
  - Known-good Proposal E Wi-Fi rollback (`2.4.2`): UUID **`CDBC5F15-D55B-3469-B44C-B2F00526A156`**
- **Prior Handoff**: [MT7902-M3-B1-FIX1-BUILT-AND-GATE-B1-RETEST-HANDOFF-20270102.md](MT7902-M3-B1-FIX1-BUILT-AND-GATE-B1-RETEST-HANDOFF-20270102.md)
- **Status**: **Gate B1 PARTIAL / HOLD — B1-Fix-1 Hardware-Verified PASS; Increment B1-Fix-2 Explicitly APPROVED by User — Ready to Implement, Host-Test & Build Retained Kexts**

---

## 1. Gate B1 Re-Test Evidence & Verdict Summary

Reviewed captures (both had `DIGEST.md` generated; drilled into compact primary logs only):
- **Wi-Fi Capture**: `/Users/rog/Desktop/mt7902-monitor-20270102-005312` (`00:53:13 → 01:02:07`, 80 polls, `AirportMtkWlan 93268CDA`)
- **BT Capture**: `/Users/rog/Desktop/mt7902-bt-monitor-20270102-005304` (`00:53:06 → 01:02:07`, 67 polls)

| Criterion | Status | Evidence |
|---|---|---|
| **B1-Fix-1A** (`sc_nswq` deadlock / `sc_mac_repair` lockout) | **PASS** | `full reset 1` (`t=214.127 → 221.432s`) and `full reset 2` (`t=697.323 → 698.469s`) both finished with `full reset done rv=0`. **Zero** 6.000 s `sc_nswq` deadlocks, **zero** `sc_mac_repair` lockouts, **zero** `0xe00002d8` errors. All 3 manual Wi-Fi OFF/ON toggles (`361s`, `550s`, `691s`) recovered cleanly. |
| **B1-Fix-1B** (MT7902 TX-stall recovery / FLR escalation) | **PASS** | `TX STALL` (`t=212.126s`) → `full reset 1` (`t=214.127s`) recovered automatically (`firmware loaded and ready` at `220.525s`, `DriverAvailable ready=1` at `221.432s`) despite 2 MCU timeouts (`cmd 20002/20003`) during `stop`. |
| **Bluetooth Classic + BLE + A2DP** | **PASS** | `BT_RAM_CODE_MT7902_1_1_hdr.bin` (`HCI Revision: 2621, LMP Subrevision: 2508`), BAM remapped (`0x13D3:0x3568 SRS_7922`), `btdRestarts=0`, `JBL Xtreme` A2DP streamed continuously for ~8.5 min (only 1 non-blocking `Failed to read BT clock` at `01:01:37.724` during Wi-Fi toggle/reset). |
| **5 GHz Wi-Fi (`Oks`, ch 149, VHT80) + A2DP** | **PARTIAL** | **RF/TX stability PASS:** joined 6× in `314–1243 ms`, pushed **10,000+ packets** (`+6506 rx / +3054 tx` in 6 s at VHT80 MCS9) with **zero TX stalls and zero MCU timeouts**. All disconnects before `01:01:02` (`00:55:07`, `00:56:05`, `00:57:15`, `00:58:44`, `00:59:52`, `01:00:41`) were user/UI-initiated `BEGIN REQ [ASSOC]` switches to `DYWIFI` (or manual Wi-Fi toggle). One AP-initiated `Deauth reason 3` (`t=658.173s`) exposed **Bug B2-A** below. |
| **2.4 GHz Wi-Fi (`DYWIFI`, ch 11) + A2DP** | **FAIL (HW/FW PTA limit)** | Ran stall-free before A2DP (`t=63.8..211.5s`, `5.6 ms` ping, `5000+` pkts). Hit the 476-entry PLE `TX STALL` **0.53 s** after `setBTCOEX_PROFILE_ACTIVE: 02` (`211.596 → 212.126s`), and **0/13** `DYWIFI` AUTH attempts succeeded during continuous A2DP playback (RSSI swung `2..48`, scan `beacon_scan` dropped to `0..2`). Confirmed hardware/closed-FW 1×1 single-antenna (`antenna_mask=0x1`, `chip_cap=0x3` → no `WF_RF_PIN_CTRL`) PTA limitation matching upstream Linux `mt76`/`mt7902` reports. |
| **Sleep/wake (≥2 cycles) & warm-reboot BT** | **NOT RUN** | Intentionally deferred by user until Wi-Fi connectivity/scanning is consistent. |

*(Non-BT note: `dd-wrt` `00:86:12:39:09:8b` ch 6 also failed AUTH at boot `t=29..49s` **before** BT was active even though `txwi acked` confirmed L2 ACKs — `airportd` had a stored `wpa3-transition` profile against a TKIP-only AP with Private MAC `72:fa:8b:fb:1d:cb`, causing repeated 10 s auto-join loops.)*

---

## 2. Verified Root Causes Found in This Capture

### Bug B2-A (P0 — Proven 3× in Capture): `ieee80211_recv_deauth()` Autonomous `S_RUN → S_AUTH` Race Under `AIRPORT_WCL`
In `mtk80211/openbsd/net80211/ieee80211_input.c:3040-3058`, `ieee80211_recv_deauth()` posts `IEEE80211_EVT_STA_DEAUTH` to WCL and then unconditionally executes OpenBSD's standalone `ieee80211_new_state(ic, IEEE80211_S_AUTH, DEAUTH)` when `ic->ic_state == IEEE80211_S_RUN` (and `ieee80211_recv_disassoc()` at lines `3120-3130` similarly jumps to `IEEE80211_S_ASSOC`). Under `AIRPORT_WCL`, macOS WCL already clears `portAuthorized`/`assocNotified`/`wclBssValid`, posts `AirportWCL::Deauth`, and owns teardown + re-join (`WCL.cpp:1207-1225`). This caused two verified failure modes:

1. **Voluntary leave race → 4.1–4.5 s broadcast AUTH storm + scan rejection (`t=589.687s` and `t=638.368s`):**
   - `leaveWCLNetwork("wcl-command")` (`WCL.cpp:902-953`) sends `DEAUTH` and queues async `4 → 1` (`S_SCAN`) on `sc_nswq`; `ic->ic_state` remains `S_RUN` for ~40–75 ms until `mwx_newstate_task` runs.
   - AP replies with `Deauth reason 7` (58 ms later at `589.687s`; 39 ms later at `638.368s`).
   - `ieee80211_recv_deauth()` sees `ic->ic_state == S_RUN`, emits a spurious `STA_DEAUTH`, and queues `S_AUTH` behind `4 → 1`.
   - `4 → 1` cleans `ic_bss` BSSID to `ff:ff:ff:ff:ff:ff`, then `1 → 2` runs `sta_update add=1 peer=ff:ff:ff:ff:ff:ff` and retries `AUTH` to broadcast for 4+ s.
   - While stuck in `S_AUTH`, `beginWCLScan()` (`WCL.cpp:379-380`) rejects **all** scan requests (`11` consecutive calls at `590.075..590.343s`) with `kIOReturnBusy`.
2. **Unsolicited AP deauth → 20 s ghost `S_RUN` + scan timeout (`t=658.173s → 678.218s`):**
   - `Oks` sent `Deauth reason 3` at `658.173s`. WCL called `leaveWCLNetwork()` and started a scan (`658.217s`, `seq=127`).
   - Simultaneously, `ieee80211_recv_deauth()`'s autonomous `S_AUTH` raced with `leaveWCLNetwork` and silently re-associated (`658.310s`, `state=4, assocNotified=0, firstBeacon=0, bssValid=0`).
   - macOS saw `no_assoc` while WCL's scan hung for **20 full seconds** until `finishWCLScan: status=0xe00002d6` (`678.218s`), and the subsequent `rejoin-preempt` (`678.247s`) failed AUTH.

### Bug B2-B (P1 — Proven at `t=697.323s`): MT7902 False-Positive `deaf RX` Full Reset on Directed/Short Scans Under BT A2DP
- `SCAN #130` (`t=694.763s`) received beacons normally (`bcn=2 prb=2 mdrdy=15`), proving RX was healthy.
- Two subsequent **directed single-SSID join scans** (`ssid_type=0x4` for `dd-wrt`) returned `SCAN #131` (`2 ch, bcn=0, mdrdy=1`) and `SCAN #132` (`41 ch, bcn=0, mdrdy=68`).
- `mwx_scan_check_rx_deaf()` (`SimpleMtkWlan/hal_mwx/MtkMwx.cpp:5167-5201`) accumulated both (`scans=2, channels=43, mdrdy=69`) and triggered **`full reset 2 (reason=3)`**, aborting the active join (`0xe00002d7`) and bouncing `DriverAvailable 0 → 1`.

---

## 3. Approved Implementation Spec — Increment B1-Fix-2

User explicitly approved Increment B1-Fix-2 (either shared `AIRPORT_WCL` for Fix 2A or MT7902-gated; recommended design below fixes the shared `AIRPORT_WCL` race cleanly with explicit MT7921/MT7922 + non-WCL `SimpleMtkWlan` parity verification, while keeping Fix 2B strictly MT7902-gated):

### Fix 2A: WCL Deauth/Disassoc State-Machine Hardening + Broadcast Peer Guard
1. **`mtk80211/openbsd/net80211/ieee80211_var.h` / `AirportMtkWlan/WCL/WCL.cpp` / `mtk80211/openbsd/net80211/ieee80211_input.c`**:
   - Add a WCL leaving flag on `ieee80211com` (e.g., `bool ic_wcl_leaving;`, set in `leaveWCLNetwork()` when leaving from `ic_state > IEEE80211_S_SCAN`, cleared in `mwx_newstate_task` on reaching `<= IEEE80211_S_SCAN` / `mwx_init_hw` / `beginWCLJoin` when starting a new join — verify exact lifecycle and `WCL.cpp` init/stop resets!).
   - In `ieee80211_recv_deauth()` (`ieee80211_input.c:3020-3065`):
     - Under `#ifdef AIRPORT_WCL`:
       - If `ic->ic_opmode == IEEE80211_M_STA` and `ic->ic_wcl_leaving`: ignore the late AP deauth (count `is_rx_deauth++` if desired, log it, do **not** emit `IEEE80211_EVT_STA_DEAUTH` and do **not** call `ieee80211_new_state()`).
       - Otherwise, on unsolicited `DEAUTH` in `IEEE80211_M_STA`: emit `IEEE80211_EVT_STA_DEAUTH` as today, and if `!(roamscan || stay_auth)` transition cleanly to `IEEE80211_S_SCAN` (idle — note `mwx_scan()` already enters `ic_wcl_scan_idle` without launching an unsolicited HW scan when `!ic_wcl_scan_requested && !ic_wcl_join_requested`) or `IEEE80211_S_INIT`, **never** autonomously to `IEEE80211_S_AUTH` behind WCL's back!
     - Also check `ieee80211_recv_disassoc()` (`ieee80211_input.c:3090-3135`) under `#ifdef AIRPORT_WCL`: when `ic_wcl_leaving` is set, ignore late AP disassoc; and when unsolicited disassoc arrives in `S_RUN`, inspect whether transitioning to `S_ASSOC` without WCL causes the same ghost-session race or should notify/drop cleanly.
     - Keep non-`AIRPORT_WCL` (`SimpleMtkWlan`) behavior **100% unchanged**.
2. **`SimpleMtkWlan/hal_mwx/MtkMwx.cpp` (`mwx_newstate_task`, `case IEEE80211_S_AUTH`, lines `2727-2750`)**:
   - Defense-in-depth guard: before calling `mt7921_set_channel()` / `mt7921_mac_sta_update()`, verify `ic->ic_bss != NULL` and `ic->ic_bss->ni_bssid` is neither broadcast (`ff:ff:ff:ff:ff:ff`) nor all-zero (`00:00:00:00:00:00`) (nor multicast). If invalid, log clearly and abort `S_AUTH` cleanly (reset to `S_INIT` / fail `rv = EINVAL`) so the driver can never wedge in `S_AUTH` against a broadcast peer.

### Fix 2B: MT7902 Chip-Gated `mwx_scan_check_rx_deaf()` Hardening
1. **`SimpleMtkWlan/hal_mwx/MtkMwx.cpp`** (`mt7921_mcu_hw_scan`, `mt7921_mcu_scan_event`, `mwx_scan_check_rx_deaf`):
   - Track whether the in-flight HW scan was a wildcard scan (e.g., `sc->sc_scan_was_wildcard = (n_ssids == 0);` set in `mt7921_mcu_hw_scan()`).
   - Strictly inside `if (sc->sc_hwtype == MWX_HW_MT7902)` in `mwx_scan_check_rx_deaf()`:
     - Do not accumulate deaf-RX state for non-wildcard (directed `ssid_type=0x4`) join probes or short scans (`complete_ch < 8`).
     - Require `sc->sc_rx_deaf_scans >= 3` (with `sc->sc_rx_deaf_channels >= 24 && sc->sc_rx_deaf_mdrdy >= 64`) before escalating to `mwx_request_fullreset(..., MWX_FULLRESET_DEAF_RX)`.
   - Keep **MT7921/MT7922** path (`sc_hwtype != MWX_HW_MT7902`) **100% identical** to upstream (`scans >= 2 && channels >= 16 && mdrdy >= 64`), preserving `tests/throughput/test-recovery-phase1.py` without weakening any existing assertion.

### Regression Tests (Additive Only)
- Add host tests in `tests/mt7902/` covering:
  1. WCL voluntary leave (`leaveWCLNetwork` → `ic_wcl_leaving = true`) + late `Deauth reason 7`: no spurious `STA_DEAUTH`, no `S_AUTH` transition, no broadcast peer `sta_update`, `beginWCLScan()` stays unblocked; clearing `ic_wcl_leaving` on leave completion.
  2. Unsolicited AP `Deauth reason 3` in `S_RUN` under `AIRPORT_WCL`: emits `STA_DEAUTH`, transitions cleanly to idle `S_SCAN` (no autonomous `S_AUTH` ghost re-assoc); verify non-WCL (`SimpleMtkWlan`) still transitions `S_RUN → S_AUTH` unchanged.
  3. `mwx_newstate_task` `S_AUTH` guard rejecting `ff:ff:ff:ff:ff:ff` and `00:00:00:00:00:00` BSSIDs across MT7902/MT7921/MT7922.
  4. `mwx_scan_check_rx_deaf` MT7902 vs MT7921/MT7922 parity: MT7902 ignores directed (`ssid_type=0x4`) and short (`<8 ch`) scans and requires 3 wildcard scans; MT7921/MT7922 preserves upstream 2-scan trigger.

---

## 4. Next-Session Execution Checklist

1. **Read this handoff first** (`docs/migrationdocs/MT7902-M3-B1-FIX1-RETEST-TRIAGE-AND-B1-FIX2-APPROVED-HANDOFF-20270102.md`) and inspect the exact target lines in `mtk80211/openbsd/net80211/ieee80211_input.c`, `mtk80211/openbsd/net80211/ieee80211_var.h`, `AirportMtkWlan/WCL/WCL.cpp`, `SimpleMtkWlan/hal_mwx/MtkMwx.cpp`, and `tests/throughput/test-recovery-phase1.py` before editing.
2. **Implement Increment B1-Fix-2** (Fix 2A + Fix 2B + additive regression tests), keeping MT7921/MT7922 and non-WCL `SimpleMtkWlan` parity intact.
3. **Run host verification suites (non-deleting, fresh output root, e.g. `/Volumes/Storage/DevShit/mt7902-b1-fix2-tests/b1-fix2-host-20270102-01`):**
   - `tools/mt7902-run-host-tests.sh --source /Volumes/Storage/DevShit/AirportMtkWlan --out-root <FRESH_OUT_ROOT> --run-id <RUN_ID>`
   - `python3 tests/throughput/test-recovery-phase1.py`
   - `tests/lifecycle/test-power-cycle.py`, `test-queue.py`, `test-detach.py`, `test-firmware-semaphore.py`
   - `tests/mt7902/test-bt-mt7902.py`, `tests/bluetooth/test-*.py`, `tests/diagnostics/test-mt7902-bt-*.py`
4. **Build retained Wi-Fi kexts (`B1` Tahoe Release `WIFI_ONLY=1`, `B2` Sequoia Release, `B3` SimpleMtkWlan Release)** via `tools/mt7902-run-b1-b3.sh` into a fresh output directory (e.g., `/Volumes/Storage/DevShit/mt7902-b1-fix2-builds/b1-fix2-20270102-01`), keeping `93268CDA`, `FAD51C5D`, and `CDBC5F15` untouched as rollbacks.
5. **Write updated build & re-test handoff** and present the **user-controlled** EFI install command (`tools/mt7902-efi-install.sh`) and Gate B1 Re-Test #2 protocol:
   - Keep `BT1` (`B14BF806`) and `BT2` (`C1F38AF1`) untouched.
   - Recommend forgetting mismatched `dd-wrt` profile during test so auto-join doesn't burn 10 s loops.
   - Test **5 GHz (`Oks`) + JBL Xtreme A2DP continuous soak** (confirm zero drops, zero broadcast AUTH storms, clean scanning & network switching) + verify 2.4 GHz (`DYWIFI`) joins cleanly when BT A2DP is paused/disconnected.
   - Once connectivity is confirmed solid, run **≥2 sleep/wake cycles** and a **macOS → macOS warm reboot** BT firmware check (`2621/2508`).
6. **Do NOT commit, push, or touch Boot EFI** until explicitly requested by the user.
