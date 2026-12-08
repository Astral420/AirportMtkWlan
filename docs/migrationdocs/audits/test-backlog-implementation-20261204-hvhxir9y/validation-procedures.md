# Concrete remaining validation procedures

Use separate retained outputs per chip/target/configuration. Never infer RF success from command submission, DMA consumption, TX-free or outer MCU status. Host checks cannot validate eventual card survival. No actions below were performed on hardware.

## T01

In a kernel test build instrument wait check, sleep registration and response wake with monotonic slot/epoch IDs. Deliver reply before check, at registration, during timeout and after reset; reuse sequence 16 times. Require one matched reply/free, bounded return and no reset on already completed reply. Run with gate and fallback lock; retain traces. NOT RUN: kernel scheduling/injection platform unavailable.

## T02

On each of five supported PCI IDs record attach identity, queue sizes/bases, interrupt masks and DMA prefetch/MMIO trace with diagnostics off/on. Require 7902 WM15/FWDL16/shared RX0(512), no WM2 enable; 792x WM17. Compare exact other-chip descriptor and one-doorbell trace. NOT RUN: adapters/MMIO test platform unavailable.

## T03

Offline compile whole loader with real array lookup and logged transport. Feed empty, short, huge n_region, offset+length overflow and chunk-boundary images; inject every allocation, semaphore and send failure. Assert bounded reads, one cleanup, correct errno and exact chip/blob SHA. NOT RUN: remaining host fixture work, not hardware-only. Card startup RX_PATH validation also NOT RUN.

## T04

For STA and monitor on each chip inject failure at each init operation with modes0–6 and RX_PATH0/1. Record last command, IFF_RUNNING and READY/STOPPED callbacks. Optional home failure currently reaches running; do not equate compatibility with desired policy. NOT RUN: full WCL event sink integration remains host work.

## T05

In WCL platform harness enqueue scan then stop, replace MAC and enable before draining each boundary. Repeat cancel/new join and duplicate requests. Require no stopped hardware scan, requested scan resumes once and pending/timers finish once. NOT RUN: whole WCL/gate harness unavailable; current manual callback tests only.

## T06

Inject seq126,127,0, old seq, duplicate and truncated completion across cancel/new request in net80211/WCL harness. Count callbacks and commands; valid completion once, stale never clears new flags, no redundant7902 cancel. Test complete_channel_num64/65 and SSID bounds. NOT RUN: full live scan sequence integration remains host work.

## T07

Join then feed fresh AP beacons, wrong-peer/probe/stale frames, authorize late, leave and replace join. Require actual TSF freshness and counter reset; cancel join timer once; no old beacon refresh after leave. NOT RUN: full net80211/WCL join harness and on-card timer observation unavailable.

## T08

At IRQ, cleanup, TX-free, reset and detach barriers interleave each pair. Track mbuf/node/TXWI ownership IDs, pending/inflight and BAR lifetime. Require exactly one release, drained timer/queue and no post-free access. NOT RUN: combined real kernel callback/race harness unavailable.

## T09

User-run 10 warm starts,10 ordinary cold starts and10 sleep/wake cycles separately; capture pre/post PCI D0, ownership, ASPM, WFSYS/FLR and first command/scan/join. Before user elects power drain retain first failure. Require bounded success or explicit terminal error and successful traffic after every cycle. NOT RUN: hardware actions user-controlled; no recovery claim.

## T10

Review exact8/16 golden bytes against pinned firmware protocol before changing last_msg. On an RF test setup measure regulatory power per advertised band/channel; host wire success is insufficient. NOT RUN: independent protocol oracle/RF equipment unavailable.

## T11

Build actual dequeue/fill/process corpus: lengths0–4, each group boundary±1, split first dword, malformed aggregate and map-unload failures. Compare valid frame bytes and resource IDs; require safe rejection/one free under sanitizers. NOT RUN: remaining host mbuf/descriptor harness work.

## T12

On 7921/22 Tahoe observe accepted authorized AP beacons over90s with consumer timestamp and leave reason. Repeat real beacon loss/resume and Sequoia. Require positive deltas refresh consumer and real loss times out. NOT RUN: other-chip/OS hardware unavailable; separate driver approval needed for remedy.

## T13

Link actual production SAE with independently published/reference KCK/PMK/confirm fixtures. Include zero/out-of-range scalar, invalid curve point, reflection, altered confirm and replay; assert reject and key zeroization. NOT RUN: independent vectors/reference integration still host work; no crypto correctness claim.

## T14

Use controlled WPA2 PSK and enterprise AP: record handshake ordering and pairwise/group key WCID/index/direction; reorder/replay EAPOL and encrypted packets; rekey then MAC change/leave/reset. Require MIC/replay rejection, rollback and no old keys/unauthorized data. NOT RUN: AP/platform integration unavailable; host crypto vectors also still required.

## T15

Against controlled WPA2/WPA3 transition/PMF-required/enterprise APs record requested/negotiated AKM, RSN IE and status. Inject truncated IE, altered capability/PMKID, unauthenticated deauth and replay; require explicit unsupported failure and no stale cache reuse. NOT RUN: AP platform unavailable; parser fuzz remains host work.

## T16

Compare PH/US/JP country tables and chip advertised capabilities to actual domain/scan/power command vectors, including disabled/DFS/unsupported6GHz/default invalid channel. Require no invalid fallback or excess width. NOT RUN full table matrix: independent regulatory fixtures still needed; RF validation separate.

## T17

In an isolated retained filesystem fixture inject copy, verify, rename, signal and lock failure at each stage, with wrong OS/UUID/hash, symlink and device input. Require original and staged/backup bundles recoverable and precise error paths. NOT RUN: transactional harness still host work; must adapt deletion paths before execution.

## T18

Replay short/chained/all-zero/conflicting TXS plus wrong peer/token/epoch through real observer. Compare chip/mode0–6 allocation failures, log budgets, descriptor/MMIO and PID/HOST flags. Offline parse duplicated logs/pcaps; outer completion must never imply ACK. NOT RUN: retained observer/capture harness integration remains host work.

## T19

Run python3 tests/mt7902/run-backlog.py. Inspect results.json for command/exit/source SHA/compiler/SDK and child logs. Every new run creates a fresh retained directory. Expected child failures remain visible in child results. No wrapper count inflation: script invocations are not individual independent tests.

## T20

In kernel/whole lifecycle harness stall silent scans at polls12/30 across six successful reloads; record counter/epoch and cooldown, then disable scanwd. Require chosen session-wide budget and no silent-scan reset when off. Inject RUN-width error and observe caller status. NOT RUN: complete callback-chain integration unavailable.

## T21

Queue data and management frames before/during foreground/background7902 firmware scan, log real TX ring doorbells, then cancel/done. Compare792x. Require explicit intended quiet/backpressure policy and exactly-once resume/no leak; if firmware permits traffic narrow guarantee to host probes. NOT RUN: full TX/scan integration remains host work and firmware behavior unvalidated.

## T22

User-run baseline:20 startup/join cycles,20 leave/rejoin,10 sleep/wake and2h interface-bound traffic; keep warm/cold/no-drain categories separate. Repeat nohome0 versus1 only when user elects configuration. Capture UUID/effective args, AP/AUTH channel, driver and radio timestamps; classify lost source IP separately from RF loss. Require every cycle complete and no unexplained scan/MCU/DMA loss/en1 disappearance. NOT RUN: user-controlled hardware.

## T23

Audit build helper, replace deletion with unique retained output paths in a reviewed test-only harness, then compile full products. Record SDK/source hashes, symbols/imports/plist/firmware objects/UUID/archive manifest and compare actual contents. NOT RUN: safe full build harness not implemented; existing build deletes outputs and was not invoked.

## T24

On Tahoe/Sequoia platform harness request virtual/AWDL interfaces on7902; require explicit unsupported/gated result before firmware command or WCID/PID allocation. Compare existing792x defaults, peer/rate/window/OS guards. NOT RUN: upstream API reconciliation/platform harness unavailable.

## T25

Feed real WCL/ioctl decoder zero/max/max+1/truncated buffers, null outputs and allocation/copyout failures; snapshot state before/after. Require bounded rejection/no partial mutation and scan diagnostic logs for synthetic PSK/PMK sentinels. NOT RUN: payload/privacy host fixture work remains.

## T26

Execute actual reorder window at4095→0, duplicates/gaps/timeout/TID mismatch and BA reject/teardown. Supply split SNAP/A-MSDU headers and malformed lengths; require ordered exact-once delivery and no ownership leaks under ASan/UBSan. Hardware measure HT/VHT widths separately. NOT RUN: realistic net80211 mbuf corpus still host work.

## T27

Interleave two real instances through scan, reply, poll and detach. Record adapter ID on every wait/wake/retry/reset/PID; stall one and keep the other busy. Require independent counters/budgets and no cross-instance completion, or enforce explicit unsupported policy. NOT RUN: two-instance kernel/host harness unavailable.

## T28

On an ISR/gate harness inject arrival before mask, while draining and during rearm; exercise continuous RX and pending output across reset/suspend. Bound passes and verify unmasked pending events/reply/output resume without starvation. Repeat MSI/MSI-X/legacy on available hardware. NOT RUN: actual interrupt controller/gate platform unavailable.

