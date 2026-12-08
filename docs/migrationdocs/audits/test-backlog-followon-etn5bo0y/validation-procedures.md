# Reproduction, controls and remaining engineering work

Run `python3 tests/mt7902/run-backlog.py` from the repository root. The reviewed manifest snapshots production/tests into a fresh retained findings workspace and adapts legacy TemporaryDirectory only in that snapshot. No filesystem deletion, build helper, installer or cleanup is executed. New suites use mkdtemp without cleanup; `free`/`delete` in generated native tests release memory only. Each compile/run command, exit and output is retained. ASan/UBSan is used for native seams. Compilation/extraction errors never qualify as XFAIL.

Reference: https://www.rfc-editor.org/rfc/rfc6070#section-2 . Four fixed external PBKDF2 KATs use actual production SHA1/HMAC/PBKDF2 bodies; changing an expected output bit must be detected. This is independent correctness coverage for those primitives, not SAE or CCMP certification. Version-short RSN desired failure must contain ASan heap-buffer-overflow and the actual parser symbol, with runtime exit86 or SIGABRT(-6); arbitrary failures do not qualify. Initial harness compile failures remain retained. Wrapper validates minimum length; direct body test deliberately bypasses it.

Loader runs 288 schedules (3 chips × 8 header scenarios × 12 fault indices): empty/short patch, huge patch region count, oversized patch payload, empty/short WM, oversized WM payload, and valid. Fault at each fake lookup/semaphore/download/send/start/poll operation; allocated buffers must all be released. Scatter itself is mocked, so 4097-byte payload does not certify chunk splitting. Real embedded mapping/copy uses production bundle and lookup plus loadfirmware body; it verifies byte identity to the embedded arrays, not independent provenance or firmware authenticity.

Concurrency limits: new two-instance retry test uses explicit serial schedule A→B and identical peer/state, proving shared function-static state. It makes no race/TSan claim. Existing task-queue bounded controlled callback test remains separate. No new combined concurrency acceptance claim. RX copydata is required for every split first word; packet backing is contiguous with explicit first-segment length and copy failure, not a Darwin mbuf implementation.

Concrete blockers and feasible unfinished work:

- Full debugPoll→reset_task→preinit chain references HAL private class, task queues, PCI/DMA/command gate and net80211. Current extraction observes watchdog action/preinit assignment and whole resume separately. A reusable whole HAL platform shim is needed; no production edits are inherently necessary to build it. This remains feasible host work.
- Full WCL beginJoin/scan/power/privateMAC needs class layout, service/event/timer/credential collaborators and net80211 callbacks. Finish/leave/abort execute whole bodies now; whole lifecycle resets remain feasible host work.
- Descriptor fill/decrypt/A-MSDU/reorder and ioctl payload/copyout fuzz need realistic mbuf and kernel copy/allocation collaborators. Common RX dispatch does not substitute. Still feasible host work.
- Default-off descriptor/MMIO parity and whole mwx_tx quiet behavior need bus-map/TXWI/node/key fixtures and event logs, extending the current real queue-entry seam. Still feasible host work. Quiet intent must be specified before a production policy change.
- Independent SAE KCK/PMK/confirm and CCMP/EAPOL vectors are not supplied by RFC6070; reference integration, hostile point/replay/key cleanup remains unfinished. Self-consistency SAE demo remains compatibility only.
- Ownership/FLR host branch coverage now exists; register timing, device state, resets, MSI and RF require platform/hardware validation. AWDL unsupported API/OS guard adaptation remains feasible structural/host work; no7902 AWDL support claim.
- Regulatory table oracle, installer transaction failure matrix, whole ISR lost-edge/rearm and all-chip feature/error events remain feasible unfinished work. Earlier procedures specify targets but do not count as tests.
- Full product builds were not run. Existing helpers have deletion paths; retained per-target harness and SDK/build dependency audit remain unfinished. Unit host branches do not certify Tahoe/Sequoia/standalone product builds.

Hardware/reboots/EFI/boot args/power drains remain user-controlled. No HOST evidence establishes long-term card/en1 survival.
