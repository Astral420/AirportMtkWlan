# MT7902 handoff through 0018 hardware testing and 0019 authorization

Updated November 23, 2026, Asia/Manila. Patch 0019 is implemented, host-tested and packaged. Hardware validation is pending. Workspace is /Volumes/Storage/DevShit/AirportMtkWlan. CONTEXT.md through CONTEXT6.md are in /Users/rog/Downloads. CONTEXT6.md summarizes the earlier patches, register mappings, capture hashes and the two 0016 failure modes. Old “pending” instructions in guides are historical.

## Objective and working agreement

Make native macOS Tahoe Wi-Fi scanning repeatably complete and discover networks on the ASUS B650M AYW-WiFi system with MT7902 PCIe 14c3:7902, subsystem 1a3b:6040. The kext publishes en1. A single 0016 boot completed six active/passive scans and displayed networks. Association, sustained traffic and Bluetooth are later work. The current success criterion is repeatable browse scanning across cold boots and Wi-Fi re-enables.

The user prohibits deleting any files anywhere, including build/test cleanup. Preserve the dirty mt7902-enablement checkout, numbered patches, old builds and captures. HEAD 430c9a5 alone does not reproduce the tested code. Do not reset, clean, reapply increments to the working tree or install a kext automatically. The user approves each proposed code change before implementation and performs hardware boots. The user explicitly approved only the WTBL-ordering 0019 and requested GPT-6.2 Sol, medium effort. It was dispatched to subagent /root/patch0019 in the originating chat. The parent owns this handoff. Do not duplicate an in-progress implementation. The user has stopped Linux live-USB work.

## Architecture and controls

Apple WCL/IO80211 sits over net80211 and the shared OpenBSD-mwx-derived HAL in SimpleMtkWlan/hal_mwx/MtkMwx.cpp. MT7902 MCU commands use TX ring 15. Events use shared RX ring 0. Equal TX producer/consumer indices indicate consumption. Firmware status zero on a matching reply confirms DEV/BSS activation. START_HW_SCAN is asynchronous and requires a matching completion event. Preserve the initial WCL request gate, private-MAC lifecycle and other chips’ enable ordering.

Use the same controls for 0019 as for 0017/0018. Preserve the trailing comma, unrelated boot arguments, and ordinary scan selection. Leave forced passive and optional scan watchdog unset.

    mtk_cc=PH mtk7902nohome=1 mtk_skip=0x4001d,0x4000a, mtk7902mcudiag=6

GLO_CFG at BAR 0xd4208 has TX/RX enables at bits 0/2. LPCTL at 0xe0010 samples ownership. WFDMA_DUMMY_CR at 0x2120 is the fixed mapping of 0x54000120. Linux checks for **bit 1 clear** to request WPDMA reinitialization. 0018 samples the raw marker at bounded setup/idle checkpoints. An explicitly unsampled zero is not a register value. Samples are sequential and host counters cover only tagged operations.

## What changed and what hardware showed

0018 added one DUMMY_CR read to the existing bounded mode-6 setup checkpoints and async samples and retained raw values/status on the last-enabled/first-disabled pair. Existing scan-doorbell and overdue MMIO paths were preserved. Host sanitizer, scan lifecycle, first-enable and Tahoe build checks passed. The loaded x86_64 UUID was 569D3009-63C8-386B-8713-A36148F8E07F.

Original 0018 capture is /Users/rog/Desktop/MT7902-0018-wfdma-dummy-20261122-140918.rTxoLjRP/. Read MtkDebugLog in the overlapping mtk-a through mtk-d.ioreg captures; deduplicate by timestamps, firmware/setup generation and scan ID.

- The first fault was a teardown. At 226.551 s BSS enable acknowledged. BSS disable was consumed at TX 39/39 and timed out at 229.552 s, with no matching reply, DMA off and dummy 0xffff0003. This was before the first scan.
- Setup 9 on firmware generation 2 reached a good BSS ACK and deferred scan at 261.061 s with GLO 0x5030b875. The first async sample 2.106 ms later saw 0x5030b870. Both dummy endpoints were valid 0xffff0003, own stayed zero, host operations 13, GLO writes 8. Every async sample through 250 ms showed the same disabled state and marker. The 2 ms callback bounds observation time; it does not establish a firmware timer.
- The sole browse scan, passive, arrived 5.79 s after setup. TX moved to 39/38. Six seconds later the next event descriptor had DONE=0, consumer 14 remained stable, and IRQ status was zero. A later setup repeated the consumed teardown at 39/39. No join scan occurred. Distinguish this unfetched browse descriptor from the fetched-but-uncompleted 0016 join descriptor at 105/105.
- The Linux reset predicate stayed false at the samples. The cause of selective DMA disable and the actor remain unproven.

## Healthy Linux comparison and the decision for 0019

CachyOS live kernel 7.1.6-1-cachyos bound mt7921e on the same card. Linux and macOS log matching patch build 20251212032046a and WM build 20251212032127. In the controlled Linux trace the card waited about six seconds, got one hardware scan, then iw exited zero about 2.54 s later. Ten BSS entries were returned, including three last seen during that scan across both bands. All five recorded trace entries survived. There were zero matching register events, so healthy idle GLO_CFG and the pre-scan wake sequence remain unknown.

Compare against CachyOS/linux tag cachyos-7.1.6-1, commit 5641494883f546e11abaf40d9d30bcd8f5ae3dab. mt7921/main.c calls the UNI add helper then assigns the reserved per-interface WCID and clears the WTBL admission counters. The kext already uses WCID 19 and clears those counters before DEV/BSS. Fresh-interface Linux WCID payload values were not captured. Linux also excludes MT7902 from default runtime PM in mt7921/init.c. mt76_connac_mac.c queues wake work only when its software PM state calls for it. This does not establish a missing unconditional wake in the kext.

Approved 0019 experiment: move the existing MT7902 activation call to mwx_mac_wtbl_update(sc, mn->wcid) immediately after the successful add and existing BSS_RESULT checkpoint. Keep WCID 19 and the firmware payloads, preserve other chips’ order and existing error handling. This tests timing/order of the hardware admission-counter clear. Nothing establishes it as the root cause.

[Linux interface and scan implementation](https://github.com/CachyOS/linux/blob/5641494883f546e11abaf40d9d30bcd8f5ae3dab/drivers/net/wireless/mediatek/mt76/mt7921/main.c) · [Linux runtime-PM helpers](https://github.com/CachyOS/linux/blob/5641494883f546e11abaf40d9d30bcd8f5ae3dab/drivers/net/wireless/mediatek/mt76/mt76_connac_mac.c)

## File inventory

Paths below are relative to the workspace unless absolute.

- SimpleMtkWlan/hal_mwx/MtkMwx.cpp contains the activation, WTBL, scan and transport diagnostics. tests/mt7902/test-mcu-timeout-snapshot.py exercises the 0018 transition samples and invalid/unsampled endpoints.
- mt7902-patches/0018-mwx-sample-MT7902-WFDMA-DUMMY-CR.patch is the exact increment from 0017. mt7902-patches/MT7902-0018-test.md records its flags, build identity and capture procedure.
- build/mt7902-0018-validation-20261122-135359.Y0QEVeMG/AirportMtkWlan-0018-tahoe-wfdma-dummy-20261122.zip is the tested control. SHA-256 b5efe8c68fe7cc534dd51851b7d3ea40a10b2b303452787bf03c141d7d028f7b.
- research/linux-7902-cachyos-716/ contains verified upstream PCI source, diagnostic driver copy, incremental Linux patch, preflight.sh, capture.sh, host checks and README.md. USB copy /Volumes/COS_202608/mt7902-cachyos-7.1.6-1-diag.tar.gz. This optional diagnostic was source-prepared and host-checked only; no Linux diagnostic module was built or loaded.
- /Volumes/COS_202608/log1.txt and /Volumes/COS_202608/mt7902-linux.v7z5FPVd/ contain the working Linux control. The earlier mt7902-preflight.EB8EdjbW lacks tools and headers. Later mt7902-preflight.3jbvAq5j finds the tools but still lacks matching generated headers, Makefile and Module.symvers. The tested USB's arch/version is 2026.08.09. The separately published 261122 ISO lists linux-cachyos 7.3.5-2. Never use the 7.1.6 diagnostic unchanged for a different kernel.

## 0019 deliverables and reviewed status

Sol 6.2 Medium completed the implementation. In mwx_init_hw the MT7902 path now calls the existing WTBL update once after the successful activation and BSS_RESULT checkpoint. Other chips still update before activation. Only the shared HAL and tests/mt7902/test-mcu-phase-diagnostics.py appear in the incremental source patch. The focused regression covers activation ordering and retains the original handling of the WTBL poll return. The log that WTBL was updated records that the call returned; the original caller does not check that poll's return code.

- mt7902-patches/0019-mwx-move-MT7902-WTBL-update-after-DEV-BSS.patch (against 0018), SHA-256 c385a0a31295af78f9a4f718552d8c0d5e0884e3addf4293e4d2812d38287806.
- mt7902-patches/MT7902-0019-test.md contains the hardware procedure and interpretation. Existing diagnostics still use their 0017/0018 marker names. Identify the loaded 0019 by its UUID.
- build/mt7902-0019-validation-20261123-000854.3VShRQkM/AirportMtkWlan-0019-tahoe-wtbl-order-20261123.zip, SHA-256 4556920018a208958964143df91234fb3e6985d0c362b5420181954948456f48.
- The same build directory contains Release/tahoe/AirportMtkWlan.kext. x86_64 UUID 09D5BE63-A9C3-3576-85B4-15F3A9136F80, executable SHA-256 d2e5aaf6b4c18713bdf7e87e617ee69411f6041604f72ea66f92fb77aac32005, bundle com.flxxxxddd.AirportMtkWlan version 2.0.0.
- research/0019-base.ww3bkvcf retains the input baseline; research/0019-build-command.h69li8es retains the build command/log. Agent reported targeted and existing diagnostic/scan tests, a 58-source Tahoe build and ZIP checks passed. Parent checked the production diff, patch hash, ZIP hash and UUID. No 0019 hardware capture exists in this handoff.

## Blockers and next step

Do not send the user back to install Linux or recreate the live environment. The working Linux control is sufficient for this ordering experiment. Avoid forced DMA re-enable, WPDMA reset, PM/IRQ changes, altering both ordering and WCID, or interpreting a consumed descriptor as a successful command. A single successful boot already occurred with 0016.

The next hardware action is for the user to install that exact build, verify its UUID and the mode-6/skip markers, enable Wi-Fi once, request one browse scan and collect the overlapping a/b/c/d snapshots per its guide. Read the earliest BSS/teardown fault, compare BSS-result versus setup-end and idle GLO/own/dummy, then match scan TX consumption, firmware completion and discovered networks. If the same enabled-to-disabled transition and unread descriptor recur, record that ordering alone is insufficient. If scanning improves, repeat across a cold boot and a Wi-Fi re-enable before claiming repeatability. Keep join stalls separate. Any subsequent change requires fresh user approval.
