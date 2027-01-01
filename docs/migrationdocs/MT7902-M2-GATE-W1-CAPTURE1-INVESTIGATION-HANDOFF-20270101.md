# MT7902 M2 Gate W1 Capture #1 Investigation Handoff

- **Date**: 2027-01-01, Asia/Manila
- **Branch**: `port/mt7902-upstream-20261205` (base `HEAD` `4731337191dadf5063251853b9b68ecbd55dc9f5`, backup tag `mt7902-p5b-proposal-e-pass-4731337`)
- **Working Tree State**: Uncommitted audited merge of upstream `main` (`b3f1a1d`, `v2.4.8` + 3 commits) — **zero driver source changes made in this session**; only `tools/mt7902-live-monitor.sh` and `tests/diagnostics/test-mt7902-monitor.py` were updated to fix `MtkDebugLog` ring-wrap capture.
- **Installed Boot EFI Kext Under Test**: `AirportMtkWlan.kext` Tahoe B1 Release (`WIFI_ONLY=1`), version `2.4.8`, UUID **`FAD51C5D-3FF0-3C53-ACF9-0906959D4514`**, boot-args `mtk_cc=PH`
- **Known-Good Rollback**: Proposal E `AirportMtkWlan.kext` (`2.4.2`), UUID **`CDBC5F15-D55B-3469-B44C-B2F00526A156`**
- **Capture Analyzed**: `/Users/rog/Desktop/mt7902-monitor-20270101-173049` (`17:30:50` → `18:19:21`, ~48.5 min, 40 polls, 3 sleep/wake cycles)
- **Parent Handoff & Plan**:
  - [MT7902-M2-UPSTREAM-MAIN-MIGRATION-HANDOFF-20270101.md](MT7902-M2-UPSTREAM-MAIN-MIGRATION-HANDOFF-20270101.md)
  - [MT7902-UPSTREAM-MAIN-BT-CONTINUITY-IMPLEMENTATION-PLAN-20270101.md](MT7902-UPSTREAM-MAIN-BT-CONTINUITY-IMPLEMENTATION-PLAN-20270101.md)

---

## 1. Gate W1 Capture #1 Scorecard (`mt7902-monitor-20270101-173049`)

| Gate W1 Criterion | Observed | Verdict |
|---|---|---|
| Loaded kext / UUID / boot-args | `AirportMtkWlan (2.4.8)`, UUID `FAD51C5D-3FF0-3C53-ACF9-0906959D4514`, `mtk_cc=PH`, `en1` (`14c3:7902`, `1a3b:6040`) | **PASS** |
| Sleep/wake survival | **3 / 3** recovered (`MTKSysPMSuspends/Resumes/FwReloads`: `0 → 3`; `MTKWiFiFullResets`: `0 → 3`) | **PASS** |
| SysPM / DMA / SER / RxFill / TX errs | `MTKSysPMFailures=0`, `MTKSysPMLastError=0`, `DMAStalls=0`, `RxDeafResets=0`, `SEREvents=0`, `oerr=0`, `RxFillFail=0` | **PASS** |
| New upstream features active | `MtkBtCoexProfile` / `MtkBtCoexProfileActive` published; `WF_RF_PIN_CTRL skipped (chip_cap bit3 unset, 0x0000000000000003)`; 6 PCI IDs matched | **PASS** |
| `MTKWiFiMCUTimeouts = 0` | **`0 → 1`** during **Wake #2** (self-recovered; Wake #1 and Wake #3 had `0`) | **INVESTIGATE / RE-VERIFY** |
| `ierr = 0` | **`0 → 99`** during ~43k-packet 2.4 GHz speedtest burst (`18:11:36–18:11:49`) | **EXPLAINED (non-regression)** |
| Non-DHCP-gap ping loss | `6 / 174` non-bind-error pings failed (`5` at `18:10:51–18:11:07`, `1` at `18:11:56`) | **EXPLAINED (post-DELBA / upload sat.)** |

---

## 2. Root-Cause Investigation Results

### A. Wake #2 `MTKWiFiMCUTimeouts: 0 → 1` (Timing Proven; Exact Command Lost to Monitor Wrap Bug)
- **Window isolated**:
  - Poll #16 (`18:02:33`, after Suspend #2 completed): `MTKSysPMSuspends=2`, `MTKSysPMResumes=1`, `MTKWiFiFullResets=1`, **`MTKWiFiMCUTimeouts=0`**.
  - Poll #17 (`18:10:29`, after Wake #2): `MTKSysPMResumes=2`, `MTKWiFiFullResets=2`, **`MTKWiFiMCUTimeouts=1`**.
- **Exact `airportd` DriverAvailable turnaround (`raw/kernel-wifi-stream.raw.log`)**:
  - **Wake #1 (`18:01:40`, ~30 min sleep, RTC0 DarkWake)**: `driver unavailable` (`18:01:40.503`) → `driver available` (`18:01:40.507`) = **4 ms** (`MCUTimeouts = 0`).
  - **Wake #3 (`18:18:51`, ~6 min sleep, User Wake)**: `driver unavailable` (`18:18:51.416`) → `driver available` (`18:18:51.421`) = **5 ms** (Attempt-1 `full reset 3` took **151 ms** `[1365.945→1366.096]` with WFDMA parked `glo=0x5030b870`; `mwx_init` took **889 ms** `[1366.096→1366.985]` including normal `722 ms` cold RF calibration on `init mac enable`; `MCUTimeouts` unchanged).
  - **Wake #2 (`18:10:23`, ~8 min sleep, User Wake)**: `driver unavailable` (`18:10:23.400`) → `driver available` (`18:10:26.615`) = **3,215 ms** (**3.0 s** `mwx_mcu_wait_resp_*` timeout + **~215 ms** retry).
- **Recovery path**: Because `MTKWiFiFullResets` incremented once (`1 → 2`), `MTKSysPMFailures=0`, `MTKSysPMLastError=0`, and `MTKWiFiFFFirstErrPhase=0`, the single 3000 ms timeout occurred inside `mwx_fullreset()` Attempt 1 (`mwx_init_hardware()`) and self-recovered on Attempt 2 (`MtkMwx.cpp:5210-5233`), or inside `mwx_init_hw()`'s `warm_fail:` reload retry (`MtkMwx.cpp:1794-1802`).
- **M2 merge code audit (`4731337` → current working tree)**: Audited every changed hunk across `mwx_intr`, `mwx_dma_reset`, `mwx_dma_rebuild_gated`, `mwx_dma_enable`, `mwx_dma_tx_cleanup`, `mwx_mcu_retire_all`, `mwx_mcu_next_seq`, `mwx_mcu_send_mbuf`, `mwx_mcu_rx_event`, `mwx_mcu_wait_resp_*`, `mwx_wfsys_reset`, `mwx_init_hardware`, `mwx_sys_suspend`, `mwx_sys_resume_work`, `mwx_suspend_legacy`, `pm.cpp`, `SimpleMtkWlan.cpp`, and `ieee80211_input.c`. **No merge regression or locking/IRQ race was identified.**

### B. Proven Monitor Tooling Bug (Fixed in This Session)
- **Cause of missing Wake #1 / #2 / #3 logs in `live/mtkdebuglog-delta.log`**:
  - `MtkDebugLog` in IORegistry ends with a trailing newline before its closing `"`, so `extract_mtkdebuglog_from_file()` previously emitted a trailing blank line.
  - `poll_mtkdebuglog()` took `last_line="$(tail -n 1 "$CURR_MTKLOG_FILE")"` → always `""`, so on every ring wrap (`total_lines <= PREV_MTKLOG_LINES`: Polls #9, #17, #20, #37), `[ "$last_line" != "$PREV_MTKLOG_LAST" ]` evaluated `[ "" != "" ]` → **false**, silently dropping the entire wake/reset log burst.
  - Additionally, the anchor-evicted fallback truncated to `tail -n 40`, and a wrap+burst that grew past `PREV_MTKLOG_LINES` in one poll took the raw `tail -n $((total - prev))` path.
- **Fix applied** (no driver files touched):
  - `tools/mt7902-live-monitor.sh`:
    - Omitted the trailing empty line on closing `"` in `extract_mtkdebuglog_from_file()`.
    - Added `mtklog_last_nonempty_line()` for both startup seeding and `poll_mtkdebuglog()`.
    - Checked whether `PREV_MTKLOG_LAST` still resides at `PREV_MTKLOG_LINES` before taking the fast `tail` path, used `ANCHOR=... awk` (`ENVIRON["ANCHOR"]` for literal matching without BSD awk `-v` backslash mangling) whenever a wrap occurs, and dumped the full wrapped buffer (`cat`) if the anchor rolled off.
  - `tests/diagnostics/test-mt7902-monitor.py`:
    - Added `test_mtkdebuglog_ring_wrap()` covering trailing newlines, unchanged polls, ring wraps with fewer lines, ring wraps that grow past `PREV_MTKLOG_LINES`, and evicted-anchor full-buffer dumps (60 lines, zero truncation).
- **Verification**:
  - `python3 -B tests/diagnostics/test-mt7902-monitor.py --work-dir /Users/rog/.gemini/antigravity/brain/ebcfc47c-3711-4c39-8155-9a02b4630392/scratch/monitor-test-run1` → **ALL PASS** (5/5: `bash -n`, v2 summarizer, v1 compat, ring-wrap preservation, live monitor smoke run).

### C. Other Capture #1 Observations (Non-Regressions)
- **`ierr = 99` (`18:11:36–18:11:49`)**: `MTKWiFiRxFillFail=0`, `nombuf=0`, `decryptcrc=0`, `oerr=0`. Matches duplicate MPDUs hitting occupied RX Block Ack reorder slots (`mtk80211/openbsd/net80211/ieee80211_input.c:956-961`) during the ~43k RX / ~43.5k TX 2.4 GHz speedtest burst (`ba_below: 27→708`, `gap_timeout: 5→18`, repeated AP `DELBA` reason 1/39).
- **`MTKWiFiRxIRQRescues = 1`** (`[1301.470]`, `poll found pending intr 0x00000004, servicing`) and 1 ping drop (`18:11:56`) occurred during upload saturation (`ring_free=18`, `full=5→155`, `oactive=1`). The 5 ping drops at `18:10:51–18:11:07` immediately followed AP `DELBA` on TID 0/5 after Wake #2 rejoin and self-recovered.
- **Rejoin delay (~10–15 s/wake)**: On all three wakes, macOS first tried auto-joining saved network `dd-wrt` (`00:86:12:39:09:8b`, ch 6, legacy TKIP `ciphers=4`), which failed (`Deauth reason 14` TKIP MIC failure / AUTH retries exhausted) before falling back to `DYWIFI` (ch 11).

---

## 3. User Action Required: Gate W1 Confirmation Capture (No Rebuild / No EFI Change)

Keep the **already-installed** `FAD51C5D-3FF0-3C53-ACF9-0906959D4514` (`2.4.8`) kext and `mtk_cc=PH` boot-args:

1. Start the fixed live monitor:
   ```sh
   tools/mt7902-live-monitor.sh --bind-wifi
   ```
2. Run **2 clean consecutive sleep/wake cycles** (no speedtest; e.g., ~2–3 min sleep #1, ~5–10 min sleep #2), verifying pings recover after each wake.
3. Press **Ctrl-C** to generate `DIGEST.md` in `~/Desktop/mt7902-monitor-<timestamp>/`.

---

## 4. Next Session Decision Gate

1. **Read `DIGEST.md` first** from the new `~/Desktop/mt7902-monitor-*` capture.
2. **Branch A — `MTKWiFiMCUTimeouts` delta = `0`, `ierr` delta = `0`, 2/2 clean Attempt-1 wakes**:
   - Declare **Gate W1 PASS** (confirming Capture #1 Wake #2 was a one-off transient cleanly recovered by Proposal E's retry).
   - Proceed to user-requested **M2 atomic git commits** (excluding untracked compiled upstream test binaries `tests/lifecycle/test-firmware-semaphore`, `tests/throughput/test-rx-raw-ring`, and keeping `tools/mt7902-live-monitor.sh` + its test in a separate diagnostics commit), then draft the concrete **M3 MT7902 Bluetooth (`0x13D3:0x3596`) proposal**.
3. **Branch B — `MTKWiFiMCUTimeouts` increments again during a wake**:
   - With the fixed ring-wrap capture, inspect `live/mtkdebuglog-delta.log` for the exact timed-out MCU command hex, sequence number, and `sta`/`ena`/`lpctl`/`misc` registers, then draft a targeted, chip-gated fix proposal for user approval before touching driver source.
