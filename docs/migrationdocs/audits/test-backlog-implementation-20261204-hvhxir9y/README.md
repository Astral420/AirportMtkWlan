# Backlog test implementation, 2026-12-04

Tests and infrastructure only. Production source hashes match the audit baseline. No source fix, install, EFI/boot-argument change, reboot, power action, deletion, commit, push or extra delegation occurred. Parallel .gitignore changes were left alone.

This delivers a retained host runner, production DMA/identity/firmware-selection/wait/scan/watchdog seams, real WCL accepted-beacon cadence/cache tests, optional initial-home configurations and required selected-AP AUTH channel checks. It **does not complete every requested host integration/security/build test**. The coverage matrix names all28 and distinguishes feasible but unfinished host work from unavailable kernel/hardware validation. Procedures do not substitute for missing automated host tests.

Run `python3 tests/mt7902/run-backlog.py`. It snapshots relevant source/test directories into a fresh findings workspace. Reviewed legacy TemporaryDirectory calls are replaced in retained script copies with non-cleaning directory objects. Original legacy helpers remain unchanged. Fixed outputs therefore belong to a fresh workspace. No build/installer executable or deleting run-all is invoked. Manifest contains individual suites; the port wrapper is separately retained as baseline and is not counted as independent coverage of its child suites.

The broad final host run has22 successful command records (including separate SAE compile/run), with explicit expected violations in child results. New contracts were rerun after adding identity/watchdog seams; the broad suite was not redundantly rerun after only that script changed. Existing port wrapper also passed its4 records including2 expected behavioral negatives. No unexpected final failures. Initial scan extraction compile errors were corrected by including its real nested channel struct; failed artifacts remain retained. No compile/extraction error qualifies as XFAIL.

Expected violations: short scan completion and unsolicited scan completion still schedule callback; MT7921/22 positive Tahoe beacon updates retain invalid flags; successful-preinit seam restarts the watchdog budget. MCU wake-boundary seam returns timeout/reset for a completed response under its imposed schedule; real gate reachability remains unproven. Wrong-ring/wrong-blob mutations return explicit behavioral contract violations; these are negative controls, not driver defects.

Compatibility: nohome1 skips only the optional initial default-channel switch; nohome0 sends it. Optional failure currently continues to running. AUTH still tunes the selected AP under both configurations. This does not prove extra init tuning necessary or unnecessary for long-term stability. mtk_skip is historical experimental suppression; it is not a baseline requirement. Today's one0030 nohome1/no-skip join supports a10–14min interval only; repeated startup, reconnect and card/en1 survival remain unknown.

[Coverage matrix](coverage-matrix.md) maps every T01–T28. [Procedures](validation-procedures.md) record exact remaining oracles and NOT RUN reasons. Raw evidence: /Volumes/Storage/DevShit/AirportMtkWlan/docs/findings/test-backlog-completion-uqv7ly4q .

Evidence roots:
- docs/findings/test-backlog-run-_h_gih_j/results.json: broad22-command final run; compiler/SDK/source hashes, commands/exit codes and retained adaptations.
- docs/findings/test-backlog-run-4ane9pj0/results.json: earlier21-command run.
- docs/findings/backlog-beacon-qgbfcg3a/results.json: direct beacon lifecycle pass/expected failure, before inclusion in broad runner.
- docs/findings/backlog-contracts-6gqxnitt/results.json: direct contract rerun including watchdog seam.
- docs/findings/port-regression-moj48s4p/results.json: unchanged wrapper baseline and expected power/beacon negatives.
- Latest direct contracts path is recorded in airport-backlog-contracts-final-20261204.log; its results supersede earlier contract runs for added PCI identity coverage.

SAE demo pass is self-consistency compatibility only; production independent KAT coverage remains NOT RUN. Tahoe/Sequoia unit ABI branches are not full product builds; synthetic270000 is not support certification. Current tests have no hardware recovery or full ISR/race acceptance claim.
