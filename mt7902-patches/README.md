# MT7902 patches — Run P complete; 0013 register-probe diagnostic ready

The latest Tahoe diagnostic is [0022 startup RX path A/B](MT7902-0022-test.md). It follows [0021 BSS reply timing](MT7902-0021-test.md) and is ready for same-build hardware comparison.

Updated 2026-11-17, Asia/Manila. Hardware under test: Ryzen 7 7700,
ASUS B650M AYW-WiFi, 32 GB DDR5, MT7902 `14c3:7902`, subsystem `1a3b:6040`.
The older context files' Vivobook description does not describe this test machine.

## Current result

Run P confirms the device-info skip on the expected 0012 binary. The first
post-device capability query **now answers** (sequence 9, real 500-byte reply),
where Run O timed out after actual device activation. The later BSS command
times out at 39/39, but P deliberately omitted DEV setup: that later failure
cannot judge a normally configured interface. No scan is submitted.

Activation or its interaction with the interleaved capability query is a stronger
candidate. The underlying cause remains unproven. The third capability query and
sequence 9 can work. Older runs received 14 or more events, so O/P stopping at
13 events is not a universal ring/count limit. Historical EXT setup remains a
compatibility lead; no activation protocol conversion is made here.

**0013 is built and host-tested; hardware validation is pending.** Opt-in
`mtk7902mcudiag=2` uses an independent MCU register-read query with address/value
validation. Both timeout paths capture bounded RX-ring, interrupt and ownership
state before scheduling existing recovery. Device/BSS request bodies, firmware,
ring layout and reset policy are unchanged. This is not a confirmed scanning fix.

**Next action: Run Q, install the supplied 0013 Tahoe bundle.** Restore actual
device activation by removing `0x20001` from the skip list, and use mode 2:
`mtk_cc=PH mtk7902nohome=1 mtk_skip=0x4001d,0x4000a, mtk7902mcudiag=2`.
Preserve other Hackintosh arguments, boot with WiFi off and capture one enable.
Required UUID: `B9D02948-CD97-3E86-8C5D-8D12D785F609`. The before-device register
query must answer before interpreting later phases.

- [Run P evidence and 0013 implementation/validation](MT7902-0012-runP-and-0013-investigation.md)
- [Pending 0013 hardware procedure](MT7902-0013-test.md)
- [0013 Tahoe diagnostic archive](AirportMtkWlan-0013-tahoe-regdiag-20261117.zip)
- [0013 source patch against 0012](0013-mwx-probe-MT7902-registers-and-snapshot-MCU-timeouts.patch)

Main was fetched on 2026-11-17 at `3526eb7` (the fork and upstream agree).
The current 0013 candidate has four simulated merge conflicts in `MtkMwx.cpp`,
plus an ASPM-policy overlap outside conflict markers. A host model reproduces
an MSI rearm event-stranding case in the current handler that main handles.
The [main compatibility review](MT7902-main-3526eb7-compatibility-review.md)
ranks selective IRQ/RX and lifecycle backports. No upstream code was integrated;
0013 remains the pending hardware-test baseline.

- [Run O evidence, payload validation and expanded source research](MT7902-0012-runO-investigation.md)
- [Completed Run P device-activation control](MT7902-0012-skipdev-control-test.md)

- [Run N evidence, 0012 implementation and validation](MT7902-0011-runN-and-0012-investigation.md)
- [Completed Run O 0012 hardware procedure](MT7902-0012-test.md)
- [0012 Tahoe diagnostic archive, handoff copy](AirportMtkWlan-0012-tahoe-mcudiag-handoff-20261114.zip)
- [0012 source patch](0012-mwx-trace-MT7902-MCU-phases-and-stop-on-Darwin-errors.patch)
- [Run M EDCA result and actual-reference audit](MT7902-0011-runM-investigation.md)
- [Completed test omitting both setup commands](MT7902-0011-skip-both-test.md)
- [Run L effective skip result and EDCA comparison](MT7902-0011-runL-investigation.md)
- [Completed EDCA-only test procedure](MT7902-0011-edca-bisect-test.md)
- [Run K evidence, parser reproduction and upstream research](MT7902-0011-runK-investigation.md)
- [Completed RX-filter-only retest procedure](MT7902-0011-rxfilter-retest.md)
- [Run J detailed investigation](MT7902-0011-runJ-investigation.md)
- [Original RX-filter test procedure, superseded](MT7902-0011-rxfilter-bisect-test.md)
- [0011 implementation and validation](MT7902-0011-investigation.md)
- Matching existing macOS 26 bundle:
  `build/mt7902-0011-validation/Release/tahoe/AirportMtkWlan.kext`.
  The previously linked ZIPs are currently absent; the bundle remains available.

Source already contains 0010–0013, uncommitted; do not apply their patches again
here. The 0013 patch targets a separate 0012 checkout. Host ASan/UBSan checks pass
both query modes and actual timeout/snapshot functions, with 36 baseline payload
comparisons. Tahoe compiles/links 58 sources and passes bundle checks. Archive
integrity and patch application to retained 0012 pass. Only Tahoe 0013 is supplied.
No installed kext or boot configuration was changed. All prior binaries and
original captures remain; no files were deleted.

Artifact check for CONTEXT4: the original 0012 ZIP path was absent, although its
verified bundle remained. It was repackaged without rebuilding as
`AirportMtkWlan-0012-tahoe-mcudiag-handoff-20261114.zip`; the archive hash matches
the original verified ZIP. `research/mt7902-0012-handoff-package.json` records it.

Run K also verified both embedded MT7902 firmware blobs byte-for-byte against
official linux-firmware. Its original single-number skip did not activate;
the trailing-comma workaround is now confirmed on hardware by Run L.

Run N completed the four-configuration EDCA/RX-filter omission comparison;
neither command was required for its failure. Those skip tests are finished.
Run O evidence remains in `research/mt7902-runO-0012-mcudiag-20261117/`; Run P is
retained in `research/mt7902-runP-0012-skipdev-control-20261117/`. Exact pre-0013
source/tests survive in `research/0013-base/`. Build identities are recorded in
`research/mt7902-0013-builds.json`; prior binaries, including 0012, are unchanged.

## Reference provenance

The user confirms that the original Linux MT7902 reference was
**hmtheboy154/mt7902**. The HAL is OpenBSD-mwx-derived. OpenWrt mt76 was a
secondary upstream comparison source in the recent investigations.

The actual reference is now retained at archived `backport` commit
`9d302626688709ebf27dda597fdbce274efecea1` under
`research/hmtheboy154-mt7902-20261114/`; the exact historical porting commit is
unknown. Critical EDCA/RX-filter/scan/header routines and wire structures match
the previously retained OpenWrt snapshot. The BSS builder has later upstream
returned-status handling differences, documented in the Run M report. Both
firmware Git blob IDs match the embedded content. The audit found no changed
contract that invalidates the specific earlier payload comparisons.

Previous results: [Run H](MT7902-0010-runH-results.md).

See [the investigation and source references](MT7902-0010-investigation.md)
and [the hardware test procedure](MT7902-0010-test.md).

## Historical 0010 deliverables and checkout

- `0010-mwx-validate-initial-channel-and-bound-scan-diagnostics.patch`: source
  and regression tests, based on 0009 commit `430c9a5` in this checkout.
- The historical Tahoe/Sequoia ZIPs are currently absent. Retained bundles are
  under `build/mt7902-0010-validation/Release/{tahoe,sequoia}/`.

The 0010 changes are already present in the local working tree, uncommitted.
Do not apply the 0010 patch again to this same working tree. It is provided for a
separate checkout containing 0001–0009. Patch application was verified against
retained copies of the 0009 files using `git apply --check` and `git apply`;
the results exactly matched the edited source. No `git am` was executed.

No kext was installed or loaded. Both binaries are developer builds with the
existing unsigned build configuration. Existing build outputs were retained.
No files were deleted. The original `build-macos.sh` and `tests/run-all.sh`
contain cleanup commands, so those scripts were not executed as written.

## Historical 0010 validation

- Actual 0009 channel builder: UBSan reproduces a null member access with an
  allocated BSS whose channel is `IEEE80211_CHAN_ANYC` (`NULL`).
- Actual 0009 diagnostic loop: UBSan reproduces index 64 outside a 64-entry
  array when the firmware-reported completion count exceeds 64.
- Fixed functions: ASan/UBSan pass first enable, invalid defaults, associated
  channel/width, valid MT7921 behavior, and every completion count 0–255 with
  maximum byte values.
- Existing scan-request test: 256 chip/channel/allocation-poison/background
  combinations plus allocation/send failures pass. Its stale stubs were updated
  to understand the MT7902 fields and zero dwell introduced before 0010.
- Release compilation and linking: 58 sources each for Tahoe and Sequoia;
  build script plist, KEXTBUNDLE, and kmod-symbol checks pass.
- Run H: hardware enable survived; hardware scan submission and discovery remain blocked by the initial channel-command timeout.

Reproduce host checks from the repository root:

```sh
python3 tests/mt7902/test-enable-safety.py --baseline
python3 tests/mt7902/test-enable-safety.py
sh tests/scan/run.sh
```

Generated host sources, binaries, and sanitizer logs are retained in
`build/mt7902-host-safety/`. The baseline option refers to this checkout's
0009 commit. For builds without cleanup, the prepared script is
`research/build-0010-preserve.sh`; its output is
`build/mt7902-0010-validation/Release/{tahoe,sequoia}/AirportMtkWlan.kext`.

Executable SHA-256 (inside each bundle):

```text
tahoe    565e7d0359e802366efbeff0f8f09e9f94004b965fb76c565cda96390b1ffae9
sequoia  19c985de2bdb74b871f8a8abc209561613aab5841c67b8e92241f232d2125f26
```

The binary's existing Git version string still reflects base commit `430c9a5`;
identify 0010 using the executable hash and the `0010 HAL enable` breadcrumbs.
