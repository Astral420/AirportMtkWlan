#!/usr/bin/env bash
# Safe, lossless OpenCore EFI installer for MT7902 Bluetooth kexts:
#   BT1: AirportMtkBtFw.kext      (com.arxusion.AirportMtkBtFw)
#   BT2: AirportMtkBtPatcher.kext (com.arxusion.AirportMtkBtPatcher)
#
# Key safety guarantees:
#   - Preview-only (dry-run) by default; writes NOTHING unless --apply is passed.
#   - Desktop-primary full backups: config.plist + any replaced BT1/BT2 .kext
#     bundles are archived and verified in ~/Desktop/mt7902-bt-efi-backups/<timestamp>/.
#   - Lightweight EFI backups: EFI/OC/_mt7902-bt-backups/<timestamp>/ stores ONLY
#     config.plist + BACKUP_INFO.txt so repeated installs do not fill ~200 MB
#     FAT32 EFI partitions.
#   - Pre-flight EFI free-space guard checks available space + reclaimable old
#     BT1/BT2 size vs. incoming BT1+BT2 size + 2048 KB safety margin before
#     modifying anything on EFI.
#   - Staging + verification (size/SHA-256 parity + plutil -lint) + automatic
#     rollback ensures EFI/OC/Kexts/ is never left half-written if copying fails.
#   - Never automatically deletes existing backups under EFI/OC/_mt7902-bt-backups/;
#     if EFI space is low and legacy .kext backups exist there, prints a safe
#     non-destructive mv command to offload them to Desktop.
#   - Never touches AirportMtkWlan.kext / SimpleMtkWlan.kext or existing Wi-Fi
#     boot-args (e.g., mtk_cc=PH).
#   - Edits config.plist using Python's plistlib (atomic write) and validates
#     with `plutil -lint`.
#   - Never calls bluetooth/build-bluetooth.sh; fresh builds use
#     tools/mt7902-build-bt-retained.py outside the repo.
#   - NEVER triggers a reboot or changes system power state.
#
# Examples:
#   # 1. Dry-run preview using a retained BT build run directory:
#   sudo ./tools/mt7902-bt-efi-install.sh --boot-efi --os tahoe --bt-dir ~/Desktop/mt7902-bt-builds/<run-id>
#
#   # 2. Apply to Boot EFI with explicit BT1/BT2 bundles:
#   sudo ./tools/mt7902-bt-efi-install.sh --boot-efi --os tahoe \
#       --bt1 /path/to/AirportMtkBtFw.kext --bt2 /path/to/AirportMtkBtPatcher.kext --apply
#
#   # 3. Build fresh BT1/BT2 via mt7902-build-bt-retained.py and install on Tahoe:
#   sudo ./tools/mt7902-bt-efi-install.sh --boot-efi --os tahoe --apply
#
#   # 4. Restore a previous Desktop backup:
#   sudo ./tools/mt7902-bt-efi-install.sh --boot-efi --restore ~/Desktop/mt7902-bt-efi-backups/<timestamp> --apply
#
#   # 5. Disable/remove BT kext entries (Gate W1 Wi-Fi-only rollback):
#   sudo ./tools/mt7902-bt-efi-install.sh --boot-efi --uninstall --remove-bt-nvram --apply

set -euo pipefail
umask 022

PATH="/usr/local/bin:/opt/homebrew/bin:/usr/bin:/bin:/usr/sbin:/sbin"
export PATH

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd -P)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd -P)"

BT1_NAME="AirportMtkBtFw.kext"
BT2_NAME="AirportMtkBtPatcher.kext"
BT1_EXEC_REL="Contents/MacOS/AirportMtkBtFw"
BT2_EXEC_REL="Contents/MacOS/AirportMtkBtPatcher"
BT1_BUNDLE_ID="com.arxusion.AirportMtkBtFw"
BT2_BUNDLE_ID="com.arxusion.AirportMtkBtPatcher"
EFI_BACKUP_SUBDIR="_mt7902-bt-backups"
DESKTOP_BACKUP_SUBDIR="mt7902-bt-efi-backups"

TARGET_OS="tahoe"          # tahoe | sequoia
BT1_PATH=""
BT2_PATH=""
BT_DIR=""
EFI_DISK=""
EFI_PATH=""
USE_BOOT_EFI=0
MOUNT_BOOT_EFI_ONLY=0
RESTORE_DIR=""
UNINSTALL=0
REMOVE_BT_NVRAM=0
APPLY=0
KEEP_MOUNTED=0
FIX_IOMAPPER=1
DISABLE_CONFLICTS=1
UPDATE_NVRAM_BT=1
ALLOW_MISSING_LILU=0

# Optional BT diagnostic boot-arg mutations
FLAG_NO_7902_SRS=0
FLAG_CLEAR_7902_SRS=0
FLAG_2M_PHY=0
FLAG_EXT_SCAN_DIAG=0
FLAG_FW_RESET_OFF=0
EXTRA_ARGS=""

usage() {
    cat <<'EOF'
Usage: sudo mt7902-bt-efi-install.sh [options]

Safely mounts your OpenCore EFI, validates MT7902 Bluetooth kexts BT1
(AirportMtkBtFw.kext) and BT2 (AirportMtkBtPatcher.kext), stores full backups
on Desktop and lightweight config.plist backups on EFI, checks EFI free space
before writing, installs both kexts with staging/rollback protection, and
updates config.plist.
Runs in DRY-RUN preview mode unless --apply is passed.

Target & Source Options:
  --os <tahoe|sequoia>             macOS target (default: tahoe)
  --bt1 <path/AirportMtkBtFw.kext> Path to BT1 (AirportMtkBtFw.kext)
  --bt2 <path/AirportMtkBtPatcher.kext>
                                   Path to BT2 (AirportMtkBtPatcher.kext)
  --bt-dir <dir>                   Auto-discover BT1/AirportMtkBtFw.kext and
                                   BT2/AirportMtkBtPatcher.kext (or directly in <dir>)
  --boot-efi                       Auto-detect and mount the booted OpenCore EFI partition
  --mount-boot-efi                 Mount the Boot EFI, leave it mounted, print its path, and exit
  --efi-disk <diskXsY>             EFI partition identifier (e.g. disk0s1). Auto-prompts if omitted.
  --efi-path <mountpoint>          Use an already-mounted EFI volume (e.g. /Volumes/EFI)
  --restore <backup_dir>           Restore config.plist & backed-up BT kexts from a backup directory
  --uninstall                      Remove AirportMtkBtPatcher.kext and AirportMtkBtFw.kext entries
                                   from config.plist after full backup (keeps Wi-Fi untouched)
  --remove-bt-nvram                With --uninstall, also strip Tahoe BT boot-args and BT NVRAM keys

Bluetooth Diagnostic & OpenCore Options:
  --no-7902-srs                    Add -mtkbtno7902srs boot-arg
  --clear-7902-srs                 Remove -mtkbtno7902srs boot-arg
  --2m-phy                         Add -mtkbt2mphy boot-arg
  --ext-scan-diag                  Add -mtkbtextscan boot-arg
  --fw-reset-off                   Add -mtkbtfwresetoff boot-arg
  --extra-args "<args>"            Append extra space-separated boot-args
  --no-nvram-bt                    Skip NVRAM BT boot-args and controller/dongle key updates
  --keep-conflicts                 Do not disable conflicting BT kext entries in config.plist
  --no-fix-iomapper                Do not set Kernel->Quirks->DisableIoMapper = true
  --allow-missing-lilu             Allow proceeding even if Lilu.kext is missing or disabled

Execution Options:
  --apply                          Actually write changes to EFI (without this, runs as dry-run preview)
  --keep-mounted                   Leave the EFI partition mounted when finished
  -h, --help                       Show this help message
EOF
}

while [ "$#" -gt 0 ]; do
    case "$1" in
        --os) TARGET_OS="${2:?--os requires tahoe|sequoia}"; shift 2 ;;
        --bt1) BT1_PATH="${2:?--bt1 requires a path}"; shift 2 ;;
        --bt2) BT2_PATH="${2:?--bt2 requires a path}"; shift 2 ;;
        --bt-dir) BT_DIR="${2:?--bt-dir requires a directory}"; shift 2 ;;
        --boot-efi) USE_BOOT_EFI=1; shift ;;
        --mount-boot-efi) USE_BOOT_EFI=1; MOUNT_BOOT_EFI_ONLY=1; KEEP_MOUNTED=1; shift ;;
        --efi-disk) EFI_DISK="${2:?--efi-disk requires diskXsY}"; shift 2 ;;
        --efi-path) EFI_PATH="${2:?--efi-path requires a directory}"; shift 2 ;;
        --restore) RESTORE_DIR="${2:?--restore requires a backup directory}"; shift 2 ;;
        --uninstall) UNINSTALL=1; shift ;;
        --remove-bt-nvram) REMOVE_BT_NVRAM=1; shift ;;
        --no-7902-srs) FLAG_NO_7902_SRS=1; shift ;;
        --clear-7902-srs) FLAG_CLEAR_7902_SRS=1; shift ;;
        --2m-phy) FLAG_2M_PHY=1; shift ;;
        --ext-scan-diag) FLAG_EXT_SCAN_DIAG=1; shift ;;
        --fw-reset-off) FLAG_FW_RESET_OFF=1; shift ;;
        --extra-args) EXTRA_ARGS="${2:?--extra-args requires a string}"; shift 2 ;;
        --no-nvram-bt) UPDATE_NVRAM_BT=0; shift ;;
        --keep-conflicts) DISABLE_CONFLICTS=0; shift ;;
        --no-fix-iomapper) FIX_IOMAPPER=0; shift ;;
        --allow-missing-lilu) ALLOW_MISSING_LILU=1; shift ;;
        --apply) APPLY=1; shift ;;
        --keep-mounted) KEEP_MOUNTED=1; shift ;;
        -h|--help) usage; exit 0 ;;
        *) echo "ERROR: unknown option: $1" >&2; usage >&2; exit 2 ;;
    esac
done

fail() { echo "ERROR: $*" >&2; exit 1; }

case "$TARGET_OS" in
    tahoe|sequoia) ;;
    *) fail "--os must be tahoe or sequoia (got: $TARGET_OS)" ;;
esac

if [ "$FLAG_NO_7902_SRS" -eq 1 ] && [ "$FLAG_CLEAR_7902_SRS" -eq 1 ]; then
    fail "--no-7902-srs and --clear-7902-srs are mutually exclusive"
fi

if [ -n "$RESTORE_DIR" ] && [ "$UNINSTALL" -eq 1 ]; then
    fail "--restore and --uninstall are mutually exclusive"
fi

# Resolve real user home even when invoked with sudo
resolve_user_home() {
    if [ "$(id -u)" -ne 0 ] && [ -n "${HOME:-}" ]; then
        printf '%s' "$HOME"
        return 0
    fi
    local u="" h=""
    if [ -n "${SUDO_USER:-}" ] && [ "${SUDO_USER}" != "root" ]; then
        u="$SUDO_USER"
    else
        u="$(stat -f %Su /dev/console 2>/dev/null || echo "${USER:-}")"
    fi
    if [ -n "$u" ] && [ "$u" != "root" ]; then
        h="$(dscl . -read "/Users/$u" NFSHomeDirectory 2>/dev/null | awk '{print $2; exit}')"
        [ -n "$h" ] || h="/Users/$u"
    else
        h="${HOME:-/tmp}"
    fi
    printf '%s' "$h"
}

USER_HOME="$(resolve_user_home)"
STAMP="$(date '+%Y%m%d-%H%M%S')"

# Find Python 3 (prefer 3.11+ from Homebrew/Framework/PATH, fall back to Apple /usr/bin/python3 3.9+)
PY=""
for cand in \
    "${PYTHON:-}" \
    /usr/local/bin/python3.14 /usr/local/bin/python3.13 /usr/local/bin/python3.12 /usr/local/bin/python3.11 /usr/local/bin/python3 \
    /opt/homebrew/bin/python3.14 /opt/homebrew/bin/python3.13 /opt/homebrew/bin/python3.12 /opt/homebrew/bin/python3.11 /opt/homebrew/bin/python3 \
    /Library/Frameworks/Python.framework/Versions/3.14/bin/python3 \
    /Library/Frameworks/Python.framework/Versions/3.13/bin/python3 \
    /Library/Frameworks/Python.framework/Versions/3.12/bin/python3 \
    /Library/Frameworks/Python.framework/Versions/3.11/bin/python3 \
    python3.13 python3.12 python3.11 python3 /usr/bin/python3; do
    [ -n "$cand" ] || continue
    command -v "$cand" >/dev/null 2>&1 || continue
    if "$cand" -c 'import sys, plistlib; sys.exit(0 if sys.version_info >= (3, 9) else 1)' 2>/dev/null; then
        PY="$(command -v "$cand")"
        break
    fi
done
[ -n "$PY" ] || fail "Python 3.9 or newer is required"

# Strip trailing slashes (except "/") so basename and cp -R behave consistently
strip_trailing_slash() {
    local p="$1"
    while [ "$p" != "/" ] && [ "${p%/}" != "$p" ]; do
        p="${p%/}"
    done
    printf '%s' "$p"
}
[ -z "$BT1_PATH" ] || BT1_PATH="$(strip_trailing_slash "$BT1_PATH")"
[ -z "$BT2_PATH" ] || BT2_PATH="$(strip_trailing_slash "$BT2_PATH")"
[ -z "$BT_DIR" ] || BT_DIR="$(strip_trailing_slash "$BT_DIR")"
[ -z "$EFI_PATH" ] || EFI_PATH="$(strip_trailing_slash "$EFI_PATH")"
[ -z "$RESTORE_DIR" ] || RESTORE_DIR="$(strip_trailing_slash "$RESTORE_DIR")"

# ---- Space, backup, verification, and rollback helpers ----------------------
EFI_SPACE_MARGIN_KB=2048

format_kb() {
    awk -v kb="$1" 'BEGIN { printf "%d KB (%.1f MB)", kb, kb / 1024.0 }'
}

dir_size_kb() {
    local target="$1"
    if [ ! -e "$target" ]; then
        printf '0'
        return 0
    fi
    local sz
    sz="$(du -sk "$target" 2>/dev/null | awk '{print $1; exit}')"
    case "$sz" in
        ''|*[!0-9]*) printf '0' ;;
        *) printf '%s' "$sz" ;;
    esac
}

get_efi_avail_kb() {
    local mount_path="$1"
    local val=""
    if [ -n "${MTK_EFI_AVAIL_KB_OVERRIDE:-}" ]; then
        val="$MTK_EFI_AVAIL_KB_OVERRIDE"
        case "$val" in
            ''|*[!0-9]*) fail "Invalid MTK_EFI_AVAIL_KB_OVERRIDE (expected non-negative integer KB): $val" ;;
        esac
        printf '%s' "$val"
        return 0
    fi
    val="$(df -Pk "$mount_path" 2>/dev/null | awk 'NR==2 {print $4; exit}')"
    case "$val" in
        ''|*[!0-9]*) fail "Could not determine available space on EFI path: $mount_path" ;;
    esac
    printf '%s' "$val"
}

resolve_unique_backup_stamp() {
    local prefix="$1"
    local base_stamp="$2"
    local oc_backups="$3"
    local desktop_root="$USER_HOME/Desktop/$DESKTOP_BACKUP_SUBDIR"
    local candidate="${prefix}${base_stamp}"
    local n=1
    while [ -e "$desktop_root/$candidate" ] || [ -e "$oc_backups/$candidate" ]; do
        candidate="${prefix}${base_stamp}-${n}"
        n=$((n + 1))
    done
    printf '%s' "$candidate"
}

chown_user_if_sudo() {
    local target="$1"
    if [ -n "${SUDO_USER:-}" ] && [ "${SUDO_USER}" != "root" ] && [ -e "$target" ]; then
        chown -R "$SUDO_USER" "$target" 2>/dev/null || true
    fi
}

write_efi_backup_info() {
    local efi_backup_dir="$1"
    local desktop_backup_dir="$2"
    local mode_label="$3"
    local archived_kexts="$4"
    {
        echo "MT7902 Bluetooth OpenCore EFI Backup Metadata"
        echo "Timestamp: $(basename "$efi_backup_dir")"
        echo "Mode: $mode_label"
        echo "EFI Path: $EFI_PATH"
        echo "Desktop Full Backup: $desktop_backup_dir"
        echo "Archived BT Kext Bundles (on Desktop): ${archived_kexts:-none}"
        echo "Note: Only config.plist and this file are stored on EFI to avoid filling small FAT32 EFI partitions."
    } > "$efi_backup_dir/BACKUP_INFO.txt"
}

# Copy incoming kext bundle. Allows a non-root test hook (MTK_EFI_COPY_BIN) for
# deterministic copy-failure/rollback testing; root/sudo runs always use /bin/cp.
copy_incoming_kext() {
    local src="$1"
    local dst="$2"
    local cp_bin="/bin/cp"
    if [ "$(id -u)" -ne 0 ] && [ -n "${MTK_EFI_COPY_BIN:-}" ]; then
        cp_bin="$MTK_EFI_COPY_BIN"
    fi
    "$cp_bin" -R "$src" "$dst"
}

# Verify a kext bundle exists, Info.plist lints, executable exists and is
# non-empty, and (when src_bundle is passed) all regular files and symlinks
# match source byte sizes and SHA-256 digests (ignoring FAT32 ._* / .DS_Store).
verify_kext_bundle() {
    local dst_bundle="$1"
    local src_bundle="${2:-}"
    local fallback_exec_rel="${3:-}"

    [ -d "$dst_bundle" ] || return 1
    [ -f "$dst_bundle/Contents/Info.plist" ] || return 1
    /usr/bin/plutil -lint "$dst_bundle/Contents/Info.plist" >/dev/null 2>&1 || return 1

    "$PY" - "$dst_bundle" "$src_bundle" "$fallback_exec_rel" <<'PYVERIFY'
import hashlib
import os
import plistlib
import sys
from pathlib import Path

dst_root = Path(sys.argv[1])
src_arg = sys.argv[2]
fallback_exec_rel = sys.argv[3]

def should_skip(name: str) -> bool:
    return name.startswith("._") or name == ".DS_Store"

def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        while True:
            chunk = f.read(65536)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()

try:
    with (dst_root / "Contents" / "Info.plist").open("rb") as f:
        info = plistlib.load(f)
except Exception as exc:
    print(f"ERROR: failed to parse Info.plist in {dst_root}: {exc}", file=sys.stderr)
    sys.exit(1)

exec_name = info.get("CFBundleExecutable")
if isinstance(exec_name, str) and exec_name:
    exec_path = dst_root / "Contents" / "MacOS" / exec_name
elif fallback_exec_rel:
    exec_path = dst_root / fallback_exec_rel
else:
    print(f"ERROR: CFBundleExecutable missing in {dst_root}/Contents/Info.plist", file=sys.stderr)
    sys.exit(1)

if not exec_path.is_file() or exec_path.stat().st_size <= 0:
    print(f"ERROR: executable missing or empty: {exec_path}", file=sys.stderr)
    sys.exit(1)

if src_arg:
    src_root = Path(src_arg)
    if not src_root.is_dir():
        print(f"ERROR: source bundle missing: {src_root}", file=sys.stderr)
        sys.exit(1)
    for dirpath, dirnames, filenames in os.walk(src_root, followlinks=False):
        dirnames[:] = [d for d in dirnames if not should_skip(d)]
        rel_dir = Path(dirpath).relative_to(src_root)
        for d in list(dirnames):
            sp = Path(dirpath) / d
            if sp.is_symlink():
                dp = dst_root / rel_dir / d
                if not dp.is_symlink() or os.readlink(dp) != os.readlink(sp):
                    print(f"ERROR: symlink dir mismatch: {rel_dir / d}", file=sys.stderr)
                    sys.exit(1)
                dirnames.remove(d)
        for name in filenames:
            if should_skip(name):
                continue
            sp = Path(dirpath) / name
            rel = rel_dir / name
            dp = dst_root / rel
            if sp.is_symlink():
                if not dp.is_symlink() or os.readlink(dp) != os.readlink(sp):
                    print(f"ERROR: symlink mismatch: {rel}", file=sys.stderr)
                    sys.exit(1)
            else:
                if not dp.is_file():
                    print(f"ERROR: missing copied file: {rel}", file=sys.stderr)
                    sys.exit(1)
                if dp.stat().st_size != sp.stat().st_size:
                    print(
                        f"ERROR: size mismatch for {rel}: expected {sp.stat().st_size}, got {dp.stat().st_size}",
                        file=sys.stderr,
                    )
                    sys.exit(1)
                if sha256_file(dp) != sha256_file(sp):
                    print(f"ERROR: checksum mismatch for {rel}", file=sys.stderr)
                    sys.exit(1)
PYVERIFY
}

report_legacy_efi_backups() {
    local oc_dir="$1"
    local backups_dir="$oc_dir/$EFI_BACKUP_SUBDIR"
    [ -d "$backups_dir" ] || return 0

    local offload_dir="$USER_HOME/Desktop/$DESKTOP_BACKUP_SUBDIR/offloaded-from-efi-$STAMP"
    "$PY" - "$backups_dir" "$offload_dir" <<'PYLEGACY'
import os
import subprocess
import sys
from pathlib import Path

backups_dir = Path(sys.argv[1])
offload_dir = Path(sys.argv[2])

found = []
for root, dirs, _files in os.walk(backups_dir, followlinks=False):
    kext_dirs = sorted(d for d in dirs if d.endswith(".kext"))
    for kd in kext_dirs:
        p = Path(root) / kd
        if p.is_dir():
            found.append(p)
    dirs[:] = [d for d in dirs if not d.endswith(".kext")]

if not found:
    sys.exit(0)

total_kb = 0
items = []
for p in found:
    try:
        out = subprocess.check_output(["du", "-sk", str(p)], text=True).strip()
        kb = int(out.split()[0])
    except Exception:
        kb = 0
    total_kb += kb
    items.append((p, kb))

print(f"Legacy .kext backup(s) found inside {backups_dir}: {len(items)} bundle(s), ~{total_kb} KB ({total_kb / 1024.0:.1f} MB)")
for p, kb in items:
    rel = p.relative_to(backups_dir)
    print(f"  - {rel} ({kb} KB / {kb / 1024.0:.1f} MB)")
print("To free that EFI space WITHOUT deleting any backups, run:")
print(
    f'  mkdir -p "{offload_dir}" && '
    f'for d in "{backups_dir}"/*; do [ -d "$d" ] || continue; '
    f'for k in "$d"/*.kext; do [ -d "$k" ] || continue; '
    f'b="$(basename "$d")"; mkdir -p "{offload_dir}/$b" && mv "$k" "{offload_dir}/$b/"; done; done'
)
PYLEGACY
}

check_efi_space() {
    local efi_path="$1"
    local incoming_kb="$2"
    local reclaim_kb="$3"
    local reclaim_label="$4"
    local oc_dir="$5"
    local apply_mode="$6"

    local avail_kb effective_kb required_kb headroom_kb short_kb
    avail_kb="$(get_efi_avail_kb "$efi_path")"
    effective_kb=$((avail_kb + reclaim_kb))
    required_kb=$((incoming_kb + EFI_SPACE_MARGIN_KB))

    echo "EFI Space:"
    echo "  Available:       $(format_kb "$avail_kb")${MTK_EFI_AVAIL_KB_OVERRIDE:+ [override]}"
    echo "  Incoming kexts:  $(format_kb "$incoming_kb")"
    if [ "$reclaim_kb" -gt 0 ]; then
        echo "  Reclaimable:     $(format_kb "$reclaim_kb") [$reclaim_label]"
    else
        echo "  Reclaimable:     0 KB (0.0 MB) [no existing bundle replaced]"
    fi
    echo "  Safety margin:   $(format_kb "$EFI_SPACE_MARGIN_KB") [FAT32 clusters + config.plist]"
    echo "  Effective free:  $(format_kb "$effective_kb") (after moving replaced kexts off EFI)"

    if [ "$effective_kb" -ge "$required_kb" ]; then
        headroom_kb=$((effective_kb - required_kb))
        echo "  Required:        $(format_kb "$required_kb") -> OK ($(format_kb "$headroom_kb") headroom)"
        if [ "$avail_kb" -lt "$required_kb" ]; then
            echo "  Note: Free space alone is below required; install relies on reclaiming $(format_kb "$reclaim_kb") from $reclaim_label."
        fi
        return 0
    fi

    short_kb=$((required_kb - effective_kb))
    echo "  Required:        $(format_kb "$required_kb") -> INSUFFICIENT (short by $(format_kb "$short_kb"))"
    echo ""
    report_legacy_efi_backups "$oc_dir"
    if [ "$apply_mode" -eq 1 ]; then
        echo ""
        echo "ERROR: Insufficient free space on EFI ($efi_path). Refusing to modify EFI." >&2
        return 1
    else
        echo ""
        echo "WARNING: Insufficient free space on EFI ($efi_path); --apply would refuse before modifying anything."
        return 0
    fi
}

LAST_ARCHIVED_OLD_KEXT=0
install_kext_with_rollback() {
    local src_kext="$1"
    local dest_kext="$2"
    local desktop_backup_kext="$3"
    local fallback_exec_rel="${4:-}"
    local kbase staging_kext=""

    LAST_ARCHIVED_OLD_KEXT=0
    kbase="$(basename "$dest_kext")"
    staging_kext="$(dirname "$dest_kext")/.${kbase}.staging-$STAMP"

    if [ -e "$staging_kext" ]; then
        echo "ERROR: Staging path already exists: $staging_kext" >&2
        return 1
    fi

    # 1. Back up and verify any existing kext onto Desktop FIRST (before removing EFI copy)
    if [ -e "$dest_kext" ]; then
        if [ -e "$desktop_backup_kext" ]; then
            echo "ERROR: Desktop backup path already exists: $desktop_backup_kext" >&2
            return 1
        fi
        if ! /bin/cp -R "$dest_kext" "$desktop_backup_kext"; then
            echo "ERROR: Failed to back up existing $kbase to Desktop ($desktop_backup_kext); EFI left untouched." >&2
            [ ! -e "$desktop_backup_kext" ] || rm -rf "$desktop_backup_kext"
            return 1
        fi
        if ! verify_kext_bundle "$desktop_backup_kext" "$dest_kext" "$fallback_exec_rel"; then
            echo "ERROR: Desktop backup verification failed for $kbase; EFI left untouched." >&2
            rm -rf "$desktop_backup_kext"
            return 1
        fi
        LAST_ARCHIVED_OLD_KEXT=1
        echo "Archived & verified previous $kbase -> $desktop_backup_kext"
        rm -rf "$dest_kext"
    fi

    # 2. Copy incoming kext to staging path, verify, and atomically move into place
    local copy_ok=1
    if ! copy_incoming_kext "$src_kext" "$staging_kext"; then
        echo "ERROR: Failed to copy incoming $kbase to staging path ($staging_kext)." >&2
        copy_ok=0
    elif ! verify_kext_bundle "$staging_kext" "$src_kext" "$fallback_exec_rel"; then
        echo "ERROR: Verification failed for staged $kbase ($staging_kext)." >&2
        copy_ok=0
    elif ! mv "$staging_kext" "$dest_kext"; then
        echo "ERROR: Failed to move verified $kbase into place ($dest_kext)." >&2
        copy_ok=0
    fi

    if [ "$copy_ok" -eq 1 ]; then
        return 0
    fi

    # 3. Rollback on any copy/verify/rename failure
    echo "Rolling back $kbase to previous state..." >&2
    [ ! -e "$staging_kext" ] || rm -rf "$staging_kext"
    [ ! -e "$dest_kext" ] || rm -rf "$dest_kext"

    if [ "$LAST_ARCHIVED_OLD_KEXT" -eq 1 ]; then
        if /bin/cp -R "$desktop_backup_kext" "$dest_kext" && verify_kext_bundle "$dest_kext" "$desktop_backup_kext" "$fallback_exec_rel"; then
            echo "Rollback OK: restored previous $kbase from $desktop_backup_kext" >&2
        else
            echo "ERROR: Automatic rollback of $kbase failed! Intact backup remains at: $desktop_backup_kext" >&2
        fi
    else
        echo "Rollback OK: removed partial $kbase (no previous bundle existed)." >&2
    fi
    return 1
}

# Validate a BT bundle before touching EFI and print its UUID
LAST_BUNDLE_UUID=""
validate_bt_bundle() {
    local label="$1"
    local bundle="$2"
    local expected_id="$3"
    local exec_rel="$4"
    local check_kind="$5" # bt1 | bt2

    [ -d "$bundle" ] || fail "$label kext bundle not found: $bundle"
    [ -f "$bundle/Contents/Info.plist" ] || fail "Invalid $label bundle (missing Contents/Info.plist): $bundle"
    /usr/bin/plutil -lint "$bundle/Contents/Info.plist" >/dev/null || fail "$label Info.plist failed plutil -lint: $bundle/Contents/Info.plist"

    local exec_path="$bundle/$exec_rel"
    [ -f "$exec_path" ] && [ -s "$exec_path" ] || fail "$label executable missing or empty: $exec_path"

    "$PY" - "$label" "$bundle/Contents/Info.plist" "$expected_id" "$check_kind" <<'PYVAL'
import plistlib
import sys
from pathlib import Path

label, plist_path, expected_id, check_kind = sys.argv[1:]
with Path(plist_path).open("rb") as f:
    info = plistlib.load(f)

actual_id = info.get("CFBundleIdentifier")
if actual_id != expected_id:
    print(
        f"ERROR: {label} CFBundleIdentifier mismatch: expected {expected_id!r}, got {actual_id!r}",
        file=sys.stderr,
    )
    sys.exit(1)

if check_kind == "bt1":
    personalities = info.get("IOKitPersonalities") or {}
    mt7902 = personalities.get("AirportMtkBtFw_MT7902_13d3_3596")
    if not isinstance(mt7902, dict):
        print(
            f"ERROR: {label} Info.plist missing required personality AirportMtkBtFw_MT7902_13d3_3596",
            file=sys.stderr,
        )
        sys.exit(1)
    vid = mt7902.get("idVendor")
    pid = mt7902.get("idProduct")
    if vid != 5075 or pid != 13718:
        print(
            f"ERROR: {label} AirportMtkBtFw_MT7902_13d3_3596 VID:PID mismatch: expected 5075:13718, got {vid}:{pid}",
            file=sys.stderr,
        )
        sys.exit(1)
elif check_kind == "bt2":
    libs = info.get("OSBundleLibraries") or {}
    if "as.vit9696.Lilu" not in libs:
        print(
            f"ERROR: {label} Info.plist missing required as.vit9696.Lilu dependency in OSBundleLibraries",
            file=sys.stderr,
        )
        sys.exit(1)
PYVAL

    local otool_bin="/usr/bin/otool"
    command -v otool >/dev/null 2>&1 && otool_bin="$(command -v otool)"
    local mach_hdr=""
    mach_hdr="$("$otool_bin" -hv "$exec_path" 2>/dev/null || true)"
    if ! printf '%s\n' "$mach_hdr" | grep -q "X86_64" || ! printf '%s\n' "$mach_hdr" | grep -q "KEXTBUNDLE"; then
        fail "$label executable is not an x86_64 KEXTBUNDLE Mach-O: $exec_path"
    fi

    local dd_bin="/usr/bin/dwarfdump"
    command -v dwarfdump >/dev/null 2>&1 && dd_bin="$(command -v dwarfdump)"
    LAST_BUNDLE_UUID="$("$dd_bin" --uuid "$exec_path" 2>/dev/null | head -n 1 || true)"
}

# ---- Step 1: Detect, select, or mount EFI partition -------------------------
MOUNTED_BY_US=0

cleanup_mount() {
    if [ "$MOUNTED_BY_US" -eq 1 ] && [ "$KEEP_MOUNTED" -eq 0 ] && [ -n "$EFI_DISK" ]; then
        echo "Unmounting EFI ($EFI_DISK)..."
        /usr/sbin/diskutil unmount "$EFI_DISK" >/dev/null 2>&1 || true
    fi
}
trap 'cleanup_mount' EXIT

detect_boot_efi_disk() {
    local oc_boot_path="" boot_uuid="" d="" p_uuid=""
    oc_boot_path="$(/usr/sbin/nvram 4D1FDA02-38C7-4A6A-9CC6-4BCCA8B30102:boot-path 2>/dev/null || true)"
    if [ -z "$oc_boot_path" ]; then
        oc_boot_path="$(/usr/sbin/ioreg -p IODeviceTree -n options -l -w0 2>/dev/null | grep -i 'boot-path' | head -n 1 || true)"
    fi
    if [ -n "$oc_boot_path" ]; then
        boot_uuid="$(printf '%s\n' "$oc_boot_path" | grep -oiE '[0-9A-Fa-f]{8}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{12}' | head -n 1 | tr '[:lower:]' '[:upper:]' || true)"
    fi

    if [ -n "$boot_uuid" ]; then
        for d in $(/usr/sbin/diskutil list 2>/dev/null | awk '/EFI/ && /disk[0-9]+s[0-9]+/ { print $NF }'); do
            p_uuid="$(/usr/sbin/diskutil info "$d" 2>/dev/null | awk -F':[[:space:]]*' '/Disk \/ Partition UUID:/ { print toupper($2); exit }')"
            if [ "$p_uuid" = "$boot_uuid" ]; then
                printf '%s' "$d"
                return 0
            fi
        done
    fi

    local root_info store whole efi_part
    root_info="$(/usr/sbin/diskutil info / 2>/dev/null || true)"
    store="$(printf '%s\n' "$root_info" | awk -F':[[:space:]]*' '/APFS Physical Store:/ { print $2; exit }')"
    if [ -n "$store" ]; then
        whole="$(/usr/sbin/diskutil info "$store" 2>/dev/null | awk -F':[[:space:]]*' '/Part of Whole:/ { print $2; exit }')"
    else
        whole="$(printf '%s\n' "$root_info" | awk -F':[[:space:]]*' '/Part of Whole:/ { print $2; exit }')"
    fi
    if [ -n "$whole" ]; then
        efi_part="$(/usr/sbin/diskutil list "$whole" 2>/dev/null | awk '/EFI/ && /disk[0-9]+s[0-9]+/ { print $NF; exit }')"
        if [ -n "$efi_part" ]; then
            printf '%s' "$efi_part"
            return 0
        fi
    fi
    return 1
}

select_efi_disk() {
    echo "=== Available EFI System Partitions ==="
    local efi_list boot_efi
    efi_list="$(/usr/sbin/diskutil list | awk '/EFI/ && /disk[0-9]+s[0-9]+/ { print $0 }')"
    [ -n "$efi_list" ] || fail "No EFI partitions found via diskutil list. Pass --efi-path <dir> if mounted elsewhere."
    boot_efi="$(detect_boot_efi_disk || true)"

    printf '%s\n' "$efi_list" | while IFS= read -r line; do
        local dev
        dev="$(printf '%s\n' "$line" | awk '{print $NF}')"
        if [ -n "$boot_efi" ] && [ "$dev" = "$boot_efi" ]; then
            printf '%s   <-- [BOOT EFI]\n' "$line"
        else
            printf '%s\n' "$line"
        fi
    done
    echo ""

    local disks count
    disks="$(printf '%s\n' "$efi_list" | awk '{print $NF}')"
    count="$(printf '%s\n' "$disks" | wc -l | tr -d ' ')"

    if [ "$count" -eq 1 ]; then
        EFI_DISK="$(printf '%s\n' "$disks" | head -n 1)"
        echo "Auto-selected sole EFI partition: $EFI_DISK"
    elif [ -n "$boot_efi" ]; then
        printf 'Enter EFI disk identifier (or press Enter for Boot EFI [%s]): ' "$boot_efi"
        read -r EFI_DISK
        [ -n "$EFI_DISK" ] || EFI_DISK="$boot_efi"
    else
        printf 'Enter the EFI disk identifier to use (e.g. disk0s1): '
        read -r EFI_DISK
        [ -n "$EFI_DISK" ] || fail "No EFI disk selected"
    fi
}

if [ -z "$EFI_PATH" ]; then
    if [ "$USE_BOOT_EFI" -eq 1 ] && [ -z "$EFI_DISK" ]; then
        EFI_DISK="$(detect_boot_efi_disk || true)"
        [ -n "$EFI_DISK" ] || fail "Could not auto-detect Boot EFI partition. Re-run without --boot-efi to choose from diskutil list, or pass --efi-disk <diskXsY>."
        echo "Detected Boot EFI partition: $EFI_DISK"
    elif [ -z "$EFI_DISK" ]; then
        select_efi_disk
    fi
    EFI_PATH="$(/usr/sbin/diskutil info "$EFI_DISK" 2>/dev/null | awk -F':[[:space:]]*' '/Mount Point:/ { print $2; exit }')"
    if [ -z "$EFI_PATH" ]; then
        if [ "$(id -u)" -ne 0 ]; then
            fail "Mounting $EFI_DISK requires root privileges. Re-run with sudo, or mount your EFI first and pass --efi-path /Volumes/EFI"
        fi
        echo "Mounting $EFI_DISK..."
        /usr/sbin/diskutil mount "$EFI_DISK" >/dev/null
        MOUNTED_BY_US=1
        EFI_PATH="$(/usr/sbin/diskutil info "$EFI_DISK" 2>/dev/null | awk -F':[[:space:]]*' '/Mount Point:/ { print $2; exit }')"
    fi
fi

[ -n "$EFI_PATH" ] && [ -d "$EFI_PATH" ] || fail "Could not resolve mounted EFI path"

if [ "$MOUNT_BOOT_EFI_ONLY" -eq 1 ]; then
    echo "Boot EFI mounted and left mounted:"
    echo "  Disk:        ${EFI_DISK:-pre-mounted}"
    echo "  Mount Point: $EFI_PATH"
    if [ -f "$EFI_PATH/EFI/OC/config.plist" ]; then
        echo "  OpenCore:    $EFI_PATH/EFI/OC/config.plist (found)"
    else
        echo "  OpenCore:    $EFI_PATH/EFI/OC/config.plist (NOT found on this partition)"
    fi
    echo "Unmount later with: diskutil unmount ${EFI_DISK:-$EFI_PATH}"
    exit 0
fi

OC_DIR="$EFI_PATH/EFI/OC"
CONFIG_PLIST="$OC_DIR/config.plist"
KEXTS_DIR="$OC_DIR/Kexts"

[ -d "$OC_DIR" ] || fail "OpenCore directory not found at $OC_DIR"
[ -f "$CONFIG_PLIST" ] || fail "OpenCore config.plist not found at $CONFIG_PLIST"
[ -d "$KEXTS_DIR" ] || fail "OpenCore Kexts directory not found at $KEXTS_DIR"

/usr/bin/plutil -lint "$CONFIG_PLIST" >/dev/null || fail "Existing $CONFIG_PLIST failed plutil -lint! Fix it before continuing."

# ---- Restore Mode -----------------------------------------------------------
if [ -n "$RESTORE_DIR" ]; then
    [ -d "$RESTORE_DIR" ] || fail "Restore directory not found: $RESTORE_DIR"
    [ -f "$RESTORE_DIR/config.plist" ] || fail "Backup config.plist missing in $RESTORE_DIR"
    /usr/bin/plutil -lint "$RESTORE_DIR/config.plist" >/dev/null || fail "Backup config.plist failed plutil -lint"

    RESTORE_STAMP="$(resolve_unique_backup_stamp "pre-restore-" "$STAMP" "$OC_DIR/$EFI_BACKUP_SUBDIR")"
    PRE_BACKUP_DESKTOP="$USER_HOME/Desktop/$DESKTOP_BACKUP_SUBDIR/$RESTORE_STAMP"
    PRE_BACKUP_EFI="$OC_DIR/$EFI_BACKUP_SUBDIR/$RESTORE_STAMP"

    RESTORE_INCOMING_KB=0
    RESTORE_RECLAIM_KB=0
    RESTORE_KEXT_NAMES=""
    for k in "$RESTORE_DIR"/*.kext; do
        [ -d "$k" ] || continue
        kbase="$(basename "$k")"
        k_in_kb="$(dir_size_kb "$k")"
        RESTORE_INCOMING_KB=$((RESTORE_INCOMING_KB + k_in_kb))
        if [ -e "$KEXTS_DIR/$kbase" ]; then
            k_old_kb="$(dir_size_kb "$KEXTS_DIR/$kbase")"
            RESTORE_RECLAIM_KB=$((RESTORE_RECLAIM_KB + k_old_kb))
        fi
        RESTORE_KEXT_NAMES="${RESTORE_KEXT_NAMES:+$RESTORE_KEXT_NAMES, }$kbase"
    done

    echo "======================================================================"
    echo "MT7902 Bluetooth OpenCore EFI Restore ($([ "$APPLY" -eq 1 ] && echo APPLY || echo DRY-RUN))"
    echo "======================================================================"
    echo "EFI Path:         $EFI_PATH"
    echo "Restore From:     $RESTORE_DIR"
    echo "Kexts to Restore: ${RESTORE_KEXT_NAMES:-none (config.plist only / pre-BT state)}"
    echo "Desktop Backup:   $PRE_BACKUP_DESKTOP"
    echo "EFI Backup:       $PRE_BACKUP_EFI (config.plist + metadata only)"
    echo "======================================================================"
    echo ""

    if ! check_efi_space "$EFI_PATH" "$RESTORE_INCOMING_KB" "$RESTORE_RECLAIM_KB" "existing ${RESTORE_KEXT_NAMES:-kexts}" "$OC_DIR" "$APPLY"; then
        exit 1
    fi
    echo ""

    if [ "$APPLY" -eq 0 ]; then
        echo "[DRY-RUN] Would back up current config.plist + replaced BT kext(s) to $PRE_BACKUP_DESKTOP"
        echo "[DRY-RUN] Would back up current config.plist + BACKUP_INFO.txt to $PRE_BACKUP_EFI (no .kext copies on EFI)"
        echo "[DRY-RUN] Would restore config.plist and any backed-up .kext bundles from $RESTORE_DIR"
        echo "Re-run with --apply to execute restore."
        exit 0
    fi

    mkdir -p "$PRE_BACKUP_DESKTOP"
    cp -p "$CONFIG_PLIST" "$PRE_BACKUP_DESKTOP/config.plist"

    RESTORED_KEXTS=""
    ARCHIVED_KEXTS=""
    RESTORE_FAILED=0
    RESTORED_LIST=()
    for k in "$RESTORE_DIR"/*.kext; do
        [ -d "$k" ] || continue
        kbase="$(basename "$k")"
        if ! install_kext_with_rollback "$k" "$KEXTS_DIR/$kbase" "$PRE_BACKUP_DESKTOP/$kbase" ""; then
            RESTORE_FAILED=1
            break
        fi
        RESTORED_LIST[${#RESTORED_LIST[@]}]="$kbase"
        RESTORED_KEXTS="${RESTORED_KEXTS:+$RESTORED_KEXTS, }$kbase"
        if [ "$LAST_ARCHIVED_OLD_KEXT" -eq 1 ]; then
            ARCHIVED_KEXTS="${ARCHIVED_KEXTS:+$ARCHIVED_KEXTS, }$kbase"
        fi
        echo "Restored kext: $KEXTS_DIR/$kbase"
    done

    if [ "$RESTORE_FAILED" -eq 1 ]; then
        if [ "${#RESTORED_LIST[@]}" -gt 0 ]; then
            for prev_kbase in "${RESTORED_LIST[@]}"; do
                [ ! -e "$KEXTS_DIR/$prev_kbase" ] || rm -rf "$KEXTS_DIR/$prev_kbase"
                if [ -e "$PRE_BACKUP_DESKTOP/$prev_kbase" ]; then
                    /bin/cp -R "$PRE_BACKUP_DESKTOP/$prev_kbase" "$KEXTS_DIR/$prev_kbase" || true
                    echo "Rolled back previously restored kext: $prev_kbase" >&2
                fi
            done
        fi
        chown_user_if_sudo "$PRE_BACKUP_DESKTOP"
        fail "Restore failed; previous state preserved in $PRE_BACKUP_DESKTOP"
    fi

    mkdir -p "$PRE_BACKUP_EFI"
    cp -p "$CONFIG_PLIST" "$PRE_BACKUP_EFI/config.plist"
    write_efi_backup_info "$PRE_BACKUP_EFI" "$PRE_BACKUP_DESKTOP" "restore (from $RESTORE_DIR)" "$ARCHIVED_KEXTS"

    if ! cp -p "$RESTORE_DIR/config.plist" "$CONFIG_PLIST" || ! /usr/bin/plutil -lint "$CONFIG_PLIST" >/dev/null; then
        echo "ERROR: Restored config.plist failed! Rolling back config.plist and kexts..." >&2
        cp -p "$PRE_BACKUP_DESKTOP/config.plist" "$CONFIG_PLIST" || true
        if [ "${#RESTORED_LIST[@]}" -gt 0 ]; then
            for prev_kbase in "${RESTORED_LIST[@]}"; do
                [ ! -e "$KEXTS_DIR/$prev_kbase" ] || rm -rf "$KEXTS_DIR/$prev_kbase"
                if [ -e "$PRE_BACKUP_DESKTOP/$prev_kbase" ]; then
                    /bin/cp -R "$PRE_BACKUP_DESKTOP/$prev_kbase" "$KEXTS_DIR/$prev_kbase" || true
                fi
            done
        fi
        chown_user_if_sudo "$PRE_BACKUP_DESKTOP"
        exit 1
    fi

    chown_user_if_sudo "$PRE_BACKUP_DESKTOP"
    echo "Restore complete!"
    echo "  Restored kexts:  ${RESTORED_KEXTS:-none (config.plist only)}"
    echo "  Desktop Backup:  $PRE_BACKUP_DESKTOP"
    echo "  EFI Backup:      $PRE_BACKUP_EFI (config.plist + metadata only)"
    exit 0
fi

# ---- Uninstall Mode (Gate W1 Wi-Fi-only rollback) ---------------------------
if [ "$UNINSTALL" -eq 1 ]; then
    UNINSTALL_STAMP="$(resolve_unique_backup_stamp "pre-uninstall-" "$STAMP" "$OC_DIR/$EFI_BACKUP_SUBDIR")"
    UNINST_BACKUP_DESKTOP="$USER_HOME/Desktop/$DESKTOP_BACKUP_SUBDIR/$UNINSTALL_STAMP"
    UNINST_BACKUP_EFI="$OC_DIR/$EFI_BACKUP_SUBDIR/$UNINSTALL_STAMP"

    echo "======================================================================"
    echo "MT7902 Bluetooth OpenCore EFI Uninstall ($([ "$APPLY" -eq 1 ] && echo APPLY || echo DRY-RUN PREVIEW))"
    echo "======================================================================"
    echo "EFI Path:        $EFI_PATH (${EFI_DISK:-pre-mounted})"
    echo "Config Plist:    $CONFIG_PLIST"
    echo "Remove BT NVRAM: $([ "$REMOVE_BT_NVRAM" -eq 1 ] && echo YES || echo NO)"
    if [ "$APPLY" -eq 1 ]; then
        echo "EFI Backup:      $UNINST_BACKUP_EFI (config.plist + metadata only)"
        echo "Desktop Backup:  $UNINST_BACKUP_DESKTOP (full backup)"
    fi
    echo "======================================================================"
    echo ""

    UNINST_ARCHIVED=""
    if [ "$APPLY" -eq 1 ]; then
        mkdir -p "$UNINST_BACKUP_DESKTOP"
        cp -p "$CONFIG_PLIST" "$UNINST_BACKUP_DESKTOP/config.plist"
        for bname in "$BT1_NAME" "$BT2_NAME"; do
            if [ -d "$KEXTS_DIR/$bname" ]; then
                if ! /bin/cp -R "$KEXTS_DIR/$bname" "$UNINST_BACKUP_DESKTOP/$bname"; then
                    chown_user_if_sudo "$UNINST_BACKUP_DESKTOP"
                    fail "Failed to back up $bname to Desktop; EFI left untouched."
                fi
                if ! verify_kext_bundle "$UNINST_BACKUP_DESKTOP/$bname" "$KEXTS_DIR/$bname" ""; then
                    chown_user_if_sudo "$UNINST_BACKUP_DESKTOP"
                    fail "Desktop backup verification failed for $bname; EFI left untouched."
                fi
                UNINST_ARCHIVED="${UNINST_ARCHIVED:+$UNINST_ARCHIVED, }$bname"
            fi
        done
        mkdir -p "$UNINST_BACKUP_EFI"
        cp -p "$CONFIG_PLIST" "$UNINST_BACKUP_EFI/config.plist"
        write_efi_backup_info "$UNINST_BACKUP_EFI" "$UNINST_BACKUP_DESKTOP" "uninstall" "$UNINST_ARCHIVED"
    fi

    if ! "$PY" - "$CONFIG_PLIST" "$APPLY" "$REMOVE_BT_NVRAM" <<'PYUNINST'
import os
import plistlib
import sys
from pathlib import Path

plist_path, apply_s, remove_nvram_s = sys.argv[1:]
apply_mode = apply_s == "1"
remove_nvram = remove_nvram_s == "1"

APPLE_GUID = "7C436110-AB2A-4BBB-A880-FE41995C9F82"
BT_REMOVE_SET = {"airportmtkbtpatcher.kext", "airportmtkbtfw.kext"}
BT_BOOT_FLAGS = {"-mtkbtno7902srs", "-mtkbt2mphy", "-mtkbtextscan", "-mtkbtfwresetoff"}
BT_BOOT_PREFIXES = ("bt_pcie_srs=", "bt-transport-override=")
BT_NVRAM_KEYS = ("bluetoothInternalControllerInfo", "bluetoothExternalDongleFailed")

path = Path(plist_path)
with path.open("rb") as f:
    cfg = plistlib.load(f)

changes = []
kernel = cfg.setdefault("Kernel", {})
kadd = kernel.setdefault("Add", [])
new_kadd = []
for entry in kadd:
    bp = str(entry.get("BundlePath", ""))
    leaf = bp.split("/")[-1].lower()
    if leaf in BT_REMOVE_SET:
        changes.append(f"Kernel->Add: remove {bp}")
        continue
    new_kadd.append(entry)
kernel["Add"] = new_kadd

if remove_nvram:
    nvram = cfg.get("NVRAM")
    if isinstance(nvram, dict):
        nv_add = nvram.get("Add")
        if isinstance(nv_add, dict) and isinstance(nv_add.get(APPLE_GUID), dict):
            apple_nv = nv_add[APPLE_GUID]
            if "boot-args" in apple_nv:
                old_args = str(apple_nv.get("boot-args", ""))
                tokens = old_args.split()
                kept = [
                    t for t in tokens
                    if t not in BT_BOOT_FLAGS and not any(t.startswith(p) for p in BT_BOOT_PREFIXES)
                ]
                new_args = " ".join(kept)
                if new_args != old_args:
                    changes.append(f"boot-args BEFORE: {old_args}")
                    changes.append(f"boot-args AFTER:  {new_args}")
                    apple_nv["boot-args"] = new_args
            for key in BT_NVRAM_KEYS:
                if key in apple_nv:
                    del apple_nv[key]
                    changes.append(f"NVRAM->Add->{APPLE_GUID}: remove {key}")
        nv_del = nvram.get("Delete")
        if isinstance(nv_del, dict) and isinstance(nv_del.get(APPLE_GUID), list):
            old_del = nv_del[APPLE_GUID]
            new_del = [k for k in old_del if k not in BT_NVRAM_KEYS]
            if new_del != old_del:
                nv_del[APPLE_GUID] = new_del
                removed_keys = [k for k in old_del if k in BT_NVRAM_KEYS]
                changes.append(f"NVRAM->Delete->{APPLE_GUID}: remove {', '.join(removed_keys)}")

if not changes:
    changes.append("No AirportMtkBt* entries (or requested BT NVRAM keys) found; config.plist already clean.")

print("=== Planned Uninstall Changes ===")
for line in changes:
    print("  -", line)

if apply_mode:
    tmp_path = path.with_name(f".{path.name}.mt7902-bt-tmp")
    try:
        with tmp_path.open("wb") as f:
            plistlib.dump(cfg, f, sort_keys=False)
            f.flush()
            os.fsync(f.fileno())
        os.replace(tmp_path, path)
    except Exception:
        try:
            if tmp_path.exists():
                tmp_path.unlink()
        except Exception:
            pass
        raise
    print("\nWrote updated config.plist.")
PYUNINST
    then
        if [ "$APPLY" -eq 1 ]; then
            cp -p "$UNINST_BACKUP_DESKTOP/config.plist" "$CONFIG_PLIST" || true
            chown_user_if_sudo "$UNINST_BACKUP_DESKTOP"
        fi
        exit 1
    fi

    if [ "$APPLY" -eq 1 ]; then
        if ! /usr/bin/plutil -lint "$CONFIG_PLIST" >/dev/null; then
            cp -p "$UNINST_BACKUP_DESKTOP/config.plist" "$CONFIG_PLIST" || true
            chown_user_if_sudo "$UNINST_BACKUP_DESKTOP"
            fail "Updated config.plist failed plutil -lint! Restored original config.plist."
        fi
        chown_user_if_sudo "$UNINST_BACKUP_DESKTOP"
        echo ""
        echo "SUCCESS! Bluetooth entries removed from config.plist (Wi-Fi untouched)."
        echo "  Note: existing .kext files in $KEXTS_DIR were left on disk (backed up to Desktop)."
        echo "  EFI Backup:      $UNINST_BACKUP_EFI (config.plist + metadata only)"
        echo "  Desktop Backup:  $UNINST_BACKUP_DESKTOP (full backup)"
        echo ""
        echo "To restore later:"
        echo "  sudo ./tools/mt7902-bt-efi-install.sh ${EFI_DISK:+--efi-disk $EFI_DISK }--restore \"$UNINST_BACKUP_DESKTOP\" --apply"
    else
        echo ""
        echo "[DRY-RUN COMPLETE] No files on your EFI were modified."
        echo "To apply these exact changes, re-run the same command with --apply."
    fi
    exit 0
fi

# ---- Step 2: Locate or build BT1 & BT2 kexts --------------------------------
BUILT_DIR=""
if [ -n "$BT_DIR" ]; then
    if [ -z "$BT1_PATH" ]; then
        if [ -d "$BT_DIR/BT1/$BT1_NAME" ]; then
            BT1_PATH="$BT_DIR/BT1/$BT1_NAME"
        elif [ -d "$BT_DIR/$BT1_NAME" ]; then
            BT1_PATH="$BT_DIR/$BT1_NAME"
        else
            fail "Could not locate $BT1_NAME inside --bt-dir $BT_DIR (checked BT1/$BT1_NAME and $BT1_NAME)"
        fi
    fi
    if [ -z "$BT2_PATH" ]; then
        if [ -d "$BT_DIR/BT2/$BT2_NAME" ]; then
            BT2_PATH="$BT_DIR/BT2/$BT2_NAME"
        elif [ -d "$BT_DIR/$BT2_NAME" ]; then
            BT2_PATH="$BT_DIR/$BT2_NAME"
        else
            fail "Could not locate $BT2_NAME inside --bt-dir $BT_DIR (checked BT2/$BT2_NAME and $BT2_NAME)"
        fi
    fi
fi

if [ -n "$BT1_PATH" ] && [ -z "$BT2_PATH" ]; then
    fail "--bt1 was specified without --bt2 (both BT1 and BT2 are required)"
fi
if [ -z "$BT1_PATH" ] && [ -n "$BT2_PATH" ]; then
    fail "--bt2 was specified without --bt1 (both BT1 and BT2 are required)"
fi

if [ -z "$BT1_PATH" ] && [ -z "$BT2_PATH" ]; then
    echo "No --bt1/--bt2 or --bt-dir provided; building fresh BT1 & BT2 via tools/mt7902-build-bt-retained.py..."
    BUILD_BASE="$USER_HOME/Desktop/mt7902-bt-builds"
    if ! mkdir -p "$BUILD_BASE" 2>/dev/null || [ ! -w "$BUILD_BASE" ]; then
        BUILD_BASE="${TMPDIR:-/tmp}/mt7902-bt-builds"
        mkdir -p "$BUILD_BASE" || fail "Could not create retained BT build directory at $BUILD_BASE"
    fi
    RUN_ID="install-${TARGET_OS}-${STAMP}-bt"
    n=1
    while [ -e "$BUILD_BASE/$RUN_ID" ]; do
        RUN_ID="install-${TARGET_OS}-${STAMP}-${n}-bt"
        n=$((n + 1))
    done
    BUILT_DIR="$BUILD_BASE/$RUN_ID"
    "$PY" -B "$REPO_ROOT/tools/mt7902-build-bt-retained.py" \
        --source "$REPO_ROOT" \
        --out-root "$BUILD_BASE" \
        --run-id "$RUN_ID"
    chown_user_if_sudo "$BUILT_DIR"
    BT1_PATH="$BUILT_DIR/BT1/$BT1_NAME"
    BT2_PATH="$BUILT_DIR/BT2/$BT2_NAME"
fi

# Validate both bundles BEFORE touching EFI
validate_bt_bundle "BT1 ($BT1_NAME)" "$BT1_PATH" "$BT1_BUNDLE_ID" "$BT1_EXEC_REL" "bt1"
BT1_UUID="$LAST_BUNDLE_UUID"
validate_bt_bundle "BT2 ($BT2_NAME)" "$BT2_PATH" "$BT2_BUNDLE_ID" "$BT2_EXEC_REL" "bt2"
BT2_UUID="$LAST_BUNDLE_UUID"

# ---- Step 3: Pre-flight config.plist plan & Lilu check ----------------------
BACKUP_STAMP="$(resolve_unique_backup_stamp "" "$STAMP" "$OC_DIR/$EFI_BACKUP_SUBDIR")"
BACKUP_DESKTOP="$USER_HOME/Desktop/$DESKTOP_BACKUP_SUBDIR/$BACKUP_STAMP"
BACKUP_EFI="$OC_DIR/$EFI_BACKUP_SUBDIR/$BACKUP_STAMP"

BT1_IN_KB="$(dir_size_kb "$BT1_PATH")"
BT2_IN_KB="$(dir_size_kb "$BT2_PATH")"
INCOMING_TOTAL_KB=$((BT1_IN_KB + BT2_IN_KB))

BT1_OLD_KB=0
BT2_OLD_KB=0
RECLAIM_LABEL=""
if [ -e "$KEXTS_DIR/$BT1_NAME" ]; then
    BT1_OLD_KB="$(dir_size_kb "$KEXTS_DIR/$BT1_NAME")"
    RECLAIM_LABEL="${RECLAIM_LABEL:+$RECLAIM_LABEL + }$BT1_NAME"
fi
if [ -e "$KEXTS_DIR/$BT2_NAME" ]; then
    BT2_OLD_KB="$(dir_size_kb "$KEXTS_DIR/$BT2_NAME")"
    RECLAIM_LABEL="${RECLAIM_LABEL:+$RECLAIM_LABEL + }$BT2_NAME"
fi
RECLAIM_TOTAL_KB=$((BT1_OLD_KB + BT2_OLD_KB))

echo "======================================================================"
echo "MT7902 Bluetooth OpenCore EFI Installer ($([ "$APPLY" -eq 1 ] && echo APPLY || echo DRY-RUN PREVIEW))"
echo "======================================================================"
echo "Target OS:       $TARGET_OS"
echo "BT1 Source:      $BT1_PATH"
echo "BT1 UUID:        ${BT1_UUID:-unknown}"
echo "BT2 Source:      $BT2_PATH"
echo "BT2 UUID:        ${BT2_UUID:-unknown}"
echo "EFI Path:        $EFI_PATH (${EFI_DISK:-pre-mounted})"
echo "Config Plist:    $CONFIG_PLIST"
if [ "$APPLY" -eq 1 ]; then
    echo "EFI Backup:      $BACKUP_EFI (config.plist + metadata only)"
    echo "Desktop Backup:  $BACKUP_DESKTOP (full backup)"
fi
echo "======================================================================"
echo ""

# Single unified config.plist planner/writer (apply_flag: 0 = dry-run plan, 1 = atomic write)
edit_bt_config_plist() {
    local apply_flag="$1"
    "$PY" - "$CONFIG_PLIST" "$apply_flag" "$TARGET_OS" \
        "$FIX_IOMAPPER" "$DISABLE_CONFLICTS" "$UPDATE_NVRAM_BT" "$ALLOW_MISSING_LILU" \
        "$FLAG_NO_7902_SRS" "$FLAG_CLEAR_7902_SRS" "$FLAG_2M_PHY" "$FLAG_EXT_SCAN_DIAG" \
        "$FLAG_FW_RESET_OFF" "$EXTRA_ARGS" <<'PYCFG'
import os
import plistlib
import sys
from pathlib import Path

(
    plist_path,
    apply_s,
    target_os,
    fix_iomapper_s,
    disable_conflicts_s,
    update_nvram_s,
    allow_missing_lilu_s,
    flag_no_7902_srs_s,
    flag_clear_7902_srs_s,
    flag_2m_phy_s,
    flag_ext_scan_s,
    flag_fw_reset_off_s,
    extra_args,
) = sys.argv[1:]

apply_mode = apply_s == "1"
fix_iomapper = fix_iomapper_s == "1"
disable_conflicts = disable_conflicts_s == "1"
update_nvram = update_nvram_s == "1"
allow_missing_lilu = allow_missing_lilu_s == "1"
has_explicit_diag_args = (
    flag_no_7902_srs_s == "1"
    or flag_clear_7902_srs_s == "1"
    or flag_2m_phy_s == "1"
    or flag_ext_scan_s == "1"
    or flag_fw_reset_off_s == "1"
    or bool(extra_args.strip())
)

CONFLICT_BT_NAMES = {
    "bluetoolfixup.kext",
    "brcmpatchram.kext",
    "brcmpatchram2.kext",
    "brcmpatchram3.kext",
    "brcmbluetoothinjector.kext",
    "brcmbluetoothinjectorlegacy.kext",
    "brcmfirmwaredata.kext",
    "brcmfirmwarerepo.kext",
    "intelbluetoothfirmware.kext",
    "intelbluetoothinjector.kext",
    "intelbtpatcher.kext",
    "mtkwirelessbt.kext",
    "simplemtkbtpatcher.kext",
    "simplemtkbtfw.kext",
}
DEDUPE_SIMPLE_BT = {"simplemtkbtpatcher.kext", "simplemtkbtfw.kext"}
REPLACED_BT_NAMES = {"airportmtkbtpatcher.kext", "airportmtkbtfw.kext"}
APPLE_GUID = "7C436110-AB2A-4BBB-A880-FE41995C9F82"

path = Path(plist_path)
with path.open("rb") as f:
    cfg = plistlib.load(f)

changes = []
kernel = cfg.setdefault("Kernel", {})
kadd = kernel.setdefault("Add", [])

# 1. Verify Lilu.kext presence and Enabled state
lilu_present = False
lilu_enabled = False
for entry in kadd:
    bp = str(entry.get("BundlePath", ""))
    leaf = bp.split("/")[-1].lower()
    if leaf == "lilu.kext":
        lilu_present = True
        if bool(entry.get("Enabled", False)):
            lilu_enabled = True
            break

if not lilu_enabled:
    msg = (
        "Lilu.kext is missing in Kernel->Add" if not lilu_present
        else "Lilu.kext is disabled in Kernel->Add"
    )
    if not allow_missing_lilu:
        print(
            f"ERROR: {msg}. AirportMtkBtPatcher depends on as.vit9696.Lilu; "
            "enable Lilu.kext or pass --allow-missing-lilu to override.",
            file=sys.stderr,
        )
        sys.exit(1)
    changes.append(f"WARNING: {msg} (proceeding due to --allow-missing-lilu)")

# 2. Disable conflicting BT kexts & remove duplicates / old AirportMtkBt* entries
new_kadd = []
seen_simple = set()
removed_dupes = []
for idx, entry in enumerate(kadd):
    bp = str(entry.get("BundlePath", ""))
    leaf = bp.split("/")[-1].lower()
    if leaf in REPLACED_BT_NAMES:
        removed_dupes.append(bp)
        continue
    if leaf in DEDUPE_SIMPLE_BT and disable_conflicts:
        if leaf in seen_simple:
            changes.append(f"Kernel->Add[{idx}] ({bp}): removed duplicate entry")
            continue
        seen_simple.add(leaf)
    if disable_conflicts and leaf in CONFLICT_BT_NAMES and bool(entry.get("Enabled", True)):
        entry["Enabled"] = False
        changes.append(f"Kernel->Add[{idx}] ({bp}): Enabled True -> False (conflicting BT kext)")
    new_kadd.append(entry)

if removed_dupes:
    changes.append(f"Kernel->Add: replacing existing/duplicate entries ({', '.join(removed_dupes)})")

patcher_entry = {
    "Arch": "x86_64",
    "BundlePath": "AirportMtkBtPatcher.kext",
    "Comment": "MediaTek MT7902 Bluetooth Patcher (BT2)",
    "Enabled": True,
    "ExecutablePath": "Contents/MacOS/AirportMtkBtPatcher",
    "MaxKernel": "",
    "MinKernel": "",
    "PlistPath": "Contents/Info.plist",
}
fw_entry = {
    "Arch": "x86_64",
    "BundlePath": "AirportMtkBtFw.kext",
    "Comment": "MediaTek MT7902 Bluetooth Firmware (BT1)",
    "Enabled": True,
    "ExecutablePath": "Contents/MacOS/AirportMtkBtFw",
    "MaxKernel": "",
    "MinKernel": "",
    "PlistPath": "Contents/Info.plist",
}

# Insert AirportMtkBtPatcher immediately after Lilu.kext, then AirportMtkBtFw immediately after Patcher
lilu_idx = None
for idx, entry in enumerate(new_kadd):
    leaf = str(entry.get("BundlePath", "")).split("/")[-1].lower()
    if leaf == "lilu.kext" and bool(entry.get("Enabled", False)):
        lilu_idx = idx
        break
if lilu_idx is None:
    for idx, entry in enumerate(new_kadd):
        leaf = str(entry.get("BundlePath", "")).split("/")[-1].lower()
        if leaf == "lilu.kext":
            lilu_idx = idx
            break

if lilu_idx is not None:
    insert_at = lilu_idx + 1
    new_kadd.insert(insert_at, patcher_entry)
    new_kadd.insert(insert_at + 1, fw_entry)
    changes.append(
        f"Kernel->Add: inserted AirportMtkBtPatcher.kext at [{insert_at}] and "
        f"AirportMtkBtFw.kext at [{insert_at + 1}] (after Lilu.kext at [{lilu_idx}])"
    )
else:
    new_kadd.append(patcher_entry)
    new_kadd.append(fw_entry)
    changes.append("Kernel->Add: appended AirportMtkBtPatcher.kext then AirportMtkBtFw.kext (no Lilu.kext found)")

kernel["Add"] = new_kadd

# 3. Kernel -> Quirks -> DisableIoMapper
quirks = kernel.setdefault("Quirks", {})
if not bool(quirks.get("DisableIoMapper", False)):
    if fix_iomapper:
        quirks["DisableIoMapper"] = True
        changes.append("Kernel->Quirks->DisableIoMapper: False -> True")
    else:
        changes.append("WARNING: Kernel->Quirks->DisableIoMapper is False (--no-fix-iomapper)")
else:
    changes.append("Kernel->Quirks->DisableIoMapper: already True (OK)")

# 4. NVRAM Bluetooth settings & explicit diagnostic boot-args
if update_nvram or has_explicit_diag_args:
    nvram = cfg.setdefault("NVRAM", {})
    nv_add = nvram.setdefault("Add", {})
    apple_nv = nv_add.setdefault(APPLE_GUID, {})
    old_args = str(apple_nv.get("boot-args", ""))
    tokens = old_args.split()

    def ensure_kv_default(toks, key, val):
        if not any(t.startswith(key + "=") for t in toks):
            toks.append(f"{key}={val}")
        return toks

    def ensure_flag(toks, flag):
        if flag not in toks:
            toks.append(flag)
        return toks

    if update_nvram:
        if "-ibtcompatbeta" in tokens:
            tokens = [t for t in tokens if t != "-ibtcompatbeta"]
            changes.append("boot-args: removed legacy -ibtcompatbeta")
        if target_os == "tahoe":
            tokens = ensure_kv_default(tokens, "bt_pcie_srs", "1")
            tokens = ensure_kv_default(tokens, "bt-transport-override", "0")

    if flag_no_7902_srs_s == "1":
        tokens = ensure_flag(tokens, "-mtkbtno7902srs")
    elif flag_clear_7902_srs_s == "1":
        tokens = [t for t in tokens if t != "-mtkbtno7902srs"]

    if flag_2m_phy_s == "1":
        tokens = ensure_flag(tokens, "-mtkbt2mphy")
    if flag_ext_scan_s == "1":
        tokens = ensure_flag(tokens, "-mtkbtextscan")
    if flag_fw_reset_off_s == "1":
        tokens = ensure_flag(tokens, "-mtkbtfwresetoff")
    if extra_args.strip():
        for tok in extra_args.split():
            tokens = ensure_flag(tokens, tok)

    new_args = " ".join(tokens)
    if new_args != old_args:
        apple_nv["boot-args"] = new_args
        changes.append(f"boot-args BEFORE: {old_args}")
        changes.append(f"boot-args AFTER:  {new_args}")
    else:
        changes.append(f"boot-args unchanged: {old_args}")

    if update_nvram:
        existing_ctrl = apple_nv.get("bluetoothInternalControllerInfo")
        if isinstance(existing_ctrl, (bytes, bytearray)) and len(existing_ctrl) > 0:
            changes.append(
                f"NVRAM->Add: preserved existing bluetoothInternalControllerInfo ({len(existing_ctrl)} bytes)"
            )
        else:
            apple_nv["bluetoothInternalControllerInfo"] = b"\x00" * 14
            changes.append("NVRAM->Add: set bluetoothInternalControllerInfo = 14 zero bytes")

        if apple_nv.get("bluetoothExternalDongleFailed") != b"\x00":
            apple_nv["bluetoothExternalDongleFailed"] = b"\x00"
            changes.append("NVRAM->Add: set bluetoothExternalDongleFailed = <00>")
        else:
            changes.append("NVRAM->Add: bluetoothExternalDongleFailed already <00> (OK)")

        nv_del = nvram.setdefault("Delete", {})
        del_list = list(nv_del.get(APPLE_GUID, []))
        for key in ("bluetoothInternalControllerInfo", "bluetoothExternalDongleFailed"):
            if key not in del_list:
                del_list.append(key)
                changes.append(f"NVRAM->Delete: added {key}")
        nv_del[APPLE_GUID] = del_list

        if "boot-args" not in del_list:
            changes.append(
                "NOTE: NVRAM->Delete does not contain 'boot-args' — you may need a Reset NVRAM once in OpenCore picker for boot-args changes to take effect."
            )
    else:
        changes.append("NVRAM BT default keys skipped (--no-nvram-bt); explicit diagnostic boot-args applied")
else:
    changes.append("NVRAM BT updates skipped (--no-nvram-bt)")

if not apply_mode:
    print("=== Planned OpenCore config.plist Changes ===")
    for line in changes:
        print("  -", line)
else:
    tmp_path = path.with_name(f".{path.name}.mt7902-bt-tmp")
    try:
        with tmp_path.open("wb") as f:
            plistlib.dump(cfg, f, sort_keys=False)
            f.flush()
            os.fsync(f.fileno())
        os.replace(tmp_path, path)
    except Exception:
        try:
            if tmp_path.exists():
                tmp_path.unlink()
        except Exception:
            pass
        raise
PYCFG
}

# Validate config.plist edits (including Lilu check) in memory BEFORE writing kexts
CONFIG_PLAN_OUTPUT=""
CONFIG_PLAN_OUTPUT="$(edit_bt_config_plist 0)" || exit 1

if ! check_efi_space "$EFI_PATH" "$INCOMING_TOTAL_KB" "$RECLAIM_TOTAL_KB" "${RECLAIM_LABEL:-BT1/BT2}" "$OC_DIR" "$APPLY"; then
    exit 1
fi
echo ""
printf '%s\n' "$CONFIG_PLAN_OUTPUT"

# ---- Step 4: Apply changes with full backup & rollback protection -----------
if [ "$APPLY" -eq 0 ]; then
    echo ""
    echo "[DRY-RUN COMPLETE] No files on your EFI were modified."
    echo "To apply these exact changes, re-run the same command with --apply."
    exit 0
fi

mkdir -p "$BACKUP_DESKTOP"
cp -p "$CONFIG_PLIST" "$BACKUP_DESKTOP/config.plist"

ARCHIVED_KEXTS=""
INSTALLED_NAMES=()
ARCHIVED_NAMES=()

rollback_installed_bts() {
    if [ "${#INSTALLED_NAMES[@]}" -gt 0 ]; then
        for rb_name in "${INSTALLED_NAMES[@]}"; do
            [ ! -e "$KEXTS_DIR/$rb_name" ] || rm -rf "$KEXTS_DIR/$rb_name"
            if [ -e "$BACKUP_DESKTOP/$rb_name" ]; then
                /bin/cp -R "$BACKUP_DESKTOP/$rb_name" "$KEXTS_DIR/$rb_name" || true
                echo "Rolled back $rb_name from $BACKUP_DESKTOP/$rb_name" >&2
            fi
        done
    fi
}

# Install BT2 then BT1
for pair in "BT2|$BT2_PATH|$BT2_NAME|$BT2_EXEC_REL" "BT1|$BT1_PATH|$BT1_NAME|$BT1_EXEC_REL"; do
    IFS='|' read -r b_label b_src b_name b_exec <<< "$pair"
    if ! install_kext_with_rollback "$b_src" "$KEXTS_DIR/$b_name" "$BACKUP_DESKTOP/$b_name" "$b_exec"; then
        rollback_installed_bts
        chown_user_if_sudo "$BACKUP_DESKTOP"
        fail "$b_label ($b_name) installation aborted; config.plist was NOT modified."
    fi
    INSTALLED_NAMES[${#INSTALLED_NAMES[@]}]="$b_name"
    if [ "$LAST_ARCHIVED_OLD_KEXT" -eq 1 ]; then
        ARCHIVED_NAMES[${#ARCHIVED_NAMES[@]}]="$b_name"
        ARCHIVED_KEXTS="${ARCHIVED_KEXTS:+$ARCHIVED_KEXTS, }$b_name"
    fi
    echo "Installed & verified $b_label -> $KEXTS_DIR/$b_name"
done

mkdir -p "$BACKUP_EFI"
cp -p "$CONFIG_PLIST" "$BACKUP_EFI/config.plist"
write_efi_backup_info "$BACKUP_EFI" "$BACKUP_DESKTOP" "apply ($TARGET_OS)" "${ARCHIVED_KEXTS:-none}"

# Atomically write config.plist using the exact same logic verified above
if ! edit_bt_config_plist 1; then
    echo "ERROR: Failed to update config.plist! Rolling back EFI changes..." >&2
    cp -p "$BACKUP_DESKTOP/config.plist" "$CONFIG_PLIST" || true
    rollback_installed_bts
    chown_user_if_sudo "$BACKUP_DESKTOP"
    exit 1
fi

if ! /usr/bin/plutil -lint "$CONFIG_PLIST" >/dev/null; then
    echo "ERROR: Updated config.plist failed plutil -lint! Rolling back config.plist and BT kexts..." >&2
    cp -p "$BACKUP_DESKTOP/config.plist" "$CONFIG_PLIST" || true
    rollback_installed_bts
    chown_user_if_sudo "$BACKUP_DESKTOP"
    exit 1
fi

chown_user_if_sudo "$BACKUP_DESKTOP"
[ -z "$BUILT_DIR" ] || chown_user_if_sudo "$BUILT_DIR"
echo ""
echo "SUCCESS! OpenCore EFI updated with MT7902 Bluetooth kexts and validated (plutil -lint OK)."
echo "  BT1 installed:   $KEXTS_DIR/$BT1_NAME"
echo "  BT2 installed:   $KEXTS_DIR/$BT2_NAME"
echo "  EFI Backup:      $BACKUP_EFI (config.plist + metadata only)"
echo "  Desktop Backup:  $BACKUP_DESKTOP (full backup)"
echo ""
echo "To roll back later if needed:"
echo "  sudo ./tools/mt7902-bt-efi-install.sh ${EFI_DISK:+--efi-disk $EFI_DISK }--restore \"$BACKUP_DESKTOP\" --apply"
echo ""
echo "Next steps (user-controlled):"
echo "  1. Reboot manually when ready."
echo "  2. If Tahoe BT boot-args changed and NVRAM->Delete lacks boot-args, Reset NVRAM once in OpenCore."
