# MT7902: why patch 0009 can still freeze immediately on enable

2026-11-13, Asia/Manila. Evidence: current checkout at 0009 (`430c9a5`),
`mtk-a.ioreg`, both supplied context documents, and the user's confirmation
that the 0009 freeze happened immediately after enabling WiFi.

## Strongest finding: the 0008 home-channel call reads an uninitialized BSS channel

The actual code path is:

```text
preinit
  ieee80211_media_init
    ieee80211_node_lateattach
      ic_bss allocated; ni_chan = IEEE80211_CHAN_ANYC = NULL

first WiFi enable
  MtkMwx::enable -> mwx_init -> mwx_init_hw
    [0008 addition] mt7921_mcu_set_chan_info(CHANNEL_SWITCH)
      station + non-null ic_bss -> channel = ic_bss->ni_chan
      channel->ic_freq  <-- NULL dereference
    ieee80211_begin_scan  <-- has not run yet
```

`ic_bss != NULL` does not imply `ic_bss->ni_chan != NULL`.
The new home-channel call is before `ieee80211_begin_scan()`, which eventually
sets up the scan channel. Also, `ieee80211_reset_scan()` can replace the NULL
with a scan iterator sentinel at `ic_channels[255]`; that entry is not an
operating home channel. Both states must be handled.

Relevant local source anchors:

- `mtk80211/openbsd/net80211/ieee80211.c`: `ieee80211_media_init()` calls
  `ieee80211_node_lateattach()`.
- `mtk80211/openbsd/net80211/ieee80211_node.c`: late attach explicitly initializes
  `ni_chan` to `IEEE80211_CHAN_ANYC`; reset_scan uses the channel-255 sentinel.
- `mtk80211/openbsd/net80211/ieee80211_var.h`: `IEEE80211_CHAN_ANYC` is NULL.
- `SimpleMtkWlan/hal_mwx/MtkMwx.cpp`: 0008 added the early channel command;
  the old station selector prefers the BSS channel over `ic_ibss_chan`.

The context document describes 0008's command as using `ic_ibss_chan` and
20 MHz. That is the intended behavior, but the actual helper did not enforce
it. This discrepancy is material to the diagnosis.

The host regression extracts and executes the actual 0009 builder, with a valid
default channel and the initial NULL BSS channel. UBSan reports:

```text
runtime error: member access within null pointer of type 'struct ieee80211_channel'
```

This establishes a code defect. It does not provide a panic backtrace from the
user's machine. The immediate timing and introduction in 0008 make it the
leading explanation for this freeze. The different 0001–0007 test methodology
means those runs alone cannot prove every off-to-on lifecycle path was sound.

## What the pre-enable snapshot establishes

The extracted driver log is retained at `research/mt7902-0010-pre-enable.log`.
It shows successful firmware startup, NIC capability processing, net80211
initialization and attachment by uptime 1.034 s. It contains
`preinit scan watchdog armed=0`. Its last logged activity is at uptime 60.638 s.
There is no `HAL enable begin`, `init set home channel`, or scan request.

This is evidence that attachment completed before the test. It cannot reveal
where the later enable froze. There is no post-enable snapshot or 0009 freeze
stream to analyze.

The snapshot also reports `6ghz=1 streams=1 antenna_mask=0x1`, which disagrees
with parts of the historical context. Capability interpretation should be
checked later against the actual NIC-cap TLVs. 0010 does not alter it.

## Second defect: firmware-controlled diagnostic array bounds

0008 uses `event->complete_channel_num` directly as the bound for arrays with
64 elements. The reported count is an unsigned byte and can exceed 64. UBSan
reproduces an index-64 out-of-bounds access in the actual old dump loop.

0010 clamps the count to 64 and checks snprintf's return before advancing its
buffer position. With the current uint8 fields, 32 maximum-width entries occupy
384 bytes plus the terminator, which fits the existing 400-byte buffer. A
normal, bounded 32-entry line therefore is not evidence of a buffer overflow;
the unchecked firmware count is the reproduced defect. The snprintf guard is
additional defensive handling.

This diagnostic executes on scan completion, so it is a weaker explanation for
an immediate first-enable freeze than the early null-channel dereference.

## What Linux mt76 confirms

The six reviewed source files are retained in `research/mt76-20261113/`, pinned
to openwrt/mt76 commit `0936617dc529ff9da0385221d3fa6de732231177`
(committer date 2026-10-28). `manifest.json` records URLs and SHA-256 hashes.
Web search results were used to locate sources; driver code and the maintainer's
patches take precedence over installer READMEs and anecdotal reports.

| Finding | Primary source | Implication for this port |
|---|---|---|
| Channel setup uses `phy->mt76->chandef`, including its channel, center and width | [mt7921/mcu.c](https://github.com/openwrt/mt76/blob/0936617dc529ff9da0385221d3fa6de732231177/mt7921/mcu.c) | Copying the command location without a valid host channel definition is insufficient. A newly allocated BSS is not the Linux PHY chandef. |
| Start sends SET_RX_PATH; channel-switch setup is a separate path | [mt7921/main.c](https://github.com/openwrt/mt76/blob/0936617dc529ff9da0385221d3fa6de732231177/mt7921/main.c) | 0008's extra tuning command is an experiment. Its effect on the original scan wedge is unproven. |
| MT7902 overrides MCU WM TX queue to 15, shares a larger RX0 event ring and has no MCU WA ring | [maintainer DMA patch](https://lists.infradead.org/pipermail/linux-mediatek/2026-February/103845.html), [current pci.c](https://github.com/openwrt/mt76/blob/0936617dc529ff9da0385221d3fa6de732231177/mt7921/pci.c) | These key architectural choices already exist in this kext; this freeze does not justify blindly changing RX ring topology. |
| The secondary WM completion mask is zero for MT7902 | [maintainer IRQ-map patch](https://lists.infradead.org/pipermail/linux-mediatek/2026-February/103844.html) | Keep the MT7902 interrupt quirk; a blanket MT7925 mapping is unsupported. |
| Hardware scan builder uses zero timing for connac2, split scan, and up to 32 primary + 32 extra channels | [mt76_connac_mcu.c](https://github.com/openwrt/mt76/blob/0936617dc529ff9da0385221d3fa6de732231177/mt76_connac_mcu.c) | Earlier timing/list changes have a real reference. This does not establish byte-for-byte parity of every request or its IEs. |
| Normal scan completion clears scan state and notifies mac80211; explicit cancellation is separate | [mt7921_scan_work](https://github.com/openwrt/mt76/blob/0936617dc529ff9da0385221d3fa6de732231177/mt7921/main.c) | Preserve 0008's removal of the redundant cancel-after-done while testing the enable fix. |
| The maintainer's MCU enablement explicitly calls out runtime-PM limitations | [MT7902 MCU support patch](https://lists.infradead.org/pipermail/linux-mediatek/2026-February/103849.html) | Do not introduce runtime sleep changes during this freeze investigation. |

[mt76 issue #1062](https://github.com/openwrt/mt76/issues/1062) describes a
Linux initialization timeout on different hardware and firmware. It is useful
background for command-timeout analysis, but is not proof of this macOS freeze
mechanism. No reviewed source supplies a verified fix for this exact Hackintosh
power-toggle freeze.

## Corrections to earlier conclusions

- The assertion that repeated firmware reloads caused this immediate freeze was
  a hypothesis, not established by a captured driver trace. The null-channel
  defect is now reproducible independently of any reset or firmware action.
- Disarming 0009's new scan watchdog does not disable the older DMA watchdog.
- 0009's reset counter is cleared in `mwx_preinit()`. Hard recovery invokes
  preinit, so the advertised three-reset cap is not a cap across reloads.
  0010 leaves this separate recovery behavior unchanged; keep the scan watchdog
  disarmed during the next test.
- IOLog breadcrumbs improve visibility but are not guaranteed to survive a hard
  freeze and forced power loss. A running log stream and `sync` improve the
  opportunity to retain evidence, without making persistence certain.
- A firmware scan wedge and a host kernel memory fault require separate
  diagnoses. Surviving enable will not itself establish that scanning works.

## 0010 scope and next decision

For MT7902 in S_INIT, select the default channel and use 20 MHz. Reject NULL,
zero-frequency or unsupported-band channel definitions before any dereference
or command submission. Preserve valid associated-channel handling and valid
MT7921 behavior. Add stage breadcrumbs and `mtk7902nohome=1` to bisect the
experimental initial command independently if needed. Bound scan diagnostics.

The host regressions and both OS builds pass. Hardware testing is the remaining
step. If enabling succeeds but scans still stall, return to scan sequencing,
cancellation and firmware/RX evidence using the new post-enable snapshot.
If enabling still freezes, use the latest observed breadcrumb to identify the
next path; an absent breadcrumb is not conclusive because logging may be lost.
