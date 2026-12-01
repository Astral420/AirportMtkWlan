# Run P: the query answers with DEV omitted; 0013 tests an independent query

2026-11-17, Asia/Manila. Original capture:
`/Users/rog/Desktop/MT7902-0012-skipdev-control-20261117-133632/`.

## Result

**The intended control is valid.** The loaded binary is the expected 0012 UUID
`B8248EF0-41BF-3FFD-8257-C991C2D79AEE`. Effective kernel arguments contain the
three-command list `mtk_skip=0x4001d,0x4000a,0x20001,` and `mtk7902mcudiag=1`.
All three registrations are present. On the first enable, device-info update is
explicitly skipped and there is **no ordinary `0x20001` submission**.

The first `after-dev-enable` capability query returns a real, 500-byte response.
In Run O it timed out after actual device activation. Removing the device command
therefore permits that query in this control. This strengthens an activation or
activation/query interaction hypothesis, but one comparison does not establish
a deterministic firmware trigger or a permanent fix.

The next BSS activation times out. It was deliberately attempted **without device
activation**, so that later failure cannot diagnose the ordinary configured
interface. It does not prove that BSS setup is independently broken, that its
WCID is invalid, or that all unified commands must be replaced with EXT.

## First firmware instance

| Uptime | Evidence |
|---|---|
| 204.671 | First HAL enable begins in S_INIT. |
| 204.678 | `before-dev-enable` starts at TX 36/17, events 11. |
| 204.710 | Before-device capability query answers: sequence 7, length 500, TX 37/37, events 12. |
| 204.710 | `skip cmd=0x00020001 per mtk_skip`; TX remains 37/37. The device-command `fw_status=0` is fabricated by the skip. |
| 204.710 | `after-dev-enable` starts. |
| 204.821 | This capability query answers: sequence 9, length 500, TX 38/38, events 13. Its event is `0xec`; this is a genuine reply. |
| 204.821 | BSS activation `0x20002`, sequence 10, 36-byte body, is sent without prior device activation. |
| 207.821 | BSS wait times out, Darwin error 35, TX 39/39. `fw_status=0xffffffff` is the unfilled sentinel, not a returned firmware rejection. |
| 207.821–210.822 | Soft retry reuses `fw_loaded=1`; MAC enable times out at 41/39. |

Final-snapshot cumulative counts: one runtime device skip, zero ordinary device
submissions, one BSS submission, two command timeouts, zero hardware scans,
zero completions/frames, one firmware start, zero logged hard-watchdog resets.
EDCA/RX-filter skips are registered but those calls are never reached.

The b/c/d driver properties are identical: 238 lines, 19,505 bytes, last logged
uptime 210.822. The last log time is not a snapshot time, and absent later driver
logs do not establish a whole-machine freeze or continuous hardware state.

## What the control rules out, and what it does not

| Question | Result |
|---|---|
| Was the intended device command really omitted? | Yes: explicit skip, zero ordinary transmissions, producer unchanged. |
| Can a third capability query in one firmware instance return? | Yes, in P without DEV activation. |
| Is sequence 9 itself unusable after initialization? | No: that query replies with sequence 9 in P. |
| Does capability querying always fail after the earlier startup operations? | No: P's following query answers. A delayed/state-dependent effect is still possible. |
| Did omitting DEV fix scanning? | No such conclusion is possible; the interface is deliberately incomplete and no scan is submitted. |
| Does DEV activation always kill the MCU? | Not established. The interaction with a query between DEV and BSS remains unresolved, and earlier behavior was intermittent. |

## Cross-run ring/count comparison

O and P both first time out at TX consumer 39 with 13 received events, despite
different command sequences. That coincidence warranted checking older captures.
It is **not** a universal slot/count limit:

| Run | First timed-out command | TX producer/consumer | Last received event count before that timeout |
|---|---|---|---|
| H | CHANNEL_SWITCH | 41/41 | 14 |
| I | BSS deactivate | 42/42 | 14 |
| J | BSS deactivate | 41/41 | 14 |
| K | BSS deactivate, after an earlier successful restart | 75/72 | 23 |
| L | BSS deactivate | 40/40 | 14 |
| M | BSS deactivate | 40/40 | 14 |
| N | BSS deactivate | 39/39 | 14 |
| O | Post-device capability query | 39/39 | 13 |
| P | BSS activation without DEV | 39/39 | 13 |

This contradicts a universal “the 14th event cannot arrive” diagnosis. Older
captures also contain unsolicited BSS-absence events, so command replies and total
events must not be treated as the same counter. O/P still lack RX-ring/interrupt
state at the first timeout; 0013 addresses that evidence gap.

## Why 0013 uses a register query

The original backport queries capabilities in firmware startup. Its interface
helper sends DEV then BSS without a capability query between them. O/P support
testing that diagnostic intervention with a different command before changing
activation protocol or payloads.

mt76 already implements a read-only MCU register request using an eight-byte
`{ address, value=0 }` body and `MCU_CE_QUERY(REG_READ)`. Its response contains
the echoed address and register value. This port already defines and parses that
response type. 0013 reuses that contract to query the chip-ID register that the
port independently reads over MMIO during attach.
[Reference register query](https://github.com/hmtheboy154/mt7902/blob/9d302626688709ebf27dda597fdbce274efecea1/src/mt76_connac_mcu.c#L2683),
[Reference response parsing](https://github.com/hmtheboy154/mt7902/blob/9d302626688709ebf27dda597fdbce274efecea1/src/mt7902/mcu.c).

This command's actual behavior on this PCIe card is **hardware-pending**. The
before-device reply is its support control; if it fails, later activation phases
cannot be interpreted. The code does not assume an arbitrary empty ACK establishes
liveness: it requires the full response, correct address and matching chip ID.

The historical EXT setup remains a compatibility lead, not this patch's change.
SET_RX_PATH, firmware, ring topology, MAC selection, BSS values, activation order
and reset policy are unchanged. The next build is diagnostic, not a scanning fix.

## 0013 implementation

Source patch: `0013-mwx-probe-MT7902-registers-and-snapshot-MCU-timeouts.patch`.
It is based on the retained 0012 HAL source, SHA-256
`665ace0d104d98f97d51714c7e26d0a2a7e43e1769fff42736036d9ae5eb042f`.

- `mtk7902mcudiag=0`: phase probes remain off.
- `mtk7902mcudiag=1`: retain capability-probe mode for comparisons.
- **`mtk7902mcudiag=2`**: replace phase-probe queries with `0x500c0`, MCU
  register read, address `0x70010200` (`MT_HW_CHIPID`), zero value field.
  The QUERY bit is set; this is not a register-write request.
- Mode 2 first checks the directly read chip ID is valid and identifies MT7902.
  Each real reply must contain eight bytes, echo the requested address, and match
  the independently read value. Missing/skipped/short/mismatched replies fail
  the checkpoint. Replies are freed without reparsing MAC/capability state.
- In mode 2, both real MCU wait timeout paths capture state **before** scheduling
  the existing reset: interrupt status/enable/software mask, WFDMA configuration,
  ownership, MCU software-interrupt status, hardware and host TX/event indexes,
  and the bounded event-consumer descriptor plus buffer-presence flag.
- Snapshot budget: first four waits per firmware instance. Suspended devices,
  other chips and modes 0/1 do not acquire the extra register/descriptor state.
  Descriptor indexes are validated, including absent/empty rings.

The snapshot does not acknowledge interrupts, drain pending events, change
ownership or write descriptors. Its fields are sequential observations, not an
atomic hardware image. Matching descriptor consumption alone still does not
prove internal firmware acceptance or a crash.

The 0012 positive-Darwin-error handling remains. No new automatic reset policy is
introduced, and the separate scan watchdog remains disarmed for the test.

## Validation and deliverables

Host checks passed ASan/UBSan:

- Actual probe/caller functions in capability and register modes: phase ordering,
  failed queries, send failures, reply ownership, absent/short replies, wrong
  register address/value, invalid MMIO chip ID, skipped probes and scan gating.
- **36** chip/enable/mode/private-MAC comparisons preserve device/BSS payloads
  against the retained 0011 fixture.
- Actual timeout snapshot: bounds, null/empty rings, all-ones hardware indexes,
  chip/mode/suspend gates and the four-snapshot limit.
- Both actual wait functions: snapshot occurs before reset, normal replies retain
  ownership behavior, modes without snapshots preserve the normal timeout path.

```sh
python3 tests/mt7902/test-mcu-phase-diagnostics.py
python3 tests/mt7902/test-mcu-timeout-snapshot.py
```

Tahoe Release compiles/links **58 sources** and passes the prepared build's plist,
KEXTBUNDLE and kmod-symbol checks. ZIP integrity and executable hash agree. The
mail-format patch passes `git apply --check`, actual application to a retained
0012 tree, and byte comparison with all three delivered source/test files.
No commit or `git am` was executed.

| Artifact | Identity |
|---|---|
| Tahoe archive | `mt7902-patches/AirportMtkWlan-0013-tahoe-regdiag-20261117.zip` |
| Loaded UUID required for next run | `B9D02948-CD97-3E86-8C5D-8D12D785F609` |
| Executable SHA-256 | `f313115d0c6608b27c462cee8b9845ef6b47f2ec142bf5e7d91c43f88e7716f7` |
| Archive SHA-256 | `816c1beca1103445d272e18c8b26ba893c1d8b613927f51a290fd5fbb2baac55` |
| HAL source SHA-256 | `c4dae592ba3ec5e38e85e9ff181531e8bf632bb275816ba4885f1ffcbc7ec99f` |
| Bundle | `build/mt7902-0013-validation-20261117-134919/Release/tahoe/AirportMtkWlan.kext` |

Only Tahoe is built. Source already contains 0013 locally, uncommitted; do not
reapply the patch to this checkout. It is supplied for a separate 0012 checkout.
The patch's zero From ID is snapshot metadata, not a real commit object.

## Next hardware run

Use the [0013 procedure](MT7902-0013-test.md). Restore actual device activation by
removing `0x20001` from the skip list and use mode 2:

```text
mtk_cc=PH mtk7902nohome=1 mtk_skip=0x4001d,0x4000a, mtk7902mcudiag=2
```

This compares against **Run O's configured-device attempt**, using an independent
phase query. It is not a repetition of P's intentionally missing DEV setup.
Preserve the other Hackintosh arguments and the existing 0012 bundle.

The first before-device register query must answer. Then identify the first
failing operation/checkpoint and its timeout snapshot. If all phase checks and
scan completion recover, a later control is still needed before claiming a fix;
RX-filter setup remains omitted in this diagnostic.

## Preservation

Run P extractions, per-snapshot CSV timelines, counts, original hashes and prior
README are retained under `research/mt7902-runP-0012-skipdev-control-20261117/`.
The supplied originals remain unchanged. Exact pre-0013 source/tests are retained
under `research/0013-base/`; patch validation uses `research/0013-apply-check/`.
`research/mt7902-0013-builds.json` records the artifact identities.

The prepared `research/build-0013-preserve.sh` creates a fresh timestamped output
root and performs no cleanup. All previous builds remain; the 0012 executable
still hashes to `f013cf0d46b647ce50d94cfd16f0869b7d75d864fbb18385a63c362289a55366`.
No installed kext, EFI setting or NVRAM value was changed. No files were deleted.
