# MT7902 Tahoe handoff through the 0022 hardware A/B and 0023 delivery

Updated November 26, 2026, Asia/Manila. Workspace: /Volumes/Storage/DevShit/AirportMtkWlan. Earlier history: /Users/rog/Downloads/CONTEXT.md through CONTEXT7.md. Paths below are relative to the workspace unless absolute.

## Objective and operating agreement

Make the ASUS B650M AYW-WiFi MT7902 PCIe (14c3:7902, subsystem 1a3b:6040) reliably discover networks through native macOS Tahoe Wi-Fi across cold boots and Wi-Fi re-enables. The kext publishes en1. A completed browse scan and delivered management frames have been demonstrated. Association and traffic are later milestones.

Never delete files anywhere, including cleanup by tests/build scripts. Preserve the dirty mt7902-enablement checkout (HEAD 430c9a5), numbered increments, builds and original captures. HEAD alone does not reproduce the running kext. User authorizes each source increment separately, installs the package and performs hardware boots. Use fresh retained build/test directories. Do not reset the tree or reapply the increments over it. No new Linux live-USB run is needed.

## Architecture and controls

Apple WCL/IO80211 -> net80211 -> OpenBSD-mwx-derived HAL in SimpleMtkWlan/hal_mwx/MtkMwx.cpp. MT7902 uses TX ring 15 for MCU commands and shared RX ring 0 for firmware events. Equal TX producer/consumer shows descriptor fetch. DEV/BSS success requires a matching zero-status reply. START_HW_SCAN is asynchronous and needs a matching scan-done event. Keep the WCL initial scan gate, private-MAC lifecycle and per-chip paths.

For the next count experiment use:
   
    mtk_cc=PH mtk7902nohome=1 mtk_skip=0x4001d,0x4000a, mtk7902mcudiag=6 mtk7902rxpath=0

Retain unrelated boot arguments and the trailing comma. Verify kernel boot args, registration and runtime skips. Leave forced passive and the optional scan watchdog unset. GLO_CFG BAR 0xd4208 bits 0 and 2 enable TX/RX. LPCTL samples ownership. DUMMY_CR bit 1 stayed set at the relevant valid samples. A host counter only covers instrumented operations. The approximately 2 ms callback brackets first observation of disable.

## Hardware evidence and decisions since CONTEXT7

- 0019 moved the WCID 19 WTBL clear after successful DEV/BSS. Teardown fetched at 39/39 timed out. Later DMA was off within 2.213 ms of deferral and a browse descriptor stayed at 39/38. Ordering alone was insufficient.
- 0020 sends 0/0 in the two station BSS-enable WCID fields on MT7902, retaining real and teardown WCID 19. Nov 24 morning: initial browse failed; after firmware reload ten consecutive 41-channel browse scans completed across both bands; a later fetched join scan had no completion. Afternoon: eight BSS activations returned after 118–119 ms, four browse requests remained unfetched. Earlier 0016 also had six good scans on one boot.
- 0021 retained a bounded independent 25 ms observation during pending station BSS activation. In seven slow observations the device had fetched BSS, DMA was enabled, RX descriptors were empty, and no shared-ring RX interrupt had been recorded. Reply arrived around 118–119 ms and handling after IRQ entry took about 0.18–0.20 ms. On one fast activation on the same firmware instance, reply took 13.32 ms and teardown succeeded. The initial wait and subsequent disappearance of the DMA enables are distinct observations. Actor and causal link remain unverified.
- 0022 A/B was the same UUID 523666DA-295D-3D03-9E46-58712DBBC257 with optional pre-BSS station SET_RX_PATH toggled. A (off): first BSS took 119.037 ms, fetched teardown timed out, reload patch semaphore failed and no hardware browse submission was captured. B (on): six RX-path commands received matched firmware success, all six BSS replies still took 118.063–119.517 ms, three browse descriptors remained unfetched. These were recovery cycles in one B boot. Enabling SET_RX_PATH alone was insufficient.
- New source finding: mt7921_mcu_rate_txpower_band assigns n_chan=8 before shortening the last batch per band. A 44-byte header and 162-byte entries yield 1340/1016/854-byte messages for 8/6/5 records. Run B logged those lengths; header values follow from source. Linux sets n_chan after computing the actual count. 0023 corrects the header count. Hardware causality remains open. Linux also performs an MCU register read after each batch to avoid PSE buffer underflow. Keep pacing as a separate future experiment if needed. Reference: https://github.com/CachyOS/linux/blob/5641494883f546e11abaf40d9d30bcd8f5ae3dab/drivers/net/wireless/mediatek/mt76/mt76_connac_mcu.c

## Files and evidence

- SimpleMtkWlan/hal_mwx/MtkMwx.cpp contains the shared activation, diagnostics, RX-path and transmit-power request builders. SimpleMtkWlan/hal_mwx/if_mwxreg.h defines the firmware wire structures. tests/mt7902/ contains host regression and diagnostic checks.
- mt7902-patches/0020-mwx-use-zero-WCID-in-initial-MT7902-station-BSS.patch, 0021-mwx-observe-pending-MT7902-station-BSS-reply.patch and 0022-mwx-gate-MT7902-startup-rx-path.patch are incremental source patches. MT7902-0020-test.md through MT7902-0022-test.md in the same directory record flags, UUIDs, build paths and capture procedures.
- installer/install-airportmtkwlan.sh is the executable OpenCore EFI mount/replace/backup script distributed beside the kext. It accepts a boot target, partition identifier or mounted EFI and preserves a unique .bak. The user handles installation.
- Last hardware-tested archive: build/mt7902-0022-validation-20261124-222818.ZdVTPmgs/AirportMtkWlan-0022-tahoe-startup-rx-path-efi-installer-20261124.zip.
- Raw captures under /Users/rog/Desktop/: MT7902-0019-wtbl-order-20261123-004243.n7dd0rDv/, MT7902-0020-wtbl-order-20261124-094031.MESjQszr/, MT7902-0020-wtbl-order-20261124-153614.4gK1CPnD/, MT7902-0021-bss-reply-20261124-220703.S5eCG9nF/, MT7902-0022-A-20261125-105025.fH8dXtYH/ and MT7902-0022-B-20261126-022044.imclDbVd/. Read MtkDebugLog in all a–d snapshots; deduplicate overlapping entries by timestamps, generation and scan ID.

## Blockers and interpretation

Menu or en1 presence alone does not establish scan completion. An unfetched browse descriptor and a fetched-but-uncompleted join scan have different failure boundaries. Recovery timeouts can obscure the earliest fault. Avoid forced DMA re-enable/reset, bulk PM/IRQ changes or changing scan channels to explain a descriptor the card never fetched. Do not infer repeatability from one good boot, or firmware corruption solely from the count mismatch.

## 0023 delivery status and exact next step

0023 is built, packaged and host-verified. Hardware validation is pending. In `mt7921_mcu_rate_txpower_band`, MT7902 writes the number of serialized records to the byte at offset 4. Eight-record batches still advertise eight. Six- and five-record batches now advertise six and five. Their payload lengths are 1340, 1016 and 854 bytes respectively. This increment changes only that MT7902 field. The comparable hardware run uses RX path disabled and the original rate-power pacing. Keep the Linux PSE register read as a separate experiment if needed.

| Artifact | Verified identity |
| --- | --- |
| Tahoe x86_64 kext, `com.flxxxxddd.AirportMtkWlan` 2.0.0 | UUID `205FFB28-1260-39DB-8371-590C334FDF91` |
| Kext executable SHA-256 | `783e5d1855d27c96016610721a15db7fc6a591d71f362d3a0eba77f0bdf2b669` |
| ZIP SHA-256 | `97b85e7d3ae02b9419bc306825696af9db0d73fbc5faad89befb0a3bdd80baba` |
| EFI installer SHA-256 | `ef1b5c1a68ff2d9830d935c54b7d8de56e59406134e5a349a2b7502ef92fe89d` |
| Incremental patch SHA-256 | `1754568ee72f27956df5b578098793aee0810962e35b274bda7babe22f095e2d` |

- [0023 Tahoe ZIP with executable EFI installer](/Volumes/Storage/DevShit/AirportMtkWlan/build/mt7902-0023-validation-20261126-105233.FY0pfzHd/AirportMtkWlan-0023-tahoe-txpower-count-efi-installer-20261126.zip)
- [Built kext](/Volumes/Storage/DevShit/AirportMtkWlan/build/mt7902-0023-validation-20261126-105233.FY0pfzHd/Release/tahoe/AirportMtkWlan.kext)
- [0023 source patch against cumulative 0022](/Volumes/Storage/DevShit/AirportMtkWlan/mt7902-patches/0023-mwx-use-actual-MT7902-rate-txpower-channel-count.patch)
- [0023 hardware test guide](/Volumes/Storage/DevShit/AirportMtkWlan/mt7902-patches/MT7902-0023-test.md)
- [Retained 0022 source, serializer harness and validation logs](/Volumes/Storage/DevShit/AirportMtkWlan/research/0023-validation.PlYg1LgD)

The production serialization routines passed ASan and UBSan. Comparison across three chips and all eight band combinations found only the expected MT7902 tail count changes, with allocation and send errors still stopping the sequence. The 58-source Tahoe build, patch application, ZIP integrity, executable permissions, firmware object and kernel imports checks passed. The installer passed ten mock boot EFI tests and local backup, uniqueness, collision and rollback fixtures. Activation, BSS timing, MCU transport, RX path, scan lifecycle and initial-channel guard regressions passed. All verification was on the build host. Live EFI installation and a hardware result are pending.

**Next hardware action.** On the test machine, extract the verified 0023 ZIP and run `./install-airportmtkwlan.sh` from the extracted directory. Boot with Wi-Fi off, wait 60 seconds after login, and verify UUID `205FFB28-1260-39DB-8371-590C334FDF91` and the following effective controls while retaining the unrelated boot args. Leave forced passive and the optional scan watchdog unset.

    mtk_cc=PH mtk7902nohome=1 mtk_skip=0x4001d,0x4000a, mtk7902mcudiag=6 mtk7902rxpath=0

Take the pre-enable IORegistry snapshot, enable Wi-Fi once, open the network list once, and capture at about 10, 40 and 100 seconds as described in the guide. Compare with 0022 arm A, using BSS reply time and the 25 ms sample, WFDMA enables at deferral and first idle sample, first browse TX descriptor fetch, matching scan completion and network visibility. Retain each snapshot if a freeze intervenes. For any improvement, repeat on another cold boot and a Wi-Fi re-enable.
