# MT7902 handoff: 0030 delivered, hardware validation pending

Updated December 3, 2026, Asia/Manila. Workspace: `/Volumes/Storage/DevShit/AirportMtkWlan`. Read this after CONTEXT11.5.md (branch split) and CONTEXT11.md (older 0029 failed AUTH captures). Earlier CONTEXT.md through CONTEXT10.md preserve the experimental history. New evidence below supersedes claims that AUTH never works.

## 1. Core objective and working agreement

Extend AirportMtkWlan for reliable native macOS Tahoe Wi-Fi on MediaTek MT7902 PCIe 14c3:7902 in the ASUS B650M AYW-WiFi system. en1 enumeration, scans, authentication, security exchange, IP assignment and Internet traffic have all worked. Repeatable startup, sustained connections, reconnect and eventual device failure remain open. Bluetooth is deferred.

NEVER delete files anywhere, including scripted cleanup, temporary fixtures or old builds. Preserve raw logs and existing changes. Driver changes require the user's confirmation of a concrete proposal. 0030 alone was approved and implemented; this is not authorization for more fixes or an upstream merge. User controls installation, EFI, boot arguments, reboot and power drain. Do not commit or push unless asked. Inspect test/build helpers for implicit deletion before running them.

The user requested asynchronous delegation and explicitly said not to poll or review the 0030 delegate until commanded. Its completion notification arrived, but the parent has NOT independently reviewed its implementation/package. Reading its guide for this handoff is not completed review. No delegate should be started automatically by a fresh session. User also requested a separate Sol 6.2 Medium documentation task after this handoff: concise docs/context/MAIN-CONTEXT.md plus root AGENTS.md pointing to it. That documentation task may be running or complete; inspect its actual files when resuming and do not duplicate it.

## 2. Architecture and decisions

Apple WCL/IO80211 sits above net80211 and the OpenBSD mwx-derived HAL in SimpleMtkWlan/hal_mwx/MtkMwx.cpp. Linux mt76 and pinned MT7902 Linux references inform hardware/firmware contracts; this project is a macOS driver extension, not a Linux module loaded on macOS. MT7902 MCU commands use TX ring 15 and events share RX ring 0; preserve chip-specific mapping, firmware, sniffer avoidance and other established exceptions. Other chips must retain behavior unless explicitly authorized.

`mtk7902nohome=0` enables an extra initial CHANNEL_SWITCH; `1` skips it. It is not a power-saving toggle. S_INIT uses the validated default channel at 20 MHz; AUTH switches again to the selected AP. Initial optional channel-switch failure is logged but initialization continues; RUN bandwidth-switch failure is also logged without propagating it. These are unapproved future error-handling candidates, not proven causes.

Keep three problems separate: startup/join reliability; roughly one-minute connected-state drops; eventual unresponsive card that reportedly needs a true power drain. The last was NOT captured. Do not assume one fix resolves all three. DMA consumption, TX-free, TX status, wireless ACK and an actual AUTH reply remain distinct observations.

## 3. New hardware evidence: nohome=0

User independently switched nohome to 0 and reported successful AUTH, handshake and browsing, intermittent loss/rejoining, then eventual loss of scanning/connectivity. Later reboot lost en1; changing the flag back to 1 and ordinary cold boot did not recover it, whereas true power drain did. Initially there were no logs. We created a manual-start automated shell recorder, and the user supplied three real captures:

- `docs/findings/mt7902-0029-nohome0-20261202T175427Z.mUzERx/`: interrupted after 101 seconds, 17 snapshots.
- `docs/findings/mt7902-0029-nohome0-20261202T175624Z.R51pMH/`: 601 seconds, 92 snapshots.
- `docs/findings/mt7902-0029-nohome0-20261202T180735Z.C4QOij/`: 601 seconds, 90 snapshots.

Effective Wi-Fi arguments in all three: `mtk_cc=PH mtk7902nohome=0 mtk7902mcudiag=6 mtk7902rxpath=1`, no mtk_skip. Loaded 0029 UUID: `9E898587-E22A-3C7F-9FC8-8D4F079B4208`. Captures include overlapping driver history predating recorder start; deduplicate timestamped lines and do not sum repeated diagnostic summaries.

Observed: initial home commands returned rv=0; successful inbound AUTH sequence 2/status 0, security exchange, active IPv4 and successful interface-bound gateway/public pings. The final retained scan completion was #131 at uptime 1531.469 s. No matching command-timeout/DMA-stall/hard-reset/coredump markers were found in the combined extracted history searched. This is not proof against every hardware fault.

The strong pattern: joins 3,19,21,22,27,28,29,30,33,34 left approximately 60.004–60.009 seconds after their first-beacon markers. Other runs differed or ended early. Fresh accepted AP beacons were still present immediately before several leaves. Example join34: leave at 1488399 ms; last received/cached beacon at 1488396 ms, 477 received and 476 accepted/cached. Last BEACON_INFO query was earlier, but successful, with an advancing returned TSF. Do not interpret absence of later queries alone as a bug.

Ping failures differ: some gateway probes genuinely timed out, others failed to bind because the source IPv4 disappeared between sample and probe. Example second capture sample59 public ping: `Can't assign requested address`; sample67 gateway ping: one packet sent, zero received. Do not call all nonzero exits RF packet loss. The recorder uses macOS `ping -b en1` plus source address; -S alone would not guarantee interface binding.

## 4. Read-only audit: verified message mismatch

Current WCL.cpp matched the preserved 0029 baseline byte-for-byte (SHA256 b49625f7fa92ddac284912d95d6584768c8e16feb20ef582dda31e338ed76098 before 0030). WCL.hpp matched the pre-split archive (b12799e1a9e69da56c11582fcdfe2b06c31d73f5b3a434e484ffe4139f0ced1c).

The real associated-beacon handler caches fresh beacon frames and posts LqmUpdate=39 every eight accepted beacons while portAuthorized. The old 0x1dc-byte builder sets receivedDelta at0x28 and beaconValid at0x30, but sets snapshotValid at0x1d8 and countersValid at0x1d9 to zero.

Parent disassembled the local Apple IO80211Family binary read-only with `otool -arch x86_64 -tvV`, streaming/filtering the relevant functions in Python memory. Local macOS26.5.2 build25F84; binary `/System/Library/Extensions/IO80211Family.kext/Contents/MacOS/IO80211Family`; SHA256 c3f9e57376288f2875d282b5b45547fc08755314d58de68452fb7d3f9334eba4. Its x86_64 UUID `FA804BD7-9AB8-38D8-8DC7-649E6068FFE6` MATCHES captured kextstat, version1200.13.1.

- WCLNetManager::handleLqmUpdate starts0xed30. Requires payload size0x1dc. Instructions0xee53/0xee62 require nonzero bytes at0x1d8/0x1d9 or exit. Then checks beaconValid and positive receivedDelta before refreshing internal timestamp0x150. Thus the old builder cannot refresh that timestamp through this path.
- assocTimerAction starts0xca92. Computes age of internal0x150/0x158 and checks both against60001ms before calling handleMissedBeacons. The latter can issue leaveNetworkCommand for missed-beacon timeout.
- Driver join timer is30000ms and is cancelled on successful finishWCLJoin. leaveWCLNetwork also has callers for macOS leave, abort, timeout and new-join replacement; existing generic leave marker does not identify the exact caller for every occurrence.

Conclusion: concrete message-consumer mismatch, strongly consistent with one-minute drops; live causal confirmation still requires 0030 hardware testing. Do not claim all drops or card death are solved.

## 5. 0030 implementation and files

User approved focused correction and delegated Sol6.1 Medium asynchronously. Child reports completion, host validation and package; parent review remains pending.

- `AirportMtkWlan/WCL/WCL.hpp`: builder opt-in for genuine positive MT7902 Tahoe beacon counts; two validity bytes become1; unrelated fields remain zero.
- `AirportMtkWlan/WCL/WCL.cpp`: Tahoe-only chip-identity gating at report creation.
- `SimpleMtkWlan/hal_mwx/MtkMwx.hpp` and `.cpp`: null-safe hardware identity query independent of diagnostics/boot args.
- `tests/mt7902/test-beacon-lqm.py`: exact-byte/layout/count/chip/target regression coverage, retains fixtures.
- `mt7902-patches/0030-mwx-validate-MT7902-Tahoe-beacon-LQM.patch`: incremental production patch. Already reflected in working tree; DO NOT reapply it there.
- `mt7902-patches/MT7902-0030-test.md`: scope, evidence, identities and test procedure.
- `docs/findings/mt7902-0030-21xz4co8/`: preserved build, checks, identities.json and `AirportMtkWlan-0030-tahoe-beacon-lqm.zip`.
- `tools/mt7902-capture-0029-nohome0.sh`: earlier Sol6.1 script; unique docs/findings directory, metadata/full IORegistry snapshots, optional interface-bound probes, Ctrl-C final summary. Defaults600sec/5sec delay; command overhead adds time. Non-ping commands lack hard timeouts. No file deletion or runtime configuration changes.
- `docs/MT7902-0029-nohome0-capture.md`: script instructions. Script syntax and seven mocked cases passed; mock fixtures remain under docs/findings/mt7902-nohome0-script-checks-* including an initial too-short failed fixture. Do not confuse mocks with hardware captures.
- Existing `docs/findings/finding_confirmation.md` predates this work and overstates missing-BSS/AUTH-state and no-transmission conclusions. It was not edited. Successful AUTH and this audit supersede those unconditional claims.

Reported 0030 identity: UUID `1A627BE0-FEF4-39B0-BCEA-15EA8155A7E1`; executable SHA2560962a40bea0981e5ebc506c452f81a6e70a78d09bf93206a9c240a3c669a8eef; ZIP SHA256bd6b1d2ee6a9429efaae663f356189e881e4fafeb3de9b896bbf4b5f47e085fc; patch SHA2566f1fd3fe0fafe00b5f1edc03df1bab879d20112f6407485263faed74da8b5e69. Child reports exact-byte tests across Tahoe/Sequoia/another target, forward/reverse replay, 58-source Tahoe build and ZIP verification passed. Package includes unchanged EFI installer; installer contains deletion operations, so do not run it automatically under the user's no-deletion rule. No hardware validation, installation, commit or push occurred.

At handoff HEAD `f6f2e6b` on experiment/mt7902. Four production files above are modified; new script/guide/tests/patch/findings are untracked. HEAD alone does not include0030. CONTEXT11.5 records staging and packaging branches; preserve their separation.

## 6. Upstream main fetch and applicability

User requested fetch, not clone. Fetched Arxusion/AirportMtkWlan main into existing repository as `refs/remotes/review-upstream/main-20261203`, with auto-maintenance disabled and no working-file changes. Fetch also imported release tags. No upstream remote was configured; origin remains Astral420. Main at `7a1f402de3e712e66bf708db4faf873bd110b93d` (v2.4.0, Dec2). Common ancestor37aa87eecf9fd2246c0f4ef9879416afa396a105. No merge, checkout, or compatibility test was performed.

Most relevant findings:

- `c7865600e253d3f3d5ce62837c4321baead58894` v2.1.1 explicitly fixes Tahoe60s missed beacons. Current upstream sets both validity flags1 and adds RSSI/SNR/noise/scheduled counts. This corroborates0030, but our approved increment intentionally limits scope and changes only required flags for MT7902 Tahoe.
- `b06e039289f5b882b5f6675808338996143deb48` adds warm-attach firmware/driver ownership handoff and TX cleanup protections. Current main retains ownership handoff.
- `9bc7ad0c1ac514fb6a1b8531b292d6b80a2fcea5` improves pre-ownership ASPM handling, PCIe FLR D0/status sequencing, post-FLR WFSYS fallback, RX DMA length preservation, scan cancellation/sequence masking, and cleanup races. Plausible recovery candidates, not proven MT7902 fixes; some repair regressions in newer upstream code and may not apply to our older base.
- `775d78e489b153e1be9e2e14e2916ea027686da6` adds fuller DMA/deaf-RX recovery and system power lifecycle. Current WCL clears stale BGSCAN flags and can replay cached scans when connected. These are separate future review candidates.
- Current upstream still lacks MT7902 PCI match/support in inspected Wi-Fi source directories. Its rate-power builder still assigns n_chan=8 before shortening final batch: our0023 correction remains applicable conceptually. Preserve our firmware/ring/chip-specific setup when porting.

Recommendation communicated: test0030 first, then selectively evaluate upstream recovery; no whole-branch merge. Quick source audit is not a clean-application guarantee. Do not touch the running/completed0030 task merely to fold upstream changes into it.

## 7. Traps and exact next step

Do not re-run the old0029 CLI expecting it to accept0030: Python recorder preflight checks0029 UUID and nohome=1. The0030 guide documents an in-memory UUID override; shell recorder does not enforce UUID/flags and can capture either condition, but its directory label always says nohome0, so trust captured boot args rather than label. All captures must establish actual build and effective flags.

User plans nohome=1 and a true power drain later. This is a different startup condition from recorded nohome=0 success. A failure to initialize/scan/join cannot validate or refute a post-join beacon correction. Do not alter user's flags or power state. Preserve unrelated Hackintosh arguments.

Do not infer cause from standalone sniffer silence, empty TXS, generic leave reason0, cached menu entries, command submission or DMA descriptor consumption. Avoid speculative early BSS/AUTH-state programming, timer extension, forced DMA enable or bulk recovery changes. llvm-objdump ignored requested symbol/range filtering in this session and spawned slow full disassemblies; those processes were terminated. Use bounded streaming otool filtering instead, without writing/deleting temp files.

Exact next action when the user asks to proceed: independently review the delivered0030 diff, chip/OS gating, retained tests, patch replay and package identity. Do not reimplement or reapply it. Then give the verified package/test instructions. User installs and captures a successful join through90seconds and preferably10minutes, with interface-bound gateway/public connectivity and driver evidence. Compare against the60s pattern. For persistent disconnect, investigate the new exact leave timeline/Apple logs; for late total failure, obtain separate first-fault evidence before reset. Propose any further source increment for explicit approval.

Until commanded, do not poll the completed0030 conversation or initiate its review. The separately requested documentation-only Sol6.2 task may create MAIN-CONTEXT.md/AGENTS.md after this file; its content should remain a short routing/project overview and must not turn historical permissions into standing authorization.
