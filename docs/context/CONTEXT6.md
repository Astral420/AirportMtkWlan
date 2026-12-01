# MT7902 macOS Wi-Fi handoff through patch 0017

Updated November 22, 2026, Asia/Manila, after analysis of the 13:34 hardware capture. Start here, then use CONTEXT5.md for the detailed history through 0012 and the design of 0013. Earlier CONTEXT.md through CONTEXT4.md are alongside it in /Users/rog/Downloads. Old handoff plans and “pending” text in test guides describe their creation dates.

## Objective and working agreement

Bring up reliable Wi-Fi on the ASUS Hackintosh's MediaTek MT7902 PCIe device (14c3:7902) under macOS Tahoe. The kext attaches and publishes en1. Firmware, scanning, radio reception and macOS network discovery have worked together on real hardware. Repeatability and scan completion remain open. Association, data connectivity, long-term power management and Bluetooth are separate later milestones. There is no confirmed final fix.

Work in /Volumes/Storage/DevShit/AirportMtkWlan. User forbids deleting files anywhere, including cleanup in build/test scripts. Preserve snapshots, original builds and dirty worktree. Diagnose and propose a numbered change, then wait for explicit approval before editing code. Recent implementation tasks were explicitly delegated to fresh Sol 6.2 Medium subagents, reporting to the parent for review. The user installs and boots test builds. This handoff authorizes no 0018 implementation, installation or reset.

## Architecture and controls

- AirportMtkWlan uses Apple WCL/IO80211 above net80211 and the OpenBSD mwx-derived HAL. Simple and Airport frontends share the HAL. Preserve other chip behavior. Match Linux contracts to the actual hmtheboy154/mt7902 reference; historical branches differ. Pin 9d302626688709ebf27dda597fdbce274efecea1 is retained under research/hmtheboy154-mt7902-20261114. Secondary reference research/mt76-20261113. Source links: [pinned MCU helpers](https://github.com/hmtheboy154/mt7902/blob/9d302626688709ebf27dda597fdbce274efecea1/src/mt76_connac_mcu.c), [pinned DMA code](https://github.com/hmtheboy154/mt7902/blob/9d302626688709ebf27dda597fdbce274efecea1/src/mt792x_dma.c).
- MT7902 commands use WFDMA TX ring 15, events use shared RX ring 0 (512 descriptors), no MCU-WA ring. DEV_INFO_UPDATE 0x20001 activates the local device address; BSS_INFO_UPDATE 0x20002 sets up its network interface context. Require real matching replies and zero firmware status to call them successful. Darwin timeout 35 and an unfilled status 0xffffffff signify a missing reply. TX CPU/DMA are next indices. Equal indices establish descriptor consumption only. START_HW_SCAN 0x40003 is asynchronous; completion comes via an MCU event.
- GLO_CFG (BAR offset 0xd4208), bits 0 and 2 enable TX/RX DMA. 0x5030b875 has both set, 0x5030b870 has both clear; 0x5030b877 also has TX busy. The host and GLO-write counters cover instrumented driver paths. own=0 matches the driver's expected driver-own indication at the sample. None of these alone identifies the actor clearing DMA. Sampling is sequential.
- Comparable test flags: mtk_cc=PH mtk7902nohome=1 mtk_skip=0x4001d,0x4000a, mtk7902mcudiag=6. Preserve the trailing comma, unrelated Hackintosh arguments and normal WCL scan gating. These omissions suppress TX/EDCA setup and RX-filter setup. No forced passive flag or optional scan watchdog. Ordinary DMA-stall recovery can still trigger. Skipped commands may print success despite never reaching firmware.

## What the hardware has established

| Patch | Experiment and result |
|---|---|
| 0013, mode 2 | Run Q validated a chip-ID MCU read before DEV. DEV acknowledged. The interposed read after DEV timed out with TX 39/39, DMA enables clear, no completed reply in the next event slot. BSS was never submitted. |
| 0014, mode 3 | Kept the pre-DEV query, sent DEV then BSS consecutively. DEV ACK had DMA enabled. BSS timed out at 39/39 with DMA disabled. The interposed query was unnecessary to reproduce failure. |
| 0015, mode 4 | Removed diagnostic MCU queries and recorded actual enqueue slot/next. Both activation and teardown worked through slots 38 and 39. After MAC-change re-enable, first active scan sat unread at 69/68. A later passive scan sat unread at 39/38. Another reset cycle reproduced a consumed teardown at 39/39. A permanently bad slot does not explain this. |
| 0016, mode 5 | First explicitly requested scan per firmware instance got request/pre-doorbell/post-doorbell DMA samples. In the saved successful boot six scans completed (active and passive); discovered node count grew, real networks appeared in the menu. After MAC reconfiguration macOS attempted a join. Scan 7, a passive join scan, was fetched (105/105) but no completion arrived through the remaining ~252 s. First scan's DMA state cannot be extrapolated to scan 7. A separate reboot of the same UUID failed before the first scan: DMA went from enabled at 96.591 s to disabled by scan entry at 96.823 s; TX then stuck at 69/68. |
| 0017, mode 6 | Added bounded async setup samples, last-enabled/first-disabled pair, scan history and one overdue snapshot. Current run reproduces the **unfetched browse-scan** branch four times on one OS boot. It reduces the observed transition window from 232 ms to about 2.1 ms. No join scan occurred in the four recorded submissions. |

## Latest capture and first fault

/Users/rog/Desktop/MT7902-0017-scan-lifecycle-20261122-133454.iujdOoXd/. Effective arguments and runtime markers match mode 6, both expected skips and diagnostics ready. Loaded x86_64 UUID D6CFFCFF-DBCB-3C4E-9ED3-D3EB89E839A9 matches the 0017 guide. No user observation of the menu was supplied for this run.

Use snapshot b for the earliest fault. After initial setup/teardown and re-enable, setup 3 reached successful BSS setup, end-of-setup and scan deferral at 193.475 s with both DMA enables set. The first async sample at 193.477 s found both clear. LPCTL stayed zero; tracked host operations stayed at 8 and GLO writes at 5. The remaining 8–250 ms samples showed DMA disabled. The first active browse scan arrived 1,203 ms after setup, already too late to have triggered the change.

| Scan ID | Firmware/setup IDs | Interval from last enabled to first observed disabled, approximately | Submit after setup | TX after submission |
|---|---|---:|---:|---|
| 1 | 1 / 3 | 2.129 ms | 1,203 ms | 69/68 |
| 2 | 2 / 8 | 2.141 ms | 18 ms | 69/68 |
| 3 | 4 / 19 | 2.107 ms | 4,152 ms | 39/38 |
| 4 | 6 / 29 | 2.125 ms | 4,402 ms | 39/38 |

These are observation intervals ending at the *first scheduled callback*, not evidence for a periodic 2 ms firmware timer. In each interval the two counters are unchanged (host/GLO writes respectively 8/5, 13/8, 23/14, 33/20), as is sampled ownership. IDs 1–2 were active, 3–4 passive. Four distinct browse submissions, zero matching completions across a–d. At 200.678 s, 6 s after ID 1, TX was still 69/68, the shared event queue still 22/23, consumer 23 stable, next descriptor valid with DONE=0, events still 23, interrupt status zero, enable equal to software mask 0x2c07fff5. Nothing in that slot for an interrupt handler to collect. Later watchdog resets and BSS-disable/MAC-enable timeouts are downstream on this first instance. Some recovery cycles separately timed out at 39/39 on teardown without reaching a scan.

The four IORegistry files are overlapping views of a finite driver log. a/b/c start at attach; d starts mid-line after the oldest entries aged out. Do not sum counts or rely solely on d or its marker extract. Extract the multiline MtkDebugLog property as bytes using its actual delimiters; match scan IDs, timestamps and firmware generations across snapshots. The supplied captures do not exercise the earlier fetched-but-uncompleted join in this boot. Keep the two observations separate until there is evidence of a common cause.

## Workspace and artifact inventory

Branch mt7902-enablement, committed HEAD 430c9a5 at handoff. The working source includes later uncommitted patches. Git HEAD alone cannot reproduce the tested build. Do not reset, clean, or reapply the numbered patches to this checkout.

- SimpleMtkWlan/hal_mwx/MtkMwx.cpp contains the shared HAL, activation/scan handling, IRQ/DMA, and diagnostic modes. if_mwxreg.h defines the hardware bits/rings.
- tests/mt7902/test-mcu-phase-diagnostics.py and test-mcu-timeout-snapshot.py cover actual command/descriptor paths, payload parity, timeout and timing instrumentation. 0017 also changes tests/mt7902/test-scan-request-lifecycle.py and tests/scan/generate.rb. The guide records sanitizer, lifecycle, enable-safety and 58-source Tahoe build checks. This handoff verified current package hashes; it did not rebuild or rerun host tests.
- mt7902-patches/ holds one standalone 0014, 0015, 0016 and 0017 .patch and MT7902-0014-test.md through MT7902-0017-test.md. Each increment targets the preceding working source. The older 0012 Run O/P investigations and main compatibility review remain useful. The latest hardware evidence supersedes older pending-status wording.
- research/build-0014-preserve.sh through research/build-0017-preserve.sh are preservation-oriented build helpers. Exact input baselines are research/0014-base.WsaGFJpy, 0015-base.WZm7oXKG, 0016-base.r5BMzzIg, 0017-base.HfQeUUo2 (all under research). Several older build attempts exist; select by UUID/hash.
- Verified current deliverable: build/mt7902-0017-validation-20261122-032114.Enb8PQh0/AirportMtkWlan-0017-tahoe-scan-lifecycle-20261122.zip. ZIP SHA-256 c714c8d8a88a3199705422ac0b2c5d13537dd08de0752d4cafe9496dd5b5383b. Release/tahoe/AirportMtkWlan.kext executable SHA-256 e0a22834449578481ba2773b069bf3deb87d066b793284916e43c4cf52555fa4. Patch SHA-256 15733c72e29c040d2008dc8100e9b741fea544b18f4a305dcf7fba3ec4b9a06e.
- Earlier Desktop evidence: MT7902-0013-regdiag-20261121-234047, MT7902-0014-dev-bss-20261122-013858.xFm5938C, MT7902-0015-host-mmio-20261122-020742.wFOlnvtY, MT7902-0016-scan-mmio-20261122-024701.5gHDEo2W and MT7902-0016-reboot-20261122-030058-245227.log. The last is the live reboot's extracted property. Today's only newly authored file is this handoff for the present request.

## Blockers and paths already tested

No evidence here supports changing scan channels, descriptor format, active/passive behavior, reseeding MACs, switching UNI to historical EXT, or an IRQ-only fix for the first fault. Prior startup sniffer wedge, regulatory dwell, TX suppression, no-home and requested-scan changes have separate history. Keep those controls. Do not interpret six successful scans as proof of association, or ipkts=0 as proof no scan results reached macOS. Avoid another identical 0017 boot solely to get a narrower timestamp. Avoid forcing the DMA enable bits back on, bulk upstream merges, repeated toggles during recovery, and simultaneous PM/IRQ/filter changes. Keep 0017 and the earlier working-scan capture as controls. A host counter covers code paths that were instrumented, not all PCIe or firmware activity.

## Exact next step

Start with a read-only register and power-transition audit of the post-BSS interval. Map physical addresses and BAR aliases of GLO_CFG and all potential writers (including direct bus-space calls, read/modify/write, reset, PCI power, firmware/driver ownership and asynchronous work) from the successful BSS reply through scan deferral and idle. Compare against the pinned Linux PCIe MT7902 enable/add-interface, runtime-PM policy, driver-own and conditional WPDMA reinitialization paths. Inspect src/mt7902/{init.c,main.c,pci.c,pci_mcu.c}, src/mt792x_dma.c and src/mt76_connac_mcu.c alongside the kext. In particular, Linux excludes MT7902 from the ordinary runtime-PM default in init.c, and both implementations send KeepFullPwr without waiting for firmware confirmation. The kext log saying deep sleep disabled is a successful submission, not a readback. Establish actual policy and lifecycle differences before selecting a patch.

Deliver a short table of candidate writers/transitions with source locations, whether each could run within this window, and a way to distinguish the leading candidates. If an untracked host writer is found, propose tagging that exact path. If none is found, propose a single read-only discriminator for a device-side ownership/power transition using validated MT7902 registers, or a matched healthy Linux trace if available. Retain the existing overdue history for the independent join case. Present the rationale and seek user approval before any 0018 code. No reason yet to choose a recovery algorithm.

## Latest raw-capture integrity

SHA-256 of the untouched originals, computed at handoff:

- boot-args.txt  eb38a7a9932dd2f40d73e8ec7c418f8253c3212cdc20f3f30509d0068a7d8925
- diagnostic-markers.txt  ecfd6db8fc5c9c9d3505a6a8af989aa3ed9da0636929694fca8ed5eb526407ca
- kernel-boot-args.txt  b8059c886f3402a2e1e798d8d3b055ad1f8bd384926116e119e230206fee5842
- kextstat.txt  17ed9f3f053eed1506d64ca156ce483afb6db6c5e0555dcf3aca212586917171
- mtk-a.ioreg  44adf6a019b5f9811cd60d2665ce28fb1f85b41922950d5d3283dd24e144a8c3
- mtk-b.ioreg  bfd2e3917561822e1642f2b5e28d812dabd4388966b7393d452b571494890cc4
- mtk-c.ioreg  7954bd52dea24fd12ebdc72d7d7c178c7339c19691f98ace7ada01b2e455df62
- mtk-d.ioreg  b6f8a7f6f0660306216ef18fa3cf8cfd81bce50fc660bd19994f0a2b14d364aa
