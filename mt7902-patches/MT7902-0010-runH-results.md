# Run H: 0010 survives enable, but firmware stalls before hardware scanning

Analyzed 2026-11-13, Asia/Manila.
Input: `/Users/rog/Desktop/MT7902-0010-20261113-034121/`.
The user reports no machine freeze, but no networks on either band.

## Build verification

Target OS is macOS 26.5.2 (25F84). The loaded kext UUID in `kextstat.txt` is
`E9733C2A-B1F1-3556-9F80-54C594C8ACF7`, exactly matching `dwarfdump --uuid`
on the supplied Tahoe 0010 executable. This rules out a different loaded
build as the explanation for the observed behavior.

Driver diagnostic boot arguments contain `mtk_cc=PH`; `mtk7902nohome` and
`mtk7902scanwd` are unset. Preinit confirms `scan watchdog armed=0`.

## Timeline from the full MtkDebugLog property

| Uptime (seconds) | Observation |
|---|---|
| 1.031 | Firmware preinit and attach complete. |
| 207.418 | First HAL enable starts in state 0 (S_INIT). |
| 207.573 | Add-device commands have answered; init proceeds. |
| 207.573–207.574 | SET_TX and SET_RX_FILTER are queued without waiting for acknowledgments. |
| 207.574 | Initial CHANNEL_SWITCH `0x000008ed`, seq 11, 76 bytes, is queued. |
| 210.574 | `command 8ed timeout txmcu cpu=41 dma=41`: DMA consumed all submitted MCU descriptors, but no channel-command response arrived. |
| 210.574 | Init logs the error but continues, sets IFF_RUNNING, and calls ieee80211_begin_scan. |
| 213.575 | Teardown command `0x20002` times out with cpu=42, dma=41. Firmware no longer consumes commands. |
| 216.575–222.575 | More teardown/init commands time out; reset ends with error 35 and fw_loaded=1. |
| 224.580 | MCU cpu=46, dma=41; RX data DMA=0, delivered packet count=0. |
| 249.358–257.837 | A disable/re-enable occurs; init still times out, ending with cpu=50, dma=41. |

There are **zero** `mcu tx cmd=0x00040003` (START_HW_SCAN), `scan request`,
`scan done #`, and `rx frame delivered` lines in this capture. Apple scan-manager
requests in the kernel stream do not show that a hardware scan reached firmware.
The immediate blocker precedes channel scanning, so changing the AP band or
reworking RX descriptor parsing would not address the first failure shown here.

## Causality and limits

The extra initial CHANNEL_SWITCH is the first observed waited command to fail,
and subsequent firmware consumption stops. It is the leading trigger candidate.
However, SET_RX_FILTER and SET_TX immediately precede it and are fire-and-forget;
a queued command's successful host return does not establish firmware acceptance.
A one-variable test skipping just CHANNEL_SWITCH distinguishes these possibilities
better than changing several commands together.

The soft timeout-reset path calls `mwx_reset()` without setting `sc_hard_reset`.
The observed reset keeps fw_loaded=1 and retries against the unresponsive firmware.
A WiFi toggle in this run does not reload it either. Use a fresh reboot for the
next test; another toggle in the same wedged boot is not a clean comparison.

The Linux reference identifies this command as a channel switch and constructs
it from the PHY's channel definition:
[mt7921/mcu.c](https://github.com/openwrt/mt76/blob/0936617dc529ff9da0385221d3fa6de732231177/mt7921/mcu.c).
Its startup/channel setup is not identical to this port:
[mt7921/main.c](https://github.com/openwrt/mt76/blob/0936617dc529ff9da0385221d3fa6de732231177/mt7921/main.c).
Neither reference proves that this extra command is safe at this particular point
with this firmware and port state.

## Logging limitation confirmed

There are no `SimpleMtkWlan-mwx` lines in `kernel-stream.log`, and the filtered
`mwx-kernel.log` contains only its header. The matching UUID confirms 0010 was
loaded, so missing IOLog breadcrumbs alone are not a build-identity check here.
Use the full ioreg MtkDebugLog snapshots as the primary evidence while the machine
remains responsive. Any future diagnostic build should mirror stage markers into
the RAM ring instead of relying exclusively on IOLog.

The complete extracted property and a machine-readable summary are retained in
`research/mt7902-runH-0010/mwx-full.log` and `summary.json`. Original input files
were not changed. No kernel code, installed kext, boot configuration, or existing
build was changed during this analysis. No files were deleted.

## Next action

Use the same 0010 kext with `mtk7902nohome=1`, following
[the next test procedure](MT7902-0010-nohome-test.md). Keep passive-scan and command
skip flags unset and the scan watchdog disarmed.

- If `0x8ed` disappears and START_HW_SCAN appears, initial tuning was blocking
  progress to scanning. Check later scan-done and frame-delivery evidence.
- If `0x8ed` disappears but firmware still stops earlier, identify the first
  failure; the preceding asynchronous commands become more relevant.
- If scans submit but never complete, the historical scan-stage wedge remains
  a separate issue. Preserve the complete post-enable snapshot.
- If scans complete but networks remain empty, use per-channel counts and data-ring
  indexes to resume the RX investigation.
