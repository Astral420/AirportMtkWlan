# MT7902 handoff after the first 0029 hardware capture
Updated 2026-11-30, Asia/Manila. Resume here after ~/Downloads/CONTEXT10.md. CONTEXT.md through CONTEXT10.md retain the earlier history. 0029 ran on hardware. 0030 is undecided.

## 1. Objective and working rules

Bring reliable native Tahoe Wi-Fi to the ASUS B650M AYW-WiFi MT7902 PCIe using AirportMtkWlan. The card enumerates as en1, scans, and selects DYWIFI on channel 11. The immediate milestone is a repeatable open-system AUTH exchange followed by association, WPA keys and DHCP. Then verify connectivity through the earlier one-minute beacon-loss interval, ten minutes, cold boots and Wi-Fi re-enables. One 0023 join reached DHCP, so retain that success as the control. The current fault precedes WPA.

Workspace /Volumes/Storage/DevShit/AirportMtkWlan, branch `mt7902-enablement`, HEAD 430c9a5. The tested source includes cumulative working-tree changes beyond HEAD. Do not reset to HEAD or assume a clean checkout contains the driver tested here. User prohibits deleting files anywhere, including fixtures and temporary files. Use fresh retained paths; inspect build scripts for cleanup. Investigate read-only and obtain confirmation for a new patch. User handles EFI, reboot, manual join and independent MacBook sniffer. Preserve unrelated boot arguments.

## 2. Architecture and decisions

Firmware scans and host-built authentication frames take different transmit paths. Keep these five observations distinct: driver submits a descriptor; DMA consumes its slot; firmware releases its buffer (TX-free); firmware sends transmit status; the AP acknowledges a frame or sends an AUTH reply. Even a wireless ACK would be distinct from the AP's authentication reply.

- 0023 succeeded on this same AP at boot uptime 454.495 s (AUTH submission), 454.499 s (incoming AUTH), 454.508 s (association response). Compare the failed submission at 283.451 s in the same boot. Peer ID, all eight descriptor words and scan-to-AUTH timing matched closely. Different boot flags make cross-version comparisons less controlled. See ~/Desktop/MT7902-0023-20261126-123806.KDghE2xb if retained; prior findings also in CONTEXT9/10.
- 0024/25 track selected peer and per-submission token lifetime. 0026 sampled MAC arbiter disable bits after channel timing and before the first AUTH doorbell. Both were clear in the failed runs. The switch result records the requested channel; actual RF residence during silence remains unresolved.
- 0027 counts hardware RX channel values across peers before filtering. Scan-phase frames reached the driver, then incoming frames stopped during AUTH. 0028 requests direct host TX status for only the first eligible AUTH per join, with a dedicated packet ID and peer index (WCID). PIDs are not reused within the driver instance. In 0028 no direct report matched, but raw MCU event 0x0f included the tagged IDs.
- 0029 reads the alternative MCU TX_DONE event. Bound reads to actual available bytes. Its embedded TXS field is 28 bytes (seven words). Correlate outer PID/WCID to the retained request and driver epoch even if delivery follows leave. Evaluate the inner wireless result independently. Empty, conflicting, truncated or unsupported evidence leaves ACK/timeout unknown. Keep MT7902/WCL station/mode-6 gating. No TX queue, channel or retry behavior change was intended.

## 3. Latest live evidence

Host: /Users/rog/Desktop/MT7902-0029-capture-20261130-231546.c5wyq0u5
Radio: /Users/rog/Desktop/apple’s MacBook Pro_ch11_2026-11-30_23.15.41.494.pcap
Analysis: /Users/rog/Desktop/MT7902-0029-analyze-20261130-232119.5mwsfr0_/air-summary.txt
Use summary.txt, final.plist, diagnostics.jsonl and join-windows.json inside the host directory. Search specific markers; full plists are large. Loaded Tahoe UUID 9E898587-E22A-3C7F-9FC8-8D4F079B4208, preflight passed. Effective Wi-Fi flags: mtk_cc=PH mtk7902nohome=1 mtk7902mcudiag=6 mtk7902rxpath=1. No mtk_skip. Private station be:51:c8:a9:c1:cf, DYWIFI BSSID 80:69:33:95:cb:a4, WCID 1, epoch 2.

Times below are driver uptime in milliseconds. All four joins reached channel-11 selection and first AUTH. No IPv4 lease on en1.

| Join | AUTH submissions | First PID | First submit | Leave | Matched MCU event | After leave |
|---|---:|---:|---:|---:|---:|---:|
| 1 | 4 | 3 | 259900 | 267415 | 267937 | 522 ms |
| 2 | 4 | 4 | 272918 | 277861 | 278365 | 504 ms |
| 3 | 4 | 5 | 295335 | 300194 | 300721 | 527 ms |
| 4 | 3 | 6 | 308329 | 310628 | 310947 | 319 ms |

All four outer events matched, all late. All reported status 0x05, reason 0x0e, tx_cnt=0 and seven present, zero-valued embedded words. No direct TXS matched. Driver-instance totals: 15 MCU events, 4 matched, 11 unissued PID events, 15 empty inner blocks; zero conflicts, stale events or short events. TX-free returned each group's tokens at the matched event time. DMA cleanup recorded slots 0–14. The 6/9/12/16 active RX frames were all recorded during scanning before peer selection. No further active RX frames reached this diagnostic after first AUTH. The result is “firmware completion observed, ACK and timeout unknown.”

The sniffer decoded 68,638 timestamped packets from 23:15:41.746 to 23:17:47.329. DYWIFI beacons were present in every padded join window (133/133/135/135; overlapping windows, do not sum). Whole-file address-filtered tcpdump found zero AUTH involving either address. The sniffer heard the station probe at 23:16:37.969 and heard probes and DYWIFI replies around 23:17:43 after the last join. This confirms station TX visibility on channel 11 during scanning. Clock offset was assumed zero; analysis uses ±2 s padding. The last packet header was truncated (5 of 16 bytes), after the joins. A passive sniffer can miss frames.

## 4. Files and artifacts

Paths below are relative to the workspace unless absolute.

- SimpleMtkWlan/hal_mwx/MtkMwx.cpp holds channel, DMA, RX, AUTH and MCU event diagnostics. Search mwx_diag29_tx_done, mwx_diag29_format, mt7921_mcu_tx_done_event and leave BSS. SimpleMtkWlan/hal_mwx/if_mwxreg.h received TXS definitions in 0028.
- mt7902-patches/ contains incremental 0026–0029 patches and versioned MT7902-00xx-test.md guides. Latest patch: 0029-mwx-observe-MT7902-MCU-TX-done-txs.patch. Latest guide: MT7902-0029-test.md.
- tools/mt7902-capture-0027.py, -0028.py and -0029.py implement one-command capture and offline radio analysis. Later scripts reuse earlier ones; keep them together. Latest usage from repo root: python3 tools/mt7902-capture-0029.py capture. For the existing pcap the analyze invocation uses the host folder, pcap path, --station and --bssid above. This handoff already includes its output.
- /Users/rog/Downloads/AirportMtkWlan-0029-tahoe-mcu-tx-done-efi-installer-20261130.JhMrMtEf.zip is the final tested package. SHA-256 c62e0c3cfc0cd5163c9d9f95a9345cfee2efb54a38c5feae6e27f3d327f80150. Earlier partial 0029 builds have different UUIDs. Final host fixtures, package checks and forward/reverse patch verification are in research/0029-validation.Pu7caD0g/final.F5YJ2Yao.
- Pinned Linux/backport reference: research/hmtheboy154-mt7902-20261114/src/mt7902/{mcu.h,mcu.c,mac.c}; second reference research/linux-7902-cachyos-716/. Compare the exact MT7902 event ABI before assigning meanings to numeric fields.

## 5. Blockers and exact next step

The embedded block is genuinely empty in this run. Reading more of the same seven words or repeating 0029 unchanged is unlikely to distinguish channel residence, queue discard or missing wireless ACK. TX-free and ring cleanup cannot prove transmission. A zero tx_cnt plus late release is consistent with a queued frame discarded during teardown; neither the cause nor a firmware meaning for 0x05/0x0e has been established. Channel 11 during scans does not establish channel 11 during AUTH. A password change, longer retry interval, forced DMA reset, or queue change has no direct support here.

Start with a READ-ONLY investigation of the outer status and reason. Seek the exact MT7902 firmware/driver TX_DONE status and reason definitions for this event layout, including whether tx_cnt=0 is meaningful on that outcome. Cite the source revision and field offsets. Do not transfer a similarly named enum from another chipset without validating compatibility. In parallel with that source comparison, align each tagged event in final.plist with leaveWCLNetwork, newstate, scan dispatch/submit and any actual BSS-disable/STA-remove commands. For example join 4 enters scan at 310.628 s and returns the tagged event at 310.947 s. Distinguish a scan transition from proven peer removal and distinguish event arrival from the time firmware made the decision. Compare with the 0023 successful and failed same-boot windows where markers survive.

Bring back the verified mapping or an explicit “unmapped,” the ordered timeline, and one proposed discriminator. If teardown/queue expiry is supported, inspect which state blocks the AUTH queue before leave; if unmapped, propose a verified queue-state observation at first AUTH and before leave, subject to MT7902 register validation. Seek approval before implementing 0030. No new hardware run is required to start this work.
