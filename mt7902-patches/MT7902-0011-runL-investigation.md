# Run L: RX-filter-only skip is effective, but the MCU still stalls

2026-11-14, Asia/Manila. Original evidence:
`/Users/rog/Desktop/MT7902-0011-skiprxfilter-fixed-20261114-012829/`.

## Result

**RX-filter setup is not required to trigger the observed failure.** The corrected
argument activated, and the first failure still occurs during scan-free BSS
deactivation. After recovery, a requested scan also remains unfetched until the
legacy DMA watchdog resets the firmware. This does not prove RX-filter setup is
safe in every state; it rules out that command as a necessary trigger here.

The final capture contains one registration marker, three explicit RX-filter
skips, **zero ordinary RX-filter submissions**, three EDCA submissions, one scan
submission, zero scan completions, zero delivered RX frames, thirteen command
timeout messages and three legacy DMA-watchdog resets. These counts are from
the cumulative final snapshot, not a sum of the four snapshots.

The effective kernel arguments in `kernel-boot-args.txt` include
`mtk_cc=PH mtk7902nohome=1 mtk_skip=0x4000a,`. The UUID is unchanged:
`FADD191B-1828-3541-82CF-73D1612966C2` (Tahoe 0011).

## Evidence timeline

| Uptime | Observation | Interpretation |
|---|---|---|
| 0.413 | `boot-arg mtk_skip: cmd=0x0004000a` | Driver registration is confirmed before enable. |
| 178.260–178.379 | Device activation and BSS activation reply. | The MCU is initially processing waited commands. |
| 178.379 | EDCA `0x4001d` is submitted; RX filter is explicitly skipped. | EDCA is now the last actual asynchronous command in this part of init. |
| 178.379 | Automatic scan deferred; disable reports `mac_reconfig=1 scanning=0`. | There is no firmware scan, cancellation, or initial home tune before the first fault. |
| 178.379–181.379 | BSS deactivate `0x20002` is queued, then times out at producer/consumer 40/40. | Its descriptor was consumed, but no reply arrived. |
| 184.380 onward | Device and MAC commands time out; consumer remains 40. | The later cascade follows the first missing reply. |
| 211.396–212.949 | Hard firmware reload and init succeed; EDCA sent, RX filter skipped again. | Recovery is possible; filter skip persists across firmware reload. |
| 220.233 | WCL requests passive scan #1 (`requested=1 join=0 mac_reconfig=0`). | A native scan request reaches the HAL in a separate clean interval. |
| 221.402, 242.416 | Producer/consumer remain 40/39; interrupt count remains 513. | The scan is still pending through 22.183 s after submission. No scan completion is observed. |
| 242.416 | Legacy DMA watchdog initiates recovery. | This is not the optional scan watchdog. |
| 252.902–255.903 | Another init skips RX filter, followed by scan-free MAC reconfiguration; BSS deactivate again times out at 40/40. | The pre-scan failure repeats without RX-filter submission. |
| 285.444–286.814 | Another hard reload progresses through device activation and submits BSS activation. | The final snapshot ends here. Its later outcome is unknown. |

The scan interval has no intervening teardown or cancel before the watchdog.
Consumer 39 is one less than the analogous post-reload boundary in Run K, as
expected when a real command is omitted. This is additional consistency evidence
for the skip, not a firmware acknowledgment.

The first failed re-enable also overlaps a second `init start` at 187.380 s.
That recovery overlap is separate from the initial fault, which was already
observed at 181.379 s. It does not establish the cause of the first missing reply.

## EDCA source comparison

The remaining adjacent asynchronous setup is SET_EDCA_PARMS (`0x4001d`). Its
successful return only establishes enqueue success. The port unconditionally
issues it during init, with fixed values: QoS=0, AIFS=2, TXOP=0, CW-min=5 and
CW-max=10. Upstream builds its values from per-interface queue configuration and
sends EDCA from the BSS-change callback for QoS/beacon changes. The wire layout
is the same legacy 44-byte request, with an asynchronous send.

I compiled both actual builders with capture stubs and ASan/UBSan. Across 16 BSS
indexes and four WMM indexes, all 44 bytes match when upstream is given the
corresponding non-QoS/unassociated queue inputs. Enqueue-error propagation also
matches. This finds no immediate wire-layout defect. It does not establish that
these fixed parameters or init timing are correct for this firmware state.

Primary sources:
[upstream EDCA builder](https://github.com/openwrt/mt76/blob/0936617dc529ff9da0385221d3fa6de732231177/mt7921/mcu.c),
[upstream BSS-change caller](https://github.com/openwrt/mt76/blob/0936617dc529ff9da0385221d3fa6de732231177/mt7921/main.c).

Host comparison source, binary, compiler output, input hashes and passing log
are retained under `research/mt7902-runL-0011-skiprxfilter-fixed/edca-abi-*`.
No kext source was changed to run the comparison.

## Next isolated test

Keep the same 0011 binary. **Replace** `mtk_skip=0x4000a,` with
**`mtk_skip=0x4001d,`**. This restores RX-filter setup and skips only EDCA.
It is a single-command omission relative to the original baseline. Do not append
EDCA to the RX-filter list for this test.

| Configuration | Evidence |
|---|---|
| Baseline, neither command skipped | Runs J/K reproduce stalls. |
| Only RX filter skipped | Run L reproduces pre-scan and pending-scan stalls. |
| Only EDCA skipped, RX filter restored | Next test; not yet observed. |

Verify EDCA registration before enable. After enable, require explicit EDCA skip
markers, zero ordinary EDCA submissions, and normal RX-filter submissions. Judge
MCU replies, re-enable and scan completion, as well as network discovery.
See [the full procedure](MT7902-0011-edca-bisect-test.md).

If this restores progress, EDCA processing/state/timing becomes a stronger
candidate; one successful scan is not proof of reliability for an intermittent
fault. If it fails similarly, neither single-command omission fixes the baseline;
earlier setup and BSS lifecycle/transport need further separation. EDCA is still
a hypothesis, not an established firmware cause.

The known positive-Darwin-error check and overlapping recovery problems can
amplify the cascade, but neither accounts for the initial missing response by
itself. No speculative 0012 payload or reset change is bundled with this test.

## Preservation and validation

All original files were retained. Extracted a/b/c/d logs, per-snapshot timeline
CSVs, cumulative counts and original-file hashes are saved in
`research/mt7902-runL-0011-skiprxfilter-fixed/`. The previous status README is
also retained there. Source remains unchanged at SHA-256
`72fe0c202f43dd8018b86fc37161290f9acd9fc05f35694116f18287aeb947a1`.
No kext was rebuilt or installed, no EFI configuration was changed, and no files
were deleted.
