# MT7902 migration planning and audit documents

This directory is the organized reading copy of migration planning and audit Markdown. The source documents remain in their original locations under `docs/` and `docs/findings/`; nothing was moved, removed, or rewritten there. Evidence files, JSON manifests, source snapshots, test fixtures, and captured artifacts also remain at their original paths, and links to them retain that provenance.

## Contents

- [Overall selective upstream implementation plan (2026-12-05)](MT7902-SELECTIVE-UPSTREAM-OVERALL-IMPLEMENTATION-PLAN-20261205-SOL61HIGH.md) — reviewed option 3 proposal with reconciled upstream source pin, guarded RX_PATH in the first comparable candidate, initial first-fault observations, scoped engineering gates and separate reliability policy. Records the new user-reported interface disappearance separately from earlier captures.
- [Selective plan review (2026-12-05)](audits/MT7902-SELECTIVE-PLAN-REVIEW-20261205-SOL61HIGH.md) — revisions, evidence, preserved original, validation and remaining decisions.
- [Upstream branch setup receipt (2026-12-05)](MT7902-UPSTREAM-BRANCH-SETUP-20261205.md) — Terra-owned fetch/local branch receipt; source implementation is not authorized.
- [Upstream integration proposal (2026-12-03)](MT7902-UPSTREAM-MERGE-PLAN-20261203.md) — proposed planning sequence and test interpretation. It is not approval to edit driver source or merge upstream.
- [Port regression test design](audits/reports/port-regressions/DESIGN.md) — coverage, limitations, and the author's run.
- [Independent port regression run](audits/reports/port-regressions/independent-report.md) — separate run report; overall exit 0, with both intentional mutation controls detected as expected.
- [Comprehensive audit report](audits/reports/comprehensive-audit-20261204/audit-report.md) — read-only audit summary and evidence identity.
- [Patch disposition](audits/reports/comprehensive-audit-20261204/patch-disposition.md) — numbered patch review and risks.
- [Test backlog](audits/reports/comprehensive-audit-20261204/test-backlog.md) — existing test inventory and proposed coverage.
- [Upstream equivalence](audits/reports/comprehensive-audit-20261204/upstream-equivalence.md) — comparison against the pinned upstream source.
- [First backlog implementation report](audits/test-backlog-implementation-20261204-hvhxir9y/README.md) — retained host harness and partial T01–T28 coverage.
- [Follow-on backlog report and coverage](audits/test-backlog-followon-etn5bo0y/README.md) — additional executable host seams, expected failures and remaining gaps; see its [coverage matrix](audits/test-backlog-followon-etn5bo0y/coverage-matrix.md).

## Status recorded in these documents

As of the December 4 reports, the independent host regression run passed its wrapper checks, while host stubs did not establish firmware, ring, PCI recovery, or hardware behavior. The documented 0030 hardware observation supported a joined interval of about ten minutes, but repeatable startup and recovery after total card failure remained unverified. The upstream integration proposal remains a proposal; no merge or additional driver change is authorized by these documents. Consult [the current handoff](/Volumes/Storage/DevShit/AirportMtkWlan-before-port-switch-20261205-151155/workspace/docs/context/CONTEXT12.md) for the project-wide next steps and user-controlled hardware actions.

The December 5 plan additionally records the user's latest report: `nohome=0` struggles to connect; after switching to `nohome=1`, en1 disappeared entirely. This chronology does not establish flag causation or supply reboot/power-drain details. The earlier captured 0030 interval remains valid evidence of one successful session, not repeatable enumeration or long-term survival. Neither setting is proven reliable; `mtk_skip` remains a historical experiment and is absent from the current reported configuration. The reviewed plan is documentation only and requires explicit approval before production edits. The first reference-comparable proposal preserves guarded RX_PATH1, while necessity and the eventual default remain unresolved. It includes bounded default-safe first-fault observations before hardware testing; richer diagnostics remain optional. The separate branch receipt resolves to the same audited c475fa0 SHA; any later tip requires delta reconciliation and a new frozen source identity. Branch setup is authorized, source port implementation is not.

## Organization and provenance

The plan stays at the top level. Audit reports are grouped by subject and date under `audits/reports/` to avoid filename collisions. The source Markdown and all non-Markdown evidence were preserved in place. The `upstream-tests/tests/*/README.md` files in the comprehensive audit are source test-fixture documentation, not migration-planning or audit reports, so they were not copied.
