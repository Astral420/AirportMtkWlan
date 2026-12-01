# Run J: MCU stops during MAC reconfiguration without a scan running

2026-11-14, Asia/Manila. Input:
`/Users/rog/Desktop/MT7902-0011-20261114-002507/`.

## Finding and confidence

**The first failure occurs before any firmware scan is submitted.** It is a
BSS-deactivation timeout during the macOS MAC-address restart, with the new
0011 marker explicitly reporting `mac_reconfig=1 scanning=0`.

This corrects the previous working hypothesis: overlapping scan/cancel/teardown
is not necessary to produce this failure. 0011 successfully defers the automatic
scan, but that deferral does not cure the MCU failure.

The first failure's exact triggering command is not proven. The strongest next
candidate is the immediately preceding asynchronous SET_RX_FILTER command,
with EDCA configuration and BSS deactivation still alternatives. This is a
command-processing/progress problem before network-result delivery; the evidence
does not support a separate diagnosis of both RF bands failing reception.

## Identity and baseline

The loaded UUID is `FADD191B-1828-3541-82CF-73D1612966C2`, matching the supplied
Tahoe 0011 build. Arguments include `mtk_cc=PH mtk7902nohome=1`; no command-skip
argument is present and the scan watchdog is disarmed.

The pre-enable snapshot contains successful firmware boot and attach. The
post-enable snapshots contain no scan completion, delivered RX frame, firmware
coredump marker, or assert marker. No new freeze is needed to explain this run;
the later snapshot captures both the failed reconfiguration and a recovery.

## First failure: no scan, no cancel, no home-channel command

| Uptime | Observation | What it establishes |
|---|---|---|
| 212.628 s | HAL enable starts in S_INIT. | Fresh interface-enable attempt. |
| 212.786 s | Device/BSS activation has answered. | Those waited commands completed at the host. |
| 212.786 s | SET_EDCA_PARMS `0x4001d`, 44 bytes, is queued. | No firmware acknowledgment is requested. |
| 212.786 s | SET_RX_FILTER `0x4000a`, 68 bytes, is queued. | Its `rv=0` records host enqueue success only. |
| 212.786 s | `0011 initial scan deferred`. | No START_HW_SCAN is sent on this enable. |
| 212.786 s | `0011 disable context mac_reconfig=1 scanning=0`. | MAC restart confirmed; there is no active scan to cancel. |
| 212.786 s | BSS deactivate `0x20002`, seq 11, is queued. | First waited command after those two asynchronous commands. |
| 215.787 s | `command 20002 timeout ... cpu=41 dma=41`. | All queued descriptors were consumed; the reply did not arrive. |
| 218.788 s | `command 20001 timeout ... cpu=42 dma=41`. | Device deactivate is now pending; firmware consumption has stopped. |
| 221.789–227.790 s | Re-enable/soft-reset MAC-enable commands time out. | Continuing against the same firmware instance does not recover it. |

The initial BSS-deactivation timeout cannot be attributed to a scan engine that
had not been started. It also cannot be explained by the removed home-channel
command. The MCU consumes its descriptor, so an absent reply alone does not tell
us whether that command faulted internally or whether an earlier asynchronous
command left firmware in a bad state.

## Second firmware boot: recovery succeeds, but the requested scan is pending

Unlike Run I, this run's hard reload **succeeds**:

- 245.805 s: legacy DMA watchdog requests a hard reload.
- 246.275 s: patch-semaphore reply arrives; firmware download progresses.
- 247.305 s: device/BSS activation has answered, EDCA and RX filter are queued,
  init succeeds, and 0011 defers the unsolicited initial scan again.
- 254.175 s: a genuine WCL scan is dispatched (`requested=1 join=0
  mac_reconfig=0`). It is passive: 41 channels, zero probes, zero dwell overrides.
- 255.812 s: MCU producer=41, consumer=40. The sole command submitted since init
  is the scan, so that scan is still pending at this observation. There is no
  teardown, scan cancel, or host TX logged in this clean interval.

The last queue observation is only **1.637 seconds after scan submission**.
There is no later observation in the supplied property. It would be incorrect
to claim this proves an indefinitely hung scan or a final scan timeout. It does
show that the scan has not even been fetched at the last observation, despite a
real macOS request reaching the HAL.

Reconstructing the single-descriptor command stream is consistent with these
last init entries after the ring reset:

| Descriptor index | Command | Next producer index |
|---|---|---|
| 36 | Device activation `0x20001` | 37 |
| 37 | BSS activation `0x20002` | 38 |
| 38 | EDCA setup `0x4001d` | 39 |
| 39 | RX filter `0x4000a` | 40 |
| 40 | Requested scan `0x40003` | 41 |

The hardware consumer value 40 means entries before 40 were consumed; it does
not prove that firmware completed their internal processing. A DMA index is not
an MCU acknowledgment. This distinction is why a matching payload and an enqueue
return of zero cannot clear RX-filter setup as a suspect.

## What changed in the diagnosis

| Earlier hypothesis | Evidence now |
|---|---|
| Initial home-channel command prevents scan submission | Run H supports that failure path; it is absent here. |
| Automatic scan overlaps MAC restart and causes the first failure | The restart is confirmed, but the first failure still occurs with `scanning=0`; overlap is not required. |
| macOS never requests scanning after 0011 | Ruled out for the later interval: a real request reaches the HAL at 254.175 s. |
| Firmware accepts the scan then wedges while hopping | Not established by this run: at the last observed consumer index, the requested scan is unfetched. |
| The machine fails to receive on both RF bands | Not established: neither a completed scan nor any delivered frame is present. |
| Every hard reload necessarily fails | Contradicted by this run's successful reload. |

## Source comparison and research

Reference sources remain pinned to openwrt/mt76 commit
`0936617dc529ff9da0385221d3fa6de732231177`, retained locally under
`research/mt76-20261113/`.

1. **RX-filter payload:** the local 68-byte packed layout matches
   `mt7921_mcu_set_rxfilter()`: reserved bytes, mode at offset 4, little-endian
   filter flags at offset 8, bitmap at offset 12, bit operation at 16, trailing
   padding. The upstream command also uses a non-waiting send. There is no
   identified size/layout mismatch here. A retained ASan/UBSan comparison executes
   the actual local and Linux filter builders over 24 input combinations: all
   68 payload bytes match. It also verifies the 32-byte BSS-basic size and field
   offsets. Source, executable and output are retained as
   `research/mt7902-runJ-0011/abi-check.{cpp,log}` and `abi-check`.
   [Primary source](https://github.com/openwrt/mt76/blob/0936617dc529ff9da0385221d3fa6de732231177/mt7921/mcu.c).
2. **Filter constants:** BIT(31) is the driver's filter-enable value; this is
   not a guessed mac80211 FIF bit. The maintainer patch specifically remaps
   FIF flags to firmware flags. BIT(6) controls OTHER_BSS, a later RX-selection
   concern separate from MCU command progress.
   [Maintainer patch](https://lists.infradead.org/pipermail/linux-mediatek/2023-March/057974.html).
3. **EDCA setup:** the 44-byte legacy command matches upstream field layout;
   this port uses fixed EDCA values and omits the conditional MU-EDCA follow-up.
   Nothing in this capture proves that EDCA processing succeeds internally.
   [Primary source](https://github.com/openwrt/mt76/blob/0936617dc529ff9da0385221d3fa6de732231177/mt7921/mcu.c).
4. **BSS teardown order:** upstream also deactivates BSS before device removal.
   The local 32-byte BSS-basic TLV plus 4-byte header matches the legacy layout;
   the newer link index occupies the local zeroed reserved byte for link zero.
   There is no established reversed-command-order defect.
   [Primary source](https://github.com/openwrt/mt76/blob/0936617dc529ff9da0385221d3fa6de732231177/mt76_connac_mcu.c).
5. **Upstream inactive-BSS workaround:** mt76 has handling for a returned
   WLAN_FAILURE status on deactivation. This capture has a missing response,
   followed by halted consumption. A returned-status workaround is not evidence
   of a fix for that different failure mode.
   [Kernel patch history](https://git.zx2c4.com/linux-rng/commit/?id=0ccb7c3bb1012080cb0ad9f5804441bff8431f4e).

The observed status is therefore not enough to declare a new payload fix. The
next meaningful test is to remove one candidate command while preserving this
binary and its other behavior.

## Why “No Networks” can appear without a visible scanning label

The label is not proof that macOS never asked for a scan: the later
`0011 scan dispatch requested=1` line establishes that it did.

During the first enable, the driver defers its own scan and immediately enters
a failing MAC reconfiguration. Re-enable then fails with error 35. There are no
network results to publish during that interval. Only after the hard recovery
does a requested scan reach the HAL.

The WCL source marks requests pending, starts a 20-second completion timer, and
publishes beacons/results when received. None are delivered here. The exact menu
label is controlled by Apple's code and cannot be derived solely from the HAL's
S_SCAN value; changing a label would not restore firmware command processing.

There are also two real host error-reporting defects worth keeping separate from
the first firmware failure:

- `mt7921_mcu_uni_add_dev()` checks `rv < 0`, but this port returns positive
  Darwin errors such as 35. The first timeout therefore does not stop it from
  sending the second command. This explains part of the cascading teardown.
- `AirportItlwm::setHardwareAddress()` ignores the return from HAL re-enable and
  returns success. Further, failed internal MAC reconfiguration keeps the pending
  flag and suppresses the normal availability notification in WCL event handling.
  That can leave native state poorly synchronized with the failed HAL. It is a
  plausible contributor to the confusing menu state, not a proven mapping to
  the exact text “No Networks.”

These defects do not establish why firmware stopped responding in the first
place. Changing them together with a command-bisection test would make that test
harder to interpret, so this iteration supplies analysis and one controlled test,
without another speculative driver patch.

## Next test and decision

Keep the exact 0011 binary and add **only `mtk_skip=0x4000a`** to the existing
arguments, retaining `mtk_cc=PH mtk7902nohome=1`. This skips RX-filter setup at
its existing TX choke point. EDCA and BSS teardown still run normally.

The primary outcome is MCU progress and scan completion, not whether networks
immediately appear: skipping filter configuration can itself prevent beacon
forwarding. It is a diagnostic test, not the intended final filter behavior.
See [the exact test procedure](MT7902-0011-rxfilter-bisect-test.md).

- If BSS deactivation now answers and subsequent command consumption continues,
  RX-filter setup becomes a substantially stronger causal candidate.
- If the same BSS-deactivation timeout remains, RX-filter setup alone is not a
  sufficient explanation. The next isolated candidate is EDCA/BSS teardown,
  rather than adding more skips in this first run.
- If MAC restart succeeds but scanning still stalls, separate the firmware-init
  issue from the later scan problem using the before/after queue snapshots.

Full extracted logs, a summary, and command-index reconstruction are saved under
`research/mt7902-runJ-0011/`. Original files are unchanged. No kernel source,
installed kext, EFI configuration, or earlier build was changed in this iteration.
No files were deleted.
