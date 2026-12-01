# Run I and patch 0011: initial scan overlaps HAL teardown

2026-11-13, Asia/Manila. Input:
`/Users/rog/Desktop/MT7902-0010-nohome-20261113-112352/`.

## What the new run establishes

The boot arguments include `mtk_cc=PH mtk7902nohome=1`, and the loaded UUID
`E9733C2A-B1F1-3556-9F80-54C594C8ACF7` matches the supplied Tahoe 0010 binary.
There is no initial `0x8ed` channel command. Unlike Run H, initialization succeeds
and START_HW_SCAN is submitted. The next failure is at scan/teardown time.

| Uptime | Driver evidence |
|---|---|
| 160.530 s | HAL enable starts in S_INIT. |
| 160.687 s | Init completes; its automatic passive scan covers 41 channels: 14 at 2.4 GHz and 27 at 5 GHz. |
| 160.687 s | START_HW_SCAN `0x40003` is submitted, seq 11. |
| 160.687 s | HAL disable begins; CANCEL_HW_SCAN `0x4001b` follows, seq 12. |
| 160.687 s | BSS removal `0x20002` follows, seq 13. All three commands are logged in the same millisecond. |
| 163.687 s | `0x20002` times out, MCU cpu=dma=42: descriptors were consumed, but no response arrived. |
| 166.688 s | Next command times out, cpu=43, dma=42: firmware consumption has stopped. |
| 169.688–175.689 s | Re-enable and soft recovery fail with command timeouts; fw_loaded stays 1. |
| 193.702 s | Legacy DMA watchdog forces a hard reload. The newer scan watchdog remains disarmed. |
| 197.162 s | Firmware patch-semaphore command `0x10` times out on the reload, cpu=dma=1. |
| 197.637 s | Recovery ends with error 35 and fw_loaded=0. |

Totals in the last snapshot: one hardware scan, one cancel, zero scan completions,
zero delivered RX frames. The later snapshot shows no recovery. The original
snapshots are unchanged; extracted full logs and counts are retained under
`research/mt7902-runI-0010-nohome/`.

This run gets past the previous pre-scan blocker. It does not establish that the
radio fails independently on either band: no scan is allowed to complete.

## Why an initial scan starts before macOS requests one

`mwx_init_hw()` unconditionally calls `ieee80211_begin_scan()`. That prepares the
net80211 channel cursor and schedules `mwx_newstate_task()`, which immediately
submits a firmware scan. The request is passive here (`scan_type=0 probes=0`)
and not a WCL-requested scan.

Separately, `AirportItlwm::setHardwareAddress()` can mark
`ic_wcl_mac_reconfig=true` and call HAL disable/enable while applying a new MAC.
The log's immediate disable/re-enable matches that path, but the old capture
contains no explicit caller-reason marker. MAC reconfiguration is therefore the
leading explanation for the restart, not a proven call-stack attribution.
0011 logs that flag during disable so the next capture can distinguish it.

The capture cannot identify whether START_HW_SCAN itself, its immediate cancel,
or device removal caused the firmware failure. Avoiding the unsolicited initial
scan removes the overlap shown here without changing scan payloads, cancellation
protocols, firmware, RX mappings, or reset sequences.

Linux's mt7921 start path configures the interface, while hardware scans are
submitted through the separate `mt7921_hw_scan()` request callback. The callback
also acquires the device mutex. This supports separating interface enable from
hardware scan dispatch, but does not establish equivalent serialization in this
port. See [mt76 main.c](https://github.com/openwrt/mt76/blob/0936617dc529ff9da0385221d3fa6de732231177/mt7921/main.c).
The shared command builder is in
[mt76_connac_mcu.c](https://github.com/openwrt/mt76/blob/0936617dc529ff9da0385221d3fa6de732231177/mt76_connac_mcu.c).

## Patch 0011

For MT7902 with AIRPORT_WCL, defer the initial S_INIT -> SCAN task when neither
a WCL scan nor a join is requested. Leave the stack in S_INIT and keep
MWX_FLAG_SCANNING clear. The existing init call still prepares net80211's scan
cursor, avoiding a new uninitialized-channel path.

When WCL later requests a scan, its existing code sets `ic_wcl_scan_requested`
and queues SCAN again. `mwx_newstate()` already exempts SCAN from duplicate-state
suppression, so the earlier deferred task cannot suppress this later request.
Join discovery remains permitted. Other chips and the non-WCL build retain their
automatic initial scan behavior. The 0007 host-probe suppression remains intact.

The extra initial home-channel command is disabled by default after Run H's
failure. The existing `mtk7902nohome=1` argument can remain; explicitly setting
it to zero re-enables that command for diagnosis and is not part of this test.

New diagnostics use the MtkDebugLog ring:

```text
0011 init home channel skipped
0011 initial scan deferred: waiting for WCL request
0011 disable context mac_reconfig=<0/1> scanning=<0/1>
0011 scan dispatch requested=<0/1> join=<0/1> mac_reconfig=<0/1>
```

No changes were made to the reset/watchdog paths. The failed hard reload is a
separate observed problem; this patch does not claim to repair it. Historical
clean-window scan wedges also remain possible after the initial race is removed.

## Validation and delivery

The new host test extracts and executes the actual `mwx_newstate()` and
`mwx_newstate_task()` functions. The retained 0010 implementation fails the
no-request initial-scan regression. 0011 passes initial enable, repeated initial
SCAN during MAC restart, later requested scan, duplicate suppression while a
scan runs, join discovery, scan-error recovery, valid other-chip behavior and
non-WCL behavior. It also checks that every early return releases splnet.

The earlier channel/diagnostic safety tests and 256 scan-request combinations
pass under ASan/UBSan. Tahoe and Sequoia Release builds each compile/link 58
sources and pass the build script's plist, KEXTBUNDLE and kmod-symbol checks.
Both ZIPs pass archive integrity checks. Hardware results for 0011 are pending.

`0011-mwx-defer-initial-MT7902-WCL-scan-until-requested.patch` applies on top of
0010. Application was verified using retained copies of the 0010 source and
`git apply --check`, then applied in the retained verification directory and
compared byte-for-byte against the edited files. No git am was executed.

The working tree already contains 0010 and 0011, uncommitted; do not reapply
either patch here. Neither kext was installed. Original inputs, prior binaries,
patches and build outputs were preserved. No files were deleted.

Tahoe 0011 (macOS 26, including this test machine):

- UUID: `FADD191B-1828-3541-82CF-73D1612966C2`
- Executable SHA-256: `910143649fd4d33a7615886079468fc13a5b329862a54e925590f1356d69ffd8`

Sequoia 0011 (macOS 15.2+):

- UUID: `F08DF3F0-E7B9-3AA3-B53C-C05C71AE0F27`
- Executable SHA-256: `01cb17f06b1ce8679b94308b55b07372cdcc2e6ab6e8a6521cf4a411f131c502`

Build version strings include the suffix `-0011`. A cleanup-free script is
retained at `research/build-0011-preserve.sh`; output lives in
`build/mt7902-0011-validation/Release/{tahoe,sequoia}/`.

Run checks from the repository root:

```sh
python3 tests/mt7902/test-scan-request-lifecycle.py
python3 tests/mt7902/test-enable-safety.py
sh tests/scan/run.sh
```

The lifecycle test's optional `--baseline` reproduction uses the retained source
at `research/0011-base/SimpleMtkWlan/hal_mwx/MtkMwx.cpp` in this workspace.
