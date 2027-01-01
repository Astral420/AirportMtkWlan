#!/usr/bin/env bash
# Runs the MT7902 host-side test suites (tests/mt7902/test-*.py) with the
# host's own clang++.  Each test compiles the real production function bodies
# against recording stubs and runs them; none of them needs a kernel, a card,
# or the kext build.
#
# Usage:
#   tools/mt7902-run-host-tests.sh --source SOURCE --out-root OUT_ROOT [--run-id ID]
#
# Every test gets a fresh output directory under OUT_ROOT/RUN_ID.  The source
# tree is only read, and nothing is ever deleted or overwritten.  A test whose
# script is not present in this checkout is reported as SKIP, not PASS.
#
# Exit status: 0 only if every present test passed and at least one ran.
set -euo pipefail

usage() {
	sed -n '2,/^set -euo/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//' >&2
	exit 2
}

source_dir=""
out_root=""
run_id=""
while [[ $# -gt 0 ]]; do
	case "$1" in
		--source) source_dir="${2:?--source needs a value}"; shift 2 ;;
		--out-root) out_root="${2:?--out-root needs a value}"; shift 2 ;;
		--run-id) run_id="${2:?--run-id needs a value}"; shift 2 ;;
		-h|--help) usage ;;
		*) echo "unknown argument: $1" >&2; usage ;;
	esac
done
[[ -n "$source_dir" && -n "$out_root" ]] || usage

fail() { echo "ERROR: $*" >&2; exit 1; }

command -v clang++ >/dev/null 2>&1 || fail "clang++ not found (install Xcode or the Command Line Tools)"
py=""
for candidate in "${PYTHON:-}" python3.13 python3.12 python3.11 python3; do
	[[ -n "$candidate" ]] || continue
	command -v "$candidate" >/dev/null 2>&1 || continue
	if "$candidate" -c 'import sys; sys.exit(0 if sys.version_info >= (3, 8) else 1)' 2>/dev/null; then
		py="$(command -v "$candidate")"
		break
	fi
done
[[ -n "$py" ]] || fail "Python 3.8 or newer is required (set PYTHON=/path/to/python3)"

source_dir="$(cd "$source_dir" && pwd -P)" || fail "source directory not found"
[[ -d "$source_dir/tests/mt7902" ]] || fail "tests/mt7902 not found in $source_dir"
mkdir -p "$out_root"
out_root="$(cd "$out_root" && pwd -P)"
case "$out_root/" in
	"$source_dir"/*) fail "--out-root must be outside the source tree ($source_dir)" ;;
esac
[[ -n "$run_id" ]] || run_id="host-tests-$(date -u +%Y%m%dT%H%M%SZ)"
[[ "$run_id" =~ ^[A-Za-z0-9._-]+$ ]] || fail "--run-id may contain only letters, digits, dot, underscore, dash"
run_dir="$out_root/$run_id"
mkdir "$run_dir" || fail "run directory already exists: $run_dir (a run is never reused or overwritten)"

{
	echo "run_id:   $run_id"
	echo "source:   $source_dir"
	echo "python:   $py ($("$py" --version 2>&1))"
	echo "clang++:  $(clang++ --version 2>&1 | head -1)"
	echo "host:     $(uname -srm)"
} | tee "$run_dir/env.txt"

# name | extra flags  (flags the tests document; an --expect-* flag asserts a
# deliberately preserved known state, it does not hide a failure)
tests=(
	"test-pci-match|--expect-mt7902"
	"test-firmware|"
	"test-dma-routing|"
	"test-mcu-envelope|"
	"test-mcu-transport-schedules|--expect-current-gaps"
	"test-syspm|"
	"test-wfsys-reset|"
	"test-init-hardware|"
	"test-iface-mac|"
	"test-link-publication|"
	"test-init-sequence|"
	"test-init-bytes|"
	"test-newstate|"
	"test-scan-lifecycle|"
	"test-wcl-deauth-rxdeaf|"
	"test-wcl-lqm-awdl|"
)

results=()
ran=0
overall=0
for entry in "${tests[@]}"; do
	name="${entry%%|*}"
	flags="${entry#*|}"
	script="$source_dir/tests/mt7902/$name.py"
	if [[ ! -f "$script" ]]; then
		results+=("$name SKIP (not present in this checkout)")
		continue
	fi
	ran=$((ran + 1))
	console="$run_dir/$name.log"
	set +e
	# shellcheck disable=SC2086
	"$py" -B "$script" --source "$source_dir" --output "$run_dir/$name" $flags >"$console" 2>&1
	code=$?
	set -e
	if [[ $code -eq 0 ]]; then
		results+=("$name PASS")
	else
		results+=("$name FAIL exit=$code (see $name.log)")
		overall=1
	fi
done
[[ $ran -gt 0 ]] || overall=1

{
	printf '%s\n' "${results[@]}"
	echo "RESULT: $([[ $overall -eq 0 ]] && echo PASS || echo FAIL) ($ran run)"
	echo "RUN_DIR: $run_dir"
} | tee "$run_dir/summary.txt"

exit "$overall"
