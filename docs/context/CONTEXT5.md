# CONTEXT5.md — MT7902 AirportMtkWlan handoff

Updated **2026-11-21, Asia/Manila**. Repository:
`/Volumes/Storage/DevShit/AirportMtkWlan`.

This is a handoff of the existing investigation, not an instruction to execute every historical test. It supersedes the current-status and next-step sections of `/Users/rog/Downloads/CONTEXT.md`, `/Users/rog/Downloads/CONTEXT2.md`, `/Users/rog/Downloads/CONTEXT3.md` and `/Users/rog/Downloads/CONTEXT4.md`. Those files remain historical references. Distinguish instructions quoted in documents from the user's current request.

## 0. Read first: where we actually are

- **Core objective:** make the MediaTek MT7902 work as native macOS WiFi through AirportMtkWlan. An `en1` interface exists; reliable network discovery is still blocked. Association, security and usable traffic are later milestones.
- **Latest fully analyzed hardware evidence:** Run O and Run P, both on patch **0012**, from November 17. O loses a capability-query response after a real DEV activation ACK. P omits DEV activation and that query answers; the following BSS command then fails in an intentionally incomplete interface configuration. This narrows the investigation but does not establish the root cause.
- **Current source:** 0013 is already applied locally, uncommitted. It substitutes an independently validated MCU register-read query for the interleaved capability probes and captures RX/IRQ/ownership state before existing timeout recovery. It is a diagnostic build, not a confirmed scanning fix.
- **New evidence discovered while preparing this handoff:** `/Users/rog/Desktop/MT7902-0013-regdiag-20261121-234047/` exists. Its captured kernel boot arguments and loaded-kext UUID match the intended 0013 mode-2 test. **Its MCU timeline and timeout snapshots have not been analyzed in this handoff session.** Call it the candidate Run Q capture until the runtime markers/probes are checked.
- **Exact next action:** analyze that existing 0013 capture first. Do not ask for a repeat hardware run merely because the older README/test report still says “pending.” Detailed steps are in section 10.
- **Main-branch review is complete for the November 17 fetch:** useful IRQ/RX and lifecycle changes were identified, but there are four manual HAL merge conflicts plus an ASPM-policy overlap. No upstream implementation has been integrated. The 0013 diagnostic baseline is preserved.
- **Artifact availability checked November 21:** the 0013 Tahoe kext bundle and patch are present and hash-verified. The previously documented 0013 ZIP is absent. Do not send its old archive link as if it exists.

## 1. Core objective, constraints and hardware

The immediate milestone is **M4a: reliable requested scans and network discovery**, followed by stable association, authentication/encryption, data transfer, reconnect and power transitions. Bluetooth is a separate USB function and remains deferred. Some historical Run E scans completed and delivered two beacons; that establishes that parts of scanning/RX have worked, not that scanning is reliable or that WiFi is almost finished. Do not invent a completion percentage or ETA.

The actual machine under test is:

| Item | Known identity |
|---|---|
| CPU / platform | AMD Ryzen 7 7700; ASUS B650M AYW-WiFi; 32 GB DDR5 |
| WiFi PCI ID | `14c3:7902` |
| Subsystem ID | `1a3b:6040` |
| Captured macOS version | macOS 26.5.2, build `25F84` (Tahoe); historical capture identity, not a new live OS query |
| Factory MAC | `50:bb:b5:30:d0:d0`; preserve legitimate private-MAC reconfiguration |
| Existing interface | `en1` |

Older context descriptions of an ASUS Vivobook do **not** describe this test machine.

The user's persistent explicit rule is **NO FILE DELETION IN ANY DIRECTORY**. Preserve original captures, source changes, binaries, patches, failed attempts and generated evidence. The assistant may tell the user what to delete, but must not delete it. Do not use `rm`, `unlink`, `rmtree`, destructive Git cleanup/reset, or temporary-directory workflows that delete their contents automatically. New evidence/build directories should be unique and retained. Do not run `/Volumes/Storage/DevShit/AirportMtkWlan/build-macos.sh` or `/Volumes/Storage/DevShit/AirportMtkWlan/tests/run-all.sh` as written: they contain cleanup commands. Prepared preserve-build scripts are available.

The established workflow has the user install the kext, change boot arguments and perform reboots/hardware tests manually; the assistant investigates source/logs and prepares reviewable builds. No installed kext, EFI, NVRAM value or boot configuration was changed during the source/build/upstream review work. The current user request is to save this handoff, not to install or merge anything.

## 2. Architecture and decisions retained

### Native macOS frontend and chip-specific HAL

- Native IO80211/Skywalk/WCL frontend: `/Volumes/Storage/DevShit/AirportMtkWlan/AirportMtkWlan/`.
- Shared, OpenBSD-mwx-derived HAL: `/Volumes/Storage/DevShit/AirportMtkWlan/SimpleMtkWlan/hal_mwx/MtkMwx.cpp`.
- Register/wire definitions: `/Volumes/Storage/DevShit/AirportMtkWlan/SimpleMtkWlan/hal_mwx/if_mwxreg.h`.
- The alternate SimpleMtkWlan frontend shares the HAL. Keep MT7902 behavior gated by `MWX_HW_MT7902` and retain other-chip/non-WCL behavior where applicable.
- Treat MT7902 as a **connac2 / mt7921-family device with MT7902 quirks**. Old comments are not grounds for adopting connac3 wire structures.

### Transport topology to preserve

| Function | Current MT7902 mapping |
|---|---|
| WM MCU TX | Ring 15; base `0x000d43f0` |
| MCU events / firmware-download RX | Shared RX0, `sc_rxfwdlq`, 512 descriptors; base `0x000d4500` |
| Separate MCU RX queue | `sc_rxmcuq` inactive for this mapping |
| Secondary WM completion | Disabled |
| Data RX | `sc_rxq`; base `0x000d4520`; interrupt bit 2 |

There is no WA firmware path here. The implemented prefetch layout and shared event-ring dispatch are intentional. Do not overwrite them with another chip's mapping while importing IRQ improvements. PCIe attach, firmware boot and parts of DMA transport have worked; overall MCU reliability is still unproven.

### Power, startup and scan policy

- MT7902 endpoint ASPM L0s/L1 are disabled by the existing helper; `mtk7902keepaspm=1` preserves the original endpoint settings. Runtime/deep sleep is disabled for MT7902. Upstream's broader ASPM helper is not integrated; see section 6 before adopting it.
- 0010 validates the initial/home channel, including `IEEE80211_CHAN_ANYC == NULL`, and bounds scan-completion diagnostics.
- Initial home tuning is disabled by default (`mtk7902nohome=1` for current diagnostics). `mtk7902nohome=0` is a diagnostic control, not the recommended baseline.
- 0011 defers the unsolicited initial hardware scan until a real WCL scan/join request. Keep this request gate; do not restore startup overlap casually.
- Keep 0007 host scan-probe suppression and the MT7902 rule not to send scan cancel after scan-done.
- The MT7902 **scan watchdog is opt-in** (`mtk7902scanwd=1`) and stays off in current tests. The older DMA/firmware recovery watchdog is separate and can still reset the device.
- Do not force the factory MAC or suppress normal private-MAC changes to hide a lifecycle problem.

### Firmware and capability interpretation

Embedded firmware keys are `mwx-mt7902_patch_mcu_1_1_hdr` and `mwx-mt7902_ram_code_1`.

| Blob | Size / build | SHA-256 |
|---|---|---|
| Patch | 119,328 bytes; `20251212032046a` | `d73ba9e982f781221a2b9f10c42031f20a9dce046929fc0d55c791a417efe30a` |
| WM RAM | 716,944 bytes; `20251212032127`; override `0x00918400` | `b5958ac72c71fb8405e080f52d378d02b484812b9f1010c8843727056bbfc998` |

Firmware was previously verified byte-for-byte against official linux-firmware and the original reference. Audit details are in `/Volumes/Storage/DevShit/AirportMtkWlan/mt7902-patches/MT7902-0011-runK-investigation.md` and its retained manifests; the current investigation does not justify replacing firmware speculatively.

Capability logs include `2ghz=1`, `5ghz=2`, `6ghz=1`, `nss=1`, antenna mask 1. These raw fields do not prove two streams or physical 6 GHz support. Capability advertisement deserves later review; do not turn it into a competing diagnosis before restoring MCU execution.

## 3. Repository, Git state and exact identities

Verified during this handoff:

```text
Working directory: /Volumes/Storage/DevShit/AirportMtkWlan
Origin:            git@github.com:Astral420/AirportMtkWlan.git
Branch:            mt7902-enablement
HEAD:              430c9a5121ac36b2fcaaa49f6e47eed5aba0617c
origin/main:       3526eb7f1c7fbbe6fe80a7196d2981f6726d314f
Shared base:       37aa87eecf9fd2246c0f4ef9879416afa396a105
```

`origin/main` is the locally stored result of the **November 17 fetch**, not a claim that the remote is unchanged on November 21. The fetch used no pruning/tag update/automatic maintenance. Both Astral420's fork and Arxusion's upstream main agreed at that time.

HEAD is patch 0009. **The active working source already contains 0010, 0011, 0012 and 0013, uncommitted.** Their patch files are snapshots for separate earlier baselines. Do not apply them again here, and do not equate HEAD with the tested source.

Tracked modifications currently are:

- `/Volumes/Storage/DevShit/AirportMtkWlan/SimpleMtkWlan/hal_mwx/MtkMwx.cpp` — accumulated 0010–0013 work.
- `/Volumes/Storage/DevShit/AirportMtkWlan/tests/scan/generate.rb` — previously updated scan-test stubs for MT7902 fields/timing.

Important untracked content includes patches 0008–0013, investigation/procedure Markdown files, the living README, all of `/Volumes/Storage/DevShit/AirportMtkWlan/research/`, all of `/Volumes/Storage/DevShit/AirportMtkWlan/tests/mt7902/`, and `/Volumes/Storage/DevShit/AirportMtkWlan/mtk-a.ioreg`. Untracked does not mean disposable. No commit, real merge, rebase, `git am` or push was performed by this investigation/review.

Current SHA-256 values, rechecked November 21:

```text
HAL MtkMwx.cpp:
c4dae592ba3ec5e38e85e9ff181531e8bf632bb275816ba4885f1ffcbc7ec99f

tests/scan/generate.rb:
f0cfdb76a4af91d93312a9a4d045685d0e2aa4cda5698a01743b12d9e18ed4cf

tests/mt7902/test-mcu-phase-diagnostics.py:
613d7191de142b3e8a5c1717a2e578f56efa930288e058d3af4454621b815148

tests/mt7902/test-mcu-timeout-snapshot.py:
7af14ee5d8b585b769062fd0d623c01b17638c0f75c48b7a2706543b91d9a4f9
```

## 4. Essential diagnosis history and completed controls

### Before 0012

| Change / run | Result to retain |
|---|---|
| 0001 | Skip init sniffer after progress stopped around that command; not proof that every UNI command is unsupported. |
| 0002 | Added command-skip bisection. Skipped commands report fabricated success; verify actual runtime omission. |
| 0003–0004 | Added event/body diagnostics and queue indexes on timeout. |
| 0005 | Zero scan timing fields alone did not solve the failure. |
| 0006 | Added the 68-byte RX-filter MCU contract; it alone did not solve the failure. |
| 0007 / Run E | Suppressing host scan probes allowed some completed scans/beacons; intermittent silent-scan/MCU stalls remained. |
| 0008–0009 | Home-tune/recovery changes coincided with enable freezes; gating scan watchdog alone did not solve them. |
| 0010 / Run H | Host sanitizer reproduced a NULL initial-channel dereference and an out-of-bounds scan diagnostic; both fixed. User could enable without the immediate freeze. The next blocker was CHANNEL_SWITCH timeout. Do not keep calling watchdog recovery the proven freeze cause. |
| 0011 / Runs I–J | Initial scan gated by real requests. J's BSS deactivation failure happened with `scanning=0`, so this is not simply startup scan overlap. |
| Run K | The intended single-number RX-filter skip did not activate because of boot-argument parsing; it is not a valid omission test. |
| Run L | Trailing-comma RX-filter-only skip verified on hardware; failure remained. |
| Run M | EDCA-only omission verified; failure remained. |
| Run N | Both EDCA and RX filter omitted; failure remained. These four configurations are already completed, not the next tests. |

In N, the first BSS-disable timeout reached TX 39/39. Later requested scans stalled unfetched at 39/38 for roughly 22–23 seconds before legacy recovery; no frames arrived. Last-successful activation ACK or matching DMA indexes do not establish continuing firmware health.

The boot-argument trap is important: `PE_parse_boot_argn` converts an all-numeric token even when the destination is a character buffer. `mtk_skip=0x4000a` therefore did not produce the intended textual list. **`mtk_skip=0x4000a,`** is the confirmed workaround; use a single comma-separated skip token and verify runtime registration/submission markers. Boot-state changes also matter: earlier tests booted WiFi ON, later isolation tests booted OFF and enabled once after a delay. Do not attribute behavior changes solely to patch number across those different lifecycles.

### 0012 and Run O: configured DEV, capability query fails

Original capture: `/Users/rog/Desktop/MT7902-0012-mcudiag-20261117-130441/`.

Loaded UUID: `B8248EF0-41BF-3FFD-8257-C991C2D79AEE`.
Arguments included `mtk_cc=PH mtk7902nohome=1 mtk_skip=0x4001d,0x4000a, mtk7902mcudiag=1`.

0012 adds opt-in phase capability queries and actual DEV/BSS body/status logging. It also fixes the MT7902 `rv < 0` mistake: Darwin's wait error 35 is **positive**, so activation must stop on nonzero failure instead of cascading into the next command. Successful host waiting is not by itself a successful firmware return status.

First enable / firmware instance:

| Uptime | Observation |
|---|---|
| 247.163 | First enable begins. |
| 247.170 | Before-DEV query begins at TX 36/17. |
| 247.200 | Real capability reply: sequence 7, 500 bytes, TX 37/37, 12 events. |
| 247.200 | DEV `0x20001`, sequence 8, 16-byte body: `0000000000000c00010050bbb530d0d0`. |
| 247.309 | DEV ACK: host `rv=0`, firmware status 0, TX 38/38, 13 events. |
| 250.309 | Following capability query, sequence 9, times out: `rv=35`, length 0, TX 39/39, still 13 events. |
| 253.310 | Soft MAC-enable retry also times out at 41/39. |

No BSS, EDCA, RX-filter call, channel tune, hardware scan or scan cancel was submitted on that first enable. This places O's failure before the scan engine and before BSS teardown. Cumulative outcome: two timeouts, zero scans/frames, one firmware start, no logged hard-watchdog reset. c/d driver logs are identical (237 lines, 19,220 bytes; last log uptime 284.393).

The DEV body was reproduced using the actual pinned Linux C builder under ASan/UBSan and matches. That is a host-side body comparison, not a captured DMA wire image or proof of correct firmware state. O lacks first-timeout RX descriptor/IRQ snapshots, so a firmware failure and a stranded host reply cannot yet be distinguished.

### Run P: DEV deliberately omitted, the next capability query answers

Original capture: `/Users/rog/Desktop/MT7902-0012-skipdev-control-20261117-133632/`.

Same 0012 UUID, but `mtk_skip=0x4001d,0x4000a,0x20001,` and diagnostic mode 1. DEV omission is verified by an explicit runtime skip, no normal DEV transmission and unchanged TX producer.

| Uptime | Observation |
|---|---|
| 204.671 | First enable begins. |
| 204.710 | Before-DEV capability query succeeds: sequence 7, 500 bytes, TX 37/37, 12 events. |
| 204.710 | DEV sequence 8 is skipped; its reported status 0 is fabricated. |
| 204.821 | After-DEV capability query genuinely succeeds: sequence 9, 500-byte `0xec` reply, TX 38/38, 13 events. |
| 204.821 | BSS `0x20002`, sequence 10, 36-byte body, sent without actual DEV setup. |
| 207.821 | BSS wait times out: `rv=35`, TX 39/39. `fw_status=0xffffffff` is an unfilled sentinel, not a returned rejection. |
| 210.822 | Soft MAC-enable retry times out at 41/39. |

Cumulative outcome: one DEV skip, one BSS submission, two timeouts, no scans/frames, one firmware start, no logged hard-watchdog reset. b/c/d driver logs are identical (238 lines, 19,505 bytes, last uptime 210.822).

P strengthens a DEV-activation or DEV/query-interaction hypothesis. It proves the third capability query and sequence 9 can answer. **Its later BSS failure is not a valid comparison for a normally configured interface because DEV was omitted.** It does not prove bad WCID, universally broken BSS or a need to replace all UNI setup with EXT.

O/P both stopped at event count 13 / TX consumer 39, but comparison with H/I/J/L/M/N found 14 received events and K found 23 before their first failure. There is no established fixed “14th event” or ring-slot limit. Unsolicited BSS-absence events also make total event count different from command-response count.

## 5. What 0013 changes, and what remains unproven

Mode selection:

| Boot argument | Behavior |
|---|---|
| `mtk7902mcudiag=0` | Phase probes off. |
| `mtk7902mcudiag=1` | Retains 0012's capability-query probes for comparison. |
| `mtk7902mcudiag=2` | Independent read-only MCU register query plus bounded timeout snapshots. |

Mode 2 uses `MCU_CE_QUERY_REG_READ = 0x500c0` with an eight-byte `{address=0x70010200, value=0}` body. The QUERY bit is set; it is not a register write. Direct MMIO must first provide a valid MT7902 chip ID. A successful query requires at least eight reply bytes, the echoed address and a value matching that independently read chip ID. Missing, skipped, short or mismatched replies fail the checkpoint. The diagnostic owns/frees its reply without reparsing capabilities or changing MAC state.

The reference implements this query contract, and this port already defines/parses it. **Actual support on this PCIe firmware was still unvalidated when 0013 was prepared.** The before-DEV query is the essential support control; inspect the new capture before asserting it works.

Both actual MCU wait timeout paths take a snapshot before scheduling existing recovery, in mode 2 on a nonsuspended MT7902. The first four waits per firmware instance capture:

- HOST interrupt status/enable, software interrupt mask, WFDMA global configuration, ownership and MCU interrupt state;
- hardware and host TX/event producer-consumer indexes;
- a bounds-checked event-consumer descriptor (`buf0`, control, `buf1`, info) and whether its host buffer exists.

These diagnostics do not acknowledge interrupts, drain events, alter ownership, write descriptors or introduce a new reset policy. Fields are sequential reads, not an atomic hardware image. DEV/BSS bodies, firmware, ring topology, MAC choice and SET_RX_PATH behavior are unchanged. The scan watchdog stays off.

The existing station-init SET_RX_PATH call remains under `#if 0` in both our source and fetched main. This is a source discrepancy worth retaining, not an established root cause. No SET_RX_PATH or EXT-conversion experiment was applied.

## 6. Main-branch fetch and compatibility review

The user asked to fetch main and identify useful changes/merge problems. This was done on November 17 without integrating changes into the live source.

Detailed report:
`/Volumes/Storage/DevShit/AirportMtkWlan/mt7902-patches/MT7902-main-3526eb7-compatibility-review.md`.

Evidence directory:
`/Volumes/Storage/DevShit/AirportMtkWlan/research/main-compatibility-20261117-162332/`.

From shared base `37aa87e` to fetched main `3526eb7`: 21 commits including two merges, 132 changed/added files, 108,751 added lines; 84,689 additions are under Bluetooth. Much of the apparent size does not address this WiFi MCU blocker.

### Actual merge applicability

Both committed HEAD and a snapshot of the **actual 0013 candidate plus tracked changes and five untracked MT7902 test/fixture files** were simulated using an alternate index and `git merge-tree --write-tree`. No live index/branch/source checkout was replaced, and no synthetic commit was required.

Only the HAL file has content conflicts, with **four blocks** in the current candidate:

| Area | Required preservation/resolution |
|---|---|
| `mwx_stop()` | Upstream teardown error/reset marking plus our MT7902 no-deep-sleep guard. |
| Start of `mwx_intr()` | Upstream forced pending work, masked-status handling, posted-write flush/recheck plus our scan diagnostics. |
| RX dispatch in `mwx_intr()` | New boolean/budget/pending-work interface plus MT7902 shared RX0 mapping. |
| `mt7921_mcu_scan_event()` | Upstream robust local completion/flag handling plus MT7902 no-cancel-after-done rule. |

Other files merge textually; no untracked path collides with a tracked main path. That does not establish compilation or hardware correctness. An ordinary in-place merge would also encounter the dirty HAL, which must be preserved.

**Semantic conflict outside the markers:** automatic merging leaves both our one-argument and upstream's two-argument ASPM helpers, with both attach calls. `mtk7902keepaspm=1` and upstream `-mtkallowaspm` would each fail to control the other helper. Consolidate policy explicitly. Preserve upstream's AMD-parent-bridge protection if adopting the broader helper; our current helper changes the endpoint only.

Useful simulation IDs, also recorded in the evidence JSON:

```text
Current candidate tree:              5ba1929d31b7b98b2ae1c03fd6d69e1e99eca9eb
Conflicted candidate/main tree:      0bdb2e4fcc712ff82bf1cf6630c56f5e1054a77e
Conflicted committed-HEAD/main tree: d28ca0755b09f1d883f88d150ad7acb388d56647
```

### Ranked backport candidates

1. **IRQ/MSI rearm, bounded RX draining and pending-work timer** (`3176c02`, `485d6a8`). Strongest current candidate: recheck pending status after restoring/flushing interrupt enable and reschedule unfinished RX work. Preserve TX15/RX0 mapping. Port the connected dequeue/boolean return/pending-work/1 ms timer initialization and cancellation together.
2. **Failed-teardown / warm-enable recovery** (`e4a304a` and surrounding lifecycle work). Mark failed firmware unusable, force hard recovery where required and allow a bounded reload/retry. Useful because our captures soft-retry a failed `fw_loaded=1` instance. Recovery correctness does not prove prevention of the first fault; retain deep-sleep exclusions.
3. **Ownership and AMD-safe ASPM** (`eee2ac7de3c47cddfd36525381d6867daa167141`). Avoid unnecessary firmware-own handoff, use a 500 ms driver-own wait, protect AMD parent bridges. Our attach already works; this is not proof that the old freeze was ASPM.
4. **WCL power/watchdog/scan-request handling** (`7b8a6fb`, `c786560`, `fe9db22`, `e4a304a`). Keep hardware awake across radio toggles, serialize watchdog work with short retry, respect requested channel batches and replay cache. Preserve the 0011 initial-scan gate. O/P fail before scanning, so these are not a demonstrated direct cure.
5. **MSI capability-offset initialization/guards** (`3526eb7`). Useful attach hardening; current captures already establish MSI setup.
6. **Data DMA/A-MSDU/BA fixes** (`9bb12aec5eb53d646ef0cf2a152ec90a111c187f`). Cacheable contiguous 32-bit bounce buffers, aggregate length/ownership, 2 ms aggregation timeout, TX WTBL BA ordering. Mainly useful once association/data can be tested; upstream hardware validation was MT7922/AMD, not MT7902.
7. **Stream/rate/EDCA/Tahoe LQM improvements.** Later association stability; retain real one-stream capabilities and do not repeat the already completed EDCA omission experiment.
8. **Optional MTK_PERF diagnostics** (`fc6c621`). Default off; matching source/build dependencies are needed when enabled.

AWDL default changes, AirDrop/Instant Hotspot, Bluetooth and installer/UI additions should stay outside the current fault-isolation patch. Fetched main has no examined MT7902 WiFi enablement/firmware matching: installing stock upstream would lose our support. Main still has `rv < 0` in the relevant UNI activation path, ignores a HAL re-enable return in `setHardwareAddress()`, and leaves SET_RX_PATH disabled; it does not provide a demonstrated new MT7902 activation contract.

### What was tested about upstream

A focused ASan/UBSan comparison extracts the actual current 0013 and fetched-main handlers. It models an MT7902 RX0 event arriving on HOST_INT_ENA restore without assuming another callback. Current code leaves the WM event pending; main rechecks and drains it. This demonstrates a **host-modeled robustness gap**, not the hardware cause of O/P. The new 0013 snapshots are important precisely because the old captures lacked that evidence.

Reproduction:
`/Volumes/Storage/DevShit/AirportMtkWlan/research/main-compatibility-20261117-162332/check-msi-rearm-comparison.py`.

Copied-upstream throughput and lifecycle host suites also passed ASan/UBSan. A combined MT7902/main kext has **not** been merged, built or hardware-tested. There is no 0014 implementation in the reviewed current state. Recommended first integration, after analyzing the baseline capture, is a focused IRQ/RX package with its dependencies and a distinct binary, followed separately by recovery/ownership/WCL improvements. A complete merge needs four manual resolutions, explicit ASPM policy and fresh validation.

## 7. Files created or modified: useful inventory

All repository paths below are under the active checkout, not installed EFI copies.

### Production source and host checks

| File | Purpose / state |
|---|---|
| `/Volumes/Storage/DevShit/AirportMtkWlan/SimpleMtkWlan/hal_mwx/MtkMwx.cpp` | Only tracked production source modified in the recent 0010–0013 work: channel/bounds safety, request-gated scan, MCU phase/error diagnostics, register probe and timeout snapshots. |
| `/Volumes/Storage/DevShit/AirportMtkWlan/tests/scan/generate.rb` | Existing scan test stub updates; retained as a tracked modification. |
| `/Volumes/Storage/DevShit/AirportMtkWlan/tests/mt7902/test-enable-safety.py` | Actual-function sanitizer reproduction/fix coverage for the NULL channel and diagnostic bounds. |
| `/Volumes/Storage/DevShit/AirportMtkWlan/tests/mt7902/test-scan-request-lifecycle.py` | Initial-scan request gating/lifecycle checks. |
| `/Volumes/Storage/DevShit/AirportMtkWlan/tests/mt7902/test-mcu-phase-diagnostics.py` | 0012/0013 actual probes/callers, firmware/host failures, reply ownership, both modes and 36 baseline DEV/BSS payload comparisons. |
| `/Volumes/Storage/DevShit/AirportMtkWlan/tests/mt7902/test-mcu-timeout-snapshot.py` | Actual snapshot and both wait functions: gates/bounds/read-only behavior, four-snapshot cap and snapshot-before-reset ordering. |
| `/Volumes/Storage/DevShit/AirportMtkWlan/tests/mt7902/fixtures/0011-mcu-add-dev.cpp` | Retained payload-comparison baseline; do not update it to mirror the new implementation. |

### Patches and reports

- `/Volumes/Storage/DevShit/AirportMtkWlan/mt7902-patches/README.md` — living status/index; last edited November 17. Its “install 0013 / pending” language predates the newly discovered capture and must be reconciled after analysis, not treated as proof testing has not happened.
- `/Volumes/Storage/DevShit/AirportMtkWlan/mt7902-patches/0010-mwx-validate-initial-channel-and-bound-scan-diagnostics.patch` — safety fix snapshot.
- `/Volumes/Storage/DevShit/AirportMtkWlan/mt7902-patches/0011-mwx-defer-initial-MT7902-WCL-scan-until-requested.patch` — requested-scan gating snapshot.
- `/Volumes/Storage/DevShit/AirportMtkWlan/mt7902-patches/0012-mwx-trace-MT7902-MCU-phases-and-stop-on-Darwin-errors.patch` — phase/status diagnostics and positive-error handling.
- `/Volumes/Storage/DevShit/AirportMtkWlan/mt7902-patches/0013-mwx-probe-MT7902-registers-and-snapshot-MCU-timeouts.patch` — 0013 source/tests snapshot **against 0012**, already applied here. Its zero From ID is patch metadata, not a real commit object.
- `/Volumes/Storage/DevShit/AirportMtkWlan/mt7902-patches/MT7902-0012-runO-investigation.md` — configured-device failure, captured body comparison and expanded source research.
- `/Volumes/Storage/DevShit/AirportMtkWlan/mt7902-patches/MT7902-0012-runP-and-0013-investigation.md` — valid DEV omission result, event-count comparison, 0013 design/validation/artifacts.
- `/Volumes/Storage/DevShit/AirportMtkWlan/mt7902-patches/MT7902-0012-test.md` and `/Volumes/Storage/DevShit/AirportMtkWlan/mt7902-patches/MT7902-0012-skipdev-control-test.md` — completed O/P procedures, not pending instructions.
- `/Volumes/Storage/DevShit/AirportMtkWlan/mt7902-patches/MT7902-0013-test.md` — precise 0013 capture procedure and interpretation gates. Use for interpreting the existing folder or a justified later repeat.
- `/Volumes/Storage/DevShit/AirportMtkWlan/mt7902-patches/MT7902-main-3526eb7-compatibility-review.md` — fetched-main applicability, four conflicts, semantic issues, ranked changes and host evidence.
- Older 0010/0011 investigations and Run J–N reports remain alongside these files for detailed history.

### Research, baselines and generated evidence

| Directory / file | Contents |
|---|---|
| `/Volumes/Storage/DevShit/AirportMtkWlan/research/mt7902-runO-0012-mcudiag-20261117/` | Original-capture hashes, extracted a–d logs, marker logs, CSV timelines, summary JSON, prior README, pinned extra sources, web research, actual-Linux DEV payload comparison. The initial failed C++ host attempt is intentionally retained; the subsequent native-C sanitizer check passed. |
| `/Volumes/Storage/DevShit/AirportMtkWlan/research/mt7902-runP-0012-skipdev-control-20261117/` | a–d extractions/timelines, summary, previous README and `cross-run-first-timeout.json`. |
| `/Volumes/Storage/DevShit/AirportMtkWlan/research/0012-base/` | Exact pre-0012 HAL source for patch validation. |
| `/Volumes/Storage/DevShit/AirportMtkWlan/research/0013-base/` | Exact pre-0013 HAL/test baselines and manifest. |
| `/Volumes/Storage/DevShit/AirportMtkWlan/research/0013-apply-check/` | Retained separate 0012 tree and patch application/byte-comparison evidence. |
| `/Volumes/Storage/DevShit/AirportMtkWlan/research/build-0013-preserve.sh` | Fresh timestamped build outputs with no cleanup; do not rebuild just to summarize. |
| `/Volumes/Storage/DevShit/AirportMtkWlan/research/mt7902-0013-builds.json` | Original bundle/ZIP/hash/build checks. Its archive-presence and hardware-pending fields reflect creation time; this handoff supplies November 21 availability/capture updates. |
| `/Volumes/Storage/DevShit/AirportMtkWlan/research/main-compatibility-20261117-162332/` | Fetch/branch verification, status/refs/working diff before review, change inventory, alternate index, merge-tree outputs/conflicts, copied main source/diffs, handler comparison and upstream host-test logs. |

## 8. Validation, available bundle and build identity

0013 host checks passed ASan/UBSan for both probe modes, failure/status handling, actual callers, reply ownership and 36 unchanged DEV/BSS payload comparisons. The snapshot suite passed both actual timeout paths, bounds/null rings/all-ones indexes, mode/chip/suspend gates, four-dump budget and read-only snapshot-before-reset behavior.

Retained passing output, checked present during this handoff:

- `/Volumes/Storage/DevShit/AirportMtkWlan/build/mt7902-mcu-phase-diagnostics/20261117-134853-813016/result.log`
- `/Volumes/Storage/DevShit/AirportMtkWlan/build/mt7902-timeout-snapshot/20261117-134943-046514/step-2.log`

Tahoe Release compiled/linked 58 sources and passed plist, KEXTBUNDLE and kmod-symbol checks. Patch checking and actual application to the retained 0012 source matched all three delivered files. ZIP CRC/hash checks passed when the archive was created. Host tests and successful compilation are not hardware acceptance tests. No tests/build were rerun merely for this handoff.

**Available 0013 bundle:**
`/Volumes/Storage/DevShit/AirportMtkWlan/build/mt7902-0013-validation-20261117-134919/Release/tahoe/AirportMtkWlan.kext`.

Its executable is:
`/Volumes/Storage/DevShit/AirportMtkWlan/build/mt7902-0013-validation-20261117-134919/Release/tahoe/AirportMtkWlan.kext/Contents/MacOS/AirportMtkWlan`.

```text
0013 Mach-O UUID:       B9D02948-CD97-3E86-8C5D-8D12D785F609
0013 executable SHA:   f313115d0c6608b27c462cee8b9845ef6b47f2ec142bf5e7d91c43f88e7716f7
0013 patch SHA:        9f6850aab9d7100d6cd819c1027cb775ee5418fd0c095f07ddde994019e9337a
0013 original ZIP SHA: 816c1beca1103445d272e18c8b26ba893c1d8b613927f51a290fd5fbb2baac55

0012 Mach-O UUID:       B8248EF0-41BF-3FFD-8257-C991C2D79AEE
0012 executable SHA:   f013cf0d46b647ce50d94cfd16f0869b7d75d864fbb18385a63c362289a55366
0012 source SHA:       665ace0d104d98f97d51714c7e26d0a2a7e43e1769fff42736036d9ae5eb042f
```

`dwarfdump --uuid` and the 0013 executable/patch hashes were rechecked November 21. The 0012 executable also remains present and unchanged at:
`/Volumes/Storage/DevShit/AirportMtkWlan/build/mt7902-0012-validation/Release/tahoe/AirportMtkWlan.kext/Contents/MacOS/AirportMtkWlan`.

**Absent as of November 21:**
`/Volumes/Storage/DevShit/AirportMtkWlan/mt7902-patches/AirportMtkWlan-0013-tahoe-regdiag-20261117.zip`.

If another package is actually needed, package the verified existing bundle into a new, uniquely named archive and record its new identity; do not rebuild or delete prior artifacts unnecessarily. Only Tahoe 0013 was built, not Sequoia 0013. Older ZIP links must be checked with explicit path existence tests; an ignored-file search is not an availability check. The Git version string can still identify the committed base, so use UUID/executable hash and diagnostic markers to identify a tested build.

## 9. Research provenance, failed approaches and blockers to avoid

### Linux/reference provenance

The user corrected the original Linux reference to **hmtheboy154/mt7902**, not OpenWrt. The exact original porting branch/commit is unknown. The retained `backport` pin is `9d302626688709ebf27dda597fdbce274efecea1`, archived September 6, 2026, under:
`/Volumes/Storage/DevShit/AirportMtkWlan/research/hmtheboy154-mt7902-20261114/`.

Secondary OpenWrt mt76 pin `0936617dc529ff9da0385221d3fa6de732231177` is retained under:
`/Volumes/Storage/DevShit/AirportMtkWlan/research/mt76-20261113/`.

The actual-reference audit found matching critical scan/EDCA/RX-filter/header contracts and firmware content. It did not invalidate those particular prior payload checks. Later research found historical hm main `62e131cafe5e23869f60018efcfc181cad2ae6a8` uses EXT DEV/BSS, whereas the retained backport/current mt76 use UNI. This is a compatibility lead, not proof the current firmware rejects UNI. A first-hand Linux report also describes December 2025 firmware working. Preserve the distinction between historical protocol claims and the firmware under test.

Useful primary references already researched; these are citations to prior research, not newly revalidated remote state in this handoff:

- [Original backport](https://github.com/hmtheboy154/mt7902/tree/9d302626688709ebf27dda597fdbce274efecea1).
- [Historical EXT-conversion discussion](https://github.com/tnguy3333/mt7902/issues/7#issuecomment-3263501573).
- [Linux firmware working report](https://github.com/openwrt/mt76/issues/1062#issuecomment-4427153713).
- [Retained original register-query implementation](https://github.com/hmtheboy154/mt7902/blob/9d302626688709ebf27dda597fdbce274efecea1/src/mt76_connac_mcu.c#L2683).

Run O's evidence directory includes `web-research.json` and extra historical/current source snapshots. Continue with pinned primary code rather than treating a stale comment as a specification.

### Concrete traps

- Do not repeat K's invalid numeric skip or the already completed L/M/N EDCA/RX-filter omission matrix.
- Do not use P's incomplete DEV-less interface to pronounce ordinary BSS activation broken.
- Do not label `fw_status=0xffffffff` a real rejection when no reply filled the sentinel. A skip's status 0 is also not a real firmware success.
- Darwin error 35 is positive. Keep 0012's nonzero-failure handling. Existing `mwx_stop()` teardown error handling and ignored HAL re-enable return in `setHardwareAddress()` remain separate lifecycle issues; upstream review identified partial remedies but did not apply them.
- A TX DMA consumer catching the producer means DMA fetched descriptors, not that firmware accepted/completed the command. An unfetched descriptor does not alone explain whether firmware or host transport/ownership failed first.
- DEV payload parity is useful but does not validate firmware state/order or on-wire descriptor correctness.
- Do not claim capability-query support at every lifecycle phase just because startup queries work. The probes are themselves an intervention between DEV and BSS; 0013 changes the query to test that interaction.
- A missing callback/IRQ race is plausible and host-modeled, not proven on this MT7902. Sequential snapshot fields require careful ordering/race interpretation.
- Keep old watchdog gating, no-home baseline, NULL-channel/bounds fix and requested-scan gate. Do not re-enable recovery/tuning/probes simultaneously to see what happens.
- Avoid repeated off/on toggles of a failed firmware instance before collecting the first-fault evidence. Later soft retries/reset cascades confound the original fault.
- No networks in the menu does not establish that WCL never requested a scan. Some latest analyzed failures occur before a hardware scan can be submitted.
- Do not switch DMA/RXD formats, force two streams, start Bluetooth integration or chase cosmetic `itlwm` strings/subsystem IDs as a substitute for identifying the first failed MCU boundary.

### Logging and analysis discipline

The primary diagnostic is the roughly 128 KiB RAM ring exposed in the multiline **`MtkDebugLog` IORegistry property**, not a guarantee of persisted unified logs. Full `ioreg -p IOService -l -w0` snapshots preserve it. Grepping only `SimpleMtkWlan` misses important `mwx0:` messages, bodies and events. IOLog is not guaranteed to survive a freeze/reboot; old contexts overstated that.

Full IORegistry files can contain non-UTF-8 data outside the driver property. Work from bytes and decode the property explicitly, for example:

```python
raw = path.read_bytes()
log = raw.split(b'"MtkDebugLog" = "', 1)[1].split(b'\n"', 1)[0]
text = log.decode('utf-8', errors='backslashreplace')
```

Verify delimiters against the actual capture and retain the original bytes. Timestamp prefixes may interrupt multiline hex dumps. The a/b/c/d files are cumulative snapshots, so deduplicate timeline events rather than summing repeated logs. Last driver-log uptime is not capture uptime. Identical properties at later snapshots do not prove a whole-system freeze. Total MCU events include unsolicited messages (for example BSS absence `0x11`, sequence 0), not just command replies.

## 10. Exact next step: analyze the existing 0013 capture first

### Evidence now present

Folder:
`/Users/rog/Desktop/MT7902-0013-regdiag-20261121-234047/`.

| File | Bytes checked November 21 |
|---|---:|
| `boot-args.txt` | 155 |
| `kernel-boot-args.txt` | 146 |
| `kextstat.txt` | 151 |
| `diagnostic-markers.txt` | 2,484 |
| `mtk-a.ioreg` | 4,891,542 |
| `mtk-b.ioreg` | 4,898,989 |
| `mtk-c.ioreg` | 4,895,773 |
| `mtk-d.ioreg` | 4,896,134 |

The captured `kextstat.txt` lists `com.flxxxxddd.AirportMtkWlan (2.0.0)` with **UUID `B9D02948-CD97-3E86-8C5D-8D12D785F609`**, matching the retained 0013 executable.

Captured effective kernel arguments:

```text
keepsyms=1 npci=0x3000 alcid=11 rhv_enable_svm=1 rhv_allow_users=1 rhv_hv=1 mtk_cc=PH mtk7902nohome=1 mtk_skip=0x4001d,0x4000a, mtk7902mcudiag=2
```

Thus the file-level identity and intended arguments match: actual DEV activation is restored, RX filter/EDCA remain omitted, mode 2 is selected. Runtime skip markers, first probe behavior, enable count, timeout state and scan outcome **still need to be checked**. Neither the metadata check nor the mere presence of a folder establishes success or failure of the register query.

### Execute this investigation next

1. Preserve/hash all eight originals. Create a new retained research directory, for example `/Volumes/Storage/DevShit/AirportMtkWlan/research/mt7902-runQ-0013-regdiag-20261121-234047/` (absent when this handoff was written; if it now exists, inspect it and choose a fresh name rather than overwrite evidence). Extract each complete `MtkDebugLog` property and produce per-snapshot timelines/counts, following O/P's retained evidence format.
2. Confirm runtime identity: `0012 MCU phase diagnostics enabled=1` is deliberately retained; the new marker must be `0013 MCU phase probe=reg-read addr=0x70010200 timeout-snapshots=4`. Verify registered skips `0x4001d`, `0x4000a`, **no `0x20001` skip**, actual DEV transmission, and the real enable/request/reset sequence. Do not assume the procedure was followed solely from the folder name.
3. On the **first firmware instance / first enable**, locate `0013 reg probe before-dev-enable ...`. Require `rv=0`, correct echoed `0x70010200`, and returned value matching the independently read chip ID. If this control fails, do not diagnose later activation using an unsupported query.
4. Identify the first failed command/checkpoint and its immediate `0013 timeout snapshot` plus following index/descriptor lines. Correlate command, sequence, firmware/host status, TX producer/consumer, RX event indexes, descriptor ownership/DONE state, HOST status/enable/software mask, WFDMA/MCU/ownership values and event counters **before recovery**. Separate first-fault evidence from soft retries and reloads. Compare O's post-DEV failure boundary, P's successful post-skip query, and the upstream IRQ-rearm host model.
5. Record whether actual BSS activation, all subsequent probes and scan requests/completions/frame delivery occur. Count unique events across cumulative snapshots. Save a focused investigation report and update the README's stale “Run Q pending” wording only after this analysis.
6. Choose the next source experiment from that result. If evidence supports a stranded reply or IRQ scheduling weakness, prepare a distinct focused IRQ/RX backport candidate with the connected timer/budget dependencies and MT7902 mapping intact. Do not merge all main or overwrite the 0013 comparison binary. If no reply is present, examine query support/activation/ownership/firmware state before claiming an interrupt fix.

Interpretation gates:

| First reliable result | Meaning / next direction |
|---|---|
| Before-DEV register query fails | Query support/address or earlier transport/setup remains unvalidated. Inspect that first failure; do not blame DEV. |
| Before-DEV passes, after-DEV fails | Similar boundary reproduced with a different query. Examine RX/IRQ/ownership state; activation/state interaction remains a lead. |
| After-DEV passes, BSS or later probe fails | Failure boundary moved under real DEV setup; analyze that exact command/reply/snapshot. |
| All probes pass, scan stalls | Move to the scan-stage boundary and pending RX/IRQ state. |
| Scans complete but no networks | MCU/scan progress is distinct from frame delivery; RX-filter setup is still intentionally omitted and needs a controlled restoration before a final verdict. |

### Only if a repeat capture is justified

Use `/Volumes/Storage/DevShit/AirportMtkWlan/mt7902-patches/MT7902-0013-test.md` with the verified existing Tahoe bundle. The original ZIP link there is currently absent. Preserve unrelated Hackintosh arguments and old binaries. Use exactly:

```text
mtk_cc=PH mtk7902nohome=1 mtk_skip=0x4001d,0x4000a, mtk7902mcudiag=2
```

User boots WiFi OFF, waits 60 seconds after login, verifies UUID/markers, enables once, opens the list once, and captures a before-enable snapshot followed by b at about 10 seconds, c another 30 seconds later, d another 60 seconds later. Preserve full IORegistry, NVRAM/kernel arguments and kextstat. Leave passive/scan-watchdog options unset. Do not repeat this automatically while the supplied 0013 capture remains unanalyzed.

## 11. What this handoff session changed

Created only `/Users/rog/Downloads/CONTEXT5.md`. Rechecked Git state, source/test hashes, retained build UUID/hashes, prior validation logs and artifact availability; discovered the new 0013 folder and checked its boot arguments/loaded UUID. Did not analyze its MCU log, modify driver code, apply upstream changes, fetch again, rebuild, install, reboot or delete files. Earlier context documents and all original evidence were preserved.
