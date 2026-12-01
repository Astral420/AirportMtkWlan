# Fetched main: useful IRQ and lifecycle fixes, with four manual merge conflicts

Checked 2026-11-17, Asia/Manila. This is an applicability and integration review;
no upstream change was merged or applied to the active MT7902 source.

## Answer

**The new main contains useful changes for MT7902 bring-up, but it cannot be
merged cleanly into the current candidate without manual work.** The best current
candidate is interrupt rearm/RX rescheduling, followed by lifecycle recovery and
ownership improvements. None has established that it fixes the captured MT7902
activation failure on hardware.

The fetch succeeded from the configured origin, `Astral420/AirportMtkWlan`.
`origin/main` advanced from `37aa87eecf9fd2246c0f4ef9879416afa396a105` to
**`3526eb7f1c7fbbe6fe80a7196d2981f6726d314f`**. Independent GitHub branch reads
showed `Arxusion/AirportMtkWlan` main at the same SHA. The final fetched commit
initializes PCI MSI/MSI-X capability offsets and guards capability lookup.
[Fetched main](https://github.com/Astral420/AirportMtkWlan/tree/3526eb7f1c7fbbe6fe80a7196d2981f6726d314f),
[Latest commit](https://github.com/Arxusion/AirportMtkWlan/commit/3526eb7f1c7fbbe6fe80a7196d2981f6726d314f).

Since the shared base there are **21 commits, including two merges, and 132
changed/added files**. The diff has 108,751 added lines, of which 84,689 are under
`bluetooth/`. Much of the apparent size is the new Bluetooth companion and its
embedded firmware, plus installer/UI/vendor headers. Those additions do not
address the current WiFi MCU failure.

## Merge assessment against the actual local candidate

The active branch remains `mt7902-enablement`, HEAD
`430c9a5121ac36b2fcaaa49f6e47eed5aba0617c`. The live HAL contains uncommitted
0010–0013, so comparing only committed HEAD would miss important work.

Two non-checkout three-way merge simulations were performed:

1. Committed HEAD against fetched main.
2. A tree snapshot containing HEAD plus the current tracked modifications and
   the five untracked MT7902 test/fixture files against fetched main, using their
   shared base `37aa87e`.

An alternate index and `git merge-tree --write-tree` were used. The staging state,
branch HEAD and working source were preserved; no synthetic commit was needed.
Both simulations report content conflicts in **one file**:
`SimpleMtkWlan/hal_mwx/MtkMwx.cpp`. The current candidate has **four conflict
blocks**:

| Block | Area | Required resolution |
|---|---|---|
| 1 | `mwx_stop()` | Combine upstream teardown error handling and reset marking with MT7902's prohibition on enabling deep sleep. Taking the upstream side wholesale would remove that restriction. |
| 2 | Start of `mwx_intr()` | Keep MT7902 scan diagnostics while incorporating forced pending work, masked-status handling, posted-write flush and recheck. |
| 3 | RX dispatch/draining in `mwx_intr()` | Adapt the new boolean RX completion/budget interface and rescheduling while retaining MT7902's shared RX0 event mapping. |
| 4 | `mt7921_mcu_scan_event()` | Preserve MT7902's no-cancel-after-completion behavior while adopting robust local flag clearing/completion handling. |

All other files merge textually in the simulation. No untracked working-file path
collides with a tracked main path. This does **not** certify a resolved build or
hardware behavior. The current dirty HAL would also prevent an ordinary in-place
merge from simply proceeding; its changes must be preserved during integration.

## Semantic issues that textual conflict detection misses

**ASPM helpers are duplicated by automatic merging.** Our one-argument
`mwx_pci_disable_aspm(sc)` and upstream's two-argument overload both survive,
and attach calls both. Our `mtk7902keepaspm=1` would not prevent the later
upstream helper from clearing ASPM/L1SS. Conversely, upstream's `-mtkallowaspm`
would not prevent our earlier helper from running. Consolidate the policy and
boot-argument behavior explicitly. Upstream skips AMD parent-bridge modifications
by default; that protection must be retained if adopting its broader helper.

**IRQ changes are a connected set.** `mwx_dma_rx_done()` now returns whether work
remains, dequeue accepts a budget, `sc_intr_pending` carries unfinished work,
and a 1 ms timer is initialized/cancelled with the device lifecycle. Copying just
the final interrupt-enable write would omit those dependencies. The existing
MT7902 RX0/TX15 topology and disabled secondary WM completion remain required.

**WCL and net80211 changes span files.** Cache replay, channel-batch handling,
watchdog serialization, output gating and added HAL methods depend on matching
headers/callers. A clean text merge does not mean arbitrary individual commits
can be cherry-picked without their predecessors.

**Keep the MT7902-specific work.** Main has no MT7902 matching/firmware support in
the WiFi HAL/front end/embedded WiFi firmware source examined. Installing the
upstream release alone would not carry our enablement. Preserve firmware keys,
DMA topology, disabled deep sleep, skipped init sniffer, zero scan timing,
host-probe suppression, request-gated initial scan, channel/bounds fixes and
0012/0013 diagnostic/error handling.

**Main still has known gaps relevant to this investigation.** Its
`mt7921_mcu_uni_add_dev()` still tests `rv < 0` after the first command, whereas
our MT7902 path stops on positive Darwin failures. Its `setHardwareAddress()`
still ignores HAL re-enable's return value. Its station init SET_RX_PATH call
is still under `#if 0`, and its DEV/BSS request builder does not supply a new
MT7902-specific activation contract. These upstream changes do not themselves
resolve those outstanding points.

## Prioritized changes worth taking

| Priority | Upstream change | Contribution to MT7902 | Integration limits |
|---|---|---|---|
| **1: current blocker candidate** | MSI rearm recheck, bounded RX draining, pending-work rescheduling (`3176c02`, further updated by `485d6a8`) | A response can be present in the event ring while the host misses its interrupt. Rechecking after restoring/flushing HOST_INT_ENA and rescheduling unfinished RX work addresses a concrete weakness in our current handler. | Two explicit merge blocks; preserve shared RX0 mapping and port the timer/dequeue dependencies. First-timeout 0013 snapshots can distinguish pending RX/IRQ work from no response being produced. |
| **2: recovery correctness** | Failed teardown marks firmware unusable; warm MAC-enable failure gets one reload/retry; coredump forces hard recovery (`e4a304a` and surrounding lifecycle changes) | Our captures show soft retries against `fw_loaded=1` after an MCU fault. These changes reduce reliance on a firmware instance already known to have failed. | Adapt the stop conflict, retain MT7902 deep-sleep exclusions and bounded recovery. This treats a failure/recovery path; it does not prove prevention of the first fault. |
| **3: ownership/platform robustness** | Avoid firmware-own handoff when already driver-owned; 500 ms driver-own wait; AMD-safe ASPM handling (`eee2ac7`) | Relevant to this Ryzen system, attach/resume and hard reload. Avoiding an unnecessary ownership surrender is a useful lifecycle improvement. | Current attach already succeeds, and its ASPM helper only changes the endpoint. The AMD parent guard mainly protects against the broader upstream helper; it is not evidence that our old freeze was an ASPM fault. Consolidate both helper policies. |
| **4: native power/scan lifecycle** | Keep hardware awake across WCL radio toggles; serialize watchdog work and retry gate contention quickly; preserve requested channel batches/cache replay (`7b8a6fb`, `c786560`, `fe9db22`, `e4a304a`) | Helps the observed power/MAC-reconfiguration churn and prevents watchdog work being skipped for an entire tick. WCL channel batches can complete without unnecessary extra channels or getting stuck behind cooldowns. | The latest O/P failure occurs before scanning. These changes improve lifecycle/request handling, but are not evidence that the native menu caused that earlier failure. Preserve 0011's initial-scan gate. |
| **5: low-scope attach hardening** | Initialize and check MSI/MSI-X capability offsets (`3526eb7`) | Removes an uninitialized-offset path in PCI probe; useful general hardening. | Our supplied captures already establish MSI mapping, so it is not a demonstrated explanation for the post-activation timeout. It is outside the four HAL text conflicts. |
| **6: useful after scans/connectivity** | Cacheable contiguous 32-bit data bounce buffers, A-MSDU length/ownership fixes, 2 ms aggregate timeout, TX WTBL BA ordering (`9bb12ae`) | Useful for data-path correctness and performance after association. Bounce mapping is shared infrastructure, so it deserves a separate controlled review. | It changes caching, not the current address constraint. The commit records hardware testing on MT7922/AMD, not MT7902. A-MSDU/BA improvements do not explain a scan-free DEV/query failure by themselves. |
| **7: later connection stability** | Refresh HT/VHT/HE stream maps after capability discovery; EDCA QoS, 2.4 GHz rate handling, Tahoe LQM beacon/RSSI reporting | Helps truthful stream advertisement, association, queue behavior and keeping an established Tahoe connection alive. | Keep the real one-stream firmware result; do not force two streams or interpret these as a capability-parser fix. EDCA omission already failed to remove the MCU fault. |
| **8: optional diagnostics** | `MTK_PERF` counters, bounce/RX/TX timing and log-grabber tooling (`fc6c621`, diagnostics commits) | Useful once we need data-path measurements and more repeatable reporting. | Performance counters default off and require the matching build/source support when enabled. They complement the phase/timeout diagnostics and do not replace full MCU captures. |

Primary change references:
[IRQ/RX/lifecycle foundations](https://github.com/Arxusion/AirportMtkWlan/commit/3176c02b915e14b2120a24091da44e12b71f92f6),
[follow-up interrupt rescheduling](https://github.com/Arxusion/AirportMtkWlan/commit/485d6a8),
[power/throughput lifecycle changes](https://github.com/Arxusion/AirportMtkWlan/commit/e4a304a),
[AMD/ownership changes](https://github.com/Arxusion/AirportMtkWlan/commit/eee2ac7de3c47cddfd36525381d6867daa167141),
[DMA/A-MSDU/BA changes and validation limits](https://github.com/Arxusion/AirportMtkWlan/commit/9bb12aec5eb53d646ef0cf2a152ec90a111c187f),
[optional counters](https://github.com/Arxusion/AirportMtkWlan/commit/fc6c621).

AWDL/AirDrop defaults, Instant Hotspot, Bluetooth companions, installer appearance
and enterprise/roaming additions should stay outside the current MCU isolation
patch. They add behavior or later-stage features without explaining the initial
activation stall. In particular, main advertises/enables AWDL by default unless
disabled, so whole-branch adoption would change the test environment even when
the text merge looked clean.

## New verification: actual handler comparison

A focused ASan/UBSan host comparison extracts the **actual current 0013 handler**
and the **actual fetched-main handler**. It models a single MT7902 WM/RX0 event
arriving when HOST_INT_ENA is restored after an initial TX completion, without
assuming an additional interrupt callback in that window.

- Current handler returns with the WM event still pending and no WM completion
  processed in that invocation.
- Main's handler restores and flushes enable, rechecks pending status and processes
  the same event before returning.

This demonstrates a software robustness gap in the modeled rearm window. It is
**not proof** that hardware Runs O/P suffered that race or that the MCU produced
their missing reply. The before-reset 0013 snapshot remains valuable for that
distinction.

The reproduction and generated files are retained at
`research/main-compatibility-20261117-162332/check-msi-rearm-comparison.py` and
the sibling `msi-comparison-*` outputs.

Two upstream host suites also passed ASan/UBSan in an isolated copy of fetched
main, without applying changes to this working tree:

- `tests/throughput/test-perf-fixes.py`: interrupt recheck, bounded RX and timer
  rescheduling plus its other throughput/lifecycle cases.
- `tests/lifecycle/test-power-cycle.py`: actual stop/init/reset functions and
  recovery invariants.

These validate the copied upstream functions under host stubs. A combined
MT7902/upstream kext has **not** been built or hardware-tested, because the merge
has not been resolved or applied. The upstream build-all/cleanup scripts were
not executed.

## Recommended integration order

Retain 0013 and its hardware procedure as the unchanged diagnostic baseline.
The first focused backport should be the interrupt/RX pending-work package with
MT7902 ring mapping and diagnostics retained. Use a distinct candidate/binary so
hardware results can be compared. Next evaluate the recovery/ownership and WCL
power/watchdog package, with the existing MT7902 deep-sleep and scan restrictions.
Then take association/data-path improvements as their milestones become testable.

A complete main integration is feasible, but it needs all four manual resolutions,
an explicit ASPM-policy decision, the matching API/build dependencies, and fresh
host/build/hardware validation. It cannot presently be described as conflict-free
or a confirmed WiFi fix.

## Evidence and preservation

`research/main-compatibility-20261117-162332/` retains the fetch log, original refs
and HEAD, the exact pre-review tracked diff, branch API verification, change
inventory, alternate index/tree IDs, both merge-tree outputs, four conflict
blocks, conflicted simulation files, source snapshots/diffs and host-test logs.

The active HAL SHA-256 remains
`c4dae592ba3ec5e38e85e9ff181531e8bf632bb275816ba4885f1ffcbc7ec99f`.
The tracked working-tree diff is byte-identical to its pre-fetch copy. HEAD and
the user's staging state remain unchanged. No commit, checkout, merge, rebase, install,
EFI/NVRAM edit or push was performed. Fetch ran without pruning, tag updates or
automatic maintenance. No files were deleted.
