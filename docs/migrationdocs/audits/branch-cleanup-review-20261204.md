# Branch file cleanup review — 2026-12-04

Read-only audit of `/Volumes/Storage/DevShit/AirportMtkWlan`, following AGENTS.md → MAIN-CONTEXT.md → CONTEXT12.md and CONTEXT11.5.md. **No deletion or cleanup execution is authorized or recommended here.** No existing repository files were edited, moved, indexed or removed; no source/test edits, checkout, commit, push, fetch, build, helper execution or hardware actions occurred. This new report is the sole repository write by this review. Luna's concurrent migration copies/index work is intentional and excluded from cleanup candidates.

## Source identity and scope

HEAD: `f6f2e6bf211633b7ce1f886637b3b614a612fef3`, branch `experiment/mt7902`. Current source SHA-256:

- `AirportMtkWlan/WCL/WCL.cpp`: `4468a90d97fba0fed5119201e04e4457d4fd874232d9cc714c9bbbfa890bd895`
- `AirportMtkWlan/WCL/WCL.hpp`: `617f2df229503db1464c2f04b81452879c8c3a254bab3d296c7310e0457cae50`
- `SimpleMtkWlan/hal_mwx/MtkMwx.cpp`: `26f6a79b0e7fa49b0c7e5c63d2b718041c7fd2485b9a48e31cdd0c04b3b0d82c`
- `SimpleMtkWlan/hal_mwx/MtkMwx.hpp`: `82b9040dd0ff1f9381c29020f1144432b428551adc380399d4a6fe9ba577a99b`

Inventory used `git ls-files` tracked/untracked/ignored sets, filesystem sizes, branch trees/blob matrix, references in scripts/project/docs, and SHA-256 comparisons for the two regression directories. Sizes below are logical bytes rounded to decimal MB; directory counts exclude submodule contents and concurrent migration additions. No test execution was needed for this file audit.

Existing comprehensive audit: `docs/findings/comprehensive-audit-20261204-6agdvdf4/audit-report.md`. Its conclusions distinguish active code from stored patch history. Its newer supplied hardware account supersedes CONTEXT12's pending-validation status, but does not prove reliable recovery.

## Findings ordered by value

| Priority / concrete paths | Status / size | Finding and reference risk | Recommended non-destructive action |
|---|---|---|---|
| 1. `docs/findings/mt7902-0029-nohome0-20261202T175624Z.R51pMH/`, `...180735Z.C4QOij/`, `...175427Z.mUzERx/` | Untracked; 471.29, 463.19, 84.19 MB; 1,110/1,137/210 nonignored files | Raw hardware captures dominate space (~1.019 GB). CONTEXT12 explicitly references all three. Repeated IORegistry snapshots (many ~5 MB) and overlapping log history are time-series evidence, not established duplicates. Hardware identifiers/network details also merit publication review. | Keep intact locally. Future archival proposal can copy complete runs plus hashes/manifests to durable evidence storage and retain stable location links. Do not blanket-add these to source control or deduplicate snapshots. No move/removal now. |
| 2. `docs/findings/mt7902-0030-21xz4co8/` | Untracked 0.48 MB + ignored 13.75 MB | Includes delivered 2.74 MB ZIP, build/package copies of a 3.60 MB executable, objects, patch replay, build logs and identity manifest. These are generated, but CONTEXT12 and 0030 guide make them validation/delivery evidence. ZIP and unpacked package have different evidentiary roles. Embedded installer differs from current installer per comprehensive audit. | Preserve complete delivery bundle and identities locally; publish curated guide/patch/test source separately. Future content-addressed archival may record duplicate binaries while retaining provenance. Never rebuild over this directory or run its installer. |
| 3. `docs/findings/port-regression-400xtejs/` and `port-regression-n_016puj/` | Untracked 1.86/1.84 MB, ignored dSYM 1.59 MB each (~6.87 MB total) | Both results record same production hashes and successful functional/beacon and negative-mutation detection. Hash comparison found 28 equal relative files, 24 unequal; first run alone has DESIGN.md and four upstream-audit inputs. Executables, logs, manifests and dSYMs differ. Thus neither whole directory is an exact duplicate. | Preserve both runs; identify a preferred result for navigation later, keep the other as independent historical run. Retain mutation source fixtures and inputs with their outputs; generated binaries/symbols stay local evidence. Do not collapse directories merely because pass results agree. |
| 4. `docs/findings/comprehensive-audit-20261204-6agdvdf4/` | Untracked ~2.99 MB nonignored | Reports plus upstream-source/tests, replayed-production, diffs, inventories, identities and fetch receipt are pinned audit inputs/results. Copies are intentionally historical snapshots, not extra active source trees. Reports link directly to this path. | Keep raw directory intact. Luna's Markdown copies under migrationdocs are navigation/publication work, not authority to remove originals or their non-Markdown dependencies. Later add provenance/relative links after copy completion. |
| 5. `.gitignore` | Tracked, modified; ~0.36 KB | Current diff adds only a final blank line. Existing repeated `build/`, `DerivedData/`, `*.zip` rules are redundant but harmless. Broad ZIP/kext/dSYM rules hide delivery evidence while most capture text remains untracked. Ignore rules do not remove already tracked files. | Leave current changes untouched. Future approved edit can consolidate redundant rules and deliberately scope local evidence ignores. Prefer curated evidence manifests/reports over blanket ignoring all findings or blanket force-adding hidden artifacts. |
| 6. `docs/findings/finding_confirmation.md` | Untracked ~10.5 KB | CONTEXT12 explicitly calls its unconditional missing-BSS/AUTH/no-transmission claims superseded by successful AUTH and later audit. It is historical analysis, not safe current guidance. | Preserve original; add a superseded notice/link in a separately authorized documentation edit or migration index. Human context needed for original author/date and intended publication. |
| 7. `docs/findings/mt7902-nohome0-script-checks-xhez1fq2/`, `...vby438f9/` | Untracked ~70/37 KB | Mock recorder fixtures, including initial short failed fixture, explicitly preserved in CONTEXT12. They are not hardware captures and differ from successful validation. | Keep intact; later label/index as mocked tests and failed-first-run history. No reason to publish their generated outputs as maintained tests. |
| 8. `docs/findings/mt7902-0030-current-path.txt` | Untracked 75 bytes | Local path pointer beside immutable delivery directory. No external reference found in searched maintained scripts/docs; lack of a hit does not prove no manual consumer. | Keep pending owner context. If curated docs need it, use a relative stable link; do not mistake it for source or a replacement for identities.json. |
| 9. `.DS_Store` at root, docs/, findings/, captures/replay/package trees | Ignored, generally ~6 KB each | Finder metadata; no project dependency found. Small and already excluded. | Leave in place under no-deletion rule; keep out of commits and future copied publication artifacts. No cleanup value justifies special action now. |

## Files that must remain / source-control boundary

- **Production working changes:** WCL.cpp/.hpp and MtkMwx.cpp/.hpp are delivered 0030 changes, not cleanup noise. Preserve them and the untracked `mt7902-patches/0030-mwx-validate-MT7902-Tahoe-beacon-LQM.patch`, `MT7902-0030-test.md`, and `tests/mt7902/test-beacon-lqm.py`. They are appropriate future reviewed source-control inputs, not permission to commit or promote now.
- **Maintained tools/tests:** preserve untracked `tests/mt7902/test-port-regressions.py`, `tools/mt7902-capture-0029-nohome0.sh` and its guide. Preserve tracked `tools/mt7902-capture-0027.py`, `-0028.py`, `-0029.py`: 0028 imports 0027 via runpy, and 0029 imports 0028. Old version names do not make earlier engines disposable.
- **Fixture dependency:** tracked `tests/mt7902/fixtures/0011-mcu-add-dev.cpp` is directly read by `test-mcu-phase-diagnostics.py:15`. Keep it even though it resembles copied driver code. Regression `power-fixture` trees and `negative-beacon.py` are deliberate mutated inputs; never promote them into production source.
- **Firmware:** tracked `include/FwBinary.cpp` is 17.77 MB, by far the largest tracked file. Both build-macos.sh and Xcode project compile it. Its embedded/generated appearance does not make it removable; a replacement generation pipeline would require a separate reproducibility proposal.
- **SDK:** MacKernelSDK is a tracked gitlink at `3f750085caa17ec3a7880f11c11bf4f48cd6a164`, defined in .gitmodules; its own working status was clean. It is a build dependency, not thousands of parent-repository untracked files.
- **Release documentation:** dist/ currently contains only three tracked RELEASE_NOTES Markdown files (~9 KB combined), explicitly exempted by ignore rules. The name dist does not mean all contents are generated. Installer sources/assets and Xcode configuration are maintained inputs.
- **Historical tests:** tests/sae/test-sae.cpp is a demonstration rather than production-vector coverage according to comprehensive audit. Keep as historical tracked content; future documentation can label its coverage limits. Source generators such as tests/scan/generate.rb are maintained inputs; scan.cpp/scan-test are ignored generated outputs, currently absent from the parent inventory.
- **Current routing/planning docs:** preserve untracked AGENTS.md, MAIN-CONTEXT.md, CONTEXT12.md, MT7902-UPSTREAM-MERGE-PLAN-20261203.md. The upstream plan is a proposal, not standing source-edit approval. Historical context/release notes should remain; old relative research links now resolve conceptually through the sibling pre-split archive, as MAIN-CONTEXT explains. Fix navigation through provenance links later, not bulk movement of old evidence.

## Branch separation is intentional

`experiment/mt7902` holds cumulative 0001–0029 and working 0030; comprehensive replay confirms current source accounts for all 30 increments. `mt7902-enablement` (`e9b5d71`) and `packaging/mt7902` (`e987c1d`) share the same older HAL blob `87801f69a9846e2ccf65ba7ee82c779a1089d863` and do not contain active 0030. Their stored patch files are historical reference, not proof those patches are active. Do not reapply all patches or merge the experiment tree as file cleanup.

Packaging adds installer/host-test work while intentionally lacking many restored legacy tests found in enablement/experiment. The branch diff is not a safe removal list. Preserve all branches and working changes; choose target branch and exact reviewed source identities before any later port. No checkout or branch mutation was performed.

## Execution hazards and uncertainties

Do not use `git clean`, cleanup modes, or build/test runners for this audit. Inspected examples contain deletion: build-macos.sh:45 removes object/bundle directories, tests/run-all.sh:18 removes scan outputs and a /tmp log. Comprehensive audit also identifies TemporaryDirectory cleanup in older helpers and installer/build replacement paths. None was executed. The SDK's own inventory was only checked for status.

No file is declared disposable. Highest-value future work is evidence indexing and intentional source-control selection, followed by superseded-analysis labeling and harmless ignore-rule simplification. Archival requires a concrete copy/verification/link proposal preserving originals, publication/privacy decisions for captures, and owner context for local pointers. Luna's in-progress migration documents must settle before checking copy completeness or links.

## Observed initial Git state

```text
## experiment/mt7902
 M .gitignore
 M AirportMtkWlan/WCL/WCL.cpp
 M AirportMtkWlan/WCL/WCL.hpp
 M SimpleMtkWlan/hal_mwx/MtkMwx.cpp
 M SimpleMtkWlan/hal_mwx/MtkMwx.hpp
?? AGENTS.md
?? docs/MT7902-0029-nohome0-capture.md
?? docs/MT7902-UPSTREAM-MERGE-PLAN-20261203.md
?? docs/context/CONTEXT12.md
?? docs/context/MAIN-CONTEXT.md
?? docs/findings/
?? docs/migrationdocs/
?? mt7902-patches/0030-mwx-validate-MT7902-Tahoe-beacon-LQM.patch
?? mt7902-patches/MT7902-0030-test.md
?? tests/mt7902/test-beacon-lqm.py
?? tests/mt7902/test-port-regressions.py
?? tools/mt7902-capture-0029-nohome0.sh
```

```text
* experiment/mt7902 f6f2e6b Add original context documents
  main              37aa87e [origin/main: behind 21] fix(driver,installer): resolve Wi-Fi power toggle failure & AuxKC conflict, add window resizing
  mt7902-enablement e9b5d71 [origin/mt7902-enablement] Restore pre-split project files
  packaging/mt7902  e987c1d Add installer packaging and host coverage
```
