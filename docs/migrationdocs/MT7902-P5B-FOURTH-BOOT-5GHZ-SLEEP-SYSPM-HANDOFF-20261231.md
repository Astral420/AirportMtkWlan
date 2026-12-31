# MT7902 Phase 5b Fourth-Boot Handoff — 5 GHz 80 MHz Verified, Sleep/Wake Verified, Proposal D (`syspm`) & Hardened EFI Installer

- **Date**: 2026-12-31
- **Branch**: `port/mt7902-upstream-20261205`
- **Base `HEAD`**: `9ce5010131915d0b9b55ac91d6a3c00477629d13` (uncommitted Phase 4 + `systemPower()` in-gate fix + `ieee80211_setmode()` + Proposals A, B, D + hardened EFI installer and tests in working tree)
- **Previous handoff**: `docs/migrationdocs/MT7902-P5A-THIRD-BOOT-ASSOC-AND-NEXT-HANDOFF-20261231.md`
- **Hardware captures analyzed (on Proposals A+B build UUID `4CC79DD5-5A89-378A-BCE0-67C1CFFE5CD0`)**:
  - Capture #4 (5 GHz + browser stress + long ping): `/Users/rog/Desktop/mt7902-monitor-20261231-161717`
  - Sleep/Wake #1 (~1.5 min sleep, auto-rejoin 5 GHz): `/Users/rog/Desktop/mt7902-monitor-20261231-164416`
  - Sleep/Wake #2 (~7 min sleep, auto-rejoin 2.4 GHz + speed test): `/Users/rog/Desktop/mt7902-monitor-20261231-165004`
- **Currently installed Boot EFI build**: `disk1s1` → `EFI/OC/Kexts/AirportMtkWlan.kext`, Tahoe B1 Release (Proposals A+B), UUID `4CC79DD5-5A89-378A-BCE0-67C1CFFE5CD0`, boot-args `mtk_cc=PH` (`mtk7902rxpath` removed)
- **Newly built & verified Proposal D release kext (ready to install)**:
  - **B1** (Tahoe Wi-Fi-only `AirportMtkWlan.kext`): `/Users/rog/.gemini/antigravity/brain/d0db5075-ed86-4636-9c3d-60906911f545/scratch/p5a-d-b1-b4-1/B1/AirportMtkWlan.kext` (UUID `A2B73FE5-C9A4-3F03-8089-7174212450B1`)
- **Target chipset**: MediaTek MT7902 (`14c3:7902`, subsystem `1a3b:6040`), preserving MT7921/MT7922 parity

---

## 1. Executive Summary

1. **Proposals A & B are implemented and verified on real hardware (Tahoe `26.5.2` / `25F84`).**
   - **Proposal A (`SET_RX_PATH` default-on)**: Verified with `mtk7902rxpath` removed from boot-args (`mtk_cc=PH` only); `RX path ok ... control=1` executed automatically on every `mwx_init_hw()` run with zero errors.
   - **Proposal B (`mwx_preinit` bounded `EAGAIN` retry + patch-sem fault logging)**: Proved essential on real hardware—it automatically recovered **both** Sleep/Wake #1 and Sleep/Wake #2 after `mwx_load_firmware()` hit a stale `FW_N9_RDY = 0x3` bit on attempt 1.
2. **Proposal C (5 GHz) is verified PASS — no 5 GHz driver changes needed.**
   - With an active 5 GHz hotspot (`Oks`, ch 149) in range, MT7902 scanned, joined, negotiated **80 MHz VHT (`chw=3`, `center=155`)**, completed WPA2-CCMP 4-way handshake + Block Ack (`win=64`, `amsdu=1`), decoded data at **VHT 80 MHz MCS 9 (1SS, LDPC)**, and passed **23/23 (100%)** `1.1.1.1` pings (and **54/55** after Sleep #1).
3. **Sustained traffic & sleep/wake survived heavy load with zero panics, stalls, or resets.**
   - Browser stress test (`161717`, LAN disconnected): **184,258 RX + 221,783 TX (>400k packets)**, **581/584 (99.49%)** connected pings, `FullResets=0`, `DMAStalls=0`, `RxDeafResets=0`, `RxFillFail=0`, `oerr=0`.
   - Sleep/Wake #1 (~1.5 min) & Sleep/Wake #2 (~7 min + **131k-packet speed test in 34 s**, **76/76 consecutive pings OK**) both auto-recovered end-to-end without manual intervention.
4. **Sleep/wake root-cause finding → Proposal D implemented & verified.**
   - Both sleeps proved MT7902 firmware times out on `MCU_UNI_CMD_HIF_CTRL` (`cmd 0x20007`) during suspend (`MTKSysPMLastStep=2`, `MTKSysPMLastError=60`), causing two 3.1 s timeouts (~6.2 s total) per cycle (`cmd 0x20007` on sleep + `cmd 0x46ed` warm-enable on wake), incrementing `MTKSysPMFailures` / `MTKWiFiMCUTimeouts`, and consuming Proposal B's 1-retry slot on every wake.
   - **Proposal D** defaults `mwx_syspm_enabled(sc)` to `0` on `MWX_HW_MT7902` (clean legacy stop on sleep + `mwx_sys_resume_reload()` on wake, zero `cmd 0x20007`), while keeping `1` (HIF suspend/resume) as the default on MT7921/MT7922 and preserving `amtk_syspm=0|1` override on all chips.
5. **EFI installer (`tools/mt7902-efi-install.sh`) hardened against `ENOSPC`.**
   - After hitting `No space left on device` on `disk1s1` due to accumulated `.kext` backups inside `EFI/OC/_mt7902-backups/`, `tools/mt7902-efi-install.sh` was hardened to store `.kext` backups on Desktop only, keep only `config.plist` + `BACKUP_INFO.txt` on EFI, pre-check EFI free space before mutating anything, stage + SHA-256 verify + atomically rename kexts with automatic rollback on copy failure, and is covered by 7/7 host tests (`tests/diagnostics/test-mt7902-efi-install.py`).

---

## 2. Real-Hardware Evidence Summary (`161717`, `164416`, `165004`)

| Metric | Capture #4 (`161717`) — 5 GHz + 10 min Browser Stress | Sleep #1 (`164416`) — ~1.5 min Sleep | Sleep #2 (`165004`) — ~7 min Sleep + Speed Test |
|---|---|---|---|
| Loaded Kext UUID | `4CC79DD5-5A89-378A-BCE0-67C1CFFE5CD0` | `4CC79DD5-5A89-378A-BCE0-67C1CFFE5CD0` | `4CC79DD5-5A89-378A-BCE0-67C1CFFE5CD0` |
| Wi-Fi Boot-Args | `mtk_cc=PH` (no `mtk7902rxpath`) | `mtk_cc=PH` | `mtk_cc=PH` |
| `SET_RX_PATH` | `RX path ok ... control=1` (`5/5` auto) | `RX path ok ... control=1` (auto) | `RX path ok ... control=1` (auto) |
| 5 GHz Verification | `Oks` ch 149, **80 MHz VHT MCS 9 (1SS, LDPC)**, **23/23** pings OK (`192.168.235.54`) | Auto-rejoined `Oks` 5 GHz ch 149 (RSSI `-48 dBm`), **VHT 80 MHz MCS 9**, **54/55** pings OK | Auto-rejoined `DYWIFI` 2.4 GHz ch 11 (`192.168.100.221`) |
| Traffic & Ping | **184,258 RX / 221,783 TX**, **581/584 (99.49%)** connected pings, `oerr=0`, `hwdrop=[]`, `MTKWiFiRxIRQRescues=3` | Auto-recovered in ~11 s, `119/129` total (`9` `no_ipv4` during sleep/wake) | Speed test: **~54k RX + ~77k TX (131k pkts / 34 s)**, **76/76 consecutive** pings OK |
| `MTKSysPM*` | `Suspends=0 Resumes=0 Failures=0` | `Suspends=0->1 Failures=0->1 LastStep=2 LastError=60` (`cmd 20007` timeout) | `Suspends=1->2 Failures=1->2 LastStep=2 LastError=60` (`cmd 20007` timeout) |
| `MTKWiFiMCUTimeouts` | `0` | `0 -> 2` (`cmd 20007` + `cmd 46ed`) | `2 -> 4` (`cmd 20007` + `cmd 46ed`) |
| Wake Recovery Path | N/A | Warm enable timeout → `preinit` attempt 1 stale `FW_N9_RDY=0x3` → **Proposal B retry (1/1)** → fresh FW in 88 ms → UP | Identical to Sleep #1 (**Proposal B retry (1/1)** → fresh FW in 88 ms → UP) |
| Fatal / Stall Counters | `FullResets=0 DMAStalls=0 RxDeafResets=0 RxFillFail=0` | `FullResets=0 DMAStalls=0 RxDeafResets=0 RxFillFail=0` | `FullResets=0 DMAStalls=0 RxDeafResets=0 RxFillFail=0` |

---

## 3. Changes Completed & Verified in This Session

### 3.1 Driver Changes (`SimpleMtkWlan/hal_mwx/MtkMwx.cpp`, Strictly MT7902-Gated)

1. **Proposal A — Default-Enable `SET_RX_PATH` on MT7902 (`MtkMwx.cpp:8890-8934`)**:
   - Changed `int enabled = 0` → `int enabled = 1` and `if (enabled != 1)` → `if (enabled == 0)` inside `mwx_mt7902_start_rx_path()`.
   - `mtk7902rxpath` absent or non-zero → enabled; `mtk7902rxpath=0` → disabled; MT7921/MT7922 and monitor mode → untouched no-op.
2. **Proposal B — Bounded `EAGAIN` Retry in `mwx_preinit()` & Patch-Sem Fault Logging (`MtkMwx.cpp:3889-3908`, `7342-7355`)**:
   - Added bounded 1-retry loop (2 attempts total) strictly gated to `sc->sc_hwtype == MWX_HW_MT7902 && rv == EAGAIN && !sc->sc_detaching`, calling `mwx_intr_publish(sc, 0)`, `mwx_ensure_drv_own(sc, "preinit-retry")`, and re-arming `MT_MCU2HOST_SW_INT_ENA` / `MT_PCIE_MAC_INT_ENABLE` before retrying `mwx_init_hardware(sc)`.
   - Added MT7902-only 4-register fault log (`MT_WFDMA0_HOST_INT_STA`, `MT_WFDMA0_HOST_INT_ENA`, `MT_CONN_ON_LPCTL`, `MT_CONN_ON_MISC`) on `mwx_mcu_patch_sem_ctrl(sc, 1)` error path.
3. **Proposal D — MT7902 Default Legacy Stop + Wake-Reload `syspm` (`MtkMwx.cpp:12973-13004`)**:
   - Updated `mwx_syspm_enabled(const struct mwx_softc *sc)` so `value` defaults to `0` when `sc != NULL && sc->sc_hwtype == MWX_HW_MT7902` and `1` on MT7921/MT7922, still overridable via `amtk_syspm=0|1`.
   - On MT7902 sleep: runs clean `mwx_stop_begin`/`mwx_stop_finish` + `mwx_suspend_legacy` (zero `MCU_UNI_CMD_HIF_CTRL`, zero 3.1 s timeout).
   - On MT7902 wake: runs `mwx_sys_resume_work` → `mwx_sys_resume_reload()` → `mwx_fullreset()` (which has its own built-in hardware-init retry for stale `FW_N9_RDY`) → `mwx_syspm_verify_wake()` → `enableAdapter()` with fresh firmware (zero 3.1 s warm-enable timeout).
   - MT7921/MT7922 keep HIF suspend/resume as default with zero behavioral change.

### 3.2 Test & Tooling Updates

- **`tests/mt7902/init-bytes-checks.cpp` & `tests/mt7902/test-init-bytes.py`**: Updated S6 `SET_RX_PATH` selection matrix for default-on (`absent`, `=1`, `=2`, `=255`), opt-out (`=0`), and MT7921/MT7922/monitor no-op checks; updated `rx-path-always-on` and added `rx-path-default-off` mutation control (**11/11 `DETECTED`**).
- **`tests/mt7902/scan-lifecycle-checks.cpp` & `tests/mt7902/test-scan-lifecycle.py`**: Added 6 `mwx_preinit()` `EAGAIN` retry regression checks (transient recovery, 1-retry bound, non-`EAGAIN`, `sc_detaching`, `mwx_ensure_drv_own` failure, MT7921/MT7922 non-retry parity) and `drop-preinit-eagain-retry` mutation control (**9/9 `DETECTED`**).
- **`tests/mt7902/test-syspm.py`, `syspm-host.hpp`, `syspm-checks.cpp`**: Extracted real `mwx_syspm_enabled(sc)` and added `mt7902DefaultLegacySyspm()` covering MT7902 default legacy suspend+reload via `AirportItlwm::setPowerStateOff`/`On`, MT7902 `amtk_syspm=1` override, MT7921/MT7922 default HIF suspend/resume parity, and MT7921/MT7922 `amtk_syspm=0` opt-out.
- **`tools/mt7902-efi-install.sh` & `tests/diagnostics/test-mt7902-efi-install.py`**: Hardened against EFI `ENOSPC` (Desktop-only `.kext` backups, config-only EFI backups, `df -Pk` pre-flight free-space guard + legacy `_mt7902-backups` offload hint, staging + SHA-256 verification + atomic rename + automatic rollback on copy failure, atomic `config.plist` replacement, updated `--rxpath`/`--syspm` help text).

### 3.3 Full Verification Results (All PASS on Final Proposal D Tree)

| Gate | Retained Output | Result |
|---|---|---|
| MT7902 host tests (14 suites) | `/Users/rog/.gemini/antigravity/brain/d0db5075-ed86-4636-9c3d-60906911f545/scratch/p5a-d-host-tests-1/summary.txt` | **14/14 PASS** (`test-init-bytes`: 11/11 mutations; `test-scan-lifecycle`: 9/9 mutations; `test-syspm`: all checks + `mt7902DefaultLegacySyspm` PASS) |
| Upstream regression suite (29 suites) | `/Users/rog/.gemini/antigravity/brain/d0db5075-ed86-4636-9c3d-60906911f545/scratch/p5a-d-upstream-tests-1/manifest.json` | **29/29 PASS** |
| Release kext matrix (B1–B4) | `/Users/rog/.gemini/antigravity/brain/d0db5075-ed86-4636-9c3d-60906911f545/scratch/p5a-d-b1-b4-1/summary.txt` | **B1–B4 PASS** (`SOURCE PASS`) |
| EFI installer & diagnostics tests | `tests/diagnostics/test-mt7902-efi-install.py` + `bash -n` + existing diagnostics suite | **7/7 PASS** (plus all existing diagnostics tests PASS) |

Final Build UUIDs (`p5a-d-b1-b4-1`):
- **B1** (Tahoe Wi-Fi-only `AirportMtkWlan.kext`): `A2B73FE5-C9A4-3F03-8089-7174212450B1`
- **B2** (Sequoia Wi-Fi-only): `EF1B7DCF-45FB-3CC4-99A0-624BDEA2FAA8`
- **B3** (`SimpleMtkWlan`): `B4B21D21-CC2F-3455-8CF6-99FA554D4CD6`
- **B4** (Tahoe Wi-Fi+AWDL): `2186F219-1AD5-373D-962F-56DDDB9D56D2`

---

## 4. Next-Session Runbook (Final Phase 5b Validation)

1. **Install the new Proposal D Tahoe B1 kext using the hardened installer** (no boot-arg changes needed; `amtk_syspm` now defaults to `0` on MT7902):
   ```bash
   sudo tools/mt7902-efi-install.sh --boot-efi --os tahoe \
     --kext /Users/rog/.gemini/antigravity/brain/d0db5075-ed86-4636-9c3d-60906911f545/scratch/p5a-d-b1-b4-1/B1/AirportMtkWlan.kext \
     --apply
   ```
   Confirm the installer banner reports EFI free/required space cleanly and only stores `config.plist` + `BACKUP_INFO.txt` under `EFI/OC/_mt7902-backups/`.
2. **H1 — Warm-reboot reliability (2–3 consecutive warm reboots)**:
   - After each reboot, confirm `en1` is present, UUID is `A2B73FE5-C9A4-3F03-8089-7174212450B1`, and Wi-Fi auto-joins cleanly.
3. **H3 — Verify clean zero-timeout Sleep/Wake (Proposal D)**:
   - Run `tools/mt7902-live-monitor.sh --bind-wifi` (LAN disconnected), do 1–2 sleep/wake cycles, stop with `Ctrl+C`, and check `DIGEST.md` for:
     - `MTKSleepSuspendStatus = 0` and `MTKWakeResumeStatus = 0`
     - `MTKSysPMSuspends >= 1`, `MTKSysPMResumes >= 1`, `MTKSysPMFwReloads >= 1`
     - **`MTKSysPMFailures = 0`** and **`MTKWiFiMCUTimeouts = 0`** (no `cmd 20007` or `cmd 46ed` timeouts)
     - Fast post-wake rejoin and clean `1.1.1.1` pings.
4. **H2 — Passive soak**: Normal daily Wi-Fi usage for 1–2 hours to confirm zero drift/leaks.

---

## 5. Atomic Commit Split Plan (Execute Only When User Requests Commit/Push)

Current working tree (`git status --short` against `9ce5010131915d0b9b55ac91d6a3c00477629d13`) should be split into logically atomic commits by function before any requested push:

1. **Commit 1 — Phase 4 scan lifecycle, WCL deferral, dwell/timeout, completion guards & channel-set init**:
   - `SimpleMtkWlan/hal_mwx/MtkMwx.cpp` (scan/WCL deferral, dwell=0, ASCAN mask, short-event/duplicate guard, no redundant MT7902 cancel, `ieee80211_setmode()` in `mwx_preinit`/`mwx_init_hw`)
   - `tests/mt7902/scan-lifecycle-checks.cpp`, `tests/mt7902/test-scan-lifecycle.py`, `tests/mt7902/newstate-checks.cpp`, `tests/mt7902/iface-mac-hardware.hpp`, `tests/mt7902/iface-mac-host.hpp`, `tests/lifecycle/test-power-cycle.py`, `tests/throughput/test-perf-fixes.py`, `tools/mt7902-run-host-tests.sh`
2. **Commit 2 — WCL/LQM/AWDL MT7902 gating & capability reporting**:
   - `AirportMtkWlan/AirportItlwmSkywalkInterface.cpp`, `AirportMtkWlan/AirportItlwmV2.cpp`, `AirportMtkWlan/AirportItlwmV2.hpp`, `AirportMtkWlan/WCL/WCL.cpp`, `SimpleMtkWlan/hal_mwx/MtkMwx.hpp`, `include/HAL/MtkHalService.hpp`
   - `tests/mt7902/wcl-lqm-awdl-checks.cpp`, `tests/mt7902/test-wcl-lqm-awdl.py`
3. **Commit 3 — MT7902 startup `SET_RX_PATH` default-on & `mwx_preinit` bounded `EAGAIN` retry**:
   - `SimpleMtkWlan/hal_mwx/MtkMwx.cpp` (`mwx_mt7902_start_rx_path`, `mwx_preinit` retry, `mwx_load_firmware` patch-sem fault log)
   - `tests/mt7902/init-bytes-checks.cpp`, `tests/mt7902/test-init-bytes.py`, `tests/mt7902/scan-lifecycle-checks.cpp`, `tests/mt7902/test-scan-lifecycle.py`
4. **Commit 4 — `MtkMwx::systemPower()` in-gate `commandSleep` fix & MT7902 default legacy stop+reload `syspm`**:
   - `SimpleMtkWlan/hal_mwx/MtkMwx.cpp` (`MtkMwx::systemPower`, `mwx_syspm_enabled`)
   - `tests/mt7902/test-syspm.py`, `tests/mt7902/syspm-host.hpp`, `tests/mt7902/syspm-checks.cpp`
5. **Commit 5 — Diagnostics, live monitor, hardened EFI installer & agent/migration docs** (separate from driver code):
   - `tools/mt7902-efi-install.sh`, `tools/mt7902-live-monitor.sh`, `tools/mt7902-summarize-capture.py`, `tools/mt7902_retained.py`
   - `tests/diagnostics/test-mt7902-efi-install.py`, `tests/diagnostics/test-mt7902-monitor.py`
   - `AGENTS.md`, `docs/MT7902-INSTALL-AND-FLAGS.md`, `docs/migrationdocs/MT7902-P5*-HANDOFF-20261231.md`
