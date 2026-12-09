# MT7902 Tahoe handoff through 0026

**Resume here.** Patch 0026 is built, packaged and host-tested. The next action is the user’s first hardware boot with the [verified ZIP](/Users/rog/Downloads/AirportMtkWlan-0026-tahoe-join-mac-arbiter-efi-installer-20261129.zip) and the [0026 capture guide](/Volumes/Storage/DevShit/AirportMtkWlan/mt7902-patches/MT7902-0026-test.md). See “Exact next step” below for boot arguments and decision criteria.

**November 29, 2026 · Asia/Manila.** The MT7902 publishes `en1`, finds networks and can complete a secured join on this machine. The immediate objective is to make the first authentication exchange with DYWIFI on channel 11 repeatable. The broader objective is a native Tahoe connection that gets an IP address and sustains traffic across cold boots and Wi-Fi re-enables. The earlier 0023 build once reached DHCP, then lost the link around the one-minute missed-beacon window.

Work in `/Volumes/Storage/DevShit/AirportMtkWlan`. Branch `mt7902-enablement`, base commit `430c9a5121ac36b2fcaaa49f6e47eed5aba0617c`. The tested source includes cumulative uncommitted changes beyond HEAD. Read this handoff first. [CONTEXT9.md](/Users/rog/Downloads/CONTEXT9.md) covers the 0023–0025 implementations, the older successful join and historical artifacts. CONTEXT.md through CONTEXT8.md are alongside it.

**Working agreement.** The user forbids deleting files in any directory, including scripted cleanup. Preserve existing source, evidence, builds and snapshots. Use fresh retained destinations for tests/builds, inspect helpers for implicit cleanup, and avoid resets, cleans and reapplying numbered increments to the working checkout. The user approves code changes, installs the kext and performs hardware boots. This turn delegated the agreed diagnostic to GPT-6.2 Sol, medium effort. Further fixes and separate cross-card compatibility work require confirmation.

## Architecture and evidence rules

- The ASUS B650M AYW-WiFi has a PCIe MT7902, PCI ID `14c3:7902`, subsystem `1a3b:6040`. Apple WCL/IO80211 and net80211 drive the shared OpenBSD mwx-derived HAL. Preserve the scan request gate, private-MAC reconfiguration, chip-specific behavior and working discovery path.
- Firmware scan commands use MCU TX ring 15. Firmware events arrive on shared RX ring 0. The host-built AUTH management frame takes the ordinary host TX path with a hardware queue selected in its TX descriptor. Scanning and a station join exercise different transmit paths. A matching scan-done event establishes scan completion. A station join needs an inbound AUTH response, association, keys and eventually DHCP.
- A TX descriptor consumed by DMA, a firmware buffer-return event, and a receiver observing a frame on air are distinct measurements. `txwi acked` records descriptor cleanup. A firmware channel command returning success records its control-path result. An arbiter register sample only measures those bits at that instant. Neither provides an independent measurement of radio channel residence.
- In mode 6, read the multiline `MtkDebugLog` property from all saved `.ioreg` snapshots. They overlap and can roll over. Deduplicate by boot, join/peer, timestamp and scan sequence. For 0025 history use the latest row per host ID within one boot, irrespective of token reuse. `Mtk7902AuthTxHistory` publication and software AUTH retries use the periodic driver poll. Account for suspended time when converting uptime to local clock time.

## What the hardware established

0023 corrected the count in the last short rate-power batch. In the successful 0023 join to the same AP, the kext processed open-system AUTH approximately 4 ms after submission, associated, installed WPA keys and got a DHCP lease. Keep the subsequent missed-beacon disconnect as a separate investigation. 0024 added per-join RX/TX and beacon observations. 0025 retained 32 AUTH transmit lifetimes across leave and token reuse. All five runs below used 0025 UUID `670F64B1-5A61-3D98-802D-FE32C281234F`. Dates/times in the table are capture starts, local time.

| Capture | Startup controls | AUTH requests / driver-observed replies | Observation |
|---|---|---:|---|
| Nov 28 00:31 | RX path off, EDCA and RX-filter commands skipped | 20 / 0 | Five joins selected DYWIFI. A sixth ended before peer selection. 47 matching scan completions. |
| Nov 28 03:46 | RX path on, both skips retained | 22 / 0 | Six joins selected DYWIFI. Firmware acknowledged SET_RX_PATH in the joining setup. 32 matching scan completions. |
| Nov 28 04:31 | RX path on, EDCA restored, only RX filter skipped | 32 / 0 | Eight joins. All 32 buffers returned after leave, 297–321 ms after the following scan request. |
| Nov 28 10:52 | RX path on, both commands restored | 16 / 0 | Four joins. First 25 scans completed and sequence 26 started at the capture boundary. Buffers returned 306–321 ms after the following scan request. |
| Nov 29 13:12 | Same as Nov 28 10:52, after system sleep/wake | 4 / 0 | Four joins, one submission per join. All four host descriptors consumed. No retained TX-history property in these snapshots. |

The November 28 runs comprise 90 submissions. Where recorded, firmware returned buffers after their join ended with raw `fw_status=0`, `fw_count=0`. MCU TX_DONE events carrying status byte `0x05` were observed around the returns. Their individual frame attribution is unknown. On November 29, the four 0024 per-join summaries and descriptor logs establish the four submissions. The missing 0025 history prevents assigning equivalent post-leave per-token results to that boot. The system had slept before this capture. Whether the periodic poll failed to resume is open.

### Independent over-the-air comparison

The 2015 MacBook Pro on macOS 15 Sequoia recorded raw 802.11 traffic on channel 11, 2462 MHz, from **13:12:29.759 to 13:14:37.144**. The readable portion has **9,429 complete records**. The file ends during one additional record (54 of 84 bytes present). The four join attempts occurred inside the readable interval. The Hackintosh Wi-Fi system log and the pattern of active scans corroborate the time alignment.

- The MacBook heard 406 beacons from DYWIFI, BSSID `80:69:33:95:cb:a4`, nine probe requests from the joining private address `86:65:a3:f0:9f:e9`, and six probe-response frames from that AP to that address. These counts include frames as captured, potentially including retransmissions. The firmware's DEV-enable payload in setup 9 confirms that private address.
- Across the readable recording there were zero AUTH frames. The kext selected the AP, reported a successful channel-11 switch, installed peer WCID 2 and submitted one 30-byte open-system sequence-1 frame per join. All four corresponding TX descriptors were consumed. The driver saw zero matching AUTH replies or selected-peer beacons/probe responses in those join windows. There was no association or IPv4 lease on en1.
- The leading question is where the host-built AUTH goes between descriptor fetch and over-the-air transmission. A passive observer can miss frames. The over-the-air evidence supports investigating the channel transition and host management TX scheduling before changing passwords, timeouts, scan parameters, or adding more RX filtering.

[November 29 raw driver capture](/Users/rog/Desktop/MT7902-0025-20261129-131213.bpO00sHs) · [MacBook packet capture](</Users/rog/Desktop/apple’s MacBook Pro_ch11_2026-11-29_13.12.29.032.pcap>) · [0023 successful join capture](/Users/rog/Desktop/MT7902-0023-20261126-123806.KDghE2xb)

PCAP SHA-256 `a1e4514c087661bc601c1da025f060044150812a5bd2cd37737fd2adb40a0eea`. November 29 `20261129-131717-end.ioreg` SHA-256 `eacb2502b0620a81d0d67cd8a4165e89b890c315ffa733e5f06e7b1ac64c5bcb`. November 28 comparisons are retained in the Desktop directories starting `MT7902-0025-20261128-003151`, `-034635`, `-043131` and `-105254`.

## Approaches and blockers to avoid

No boot-flag variation tried in 0025 restored AUTH. SET_RX_PATH received a real reply. EDCA and RX-filter setup use asynchronous sends, so the trace establishes host submission. Avoid forcing DMA on, resetting the radio, broad timing/filter changes, or lengthening retries on this evidence. Preserve other cards’ behavior. Linux managed-TX channel reservation depends on CNM capability, absent in the firmware feature byte examined for 0025. Compare the pinned [CachyOS mt76 implementation](https://github.com/CachyOS/linux/tree/5641494883f546e11abaf40d9d30bcd8f5ae3dab/drivers/net/wireless/mediatek/mt76) and [MT7902 backport](https://github.com/hmtheboy154/mt7902/tree/9d302626688709ebf27dda597fdbce274efecea1/src) when evaluating a specific change. The hardware evidence does not identify a final fix.

## Delivered 0026 diagnostic

0026 samples the band-0 MAC arbiter register `MT_ARB_SCR(0)`, physical `0x820e3080`, fixed BAR offset `0x20c80`. Set bits 8 and 9 disable transmit and receive respectively. This is a different register from the WFDMA enable register studied during earlier scan failures.

1. `0026 arb … stage=post-timing` records the raw register and both disable bits immediately after the successful channel switch's timing routine returns. The routine briefly disables and then re-enables both directions. The marker carries join/peer ID and requested control/center channel, bandwidth and band.
2. `0026 arb … stage=pre-auth-doorbell` samples the raw register just before the first matching host AUTH descriptor is announced to hardware. The line carries join/peer ID, token, raw TX descriptor word 0, decoded hardware queue ID, ring register base, actual slot, new producer, software consumer and the pre-write hardware CPU/DMA indices. The code collects the values before the existing doorbell write and prints after releasing the diagnostic lock. These pre-write indices cannot establish whether hardware subsequently fetched that slot.
3. Both samples are bounded to the eligible MT7902 station join/selected peer in WCL mode 6 and run on their respective code paths. The markers go to the existing `MtkDebugLog` ring. The PCI wrapper publishes that log on its own timer. The 0025 history property and its watchdog are optional corroboration for this test.

### File inventory and verification

| File or directory | Purpose |
|---|---|
| `SimpleMtkWlan/hal_mwx/MtkMwx.cpp` | Only production file changed by 0026. Adds two sampling guards, the post-timing observation and the first-AUTH observation in the existing doorbell path. |
| `SimpleMtkWlan/hal_mwx/MtkMwx.hpp`, `AirportMtkWlan/WCL/WCL.cpp`, `tests/scan/generate.rb` | Existing cumulative working-tree edits from earlier patches. The first two contain 0024 declarations and WCL join/leave/beacon hooks. |
| [0026 incremental patch](/Volumes/Storage/DevShit/AirportMtkWlan/mt7902-patches/0026-mwx-sample-MT7902-join-MAC-arbiter.patch) | Reconstructed the live HAL byte-for-byte from the retained 0025 source. Nine hunks. |
| [0026 hardware guide](/Volumes/Storage/DevShit/AirportMtkWlan/mt7902-patches/MT7902-0026-test.md) | Installation, hardware controls, capture commands, marker definitions and interpretation. |
| [Retained validation directory](/Volumes/Storage/DevShit/AirportMtkWlan/research/0026-validation.gZfgcjcH) | Pre-edit 0025 source/hashes, preservation-oriented build script, host fixture generator and results, and verification evidence. Successful sanitizer fixture is `fixture.47C6m7QT/run.log`. |
| [Build directory](/Volumes/Storage/DevShit/AirportMtkWlan/build/mt7902-0026-validation-20261129-133042.6ppOVawA) | Tahoe x86_64 kext under `Release/tahoe/`, standalone build, and retained package. |
| [Verified 0026 installer ZIP](</Users/rog/Downloads/AirportMtkWlan-0026-tahoe-join-mac-arbiter-efi-installer-20261129.zip>) | User-installable Tahoe kext and executable EFI installer. The packaged installer matches `installer/install-airportmtkwlan.sh`. |
| [CONTEXT10.md](/Users/rog/Downloads/CONTEXT10.md) | This handoff. |

**Build identity.** Tahoe UUID `18E3CAB7-5038-3242-A4FA-22E9A294DE1B`. Tahoe binary SHA-256 `2dd8c76e2e10c2020b4248b2cc0ca0dbc191cb3909dc2ff4639155cb6176490b`. Downloads ZIP SHA-256 `94f7af16d202edeaef39d89099d47412cdbe1085248c90907668ec8f00ae049a`. Incremental patch SHA-256 `55dce3bc68e08cd9a8c412028bc06ed235cee0b09e14466a341558433ac0dd48`.

The Tahoe build compiled 58 translation units and the standalone build compiled 56. The host sanitizer fixture checked gating, register decoding, peer replacement, retry suppression of duplicate samples, ring wrap, actual queue/slot indices, reset and ownership handoff, plus existing AUTH history behavior. Parent review independently checked the patch against the saved baseline, both binary marker sets, Tahoe UUID/hash, ZIP CRC, the packaged executable and installer bytes, and executable permissions. All tests so far are on the build host. Hardware results for 0026 are pending.

## Exact next step

**The user installs the verified 0026 Tahoe ZIP and makes one DYWIFI join attempt.** Start with the November 28 10:52 / November 29 Wi-Fi arguments below. Retain unrelated boot arguments. Omit `mtk_skip`. The user operates EFI and reboots. Confirm the new loaded UUID and effective kernel arguments before interpreting a capture. Follow the [0026 guide](/Volumes/Storage/DevShit/AirportMtkWlan/mt7902-patches/MT7902-0026-test.md) and use a fresh Desktop directory.

```text
mtk_cc=PH mtk7902nohome=1 mtk7902mcudiag=6 mtk7902rxpath=1
```

Begin with one manual join and keep the automatic retries. If it fails and the machine stays responsive, follow the guide through four internal attempts. For a matched over-the-air run, start the MBP recording on channel 11 at 20 MHz before joining. Preserve the recording through the failed attempt and next scan, or through a successful connection. Note wall-clock join time and whether the Hackintosh had slept. Preserve intermediate IORegistry snapshots so older markers survive ring rollover.

**First comparison.** Match the two `0026 arb` lines for the same join and peer with `0024 … stage=channel`, the AUTH submission and incoming AUTH response, the TX cleanup record and the independent radio capture. Interpret bits only from credible register reads. All-ones MMIO or missing markers merit a read-path/identity/gating check first. Zero disable bits at both checkpoints only exclude those bits at those moments. If a bit is set, investigate the timing routine or the interval in which it changed before proposing a fix. If both are clear, the descriptor was consumed and the MBP still hears only scan traffic, investigate host management-frame scheduling and actual radio channel residence. If the MBP sees a successful AUTH reply while the kext sees none, shift the investigation to receive delivery. For a successful join, verify keys, en1 DHCP and connectivity through the previous beacon-loss interval, then assess repeatability. Report observations and seek the user's approval before another code increment.
