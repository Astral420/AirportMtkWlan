# MT7902 M3 Hardware Gate B1 PASS Handoff

- **Date**: 2027-01-02, Asia/Manila
- **Branch**: `port/mt7902-upstream-20261205`
- **Prior Handoff**: [MT7902-M3-B1-FIX2-BUILT-AND-GATE-B1-RETEST2-HANDOFF-20270102.md](MT7902-M3-B1-FIX2-BUILT-AND-GATE-B1-RETEST2-HANDOFF-20270102.md)
- **Verdict**: **M3 / Hardware Gate B1 FULL PASS**

---

## 1. Active Hardware-Verified Boot EFI Kexts & Rollbacks

- **Platform**: macOS Tahoe `26.5.2` (`25F84`)
- **Boot-args**: `mtk_cc=PH bt_pcie_srs=1 bt-transport-override=0`
- **Active Boot EFI Kexts**:
  - `AirportMtkWlan.kext` (B1-Fix-2, `2.4.8` Tahoe B1 Release `WIFI_ONLY=1`): UUID **`2C0A5968-3002-3D33-9215-5DDA2BE91778`**
    - `/Volumes/Storage/DevShit/mt7902-b1-fix2-builds/b1-fix2-20270102-01/B1/AirportMtkWlan.kext`
  - `AirportMtkBtFw.kext` (`2.4.8`): UUID **`B14BF806-1F28-33E1-9090-2F8B3F10D7D7`**
  - `AirportMtkBtPatcher.kext` (`2.4.8`): UUID **`C1F38AF1-1C50-317E-B8CD-6CEAB7FD3309`**
- **Retained B1-Fix-2 Sibling Builds**:
  - **B2** (`AirportMtkWlan`, Sequoia Release `WIFI_ONLY=1`): UUID **`03733A89-A411-34C3-95FA-A44DEBAA6C6F`**
  - **B3** (`SimpleMtkWlan`, Release): UUID **`EFF71B7D-0097-3079-BE23-A7A658EE935C`**
- **Preserved Rollbacks**:
  - **B1-Fix-1** Wi-Fi: UUID **`93268CDA-FB05-3A4A-97EB-E1332F71E607`**
  - Pre-B1-Fix-1 EFI backup (`FAD51C5D-3FF0-3C53-ACF9-0906959D4514`): `/Users/rog/Desktop/mt7902-efi-backups/20270102-001949`
  - Known-good Proposal E Wi-Fi (`2.4.2`): UUID **`CDBC5F15-D55B-3469-B44C-B2F00526A156`**

---

## 2. Verified Gate B1 Re-Test #2 Evidence

- **Wi-Fi Capture**: `/Users/rog/Desktop/mt7902-monitor-20270102-020414` (`02:04:15 -> 02:43:21`, 39 min, 118 polls, `96,122` RX / `112,770` TX pkts)
- **BT Capture**: `/Users/rog/Desktop/mt7902-bt-monitor-20270102-020423` (`02:04:25 -> 02:43:31`, 99 polls)

| Gate Check | Result | Evidence |
|---|---|---|
| **B1-Fix-2A** (`ic_wcl_leaving` / `S_AUTH` invalid-BSSID guard) | **PASS** | Fired 2x (`[683.822]` & `[959.080]`: `Deauth ignored while WCL leaving, reason 7`); zero `ff:ff:ff:ff:ff:ff` peers; zero `beginWCLScan` `kIOReturnBusy` (`cmd=0 rv!=0x0`); zero non-`0x0` `finishWCLScan` across 71+ scans. |
| **B1-Fix-2B** (MT7902 deaf-RX scan gating) | **PASS** | `MTKWiFiRxDeafResets = 0` across 72+ scans. |
| **B1-Fix-1A/1B** (`sc_resetting` deadlock / FLR escalation) | **PASS** | Zero `TX STALL`s; zero `sc_nswq` deadlocks/lockouts. Wake #3 (`[737.310]`) hit stale `misc=0x00000001` (`command 10 timeout`) and B1-Fix-1B PCIe FLR escalated cleanly (`FLR done vendor=0x14c3` -> `full reset done rv=0`, rejoined in 2.6 s). |
| **5 GHz (`Oks`) + A2DP** | **PASS** | 3 A2DP sessions (`224.9-266.7s`, `581.0-677.3s`, `923.3-955.4s`); manual Wi-Fi toggles responsive. |
| **2.4 GHz (`DYWIFI`) with A2DP paused** | **PASS** | `4.5-5.0 ms` RTT, clean joins. |
| **Sleep/Wake (4/4 cycles)** | **PASS** | `MTKSysPMSuspends=4`, `MTKSysPMResumes=4`, `MTKSysPMFwReloads=4`, `MTKSleepSuspendStatus=0`, `MTKWakeResumeStatus=0`. BT re-uploaded `BT_RAM_CODE_MT7902_1_1_hdr.bin` 4/4 times, `HCI handoff verified`, `BAM-REMAPPED 0x13D3:0x3568 SRS_7922`, `XHCI connect 1 -> 5`. |
| **macOS -> macOS Warm Reboot** | **PASS** | `SPBluetoothDataType` confirmed `50:BB:B5:30:D0:D1`, `State: On`, `Chipset: SRS_7922`, `Firmware Version: HCI Revision:2621, LMP Subrevision:2508`, `Transport: USB`, `Vendor ID: 0x004C (Apple)`, and `JBL Xtreme` (`FC:A8:9A:AB:C8:0A`, `HFP AVRCP A2DP ACL`) reconnected cleanly. |

---

## 3. Verdict & Next Planned Milestones

- **Verdict**: **M3 / Hardware Gate B1 FULL PASS**.
- **Next planned milestones**:
  1. **M4a** (Gate C1): BLE + Wi-Fi STA Continuity
  2. **M4b** (Gate C2): opt-in AWDL
  3. **M5**: planned post-M4 2.4 GHz + A2DP coexistence/scan hardening
