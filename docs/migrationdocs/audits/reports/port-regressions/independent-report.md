# Independent port regression run

Date: 2026-12-04 (Asia/Manila)

Command: `python3 tests/mt7902/test-port-regressions.py .`

Overall exit: **0**. The functional child exited **0**, beacon child exited **0**, and both negative-control children exited **1** as expected. All four wrapper records passed.

- Functional coverage passed for driver/channel/error/init, scan, and power batching/boundaries/byte preservation/failure cases.
- Beacon LQM exact-byte and chip/target cases passed for targets 260000, 150200, and 270000.
- Power mutation compiled and then failed the `batches` behavior assertion (`FAIL batches`), so it was detected behaviorally.
- Beacon mutation compiled and then aborted on the exact-byte assertion (`Assertion failed`), so it was detected behaviorally.

Tested identity: HEAD `f6f2e6bf211633b7ce1f886637b3b614a612fef3`, plus the existing uncommitted workspace changes. SHA256 values recorded by the runner:

- `SimpleMtkWlan/hal_mwx/MtkMwx.cpp`: `26f6a79b0e7fa49b0c7e5c63d2b718041c7fd2485b9a48e31cdd0c04b3b0d82c`
- `SimpleMtkWlan/hal_mwx/if_mwxreg.h`: `0dc75136b07d455e9a32058c6a7a1dff8bf2ec00502590fb15531b41d0ecc8b9`
- `mtk80211/openbsd/net80211/ieee80211.c`: `e0d5c460d19c0039b680fac6a78e954fbcc23e29ad3ae933265812da54795705`
- `AirportMtkWlan/WCL/WCL.hpp`: `617f2df229503db1464c2f04b81452879c8c3a254bab3d296c7310e0457cae50`
- `AirportMtkWlan/WCL/WCL.cpp`: `4468a90d97fba0fed5119201e04e4457d4fd874232d9cc714c9bbbfa890bd895`

Artifacts: this run directory contains `results.json`, child logs, generated sources/binaries, and mutation fixtures. The beacon helper also retained its files in `/var/folders/m1/mstqnrnn5fx_0f007n9qn06r0000gn/T/mt7902-0030-lqm-qzpg677w`.

No harness defects were observed in this run. Host stubs do not establish hardware behavior or recovery: MCU ring/firmware selection and actual PCI recovery remain outside tested behavioral coverage. The recorded upstream baseline `c475fa034353fa105ff265844b156774ada505da` is unsupported for MT7902, and recovery status remains unknown. Parent-supplied hardware evidence reports a stable joined interval of about 10 minutes (radio capture about 14 minutes) with no captured disconnect; this host run makes no causal hardware claim.
