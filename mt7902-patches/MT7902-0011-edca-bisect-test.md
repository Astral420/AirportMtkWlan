# 0011 test: skip only EDCA, restore RX-filter setup

**Completed in Run M:** EDCA omission activated, but pre-scan and pending-scan
failures remained. See [Run M findings](MT7902-0011-runM-investigation.md) and
[the next test omitting both commands](MT7902-0011-skip-both-test.md).
The instructions below are retained as the completed run's protocol.

Run L confirmed the RX-filter-only skip and reproduced the fault. This next run
tests EDCA separately against the original baseline. Keep the existing 0011
binary; there is no rebuild or new kext.

1. Replace the existing token `mtk_skip=0x4000a,` with exactly:

   ```text
   mtk_skip=0x4001d,
   ```

   The trailing comma is required by the current parser workaround. There must
   be only one `mtk_skip` token and only this one selected command. Do not retain
   `0x4000a` in its list: RX-filter setup must run normally for this comparison.
   Preserve `mtk_cc=PH mtk7902nohome=1` and every required Hackintosh argument.
   Leave `mtk7902scanwd` and the passive diagnostic flag unset.
2. Reboot with WiFi off; wait 60 seconds after login.
3. Before enabling, run:

```sh
capture_dir="$HOME/Desktop/MT7902-0011-skipedca-$(date +%Y%m%d-%H%M%S)"
mkdir -p "$capture_dir"
nvram boot-args > "$capture_dir/boot-args.txt"
sysctl -n kern.bootargs > "$capture_dir/kernel-boot-args.txt" 2>&1
kextstat | grep -i mtk > "$capture_dir/kextstat.txt"
ioreg -p IOService -l -w0 > "$capture_dir/mtk-a.ioreg"
grep -F 'boot-arg mtk_skip:' "$capture_dir/mtk-a.ioreg"
printf 'Capture directory: %s\n' "$capture_dir"
sync
```

The registration output must show **only `cmd=0x0004001d`**. If missing or if it
also shows `0x0004000a`, retain the capture and stop before enabling WiFi.
The loaded UUID should remain `FADD191B-1828-3541-82CF-73D1612966C2`.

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

An effective run has:

```text
boot-arg mtk_skip: cmd=0x0004001d
skip cmd=0x0004001d per mtk_skip
mcu tx cmd=0x0004000a ...
```

There must be no ordinary `mcu tx cmd=0x0004001d` submission and no RX-filter
skip. `init set tx ok` can still appear because the diagnostic skip returns
success; use the explicit markers to establish what actually reached the ring.

Look for successful BSS deactivation/device removal, successful HAL re-enable,
continuing MCU consumption and `scan done` events. This test does not establish
a permanent EDCA configuration, and a negative result does not by itself prove
that BSS deactivation is the original firmware trigger.

See [Run L evidence and source comparison](MT7902-0011-runL-investigation.md).
