# Next test: skip initial home-channel tuning with the existing 0010 build

No rebuild or replacement kext is required. Keep the installed Tahoe 0010 build.

1. In the boot-args value used by OpenCore, append `mtk7902nohome=1`. Preserve
   `mtk_cc=PH` and all existing Hackintosh arguments. Leave `mtk7902scanwd`,
   `mtk7902passive`, and `mtk_skip` unset. Do not replace the whole value with
   just the new argument.
2. Reboot with WiFi off. Wait 60 seconds after login. Use a fresh reboot because
   the previous run's firmware was unresponsive and toggling did not reload it.
3. Before enabling WiFi, run:

```sh
capture_dir="$HOME/Desktop/MT7902-0010-nohome-$(date +%Y%m%d-%H%M%S)"
mkdir -p "$capture_dir"
nvram boot-args > "$capture_dir/boot-args.txt"
kextstat | grep -i mtk > "$capture_dir/kextstat.txt"
ioreg -p IOService -l -w0 > "$capture_dir/mtk-a.ioreg"
sync
printf 'Capture directory: %s\n' "$capture_dir"
```

4. Enable WiFi once through Control Center. Do not toggle it again before
   capturing the result. After approximately 30 seconds, run in the same Terminal:

```sh
ioreg -p IOService -l -w0 > "$capture_dir/mtk-b.ioreg"
grep 'SimpleMtkWlan-mwx' "$capture_dir/mtk-b.ioreg" > "$capture_dir/mwx-b.log"
sync
```

If the machine remains responsive but still shows no networks, take one further
snapshot about 30 seconds later without toggling WiFi:

```sh
ioreg -p IOService -l -w0 > "$capture_dir/mtk-c.ioreg"
sync
```

Return the capture directory and whether networks appeared. Full ioreg files are
needed: the convenience grep omits timeout and MCU-event lines that have a
`mwx0:` prefix rather than `SimpleMtkWlan-mwx:`.

This run's kernel stream captured no HAL IOLog breadcrumbs even with a verified
0010 binary. A new stream is optional; the complete ioreg snapshots are the
primary evidence for this responsive-machine test.

Expected first distinction: no initial `mcu tx cmd=0x000008ed`; look next for
`mcu tx cmd=0x00040003` and `scan request`. Actual discovery requires scan
completion and received beacons/probe responses, not just command submission.
The existing skip breadcrumb is IOLog-only, so its absence from ioreg is expected.
