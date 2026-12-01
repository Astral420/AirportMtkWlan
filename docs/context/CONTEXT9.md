# MT7902 Tahoe handoff through patch 0025

Updated November 28, 2026, Asia/Manila. Workspace `/Volumes/Storage/DevShit/AirportMtkWlan`. Branch `mt7902-enablement`, HEAD `430c9a5`. The working tree includes cumulative changes beyond HEAD. Paths below are relative to the workspace unless absolute. Earlier handoffs are in `~/Downloads/CONTEXT.md` through `CONTEXT8.md`.

## Objective and working agreement

Make the ASUS B650M AYW-WiFi MT7902 PCIe (14c3:7902, subsystem 1a3b:6040) discover networks, join through native macOS Tahoe Wi-Fi, and sustain a connection across cold boots and Wi-Fi re-enables. The interface appears as en1. Scanning works on the tested setup. One secured connection reached DHCP on 0023. Reliable authentication and sustained connectivity are the open milestones.

The user prohibits deleting files anywhere, including cleanup by build/test scripts. Preserve the dirty checkout, numbered increments, retained builds and raw evidence. Use fresh retained destinations. Never reset the tree or reapply its patches. The user approves each source change and performs installation and hardware boots. Past requests explicitly delegated 0024 and 0025 to GPT-6.2 Sol at medium effort. Approval covered those increments. The next hardware run, any 0026 code, and a cross-card compatibility patch are pending. Router logs are unavailable.

## Architecture and decisions

Apple WCL/IO80211 drives net80211 and the OpenBSD mwx-derived HAL. On MT7902, MCU commands use TX ring 15 and firmware events use shared RX ring 0. Preserve the WCL initial-scan gate and private-MAC lifecycle. Track scan completion by matching scan sequence, and track actual joins through AUTH response, association, key installation and DHCP.

0023 fixed the channel count in the final short rate-power batch for MT7902. 0024 added per-join AUTH and beacon observations. 0025 retains the latest 32 AUTH transmit-buffer lifetimes across leave, retry, token reuse and DMA reset, using a host ID and epoch. IORegistry exposes Mtk7902JoinDiag and Mtk7902AuthTxHistory in diagnostic mode 6. Read the final row for each host ID within a boot and deduplicate overlapping snapshots. Descriptor cleanup, firmware buffer return and receipt of an AUTH reply are three different observations.

## Hardware findings

- **0023, November 26.** Several DYWIFI attempts stalled in open-system AUTH on channel 11. One accepted AUTH and association, installed WPA keys, and obtained an IPv4 lease on en1. Link active at 12:41:38, DHCP bound at 12:41:41, IPv4/DNS published at 12:41:43. At 12:42:37 Apple recorded WCLNetManager::handleMissedBeacons. At 12:42:42 the driver left and macOS removed the address. This is a separate post-join problem. In WCL.cpp a matching probe response can satisfy the first-beacon notification, while the associated beacon cache requires a real beacon. This is a code-level hypothesis for the disconnect. The capture does not identify where beacon freshness was lost.
- **0024, November 27.** Two manual clicks produced four internal joins, each with four AUTH submissions to the same AP. No AUTH reply reached the driver. The active-join firmware-completion counters were zero. A later notification appeared about half a second after leave. The hardware ran an earlier packaged 0024 UUID 84B35254-8BFA-3CC5-9FD3-EC5186C8CE5C. The final 0024 baseline used to build 0025 was BC7B7335-C8DA-3DCC-A499-9D39B87B431D.
- **0025, November 28.** Verified packaged UUID 670F64B1-5A61-3D98-802D-FE32C281234F. Five internal joins selected DYWIFI on channel 11. The channel-switch command returned success each time. Four valid open-system requests (algorithm 0, sequence 1) per join yielded 20 unique submissions. A sixth join ended before peer selection. The final snapshot retained 20/20, no evictions. Every record ended complete with fw_status=0, fw_count=0 and origin_active=0. Each group of four completed together 506–530 ms after its join ended, after a subsequent scan request. A separate MCU TX_DONE event (0x0f) with status byte 0x05 appeared at each group completion time. The captured event cannot be attributed to an individual AUTH frame. Zero selected-peer AUTH replies, beacons or probe responses reached the measured RX checkpoint after selection during those five attempts. No association or DHCP on this run.
- The remaining question is why the first exchange fails after the scan-to-channel-11 transition. Completion times measure host observation. They cannot establish when the card transmitted over the air, whether the AP heard it, or whether a reply was discarded before the receive checkpoint. The password exchange comes later.

## Files created or changed, and retained evidence

| Path | Purpose |
| --- | --- |
| SimpleMtkWlan/hal_mwx/MtkMwx.cpp | 0023 rate-power serializer, 0024 HAL observations, 0025 AUTH history. Also contains startup RX-path gate, channel switching, firmware event handling, and shared boot-argument parser. |
| SimpleMtkWlan/hal_mwx/MtkMwx.hpp and AirportMtkWlan/WCL/WCL.cpp | 0024 declarations and WCL join, leave, beacon-cache and BEACON_INFO observations. |
| mt7902-patches/0023-mwx-use-actual-MT7902-rate-txpower-channel-count.patch | Incremental rate-power count correction. |
| mt7902-patches/0024-mwx-trace-MT7902-join-auth-and-beacon-delivery.patch | Incremental AUTH and beacon diagnostics. |
| mt7902-patches/0025-mwx-retain-MT7902-auth-tx-completions.patch | Incremental cross-join TX-free history. |
| mt7902-patches/MT7902-0023-test.md through MT7902-0025-test.md | Build identities, hardware procedures, markers and interpretation. |
| research/0024-validation.gVQJMAXp and research/0025-validation.PypqzSmx | Retained source baselines, build, sanitizer fixture, package and patch verification. 0025 host validation covered 58 Tahoe sources and 56 standalone sources. |
| ~/Downloads/AirportMtkWlan-0025-tahoe-auth-tx-history-efi-installer-20261127.zip | Verified Tahoe installer package. ZIP SHA-256 d86c27e10fe1054c708389a0bec9ad252cfab45e77f8d269653a5d2fbaaecbb8. |
| build/mt7902-0025-validation-20261127-115324.ioCAmwwB/Release/tahoe/AirportMtkWlan.kext | Verified built bundle. Executable SHA-256 5f61c232645b9e922bddffb6c7fd973c807f487617b55a36413e0cb738949704. |

Original capture directories under ~/Desktop are MT7902-0023-20261126-123806.KDghE2xb, MT7902-0024-20261127-020347.RLzJECHo and MT7902-0025-20261128-003151.M6nd1cka. For 0023 use mtk-d.ioreg, the macOS unified log, and the November 26 12:42:37 watchdog report under /Library/Logs/CrashReporter/CoreCapture/WiFi/. For 0025 use 20261128-003630-end.ioreg for the complete transmit history and diagnostic-markers.txt for the join timeline.

## Compatibility question and approaches to avoid

- The user wants future MT7902 patches and new test boot arguments isolated from MT7921/MT7922-family cards. Proposed independent compatibility work: gate MT7902 controls at chip detection, retain current argument spellings, scope the shared mtk_skip parser/send behavior to MT7902, and preserve the existing shared mtk_cc country setting. Compare non-7902 paths against the pre-patch baseline and test command order and error handling with arguments present and absent. This proposal awaits approval.
- Concrete shared effects include 0001 stopping initialization after a non-7902 sniffer-disable error, 0002 allowing mtk_skip on other chips, 0003/0004 shared logging and timeout register reads, and 0006 suppressing scans on a stopped interface. The 0022 startup RX-path handler already checks MT7902 and station mode before parsing its flag. The 0024/0025 recorders require the MT7902 diagnostic lock, though their hooks and storage exist in shared code. Compatibility findings come from source inspection. Other-card hardware behavior remains unverified.
- Preserve the trailing comma in mtk_skip. Skipped commands can report success. Verify boot arguments and runtime markers. Menu visibility, a channel-switch success or a “txwi acked” line alone do not prove a successful join.
- Linux requests SET_RX_PATH during station startup. 0022 arm B showed six matching successes but did not restore the earlier failing scan path. That experiment did not answer the present AUTH question. Conversely, 0023 once reached DHCP with RX-path setup disabled. Require repeatability.
- A Linux channel-reservation callback looked relevant, but the feature record in the exact 0025 embedded firmware has capability byte 0x00. The reference Linux driver disables managed-TX reservation callbacks without the CNM bit. Avoid blindly porting that path. Reference kernel commit 5641494883f546e11abaf40d9d30bcd8f5ae3dab, drivers/net/wireless/mediatek/mt76/mt7921/main.c and mt792x_core.c. The retained original backport comparison is under research/hmtheboy154-mt7902-20261114.
- The Linux per-batch PSE register read remains an earlier scan-start hypothesis. Forced DMA resets, longer join timeouts, password changes and more TX-free logging lack evidence as the next intervention.

## Exact next step

Use the already tested 0025 package on the same machine and DYWIFI. The proposed A/B changes only mtk7902rxpath from 0 to 1. The user handles boot configuration. Keep unrelated boot arguments, the country, both skip values, the comma, and diagnostic mode unchanged.

    mtk_cc=PH mtk7902nohome=1 mtk_skip=0x4001d,0x4000a, mtk7902mcudiag=6 mtk7902rxpath=1

1. Follow mt7902-patches/MT7902-0025-test.md using a fresh retained Desktop capture directory. Verify the loaded UUID and effective arguments before interpreting the run. Existing 0025 with rxpath=0 is the comparison baseline.
2. Verify an “0022 RX path begin” followed by a matching firmware result with status 0 for the setup that actually reaches the join, including any setup following private-MAC reconfiguration. Join DYWIFI and capture through success or timeout, with another snapshot roughly ten seconds after leave.
3. First decisive marker: incoming open-system AUTH sequence 2 with status 0. Then check association, key installation, DHCP on en1, and sustained connectivity through the prior one-minute watchdog window. If successful, capture through ten minutes and repeat on another cold boot and a Wi-Fi re-enable.
4. If repeatable, propose 0026 to enable the confirmed RX setup by default for MT7902 station mode. If the accepted RX command leaves AUTH RX at zero, the next candidate is a separate one-variable EDCA comparison restoring only command 0x4001d while retaining the 0x4000a skip. Record the reference configuration explicitly. Obtain user confirmation before code changes. No 0026 or compatibility patch has been implemented in this handoff.
