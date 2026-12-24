#!/usr/bin/env bash
# Runs the retained MT7902 Phase 3 builds on a macOS host:
#   B1  AirportMtkWlan, tahoe,   Release, wifi-only 1
#   B2  AirportMtkWlan, sequoia, Release, wifi-only 1
#   B3  SimpleMtkWlan,           Release
#   B4  AirportMtkWlan, tahoe,   Release, wifi-only 0   (only with --with-b4)
#
# Usage:
#   tools/mt7902-run-b1-b3.sh --source SOURCE --out-root OUT_ROOT [--run-id ID] [--with-b4]
#
# Every invocation creates ONE fresh run directory OUT_ROOT/RUN_ID and one fresh
# output directory per build inside it.  Nothing is ever deleted or overwritten:
# an existing run directory is refused.  The build itself is
# tools/mt7902-build-retained.py (it refuses an existing output and verifies the
# bundle).  build-macos.sh is NEVER executed directly: its fixed output path and
# rm -rf are documented hazards in the Phase 3 plan.
#
# This script does not install, load, sign, or copy a kext, does not use sudo,
# and does not touch boot arguments, EFI, or power state.
#
# Exit status: 0 only if every requested build passed.
set -euo pipefail

usage() {
	sed -n '2,/^set -euo/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//' >&2
	exit 2
}

source_dir=""
out_root=""
run_id=""
with_b4=0
while [[ $# -gt 0 ]]; do
	case "$1" in
		--source) source_dir="${2:?--source needs a value}"; shift 2 ;;
		--out-root) out_root="${2:?--out-root needs a value}"; shift 2 ;;
		--run-id) run_id="${2:?--run-id needs a value}"; shift 2 ;;
		--with-b4) with_b4=1; shift ;;
		-h|--help) usage ;;
		*) echo "unknown argument: $1" >&2; usage ;;
	esac
done
[[ -n "$source_dir" && -n "$out_root" ]] || usage

fail() { echo "ERROR: $*" >&2; exit 1; }

# ---- preflight (read-only) --------------------------------------------------
for tool in git xcrun plutil; do
	command -v "$tool" >/dev/null 2>&1 || fail "required tool not found: $tool (install Xcode or the Command Line Tools)"
done

# tools/mt7902_retained.py uses hashlib.file_digest, which needs Python 3.11+.
py=""
for candidate in "${PYTHON:-}" python3.13 python3.12 python3.11 python3; do
	[[ -n "$candidate" ]] || continue
	command -v "$candidate" >/dev/null 2>&1 || continue
	if "$candidate" -c 'import sys; sys.exit(0 if sys.version_info >= (3, 11) else 1)' 2>/dev/null; then
		py="$(command -v "$candidate")"
		break
	fi
done
[[ -n "$py" ]] || fail "Python 3.11 or newer is required (set PYTHON=/path/to/python3.11+)"

source_dir="$(cd "$source_dir" && pwd -P)" || fail "source directory not found"
git -C "$source_dir" rev-parse --git-dir >/dev/null 2>&1 || fail "$source_dir is not a git checkout"
[[ -f "$source_dir/tools/mt7902-build-retained.py" ]] || fail "tools/mt7902-build-retained.py missing in $source_dir"
[[ -e "$source_dir/MacKernelSDK/Library/x86_64/libkmod.a" ]] ||
	fail "MacKernelSDK is not initialised (git submodule update --init --recursive)"
git -C "$source_dir/MacKernelSDK" rev-parse HEAD >/dev/null 2>&1 ||
	fail "MacKernelSDK is not a git checkout (the retained receipt records its HEAD)"

mkdir -p "$out_root"
out_root="$(cd "$out_root" && pwd -P)"
case "$out_root/" in
	"$source_dir"/*) fail "--out-root must be outside the source tree ($source_dir)" ;;
esac

head_short="$(git -C "$source_dir" rev-parse --short HEAD)"
[[ -n "$run_id" ]] || run_id="$(date -u +%Y%m%dT%H%M%SZ)-$head_short"
[[ "$run_id" =~ ^[A-Za-z0-9._-]+$ ]] || fail "--run-id may contain only letters, digits, dot, underscore, dash"
run_dir="$out_root/$run_id"
mkdir "$run_dir" || fail "run directory already exists: $run_dir (a run is never reused or overwritten)"

status_before="$(git -C "$source_dir" status --porcelain=v1 --untracked-files=all)"

{
	echo "run_id:      $run_id"
	echo "started_utc: $(date -u +%Y-%m-%dT%H:%M:%SZ)"
	echo "source:      $source_dir"
	echo "git_head:    $(git -C "$source_dir" rev-parse HEAD)"
	echo "git_dirty:   $([[ -n "$status_before" ]] && echo yes || echo no)"
	echo "sdk_head:    $(git -C "$source_dir/MacKernelSDK" rev-parse HEAD)"
	echo "python:      $py ($("$py" --version 2>&1))"
	echo "host:        $(uname -srm)"
	echo "sw_vers:     $(sw_vers 2>/dev/null | tr '\n' ' ' || true)"
	echo "sdk:         $(xcrun --sdk macosx --show-sdk-version 2>&1 || true)"
	echo "clang++:     $(xcrun clang++ --version 2>&1 | head -1 || true)"
} > "$run_dir/env.txt"
printf '%s\n' "$status_before" > "$run_dir/source-status-before.txt"
cat "$run_dir/env.txt"

# ---- builds ---------------------------------------------------------------
results=()
overall=0

# build_one NAME -- <args for mt7902-build-retained.py after --source/--output/--config>
build_one() {
	local name="$1"; shift
	[[ "$1" == "--" ]] && shift
	local out="$run_dir/$name" console="$run_dir/$name.console.log" code=0
	echo "=== $name: $* ==="
	set +e
	"$py" -B "$source_dir/tools/mt7902-build-retained.py" \
		--source "$source_dir" --output "$out" --config Release "$@" 2>&1 | tee "$console"
	code=${PIPESTATUS[0]}
	set -e
	local detail=""
	if [[ $code -eq 0 && -f "$out/manifest.json" ]]; then
		detail="$("$py" - "$out/manifest.json" <<'PY'
import json, sys
m = json.load(open(sys.argv[1]))
print(f"status={m.get('status')} uuid={m.get('uuid')} head={m.get('source', {}).get('head', '')[:12]}")
PY
)"
		results+=("$name PASS $detail")
	else
		[[ $code -ne 0 ]] || code=1
		results+=("$name FAIL exit=$code (see $name.console.log and $name/*.log)")
		overall=1
	fi
}

build_one B1 -- --product AirportMtkWlan --airport-os tahoe --wifi-only 1
build_one B2 -- --product AirportMtkWlan --airport-os sequoia --wifi-only 1
build_one B3 -- --product SimpleMtkWlan
if [[ $with_b4 -eq 1 ]]; then
	build_one B4 -- --product AirportMtkWlan --airport-os tahoe --wifi-only 0
fi

# ---- the builds must not have modified the source ----------------------------
status_after="$(git -C "$source_dir" status --porcelain=v1 --untracked-files=all)"
if [[ "$status_after" != "$status_before" ]]; then
	results+=("SOURCE FAIL the working tree changed during the builds (see source-status-*.txt)")
	printf '%s\n' "$status_after" > "$run_dir/source-status-after.txt"
	overall=1
else
	results+=("SOURCE PASS working tree unchanged by the builds")
fi

{
	printf '%s\n' "${results[@]}"
	echo "RESULT: $([[ $overall -eq 0 ]] && echo PASS || echo FAIL)"
	echo "RUN_DIR: $run_dir"
} | tee "$run_dir/summary.txt"

exit "$overall"
