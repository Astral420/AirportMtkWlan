# CONTEXT.md — MT7902 macOS WiFi driver port (AirportMtkWlan fork)

**Written:** 2026-11-12. This is the compressed working memory of the ongoing
assistant↔user conversation (the session outgrew its context; everything below
was re-verified against the artifacts on disk before writing).
**How to use:** feed this file to a fresh session. The *living* status doc is
`download/mt7902-patches/README.md` — read it first, and update it after every
test run. Tags: **[F]** = fact established in conversation / present on disk ·
**[BG]** = background knowledge, verify before relying · **[O]** = open.

---

## 1. Project identity

- **Goal:** working macOS WiFi driver for **MediaTek MT7902** — WiFi 6, 2x2,
  80 MHz (no 6 GHz), PCIe ID **`14c3:7902`** — in the user's **ASUS Vivobook**
  hackintosh. [F]
- **Combo layout:** WiFi is on PCIe; Bluetooth of this combo is a **separate
  USB device (`0e8d:7902`)** and is **explicitly deferred** by the user
  (milestone M7). BT research artifacts already exist (see §9) — do not resume
  BT unless the user asks. [F]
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

Full chain of the user's local `mtk-fork` (verified via `git log` on
2026-11-12; HEAD = clean tree, 0007 applied): [F]

| Commit | Date | Content |
|---|---|---|
| `37aa87e` | — | upstream `main` (Arxusion) |
| `59e8cf2` | — | plist IDs (`0x790214c3` added to both kext personalities) — history from the bundle |
| `54a636d` | — | full MT7902 HAL enablement — history from the bundle |
| `1fd023b` | 11-10 06:47 | `feat(fw): embed MT7902 firmware blobs (patch + RAM code)` |
| `9b86dda` ("x") | 11-10 19:20 | debug pack **0001–0004 applied by user as one squashed commit** (MtkMwx.cpp only, +164/−11) |
| `56b00ca` | 11-11 06:14 | **0005** `mwx: zero MT7902 scan dwell/timeout to match vendor connac2 values` |
| `8225549` | 11-11 09:41 | **0006** `mwx: configure MT7902 RX filter via MCU SET_RX_FILTER like the vendor` |
| `1b89f21` | 11-11 18:10 | **0007** `mwx: never transmit while the MT7902 firmware scan is running` ← **HEAD, awaiting Run E** |

## 3. Milestone map

| M | Scope | Status |
|---|---|---|
| M1 | PCIe attach / probe | ✅ done (`attach complete`, ASPM quirk applied) |
| M2 | firmware download + MCU boot | ✅ done (patch 119328 B build `20251212032046a`; WM 716944 B build `20251212032127`; chip=0x13; `firmware start ok override=0x00918400`) |
| M3 | DMA rings / buffer mgmt | ✅ done |
| M4a | **scanning** | ⚠️ **in progress — THE current blocker** (sniffer wedge fixed by 0001; scan stall under 0007 test) |
| M4b | association | pending (starts after scan works) |
| M5 | power management | pending |
| M6 | polish / stability | pending |
| M7 | Bluetooth (USB) | ⏸ **deferred by user** |

## 4. Phase history

### Phase 0 — Bluetooth research (done, then deferred)
Delivered `MT7902_Bluetooth_macOS_Research_Report.docx/.pdf`, a
`SimpleMtkBtFw_MT7902_support.patch` (SimpleMtkBtFw is a macOS BT firmware
loader kext; sources vendored under `research/SimpleMtkBtFw`), and extracted
BT firmware `download/firmware/BT_RAM_CODE_MT7902_1_1_hdr.bin`. Linux-side
btusb/btmtk backport patches live in `research/bt-driver-mt7902/`. User then
parked BT to focus on WiFi. [F]

### Phase 1 — MT7902 HAL enablement (M1–M3)
Built branch `mt7902-enablement` (3 commits, §2), delivered as
`download/mt7902-kext/AirportMtkWlan-mt7902.bundle` + `0001-mt7902-enablement-series.mbox`.
Every delta mirrored the vendor Linux driver — no guesswork: [F]
- `MWX_HW_MT7902` keyed off PCI product `0x7902`; `mwx_hw_name()` helper.
- Firmware names `mwx-mt7902_patch_mcu_1_1_hdr` + `mwx-mt7902_ram_code_1`;
  connac-2 download protocol unchanged (patch-semaphore → region scatter → start).
- **DMA topology (the critical one):** MCU-WM commands go to **WFDMA TX ring 15**
  (`MT7902_TXQ_MCU_WM = 15`); MT7902 has **no MCU-WA ring** — *all* MCU events
  (pre/post download + TXS/TX-notify) arrive on the shared event ring RX 0
  (`sc_rxfwdlq`, sized **512**); `sc_rxmcuq` allocated but inert; `MT_INT_RX_DONE_WM2`
  never enabled; WFDMA0 prefetch branched per chip (RX rings 0–3, TX rings 0–6, 15, 16).
- Capabilities 80 MHz-only (160 MHz stays gated to MT7922); 2.4/5 GHz, HT/VHT/HE,
  2 streams from FW capability event. efuse MAC **50:bb:b5:30:d0:d0**;
  caps `2ghz=1 5ghz=1 6ghz=0 streams=2 antenna_mask=0x3`.
- **ASPM L0s/L1 disabled at attach** (MT7902 loses AP sync in L1); boot-arg
  `mtk7902keepaspm=1` restores platform default. Deep sleep never enabled on MT7902.

### Phase 2 — bring-up debugging
Symptom then: `en1` up with a **random MAC** (`0a:68:...`, Apple-invented
because driver reported no hardware address), Wi-Fi menu worked, scans silently
returned nothing (`setSCAN_REQ` returns EINVAL 22 when `ic_state <= S_INIT`).
Driver logging was initially invisible: the mwx HAL does **not** log to the
unified log — `printf` is redefined to `mtk_dbg_log()` into a **128 KB in-kernel
ring buffer** published as the `MtkDebugLog` OSString property on the PCI
provider (`IOPCIEDeviceWrapper`), refreshed ~every 500 ms. → Wrote
`download/MT7902_scan_debug_guide.md` (extraction procedure + failure table).
Subsequent `MtkDebugLog` captures pinned it precisely. [F]

**Sniffer wedge (the first root cause):** descriptor arithmetic showed the WM
consumes `MCU_UNI_CMD_SNIFFER` (`0x20024`, uni = `0x2<<16|cmd`, 12-byte
MT7921-era payload) at descriptor idx 39 and then **stops ACKing and stops
fetching the MCU TX queue entirely**; every later command hits the 3 s timeout
(err 35 = EAGAIN), the watchdog hard-resets, re-inits, and wedges again —
forever; the scan command `0x40003` never reaches firmware. Cross-checked
against mt76: sniffer is monitor-mode-only, never sent during init/start
(mt7925 `__init_hardware` sends none). [F]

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
  dumps `txmcu cpu=/dma=` queue indexes; init aborts on first ACK-waited MCU failure.

### Phase 4 — M4 scan stall (Runs A–D, patches 0005–0007)
After 0001–0004 the sniffer wedge is gone and init completes (with a known
boot-1 churn, §8); scanning became the blocker. Runs (logs in `upload/`, §9): [F]

- **Run A/B** (0001–0004, dwell 120/120/4920): scan request accepted
  (`txmcu cpu=dma=41`), then WM goes silent — interrupts frozen
  (`intr_calls` stuck), `ipkts=0` all boot, no channel hop, no
  `MCU_EVENT_SCAN_DONE`; watchdog hard reset (`DMA stall detected
  (txq_stuck=0 mcu_stuck=28), hard reset`) is the only recovery.
- **0005:** vendor connac2 sends dwell/timeout = 0 (FW defaults); mwx hardcoded
  120/120/4920 → zero them. **Run C: still stalls, same signature.**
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
  `mwx_scan()` sets `ic_state = S_SCAN` itself, then calls the wrapped
  net80211 newstate, which sees `ostate == S_SCAN`, takes the "scan next"
  branch and — because `IEEE80211_F_ASCAN` is set (`ic_flags 0x8803/0x8843` in
  every run) — sends a **wildcard probe request through the normal TX path on
  the current channel while the firmware scan engine is starting**. The
  probe's TxS is the last event the WM ever delivers. Linux mac80211 stops
  every transmission for a whole scan and the vendor driver never transmits
  during hw scan; MT7921 firmware merely tolerates this stray probe, the
  MT7902 firmware does not. [F]

## 5. Patch 0007 (current candidate fix — applied, awaiting Run E)

`download/mt7902-patches/0007-mwx-never-transmit-while-the-MT7902-firmware-scan-is.patch`
(verified `git am` applies clean on top of 0006; already in local HEAD `1b89f21`): [F]
1. In `mwx_newstate_task`: for MT7902, while `MWX_FLAG_SCANNING` is set and
   `IEEE80211_F_ASCAN` is set, **hide `F_ASCAN` around the wrapped newstate
   call** (`ic->ic_flags &= ~IEEE80211_F_ASCAN; sc->sc_newstate(...); restore`),
   so net80211's "scan next" transition transmits nothing.
2. Scan request log line gains `scan_type=` and `probes=` fields.
3. New boot-arg **`mtk7902passive=1`**: keeps the whole scan passive
   (`scan_type=0`, `probe_req_num=0` — exactly what the vendor sends for a
   no-SSID scan); the **bisection lever** to tell a probe-engine wedge apart
   from a channel-hop / RX-delivery wedge. (WCL note: AirportMtkWlan scans use
   probes when macOS asks (`AirportWCL::scanUsesProbes`); `ssid_type 1` =
   wildcard probe, like Linux mt76.)

## 6. Run E protocol + decision tree (what happens next)

Keep boot-args `mtk_cc=PH` only; reboot; capture:
```sh
ioreg -p IOService -l -w0 > /tmp/mtk.ioreg
grep -o 'SimpleMtkWlan-mwx: [^"]*' /tmp/mtk.ioreg > /tmp/mwx.log
grep -E 'scan request|scan done|scan skipped|txseg|tx frame|ipkts' /tmp/mwx.log
```
Expected anchors: `scan request ... scan_type=1 probes=2` (or 0/0 passive) ·
**no `txseg`/`tx frame` after the scan request** (0007 working) ·
`scan done #1 seq=N complete_ch=41 ...` · `ipkts > 0`, networks in the menu ·
no `command .* timeout`, no `mcu_stuck` hard resets. [F]

| Observation | Meaning | Next step |
|---|---|---|
| No TX during scan + `scan done` + networks listed | **M4a done** — host probe was the wedge | association test (M4b) |
| No TX during scan, still frozen (`intr_calls` stuck) | wedge inside WM's probe engine | add `mtk7902passive=1`, repeat → row below |
| `mtk7902passive=1` boots: `scan done` arrives | WM's own probe generation is the wedge (scan request carries no probe IEs where Linux always has them) | next patch builds proper probe IEs / re-enables active scan |
| `mtk7902passive=1` still frozen | channel hop / RX delivery broken | instrument RX data-ring DMA indexes + per-ring interrupt bits (0008 candidate) |
| `scan done` but 0 networks (`probe_sum=0 mdrdy_sum=0`) | scan completes, RX delivery silent | RX-path instrumentation |

## 7. MCU / firmware protocol reference (established in this work)

- **Command encodings:** uni = `0x2<<16|cmd`; ext/CE = `0x4<<16|cmd`. [F]
  - uni: `0x20001`, `0x20002` (init path: add-dev / STA_REC), `0x20024`
    **SNIFFER** — wedges MT7902 WM during init (now skipped).
  - ext/CE: `0x40003` **START_HW_SCAN** (~1186 B scan request TLV payload),
    `0x4000a` **SET_RX_FILTER** (68-byte payload), `0x4001d` (set tx,
    fire-and-forget), `0x4005d` (rate/txpower flood, fire-and-forget),
    `MCU_CE_CMD_GET_NIC_CAPAB` (carries `MT_NIC_CAP_MAC_ADDR` → `sc_lladdr`).
  - Bare IDs like `0x46ed` appear in the init path (seen timing out in early logs).
- **Events:** `MCU_EVENT_SCAN_DONE` (expected at scan end),
  `MCU_EVENT_COREDUMP = 0xf0`, `MCU_EXT_EVENT_ASSERT_DUMP = 0x23`. One
  **unsolicited `seq=0` event ~117 ms after `0x20002`** in early runs remains
  unidentified (0003's `evt id=` logging was built to name it). [F]
- **Scan request fields** (driver's own log line): `seq channels=41 2g=14
  5g=27 primary=32 ext=9` — 41 channels split into the 32-entry primary list +
  9-entry extension list, exactly like the vendor (`channels_num=32`,
  `ext_channels_num=9`); `timeout_value`, `channel_dwell_time`,
  `channel_min_dwell_time` (vendor sends 0/0/0 = FW defaults), `scan_func`
  (constant `0x00000020` in **every** run — mwx's fixed value, not modified by
  our patches; connac2 `scan_req_tlv` field, semantics in
  `mt76_connac_mcu.h` if ever relevant), `scan_type`, `probe_req_num`,
  `ssid_type=0x1`. [F]
- **Watchdog:** `DMA stall detected (txq_stuck=0 mcu_stuck=N), hard reset` →
  firmware reload; every wedge so far recovered cleanly via hard reset. [F]
- **Error codes:** 35 = EAGAIN (MCU cmd timeout), 60 = ETIMEDOUT (shim may
  surface as EIO), 22 = EINVAL (`setSCAN_REQ` rejection in S_INIT), `e=14`
  bad-seq event after `0x20002` observed and harmless (`add dev ok`). [F]

## 8. Environment, conventions, known non-issues

- **User / locale:** Philippines (`mtk_cc=PH` country-code boot-arg; keep ONLY
  this boot-arg during tests unless a diagnostic arg is being bisected).
  Conversation is mixed English/Chinese; driver code/comments English; replies
  in the user's language. Timezone Asia/Manila. [F]
- **Build:** `./build-macos.sh Release AirportMtkWlan` (`AIRPORT_OS=tahoe`
  (macOS 26) default, `sequoia` (15.2+) alternative); SimpleMtkWlan and
  AirportMtkWlan share the edited sources, one build covers both. [F]
- **Log capture:** ioreg → `MtkDebugLog` OSString on `IOPCIEDeviceWrapper` →
  `grep -o 'SimpleMtkWlan-mwx: [^"]*'`. Driver logs are NOT in the unified log.
  Toggle Wi-Fi OFF→ON to re-run `mwx_init_hw → mwx_preinit` (`sc_fw_loaded=0`)
  and refresh the ring buffer. [F]
- **Known non-issues (do not re-litigate):** AzureWave subsystem ID `1a3b:6040`
  shown as "Card Type" in system_profiler is the subsystem, not the device —
  never add it to the plist; `"Firmware Version: itlwm: 2.0.01fd023b fw: MT7902"`
  is a cosmetic string (`AirportItlwmV2.cpp:1102` + `mwx_hw_name()`), proves
  nothing about FW state; Apple MAC randomization on Wi-Fi re-enable is
  normal (real MAC `50:bb:b5:30:d0:d0` comes from efuse at preinit). [F]
- **Boot-1 churn (known residual):** the first boot of a session still costs
  one watchdog hard reset (init wedge — early logs show it at `0x20002`
  STA_REC, `txmcu cpu=41 dma=41`, "wm fetched the cmd but never answered");
  the watchdog recovers cleanly and the second boot gets a fair scan attempt.
  Expected to collapse once the scan wedge is fixed; if it persists, the
  cancel-scan path becomes its own patch. [F]
- **Patch generation:** patches are produced by `scripts/gen_patch_000N.py`
  (0005, 0006, 0007 exist) against `/home/z/my-project/mtk-fork`. [F]

## 9. Artifact inventory (what survives on disk)

`/home/z/my-project/` — [F]
- `download/mt7902-patches/` — **the active deliverable set**: `0001`–`0007`
  patches + `README.md` (living status doc, last updated after Run D 2026-11-11).
- `download/mt7902-kext/` — prebuilt `AirportMtkWlan-mt7902.bundle`,
  `0001-mt7902-enablement-series.mbox`, embedded FW blobs + `gen_fw_blobs.py`,
  `README-MT7902.md` (HAL enablement details), `diffstat.txt`.
- `download/MT7902_scan_debug_guide.md` — bring-up-era debug guide (ioreg /
  MtkDebugLog extraction, failure-interpretation table).
- `download/mt7902_hal_patch_pack_v1.md` — 0001–0004 rationale + evidence.
- `download/MT7902_Bluetooth_macOS_Research_Report.docx/.pdf`,
  `download/SimpleMtkBtFw_MT7902_support.patch`,
  `download/firmware/BT_RAM_CODE_MT7902_1_1_hdr.bin` — BT work (deferred).
- `upload/` — user test logs: `mtk.ioreg` + `mwx.log` (**Run D**, definitive
  stall capture: dwell=0, `mcu tx cmd=0x0004000a`, `init rxfilter mcu enable
  rv=0`, `scan skipped: interface not running` present); the two near-identical
  `Pasted Content_1794335063595/_1794335165154.txt` (scan-stall era, dwell=120
  — Run A/B); `Pasted Content_1794333307799.txt` (pre-0001 sniffer-wedge era:
  `command 20024 timeout` cascades across two boots); `mtk_debug.log`
  (post-0001 boot-1 wedge at `0x20002` + boot-2 scan attempt, dwell=120).
  Run-letter mapping for the pre-0005 files is approximate (compressed out).
- `mtk-fork/` — user's working clone (HEAD `1b89f21`, clean, all 7 patches in).
- `research/AirportMtkWlan` — upstream clone (Arxusion, `main` @ `37aa87e`).
- `mt7902-linux-ref/` — vendor-based Linux reference driver + MT7902 FW bins;
  key files `src/mt7902/{mcu.c,mcu.h,pci_mcu.c,main.c,init.c,pci.c,mac.c,regs.h}`.
- `research/` — `SimpleMtkBtFw` (macOS BT FW-loader kext source),
  `bt-driver-mt7902/` (Linux btusb/btmtk backport), `mt7921_pci.c`,
  `gh_mtk.json`, `BrcmPatchRAM`.
- `scripts/` — patch generators (`gen_patch_0005/0006/0007.py`,
  `gen_mwx_patches.py`, `apply_mt7902_edits.py`), FW tooling (`parse_mtk_fw.py`,
  `verify_fw.py`, `gen_fw_blobs.py`), BT (`make_mtk_bt_patch.py`,
  `gen_bt_report.js`), doc helpers.

## 10. Open questions

1. **[O] Does 0007 fix the scan stall?** — the single pending item; answer =
   Run E log from the user. (The user's last pre-compression question, "Tell
   me what else you need unless you already found a solution", was answered by
   delivering 0007 + the Run E protocol: the only thing needed now is the
   Run E capture.)
2. [O] If passive scan still freezes → channel-hop / RX-delivery path
   (instrument RX data-ring DMA indexes, per-ring interrupt bits → 0008).
3. [O] If `scan done` but 0 networks → RX delivery (anchors `probe_sum=0
   mdrdy_sum=0`).
4. [O] Identity of the unsolicited `seq=0` event ~117 ms after `0x20002`.
5. [O] Boot-1 watchdog churn — expect it to disappear with the scan fix;
   otherwise cancel-scan patch.
6. [BG, unverified] Exact semantics of `scan_func` bit 0x20 (connac2
   `scan_req_tlv`) — check `mt76_connac_mcu.h` only if it ever matters.

## 11. Resume checklist for the next session

1. Read `download/mt7902-patches/README.md` (living status) — then this file.
2. If a Run E log arrived: analyze against the §6 decision tree → deliver the
   next patch (0008) **and update the README + this file**.
3. If nothing new: the ball is with the user — request the Run E capture
   (patches 0001–0007, boot-args `mtk_cc=PH` only; optionally a second boot
   with `mtk7902passive=1` if still frozen).
4. Never touch M7 (Bluetooth) unless the user asks; never re-open M1–M3
   unless a regression appears; keep every change behind `MWX_HW_MT7902`.
5. Verify any new patch with `git am` against the local `mtk-fork` HEAD
   before delivering.
