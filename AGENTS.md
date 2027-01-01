# AirportMtkWlan agent guidance

## Read first
- [Current implementation plan (upstream main migration, BT & Continuity)](docs/migrationdocs/MT7902-UPSTREAM-MAIN-BT-CONTINUITY-IMPLEMENTATION-PLAN-20270101.md)
- [Latest hardware handoff (Sixth-Boot Proposal E PASS)](docs/migrationdocs/MT7902-P5B-SIXTH-BOOT-PROPOSAL-E-PASS-HANDOFF-20270101.md)
- [Overall MT7902 plan](docs/migrationdocs/MT7902-SELECTIVE-UPSTREAM-OVERALL-IMPLEMENTATION-PLAN-20261205-SOL61HIGH.md#5-small-increments-and-decision-gates) — historical P1–P5b contracts, validation taxonomy, and H1–H4 gates.

## Scope and compatibility
- Add **MT7902 (`14c3:7902`) support only**. Do not broaden this work into unrelated features or chipset changes.
- **Inspect the existing code before changing it.** Trace the affected path and scan all chipset gates/conditionals (identity checks, device tables, capability flags, firmware selectors, and feature-specific branches) to establish which behavior applies to each chipset.
- Preserve existing **MT7921/MT7922** behavior, APIs/ABI, firmware selection, and supported features. Keep MT7902 behavior explicitly chip-gated; do not accidentally bypass, broaden, or repurpose existing chipset gates. Minimize shared-path changes and prove 7921/22 parity with regression tests. Never weaken existing-chip tests to accommodate MT7902.
- Obtain approval for a concrete proposal before driver-source changes. The user controls installation, EFI/boot arguments, reboots, and power actions.

## Change and commit policy
- Keep changes small and function-focused. **Before a requested push, split the work into logically atomic commits by function** (e.g. identity/firmware, DMA/rings, MCU/init, scan/WCL, lifecycle). Keep each change with its relevant tests, separate unrelated docs/tooling, and order dependent commits. Do not ship a catch-all commit.
- Preserve all working changes, evidence, and generated artifacts. Never delete files, including through cleanup scripts.
- Commit, push, or delegate only when explicitly requested by the user.

## Reading hardware monitor logs
- For any `mt7902-monitor-*` capture from `tools/mt7902-live-monitor.sh`, **read `DIGEST.md` first**. It summarizes platform/kext/boot-args, startup→finish telemetry deltas (`MTKWiFi*`, `MTKSysPM*`, `IO80211*`), Wi-Fi/ping intervals, state transitions, condensed `MtkDebugLog` milestones/errors, IOCTL result tables, and a file index.
- If an older capture lacks `DIGEST.md`, generate it first with `python3 tools/mt7902-summarize-capture.py <capture_dir> --write-events` before inspecting individual logs.
- Only drill down if `DIGEST.md` flags an anomaly, checking compact primary files next: `live/kernel-wifi-events.log`, `live/mtkdebuglog-delta.log`, `live/events-timeline.log`, `live/ioreg-changes.log`, and `99-finish/ioreg-properties-startup-vs-finish.diff`.
- **Do not read `raw/*` files wholesale into context** (`raw/kernel-wifi-stream.raw.log`, `raw/ping-*.log`, `raw/wifi-driver-timeline.raw.log`, `raw/*-network-full.txt`, `raw/ioreg-paths-timeline.log`, or legacy `live/kernel-wifi-stream.log` / `live/ioreg-paths-timeline.log`). Use targeted `grep` or narrow timestamp/line slices only.
