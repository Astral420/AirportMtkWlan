# 0011 test: omit both EDCA and RX-filter setup

**Completed in Run N:** both omissions activated and the fault remained.
The setup-command comparison is complete. See [Run N and 0012 findings](MT7902-0011-runN-and-0012-investigation.md)
and [the new phase-diagnostic test](MT7902-0012-test.md).
The protocol below is retained as historical evidence.

Both single-command tests reproduced the fault. This run completes the
comparison by keeping EDCA omitted and additionally omitting RX-filter setup.
Keep the same Tahoe 0011 binary; no rebuild is needed.

1. Replace the current `mtk_skip=0x4001d,` token with exactly:

   ```text
   mtk_skip=0x4001d,0x4000a,
   ```

   Use one `mtk_skip` token. Select only those two IDs. The syntax has been
   checked against the actual XNU/0011 parser. Preserve `mtk_cc=PH
   mtk7902nohome=1` and all other required Hackintosh arguments. Leave
   `mtk7902scanwd` and the passive diagnostic flag unset.
2. Reboot with WiFi off; wait 60 seconds after login.
3. Capture and verify registration before enabling:

```sh
capture_dir="$HOME/Desktop/MT7902-0011-skipboth-$(date +%Y%m%d-%H%M%S)"
mkdir -p "$capture_dir"
nvram boot-args > "$capture_dir/boot-args.txt"
sysctl -n kern.bootargs > "$capture_dir/kernel-boot-args.txt" 2>&1
kextstat | grep -i mtk > "$capture_dir/kextstat.txt"
ioreg -p IOService -l -w0 > "$capture_dir/mtk-a.ioreg"
grep -F 'boot-arg mtk_skip:' "$capture_dir/mtk-a.ioreg"
printf 'Capture directory: %s\n' "$capture_dir"
sync
```

Registration must show exactly these two IDs:

```text
cmd=0x0004001d
cmd=0x0004000a
```

If either is missing or another command is registered, keep the capture and
stop before enabling. The loaded UUID should remain
`FADD191B-1828-3541-82CF-73D1612966C2`.

4. Enable WiFi once and open the network list once. After about 10 seconds:

```sh
ioreg -p IOService -l -w0 > "$capture_dir/mtk-b.ioreg"
sync
```

5. Wait another 30 seconds without toggling:

```sh
ioreg -p IOService -l -w0 > "$capture_dir/mtk-c.ioreg"
sync
```

6. Wait another 60 seconds without toggling:

```sh
ioreg -p IOService -l -w0 > "$capture_dir/mtk-d.ioreg"
grep -E 'mtk_skip|mcu tx cmd=0x000400(1d|0a)|scan request|scan done|timeout|DMA stall' \
    "$capture_dir/mtk-d.ioreg" > "$capture_dir/diagnostic-markers.txt"
sync
```

Return the entire new directory and whether any networks appeared.

An effective run must show explicit skips for both commands and **zero ordinary
submissions** of either `0x0004001d` or `0x0004000a`. Existing `init set tx ok`
and `init rxfilter ... rv=0` lines can remain because skips return success.

Judge BSS/device replies, successful re-enable, continuing MCU consumer progress
and scan completion. Empty network results alone do not establish continued MCU
failure because RX-filter setup is deliberately omitted.

This is a diagnostic configuration, not a permanent EDCA/RX-filter fix.
See [Run M findings and reference-source audit](MT7902-0011-runM-investigation.md).
