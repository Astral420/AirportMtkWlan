# Corrected 0011 RX-filter-only test

**Completed in Run L:** the skip activated, but both pre-scan MCU failure and
a sustained pending scan remained. See [Run L findings](MT7902-0011-runL-investigation.md)
and [the next EDCA-only test](MT7902-0011-edca-bisect-test.md).
The instructions below are retained as the completed run's protocol.

Run K supplied the requested argument, but the driver's numeric/string parsing
bug prevented it from activating. This procedure changes only its syntax. The
trailing comma was validated against Apple's actual parser and the unchanged
0011 attach block under ASan/UBSan. It still selects only one command.

1. Keep installed Tahoe 0011, UUID
   `FADD191B-1828-3541-82CF-73D1612966C2`. No rebuild is needed.
2. In the existing OpenCore boot-args, **replace**:

   ```text
   mtk_skip=0x4000a
   ```

   with exactly:

   ```text
   mtk_skip=0x4000a,
   ```

   The final comma is intentional. Keep `mtk_cc=PH mtk7902nohome=1` and all
   required Hackintosh arguments. Use one `mtk_skip` token. Leave the scan
   watchdog/passive diagnostic arguments unset; skip no additional commands.
3. Reboot with WiFi off and wait 60 seconds after login.
4. Capture before enabling:

```sh
capture_dir="$HOME/Desktop/MT7902-0011-skiprxfilter-fixed-$(date +%Y%m%d-%H%M%S)"
mkdir -p "$capture_dir"
nvram boot-args > "$capture_dir/boot-args.txt"
sysctl -n kern.bootargs > "$capture_dir/kernel-boot-args.txt" 2>&1
kextstat | grep -i mtk > "$capture_dir/kextstat.txt"
ioreg -p IOService -l -w0 > "$capture_dir/mtk-a.ioreg"
grep -F 'boot-arg mtk_skip: cmd=0x0004000a' "$capture_dir/mtk-a.ioreg"
printf 'Capture directory: %s\n' "$capture_dir"
sync
```

**The grep must print the registration marker before proceeding.** If it prints
nothing, retain this capture and stop the test with WiFi off. A configured
argument alone does not prove the driver registered a skip.

5. Enable WiFi once and open the network list once. After about 10 seconds,
   run in the same Terminal:

```sh
ioreg -p IOService -l -w0 > "$capture_dir/mtk-b.ioreg"
sync
```

6. Wait another 30 seconds without toggling:

```sh
ioreg -p IOService -l -w0 > "$capture_dir/mtk-c.ioreg"
sync
```

7. Wait another 60 seconds without toggling:

```sh
ioreg -p IOService -l -w0 > "$capture_dir/mtk-d.ioreg"
grep -E 'mtk_skip|mcu tx cmd=0x0004000a|scan request|scan done|timeout|DMA stall' \
    "$capture_dir/mtk-d.ioreg" > "$capture_dir/diagnostic-markers.txt"
sync
```

Return the entire new capture directory and whether networks appeared. Keep the
full snapshots: a filtered log is not a replacement for them.

An effective test must have:

```text
boot-arg mtk_skip: cmd=0x0004000a
skip cmd=0x0004000a per mtk_skip
```

It must have **zero** ordinary `mcu tx cmd=0x0004000a` submissions. The misleading
`init rxfilter mcu enable rv=0` message may remain because the diagnostic skip
deliberately returns success.

Judge command replies, MCU consumer progress, HAL restart and scan completion.
Empty network results alone do not refute recovery because filter setup was
deliberately omitted. This skip is diagnostic and does not establish a permanent
RX-filter configuration.

If the corrected skip restores command progress, investigate filter semantics
and timing before making a permanent change. If the same failure remains, the
next run should isolate EDCA (`0x4001d`) separately, using string-form syntax;
that is a later decision, not an additional skip for this run.

No new kext or 0012 patch accompanies this test. The source remains the 0011
source tested in Run K. See [the evidence and reproduction](MT7902-0011-runK-investigation.md).
