# Run K: the RX-filter skip did not activate

2026-11-14, Asia/Manila. Evidence folder:
`/Users/rog/Desktop/MT7902-0011-skiprxfilter-20261114-010504/`.
All four full IORegistry snapshots were read. Originals were left unchanged.

## Established finding

**This run did not isolate RX-filter setup.** The argument was correctly present
in both `boot-args.txt` and the captured IODeviceTree `/chosen` property, and the
loaded UUID matches Tahoe 0011 (`FADD191B-1828-3541-82CF-73D1612966C2`). However,
the complete final driver log contains:

| Marker | Count |
|---|---:|
| `boot-arg mtk_skip: cmd=0x0004000a` | 0 |
| `skip cmd=0x0004000a per mtk_skip` | 0 |
| `mcu tx cmd=0x0004000a` | 6 |
| Hardware scan submissions | 3 |
| Scan completions | 0 |
| Delivered RX frames | 0 |
| Legacy DMA-watchdog hard resets | 4 |
| MCU command timeout messages | 16 |

The parser defect below explains why a correctly supplied argument did nothing.
The previous test instructions did not account for XNU's numeric conversion.
RX-filter setup is still a candidate for the original MCU stall; this run
neither clears it nor proves it causes that stall.

## Reproduced host defect: numeric boot-argument conversion

The attach block in `SimpleMtkWlan/hal_mwx/MtkMwx.cpp` passes a 128-byte character
buffer to `PE_parse_boot_argn("mtk_skip", ...)`, then parses that buffer with
`strtoul(..., 16)`. This API does not guarantee text output.

Apple's implementation recognizes `0x4000a` as numeric. For a 128-byte destination
the numeric-copy function falls back to writing a 32-bit integer. On this little
endian target the first four bytes become **`0a 00 04 00`**. They are not the ASCII
characters of the command. `strtoul` skips the newline byte, encounters NUL, and
finds no number; `sc_n_skip_cmd` remains zero.

Adding a **trailing comma** makes XNU treat the value as a string. The driver's
existing comma-separated parser then consumes the one command and its delimiter.
It does not add a second command:

```text
mtk_skip=0x4000a     -> registered=0
mtk_skip=0x4000a,    -> registered=1 cmd=0x0004000a
```

This was reproduced by compiling the actual published XNU C functions and the
unchanged 0011 attach block together, with AddressSanitizer and UBSan. Single
numeric input, trailing-comma input, leading zeros, multiple commands, duplicate
commands, empty input, and absent argument were exercised. The passing run has
no sanitizer findings. This establishes a host parsing defect and a tested
syntax workaround, not a firmware fix.

Primary source: [Apple XNU bootargs.c, pinned f6217f8](https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/pexpert/gen/bootargs.c).
The source is Apple's published `xnu-12377.1.9`, not a dump of the running kernel;
the observed missing skips agree with the reproduced behavior. No dependency on
the separate `PE_parse_boot_arg_str` symbol was added to the kext.

Reproduce from the repository root:

```sh
python3 research/mt7902-runK-0011-skiprxfilter/reproduce-bootarg.py
```

The script creates a fresh retained output directory each time and deletes
nothing. The earlier failed C++ compilation is also retained; the passing harness
compiles Apple's functions as C and the driver block as C++.

## What this capture adds to the firmware diagnosis

The snapshots are cumulative. The final log covers initial attach through uptime
362.799 s, including 158.166 s after the first interface enable. Their counts
must not be summed across snapshots.

| Uptime | Observation | Meaning |
|---|---|---|
| 204.633–204.686 | Enable succeeds; automatic scan is deferred. | 0011's initial-scan gate still works. |
| 204.686–204.701 | MAC reconfiguration disables the HAL with `scanning=0`; BSS removal, device removal and MAC-disable replies arrive. | The first MAC restart succeeds this time despite RX-filter setup being sent. The earlier failure is intermittent. |
| 204.701–204.856 | Re-enable succeeds; EDCA and RX filter are sent again. | Firmware has not yet universally stopped responding. |
| 209.261 | A genuine WCL request submits passive scan #1. | Native requests reach the HAL. |
| 210.689, 234.707 | MCU producer/consumer remain 73/72; interrupt count remains 290. | The scan remains pending at the observed queue boundary through 25.446 s after submission. This is now a sustained stall, unlike Run J's short final window. |
| 234.707 | Legacy DMA watchdog starts recovery. | The scan watchdog remains disarmed; this is the separate old watchdog. |
| 237.708–243.709 | Recovery's BSS/device/MAC commands time out behind consumer 72. | These teardown failures follow an already stalled queue. |
| 245.192–248.193 | After a successful firmware reload, a scan-free MAC restart fails at BSS deactivate, producer/consumer 41/41. | Run J's pre-scan failure also recurs in this same capture. |
| 285.850 | After another reload, WCL submits passive scan #2. | A second clean requested-scan interval exists. |
| 287.744, 308.760 | MCU indexes stay 41/40; interrupt count stays 806. | The second scan remains pending through 22.910 s after submission, then the legacy watchdog resets. |
| 319.308–322.309 | Another scan-free BSS deactivate times out at 41/41. | The pre-scan failure repeats. |
| 361.572–362.799 | Scan #3 is submitted; last indexes are 41/40. | Only 1.227 s of this last scan is observed; its eventual fate is unknown. |

Descriptor consumption does not establish successful internal processing. The
pending scan boundary follows the same two asynchronous setup commands, EDCA
and RX filter. There is no evidence here for a firmware scan completing but
Apple failing to display its results, or for a specific 5 GHz RX defect.

## Primary-source research and checks

1. **mt76 freshness:** GitHub's compare API reports the retained reference
   `0936617dc529ff9da0385221d3fa6de732231177` and current `master` as identical.
   A newer mt76 revision does not supply a missing fix in this check.
2. **Command contracts:** reviewed connac2 command headers, asynchronous
   RX-filter/EDCA sends, hardware-scan construction and BSS/device ordering.
   The existing RX-filter payload comparison remains relevant: upstream uses
   the same 68-byte request and a non-waiting send. Layout parity does not prove
   firmware accepted the configuration. References:
   [mt7921 MCU](https://github.com/openwrt/mt76/blob/0936617dc529ff9da0385221d3fa6de732231177/mt7921/mcu.c),
   [filter/lifecycle callers](https://github.com/openwrt/mt76/blob/0936617dc529ff9da0385221d3fa6de732231177/mt7921/main.c),
   [connac MCU transport/scan/BSS builder](https://github.com/openwrt/mt76/blob/0936617dc529ff9da0385221d3fa6de732231177/mt76_connac_mcu.c).
3. **Chip family/runtime PM:** the MT7902 enablement patch explicitly adds it
   to connac2 and leaves runtime PM disabled. Nothing found justifies replacing
   its RX layout wholesale with MT7925 structures.
   [MediaTek maintainer patch](https://lists.infradead.org/pipermail/linux-mediatek/2026-February/103849.html).
4. **Reported Linux timeouts:** issue #1062 includes a first-hand successful
   Linux configuration with the same December 2025 firmware build timestamps.
   Its original reporter's much older firmware and different platform do not
   establish the cause of this macOS failure.
   [Issue and discussion](https://github.com/openwrt/mt76/issues/1062).
5. **Firmware integrity:** a separate backport author's report of timeouts
   disappearing after replacing different-sized firmware prompted a byte-level
   check here. Both arrays embedded in `include/FwBinary.cpp` are **byte-identical**
   to the official linux-firmware files fetched during this investigation. The
   report does not establish a wrong-blob problem in this checkout, and the blank
   `____000000` version field alone is not proof of corrupt firmware.
   [First-hand backport report](https://github.com/willgcr/mt7902-debian-trixie#2-the-wi-fi-firmware),
   [official patch](https://gitlab.com/kernel-firmware/linux-firmware/-/blob/main/mediatek/WIFI_MT7902_patch_mcu_1_1_hdr.bin),
   [official WM](https://gitlab.com/kernel-firmware/linux-firmware/-/blob/main/mediatek/WIFI_RAM_CODE_MT7902_1.bin).

| Firmware | Bytes | SHA-256, embedded and official |
|---|---:|---|
| Patch | 119328 | `d73ba9e982f781221a2b9f10c42031f20a9dce046929fc0d55c791a417efe30a` |
| WM | 716944 | `b5958ac72c71fb8405e080f52d378d02b484812b9f1010c8843727056bbfc998` |

The official downloads are retained as research copies. They were not installed
or substituted into the source.

## Next action

Keep the same 0011 binary. **Replace** the existing `mtk_skip=0x4000a` token
with **`mtk_skip=0x4000a,`**, retaining all other boot arguments. Verify the
registration marker in the pre-enable capture before spending another test on
an inactive skip. See [corrected procedure](MT7902-0011-rxfilter-retest.md).

No 0012 behavioral patch is selected from an ineffective bisection. First obtain
an effective RX-filter-only run. If it still stalls, isolate EDCA separately;
do not combine command skips in this next run.

## Retained artifacts and scope

`research/mt7902-runK-0011-skiprxfilter/` contains extracted a/b/c/d logs,
original-file SHA-256 inventory, cumulative counts, `analysis.json`, `timeline.csv`,
the previous README, the pinned Apple source/manifest, the boot-argument
reproduction and its generated sources/binaries/logs, and firmware comparisons.
Some original IORegistry bytes outside the driver property are not valid UTF-8;
the property was isolated as bytes before decoding. All four extracted driver
logs are valid UTF-8.

No kernel source, existing tests, build binaries, EFI settings or installed
kexts were changed. Source SHA-256 remains
`72fe0c202f43dd8018b86fc37161290f9acd9fc05f35694116f18287aeb947a1`.
No files were deleted.
