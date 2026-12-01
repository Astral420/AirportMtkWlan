# Run N closes the setup-command bisection; 0012 adds MCU phase diagnostics

2026-11-14, Asia/Manila. Original capture:
`/Users/rog/Desktop/MT7902-0011-skipboth-20261114-020317/`.

## What Run N establishes

Both omissions activated: six EDCA skips, six RX-filter skips and **zero ordinary
submissions of either command**. The first failure and later pending scans still
occur. EDCA and RX-filter setup are therefore not required for this failure;
their individual/combined omission is not a scanning fix.

The complete final snapshot also contains two scan submissions, zero scan
completions, zero delivered RX frames, 21 command timeout messages and five
legacy DMA-watchdog resets. These are cumulative final-snapshot counts.
The loaded binary is the expected Tahoe 0011 UUID
`FADD191B-1828-3541-82CF-73D1612966C2`.

| Uptime | Evidence |
|---|---|
| 222.576 | Device activation answers. |
| 222.695 | BSS activation answers with a logged zero firmware status; both setup commands are skipped. Automatic scan is deferred. |
| 222.695 | MAC reconfiguration disables the HAL with `scanning=0`, submitting BSS deactivate. |
| 225.696 | BSS deactivate times out at producer/consumer 39/39. Its descriptor was consumed; no reply is logged. |
| 228.697 onward | Later commands time out behind consumer 39. |
| 257.200 | After hard recovery, device/BSS setup answers again; both skips remain active. |
| 263.641 | A genuine WCL request submits passive scan #1. |
| 264.719, 286.735 | Producer/consumer remain 39/38, interrupt count 510. The scan stays pending through 23.094 s after submission. |
| 297.249–300.250 | Another scan-free BSS deactivate repeats the 39/39 timeout. |
| 338.923–360.788 | Scan #2 stays pending at 39/38 through 21.865 s after submission; interrupt count remains 1023. |
| 371.323–374.324 | A third scan-free BSS deactivate repeats the same timeout. |
| 405.303 | Another recovery reaches init success and defers the unsolicited scan. There is no later scan observation in this snapshot. |

The fault remains earlier than usable scan results. The command indexes do not
establish RF hopping, a band-specific RX defect, or an Apple menu display defect.
An acknowledgment of BSS activation also does not establish that every internal
effect completed successfully. MCU/DMA progress subsequently stops, but these
captures cannot distinguish an internal firmware fault from a transport/state
problem at that boundary.

## Completed comparison

| EDCA | RX filter | Outcome |
|---|---|---|
| Sent | Sent | Baseline J/K: stalls. |
| Sent | Skipped | L: stalls. |
| Skipped | Sent | M: stalls. |
| Skipped | Skipped | N: stalls. |

No further variation of these two skips is needed to establish that result.
The next useful evidence is a responsiveness check between the preceding setup
phases, plus the exact transmitted request bytes and returned firmware status.

## Source investigation against the actual reference

The original Linux reference remains **hmtheboy154/mt7902**, pinned for current
inspection at archived `backport` commit
`9d302626688709ebf27dda597fdbce274efecea1`. OpenWrt mt76 is a secondary comparison.
See the [Run M provenance audit](MT7902-0011-runM-investigation.md).

The BSS/device request order and 32-byte BSS-basic layout match the reference.
One caller-level detail needs care: its fresh-interface path calls the request
builder before assigning the reserved per-interface WCID, whereas this port
already has WCID 19. Size/layout comparisons alone do not validate all runtime
inputs. This is recorded as a candidate for further evaluation, not an established
bad-WCID bug or a reason to change those fields yet.

The reference's `mt792x_init_wcid()` sets up host bookkeeping for WCID 0; it does
not send an MCU station-record command. Thus its presence is not proof that this
port omitted a firmware STA_REC initialization at that point.
[Interface setup](https://github.com/hmtheboy154/mt7902/blob/9d302626688709ebf27dda597fdbce274efecea1/src/mt7902/main.c),
[WCID bookkeeping](https://github.com/hmtheboy154/mt7902/blob/9d302626688709ebf27dda597fdbce274efecea1/src/mt792x_core.c).

The supported GET_NIC_CAPAB command already returns successfully during this
port's firmware boot and is used by the original reference. 0012 reuses this
query without re-running its capability/MAC parsing.
[Reference query](https://github.com/hmtheboy154/mt7902/blob/9d302626688709ebf27dda597fdbce274efecea1/src/mt7902/mcu.c).

The confirmed host error bug also remains relevant: the first return in
`mt7921_mcu_uni_add_dev()` tested `rv < 0`, although Darwin timeouts are positive
35. This sends the second operation after the first has failed. It explains
part of the cascade, not the original loss of response.

## 0012: diagnostic build, hardware result pending

File: `0012-mwx-trace-MT7902-MCU-phases-and-stop-on-Darwin-errors.patch`.
Base: exact retained 0011 source SHA-256
`72fe0c202f43dd8018b86fc37161290f9acd9fc05f35694116f18287aeb947a1`.

- **Opt-in `mtk7902mcudiag=1`:** queries responsiveness before device enable,
  after device enable, after BSS enable, after RX setup and before a requested
  scan. Teardown has corresponding checkpoints before BSS disable, after BSS
  disable and after device disable.
- Each query logs its phase, host error, sequence, response length, MCU producer/
  consumer and event-ring progress. Replies are freed without changing the MAC
  address or parsed capabilities. Missing/short responses and a deliberately
  skipped query cannot be counted as successful probes.
- Device/BSS sends log the actual request bytes and distinguish a missing reply
  from a returned nonzero firmware status. Payload dumps are bounded to 64 bytes;
  the relevant requests are 16 and 36 bytes.
- A failed probe stops that caller before the next phase. Existing timeout/reset
  handling still applies; this patch does not redesign recovery scheduling.
- **MT7902 device/BSS pairing now stops after a positive Darwin error** from its
  first command. This change applies even with probes disabled. Other chips keep
  their existing behavior.

The diagnostic flag defaults off and applies only to MT7902. The BSS request
bytes, firmware blobs and DMA/RX layout are unchanged. The extra queries affect
command ordering and timing; success with them enabled would require a later
control comparison. This is **not a confirmed scanning fix**.

## Validation and deliverables

Host ASan/UBSan tests execute the actual probe helpers, actual device/BSS caller
and actual scan entry. They cover phase ordering, failures at each probe,
enqueue errors, missing/short replies, nonzero firmware statuses, reply ownership,
positive Darwin errors, scan gating and bounded payload dumps. The actual 0011
builder is retained as a standalone fixture; 24 chip/enable/diagnostic/private-MAC
combinations preserve its request bytes. The final test passes.

```sh
python3 tests/mt7902/test-mcu-phase-diagnostics.py
```

Tahoe Release compiles and links 58 sources. The build's plist, KEXTBUNDLE and
kmod-symbol checks pass. ZIP integrity passes. The final mail-format patch passes
`git apply --check` against a retained 0011 tree. No `git am` or commit was made.

| Artifact | Identity |
|---|---|
| Tahoe bundle | `build/mt7902-0012-validation/Release/tahoe/AirportMtkWlan.kext` |
| Archive | `mt7902-patches/AirportMtkWlan-0012-tahoe-mcudiag.zip` |
| UUID | `B8248EF0-41BF-3FFD-8257-C991C2D79AEE` |
| Executable SHA-256 | `f013cf0d46b647ce50d94cfd16f0869b7d75d864fbb18385a63c362289a55366` |
| Current source SHA-256 | `665ace0d104d98f97d51714c7e26d0a2a7e43e1769fff42736036d9ae5eb042f` |

The 0012 changes are already in this checkout, uncommitted. Do not apply the patch
again here. It is for a separate 0011 checkout. This iteration builds only the
actual test target, Tahoe; it does not supply a Sequoia 0012 binary.

Use [the 0012 hardware procedure](MT7902-0012-test.md). Keep the same two skips for
this diagnostic so the completed Run N configuration is the control; add only
the new diagnostic flag after installing the matching 0012 binary.

## Preservation

Original Run N file hashes, complete extracted logs and per-snapshot timelines
are retained in `research/mt7902-runN-0011-skipboth/`. This includes the additional
WCID reference and source metadata. Exact 0011 source survives in
`research/0012-base/`; all previous kext builds remain. Tests retain their sources,
binaries and logs under timestamped `build/mt7902-mcu-phase-diagnostics/` paths.
`research/build-0012-preserve.sh` builds into its own 0012 directory without
cleanup commands, and `research/mt7902-0012-builds.json` records artifact hashes.
No installed kext or EFI setting was changed. No files were deleted.
