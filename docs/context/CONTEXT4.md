# CONTEXT4.md — MT7902 AirportMtkWlan handoff

Written and checked against disk on **2026-11-14, Asia/Manila**.
Self-contained working state for a fresh Codex or GLM session. It supersedes
CONTEXT3 for current source, artifacts, completed diagnostics and next action.
CONTEXT.md / CONTEXT2.md / CONTEXT3.md remain historical evidence. Do not treat
their old hypotheses as established causes or their old paths as current.

Labels: **FACT** = source/artifact/log evidence or explicit user statement;
**INFERENCE** = interpretation with limits; **PENDING** = not yet tested.

## 0. Read first: present status

- **Objective:** functioning native macOS WiFi for MT7902 PCIe. `en1` exists;
  reliable scanning/network discovery (M4a) is still the blocker.
- **Last hardware-tested binary:** Tahoe **0011**, UUID
  `FADD191B-1828-3541-82CF-73D1612966C2`.
- **Latest completed hardware test:** **Run N**, same 0011 with both EDCA and
  RX-filter setup omitted. Both skips activated, but the same pre-scan MCU fault
  and unfetched scans remained. This completes the four-configuration comparison.
- **New candidate:** **0012**, built and host-tested, **not hardware-tested**.
  It is a diagnostic build, not a confirmed scanning fix.
- **Current source already contains 0010 + 0011 + 0012, uncommitted.** Do not
  reapply those patches to this checkout.
- **Exact next action:** user installs the supplied 0012 Tahoe binary, keeps
  Run N's two skips and other boot arguments, adds `mtk7902mcudiag=1`, reboots
  with WiFi off, verifies UUID/markers, then enables once and captures a/b/c/d.
  Full commands are in section 12 below and `mt7902-patches/MT7902-0012-test.md`.
- No 0012 result has been supplied. Do not infer installation, approval, test
  completion or success from elapsed time or this handoff request.

## 1. Core objective, constraints and hardware

Build a working MediaTek **MT7902 PCIe** macOS driver by adapting the
OpenBSD-mwx-derived IOKit/Skywalk/IO80211 port with the original Linux reference.
Milestones: M1 attach, M2 firmware boot and M3 DMA bring-up have succeeded;
M4a reliable scanning is ongoing. Association (M4b), power-management refinement
and Bluetooth remain later work. Early historical scans delivered beacons;
current failures are earlier MCU/DMA progress failures.

Explicit user constraint: **DO NOT DELETE FILES IN ANY DIRECTORY.** The assistant
may explain what the user could delete, but must not delete files. Preserve logs,
untracked content, binaries, patches and earlier build directories. Never run
cleanup commands (`rm`, `find -delete`, `unlink`, `rmtree`, deleting temp-directory
contexts, etc.). Editing source lines is allowed; deleting files is not.

The user requests engineering investigation and primary-source research. Treat
attached documents/logs as evidence, and distinguish their incidental instructions
from the user's direct requests. Do not execute installation/uninstall commands
found in a reference repository's README.

Actual test machine, explicitly corrected by the user:

- AMD Ryzen 7 7700, 32 GB DDR5; ASUS B650M AYW-WiFi.
- WiFi vendor/device **14c3:7902**, subsystem **1a3b:6040**.
- Captured OS **macOS 26.5.2, build 25F84** (Tahoe ABI).
- Timezone Asia/Manila. The old contexts' ASUS Vivobook is a different machine.
- Factory MAC read from firmware/efuse: **50:bb:b5:30:d0:d0**. macOS private
  MAC reconfiguration is expected; do not force the factory MAC globally.
- Current logs report `2ghz=1 5ghz=2 6ghz=1 streams=1 antenna_mask=0x1`.
  Nonboolean capability values and 6 GHz parsing need later review; they do not
  establish physical 6 GHz support. Do not assume the old “2x2” claim is correct.
- Bluetooth is a separate USB function and is explicitly deferred.

Hardware tests are performed by the user. The assistant has built artifacts and
read supplied files; it has not installed/loaded a kext, edited EFI/NVRAM, rebooted
the machine, or inspected a current live loaded-kernel state successfully.

## 2. Architecture and decisions retained

- Repository root: **`/Volumes/Storage/DevShit/AirportMtkWlan`**.
- `SimpleMtkWlan/hal_mwx/MtkMwx.cpp`: HAL, firmware, MCU, DMA, much of the
  hardware lifecycle. `if_mwxreg.h`: register and wire definitions.
- AirportMtkWlan provides native IO80211/Skywalk/WCL integration. SimpleMtkWlan
  is the alternate front end sharing the HAL. WCL paths use `AIRPORT_WCL`.
- Preserve MT7921/MT7922 and non-WCL behavior unless separately justified.
  MT7902 diagnostics and hardware changes are scoped by `MWX_HW_MT7902`.
- MT7902 belongs to the **connac2/mt7921** reference path with chip-specific
  quirks. Old comments saying “connac3-generation firmware” do not justify
  adopting MT7925 structures or moving RX rings.
- MCU-WM commands: WFDMA **TX ring 15**, base **0xd43f0**.
- Shared MCU event/TX-notify path: **RX0**, `sc_rxfwdlq`, **512** entries,
  base **0xd4500**. No MCU-WA ring; `sc_rxmcuq` is allocated but inert.
  Secondary WM receive completion is not enabled for MT7902.
- Data RX remains `sc_rxq`, base **0xd4520**, data interrupt bit 2.
- MT7902-specific prefetch layout is implemented. The actual reference retains
  the existing TX-completion IRQ map while removing WM2 receive completion.
- ASPM L0s/L1 is disabled at attach. `mtk7902keepaspm=1` restores platform
  defaults; do not casually enable it or runtime/deep sleep during diagnosis.
- Firmware keys: `mwx-mt7902_patch_mcu_1_1_hdr`, `mwx-mt7902_ram_code_1`.
  Patch 119328 bytes, build `20251212032046a`; WM 716944 bytes,
  build `20251212032127`, start override `0x00918400`.
- Initial unsolicited firmware scanning stays deferred until a real WCL scan or
  join request. Initial home-channel tuning stays disabled (`nohome` defaults 1).
- Preserve 0007 host-probe suppression while firmware scans are active.

Useful encoded MCU IDs:

| Command | Meaning |
|---|---|
| 0x20001 | Unified device-info update |
| 0x20002 | Unified BSS-info update, NOT STA_REC |
| 0x20003 | Unified station-record update |
| 0x20024 | Unified SNIFFER; skipped during MT7902 init |
| 0x40003 | START_HW_SCAN |
| 0x4001b | CANCEL_HW_SCAN |
| 0x4001d | SET_EDCA_PARMS |
| 0x4000a | SET_RX_FILTER |
| 0x4005d | Per-rate TX-power setup |
| 0x4008a | GET_NIC_CAPAB, reused by 0012 probes |
| 0x400ca | CHIP_CONFIG / KeepFullPwr |
| 0x8ed | Extended CHANNEL_SWITCH |
| 0x46ed | Extended MAC_INIT_CTRL |
| 0x10 | Firmware patch semaphore |

Darwin error **35 is EAGAIN/EWOULDBLOCK**, the timeout returned by this port's
sleep/wait path. It is positive, unlike a negative Linux errno. MCU producer/
consumer indexes record descriptor publication/consumption, not successful
internal processing or acknowledgment.

## 3. Original Linux reference and verified comparisons

The user explicitly corrected provenance during this session:
**the original Linux reference is `https://github.com/hmtheboy154/mt7902`, not
OpenWrt's repository.** The HAL is still OpenBSD-mwx-derived. OpenWrt mt76 was a
secondary upstream comparison in the recent investigation, not the original
source used for the port.

Actual reference retained at:

```text
research/hmtheboy154-mt7902-20261114/
branch: backport
commit: 9d302626688709ebf27dda597fdbce274efecea1
commit date: 2026-09-06
```

Seventeen files plus `manifest.json` are retained there. The exact historical
commit used during the original port is unknown. The author's README describes
mainline mt76 plus MT7902 support patches, stripped to this hardware. Additional
`src/mt792x_core.c` was retained in Run N's directory with source metadata.

Secondary reference:
`research/mt76-20261113/`, openwrt/mt76 commit
`0936617dc529ff9da0385221d3fa6de732231177` (2026-10-28).
An earlier API check found this identical to then-current master; do not assume
future master is unchanged without checking.

Actual-reference comparison established:

- EDCA builder, RX-filter builder, connac2 MCU header builder, hardware-scan
  builder and `__mt7921_start` match the secondary reference after excluding
  whitespace/comments.
- Legacy/unified MCU TXD, BSS-basic TLV and hardware-scan request structures match.
- Later OpenWrt BSS/device helper adds NAN cases and returned-error handling for
  inactive BSS. Those differences do not explain the captured missing reply and
  halted consumption. Do not apply a returned-status workaround as a timeout fix.
- Chip-specific rings, prefetch and receive IRQ quirks already match the actual
  reference. No new discrepancy justified changing them.
- Both firmware Git blob IDs in hmtheboy154 match embedded content. Separate
  downloads from official linux-firmware were byte-identical to the embedded
  arrays. The blank `____000000` version is not proof of corrupt firmware.

Firmware identity:

| Blob | SHA-256 | Git blob SHA-1 |
|---|---|---|
| Patch | `d73ba9e982f781221a2b9f10c42031f20a9dce046929fc0d55c791a417efe30a` | `38dccd38da2323f5976b0d3b2baeb529b22075b7` |
| WM | `b5958ac72c71fb8405e080f52d378d02b484812b9f1010c8843727056bbfc998` | `c530cfda2840cd9c3e23a4c0530ab1cb445da931` |

A first-hand Linux report of wrong-sized firmware causing timeouts prompted the
integrity check; it did not establish that problem in this checkout.

## 4. Git and exact current identities

Origin: `git@github.com:Astral420/AirportMtkWlan.git`.
Branch: `mt7902-enablement`. **HEAD remains 430c9a5 (0009).**

Recent committed chain:

```text
430c9a5  0009 gate scan watchdog / breadcrumbs
643f93c  0008 silent-scan recovery / initial home channel / diagnostics
d23a3a2  patches directory
c889b7b  0007 suppress host probe during firmware scan
5d6c474  0006 MCU RX-filter setup
```

Tracked dirty files:

- `SimpleMtkWlan/hal_mwx/MtkMwx.cpp`: **0010 + 0011 + 0012 already applied**.
- `tests/scan/generate.rb`: pre-existing 0010-era host stub updates, preserved.

Untracked files include reports/patches, research directories, `tests/mt7902/`,
fixtures, builds and `mtk-a.ioreg`. They are important, not disposable. No commit
or `git am` was created in this work. Never reset/discard this dirty tree.

Current source SHA-256:

```text
665ace0d104d98f97d51714c7e26d0a2a7e43e1769fff42736036d9ae5eb042f
```

Exact 0011 source survives at
`research/0012-base/SimpleMtkWlan/hal_mwx/MtkMwx.cpp`, SHA-256:

```text
72fe0c202f43dd8018b86fc37161290f9acd9fc05f35694116f18287aeb947a1
```

Hardware-tested 0011 Tahoe bundle:

```text
build/mt7902-0011-validation/Release/tahoe/AirportMtkWlan.kext
UUID FADD191B-1828-3541-82CF-73D1612966C2
executable SHA-256 910143649fd4d33a7615886079468fc13a5b329862a54e925590f1356d69ffd8
```

Candidate 0012 Tahoe bundle:

```text
build/mt7902-0012-validation/Release/tahoe/AirportMtkWlan.kext
UUID B8248EF0-41BF-3FFD-8257-C991C2D79AEE
executable SHA-256 f013cf0d46b647ce50d94cfd16f0869b7d75d864fbb18385a63c362289a55366
```

0012 patch:

```text
mt7902-patches/0012-mwx-trace-MT7902-MCU-phases-and-stop-on-Darwin-errors.patch
SHA-256 113ec149f36a5c748efb247d106a34c78aedab8720097b90f2bd90de0bafe05a
```

**Archive availability correction:** the original
`AirportMtkWlan-0012-tahoe-mcudiag.zip` was created and verified, but was absent
when writing this handoff. Cause unknown; the assistant did not delete it. Older
0010/0011 ZIPs had also disappeared earlier. The verified bundle binaries remain.
For this handoff the existing 0012 bundle was repackaged without rebuilding as:

```text
mt7902-patches/AirportMtkWlan-0012-tahoe-mcudiag-handoff-20261114.zip
SHA-256 58874a2b7826d54a128201edcfb4c2ff1e4636cb7b60bd0199ce5511400c6f06
```

The repackaged archive exists at this check, passes ZIP integrity and has the
same hash as the original verified ZIP. `research/mt7902-0012-handoff-package.json`
records the current path. Verify existence again before promising a download.
If absent, repackage from the retained bundle into a new filename; no rebuild or
deletion is needed. Only Tahoe 0012 was built. There is no Sequoia 0012 binary.

## 5. Essential history before the new runs

- 0001 skipped init SNIFFER after the MCU stopped progressing behind it.
- 0002 added `mtk_skip` at the TX choke point, pretending command success for
  bisection. It has the numeric/string parsing defect described below.
- 0003/0004 added event dumps and timeout queue indexes.
- 0005 matched connac2 zero scan dwell/timeout; it did not fix scanning alone.
- 0006 switched MT7902 RX-filter setup to the 68-byte MCU request.
- 0007 suppressed net80211's host wildcard probe during firmware scans.
  Historical Run E delivered two beacons and completed a scan, but also had
  intermittent stalls. Old causal claims should be treated with that limitation.
- 0008 added home-channel setup, no cancel-after-done, scan watchdog and logs.
  Off-at-boot enable froze the machine.
- 0009 gated the new scan watchdog behind `mtk7902scanwd=1`. Its supposed reset
  cap resets in preinit and is not a true cross-reload cap. Freezes persisted.
- 0010 fixed a reproduced NULL BSS-channel access in the initial channel builder
  and bounded firmware scan-done array indexing/diagnostics. Enable survived.
  Run H then stalled on initial CHANNEL_SWITCH, before scanning.
- Run I skipped home tuning and reached an unsolicited scan/cancel/teardown race.
- 0011 deferred unsolicited MT7902 WCL scanning until a real scan/join request;
  it also disabled initial home tuning by default. Its deferral works, but the
  first MCU fault still occurs during scan-free MAC reconfiguration (Run J).

Older contexts blamed repeated resets as the freeze root cause. The actual 0010
NULL dereference was reproduced. Do not revive the old causal claim as proven.

## 6. Completed 0011 diagnostics, K through N

### Run J, baseline

Folder: `/Users/rog/Desktop/MT7902-0011-20261114-002507/`.
First MAC reconfiguration reports `mac_reconfig=1 scanning=0`. BSS deactivate
times out, then command consumption stops. A later reload succeeds; a genuine
WCL scan is pending at producer/consumer 41/40 at its last observation, only
**1.637 s** after submission. That short observation alone was not an indefinite
scan timeout. Detailed report: `MT7902-0011-runJ-investigation.md`.

### Run K, ineffective RX-filter skip

Folder: `/Users/rog/Desktop/MT7902-0011-skiprxfilter-20261114-010504/`.
`mtk_skip=0x4000a` is present in boot arguments, but **no skip activates**.
Six ordinary RX-filter commands are sent. The first MAC restart succeeds this
time; later restarts fail. Two scans remain pending through 25.446/22.910 s.

Confirmed host parser defect: `PE_parse_boot_argn` converts a single numeric
hex value into a binary integer even when its destination is `char[128]`.
`0x4000a` produces bytes `0a 00 04 00`; the driver's `strtoul` sees no number.
Appending a comma makes XNU copy a string, which the existing list parser accepts.

```text
mtk_skip=0x4000a   => zero registered skips
mtk_skip=0x4000a,  => exactly RX filter registered
```

This was reproduced with actual published Apple XNU C functions, not a mock,
under ASan/UBSan. XNU pin: `f6217f891ac0bb64f3d375211650a4c1ff8ca1ea`, published
`xnu-12377.1.9`; this is not a dump of the running kernel. Hardware Run L then
confirmed the syntax workaround. The parser itself has not been replaced.

### Run L, effective RX-filter-only skip

Folder: `/Users/rog/Desktop/MT7902-0011-skiprxfilter-fixed-20261114-012829/`.
Three RX-filter skips, zero RX-filter submissions, three EDCA submissions.
BSS deactivate still times out before scanning at 40/40. A later requested scan
stays pending at 40/39 through **22.183 s**. No completion or delivered frame.
Actual local and comparison EDCA builders match over 64 corresponding-input
cases; this validates payload shape, not firmware processing/state correctness.

### Run M, effective EDCA-only skip

Folder: `/Users/rog/Desktop/MT7902-0011-skipedca-20261114-014338/`.
Four EDCA skips, zero EDCA submissions, four RX-filter submissions.
First scan-free BSS deactivate still times out at 40/40. A later scan stays
pending at 40/39 through **23.848 s**. The final second scan is observed only at
submission, so its eventual outcome is unknown. No completions or RX frames.
This run also prompted the actual-reference provenance audit in section 3.

### Run N, both omitted — latest hardware evidence

Folder: `/Users/rog/Desktop/MT7902-0011-skipboth-20261114-020317/`.
Six explicit skips of each command, zero ordinary EDCA/RX-filter submissions.
Two scans, zero completions/frames, 21 timeouts, five legacy watchdog resets.

| Uptime | Fact |
|---|---|
| 222.576 | Device activation answers. |
| 222.695 | BSS activation answers, status zero in event bytes. Both setup commands are skipped. |
| 222.695 | Automatic scan deferred; MAC restart starts with `scanning=0`. BSS deactivate is queued. |
| 225.696 | BSS deactivate times out at producer/consumer 39/39. |
| 228.697 onward | Later commands are pending behind consumer 39. |
| 257.200 | Recovery's device/BSS setup answers; both skips still active. |
| 263.641 | Real WCL passive scan #1 submitted. |
| 264.719–286.735 | Queue stays 39/38, interrupts 510; scan pending through 23.094 s, then watchdog recovery. |
| 297.249–300.250 | Scan-free BSS deactivate repeats the 39/39 timeout. |
| 338.923–360.788 | Scan #2 pending at 39/38 through 21.865 s, interrupts 1023, then recovery. |
| 371.323–374.324 | Another scan-free BSS deactivate repeats the failure. |
| 405.303 | Final recovery reaches init success and deferred initial scan. |

Completed comparison:

| EDCA | RX filter | Result |
|---|---|---|
| Sent | Sent | Baseline stalls. |
| Sent | Omitted | L stalls. |
| Omitted | Sent | M stalls. |
| Omitted | Omitted | N stalls. |

**Neither setup command is required for the captured failure.** Do not request
the same skip tests again or propose another unrelated skip without a reason.

## 7. Root-cause assessment: is BSS deactivation the cause?

**Not proven. BSS deactivation is a suspect and the first waited failure during
MAC restart, but it may expose an earlier problem.** This was the user's latest
question before requesting CONTEXT4.

Key counter-evidence to a deactivation-only explanation: after a firmware
recovery, a requested scan remains unfetched with no new teardown/cancel between
init and that scan. Thus BSS deactivation is not demonstrated as a necessary
immediate trigger for every failing interval.

Leading areas to distinguish (INFERENCE, not a ranked proof):

1. **Device/BSS activation or lifecycle/state handling.** Last successful reply
   is BSS activation; an ACK may precede problematic internal work. Invalid
   runtime inputs, incomplete BSS state or ordering are candidates even though
   request layout matches the reference.
2. **MCU/DMA transport or ownership/interrupt progress after setup.** Consumer
   indexes and event counts stop; the logs alone do not prove firmware crash
   versus host/device transport state failure. No coredump/assert marker proves
   a specific internal firmware fault here.
3. **BSS teardown itself or an activation/deactivation timing interaction.** Still
   possible, especially if 0012 proves the MCU answers immediately before
   deactivation and then stops on that command. Current evidence is insufficient.

A caller-level detail is retained for evaluation: the reference fresh-interface
path calls the BSS/device builder before assigning reserved per-interface WCID;
this port already has WCID 19. Do not jump from this to “WCID 19 is invalid.”
Its role across first add/re-add/recovery must be checked, and 0012 leaves the
fields unchanged. `mt792x_init_wcid()` is host bookkeeping; it does not itself
send a firmware STA_REC command. Do not invent a missing MCU operation there.

Confirmed host defects can amplify the cascade but are not proof of its origin:

- The first `mt7921_mcu_uni_add_dev()` check used `rv < 0`, ignoring positive
  Darwin errors. **0012 fixes that first-command check for MT7902.**
- `mwx_stop()` ignores teardown return values, and immediate soft recovery can
  retry against `fw_loaded=1`. Reset/init overlap was observed after the first
  fault. This recovery design has not been rewritten.
- `AirportItlwm::setHardwareAddress()` ignores HAL re-enable failure; WCL's
  pending MAC-reconfiguration state can remain poorly synchronized. Not fixed.
- Most original waited sends discard returned firmware status. 0012 exposes
  and checks it for its instrumented device/BSS path when diagnostics are on.

## 8. What 0012 changes

Source and patch already exist locally. **No hardware result yet.**

New softc flag `sc_mcu_diag`, parsed only for MT7902 from numeric boot arg
**`mtk7902mcudiag=1`**, defaults zero. Numeric parsing into an int is correct;
the string/list bug affects `mtk_skip`, not this flag.

New helpers:

- `mwx_mcu_diag_probe()`: sends existing GET_NIC_CAPAB and waits for a response.
  Logs phase, sequence, host return, reply length, MCU and event-ring progress.
  Frees replies without reparsing capability/MAC fields. Rejects absent/short
  replies or a deliberately skipped capability query as successful liveness.
- `mwx_mcu_diag_send_wait()`: instrumented device/BSS sends log bounded request
  bytes and distinguish host wait failure from raw firmware status. Nonzero
  firmware status maps to EIO in diagnostic mode. Normal mode delegates to the
  old send/wait helper.

Enabled phases:

```text
before-dev-enable -> device enable -> after-dev-enable
-> BSS enable -> after-bss-enable -> after-rx-setup
-> later before-scan

before-bss-disable -> BSS disable -> after-bss-disable
-> device disable -> after-dev-disable
```

A failed probe stops that caller before the next phase. The MT7902 first-command
positive-error fix applies with probes off too. Other chips retain their existing
behavior. Request byte builders, firmware, RX layout and reset machinery are
unchanged. This does not fix every later ignored error or recovery overlap.

The probe query is known to work during boot. Repeated/post-activation behavior
on this hardware is not yet validated. Extra queries alter ordering and timing;
success or failure with them needs interpretation, not an automatic declaration
that the original firmware cause is proven or fixed.

## 9. Files created or modified

All repository-relative paths below use `/Volumes/Storage/DevShit/AirportMtkWlan`.

### Implementation/tests

| Path | Description |
|---|---|
| SimpleMtkWlan/hal_mwx/MtkMwx.cpp | Existing 0010/0011 plus new opt-in phase probes, request/status logs and MT7902 positive-error check. |
| tests/mt7902/test-mcu-phase-diagnostics.py | New ASan/UBSan tests executing actual helpers, device/BSS caller and scan entry. Fresh output directory each run. |
| tests/mt7902/fixtures/0011-mcu-add-dev.cpp | Exact original 0011 builder with original notices, standalone fixture for payload parity. |
| research/0012-base/SimpleMtkWlan/hal_mwx/MtkMwx.cpp | Exact pre-0012 source snapshot. |
| research/build-0012-preserve.sh | Prepared build script with distinct 0012 output path and no cleanup. |
| research/mt7902-0012-builds.json | Original build UUID/hashes/patch metadata; original archive path is now historical. |
| research/mt7902-0012-handoff-package.json | New verified archive path/hash, repackaged from unchanged bundle. |

Older retained tests: `test-enable-safety.py` (0010 NULL/bounds reproduction),
`test-scan-request-lifecycle.py` (0011 callbacks), `tests/scan/generate.rb` (scan
builder coverage/stubs). They were not broadly rerun after 0012; do not claim
they were. The 0012-specific tests and actual Tahoe build passed.

### Reports/patches under mt7902-patches/

- `README.md`: living status through N, 0012 pending and corrected provenance.
- `0012-mwx-trace-MT7902-MCU-phases-and-stop-on-Darwin-errors.patch`: source,
  tests and standalone fixture, generated against retained 0011.
- `MT7902-0011-runK-investigation.md`: failed numeric skip, XNU reproduction,
  firmware integrity checks and sustained baseline stalls.
- `MT7902-0011-runL-investigation.md`: effective RX-only omission and EDCA ABI check.
- `MT7902-0011-runM-investigation.md`: EDCA-only result, actual-reference audit.
- `MT7902-0011-runN-and-0012-investigation.md`: completed comparison, 0012 design,
  validation and artifact identities.
- `MT7902-0012-test.md`: **current exact hardware procedure**.
- `MT7902-0011-rxfilter-bisect-test.md`, `...-rxfilter-retest.md`,
  `...-edca-bisect-test.md`, `...-skip-both-test.md`: historical completed
  protocols, marked superseded/completed. Do not issue them as pending tests.
- 0001–0011 patch text and earlier H/I/J reports remain; 0010/0011 ZIPs are absent.
- Current 0012 handoff ZIP is named in section 4. Older report tables may retain
  the original archive name as historical creation metadata.

### Research/evidence directories

- `research/mt7902-run{H,I,J}-.../`: older source analyses/extracted logs.
- `research/mt7902-runK-0011-skiprxfilter/`: a/b/c/d logs, file hashes/counts,
  timeline, original README, XNU source, source manifest, parser reproduction,
  official firmware downloads and `firmware-check.json`.
- `research/mt7902-runL-0011-skiprxfilter-fixed/`: a/b/c/d logs, timelines, summary,
  previous README, 64-case actual EDCA builder comparison sources/binary/logs.
- `research/mt7902-runM-0011-skipedca/`: logs/timelines/summary, reference comparison,
  previous README, combined-argument parser check sources/binary/logs.
- `research/mt7902-runN-0011-skipboth/`: logs/timelines/summary, previous README,
  extra `mt792x_core.c` and its source metadata.
- `research/hmtheboy154-mt7902-20261114/`: pinned original reference and manifest,
  `relevant-function-comparison.txt`.
- `research/mt76-20261113/`: pinned secondary reference and manifest.
- `research/0012-apply-check/`: retained 0011 copy for nonmutating patch checks;
  `.log` files alongside record successful checks.
- `build/mt7902-mcu-phase-diagnostics/<timestamp>/`: generated test sources,
  compiler logs, binaries, results and input hashes. Early failed compile (missing
  host panic stub) remains; later runs pass. Final passing run at this handoff:
  `20261114-022328-671671/result.log`.
- `build/mt7902-0012-tahoe-build.log` and `build/mt7902-0012-validation/`: final
  build log and all outputs. Earlier 0010/0011 builds are retained.

This handoff itself is at **`/Users/rog/Downloads/CONTEXT4.md`**.
Older context files remain beside it.

## 10. Validation already completed

0012 host tests pass ASan/UBSan for:

- Actual phase ordering and failures before/after each device/BSS operation.
- Send failures, empty/short replies, skipped probes, firmware status failures.
- Reply ownership and bounded payload dumps, invalid null input rejection.
- Positive Darwin first-command errors and preserving other-chip behavior.
- Actual scan entry refusing submission after failed liveness query or when down.
- **24** comparisons preserving actual 0011 request bytes across chip, enable,
  diagnostic and private-MAC combinations.

Reproduce only if needed from the repository root:

```sh
python3 tests/mt7902/test-mcu-phase-diagnostics.py
```

Tahoe Release compiles/links **58 sources**. The prepared build checks plist,
KEXTBUNDLE and kmod symbols. ZIP CRC/integrity and embedded executable hash match.
The final patch passes `git apply --check` against retained 0011. No git am or
commit was executed. Patch header uses a zero pseudo-commit ID because it was
generated from working-tree snapshots; it is not an existing commit object.

Do not rerun checks merely because a new session starts. New failures/changes
should justify repeats. If a new build is necessary, preserve the existing 0012
outputs with a new build directory/script. The prepared script reuses its path:

```sh
bash research/build-0012-preserve.sh Release AirportMtkWlan
```

**Do not run `build-macos.sh` or `tests/run-all.sh` as written:** they contain rm
cleanup. Some old tests overwrite fixed generated filenames; inspect before use.

## 11. Logging and failed approaches/blockers to avoid

- Primary driver logs are a **128 KiB RAM ring**, IORegistry property
  `MtkDebugLog`. Preserve full ioreg snapshots while the machine is responsive.
- Some IOLog breadcrumbs were absent from user kernel streams even with matching
  binaries. IOLog/local streaming is not guaranteed to survive a hard freeze or
  power loss. Do not revive the old guarantee that breadcrumbs survive reboot.
- Grepping only `SimpleMtkWlan-mwx` loses timeout/event lines beginning `mwx0:`.
- Hexdumps contain timestamps mid-line. Naive text extraction can drop evidence.
- Some raw ioreg bytes outside the driver property are not UTF-8. Extract the
  property as bytes first, then decode; original raw files stay unchanged:

```python
raw = path.read_bytes()
section = raw.split(b'"MtkDebugLog" = "', 1)[1].split(b'\n"', 1)[0]
log = section.decode('utf-8', errors='backslashreplace')
```

- Cumulative snapshots repeat history. Use final-snapshot counts, not summed counts.
- Always verify loaded UUID and explicit skip markers. Presence in NVRAM is not
  sufficient; `kernel-boot-args.txt`/captured chosen property verify effective args.
- `mtk_skip=0x4000a` single numeric does NOT work in the existing parser. Keep the
  validated comma/string syntax. Skips intentionally return success; init's
  `rxfilter ... rv=0` / `set tx ok` do not establish actual submissions.
- Enqueue success, reply arrival, firmware status and command completion are
  different. Consumer progress alone is not firmware acceptance.
- Initial home tuning was speculative; it timed out before scanning and is off.
- 0011 fixed unsolicited scan overlap, but a scan-free failure remains. Do not
  revert it just to make an automatic scan run, or call it a proven firmware fix.
- Passive scanning has already stalled. Forcing it again is not a new isolation.
- EDCA/RX-filter individual and combined omissions are finished; do not repeat.
- Do not redesign RX parsing or diagnose band reception while scans are unfetched.
- “No Networks” is not proof WCL never requested scanning. Requested=1 is captured.
- Cosmetic card/firmware strings and subsystem IDs are not firmware-state proof.
- Leave scan watchdog disarmed. The separate legacy DMA watchdog can still reset.
- A hard reload sometimes succeeds and sometimes failed in older runs; neither
  universal claim is supported. Repeated manual toggles confound the evidence.
- 0001–0007 on-at-boot and later off-at-boot tests exercise different lifecycles.
- Shell/tool permissions can differ between sessions. Do not claim live kernel
  inspection merely from supplied files or read successful commands in a report.

## 12. Exact next step — 0012 hardware run, PENDING

User installs the verified **0012 Tahoe** bundle using their normal manual
procedure and preserves 0011 for comparison. Assistant should not reapply the
source patch here, rebuild unnecessarily, edit EFI, or reboot on its own.

Current archive:

```text
/Volumes/Storage/DevShit/AirportMtkWlan/mt7902-patches/AirportMtkWlan-0012-tahoe-mcudiag-handoff-20261114.zip
```

Keep Run N's driver arguments and append the new diagnostic flag:

```text
mtk_cc=PH mtk7902nohome=1 mtk_skip=0x4001d,0x4000a, mtk7902mcudiag=1
```

Preserve all other Hackintosh arguments. The last captured full value also had
`keepsyms=1 npci=0x3000 alcid=11 rhv_enable_svm=1 rhv_allow_users=1 rhv_hv=1`;
do not replace the entire boot-args value with only WiFi arguments. Use one
mtk_skip token, exactly the two IDs. Leave scan watchdog/passive flags unset.

Reboot with WiFi **OFF**, wait 60 seconds after login, then:

```sh
capture_dir="$HOME/Desktop/MT7902-0012-mcudiag-$(date +%Y%m%d-%H%M%S)"
mkdir -p "$capture_dir"
nvram boot-args > "$capture_dir/boot-args.txt"
sysctl -n kern.bootargs > "$capture_dir/kernel-boot-args.txt" 2>&1
kextstat | grep -i mtk > "$capture_dir/kextstat.txt"
ioreg -p IOService -l -w0 > "$capture_dir/mtk-a.ioreg"
cat "$capture_dir/kextstat.txt"
grep -E '0012 MCU phase diagnostics|boot-arg mtk_skip:' "$capture_dir/mtk-a.ioreg"
printf 'Capture directory: %s\n' "$capture_dir"
sync
```

Required pre-enable confirmation:

```text
Loaded UUID B8248EF0-41BF-3FFD-8257-C991C2D79AEE
0012 MCU phase diagnostics enabled=1
boot-arg mtk_skip: cmd=0x0004001d
boot-arg mtk_skip: cmd=0x0004000a
```

If these do not match, retain pre-enable capture and stop with WiFi off.
Otherwise enable WiFi once, open the network list once; after ~10 s:

```sh
ioreg -p IOService -l -w0 > "$capture_dir/mtk-b.ioreg"
sync
```

Wait another 30 s without toggling:

```sh
ioreg -p IOService -l -w0 > "$capture_dir/mtk-c.ioreg"
sync
```

Wait another 60 s without toggling:

```sh
ioreg -p IOService -l -w0 > "$capture_dir/mtk-d.ioreg"
grep -E '0012 |mtk_skip|scan request|scan done|timeout|DMA stall' \
    "$capture_dir/mtk-d.ioreg" > "$capture_dir/diagnostic-markers.txt"
sync
```

Return the entire directory and whether networks appeared. Full ioreg is required.
Do not request the already-completed Run N data again; this is a new binary/test.

## 13. How to interpret the next result

Find the **first failing probe/command in the first firmware instance**, not only
the latest recovery cascade. Keep timestamps and before/after queue indexes.

| First failure | Direction |
|---|---|
| before-dev-enable query | Earlier init/transport, before device/BSS transaction. |
| after-dev-enable query | Device activation and following command boundary. |
| after-bss-enable query | BSS activation and following boundary; inspect actual payload/status. |
| after-rx-setup after prior probes pass | Intervening host register/state operations or timing; both setup commands are omitted. |
| before-bss-disable query | MCU is already unresponsive before deactivation is sent. |
| Query answers, BSS disable returns nonzero fw_status | Returned firmware error; now status-specific handling is relevant. |
| Query answers, BSS disable times out | More specific evidence for teardown processing. |
| before-scan answers, scan then fails | A distinct scan-stage processing/transport problem. |

If all probes and scans recover, investigate command ordering/timing effects and
validate with a control; do not advertise a permanent fix. Empty networks alone
are not the primary criterion because RX-filter setup is intentionally omitted.

After receiving data, retain a new extracted-log/summary directory, update the
living README/report, and choose the next change from the first failing phase.
No 0013 patch is selected yet.

## 14. Fresh-session resume checklist

1. Read this file, then current `mt7902-patches/README.md` and
   `MT7902-0011-runN-and-0012-investigation.md`.
2. Inspect Git without discarding changes; confirm source/binary hashes if needed.
3. If a 0012 capture arrived, analyze it per section 13. Otherwise the only
   pending hardware action is section 12; do not restart the old skip tests.
4. Keep original reference provenance accurate (hmtheboy154), MCU errors and
   internal-processing hypotheses separate, and hardware-pending status explicit.
5. Preserve every existing file. Do not run cleanup/build-all scripts as written.
