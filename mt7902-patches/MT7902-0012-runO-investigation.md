# Run O: MCU replies stop after device activation, before any BSS or scan command

2026-11-17, Asia/Manila. This report analyzes the completed 0012 hardware run at
`/Users/rog/Desktop/MT7902-0012-mcudiag-20261117-130441/`.
Run O is the name assigned to this capture, following the previous Run N.

## Finding and limits

**The first failed checkpoint is `after-dev-enable`.** The capability query
before device activation answers. Unified device activation (`0x20001`) then
answers with firmware status zero. The immediately following capability query
(`0x4008a`) is consumed but has no logged reply within the three-second wait.
The diagnostic caller stops before sending BSS activation (`0x20002`).

This capture establishes a failure **without BSS activation, BSS deactivation,
EDCA setup, RX-filter setup, channel tuning, scan submission or scan cancellation
on this enable**. BSS teardown and scanning are therefore unnecessary for this
particular failing interval. The earlier BSS teardown timeouts were not the
earliest possible manifestation.

It does **not** prove that device activation itself crashes firmware. The extra
capability query is an intervention introduced by 0012, and its safety between
device and BSS activation has not been established on this card. A delayed effect
of earlier setup, a device-state dependency, or MCU/DMA transport failure also
remains possible. There is no captured core/assert event identifying an internal
firmware fault, and no event-ring/MMIO snapshot at the first timeout.

## Identity and effective configuration

The capture matches the intended diagnostic run:

- Loaded Tahoe 0012 UUID: `B8248EF0-41BF-3FFD-8257-C991C2D79AEE`.
- `0012 MCU phase diagnostics enabled=1` is present.
- Both `0x0004001d` and `0x0004000a` are registered in `mtk_skip`.
- Effective kernel arguments and the captured IORegistry chosen property contain
  `mtk_cc=PH mtk7902nohome=1 mtk_skip=0x4001d,0x4000a, mtk7902mcudiag=1`.
- The scan watchdog reports `armed=0`; no passive override is set.
- Current HAL source SHA-256 remains
  `665ace0d104d98f97d51714c7e26d0a2a7e43e1769fff42736036d9ae5eb042f`.

The setup skips are **registered**, but neither setup call is reached on this
run. Consequently there are zero runtime EDCA/RX-filter skip messages and zero
submissions of either command. This does not invalidate the test: init exits at
the earlier checkpoint. The previous Run N supplied the actual omission evidence.

## First firmware instance, in order

Times below are driver uptime, not wall-clock time.

| Uptime | Observation | Interpretation |
|---|---|---|
| 1.197–1.201 | Initial GET_NIC_CAPAB, sequence 9, receives event `0xec`. | Capability querying works during firmware startup. |
| 247.163 | HAL enable begins in S_INIT. | This is the first enable in the captured firmware instance. |
| 247.167 | MAC enable answers; channel domain and TX-power batches are submitted. | Some preceding operations are asynchronous. Their enqueue logs alone are not ACKs. |
| 247.170 | `before-dev-enable` begins at TX producer/consumer 36/17. | Earlier queued work is still being consumed at this observation. |
| 247.200 | That query answers: sequence 7, reply length 500, TX 37/37, events 12. | Command transport and event delivery work immediately before device activation. |
| 247.200 | Device activation `0x20001`, sequence 8, 16-byte body, is sent. | No BSS command has been sent. |
| 247.309 | Device activation answers: `rv=0`, `fw_status=0`, TX 38/38, events 13. | A matching result is received. This is not proof that every later internal effect completed. |
| 247.309 | `after-dev-enable` submits GET_NIC_CAPAB, sequence 9. | This query is the next command at the failing boundary. |
| 250.309 | Query times out with Darwin error 35, reply length 0, TX 39/39, events still 13. | Its descriptor was consumed; the expected response was not observed. |
| 250.309 | Init returns 35; HAL enable fails. | Fail-stop behavior prevents BSS activation. |
| 250.309–253.310 | Soft recovery reuses `fw_loaded=1`; MAC enable times out at TX 41/39. | Later commands are pending behind the consumed query; this is a recovery cascade. |
| 279.324–284.393 | Driver version/hardware getters are logged. | Host-side calls still occur after the initial failure. |

The pre-query event-ring registers were CPU/DMA 12/13, host consumer 13. The
post-query marker logs only total events and TX indexes, so the final RX DMA
index and interrupt pending/enabled state are unknown. Descriptor consumption
must not be promoted into proof of an MCU crash or a specific IRQ fault.

Final-snapshot cumulative counts: **one device-enable submission, zero BSS
activation/deactivation submissions, zero scans, zero scan completions, zero
delivered frames, two command timeouts, one firmware start, zero logged hard
watchdog resets**. Counts from a/b/c/d must not be added together.

`mtk-c` and `mtk-d` contain identical driver properties (237 lines, 19,220 bytes),
although their full IORegistry files differ. Their last logged uptime is 284.393.
That timestamp is not the snapshot time and does not establish continuous
hardware behavior throughout the later capture interval. The capture does not
establish why periodic poll/recovery output is absent. The presence of all four
captures also supplies no new evidence for an immediate whole-machine freeze.

## Device request body: actual reference comparison

The logged body is:

```text
0000000000000c00010050bbb530d0d0
```

| Field | Value |
|---|---|
| OMAC / band / header padding | 0 / 0 / 0 |
| TLV tag / length | DEV_INFO_ACTIVE (0) / 12 |
| Active / link index or old padding | 1 / 0 |
| MAC | 50:bb:b5:30:d0:d0 |

A new host check compiles and executes the **actual C function**
`mt76_connac_mcu_uni_add_dev()` from the pinned original reference's `backport`
commit `9d302626688709ebf27dda597fdbce274efecea1`. With the captured inputs, its
16-byte device body exactly equals the logged bytes. ASan/UBSan pass.
[Reference builder](https://github.com/hmtheboy154/mt7902/blob/9d302626688709ebf27dda597fdbce274efecea1/src/mt76_connac_mcu.c).

This verifies the logged payload against that builder, not the final DMA bytes,
the compatibility of every firmware state, or the correctness of all previous
setup. The complete TX header and DMA descriptor bytes were not captured in O.
WCID 19 is not present in this device body, and the BSS body carrying WCID is
never sent, so a BSS-WCID encoding theory does not explain this transaction.

The host check, generated C, object, executable, command lines, hashes and logs
are retained under `research/mt7902-runO-0012-mcudiag-20261117/`. Re-run only when
needed with `python3 research/mt7902-runO-0012-mcudiag-20261117/check-captured-dev-payload.py`;
it uses a new output directory and performs no cleanup.

## Additional primary-source research

**Current mt76 and the archived backport still use unified device setup.** The
OpenWrt `master` branch was checked again and remains
`0936617dc529ff9da0385221d3fa6de732231177`. The maintained morrownr `main` branch
is `38f40b4c20e7be59150bb50948adf559ef97a771`; its connac builder retains unified
device activation. The latest relevant histories include RX-completion-mask,
capability-response bounds, firmware bounds and efuse fixes. None inspected
provides a documented fix for this exact post-device query signature.
[Current connac builder](https://github.com/morrownr/mt76/blob/38f40b4c20e7be59150bb50948adf559ef97a771/mt76_connac_mcu.c),
[MT7902 RX completion-mask fix](https://github.com/openwrt/mt76/commit/aa0868c8a10552a7c3ac55799fcbe1e81193dbf8).

**The historical `main` branch is materially different from `backport`.** At
hmtheboy154 `main` commit `62e131cafe5e23869f60018efcfc181cad2ae6a8`, interface
creation calls `mt7902_mcu_add_dev_info()`, which sends an EXT device command
with an 8-byte header plus a 12-byte active TLV. Its ancestor explicitly replaced
the unified interface helper with EXT. The older author discussion connects
that work to differences between Windows/Android and Linux firmware commands.
This is a legitimate compatibility lead, not a conclusion that the current
December 2025 firmware requires EXT. The exact historical branch/commit originally
used while porting remains unknown.
[Historical caller](https://github.com/hmtheboy154/mt7902/blob/62e131cafe5e23869f60018efcfc181cad2ae6a8/src/mt7902/main.c),
[Historical EXT builder](https://github.com/hmtheboy154/mt7902/blob/62e131cafe5e23869f60018efcfc181cad2ae6a8/src/mt7902/mcu.c),
[Original EXT conversion](https://github.com/tnguy3333/mt7902/commit/f0ea227839e16302875835ec2bda99a429bc30bd),
[Author's historical firmware investigation](https://github.com/tnguy3333/mt7902/issues/7#issuecomment-3263501573).

**An independent Linux working report has these same firmware build times.**
The first-hand report in mt76 issue 1062 describes successful WiFi with the
hmtheboy154-based driver and patch `20251212032046a` / WM `20251212032127`.
That supports keeping the existing, previously byte-verified firmware as the
control. It does not prove compatibility on this board or validate 0012's extra
queries. The blank version string alone is not evidence of a bad image.
[Working report](https://github.com/openwrt/mt76/issues/1062#issuecomment-4427153713).

**Capability queries between DEV and BSS are not the reference sequence.** The
original backport queries capabilities in firmware startup. Its interface helper
sends DEV then BSS without an intervening GET_NIC_CAPAB. O proves a repeated
query works before DEV, but not that another query is harmless in the partial
DEV-active/BSS-inactive state. No inspected source establishes a once-only limit
either; do not invent one.
[Capability initialization](https://github.com/hmtheboy154/mt7902/blob/9d302626688709ebf27dda597fdbce274efecea1/src/mt7902/mcu.c),
[Interface helper](https://github.com/hmtheboy154/mt7902/blob/9d302626688709ebf27dda597fdbce274efecea1/src/mt76_connac_mcu.c).

**Another startup difference remains open:** Linux sends SET_RX_PATH before
TX-power setup; this port's station init call remains under `#if 0`. This command
is distinct from the later, disabled initial CHANNEL_SWITCH experiment. Its
absence is a source discrepancy, not a proven cause. Adding it together with an
EXT conversion would prevent a focused comparison.
[Linux startup](https://github.com/hmtheboy154/mt7902/blob/9d302626688709ebf27dda597fdbce274efecea1/src/mt7902/main.c).

**Power/PCIe reports describe different triggers.** Recent mt76 issue 1180 has
the same subsystem ID and firmware date, but reproduces after s2idle/D3cold on
an Intel laptop. O fails at first enable on the Ryzen desktop, after the MCU
has replied. That report does not justify changing ASPM or importing its resume
workaround into this experiment. MT7902's initial upstream series explicitly
left runtime PM unsupported.
[Resume-specific report](https://github.com/openwrt/mt76/issues/1180),
[MT7902 MCU enablement](https://lists.infradead.org/pipermail/linux-mediatek/2026-February/103849.html).

## Next controlled hardware action

Keep the **same 0012 binary**. Add only `0x20001` to the existing skip list:

```text
mtk_cc=PH mtk7902nohome=1 mtk_skip=0x4001d,0x4000a,0x20001, mtk7902mcudiag=1
```

The existing skip implementation still allocates the command sequence number,
so the following capability query keeps the same sequence progression. This
tests the query without an actual device-info update, including whether it can
answer on its third use in the firmware instance. All existing boot arguments
unrelated to this WiFi experiment must be preserved.

Only the **first `after-dev-enable` probe** is the endpoint of this control:

- If it answers after an explicit device-command skip, activation or its
  interaction with the query becomes a stronger candidate. This is still not
  proof of an internal firmware crash or a permanent fix.
- If it still fails despite the explicit skip, device activation is unnecessary
  for that failure. Prior setup, repeated-query behavior and transport remain
  candidates; an EXT conversion is not justified as the answer to that result.
- Later BSS errors or empty scans cannot judge this control: omitting device
  setup intentionally leaves the interface incompletely configured.

The skip affects device-info updates in both directions. It is a diagnostic
omission, never a usable WiFi configuration. See the complete
[Run P procedure](MT7902-0012-skipdev-control-test.md).

No 0013 production change is selected from O alone. If the control supports an
activation-related failure, a useful next diagnostic build would use an
independent MCU register-read probe and record event-ring/interrupt/ownership
state at the first timeout before attempting an EXT or startup-order change.
The reference already implements a read-only MCU register query; its address
and response need validation for a PCIe diagnostic before reuse.

## Preserved evidence and source state

New directory: `research/mt7902-runO-0012-mcudiag-20261117/`.
It contains full a/b/c/d driver-property extractions, per-snapshot marker files
and CSV timelines, original capture hashes, decoded payload/summary JSON, prior
README, fetched primary-source records, branch snapshots and the host check.
Original captures remain in the supplied Desktop directory.

Production HAL code, existing tests, firmware, binaries, installed kext and boot
configuration were not changed. No rebuild was necessary. The pre-existing
uncommitted 0010–0012 source changes remain intact. No files were deleted.
