# Run M: EDCA-only omission still stalls; original Linux reference checked

2026-11-14, Asia/Manila. Input folder:
`/Users/rog/Desktop/MT7902-0011-skipedca-20261114-014338/`.

## Correct reference provenance

The user confirms that the original Linux reference for this MT7902 port was
**hmtheboy154/mt7902**, not the OpenWrt repository. The HAL itself is derived
from OpenBSD mwx. The retained OpenWrt mt76 snapshot was used in the recent
investigation as an upstream comparison; it must not be described as the
original source used for the hardware port.

I fetched and retained the actual reference repository's archived `backport`
branch at **`9d302626688709ebf27dda597fdbce274efecea1`** (2026-09-06).
The exact historical commit used during the original port is not established.
The author describes this repository as mainline mt76 with MT7902 support patches
and other hardware stripped out. This description does not make every later
mt76 revision interchangeable with it.
[Original reference README](https://github.com/hmtheboy154/mt7902/blob/9d302626688709ebf27dda597fdbce274efecea1/README.md).

## EDCA test result

**The EDCA omission was effective and did not prevent the observed fault.**
The final snapshot contains:

| Marker | Count |
|---|---:|
| EDCA registration | 1 |
| Explicit EDCA skips | 4 |
| Ordinary EDCA submissions | 0 |
| RX-filter skips | 0 |
| Ordinary RX-filter submissions | 4 |
| Scan submissions | 2 |
| Scan completions | 0 |
| Delivered RX frames | 0 |
| Command timeout messages | 13 |
| Legacy DMA-watchdog resets | 3 |

Kernel arguments confirm `mtk_skip=0x4001d,`. The loaded kext remains Tahoe 0011,
UUID `FADD191B-1828-3541-82CF-73D1612966C2`. All four snapshots were examined;
counts above are cumulative final-snapshot counts, not sums of repeated history.

| Uptime | Observation | Implication |
|---|---|---|
| 171.314 | EDCA skipped; RX-filter setup submitted; init succeeds and automatic scan is deferred. | The intended isolated configuration is present. |
| 171.314 | HAL disable reports `mac_reconfig=1 scanning=0`; BSS deactivate is submitted. | No hardware scan precedes the first fault. |
| 174.314 | `command 20002 timeout ... cpu=40 dma=40`. | BSS-deactivation descriptor consumed, reply absent. |
| 177.315–186.317 | Device/MAC commands time out behind consumer 40. | Subsequent recovery attempts cascade against the stalled instance. |
| 204.334–205.829 | Hard reload and init succeed; EDCA skipped, RX filter sent again. | A later firmware instance becomes available. |
| 211.504 | A genuine WCL request submits passive scan #1. | Native request delivery works. |
| 213.339, 235.352 | Producer/consumer stay 40/39; interrupt count stays 514. | The requested scan remains pending through 23.848 s after submission. |
| 235.352 | Legacy watchdog starts recovery. | This is separate from the disarmed scan watchdog. |
| 245.899–248.899 | Another scan-free MAC restart repeats BSS-deactivation timeout at 40/40. | The pre-scan failure recurs with EDCA absent. |
| 288.049 | A second WCL scan is submitted after another recovery. | The capture ends at submission; this second scan has no later observation establishing its fate. |

Together, Run L and Run M show that **neither EDCA nor RX-filter submission is
individually necessary** for the stall. They do not show that the two commands
are harmless: each run still sends the other command. Independent triggers,
shared state/order problems, or an earlier fault remain possible.

## Actual-reference comparison

Seventeen files from the pinned hmtheboy154 tree are retained under
`research/hmtheboy154-mt7902-20261114/`, including the MCU, PCI, init, main,
DMA and connac helper sources. The manifest records URLs and content hashes.
Comparison against the earlier OpenWrt snapshot found:

| Contract | Result |
|---|---|
| EDCA builder `mt7921_mcu_set_tx` | Identical after excluding comments/whitespace. |
| RX-filter builder `mt7921_mcu_set_rxfilter` | Identical after excluding comments/whitespace. |
| Connac2 MCU command-header builder | Identical after excluding comments/whitespace. |
| Hardware-scan builder | Identical after excluding comments/whitespace. |
| `__mt7921_start` | Identical after excluding comments/whitespace. |
| Legacy/unified MCU TXD, BSS-basic TLV and hardware-scan request structures | Identical after excluding comments/whitespace. |
| BSS/device builder | Same STA-path request construction and command order; later OpenWrt adds NAN cases and returned-error handling for BSS deactivation. |
| Firmware | Both Git blob IDs in the actual reference match the embedded firmware content. |

This validates the specific earlier wire-format comparisons; it does not assert
that the entire repositories or runtime behaviors are identical. The newer BSS
returned-status handling does not explain a missing response and halted DMA
consumption in this capture.

Relevant original-reference sources:
[MCU builders](https://github.com/hmtheboy154/mt7902/blob/9d302626688709ebf27dda597fdbce274efecea1/src/mt7902/mcu.c),
[start/filter/BSS-change callers](https://github.com/hmtheboy154/mt7902/blob/9d302626688709ebf27dda597fdbce274efecea1/src/mt7902/main.c),
[connac transport/scan/BSS builder](https://github.com/hmtheboy154/mt7902/blob/9d302626688709ebf27dda597fdbce274efecea1/src/mt76_connac_mcu.c),
[wire structures](https://github.com/hmtheboy154/mt7902/blob/9d302626688709ebf27dda597fdbce274efecea1/src/mt76_connac_mcu.h).

The reference also explicitly uses MCU-WM TX ring 15, a shared 512-entry RX0,
no MCU-WA RX ring, and the MT7902-specific prefetch layout. Its IRQ map removes
WM2 receive completion while keeping the existing TX-completion map. Inspection
found no new discrepancy in these already-ported chip-specific choices.
[PCI layout/IRQ map](https://github.com/hmtheboy154/mt7902/blob/9d302626688709ebf27dda597fdbce274efecea1/src/mt7902/pci.c),
[prefetch/DMA](https://github.com/hmtheboy154/mt7902/blob/9d302626688709ebf27dda597fdbce274efecea1/src/mt792x_dma.c).

Firmware Git blob IDs:

```text
patch 38dccd38da2323f5976b0d3b2baeb529b22075b7 119328 bytes
WM    c530cfda2840cd9c3e23a4c0530ab1cb445da931 716944 bytes
```

## Next test: complete the two-command comparison

| EDCA | RX filter | Result |
|---|---|---|
| Sent | Sent | Baseline stalls (J/K). |
| Sent | Skipped | Run L stalls. |
| Skipped | Sent | Run M stalls. |
| Skipped | Skipped | Not tested yet. |

The next diagnostic should keep the same 0011 binary and use
**`mtk_skip=0x4001d,0x4000a,`**. Relative to Run M, only RX-filter submission is
newly omitted. This completes the comparison instead of selecting a third
unrelated command. The syntax has been checked with the actual XNU parser and
the unchanged 0011 parser under ASan/UBSan: it registers exactly these two IDs.

If command progress and scan completion recover, the result implicates setup
processing/order/state, but does not alone prove two separate firmware bugs.
If both pre-scan and pending-scan failures remain, neither setup command is
required; investigation should move earlier and examine BSS lifecycle and
MCU/DMA progress rather than continuing to blame these last two commands.

This test intentionally omits filter setup, so network discovery is not the only
criterion. Replies, successful HAL restart, continuing command consumption and
scan completion are the primary outcomes. No payload change or 0012 kext is
justified by the current negative single-command tests.
See [the full next procedure](MT7902-0011-skip-both-test.md).

## Retained evidence

`research/mt7902-runM-0011-skipedca/` contains complete extracted logs, per-snapshot
timelines, original-file hashes, counts, the source/firmware comparison summary,
the previous README and the passing combined-argument check. The original
captures are unchanged. No driver source, installed binary or EFI setting was
changed. Source SHA-256 remains
`72fe0c202f43dd8018b86fc37161290f9acd9fc05f35694116f18287aeb947a1`.
No files were deleted.
