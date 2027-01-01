# MT7902 M3 B1-Fix-2 Implementation, Host Pass & Gate B1 Re-Test #2 Handoff

- **Date**: 2027-01-02, Asia/Manila
- **Branch**: `port/mt7902-upstream-20261205`
- **Current `HEAD` (pushed to `origin/port/mt7902-upstream-20261205`)**: `6dae62b1fdf6c8e49f956fb148c0dc68f7bb8d73` (`6dae62b`)
- **Prior Handoff**: [MT7902-M3-B1-FIX1-RETEST-TRIAGE-AND-B1-FIX2-APPROVED-HANDOFF-20270102.md](MT7902-M3-B1-FIX1-RETEST-TRIAGE-AND-B1-FIX2-APPROVED-HANDOFF-20270102.md)
- **Status**: **Increment B1-Fix-2 implemented, host-verified (all suites PASS), and retained `B1`/`B2`/`B3` Wi-Fi kexts built — Ready for user-controlled EFI install and Gate B1 Re-Test #2**

---

## 1. Retained Build Artifacts & Rollbacks (Boot EFI Untouched)

- **New B1-Fix-2 build run**: `/Volumes/Storage/DevShit/mt7902-b1-fix2-builds/b1-fix2-20270102-01` (`SOURCE PASS working tree unchanged by the builds`)
  - **B1** (`AirportMtkWlan`, Tahoe Release `WIFI_ONLY=1`): UUID **`2C0A5968-3002-3D33-9215-5DDA2BE91778`**
    - `/Volumes/Storage/DevShit/mt7902-b1-fix2-builds/b1-fix2-20270102-01/B1/AirportMtkWlan.kext`
  - **B2** (`AirportMtkWlan`, Sequoia Release `WIFI_ONLY=1`): UUID **`03733A89-A411-34C3-95FA-A44DEBAA6C6F`**
    - `/Volumes/Storage/DevShit/mt7902-b1-fix2-builds/b1-fix2-20270102-01/B2/AirportMtkWlan.kext`
  - **B3** (`SimpleMtkWlan`, Release): UUID **`EFF71B7D-0097-3079-BE23-A7A658EE935C`**
    - `/Volumes/Storage/DevShit/mt7902-b1-fix2-builds/b1-fix2-20270102-01/B3/SimpleMtkWlan.kext`
- **BT kexts (unchanged — leave untouched on Boot EFI)**:
  - `AirportMtkBtFw.kext` (`2.4.8`): UUID **`B14BF806-1F28-33E1-9090-2F8B3F10D7D7`**
  - `AirportMtkBtPatcher.kext` (`2.4.8`): UUID **`C1F38AF1-1C50-317E-B8CD-6CEAB7FD3309`**
- **Preserved Rollbacks**:
  - **B1-Fix-1** Wi-Fi (`93268CDA-FB05-3A4A-97EB-E1332F71E607`): `/Volumes/Storage/DevShit/mt7902-b1-fix1-builds/b1-fix1-20270102-01/B1/AirportMtkWlan.kext`
  - Pre-B1-Fix-1 EFI backup (`FAD51C5D-3FF0-3C53-ACF9-0906959D4514`): `/Users/rog/Desktop/mt7902-efi-backups/20270102-001949`
  - Known-good Proposal E Wi-Fi (`2.4.2`): UUID **`CDBC5F15-D55B-3469-B44C-B2F00526A156`**

---

## 2. Implemented Changes (Increment B1-Fix-2)

All changes preserve **MT7921/MT7922** and non-WCL **`SimpleMtkWlan`** behavior. No commits, pushes, deletions, or Boot EFI edits were performed. All pre-existing M3 BT, B1-Fix-1, and working-tree files remain preserved.

| Area | File(s) | Summary & Chip/Mode Scope |
|---|---|---|
| **Fix 2A** (`ic_wcl_leaving` & WCL deauth/disassoc race) | `mtk80211/openbsd/net80211/ieee80211_var.h`, `mtk80211/openbsd/net80211/ieee80211_input.c`, `AirportMtkWlan/WCL/WCL.cpp`, `SimpleMtkWlan/hal_mwx/MtkMwx.cpp` | Added `#ifdef AIRPORT_WCL` `ic_wcl_leaving` on `ieee80211com`. Set in `leaveWCLNetwork()` when `ic_state > IEEE80211_S_SCAN` (before sending `DEAUTH`); cleared on `stopWCL()`, `mwx_init_hw()`, `mwx_stop_gated()`, `startWCLJoin()` (only when `ic_state <= IEEE80211_S_SCAN`, so `rejoin-preempt` remains protected until `sc_nswq` completes), deferred `INIT -> SCAN`, and `mwx_newstate_task()` when `nstate <= IEEE80211_S_SCAN` or invalid `S_AUTH` abort. Under `#ifdef AIRPORT_WCL`, `ieee80211_recv_deauth()` and `ieee80211_recv_disassoc()` ignore late frames while `ic_wcl_leaving` (still incrementing RX counters), and on unsolicited deauth/disassoc emit `IEEE80211_EVT_STA_DEAUTH`, clear `ic_wcl_join_requested`, and transition to idle `IEEE80211_S_SCAN` instead of autonomous `S_AUTH`/`S_ASSOC` (`S_SCAN`/`S_INIT` deauth no longer forces `S_INIT`). Non-WCL `SimpleMtkWlan` paths are unchanged. |
| **Fix 2A** (`S_AUTH` invalid-BSSID guard) | `SimpleMtkWlan/hal_mwx/MtkMwx.cpp` | In `mwx_newstate_task()` `case IEEE80211_S_AUTH:`, rejects `ic_bss == NULL`, multicast/broadcast (`IEEE80211_IS_MULTICAST`), and all-zero (`etheranyaddr`) BSSIDs across MT7921/MT7922/MT7902 without calling `mt7921_set_channel()`, `mt7921_mac_sta_update()`, or `mwx_reset()`; logs and transitions cleanly to `IEEE80211_S_INIT`. |
| **Fix 2B** (MT7902 deaf-RX hardening) | `SimpleMtkWlan/hal_mwx/MtkMwx.cpp` | Added `sc_scan_was_wildcard` on `mwx_softc`, set to `(n_ssids == 0)` in `mt7921_mcu_hw_scan()`. Strictly inside `sc_hwtype == MWX_HW_MT7902` in `mwx_scan_check_rx_deaf()`, ignores directed (`!sc_scan_was_wildcard`) and short (`complete_ch < 8`) scans and requires `>= 3` wildcard scans, `>= 24` channels, and `>= 64` `mdrdy` before triggering `MWX_FULLRESET_DEAF_RX`. MT7921/MT7922 keep the upstream `>= 2` scans / `>= 16` ch / `>= 64` `mdrdy` trigger unchanged. |
| **Additive tests & stub updates** | `tests/mt7902/wcl-deauth-rxdeaf-checks.cpp`, `tests/mt7902/test-wcl-deauth-rxdeaf.py`, `tools/mt7902-run-host-tests.sh`, `tests/mt7902/newstate-checks.cpp`, `tests/mt7902/scan-lifecycle-checks.cpp`, `tests/mt7902/iface-mac-host.hpp`, `tests/lifecycle/test-power-cycle.py`, `tests/throughput/test-recovery-phase1.py`, `tests/scan/generate.rb` | Added real-body host tests + 6 mutation controls covering Fix 2A, Fix 2B, non-WCL parity, and MT7921/MT7922 parity; registered `test-wcl-deauth-rxdeaf` in `tools/mt7902-run-host-tests.sh`; added only the new struct/macro fields to existing test stubs without weakening any existing assertion. |

---

## 3. Host Verification Summary

- **`test-wcl-deauth-rxdeaf` (TDD RED → GREEN)**:
  - RED (before production edits): failed as expected (`44 failures, AIRPORT_WCL`; `20 failures, STANDALONE`; all 6 mutation controls `MISSED`).
  - GREEN (after edits): **0 failures (`AIRPORT_WCL`)**, **0 failures (`STANDALONE`)**, **6/6 mutation controls `DETECTED`**.
- **`tools/mt7902-run-host-tests.sh`**: **16/16 PASS**
  - Log dir: `/Users/rog/.gemini/antigravity/brain/e779b018-8a36-44e8-9f70-3035a5d4f28b/scratch/mt7902-b1-fix2-tests/b1-fix2-host-20270102-01`
  - All 16 suites passed (`test-pci-match`, `test-firmware`, `test-dma-routing`, `test-mcu-envelope`, `test-mcu-transport-schedules`, `test-syspm`, `test-wfsys-reset`, `test-init-hardware`, `test-iface-mac`, `test-link-publication`, `test-init-sequence`, `test-init-bytes`, `test-newstate`, `test-scan-lifecycle`, `test-wcl-deauth-rxdeaf`, `test-wcl-lqm-awdl`).
- **Recovery / Lifecycle / Scan suites**:
  - `tests/throughput/test-recovery-phase1.py`: **PASS** (upstream MT7921 path unchanged)
  - `tests/lifecycle/test-power-cycle.py`: **PASS**
  - `tests/lifecycle/test-queue.py`: **PASS**
  - `tests/lifecycle/test-detach.py`: **PASS**
  - `tests/lifecycle/test-firmware-semaphore.py`: **PASS**
  - `tests/scan/generate.rb` (compiled & run): **PASS** (128 poisoned-buffer/channel/background combinations + allocation/send failure paths)
- **Bluetooth & Diagnostics suites**:
  - `tests/mt7902/test-bt-mt7902.py`: **PASS** (`plist=52 personalities, fw_blobs=4, negatives=5 DETECTED`)
  - `tests/bluetooth/test-*.py` (all 7): **PASS**
    - `test-installer-conflicts.py` ran with `CLANG_MODULE_CACHE_PATH=/tmp/mtk-modcache` inside the sandbox.
  - `tests/diagnostics/test-mt7902-bt-efi-install.py`: **PASS**
  - `tests/diagnostics/test-mt7902-bt-monitor.py`: **PASS** (re-run outside sandbox due to `/bin/ps` check)

---

## 4. User-Controlled EFI Install (Wi-Fi Only; Keep BT1/BT2 Untouched)

`AirportMtkBtFw.kext` (`B14BF806`) and `AirportMtkBtPatcher.kext` (`C1F38AF1`) are unchanged. Keep existing boot-args (`mtk_cc=PH bt_pcie_srs=1 bt-transport-override=0`) untouched.

1. **Dry-run preview (writes nothing):**
   ```bash
   sudo ./tools/mt7902-efi-install.sh \
     --boot-efi \
     --os tahoe \
     --kext /Volumes/Storage/DevShit/mt7902-b1-fix2-builds/b1-fix2-20270102-01/B1/AirportMtkWlan.kext
   ```
2. **Apply to Boot EFI (backs up existing `93268CDA` + `config.plist` to `~/Desktop/mt7902-efi-backups/<timestamp>/`):**
   ```bash
   sudo ./tools/mt7902-efi-install.sh \
     --boot-efi \
     --os tahoe \
     --kext /Volumes/Storage/DevShit/mt7902-b1-fix2-builds/b1-fix2-20270102-01/B1/AirportMtkWlan.kext \
     --apply
   ```
3. **Reboot** (user-controlled) and verify loaded Wi-Fi UUID is **`2C0A5968-3002-3D33-9215-5DDA2BE91778`** (with BT UUIDs `B14BF806` and `C1F38AF1` unchanged).
4. **Rollback if needed:**
   ```bash
   sudo ./tools/mt7902-efi-install.sh --boot-efi --restore ~/Desktop/mt7902-efi-backups/<timestamp> --apply
   ```

---

## 5. Gate B1 Re-Test #2 Protocol

- **Setup:** Temporarily **forget the mismatched `dd-wrt` profile** (stored `wpa3-transition` vs. TKIP-only AP) so auto-join does not burn repeated 10 s loops during testing.
- **Captures:** Start both live monitors into fresh Desktop directories:
  - Wi-Fi: `tools/mt7902-live-monitor.sh`
  - BT: `tools/mt7902-bt-live-monitor.sh`
- **Checks to execute:**
  1. **5 GHz (`Oks`, ch 149, VHT80) + `JBL Xtreme` A2DP continuous soak:**
     - Confirm zero drops, zero broadcast `ff:ff:ff:ff:ff:ff` `AUTH` storms, zero `S_RUN -> S_AUTH` ghost re-associations, zero 20 s scan timeouts, and zero false-positive `deaf RX` full resets.
     - Perform repeated manual Wi-Fi OFF/ON toggles and UI network-switch/scan requests; confirm `beginWCLScan()` stays responsive.
  2. **2.4 GHz (`DYWIFI`, ch 11) with BT A2DP paused/disconnected:**
     - Confirm clean join and stable RX/TX without stalling. (Note: continuous 2.4 GHz + A2DP remains a known single-antenna HW/FW PTA limitation.)
  3. **Sleep/wake (≥2 cycles) & macOS → macOS warm reboot (once Wi-Fi is confirmed solid):**
     - Confirm Wi-Fi and BT recover cleanly after ≥2 sleep/wake cycles.
     - Confirm warm reboot preserves BT firmware `HCI Revision: 2621, LMP Subrevision: 2508` and Classic discovery.
