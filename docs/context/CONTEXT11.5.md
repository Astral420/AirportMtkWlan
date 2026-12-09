# MT7902 handoff after the branch split

Updated 2026-12-02, Asia/Manila. Read this first for the current Git layout, then CONTEXT11.md for the 0029 hardware capture, exact artifact paths, and join evidence. The tested 0029 source is now committed. Older instructions describing it as uncommitted on the staging branch are historical.

## 1. Core objective

Bring reliable native Tahoe Wi-Fi to the ASUS B650M AYW-WiFi MT7902. Scanning and AP selection work in the captured runs. The immediate milestone is repeatable open-system authentication, association, WPA key exchange and DHCP. One 0023 join reached DHCP. Use its failed and successful same-boot windows as controls. The first 0029 hardware capture recorded four unsuccessful joins. Patch 0030 is undecided.

## 2. Architecture and branch decisions

Work in /Volumes/Storage/DevShit/AirportMtkWlan. At handoff preparation, the checkout was clean on experiment/mt7902. The following revisions identify code independently of the subsequent handoff-only commit.

| Branch | Code revision | Purpose |
| --- | --- | --- |
| experiment/mt7902 | e421525 | Daily work, complete cumulative 0029 source, diagnostics, capture tools and tests. b781ccb preserves the original source and test snapshot. |
| mt7902-enablement | e9b5d71 | Staging for reviewed functional changes. The original README, development guide, release notes, installer, tests, log tool and ignore rules were restored from d23a3a2. All 29 original patches are present. |
| packaging/mt7902 | e987c1d | Installer and packaging work, including EFI host tests. |

Live origin matched both the experiment and staging code revisions above on December 2 before the handoff import. Promote a coherent tested fix by cherry-pick or selective port. A whole-branch merge would bring experimental instrumentation into staging. The user controls pushes and handles EFI, reboot, manual joins and independent radio capture.

## 3. Files and verification

- SimpleMtkWlan/hal_mwx/MtkMwx.cpp contains the HAL. MtkMwx.hpp, if_mwxreg.h and AirportMtkWlan/WCL/WCL.cpp complete the four-file experimental source snapshot. On staging, the sole modified pre-split file relative to d23a3a2 is MtkMwx.cpp. It carries channel validation, initial WCL scan deferral, Darwin error propagation, activation ordering and TX-power batch counts. The other staging changes are the 22 added patch files.
- mt7902-patches/0001 through 0029 are incremental. Replaying from 1fd023b reproduces the experimental source. Applying the whole series to staging would reintroduce experiments.
- tests/mt7902/test-functional.py and functional-{host.hpp,driver.cpp,scan.cpp,power.cpp} provide host tests with simulated firmware. The runner accepts --source-root for testing a separate staging checkout. All 20 functional cases passed on the clean staging source. All 17 invocations in the experiment host suite passed after seven historical harness repairs in 110cd86. The original historical tests were restored verbatim on staging later and were not rerun there.
- build-macos.sh produced Release SimpleMtkWlan and both Tahoe and Sequoia AirportMtkWlan bundles. Those builds and host results do not establish successful over-the-air authentication.
- tools/mt7902-capture-0027.py through -0029.py share the recorder implementation. Keep all three together. CONTEXT11.md identifies the actual 0029 host and radio captures and tested ZIP.
- The sibling AirportMtkWlan-pre-split-archive-20261201/ preserves the original checkout, including research/ and generated outputs. Its sibling -baseline.json inventory verified 2,300 files. For old relative research paths, start in that archive. Keep the Downloads handoffs and raw captures local unless separately authorized for publication.

## 4. Failed approaches and blockers

A consumed DMA descriptor, a TX-free notification, an outer MCU TX_DONE event, an over-the-air ACK and an incoming AUTH reply are distinct observations. The 0029 embedded status block was empty. Neither ACK state nor RF channel residence during AUTH was established. Numeric outer status and reason remain unmapped. Repeating the same capture or reading the same empty words is unlikely to resolve this. Preserve existing evidence and use fresh output paths. Experiment harness repairs live on the experiment branch; changing the historical staging tests would lose the byte-for-byte restoration.

## 5. Exact next step

Start a read-only review on experiment/mt7902. Read CONTEXT11.md section 5. Use the archived pinned MT7902 Linux/backport sources to check the TX_DONE event layout, field offsets and any documented interpretation of status 0x05, reason 0x0e and tx_cnt=0. Record the revision used. Align each tagged completion in the existing 0029 final.plist with leaveWCLNetwork, state transitions, scan submission, and any observed BSS-disable or station-removal commands. Compare with the successful and failed 0023 same-boot windows. Return the verified mapping (or explicitly mark it unmapped), the ordered timeline, and one measurement that would distinguish the remaining explanations. Obtain user approval before implementing 0030. This review can start with existing artifacts.
