# Run P: control the post-device capability query on the same 0012 binary

Prepared 2026-11-17, Asia/Manila. **Completed as Run P.** The explicit device
skip activated and the first post-device query answered. The later BSS timeout
occurred without DEV setup and does not diagnose ordinary interface behavior.
See [Run P results and the next diagnostic](MT7902-0012-runP-and-0013-investigation.md).
This procedure is historical; the next test is [0013](MT7902-0013-test.md).

The completed [Run O](MT7902-0012-runO-investigation.md) loses the capability
reply immediately after unified device activation, before BSS setup or scanning.

This control omits **only device-info update in addition to the two existing
skips**. It checks whether the first `after-dev-enable` capability query answers
without device activation. It does not test usable scanning. Later BSS setup is
intentionally operating without device activation and may fail.

## Binary and boot arguments

Keep the installed Tahoe 0012 binary:

```text
UUID B8248EF0-41BF-3FFD-8257-C991C2D79AEE
```

No rebuild, reinstall or source patch is required. Using the normal manual
OpenCore editing procedure, change the **single existing** `mtk_skip` token to:

```text
mtk_skip=0x4001d,0x4000a,0x20001,
```

The WiFi-specific arguments together should be:

```text
mtk_cc=PH mtk7902nohome=1 mtk_skip=0x4001d,0x4000a,0x20001, mtk7902mcudiag=1
```

Preserve all other required Hackintosh arguments. Do not create a second
`mtk_skip` token. Retain the comma/string syntax. Leave `mtk7902scanwd` and
`mtk7902passive` unset. Save WiFi OFF and reboot for a fresh firmware instance.

## Capture

Wait 60 seconds after login with WiFi still off, then use one Terminal session:

```sh
capture_dir="$HOME/Desktop/MT7902-0012-skipdev-control-$(date +%Y%m%d-%H%M%S)"
mkdir -p "$capture_dir"
nvram boot-args > "$capture_dir/boot-args.txt"
sysctl -n kern.bootargs > "$capture_dir/kernel-boot-args.txt" 2>&1
kextstat | grep -i mtk > "$capture_dir/kextstat.txt"
ioreg -p IOService -l -w0 > "$capture_dir/mtk-a.ioreg"
cat "$capture_dir/kextstat.txt"
grep -E '0012 MCU phase diagnostics|boot-arg mtk_skip:' "$capture_dir/mtk-a.ioreg"
printf 'Capture directory: %s\n' "$capture_dir"
sync
```

Required before enable:

```text
Loaded UUID B8248EF0-41BF-3FFD-8257-C991C2D79AEE
0012 MCU phase diagnostics enabled=1
boot-arg mtk_skip: cmd=0x0004001d
boot-arg mtk_skip: cmd=0x0004000a
boot-arg mtk_skip: cmd=0x00020001
```

If the identity or any registration is missing, preserve this capture and stop
with WiFi off. Otherwise enable WiFi once and open the network list once.
After approximately 10 seconds:

```sh
ioreg -p IOService -l -w0 > "$capture_dir/mtk-b.ioreg"
sync
```

Wait another 30 seconds without toggling:

```sh
ioreg -p IOService -l -w0 > "$capture_dir/mtk-c.ioreg"
sync
```

Wait another 60 seconds without toggling:

```sh
ioreg -p IOService -l -w0 > "$capture_dir/mtk-d.ioreg"
grep -E '0012 |mtk_skip|scan request|scan done|timeout|DMA stall' \
    "$capture_dir/mtk-d.ioreg" > "$capture_dir/diagnostic-markers.txt"
sync
```

Preserve and return the whole directory, even if the first relevant query fails.
The short grep is a convenience; it does not replace full IORegistry captures.
Do not toggle again to recover before collecting the snapshots.

## Interpret the first enable, not later recovery cascades

An explicit `skip cmd=0x00020001 per mtk_skip` must precede the first
`after-dev-enable` probe. A logged `dev-enable ... fw_status=0` in this control
is the skip's fabricated success, not firmware acceptance. There should be no
ordinary `mcu tx cmd=0x00020001` submission.

| First post-device checkpoint | Meaning |
|---|---|
| Explicit device skip; probe returns `rv=0` with a real reply | Removing activation permits the following query in this control. Activation/query interaction is a stronger candidate; this does not prove a fix. |
| Explicit device skip; probe still times out | Activation is unnecessary for this failure. Investigate query behavior, preceding setup and transport. |
| `before-dev-enable` fails | The earliest boundary moved; analyze that failure first. |
| No explicit device skip or wrong UUID | Control is not established; retain data before changing anything further. |

Network discovery, later BSS errors and later scan outcomes are not the endpoint
because device setup is deliberately omitted. The same binary and normal
sequence-number allocation are preserved by the existing skip implementation.

This configuration is diagnostic only. Restore the previous `mtk_skip` token
after the capture before evaluating ordinary WiFi behavior. No deletion or
automatic kext/EFI modification is part of this procedure.
