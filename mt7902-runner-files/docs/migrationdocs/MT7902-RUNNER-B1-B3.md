# MT7902 builds B1-B3 on the self-hosted macOS runner

Files: `.github/workflows/mt7902-b1-b3.yml`, `tools/mt7902-run-b1-b3.sh`, `tools/mt7902-run-host-tests.sh`. The workflow is a thin wrapper; the scripts hold the logic, so an MCP server or a person can run exactly the same thing without GitHub.

## What runs

| Build | Command (through `tools/mt7902-build-retained.py`) |
|---|---|
| B1 | `AirportMtkWlan`, tahoe, Release, wifi-only 1 |
| B2 | `AirportMtkWlan`, sequoia, Release, wifi-only 1 |
| B3 | `SimpleMtkWlan`, Release |
| B4 (optional, `--with-b4`) | `AirportMtkWlan`, tahoe, Release, wifi-only 0 |

`build-macos.sh` is never executed directly (the Phase 3 plan documents its fixed output path and `rm -rf`). The retained tool refuses an existing output directory, verifies the bundle, and records source receipts. Builds run one after another; a failure does not stop the later builds, so one run reports all of them, and the run exits non-zero if any failed. After the builds the script also checks that `git status` of the source is unchanged.

The host-test script runs the twelve `tests/mt7902/test-*.py` suites with the runner's own `clang++`. A suite that is not in the checkout is reported as `SKIP`, never `PASS`.

## Runner requirements

- macOS with Xcode or the Command Line Tools: `xcrun`, `clang++`, `plutil`, `git`.
- Python 3.11 or newer for the build tool (`hashlib.file_digest`); set `PYTHON=/path/to/python3.11` if `python3` is older. Host tests need Python 3.8+.
- GitHub runner labels `self-hosted`, `macOS`, `X64` (the defaults when you register an Intel Mac).
- Network access to fetch the `MacKernelSDK` submodule (`github.com/acidanthera/MacKernelSDK`) at checkout.
- Free disk: every run writes a new directory and nothing is pruned automatically.

## Where results go

`$MT7902_RUNS_ROOT` (a repository variable) or `~/mt7902-runs`, one directory per run: `gha-<run id>-<attempt>` for builds and `...-host` for host tests.

```
summary.txt        PASS/FAIL line per build and the final RESULT
env.txt            git HEAD, MacKernelSDK HEAD, Xcode/SDK/clang/python versions
B1/ B2/ B3/        fresh output per build (manifest.json, logs, source receipt, bundle)
B1.console.log ... full console output
source-status-*.txt  git status before (and after, only if it changed)
```

The workflow uploads manifests and logs as artifacts for 30 days. Built `.kext` bundles stay on the runner unless you tick `upload_kext` (they embed firmware).

## Running it

- GitHub: Actions, "MT7902 retained builds B1-B3", pick the branch (patches 0000-0011 applied and pushed by you), Run workflow.
- Directly on the runner: `bash tools/mt7902-run-b1-b3.sh --source /path/to/checkout --out-root ~/mt7902-runs` and `bash tools/mt7902-run-host-tests.sh --source /path/to/checkout --out-root ~/mt7902-runs`. For an MCP server, expose exactly these two commands with fixed arguments and a per-call `--run-id`; do not expose a general shell.

## Safety

- Manual trigger only. Never add `pull_request`, `pull_request_target` or comment triggers: a self-hosted runner executes whatever the ref contains.
- No install, `kextload`, signing, `sudo`, EFI, boot-argument or power operation is performed; those stay with you.
- No file is deleted or overwritten. A repeated run id is refused. The runner's checkout directory is cleaned by `actions/checkout`; build outputs live outside it for that reason.
- A passing build is not a hardware result. It shows the Phase 3 source compiles and links into a well-formed bundle, nothing more.
