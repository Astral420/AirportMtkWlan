# T01–T28 coverage and remaining work

This is a partial implementation, not 28 completed automated tests. PASS applies only to the named seam. Unimplemented host work is named explicitly rather than relabeled hardware-only. Manual procedures are NOT RUN unless stated. All hardware actions belong to the user.

| ID | Status | Executed coverage | Remaining gap |
|---|---|---|---|
| T01 | PARTIAL; conditional XFAIL | contracts: actual integer wait + timeout boundary; existing timeout/phase suites | Full correlated decoder/4-bit reuse/TSan gate integration not implemented. Fake sleep cannot prove Darwin race reachability. |
| T02 | PARTIAL PASS + detected mutations | contracts: real PCI assignment, whole DMA allocation, all allocation/fill failures, ring mutation | Identity aliases covered; actual DMA enable/prefetch/IRQ/doorbell bytes and failed-capability match not implemented. Unknown assignment fallback is compatibility, not supported PCI admission. |
| T03 | PARTIAL PASS + detected mutation | contracts: exact production firmware selector; timeout suite RX_PATH requests | Embedded array lookup/independent SHA fixture, malicious loader headers/region/chunk/semaphore matrix not implemented. No firmware parser safety pass. |
| T04 | PARTIAL PASS | functional home-configurations + defaults/errors/activation; phase modes | Added nohome0/1, ignored optional failure, AUTH selected-channel and 792x sniffer positive/negative errors. Full monitor/readiness/STOPPED event matrix missing. |
| T05 | PARTIAL PASS | requested-scan lifecycle + functional scan WCL/standalone | Real WCL beginScan/beginJoin/power/privateMAC queue integration missing. |
| T06 | PARTIAL; 2 XFAIL | contracts: whole scan-done + real struct; functional builder/cancel-related coverage | Short and unsolicited events wrongly queue callback. Current-sequence/canceled/wrap/duplicate filtering integration missing. |
| T07 | PARTIAL PASS | beacon-lifecycle: real accepted-beacon block/cache/cadence on Tahoe/Sequoia | Wrong BSSID/probe/short/oversize/unauthorized controls covered. Whole finish/leave/abort/newjoin reset and timers missing; consumer is documented byte predicate, not Apple binary. |
| T08 | PARTIAL PASS | retained lifecycle queue/detach + TX-free/node/unwind sanitizer suites | Not concurrent DMA/IRQ/poll/free integration; no TSan certification. |
| T09 | NOT RUN | manual recovery protocol below | No new actual ownership/FLR/systemPower host extraction; reset scheduling is not hardware recovery. |
| T10 | PARTIAL PASS | existing power batches/boundaries/parity/fault matrix retained | Exactly8/16 covered, marker only on partial tail codified. Independent firmware-protocol last_msg confirmation and RF power not done. |
| T11 | PARTIAL PASS | retained RX input ordered handoff and TX-free parser sanitizers | Whole RX descriptor groups/chained first dword/A-MSDU/decrypt fuzz not implemented. |
| T12 | XFAIL desired; compatibility PASS | beacon-lifecycle desired-all-chip vs current narrow0030 | Tahoe MT7921/22 positive delta validity remains zero. Compatibility checks explicitly do not certify it correct. |
| T13 | NOT RUN production KAT; demo PASS | SAE compatibility demo explicitly compiled/run | Copied demo is not production SAE known-answer coverage. Production independent vectors, hostile input/replay/key cleanup not implemented. |
| T14 | NOT RUN | manual security validation | Actual EAPOL/CCMP/key TLV independent vectors and replay harness not implemented. |
| T15 | NOT RUN | manual negotiation validation | Actual RSN malformed corpus/PMKSA and PMF/enterprise state tests not implemented. |
| T16 | PARTIAL PASS | functional channel validation and power band-capability subsets | Country/DFS/6GHz/NSS independent tables not implemented. |
| T17 | PARTIAL PASS | 10 mocked installer boot-EFI policy tests | No atomic replacement/rollback/signal/symlink/device/Swift full failure matrix. Installer never executed. |
| T18 | PARTIAL PASS | phase/timeout current-source diagnostic matrix | Archived0024–0029 TXS/capture fixtures not promoted; default-off descriptor/MMIO parity incomplete. |
| T19 | IMPLEMENTED host orchestration | run-backlog.py explicit manifest, unique retained workspace + adapted TemporaryDirectory | Legacy run-all remains unsafe and is never invoked; runner does not claim product build/security acceptance. SAE demo explicitly included. |
| T20 | PARTIAL; seam XFAIL | contracts watchdog action + real preinit counter assignment; functional optional-home compatibility | Whole debugPoll→reset_task→preinit chain not executed. Narrow seam demonstrates budget reset assuming successful preinit; RUN-width propagation remains untested. |
| T21 | NOT RUN full TX quiet contract | existing functional callback probe suppression only | No actual mwx_start/mwx_tx/management queue combined test; no global TX-quiet guarantee. |
| T22 | NOT RUN; prior single join evidence only | manual reliability acceptance | 0030 nohome1/no mtk_skip ~10min driver/~14min radio is one join, not repeated reliability. |
| T23 | NOT RUN product build matrix | unit Tahoe/Sequoia ABI branches compile; synthetic270000 is control only | No full product Tahoe/Sequoia/standalone builds or archive/embedded blob validation. |
| T24 | NOT RUN | manual unsupported-AWDL guard procedure | Upstream API/guard tests not adapted; no7902 AWDL support claim. |
| T25 | PARTIAL PASS | retained lifecycle selector bounds | Payload SSID/IE/count/chanspec fuzz, copyout failure and privacy oracle not implemented. |
| T26 | NOT RUN aggregation/reorder | association peer/BSS builders PASS as adjacent baseline only | No BA/reorder/A-MSDU independent frame corpus or ownership regression suite. |
| T27 | NOT RUN | manual two-instance validation | Function-static/global state risks remain; no multi-adapter certification. |
| T28 | PARTIAL PASS | retained output serialization contract test | Whole ISR drain/rearm arrivals and lost-edge/command-gate progress not implemented. |
