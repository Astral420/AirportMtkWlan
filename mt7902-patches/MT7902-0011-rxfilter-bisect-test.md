# One-variable test: skip only RX-filter setup with the installed 0011 binary

**Superseded after Run K:** single numeric `mtk_skip=0x4000a` does not activate
the 0011 skip parser. Use [the corrected retest](MT7902-0011-rxfilter-retest.md)
with `mtk_skip=0x4000a,` and confirm registration before enabling WiFi.
The original instructions below are retained as the record of the completed run.

No rebuild or new kext is required. Keep Tahoe 0011, whose UUID is
`FADD191B-1828-3541-82CF-73D1612966C2`.

1. Append `mtk_skip=0x4000a` to the existing OpenCore boot-args value. Preserve
   all existing Hackintosh arguments and `mtk_cc=PH mtk7902nohome=1`.
   Leave `mtk7902scanwd` and `mtk7902passive` unset. Do not add a second skipped
   command in this run.
2. Reboot with WiFi off; wait 60 seconds after login.
3. Before enabling, run:

```sh
capture_dir="$HOME/Desktop/MT7902-0011-skiprxfilter-$(date +%Y%m%d-%H%M%S)"
mkdir -p "$capture_dir"
nvram boot-args > "$capture_dir/boot-args.txt"
kextstat | grep -i mtk > "$capture_dir/kextstat.txt"
ioreg -p IOService -l -w0 > "$capture_dir/mtk-a.ioreg"
sync
printf 'Capture directory: %s\n' "$capture_dir"
```

4. Enable WiFi once and open the network list once. After about 10 seconds:

```sh
ioreg -p IOService -l -w0 > "$capture_dir/mtk-b.ioreg"
sync
```

5. Wait another 30 seconds, without toggling, and capture:

```sh
ioreg -p IOService -l -w0 > "$capture_dir/mtk-c.ioreg"
sync
```

6. Wait another 60 seconds, still without toggling, and capture:

```sh
ioreg -p IOService -l -w0 > "$capture_dir/mtk-d.ioreg"
grep 'SimpleMtkWlan-mwx' "$capture_dir/mtk-d.ioreg" > "$capture_dir/mwx-d.log"
sync
```

Return the complete directory and whether any networks appeared. The longer
window matters: the last supplied queue observation was only 1.637 seconds after the
post-recovery scan submission. The capture did not show that scan's eventual
completion or timeout.

Expected diagnostic confirmation:

```text
boot-arg mtk_skip: cmd=0x0004000a
skip cmd=0x0004000a per mtk_skip
```

There should be no ordinary `mcu tx cmd=0x0004000a` submission. The existing
`init rxfilter mcu enable rv=0` log may remain because the skip intentionally
returns success; use the explicit skip marker to verify the test.

The important outcomes are whether `0x20002` teardown still times out, whether
MCU consumer indexes keep moving, whether the driver re-enables successfully,
and whether scan completion arrives. Network results may remain empty because
this test deliberately omits RX-filter configuration; that alone would not
invalidate a finding that command processing recovered.

Keep the full ioreg snapshots. The convenience grep omits MCU event/timeout lines
that start with `mwx0:`. Avoid another off/on toggle before capturing; start a
separate test from a fresh reboot if needed.

The skip argument is for this diagnostic run. Return to the baseline arguments
before a later baseline comparison; do not treat it as a permanent driver fix.
