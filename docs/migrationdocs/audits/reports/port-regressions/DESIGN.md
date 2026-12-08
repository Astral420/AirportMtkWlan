# MT7902 port regression tests

Author: Sol 6.1 Medium. December 4, 2026 (Asia/Manila).

Run from repository root: `python3 tests/mt7902/test-port-regressions.py`.
Every invocation retains a fresh `docs/findings/port-regression-*` directory.
No deletion, installation, driver edits, checkout, build system or hardware access.

## Baselines and expectations

Current experiment HEAD f6f2e6bf211633b7ce1f886637b3b614a612fef3 plus uncommitted 0030: expected PASS. Source SHA256 values are in results.json; HEAD alone does not identify tested code. Latest hardware evidence supplied by parent supersedes CONTEXT12: capture matches 0030, nohome=1, stable joined driver interval about 10 minutes, radio capture about 14 minutes, no captured disconnect. Host tests cannot establish causal hardware fixes.

Upstream c475fa034353fa105ff265844b156774ada505da (v2.4.2): UNSUPPORTED MT7902 baseline, not an expected regression or executable target of this harness. No attempt to compile its divergent APIs against local stubs. Recovery remains UNKNOWN; no invented expected failures.

## Behavioral coverage

Reuse test-functional.py: actual extracted production functions, ASan/UBSan, driver/scan/power suites. Covers MT7902 versus 7921/7922 channel selection, activation command order and wire fields, positive Darwin error propagation, initial ordering, no forbidden diagnostic operations, initial scans/probes and channel selection, power 14/45/109-channel batching, 0/1/7/8/9/14/16/45/109 boundaries, non-target byte preservation, allocation/send failure at every batch. Stubs model firmware/OS boundaries, not hardware.

Reuse test-beacon-lqm.py: actual HAL identity query and WCL branch plus header builder, positive/zero counts, chip matrix, Tahoe/Sequoia/future target, exact bytes including validity offsets and preservation of non-target behavior.

New test-port-regressions.py adds retained source fixtures with two deliberate regressions. Power fixture reports 8 records for partial MT7902 batches; test must produce behavioral FAIL batches after successful compilation. Beacon fixture clears snapshotValid; actual exact-byte assertion must abort. Both detected mutations count as PASS negative controls. Compile/extraction errors do not qualify. Mutation anchors are structural fixture setup, not behavioral coverage claims.

Author verification: runner exit 0; functional and beacon child exit 0; both mutated children exit 1, correctly detected. Logs and results.json retained beside this document. Independent Luna run pending.

## Inspection and limitations

Inspected local runner, extraction helper and included C++ harnesses before execution. They retain generated files; C++ delete releases in-memory mock mbufs and does not delete filesystem files. Do NOT execute tests/run-all.sh: rm cleanup and fixed shared log path violate preservation. Beacon helper retains generated code in printed system temporary directory; wrapper captures its path/log. It does not use TemporaryDirectory.

Read-only upstream test inventory and four selected source snapshots are under upstream-audit. Upstream recovery-phase1 exercises real cleanup/RX/deaf-RX/watchdog bodies against mocks, but uses TemporaryDirectory automatic deletion; AWDL MCU timeout test also uses TemporaryDirectory. Power-cycle exercises stop/init/reset with boundary stubs, useful after API adaptation. They are candidates, not executed tests or proven MT7902 recovery fixes. Upstream run-all likewise contains cleanup.

MCU command serialization and startup boundary contracts are covered by the functional harness. Ring 15 TX/event RX ring 0 selection, firmware file selection/download and actual PCI recovery are NOT independently behavior-tested here. Full DMA/firmware function extraction would require substantial new device stubs; no source-string checks are substituted for that coverage. Preserve these contracts explicitly in the parent merge plan and add executable coverage when a concrete port is proposed.

Luna independent execution must run the exact safe command above, make no source/test edits, preserve all artifacts, report actual exit codes and negative controls, source identities and limitations. No children, hardware actions, commits, merges or pushes.
