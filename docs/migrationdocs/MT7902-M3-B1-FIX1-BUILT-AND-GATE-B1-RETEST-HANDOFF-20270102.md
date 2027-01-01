# MT7902 M3 B1-Fix-1 Implementation, Host Pass & Gate B1 Re-Test Handoff

- **Date**: 2027-01-02, Asia/Manila
- **Branch**: `port/mt7902-upstream-20261205`
- **Current `HEAD` (pushed to `origin/port/mt7902-upstream-20261205`)**: `6dae62b1fdf6c8e49f956fb148c0dc68f7bb8d73` (`6dae62b`)
- **Uncommitted Working Tree (Preserved Untouched — Do Not Commit/Push Until User Requests)**:
  - **M3 BT Deliverables 1–6 (untouched in this session)**: `bluetooth/AirportMtkBtFw/*`, `bluetooth/AirportMtkBtPatcher/*`, `tools/mt7902-build-bt-retained.py`, `tools/mt7902-bt-efi-install.sh`, `tools/mt7902-bt-live-monitor.sh`, `tools/mt7902-bt-summarize-capture.py`, `tests/mt7902/test-bt-mt7902.py`, `tests/diagnostics/test-mt7902-bt-*.py`
  - **Increment B1-Fix-1 (implemented & host-verified in this session)**: `SimpleMtkWlan/hal_mwx/MtkMwx.cpp`, `tests/mt7902/iface-mac-checks.cpp`, `tests/mt7902/iface-mac-hardware.hpp`, `tests/mt7902/iface-mac-host.hpp`, `tests/mt7902/test-iface-mac.py`, `tests/mt7902/scan-lifecycle-checks.cpp`, `tests/mt7902/syspm-checks.cpp`
  - **Pre-existing untouched working-tree files**: `tests/throughput/test-rx-raw-ring.cpp`, `tests/throughput/test-rx-raw-ring`, `tests/lifecycle/test-firmware-semaphore`, `docs/migrationdocs/MT7902-M2-GATE-W1-PASS-AND-M3-BT-APPROVED-HANDOFF-20270101.md`, `docs/migrationdocs/MT7902-M3-BT-HOST-PASS-AND-GATE-B1-HANDOFF-20270101.md`, `docs/migrationdocs/MT7902-M3-GATE-B1-TRIAGE-AND-FIX-PROPOSAL-HANDOFF-20270101.md`
- **Active Tested Boot EFI Kexts (macOS Tahoe `26.5.2` / `25F84`, boot-args `mtk_cc=PH bt_pcie_srs=1 bt-transport-override=0`)**:
  - `AirportMtkWlan.kext` (**B1-Fix-1**, `2.4.8` Tahoe B1 Release `WIFI_ONLY=1`), UUID **`93268CDA-FB05-3A4A-97EB-E1332F71E607`**
    - Retained bundle: `/Volumes/Storage/DevShit/mt7902-b1-fix1-builds/b1-fix1-20270102-01/B1/AirportMtkWlan.kext`
  - `AirportMtkBtFw.kext` (`2.4.8`, unchanged), UUID **`B14BF806-1F28-33E1-9090-2F8B3F10D7D7`**
  - `AirportMtkBtPatcher.kext` (`2.4.8`, unchanged), UUID **`C1F38AF1-1C50-317E-B8CD-6CEAB7FD3309`**
- **Rollback Kexts & Backups (Preserved Intact)**:
  - Pre-B1-Fix-1 Wi-Fi EFI backup (`FAD51C5D-3FF0-3C53-ACF9-0906959D4514`): `/Users/rog/Desktop/mt7902-efi-backups/20270102-001949`
  - Known-good Proposal E Wi-Fi rollback (`2.4.2`): UUID **`CDBC5F15-D55B-3469-B44C-B2F00526A156`**
- **Prior Handoff**: [MT7902-M3-GATE-B1-TRIAGE-AND-FIX-PROPOSAL-HANDOFF-20270101.md](MT7902-M3-GATE-B1-TRIAGE-AND-FIX-PROPOSAL-HANDOFF-20270101.md)
- **Status**: **B1-Fix-1 implemented, host-verified, built (`B1`/`B2`/`B3`), installed to Boot EFI by user, and Gate B1 Re-Test captures collected — Ready for Re-Test Triage & Next Decision**

---

## 1. B1-Fix-2 Research Audit Summary (Zero Source Edits)

### Upstream Linux `openwrt/mt76` BT Coexistence / PTA Audit
Audited `openwrt/mt76` (`mt7921/mcu.c`, `mt7921/main.c`, `mt7921/init.c`, `mt7921/pci.c`, `mt792x_mac.c`, `mt792x_dma.c`, `mt76_connac_mcu.h`):
- **No missing host coex/PTA MCU commands:** `MT_NIC_CAP_COEX` and `BSS_INFO_RF_CH` are unused enum entries in `mt76_connac_mcu.h`. Neither `mt7921` nor `mt792x` issues any `COEX` or `PTA` MCU command; PTA arbitration is handled internally by MT7902 WM/BT firmware.
- **`WF_RF_PIN_CTRL` (`MCU_EXT_CMD 0xbd`):** Upstream strictly gates this on `MT792x_CHIP_CAP_WF_RF_PIN_CTRL_EVT_EN` (`0x8`), which is already mirrored verbatim in `SimpleMtkWlan/hal_mwx/MtkMwx.cpp:1549`. MT7902 reports `chip_cap=0x0000000000000003` (bit 3 unset).
- **MT7902 quirk parity confirmed:** Deep sleep disabled (`!is_mt7902`), `MT7902_TXQ_MCU_WM = 15`, `MT7902_RX_MCU_RING_SIZE = 512`, `wm2_complete_mask = 0`, and `MT_WFDMA0_*_EXT_CTRL` prefetch layout (`MtkMwx.cpp:7652-7667`) all match `openwrt/mt76`.

### `TX STALL` Descriptor & PLE Saturation Decoding (Trials 1 & 2)
Across all 3 prior stalls (Trial 1 `t=232.985s`, Trial 2 `t=163.111s` & `t=328.053s`):
- Stalled WFDMA0 TX ring 0 descriptor had `ctrl=0x40400000` (`MT_DMA_CTL_DMA_DONE=0`, `LAST_SEC0=1`, `SD_LEN0=64B`) pointing to a valid AC_BE 802.11 data TXWI (`txwi[0]=0x02000076..89`, AP WCID `1`/`4`).
- In-flight TXWIs already pulled into MT7902 hardware (`4096 - txwi_free - (txq_cpu - txq_dma)`) equaled **exactly 476** in all three stalls (`718-242=476`, `636-160=476`, `882-406=476`, `516-40=476`).
- **Conclusion:** WFDMA0 did not choke on a corrupt descriptor; single-chain (`antenna_mask=0x1`) 2.4 GHz BT Classic Inquiry / A2DP contention starved Wi-Fi TX until the 476-entry hardware PLE/HIF TX queue filled. No blind coex/watchdog tweak was made before observing B1-Fix-1 + 2.4 GHz vs. 5 GHz behavior.

---

## 2. Implemented Changes (Increment B1-Fix-1)

| File | Change | Chip Scope & Parity |
|---|---|---|
| `SimpleMtkWlan/hal_mwx/MtkMwx.cpp` | **Fix 1A (Eliminate `sc_nswq` self-deadlock / permanent `sc_mac_repair` lockout):**<br>- Removed premature `sc->sc_resetting = 0;` in `mwx_init_hw()` (line 1743).<br>- Moved `sc->sc_resetting = 0;` in `mwx_fullreset()` to immediately **after** `mwx_init(ifp)` returns (line 5266), matching `mwx_reset_task()` (lines 5353, 5376).<br>- Synchronous `setHardwareAddress()` re-entry from `IEEE80211_EVT_DRIVER_READY` → `ResetInterface(1)` now receives `kIOReturnBusy` instead of deadlocking `sc_nswq` for 6 s and latching `sc_mac_repair = true`. | Shared-path bugfix (MT7921/MT7922/MT7902). Verified across all 3 chipsets. |
| `SimpleMtkWlan/hal_mwx/MtkMwx.cpp` | **Fix 1B (MT7902 TX-stall recovery & `mwx_preinit` FLR escalation):**<br>- In `mwx_preinit()` (lines 4410–4420, inside `if (sc->sc_hwtype == MWX_HW_MT7902)`): on `EAGAIN` retry with stale `MT_CONN_ON_MISC & MT_TOP_MISC2_FW_N9_RDY` (matches Trial 2's `misc=0x00000001`), escalate to `mwx_dma_disable(sc, 1)` + `mwx_pci_flr(sc, sc->sc_tag)` before `mwx_ensure_drv_own("preinit-retry")`.<br>- In `MtkMwx::debugPoll()` (lines 17416–17425): on `sc->sc_hwtype == MWX_HW_MT7902`, route `DMA stall detected` through `mwx_request_fullreset(sc, "TX/MCU DMA stall", MWX_FULLRESET_DMA_DISABLED)` with fallback to `sc_hard_reset = 1; mwx_reset(sc);`. | Strictly chip-gated to `MWX_HW_MT7902`. MT7921/MT7922 paths untouched. |
| `tests/mt7902/iface-mac-checks.cpp`, `tests/mt7902/test-iface-mac.py`, `tests/mt7902/iface-mac-host.hpp`, `tests/mt7902/iface-mac-hardware.hpp` | Added `resetDriverReadyReentrantMacChangeNoDeadlock()` testing both `mwx_reset_task()` and `mwx_fullreset()` with synchronous `DRIVER_READY` → `setHardwareAddress()` re-entry + error-path `sc_resetting` cleanup across MT7902/MT7921/MT7922 (both `AIRPORT_WCL` and standalone builds). | Additive; zero weakening of existing tests. |
| `tests/mt7902/scan-lifecycle-checks.cpp` | Added MT7902 `mwx_preinit()` `EAGAIN` + stale `misc=0x00000001` FLR escalation test, clean/inaccessible `misc` no-FLR tests, and MT7921/MT7922 parity checks (zero FLR). | Additive; zero weakening of existing tests. |
| `tests/mt7902/syspm-checks.cpp` | Added check verifying `mwx_fullreset()` holds `sc_resetting == 1` during `mwx_init()` and clears it to `0` after return across MT7902/MT7921/MT7922. | Additive; zero weakening of existing tests. |

---

## 3. Host Verification & Retained Build Evidence

### Host Test Suites
- **`tools/mt7902-run-host-tests.sh`**: **15/15 PASS**
  - Run dir: `/Volumes/Storage/DevShit/mt7902-b1-fix1-tests/b1-fix1-host-20270102-01`
  - Confirmed PASS on new checks in `test-iface-mac`, `test-scan-lifecycle`, `test-syspm`, plus all remaining 12 MT7902 suites.
- **Lifecycle suites**: `test-power-cycle.py` **PASS**, `test-queue.py` **PASS**, `test-detach.py` **PASS**, `test-firmware-semaphore.py` **PASS**.
  - *(Note: `test-detach-drain.py` timed out on a pre-existing upstream `taskq_quiesce` stub mismatch in `MtkMwx::detach()`; unrelated to B1-Fix-1.)*
- **Bluetooth & Diagnostics suites**: `tests/mt7902/test-bt-mt7902.py` **PASS**, all 7 `tests/bluetooth/test-*.py` **PASS**, `tests/diagnostics/test-mt7902-bt-efi-install.py` **PASS**, `tests/diagnostics/test-mt7902-bt-monitor.py` **PASS**.

### Retained Wi-Fi Builds (`tools/mt7902-run-b1-b3.sh`)
- **Run dir**: `/Volumes/Storage/DevShit/mt7902-b1-fix1-builds/b1-fix1-20270102-01` (`SOURCE PASS working tree unchanged by the builds`)
- **B1** (`AirportMtkWlan`, Tahoe Release `WIFI_ONLY=1`): **PASS**, UUID **`93268CDA-FB05-3A4A-97EB-E1332F71E607`**
- **B2** (`AirportMtkWlan`, Sequoia Release `WIFI_ONLY=1`): **PASS**, UUID **`D948293C-FC11-317E-9DB7-88E2BEAC5BB6`**
- **B3** (`SimpleMtkWlan`, Release): **PASS**, UUID **`DCC0A2AD-1C99-359F-BEB6-F91E781ECB01`**

---

## 4. Pending Gate B1 Re-Test Captures on Disk (To Analyze Next Session)

New hardware captures already collected on Desktop after installing B1-Fix-1 (`93268CDA`):
1. **BT Capture**: `/Users/rog/Desktop/mt7902-bt-monitor-20270102-005304`
   - `DIGEST.md` **already generated** (`45 KB`). Read `DIGEST.md` first.
2. **Wi-Fi Capture**: `/Users/rog/Desktop/mt7902-monitor-20270102-005312`
   - `DIGEST.md` **not yet generated** (as of `01:02`). Generate first before inspecting:
     ```bash
     python3 tools/mt7902-summarize-capture.py /Users/rog/Desktop/mt7902-monitor-20270102-005312 --write-events
     ```
   - Do **not** read `raw/*` files wholesale; follow `AGENTS.md` capture-reading rules.

---

## 5. Next-Session Execution Checklist

1. **Read this handoff** (`docs/migrationdocs/MT7902-M3-B1-FIX1-BUILT-AND-GATE-B1-RETEST-HANDOFF-20270102.md`) and the user's Gate B1 Re-Test findings.
2. **Generate missing Wi-Fi `DIGEST.md`** (if still absent) and read `DIGEST.md` from both `/Users/rog/Desktop/mt7902-bt-monitor-20270102-005304` and `/Users/rog/Desktop/mt7902-monitor-20270102-005312` (plus any additional warm-reboot / `SPBluetooth` notes the user provides).
3. **Evaluate Gate B1 criteria against the re-test evidence:**
   - **Fix 1A check:** Zero 6.000 s `sc_nswq` deadlocks, zero `sc_mac_repair` permanent `0xe00002d8` Wi-Fi lockouts, Wi-Fi stays toggleable after any reset.
   - **Fix 1B check:** If any 2.4 GHz TX stall occurred, did MT7902 `mwx_fullreset` / `mwx_preinit` escalate cleanly via PCIe FLR and restore `fw_loaded=1` + link automatically?
   - **Coexistence check (2.4 GHz vs. 5 GHz):** Did 5 GHz + A2DP run stall-free? Did 2.4 GHz + A2DP still hit the 476-entry PLE stall, and if so, what concrete chip-gated B1-Fix-2 mitigation (if any) is supported by the logs?
   - **Sleep/wake check (≥2 cycles):** Did both Wi-Fi and BT survive sleep/wake?
   - **Warm-reboot BT check:** Did macOS → macOS warm reboot from clean `2621/2508` preserve `2621/2508` and Classic discovery, or does `BtMtk.cpp` need a chip-gated `0x7902` warm-boot firmware-version check / `subsystemReset`?
4. **Branch on Gate B1 verdict:**
   - **If Gate B1 PASS:** Wait for explicit user request to split M3 + B1-Fix-1 into logically atomic commits by function (identity/FW, BT patcher/fw, Wi-Fi reset/FLR fix + tests, diagnostics/docs) and push, then proceed to **M4a / Gate C1** (BLE + Wi-Fi STA Continuity).
   - **If Gate B1 PARTIAL/FAIL:** Propose a concrete, chip-gated **B1-Fix-2** (and/or BT warm-boot fix if needed) and obtain explicit user approval before any driver source edits.
