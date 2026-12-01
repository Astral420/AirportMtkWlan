# CONTEXT2.md — MT7902 macOS WiFi driver port (AirportMtkWlan fork)

**Written:** 2026-11-13 (Asia/Manila). This is the compressed working memory of the
ongoing assistant↔user conversation, and the **successor to `CONTEXT.md`
(2026-11-12) — it supersedes it**. Everything below was re-verified against the
artifacts on disk (source files, patches, logs, git history) before writing;
every timestamped log figure in §7 was re-grepped from the uploaded logs.
**How to use:** feed this file alone to a fresh session. The *living* status doc
is `download/mt7902-patches/README.md` — note it is currently **one revision
behind** (it documents up to 0008 + the Run F protocol; it does not yet know
about the freeze or patch 0009). Update the README after every test run.

Tags: **[F]** = fact (established in conversation / verified on disk in this
session) · **[R]** = reconstructed from logs or from the truncated session's
outputs, with the uncertainty stated · **[O]** = open · **[BG]** = background
knowledge, verify before relying.

---

## 0. Status TL;DR (read this first)

- **M4a (scanning) is still the blocker.** Run E (patch 0007) proved the scan
  engine works end-to-end when the WM survives scan start — first beacons ever
  reached net80211 — but exposed a **probabilistic silent-scan wedge** (WM
  fetches START_HW_SCAN, then goes completely dark). [F]
- **Patch 0008** (home channel at init, no cancel-after-done, silent-scan
  watchdog, per-channel dump, intr trace, per-boot log budgets) was applied and
  tested (Run F). Result: **two hard machine freezes** — Wi-Fi off→on enable
  with 0008 froze the whole machine, no panic possible, twice. [F]
- Forensics of the uploaded frozen-kernel.log: 0008 produced **zero unified-log
  output** (no IOLog breadcrumbs existed), 66 WCL scan requests were ground
  through with none answered over ~21.5 min on the recovery boot, and the
  pre-seeded `log stream` cut off mid-sentence 13 s after start — consistent
  with the second freeze seconds after Wi-Fi enable. [F]
- **Patch 0009** (delivered, awaiting test) gates the 0008 scan watchdog behind
  boot-arg `mtk7902scanwd=1` (max 3 resets/fw boot) and adds **IOLog
  breadcrumbs** on every wedge/reload/fw-download step — these survive a freeze
  in the unified log, so the *next* freeze names its exact last completed step.
  Working conclusion recorded in the 0009 commit message: **repeated WFSYS
  reloads mid-scan are not survivable on MT7902.** [F]
- **Next action = Run G** (protocol in §9): 0009 installed, Wi-Fi **off** at
  boot, enable Wi-Fi once, capture. If it freezes again, the breadcrumbs now
  tell us where. [O]
- The 0007-era **RX-path diagnostic framework** (§10) is prepared and
  **suspended** until the machine stops freezing. [F]

---

## 1. Project identity

- **Goal:** working macOS WiFi driver for **MediaTek MT7902** — WiFi 6, 2x2,
  80 MHz (no 6 GHz), PCIe ID **`14c3:7902`** — in the user's **ASUS Vivobook**
  hackintosh. [F]
- **Combo layout:** WiFi is on PCIe; Bluetooth of this combo is a **separate
  USB device (`0e8d:7902`)** and is **explicitly deferred** by the user
  (milestone M7). BT research artifacts already exist (§13) — do not resume BT
  unless the user asks. [F]
- **Codebase:** user's fork **`Astral420/AirportMtkWlan`**, branch
  **`mt7902-enablement`**. Upstream is **`Arxusion/AirportMtkWlan`**
  (`main` @ `37aa87e`, "fix(driver,installer): resolve Wi-Fi power toggle
  failure & AuxKC conflict, add window resizing"). Local clone:
  `/home/z/my-project/mtk-fork` (origin → Astral420). [F]
- **Lineage:** AirportMtkWlan is a macOS (IOKit / Skywalk, IO80211*) port whose
  hardware HAL (`SimpleMtkWlan/hal_mwx/MtkMwx.cpp`, `if_mwxreg.h`) is derived
  from OpenBSD **`mwx(4)`** (connac-2 MediaTek). Authoritative references for
  MT7902 hardware deltas: the vendor `mt7902e` Linux driver — Sean Wang's
  mt76 series (lore.kernel.org/all/20260219004007.19733-1-sean.wang@kernel.org,
  mainlined in Linux 7.1) and the stripped local copy at
  `/home/z/my-project/mt7902-linux-ref` (hmtheboy154/mt7902, now archived;
  morrownr/mt76 fork recommended for kernel ≥ 6.12; mt76 issue #1062 covers
  Linux-side bring-up flakiness). [F]
- **Method (agreed workflow):** milestone-driven, iterative numbered patches.
  I generate `000N-slug.patch` files (git format-patch style, applied with
  `git am`) → user rebuilds the kext, tests on real hardware, extracts logs
  (ioreg → `MtkDebugLog`) → I analyze → next patch. One focused patch per
  iteration; every change guarded behind `MWX_HW_MT7902` so MT7921/MT7922
  behavior stays byte-identical. [F]

## 2. Branch / commit state

**The branch history was rebuilt at some point after CONTEXT.md was written**
(old hashes `9b86dda`/`56b00ca`/`8225549`/`1b89f21` recorded in CONTEXT.md §2
no longer exist; the series now lives as individual commits — the old "0001–0004
squashed" commit is gone). Current verified chain of the local `mtk-fork`
(`git log` re-checked 2026-11-13), branch `mt7902-enablement`: [F]

| Commit | Content |
|---|---|
| `59e8cf2` | plist IDs (`0x790214c3` added to both kext personalities) |
| `54a636d` | full MT7902 HAL enablement |
| `1fd023b` | `feat(fw): embed MT7902 firmware blobs (patch + RAM code)` |
| `2384a47` | **0001** skip `MCU_UNI_CMD_SNIFFER` on MT7902 init, fail fast on error |
| `9a3af70` | **0002** `mtk_skip` boot-arg to drop MCU commands (bisection aid) |
| `14641ba` | **0003** log every MCU event + shout on coredump/assert dumps |
| `1d6b44a` | **0004** dump txmcu cpu/dma indexes on MCU command timeout |
| `16b352c` | **0005** zero MT7902 scan dwell/timeout to match vendor connac2 values |
| `5d6c474` | **0006** configure MT7902 RX filter via MCU SET_RX_FILTER like the vendor |
| `c889b7b` | **0007** never transmit while the MT7902 firmware scan is running |
| `d23a3a2` | mt7902-patches directory (patches dir committed into the fork) |
| `c3248d3` | **0008** recover from silent MT7902 firmware scans, set a home channel ← **HEAD, currently installed on the user's machine, implicated in the freezes** |

- The **0009 patch exists only as a file** (`download/0009-mwx-gate-mt7902-scan-watchdog-add-freeze-breadcrumbs.patch`); it is **not** applied to the local fork's HEAD and not yet applied by the user. [F]
- Local working tree has uncommitted modifications (`AirportItlwm*`, `.gitignore`, `.gitmodules`, …) — pre-existing local state, not part of the patch series. [F]
- User's Mac kext identity (from their `kextstat` during Run F): `com.flxxxxddd.AirportMtkWlan (2.0.0) 88128A47-52C8-3FAB-9A57-4A836FA3CFC4 <85 84 53 51 19 7 6 3 1>`. [F]

## 3. Milestone map

| M | Scope | Status |
|---|---|---|
| M1 | PCIe attach / probe | ✅ done (`attach complete`, ASPM quirk applied) |
| M2 | firmware download + MCU boot | ✅ done (patch 119328 B build `20251212032046a`; WM 716944 B build `20251212032127`; chip=0x13; `firmware start ok override=0x00918400`) |
| M3 | DMA rings / buffer mgmt | ✅ done |
| M4a | **scanning** | ⚠️ **in progress — THE current blocker** (sniffer wedge fixed by 0001; host-probe wedge fixed by 0007; now: probabilistic silent-scan wedge + 0008 freezes; 0009 awaiting test) |
| M4b | association | pending (starts after scan works) |
| M5 | power management | pending |
| M6 | polish / stability | pending |
| M7 | Bluetooth (USB) | ⏸ **deferred by user** |

## 4. Phase history (carried forward from CONTEXT.md, all facts kept)

### Phase 0 — Bluetooth research (done, then deferred)
Delivered `MT7902_Bluetooth_macOS_Research_Report.docx/.pdf`, a
`SimpleMtkBtFw_MT7902_support.patch` (SimpleMtkBtFw is a macOS BT firmware
loader kext; sources vendored under `research/SimpleMtkBtFw`), and extracted BT
firmware `download/firmware/BT_RAM_CODE_MT7902_1_1_hdr.bin`. Linux-side
btusb/btmtk backport patches live in `research/bt-driver-mt7902/`. User then
parked BT to focus on WiFi. [F]

### Phase 1 — MT7902 HAL enablement (M1–M3)
Built branch `mt7902-enablement`, delivered as
`download/mt7902-kext/AirportMtkWlan-mt7902.bundle` +
`0001-mt7902-enablement-series.mbox`. Every delta mirrored the vendor Linux
driver — no guesswork: [F]
- `MWX_HW_MT7902` keyed off PCI product `0x7902`; `mwx_hw_name()` helper.
- Firmware names `mwx-mt7902_patch_mcu_1_1_hdr` + `mwx-mt7902_ram_code_1`;
  connac-2 download protocol unchanged (patch-semaphore → region scatter →
  start).
- **DMA topology (the critical one):** MCU-WM commands go to **WFDMA TX ring
  15** (`MT7902_TXQ_MCU_WM = 15`); MT7902 has **no MCU-WA ring** — *all* MCU
  events (pre/post download + TXS/TX-notify) arrive on the shared event ring
  RX 0 (`sc_rxfwdlq`, sized **512**); `sc_rxmcuq` allocated but inert;
  `MT_INT_RX_DONE_WM2` never enabled; WFDMA0 prefetch branched per chip
  (RX rings 0–3, TX rings 0–6, 15, 16).
- Capabilities 80 MHz-only (160 MHz stays gated to MT7921-era check); 2.4/5
  GHz, HT/VHT/HE, streams from FW capability event. efuse MAC
  **50:bb:b5:30:d0:d0**; Phase-1 caps read `2ghz=1 5ghz=1 6ghz=0 streams=2
  antenna_mask=0x3` — **but every Run E boot reads `streams=1
  antenna_mask=0x1`** (discrepancy parked, see §11). [F]
- **ASPM L0s/L1 disabled at attach** (MT7902 loses AP sync in L1); boot-arg
  `mtk7902keepaspm=1` restores platform default. Deep sleep never enabled on
  MT7902.

### Phase 2 — bring-up debugging
Symptom then: `en1` up with a **random MAC** (`0a:68:...`, Apple-invented
because driver reported no hardware address), Wi-Fi menu worked, scans silently
returned nothing (`setSCAN_REQ` returns EINVAL 22 when `ic_state <= S_INIT`).
Driver logging was initially invisible: the mwx HAL does **not** log to the
unified log — `printf` is redefined to `mtk_dbg_log()` into a **128 KB
in-kernel ring buffer** published as the `MtkDebugLog` OSString property on the
PCI provider (`IOPCIEDeviceWrapper`), refreshed ~every 500 ms. → Wrote
`download/MT7902_scan_debug_guide.md` (extraction procedure + failure table).
Subsequent `MtkDebugLog` captures pinned it precisely. [F]

**Sniffer wedge (the first root cause):** descriptor arithmetic showed the WM
consumes `MCU_UNI_CMD_SNIFFER` (`0x20024`, uni = `0x2<<16|cmd`, 12-byte
MT7921-era payload) at descriptor idx 39 and then **stops ACKing and stops
fetching the MCU TX queue entirely**; every later command hits the 3 s timeout
(err 35 = EAGAIN), the watchdog hard-resets, re-inits, and wedges again —
forever; the scan command `0x40003` never reaches firmware. Cross-checked
against mt76: sniffer is monitor-mode-only, never sent during init/start. [F]

### Phase 3 — HAL debug patch pack (patches 0001–0004)
Rationale in `download/mt7902_hal_patch_pack_v1.md`: [F]
- **0001 — the fix:** `mwx_init_hw()` skips `mt7921_mcu_set_sniffer(sc, 0)` on
  MT7902; other chips now fail fast if sniffer-disable errors.
- **0002 — bisection tool:** boot-arg `mtk_skip=0x...,0x...` drops listed MCU
  commands at the TX choke point, pretending success (softc arrays
  `sc_skip_cmd[16]` / `sc_n_skip_cmd`).
- **0003 — event forensics:** rate-limited dump of every MCU event
  (`evt id=0x%02x ext=0x%02x seq=%u len=%u`, cap 128/boot) + loud
  `WM COREDUMP` (event 0xf0) / `WM ASSERT_DUMP` (ext event 0x23) markers.
- **0004 — timeout forensics + fail-fast:** every `command %x timeout` also
  dumps `txmcu cpu=/dma=` queue indexes; init aborts on first ACK-waited MCU
  failure.

### Phase 4 — M4 scan stall (Runs A–D, patches 0005–0007)
After 0001–0004 the sniffer wedge is gone and init completes (with a known
boot-1 churn, §12); scanning became the blocker. [F]

- **Run A/B** (0001–0004, dwell 120/120/4920): scan request accepted
  (`txmcu cpu=dma=41`), then WM goes silent — interrupts frozen (`intr_calls`
  stuck), `ipkts=0` all boot, no channel hop, no `MCU_EVENT_SCAN_DONE`;
  watchdog hard reset (`DMA stall detected (txq_stuck=0 mcu_stuck=28), hard
  reset`) is the only recovery.
- **0005:** vendor connac2 sends dwell/timeout = 0 (FW defaults); mwx
  hardcoded 120/120/4920 → zero them. **Run C: still stalls, same signature.**
- **0006:** MT7902 RX filter via MCU `MCU_CE_CMD_SET_RX_FILTER` (`0x4000a`,
  68-byte payload verbatim from `mt7921_mcu_set_rxfilter`) at init instead of
  writing `MT_WF_RFCR` directly (MT7921 keeps the register write); plus
  `mwx_scan()` refuses to start a firmware scan when `IFF_RUNNING` is cleared
  (log anchor `scan skipped: interface not running`). **Run D: still stalls,
  same signature.**
- **Run D analysis — the breakthrough:** the one constant across all runs is a
  **79-byte host frame right after the scan command**
  (`txseg idx=3 len=79 ... txwi acked`). Traced to origin: it is **not** a
  firmware probe — it is **net80211's legacy "scan next" probe request**.
  `mwx_scan()` sets `ic_state = S_SCAN` itself, then calls the wrapped net80211
  newstate, which sees `ostate == S_SCAN`, takes the "scan next" branch and —
  because `IEEE80211_F_ASCAN` is set (`ic_flags 0x8803/0x8843` in every run) —
  sends a **wildcard probe request through the normal TX path on the current
  channel while the firmware scan engine is starting**. The probe's TxS is the
  last event the WM ever delivers. Linux mac80211 stops every transmission for
  a whole scan and the vendor driver never transmits during hw scan; MT7921
  firmware merely tolerates this stray probe, the MT7902 firmware does not. [F]

### Patch 0007 (fix for the host-probe wedge — CONFIRMED GOOD by Run E)
`download/mt7902-patches/0007-...patch`: [F]
1. In `mwx_newstate_task`: for MT7902, while `MWX_FLAG_SCANNING` is set and
   `IEEE80211_F_ASCAN` is set, **hide `F_ASCAN` around the wrapped newstate
   call**, so net80211's "scan next" transition transmits nothing.
2. Scan request log line gains `scan_type=` and `probes=` fields.
3. New boot-arg **`mtk7902passive=1`**: keeps the whole scan passive
   (`scan_type=0`, `probe_req_num=0` — what the vendor sends for a no-SSID
   scan); the bisection lever for probe-engine vs channel-hop/RX wedges.
   (WCL note: AirportMtkWlan scans use probes when macOS asks
   (`AirportWCL::scanUsesProbes`); `ssid_type 1` = wildcard probe, like Linux
   mt76.)

## 5. Run E results (0007 ± `mtk7902passive=1`)

Logs: `upload/mtk.ioreg` + `upload/mwx.log` (no-flag), `upload/mtk2.ioreg` +
`upload/mwx2.log` (passive); timestamped extractions `upload/mtk.ts.log` /
`upload/mtk2.ts.log`; annotated key-event files
`download/mt7902-patches/runE-{noflag,passive}-timeline.txt`. [F]

### 0007 is confirmed good
- Zero `txseg` / `tx frame` lines inside any scan window in either run:
  net80211 no longer transmits through the TX path while the firmware scan
  runs. The Run D wedge mechanism (host wildcard probe racing START_HW_SCAN)
  is dead. No `MCU_EVENT_TX_DONE (0x0f)` events at all — consistent. [F]

### The scan engine works when the WM survives scan start
Run E no-flag, scan #4 (`[143.733]` → `[146.299]`, 2.57 s for 41 channels): [F]
- **First frames ever delivered to net80211**: `rx frame delivered type=0x00
  subtype=0x80 chan=3 rssi=-93 len=174` and `chan=11 rssi=-66 len=313`.
  `chan` comes from the RX descriptor (`rxi.rxi_chan`) — the radio really did
  hop and really did receive. RX delivery is NOT fundamentally broken.
- Scan-done parsed cleanly (`state=7 version=4`, `complete_ch=41`,
  `beacon_scan=2`, `probe_sum=2`, `mdrdy_sum=181`).
- Scan #5 (net80211's follow-up, ACTIVE, `scan_type=1 probes=2`, 27×5 GHz)
  also returned a scan-done — but ran 1.53 s and reported
  **`mdrdy_sum=0 probe_sum=0`**: 27 live 5 GHz channels produced *zero*
  medium-ready indications. Either per-channel capture/dwell is broken on
  5 GHz or the report is mis-parsed; 0008's per-channel dump was designed to
  answer this (never got a clean answer — Run F froze). [F]

### The remaining blocker after Run E: silent-scan death (probabilistic WM wedge)
Signature: the WM **fetches the START_HW_SCAN descriptor** (`txmcu cpu==dma`)
and then goes completely dark — no interrupts (`intr_calls` frozen), no MCU
events, no SCAN_DONE, no RX — until recovered. Eight scans, five deaths: [F]

| run | scan | context | fate |
|---|---|---|---|
| no-flag | #1 | first scan of boot 1, raced by macOS disable (same ms) | dead |
| no-flag | #2 | first scan of boot 2, raced by disable (same ms), stale `sc_flags=0x1` | dead |
| no-flag | #3 | first scan of boot 3, raced by disable (same ms) | **survived** — teardown ACKed in 30 ms |
| no-flag | #4 | clean window | **completed + 2 beacons** |
| no-flag | #5 | after #4 | "completed" but empty (mdrdy=0) |
| no-flag | #6 | 220 ms after #5's done + cancel + teardown + re-add | dead |
| passive | #1 | first scan of boot 1, raced (1 ms later) | dead |
| passive | #2 | first scan of boot 2, **nothing racing it** | dead |

Conclusions: not the host probe (fixed by 0007), not the passive flag, not
deterministically the enable/disable churn. The firmware dies on its own during
scan start/processing, roughly coin-flip per scan. Also confirmed: the existing
DMA watchdog is **blind** to this wedge (MCU TX ring drained ⇒ `mcu_stuck`
never increments), which is why scans froze for 75–120 s until a Wi-Fi toggle. [F]

### macOS enable/disable churn is real and races the first scan
Every `HAL enable begin` is followed within 156 ms by `HAL disable begin` +
`HAL enable begin` (Airport power-state machine, not user action): e.g.
`[15.796] enable → [15.952] scan request + disable → [24.952] enable`. The
first firmware scan always lands inside this churn. Not proven to be the killer
(scan #3 raced and survived; passive #2 died with no churn), but it makes every
first scan a lottery. [F]

### Misc facts pinned by Run E
- `eid=0x11 seq=0 len=16` (the old "unsolicited seq=0 event") is
  **`MCU_EVENT_BSS_ABSENCE`** — arrives after `0x20002` (STA_REC ops) and
  during teardowns. Benign, unhandled (`#if 0` in mwx). **Closed.** [F]
- Scan-done events arrive as `eid=0x0d seq=0 len=488` (header seq is 0; the
  TLV carries its own `seq_num`). Struct matches the vendor byte-for-byte. [F]
- The 512-byte `eid=0xec` event after every fw start is unhandled/ignored,
  present in every boot, harmless so far. [F]
- `preinit capability ... streams=1 antenna_mask=0x1` — differs from the
  Phase-1 note (`streams=2 antenna_mask=0x3`); true in *all* Run E boots.
  NIC-cap TLV parse for MT7902 needs a re-check against the vendor
  `mt76_connac_mcu` NIC-cap struct before M4b (affects stream/antenna config).
  Parked, not blocking M4a. [F]
- The vendor scan command builder is **byte-parity** with mwx (`SPLIT_SCAN`
  bit 0x20 included, dwell/timeout 0 for connac2, `ssid_type 0x1`,
  `version 1`) — patches 0005–0007 assumptions all hold; the command format is
  not the problem. [F]

## 6. Patch 0008 (HEAD `c3248d3`; applied by user; implicated in Run F freezes)

`download/mt7902-patches/0008-mwx-recover-from-silent-MT7902-scans-set-home-channel.patch`
(157 lines changed in `SimpleMtkWlan/hal_mwx/MtkMwx.cpp`, +147/−10; also
committed locally as `c3248d3` on top of `d23a3a2`). Rationale from the Run E
analysis; three vendor-parity deltas + recovery + instrumentation, every
behavior change behind `MWX_HW_MT7902`: [F]

1. **Home channel at init** (`mwx_init_hw`): send
   `MCU_EXT_CMD(CHANNEL_SWITCH)` (`mt7921_mcu_set_chan_info`, ic_ibss_chan,
   20 MHz) before the first scan, non-fatal — mirrors mac80211 `.config` →
   `mt7921_set_channel`, which Linux always runs before the first hw scan;
   mwx's equivalent call was `#if 0`'d out ("no channel available yet"), so
   scans started with an untuned radio and no channel to restore at scan end.
   **This was the root-cause candidate.** Log anchor: `init set home channel
   rv=%d`.
2. **No CANCEL_HW_SCAN after scan-done** (`mt7921_mcu_scan_event`): Linux
   never sends it; mwx did, right before the next scan (scan #6 died 220 ms
   after exactly that cancel+teardown+re-add sequence). MT7902 path now clears
   `MWX_FLAG_SCANNING|MWX_FLAG_BGSCAN` locally instead.
3. **Silent-scan watchdog** (`debugPoll`): while `MWX_FLAG_SCANNING`, if the
   MCU event counter (`sc_rx_pkt_event`) hasn't moved for ~12 polls (~12 s;
   healthy scan = 2.6 s), force the same WFSYS reload the DMA-stall path uses
   (rate-limited 30 s via `polls - last_reset_poll >= 30`). A wedged scan now
   costs ~12 s instead of a frozen interface. **This is the mechanism judged
   responsible for the Run F machine freezes (see §7/§8).**
4. **Per-channel capture dump** on every MT7902 scan-done (`scan done chs[..]
   (ch/bcn+mdrdy): 36/0+2 ...`, 32 channels per line, `char chs[400]`) —
   settles the deaf-5GHz question directly.
5. **Scan-window interrupt trace** (`mwx_intr`, first 32/boot while
   scanning): `scan intr sta=... fwdl cpu/dma rxq cpu/dma txmcu cpu/dma` —
   proves whether the WM hopped/delivered before dying.
6. **Per-boot log budgets:** `mcu tx cmd=` (was 96 per *kext load*) and
   `evt eid=` (128 per load) counters moved from function statics to softc
   (`sc_log_evt`, `sc_log_mcu_tx`, `sc_scan_intr_log`) and reset in
   `mwx_preinit` — boots 3+ of a session were logging no MCU commands at all
   (Run E boots 3–5 were blind). Also clears a stale `MWX_FLAG_SCANNING` left
   by an interrupted scan (Run E boot 2 scanned with `sc_flags=0x1`).

## 7. Run F — the 0008 hard-freeze incident (this session's centerpiece)

### 7.1 The user's report (verbatim account)
User installed 0008, rebooted, and — **methodology delta vs 0001–0007: Wi-Fi
was turned OFF before the reboot this time; every 0001–0007 test boot had Wi-Fi
already ON** — then: [F]

> "I rebooted after installing the kext > after reboot, waited 60s > got this
> after pasting: grep -c 'SimpleMtkWlan-mwx' mtk-a.ioreg / kextstat | grep -i
> mtk → 114 / com.flxxxxddd.AirportMtkWlan (2.0.0) 88128A47-… <85 84 53 51 19 7
> 6 3 1> > afterwards, tried turning on WiFi from the control center (from an
> off status, i turned it off before rebooting) > then it froze. I cannot force
> it to kernel panic as well so I can't get logs as to where the issue came
> from. My methodology from doing 0001 to 0007 is a bit different from the
> current as I was logging with WiFi already turned on at every reboot."

So: kext loaded and initialized fine with Wi-Fi off (114 ioreg log lines);
enabling Wi-Fi from Control Center **hard-froze the machine**, no panic
possible, no NMI. `mtk-b.ioreg` (post-enable snapshot from the dual-snapshot
runbook) was never captured — the machine died first. [F]

### 7.2 Evidence the user uploaded (all in `upload/`)
`0008-...patch`, `frozen-kernel.log` (9.4 MB, 52,813 lines),
`kernel-stream.log` (7.1 KB, 52 lines), plus a copy of `CONTEXT.md`. [F]

### 7.3 frozen-kernel.log forensics (re-verified line-by-line this session)
Capture = `log show --last 2h --predicate 'process == "kernel"' --style
syslog`, run ≈ 00:47:08 +0800 on 2026-11-13 → window **2026-11-12 22:47:09 →
2026-11-13 00:47:08 +0800**. [F]

- **ZERO `SimpleMtkWlan-mwx` lines in the entire unified log.** 0008 had no
  IOLog breadcrumbs — all driver logging went to the in-RAM `MtkDebugLog`
  ring, which dies on power loss. The freeze-moment driver state is therefore
  unrecoverable from this file. (This exact gap is what 0009 fixes.) [F]
- **66 × `IO80211ScanManager::startScan`** — scanType 3 / scanType 2
  ("Passive scan") alternating every ~20 s, 3 per minute, from
  **22:47:27.231** to **23:08:57.526** (~21.5 min; the last one scanType = 1).
  **None answered** — no completions/results anywhere in the log. WCL ground
  through scan after scan against a dead scan engine, then the scan requests
  stop entirely after 23:08:57 (WCL gave up / interface disabled). [F]
  (The 0009 commit message cites this same evidence as "63 WCL scans, none
  answered" — same finding, slightly different filter.) [F]
- The kext's IOC handlers were alive: `WCL_SET_SCAN_HOME_AWAY_TIME` answered
  `FAIL 0xe00002c7` with `isDriverAvailable=<1>` (unsupported-but-answered —
  the normal MT7902 response to that Apple-private IOC). [F]
- The machine was **alive and logging continuously** through the whole window:
  en0 TCP/UDP traffic (WebKit, Discord, apsd), sandbox lines, display wakes
  (PMRD `power event 14` at 22:47:13, 23:13:11). No hard freeze occurred
  *inside* the captured window. [F]
- **Clean restart at 00:08:19.337** — `(AppleSMC) Previous shutdown cause: 5`
  (consistent with a software-initiated restart; a 10-s power-button hold
  usually logs cause 3 — on a hackintosh SMC emulation the mapping may differ
  [R]) — `BSD root: disk2s4` at 00:08:20.020, and IOPCIFamily re-probe of
  `0x14c3:0x7902` @ 10:0:0 at 00:08:19.309 (PCIe rescan again at 00:17:54). [F]
- `en1` appears in 84 lines, all at 00:07:17 (`com.apple.p2p.stats.en1: …
  clientClose()` for wifip2pd/wifivelocityd/airportd/sharingd) — user-client
  teardown right before the 00:08 restart; en1 (with p2p interface) existed
  during that boot. [F]
- Unrelated side-note: IOBluetoothFamily ACPI errors at 23:49–23:50
  (`SetBTRB/SetBTLP/SetBTRS (OFF) returned 0xE00002C7`) — BT-side noise
  (M7 deferred), not WiFi. [F]

### 7.4 kernel-stream.log (the pre-seeded stream)
`log stream --style syslog --predicate 'processID == 0'` started
**01:04:51.001** on 2026-11-13 (per the freeze-recovery runbook), captured only
**13 s / 52 lines**, last line **01:05:04.174** (ContextStoreAgent reading app
metadata; PMRD display wake at 01:05:00.282) — then **abrupt end**, no further
lines, no shutdown marker. Consistent with [R]: the user woke the machine,
started the stream, attempted the Wi-Fi enable retest, and the machine **hard-
froze ~seconds after Wi-Fi enable** — the stream file ends at the freeze. Files
were uploaded ≈ 01:23–01:26 +0800 (~18 min later, after a forced power-off and
reboot). [F for the file contents; R for the interpretation]

### 7.5 Boot reconstruction [R]
Putting the user's account, the log window, and the upload times together:

| boot | window (reconstructed) | what happened |
|---|---|---|
| **Boot A** (0008, Wi-Fi off at boot) | before 22:47 | init OK (mtk-a.ioreg, 114 lines); user enables Wi-Fi via Control Center → **hard freeze #1** (user report; pre-dates the log window, not directly in evidence) → forced power-off |
| **Boot B** (recovery) | ≤22:47 → 00:08:19 | Wi-Fi enabled early (first WCL scan 22:47:27); kext ground through **wedge+reload cycles ~20 min** (66 WCL scans, none answered — kernel-side scan requests; the wedge/reload detail itself is from the truncated session's analysis, per the 0009 commit message — the RAM-ring evidence died with the next power-off); **machine did NOT freeze**; clean restart 00:08:19 (cause 5) |
| **Boot C** | 00:08:20 → ~01:05 | no WCL scans; `log show` captured at 00:47 → frozen-kernel.log; stream started 01:04:51; Wi-Fi enable attempt ~01:05 → **hard freeze #2** (stream ends 01:05:04) → forced power-off → upload 01:23 |

Ambiguity honestly stated: an alternative reading is that the user's reported
freeze #1 *is* the ~01:05 event and boot A = boot C (i.e. one freeze, and the
22:47 grind boot was itself the reported boot with the GUI freezing while the
kernel kept logging). The 0009 commit message — written by the session that had
the live conversation — treats the grind boot and the freeze boot as **two
distinct boots**; CONTEXT2.md adopts that reading. Either way, the hard facts
stand: at least one hard freeze on Wi-Fi enable with 0008, one grind session
(66 unanswered scans, ~20 min) that did *not* freeze the machine, and zero
unified-log breadcrumbs from the kext. [R]

### 7.6 Root-cause judgment (recorded in the 0009 commit message)
> "0008's scan watchdog auto-fires a WFSYS reload + firmware re-download
> whenever a scan wedges. Run F showed a fresh boot grinding through
> wedge+reload cycles for ~20 minutes (63 WCL scans, none answered) and a later
> boot hard-freezing the whole machine seconds after Wi-Fi enable: **repeated
> WFSYS reloads mid-scan are not survivable on MT7902**."

Supporting logic: 0001–0007 never froze a machine; the only new aggressive
behavior in 0008 is the watchdog forcing WFSYS reload + fw re-download while a
scan is in flight; the grind boot shows the loop cycling; the freeze is
probabilistic (one enable froze instantly, another ground for 20 min, a third
froze again). Therefore: disarm the watchdog by default, keep the wedge
observable. [F as a decision; underlying mechanism [O]]

## 8. Patch 0009 (delivered, awaiting Run G)

`download/0009-mwx-gate-mt7902-scan-watchdog-add-freeze-breadcrumbs.patch`
(68 lines changed in `MtkMwx.cpp`, +58/−10; generated by
`scripts/make_0009.py` against the 0008-applied source snapshot
`work/MtkMwx.cpp.0008-base`; NOT yet applied to the fork or the user's kext). [F]

1. **Watchdog gated:** the silent-scan watchdog is armed only with boot-arg
   **`mtk7902scanwd=1`** (`sc_scan_wd_ena`, parsed in `mwx_preinit`, log anchor
   `preinit scan watchdog armed=%d`) and fires **at most 3 times per firmware
   boot** (`sc_scan_wd_resets`). Disarmed (default), a wedged scan logs an
   IOLog line and costs the *interface* (toggle Wi-Fi to recover) — never the
   machine. The `scan_evt_stuck` condition was removed from the DMA-stall
   trigger and moved into its own gated block that logs one of:
   - `scan wedge: no MCU event for ~12 polls while scanning (watchdog
     disarmed; mtk7902scanwd=1 arms it)`
   - `scan wedge, watchdog cap (%u resets this boot) reached - toggle Wi-Fi to
     recover`
   - `scan wedge #%u, watchdog forcing firmware reload`
2. **IOLog breadcrumbs** (prefix `SimpleMtkWlan-mwx:`, so the existing
   `grep -o 'SimpleMtkWlan-mwx: [^"]*'` extraction works on unified-log dumps
   too; IOLog **survives a freeze and a reboot** — the RAM ring does not):
   - `reset task begin hard=%d fw_loaded=%d` / `reset task done init=%d
     fw_loaded=%d`
   - `dma full reset: WFSYS reload begin` / `... WFSYS reload done` /
     `... WFSYS reload failed`
   - `firmware download begin` / `firmware download done` /
     `firmware download failed error=%d`
   The next freeze names the exact last completed step. [F]

## 9. Run G protocol + decision table (next actions)

1. `git am 0009-mwx-gate-mt7902-scan-watchdog-add-freeze-breadcrumbs.patch` on
   the `mt7902-enablement` HEAD (`c3248d3`), rebuild:
   `./build-macos.sh Release AirportMtkWlan`, install.
2. Reboot with **`mtk_cc=PH` only**, **Wi-Fi OFF at boot** (keep the Run F
   methodology — it is the safer one). Wait 60 s; capture `mtk-a.ioreg` +
   `grep -c 'SimpleMtkWlan-mwx'` + `kextstat | grep -i mtk`. Sanity anchor:
   `log show --last 5m --predicate 'process == "kernel"' | grep
   SimpleMtkWlan-mwx` should now show `preinit scan watchdog armed=0` — the
   breadcrumbs are live. [O — protocol proposed this session]
3. Enable Wi-Fi once (Control Center or `networksetup -setairportpower en1
   on`). Wait ~60 s; capture `mtk-b.ioreg`.
4. **If it freezes again:** forced power-off → reboot →
   `log show --last 30m --predicate 'process == "kernel"' --style syslog >
   ~/Desktop/frozen2.log` → `grep 'SimpleMtkWlan-mwx' frozen2.log`. The
   breadcrumbs now name the last completed step (e.g. `firmware download
   begin` with no `done` = died mid-download; no breadcrumbs at all after
   enable = froze at scan start before any reset). Send the file.
5. **If no freeze:** send both ioreg extractions (timestamp-keeping grep, §12).

| Observation in Run G | Meaning | Next step |
|---|---|---|
| No freeze, `scan wedge … watchdog disarmed` lines, interface recovers on Wi-Fi toggle | wedge still present, machine safe — **the intended 0009 outcome** | 0010 attacks the wedge itself; note 0008's other deltas (home channel, no-cancel) stay active — if we need to bisect them, add per-delta boot-arg gates |
| No freeze, scans complete, networks appear | home-channel delta was the root cause — **M4a done** | move to M4b (association); verify 5 GHz per-channel dump |
| Freeze even with watchdog disarmed | freeze is NOT the reload loop; suspect 0008's other deltas or the wedge path itself | breadcrumbs localize it; 0010 bisects 0008's deltas behind boot-args |
| Breadcrumbs stop at `firmware download begin` (no `done`) | machine died mid re-download (if a reset was even triggered) — or download path wedges | that alone reshapes the 0010 design |
| No breadcrumbs at all after enable | freeze before any reset path — scan-start itself kills the machine | very high-value data; 0010 instruments enable/scan-start with earlier breadcrumbs |

## 10. RX-path diagnostic framework (prepared; SUSPENDED until M4a unblocked)

Built during this session from `reference/MtkMwx.cpp` (7,841 lines) +
`reference/if_mwxreg.h`, for the *"scan completes but 0 networks reach
net80211"* stage (the mdrdy>0 / delivered=0 signature Run E also showed on
scan #5). [F]

**MT7902 RX architecture facts (verified in `if_mwxreg.h`):**
- Event ring = WFDMA RX ring 0, index-register base **`MT_RX_FWDL_RING_BASE
  0xd4500`**, 512 entries (`sc_rxfwdlq`), interrupt `MT_INT_RX_DONE_WM`
  (= `HOST_RX_DONE_INT_ENA0`). All MCU events flow here. [F]
- Data ring = `sc_rxq`, index-register base **`MT_RX_DATA_RING_BASE 0xd4520`**,
  interrupt `MT_INT_RX_DONE_DATA` (= `HOST_RX_DONE_INT_ENA2`, bit 2). [F]
  (`MT_INT_RX_DONE_WM2` = ENA4, never enabled on MT7902; `MT7925_INT_RX_DONE_ALL`
  exists as a connac3-era variant worth consulting for the MT7902 fix. [F])

**Log-string anchors in `MtkMwx.cpp` (all verified present):** `interrupt
status`, `mcu interrupt`, `unhandled interrupt`, `poll state=`, `poll txq …
rxq cpu=N dma=M cons=K`, `rx process event=.. notify=.. normal_mcu=..
normal=.. unknown=..`, `rx unknown first type=.. rxd0=..`, `rx frame
delivered`, `rx run frame`, `rx fill failed`, `rx drop reason`,
`init rxfilter mcu enable`. [F]

**Root-cause decision matrix (each observation → meaning → fix direction):** [F]

| Observation | Meaning | Next step |
|---|---|---|
| `rxq dma=` stays 0 all run while `mdrdy_sum` grows | FW decodes frames but never writes the host data ring — connac3 likely moved the data queue (**top suspect**) | patch `mwx_dma_alloc` ring mapping + data-ring interrupt enable per mt76_connac3 |
| `rxq dma=` advances but `cons`/interrupts don't | `MT_INT_RX_DONE_DATA` (ENA2) never fires — interrupt routing/mask issue | check `sc_intr_mask`, ENA2 bit, MSI handling |
| `rx unknown first type=.. rxd0=..` appears | RXD0 type encoding differs on MT7902 | port connac3 RXD classification |
| `rx fill failed` / `rx drop reason` | connac2 RXD group 2/3 (P-RXV) format mismatch | port connac3 RXD fill/parsing |
| Only event batches, no data batches at all | FW not forwarding beacons to host at all | revisit FW feature config / RX filter event path |

Status: **suspended** — do not resume until the machine stops freezing and a
scan window is survivable enough to instrument (Run G or later). [F]

## 11. MCU / firmware protocol reference (established during this work)

- **Command encodings:** uni = `0x2<<16|cmd`; ext/CE = `0x4<<16|cmd`. [F]
  - uni: `0x20001`, `0x20002` (init path: add-dev / STA_REC), `0x20024`
    **SNIFFER** — wedges MT7902 WM during init (now skipped by 0001).
  - ext/CE: `0x40003` **START_HW_SCAN** (~1186 B scan request TLV payload),
    `0x4000a` **SET_RX_FILTER** (68-byte payload), `0x4001d` (set tx,
    fire-and-forget), `0x4005d` (rate/txpower flood, fire-and-forget),
    `MCU_CE_CMD_GET_NIC_CAPAB` (carries `MT_NIC_CAP_MAC_ADDR` → `sc_lladdr`),
    `MCU_EXT_CMD_CHANNEL_SWITCH` (used by 0008's home-channel init).
  - Bare IDs like `0x46ed` appear in the init path (seen timing out in early
    logs).
- **Events:** `MCU_EVENT_SCAN_DONE` (eid `0x0d`, arrives as `seq=0 len=488`,
  TLV carries its own `seq_num`; per-channel `channel_num` /
  `beacon_probe_num` / `mdrdy_count` arrays — dumped by 0008),
  `MCU_EVENT_COREDUMP = 0xf0`, `MCU_EXT_EVENT_ASSERT_DUMP = 0x23`,
  `MCU_EVENT_BSS_ABSENCE = 0x11` (the old unsolicited `seq=0` mystery —
  closed, benign), `eid=0xec` 512 B after fw start (unhandled, harmless). [F]
- **Scan request fields** (driver's own log line): `seq channels=41 2g=14
  5g=27 primary=32 ext=9 timeout=0 dwell=0 min_dwell=0 scan_func=0x00000020
  scan_type=N probes=N ssid_type=0x1` — 41 channels = 32-entry primary list +
  9-entry extension list, exactly like the vendor; `scan_func` 0x20 is mwx's
  fixed value (SPLIT_SCAN), semantics in `mt76_connac_mcu.h` if ever
  relevant. [F]
- **Watchdog (legacy DMA-stall one):** `DMA stall detected (txq_stuck=0
  mcu_stuck=N), hard reset` → firmware reload; every wedge so far recovered
  cleanly via hard reset — **until 0008 taught it to reload mid-scan (§7)**. [F]
- **Error codes:** 35 = EAGAIN (MCU cmd timeout), 60 = ETIMEDOUT (shim may
  surface as EIO), 22 = EINVAL (`setSCAN_REQ` rejection in S_INIT), `e=14`
  bad-seq event after `0x20002` observed and harmless (`add dev ok`),
  `0xe00002c7` = unsupported (kext IOC responses in the unified log). [F]

## 12. Environment, conventions, known non-issues, capture recipes

- **User / locale:** Philippines (`mtk_cc=PH` country-code boot-arg; keep ONLY
  this boot-arg during tests unless a diagnostic arg is being bisected).
  Conversation is mixed English/Chinese; driver code/comments English; replies
  in the user's language. Timezone Asia/Manila. [F]
- **Build:** `./build-macos.sh Release AirportMtkWlan` (`AIRPORT_OS=tahoe`
  (macOS 26) default, `sequoia` (15.2+) alternative); SimpleMtkWlan and
  AirportMtkWlan share the edited sources, one build covers both. [F]
- **Log capture:** ioreg → `MtkDebugLog` OSString on `IOPCIEDeviceWrapper` →
  `grep -o 'SimpleMtkWlan-mwx: [^"]*'`. Driver logs are NOT in the unified
  log **(exception: 0009's IOLog breadcrumbs are)**. Toggle Wi-Fi OFF→ON to
  re-run `mwx_init_hw → mwx_preinit` (`sc_fw_loaded=0`) and refresh the ring
  buffer. [F]
- **Extraction gotcha (bit us in Run E):** the ring-buffer refresher inserts
  `[ts] ` markers *mid-line* into the per-byte `printf` hexdumps, so naive
  greps drop them. Always keep timestamps:
  `grep -o '\[[0-9.]*\] SimpleMtkWlan-mwx: [^\\"]*'` on the raw ioreg, and
  `grep -o 'mwx0: evt eid=[^[]*'` for the event hexdumps. The `.ts.log` files
  in `upload/` are the timestamp-keeping extractions. [F]
- **Known non-issues (do not re-litigate):** AzureWave subsystem ID
  `1a3b:6040` shown as "Card Type" in system_profiler is the subsystem, not
  the device — never add it to the plist; `"Firmware Version: itlwm: 2.0.0…"`
  is a cosmetic string (`AirportItlwmV2.cpp:1102` + `mwx_hw_name()`), proves
  nothing about FW state; Apple MAC randomization on Wi-Fi re-enable is
  normal (real MAC `50:bb:b5:30:d0:d0` comes from efuse at preinit);
  `WCL_SET_SCAN_HOME_AWAY_TIME` FAIL `0xe00002c7` with
  `isDriverAvailable=1` is the normal "unsupported private IOC" answer. [F]
- **Boot-1 churn (known residual):** the first boot of a session still costs
  one watchdog hard reset (init wedge — early logs show it at `0x20002`
  STA_REC, `txmcu cpu=41 dma=41`, "wm fetched the cmd but never answered");
  the watchdog recovers cleanly and the second boot gets a fair scan attempt.
  Expected to collapse once the scan wedge is fixed; if it persists, the
  cancel-scan path becomes its own patch. [F]
- **Test methodology (revised after Run F):** keep Wi-Fi **OFF at boot** for
  freeze-safety, enable once, capture dual snapshots (`mtk-a` pre-enable,
  `mtk-b` post-enable). 0001–0007 tests used Wi-Fi-already-on boots; the
  off→on transition is the path that freezes, so treat it as the risky
  operation it is. [F]
- **Freeze-recovery recipe (delivered and used in Run F):** hold power ~10 s →
  reboot → `ls -t /Library/Logs/DiagnosticReports | head -5` →
  `log show --last 2h --predicate 'process == "kernel"' --style syslog >
  ~/Desktop/frozen-kernel.log` → optionally pre-seed
  `log stream --style syslog --predicate 'processID == 0' >
  ~/Desktop/kernel-stream.log 2>&1 &` before a risky retest → retest with
  `networksetup -setairportpower en1 on`. With 0009 installed, add
  `grep 'SimpleMtkWlan-mwx'` on the log show output — that's the breadcrumb
  trail. [F]
- **Patch generation:** `scripts/gen_patch_0008.py` (0008) and
  `scripts/make_0009.py` (0009) build patches byte-exactly against snapshots
  in `work/`. [F]

## 13. Artifact inventory (what survives on disk)

`/home/z/my-project/` — [F]
- `download/CONTEXT2.md` — **this file** (supersedes `CONTEXT.md`).
- `download/CONTEXT.md` — previous baseline (2026-11-12; historical value;
  §2 hash table there is stale).
- `download/mt7902-patches/` — **the active deliverable set**: `0001`–`0008`
  patches + `README.md` (living status doc — **stale: documents up to 0008 /
  Run F protocol; does not know about the freeze or 0009**),
  `mt7902-series-complete-git-am.mbox` (whole branch incl. 0008 as one mbox),
  `runE-noflag-timeline.txt`, `runE-passive-timeline.txt`.
- `download/0009-mwx-gate-mt7902-scan-watchdog-add-freeze-breadcrumbs.patch` —
  **the current candidate fix, awaiting Run G** (not yet in the mbox).
- `download/mt7902-kext/` — prebuilt `AirportMtkWlan-mt7902.bundle` (0007-era),
  `0001-mt7902-enablement-series.mbox`, embedded FW blobs + `gen_fw_blobs.py`,
  `README-MT7902.md`, `diffstat.txt`.
- `download/MT7902_scan_debug_guide.md` — bring-up-era debug guide.
- `download/mt7902_hal_patch_pack_v1.md` — 0001–0004 rationale + evidence.
- `download/MT7902_Bluetooth_macOS_Research_Report.docx/.pdf`,
  `download/SimpleMtkBtFw_MT7902_support.patch`,
  `download/firmware/BT_RAM_CODE_MT7902_1_1_hdr.bin` — BT work (deferred).
- `upload/` — user-provided evidence:
  - `frozen-kernel.log` (9.4 MB; Run F window 22:47:09→00:47:08 +0800; §7.3),
    `kernel-stream.log` (13 s of stream; §7.4);
  - `0008-mwx-recover-from-silent-MT7902-scans-set-home-channel.patch`
    (user's copy of the applied patch);
  - `mtk.ioreg` + `mwx.log` + `mtk.ts.log` (Run E no-flag),
    `mtk2.ioreg` + `mwx2.log` + `mtk2.ts.log` (Run E passive);
  - `CONTEXT.md` (user's copy of the previous baseline).
  - **Not uploaded:** `mtk-a.ioreg` (Run F pre-enable snapshot — lives on the
    user's Mac, 114 grep hits; content only known via the user's grep count),
    `mtk-b.ioreg` (never captured — machine froze first). [F]
- `mtk-fork/` — user's working clone, branch `mt7902-enablement`, HEAD
  `c3248d3` (0008), dirty working tree (§2).
- `reference/` — `MtkMwx.cpp` (7,841 lines) + `if_mwxreg.h` (source-analysis
  copies used for the RX framework, §10).
- `mt7902-linux-ref/` — vendor-based Linux reference driver + MT7902 FW bins
  (`WIFI_RAM_CODE_MT7902_1.bin`, `WIFI_MT7902_patch_mcu_1_1_hdr.bin`); key
  files `src/mt7902/{mcu.c,mcu.h,pci_mcu.c,main.c,init.c,pci.c,mac.c,regs.h}`,
  plus `mt76_connac3_mac.c` / `mt76_connac2_mac.h` for RXD-format comparison.
- `research/` — `SimpleMtkBtFw`, `bt-driver-mt7902/`, `mt7921_pci.c`,
  `gh_mtk.json`, `BrcmPatchRAM`, upstream `AirportMtkWlan` clone.
- `scripts/` — `gen_patch_0008.py`, `make_0009.py` (patch generators), plus
  the earlier `gen_patch_0005/0006/0007.py`, `gen_mwx_patches.py`,
  `apply_mt7902_edits.py`, FW tooling (`parse_mtk_fw.py`, `verify_fw.py`,
  `gen_fw_blobs.py`), BT tooling, doc helpers (some may only exist in the
  session that made them; 0008/0009 generators verified present). [F]
- `work/` — `MtkMwx.cpp.0008-base` (0008-applied source snapshot = 0009's
  base) and `work/SimpleMtkWlan/hal_mwx/MtkMwx.cpp` (0009-applied generated
  source). [F]

## 14. Conversation record (chronological)

### Pre-compression (paraphrased; detail lives in the phase history)
BT research report → HAL enablement branch → bring-up debugging (invisible
logging → MtkDebugLog discovery) → sniffer wedge found → 0001–0004 debug pack
→ Runs A/B/C/D (dwell, RX-filter) → Run D breakthrough (net80211 ASCAN probe)
→ 0007 delivered. User's last pre-compression message: *"Tell me what else you
need unless you already found a solution"* → answered by 0007 + the Run E
protocol. CONTEXT.md was written at that point (2026-11-12). [F]

### Session 2 (this conversation; user messages verbatim)
1. *"Do I capture the ioreg with the same commands I did for it to produce the
   logs from earlier?"* — answered: yes, same ioreg → `MtkDebugLog` extraction.
2. *"Okay give me the step by step logging the ioreg. I already have the kext
   installed with 0008 patch but I haven't rebooted yet. Give me everything I
   need"* — delivered the dual-snapshot runbook: pre-enable `mtk-a.ioreg` /
   post-enable `mtk-b.ioreg` → `grep -o 'SimpleMtkWlan-mwx: [^"]*' … >
   mwx-a.log / mwx-b.log` → summarize into `mwx-report.txt` (A: interrupts /
   poll top10 / rx process / init rxfilter; B: scan / interrupts / poll last60
   / rx process last30 / delivered+drops / stats last10), plus the
   freeze-recovery recipe of §12.
3. The freeze report (verbatim in §7.1) — 0008's first test hard-froze the
   machine on Wi-Fi enable.
4. *"Here is the 0008 patch file and the frozen kernel log and stream"* —
   uploads received (§7.2).
5. *(Context-window truncation happened here.)* The truncated session analyzed
   the uploads and produced patch 0009 (its authoritative surviving outputs:
   `download/0009-…patch`, `scripts/make_0009.py`, and the 0009 commit message
   quoted in §7.6 — which is the source for the "63 WCL scans / ~20 min grind /
   later boot froze" interpretation).
6. *"Can you put all of our conversation into a CONTEXT2.md? Do not leave out
   any context."* — this document.

## 15. Open questions

1. **[O] Will 0009 stop the machine freezes?** — Run G answers it (§9). This
   is the single pending action.
2. **[O] What exactly kills the machine during off→on enable with 0008?**
   Working hypothesis: repeated WFSYS reloads mid-scan (§7.6). The 0009
   breadcrumbs are designed to name the last completed step if it recurs.
3. **[O] Does the home-channel delta (0008 #1) fix the silent-scan wedge?**
   Untestable until the machine survives an enable; 0008's home channel +
   no-cancel deltas remain active under 0009.
4. **[O] Silent-scan wedge root cause** (Run E blocker): WM fetches
   START_HW_SCAN then dies probabilistically. Candidates: enable/disable churn
   racing the first scan; untuned radio (0008's bet); something else. See §10
   for the RX-side framework once scans survive.
5. **[O] 5 GHz deafness** (Run E scan #5: 27×5 GHz active scan,
   `mdrdy_sum=0`): broken 5 GHz capture/dwell or mis-parsed report — 0008's
   per-channel dump will answer when a scan-done survives.
6. **[O] NIC-cap parse discrepancy**: `streams=1 antenna_mask=0x1` in all Run E
   boots vs Phase-1's `streams=2 antenna_mask=0x3` — re-check the MT7902
   NIC-cap TLV parse against the vendor struct before M4b.
7. **[O] Boot-1 watchdog churn** (§12) — still present; expect it to collapse
   with the scan fix, else becomes its own patch.
8. **[O] Provenance of the branch rebuild** — the series was re-applied as
   individual commits (§2); who/when is unknown (user-side `git am` of the
   mbox is the likely path). No action needed; recorded so old hash references
   don't confuse a fresh session.
9. **[BG, unverified] Exact semantics of `scan_func` bit 0x20** (connac2
   `scan_req_tlv`) — check `mt76_connac_mcu.h` only if it ever matters.

## 16. Resume checklist for the next session

1. Read `download/mt7902-patches/README.md` (stale — update it after the next
   run), then this file.
2. **Ball is with the user: Run G** (§9) — 0009 applied, rebuilt, `mtk_cc=PH`
   only, Wi-Fi off at boot, enable once, dual-snapshot capture; if frozen,
   the breadcrumb grep (§9 step 4) is the deliverable to request.
3. If Run G survives: update README §1/§4/§5 (Run F = freezes, Run G results)
   and this file; then decide 0010 per the §9 decision table.
4. If Run G still freezes: request `frozen2.log` + breadcrumb grep; 0010
   bisects 0008's deltas behind boot-args (home-channel / no-cancel / dump).
5. Do not resume §10 (RX framework) until a scan window is survivable.
6. Never touch M7 (Bluetooth) unless the user asks; never re-open M1–M3
   unless a regression appears; keep every change behind `MWX_HW_MT7902`;
   verify every new patch with `git am` against the local `mtk-fork` HEAD
   (`c3248d3` + 0009) before delivering.
