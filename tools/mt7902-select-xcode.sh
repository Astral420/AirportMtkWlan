#!/usr/bin/env bash
# Picks an installed Xcode whose macOS SDK is 26 or newer (the AirportMtkWlan
# tahoe build, B1, needs __MAC_26_0) and prints exactly one line on stdout:
#
#   DEVELOPER_DIR=/Applications/Xcode_26.3.app/Contents/Developer
#
# so a workflow can append it to $GITHUB_ENV.  Diagnostics go to stderr.
#
# Usage:
#   tools/mt7902-select-xcode.sh [VERSION]
#
# VERSION is an exact Xcode version such as 26.3 (matches Xcode_26.3.app, the
# GitHub-hosted image naming).  Without it, the newest stable Xcode is used;
# beta and release-candidate bundles are ignored.  Set XCODE_SEARCH_DIR to look
# somewhere other than /Applications.
#
# Read-only: it changes no selection and needs no sudo (the build scripts
# follow DEVELOPER_DIR through xcrun).
set -euo pipefail

fail() { echo "ERROR: $*" >&2; exit 1; }

version="${1:-}"
search="${XCODE_SEARCH_DIR:-/Applications}"

list_installed() {
	local path
	for path in "$search"/Xcode*.app; do
		[[ -d "$path" ]] && echo "  ${path##*/}" >&2
	done
	return 0
}

app=""
if [[ -n "$version" ]]; then
	[[ "$version" =~ ^[0-9]+(\.[0-9]+)*$ ]] || fail "VERSION must look like 26.3, got: $version"
	app="$search/Xcode_${version}.app"
	if [[ ! -d "$app" ]]; then
		echo "Installed Xcode bundles:" >&2
		list_installed
		fail "Xcode $version is not installed at $app"
	fi
else
	candidates=()
	for path in "$search"/Xcode_*.app; do
		[[ -d "$path" ]] || continue
		case "${path##*/}" in
			*[Bb]eta*|*_[Rr][Cc]*|*[Rr]elease_[Cc]andidate*) continue ;;
		esac
		candidates+=("$path")
	done
	if [[ ${#candidates[@]} -gt 0 ]]; then
		app="$(printf '%s\n' "${candidates[@]}" | sort -V | tail -1)"
	fi
	if [[ -z "$app" ]]; then
		echo "Installed Xcode bundles:" >&2
		list_installed
		fail "no stable Xcode_*.app found in $search"
	fi
fi

developer_dir="$app/Contents/Developer"
[[ -d "$developer_dir" ]] || fail "$developer_dir does not exist"

sdk="$(DEVELOPER_DIR="$developer_dir" xcrun --sdk macosx --show-sdk-version 2>/dev/null)" ||
	fail "xcrun could not report the macOS SDK for $developer_dir"
major="${sdk%%.*}"
[[ "$major" =~ ^[0-9]+$ ]] || fail "unexpected SDK version: $sdk"
if (( major < 26 )); then
	fail "$(basename "$app") provides macOS SDK $sdk; the tahoe build (B1) needs SDK 26 or newer"
fi

echo "selected $(basename "$app") with macOS SDK $sdk" >&2
echo "DEVELOPER_DIR=$developer_dir"
