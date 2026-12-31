#!/usr/bin/env bash
# Safe, lossless OpenCore EFI installer for experimental MT7902 builds
# (AirportMtkWlan / SimpleMtkWlan).
#
# Key safety guarantees:
#   - Preview-only (--dry-run) by default; writes NOTHING unless --apply is passed.
#   - Desktop-primary full backups: config.plist + replaced .kext bundle(s) are
#     archived and verified in ~/Desktop/mt7902-efi-backups/<timestamp>/.
#   - Small EFI backups: EFI/OC/_mt7902-backups/<timestamp>/ stores ONLY
#     config.plist + BACKUP_INFO.txt so repeated installs do not fill ~200 MB
#     FAT32 EFI partitions.
#   - Pre-flight EFI free-space guard checks available space + reclaimable old
#     kext size vs. incoming kext size + FAT32/config safety margin before
#     modifying anything on EFI.
#   - Staging + verification + automatic rollback ensures EFI/OC/Kexts/ is never
#     left with a partial/truncated bundle if copying fails (e.g. ENOSPC).
#   - Never automatically deletes existing backups under EFI/OC/_mt7902-backups/;
#     if EFI space is low and legacy .kext backups exist there, prints a safe
#     non-destructive mv command to offload them to Desktop.
#   - Edits config.plist using Python's plistlib (atomic write) and validates
#     with `plutil -lint`.
#   - Preserves all your existing OpenCore boot-args and only updates the flags you request.
#   - NEVER triggers a reboot or changes system power state.
#
# Examples:
#   # 1. Dry-run preview on your Boot EFI (builds fresh Tahoe B1 kext + inspects EFI without writing):
#   sudo ./tools/mt7902-efi-install.sh --boot-efi --os tahoe --rxpath remove
#
#   # 2. Apply to your Boot EFI (mounts Boot EFI, backs up, installs kext, updates config.plist):
#   sudo ./tools/mt7902-efi-install.sh --boot-efi --os tahoe --rxpath remove --apply
#
#   # 3. Just mount the Boot EFI and leave it mounted for inspection:
#   sudo ./tools/mt7902-efi-install.sh --mount-boot-efi
#
#   # 4. Install an already-built kext to a specific EFI disk with country code:
#   sudo ./tools/mt7902-efi-install.sh --efi-disk disk0s1 --kext /path/to/AirportMtkWlan.kext --os tahoe --rxpath remove --cc US --apply
#
#   # 5. Restore a previous Desktop backup:
#   sudo ./tools/mt7902-efi-install.sh --boot-efi --restore ~/Desktop/mt7902-efi-backups/<timestamp> --apply

set -euo pipefail
umask 022

PATH="/usr/local/bin:/opt/homebrew/bin:/usr/bin:/bin:/usr/sbin:/sbin"
export PATH

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd -P)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd -P)"

TARGET_OS="tahoe"          # tahoe | sequoia | standalone
KEXT_PATH=""
EFI_DISK=""
EFI_PATH=""
USE_BOOT_EFI=0
MOUNT_BOOT_EFI_ONLY=0
RESTORE_DIR=""
APPLY=0
KEEP_MOUNTED=0
FIX_IOMAPPER=1
DISABLE_CONFLICTS=1
CLEAN_LEGACY_ARGS=0

# Optional boot-arg mutations (empty = leave untouched)
SET_RXPATH=""              # "0" or "1" or "remove"
SET_CC=""                  # 2-letter ISO code or "remove"
FLAG_NO_HE=0
FLAG_NO_VHT=0
FLAG_NO_HT40=0
FLAG_NO_AMSDU=0
SET_PMF=""                 # "0" or "1"
SET_AUTORESET=""           # "0" or "1"
SET_SYSPM=""               # "0" or "1"
EXTRA_ARGS=""

usage() {
    cat <<'EOF'
Usage: sudo mt7902-efi-install.sh [options]

Safely mounts your OpenCore EFI, stores full backups (config.plist + replaced
.kext) on Desktop and lightweight config.plist backups on EFI, checks EFI free
space before writing, installs an MT7902 kext with staging/rollback protection,
and updates config.plist.
Runs in DRY-RUN preview mode unless --apply is passed.

Target & Source Options:
  --os <tahoe|sequoia|standalone>  macOS target (default: tahoe -> B1 AirportMtkWlan.kext)
  --kext <path.kext>               Use an already-built .kext instead of building fresh
  --boot-efi                       Auto-detect and mount the booted OpenCore/macOS EFI partition
  --mount-boot-efi                 Mount the Boot EFI, leave it mounted, print its path, and exit
  --efi-disk <diskXsY>             EFI partition identifier (e.g. disk0s1). Auto-prompts if omitted.
  --efi-path <mountpoint>          Use an already-mounted EFI volume (e.g. /Volumes/EFI)
  --restore <backup_dir>           Restore config.plist & kext from a previous backup directory

Boot-Arg & OpenCore Options:
  --rxpath <1|0|remove>            Set mtk7902rxpath=0 (disable diagnostic override), =1, or remove (default-on on MT7902)
  --cc <XX|remove>                 Set mtk_cc=XX (2-letter country code, e.g. US, PH) or remove
  --no-he                          Add -nohe (fallback from Wi-Fi 6 to Wi-Fi 5)
  --no-vht                         Add -novht (fallback to Wi-Fi 4)
  --no-ht40                        Add -noht40 (force 20 MHz channels)
  --no-amsdu                       Add -mtknoamsdu (disable TX packet bundling)
  --pmf <0|1>                      Set amtk_pmf=0 or =1
  --autoreset <0|1>                Set amtk_autoreset=0 or =1
  --syspm <0|1>                    Set amtk_syspm=0 or =1 (defaults to 0 on MT7902, 1 on MT7921/22)
  --extra-args "<args>"            Append extra space-separated boot-args
  --clean-legacy-args              Remove obsolete pre-port experiment flags (mtk_skip, mtk7902nohome, etc.)
  --no-fix-iomapper                Do not automatically set Kernel->Quirks->DisableIoMapper = true
  --keep-conflicts                 Do not disable conflicting Wi-Fi kext entries in config.plist

Execution Options:
  --apply                          Actually write changes to EFI (without this, runs as dry-run preview)
  --keep-mounted                   Leave the EFI partition mounted when finished
  -h, --help                       Show this help message
EOF
}

while [ "$#" -gt 0 ]; do
    case "$1" in
        --os) TARGET_OS="${2:?--os requires tahoe|sequoia|standalone}"; shift 2 ;;
        --kext) KEXT_PATH="${2:?--kext requires a path}"; shift 2 ;;
        --boot-efi) USE_BOOT_EFI=1; shift ;;
        --mount-boot-efi) USE_BOOT_EFI=1; MOUNT_BOOT_EFI_ONLY=1; KEEP_MOUNTED=1; shift ;;
        --efi-disk) EFI_DISK="${2:?--efi-disk requires diskXsY}"; shift 2 ;;
        --efi-path) EFI_PATH="${2:?--efi-path requires a directory}"; shift 2 ;;
        --restore) RESTORE_DIR="${2:?--restore requires a backup directory}"; shift 2 ;;
        --rxpath) SET_RXPATH="${2:?--rxpath requires 1|0|remove}"; shift 2 ;;
        --cc) SET_CC="${2:?--cc requires XX|remove}"; shift 2 ;;
        --no-he) FLAG_NO_HE=1; shift ;;
        --no-vht) FLAG_NO_VHT=1; shift ;;
        --no-ht40) FLAG_NO_HT40=1; shift ;;
        --no-amsdu) FLAG_NO_AMSDU=1; shift ;;
        --pmf) SET_PMF="${2:?--pmf requires 0|1}"; shift 2 ;;
        --autoreset) SET_AUTORESET="${2:?--autoreset requires 0|1}"; shift 2 ;;
        --syspm) SET_SYSPM="${2:?--syspm requires 0|1}"; shift 2 ;;
        --extra-args) EXTRA_ARGS="${2:?--extra-args requires a string}"; shift 2 ;;
        --clean-legacy-args) CLEAN_LEGACY_ARGS=1; shift ;;
        --no-fix-iomapper) FIX_IOMAPPER=0; shift ;;
        --keep-conflicts) DISABLE_CONFLICTS=0; shift ;;
        --apply) APPLY=1; shift ;;
        --keep-mounted) KEEP_MOUNTED=1; shift ;;
        -h|--help) usage; exit 0 ;;
        *) echo "ERROR: unknown option: $1" >&2; usage >&2; exit 2 ;;
    esac
done

fail() { echo "ERROR: $*" >&2; exit 1; }

case "$TARGET_OS" in
    tahoe)
        PRODUCT="AirportMtkWlan"
        KEXT_NAME="AirportMtkWlan.kext"
        EXEC_REL="Contents/MacOS/AirportMtkWlan"
        MIN_KERNEL="25.0.0"
        MAX_KERNEL="25.99.99"
        KEXT_COMMENT="MediaTek MT7902 Native Wi-Fi Driver (Tahoe Wi-Fi Only)"
        ;;
    sequoia)
        PRODUCT="AirportMtkWlan"
        KEXT_NAME="AirportMtkWlan.kext"
        EXEC_REL="Contents/MacOS/AirportMtkWlan"
        MIN_KERNEL="24.2.0"
        MAX_KERNEL="24.99.99"
        KEXT_COMMENT="MediaTek MT7902 Native Wi-Fi Driver (Sequoia Wi-Fi Only)"
        ;;
    standalone)
        PRODUCT="SimpleMtkWlan"
        KEXT_NAME="SimpleMtkWlan.kext"
        EXEC_REL="Contents/MacOS/SimpleMtkWlan"
        MIN_KERNEL=""
        MAX_KERNEL=""
        KEXT_COMMENT="MediaTek MT7902 Standalone Wi-Fi Driver (SimpleMtkWlan)"
        ;;
    *)
        fail "--os must be tahoe, sequoia, or standalone (got: $TARGET_OS)"
        ;;
esac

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
[ -z "$KEXT_PATH" ] || KEXT_PATH="$(strip_trailing_slash "$KEXT_PATH")"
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

# Print a unique timestamp so back-to-back runs in the same second never collide
resolve_unique_backup_stamp() {
    local prefix="$1"
    local base_stamp="$2"
    local oc_backups="$3"
    local desktop_root="$USER_HOME/Desktop/mt7902-efi-backups"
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
        echo "MT7902 OpenCore EFI Backup Metadata"
        echo "Timestamp: $(basename "$efi_backup_dir")"
        echo "Mode: $mode_label"
        echo "EFI Path: $EFI_PATH"
        echo "Desktop Full Backup: $desktop_backup_dir"
        echo "Archived Kext Bundles (on Desktop): ${archived_kexts:-none}"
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
        # Check symlinked directories too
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
    local backups_dir="$oc_dir/_mt7902-backups"
    [ -d "$backups_dir" ] || return 0

    local offload_dir="$USER_HOME/Desktop/mt7902-efi-backups/offloaded-from-efi-$STAMP"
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

# Pre-flight free space check; returns 1 in --apply mode when space is short.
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
    echo "  Incoming kext:   $(format_kb "$incoming_kb")"
    if [ "$reclaim_kb" -gt 0 ]; then
        echo "  Reclaimable:     $(format_kb "$reclaim_kb") [$reclaim_label]"
    else
        echo "  Reclaimable:     0 KB (0.0 MB) [no existing bundle replaced]"
    fi
    echo "  Safety margin:   $(format_kb "$EFI_SPACE_MARGIN_KB") [FAT32 clusters + config.plist]"
    echo "  Effective free:  $(format_kb "$effective_kb") (after moving replaced kext off EFI)"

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

# Safely replace dest_kext with src_kext using Desktop-first verified backup,
# space reclamation, staging copy, verification, atomic rename, and rollback.
# Sets LAST_ARCHIVED_OLD_KEXT=1 if an existing dest_kext was backed up to Desktop.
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
        # Reclaim space on EFI before copying the new bundle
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

# ---- Step 1: Detect, select, or mount EFI partition -------------------------
MOUNTED_BY_US=0

cleanup_mount() {
    if [ "$MOUNTED_BY_US" -eq 1 ] && [ "$KEEP_MOUNTED" -eq 0 ] && [ -n "$EFI_DISK" ]; then
        echo "Unmounting EFI ($EFI_DISK)..."
        /usr/sbin/diskutil unmount "$EFI_DISK" >/dev/null 2>&1 || true
    fi
}
trap 'cleanup_mount' EXIT

# Detect the Boot EFI partition:
#   1. OpenCore boot-path NVRAM/IODeviceTree GPT Partition UUID (exact booted EFI, even on secondary disk/USB)
#   2. Fallback: EFI partition on the physical whole disk backing macOS root (/)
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

    # Fallback: find the physical disk backing macOS root volume (/)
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
    # Check if already mounted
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

    RESTORE_STAMP="$(resolve_unique_backup_stamp "pre-restore-" "$STAMP" "$OC_DIR/_mt7902-backups")"
    PRE_BACKUP_DESKTOP="$USER_HOME/Desktop/mt7902-efi-backups/$RESTORE_STAMP"
    PRE_BACKUP_EFI="$OC_DIR/_mt7902-backups/$RESTORE_STAMP"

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
    echo "MT7902 OpenCore EFI Restore ($([ "$APPLY" -eq 1 ] && echo APPLY || echo DRY-RUN))"
    echo "======================================================================"
    echo "EFI Path:        $EFI_PATH"
    echo "Restore From:    $RESTORE_DIR"
    echo "Kexts to Restore: ${RESTORE_KEXT_NAMES:-none (config.plist only)}"
    echo "Desktop Backup:  $PRE_BACKUP_DESKTOP"
    echo "EFI Backup:      $PRE_BACKUP_EFI (config.plist + metadata only)"
    echo "======================================================================"
    echo ""

    if ! check_efi_space "$EFI_PATH" "$RESTORE_INCOMING_KB" "$RESTORE_RECLAIM_KB" "existing ${RESTORE_KEXT_NAMES:-kexts}" "$OC_DIR" "$APPLY"; then
        exit 1
    fi
    echo ""

    if [ "$APPLY" -eq 0 ]; then
        echo "[DRY-RUN] Would back up current config.plist + replaced kext(s) to $PRE_BACKUP_DESKTOP"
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
        # Roll back any earlier kexts already replaced during this restore run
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
    echo "  Restored kexts:  ${RESTORED_KEXTS:-none}"
    echo "  Desktop Backup:  $PRE_BACKUP_DESKTOP"
    echo "  EFI Backup:      $PRE_BACKUP_EFI (config.plist + metadata only)"
    exit 0
fi

# ---- Step 2: Locate or build the MT7902 kext --------------------------------
BUILT_DIR=""
if [ -z "$KEXT_PATH" ]; then
    echo "No --kext provided; building fresh Release $PRODUCT ($TARGET_OS) outside the repo..."
    BUILD_BASE="$USER_HOME/Desktop/mt7902-builds"
    mkdir -p "$BUILD_BASE"
    BUILT_DIR="$BUILD_BASE/install-${TARGET_OS}-${STAMP}"
    BUILD_ARGS=(--source "$REPO_ROOT" --output "$BUILT_DIR" --config Release --product "$PRODUCT")
    if [ "$PRODUCT" = "AirportMtkWlan" ]; then
        BUILD_ARGS+=(--airport-os "$TARGET_OS" --wifi-only 1)
    fi
    "$PY" -B "$REPO_ROOT/tools/mt7902-build-retained.py" "${BUILD_ARGS[@]}"
    KEXT_PATH="$BUILT_DIR/$KEXT_NAME"
fi

[ -d "$KEXT_PATH" ] || fail "Kext bundle not found: $KEXT_PATH"
[ -f "$KEXT_PATH/Contents/Info.plist" ] || fail "Invalid kext bundle (missing Contents/Info.plist): $KEXT_PATH"
/usr/bin/plutil -lint "$KEXT_PATH/Contents/Info.plist" >/dev/null || fail "Kext Info.plist failed plutil -lint"

# Verify the kext matches 14c3:7902
if ! grep -q "0x790214c3" "$KEXT_PATH/Contents/Info.plist"; then
    fail "Kext $KEXT_PATH does NOT contain PCI match 0x790214c3! Refusing to install."
fi

KEXT_ACTUAL_NAME="$(basename "$KEXT_PATH")"
KEXT_UUID="$(/usr/bin/dwarfdump --uuid "$KEXT_PATH/$EXEC_REL" 2>/dev/null | head -n 1 || true)"

# ---- Step 3: Plan / Apply config.plist changes via Python plistlib ----------
BACKUP_STAMP="$(resolve_unique_backup_stamp "" "$STAMP" "$OC_DIR/_mt7902-backups")"
BACKUP_DESKTOP="$USER_HOME/Desktop/mt7902-efi-backups/$BACKUP_STAMP"
BACKUP_EFI="$OC_DIR/_mt7902-backups/$BACKUP_STAMP"

INCOMING_KEXT_KB="$(dir_size_kb "$KEXT_PATH")"
RECLAIM_KEXT_KB=0
if [ -e "$KEXTS_DIR/$KEXT_ACTUAL_NAME" ]; then
    RECLAIM_KEXT_KB="$(dir_size_kb "$KEXTS_DIR/$KEXT_ACTUAL_NAME")"
fi

echo "======================================================================"
echo "MT7902 OpenCore EFI Installer ($([ "$APPLY" -eq 1 ] && echo APPLY || echo DRY-RUN PREVIEW))"
echo "======================================================================"
echo "Target OS:       $TARGET_OS ($PRODUCT)"
echo "Kext Source:     $KEXT_PATH"
echo "Kext UUID:       ${KEXT_UUID:-unknown}"
echo "EFI Path:        $EFI_PATH (${EFI_DISK:-pre-mounted})"
echo "Config Plist:    $CONFIG_PLIST"
if [ "$APPLY" -eq 1 ]; then
    echo "EFI Backup:      $BACKUP_EFI (config.plist + metadata only)"
    echo "Desktop Backup:  $BACKUP_DESKTOP (full backup)"
fi
echo "======================================================================"
echo ""

if ! check_efi_space "$EFI_PATH" "$INCOMING_KEXT_KB" "$RECLAIM_KEXT_KB" "existing $KEXT_ACTUAL_NAME" "$OC_DIR" "$APPLY"; then
    exit 1
fi
echo ""

# Warn about /Library/Extensions conflicts (read-only check)
if ls /Library/Extensions 2>/dev/null | grep -qiE 'mtk|airport|itlwm'; then
    echo "WARNING: Found Wi-Fi kext(s) in /Library/Extensions — macOS AuxKC copies can conflict with OpenCore injection:"
    ls -la /Library/Extensions | grep -iE 'mtk|airport|itlwm' || true
    echo ""
fi

# Prepare backups & install kext with staging/rollback safety if applying
ARCHIVED_KEXT_LABEL="none"
if [ "$APPLY" -eq 1 ]; then
    mkdir -p "$BACKUP_DESKTOP"
    cp -p "$CONFIG_PLIST" "$BACKUP_DESKTOP/config.plist"

    if ! install_kext_with_rollback "$KEXT_PATH" "$KEXTS_DIR/$KEXT_ACTUAL_NAME" "$BACKUP_DESKTOP/$KEXT_ACTUAL_NAME" "$EXEC_REL"; then
        chown_user_if_sudo "$BACKUP_DESKTOP"
        fail "Kext installation aborted; config.plist was NOT modified."
    fi
    if [ "$LAST_ARCHIVED_OLD_KEXT" -eq 1 ]; then
        ARCHIVED_KEXT_LABEL="$KEXT_ACTUAL_NAME"
    fi

    mkdir -p "$BACKUP_EFI"
    cp -p "$CONFIG_PLIST" "$BACKUP_EFI/config.plist"
    write_efi_backup_info "$BACKUP_EFI" "$BACKUP_DESKTOP" "apply" "$ARCHIVED_KEXT_LABEL"
    echo "Installed & verified new kext -> $KEXTS_DIR/$KEXT_ACTUAL_NAME"
fi

# Use Python plistlib to compute & optionally write config.plist cleanly
if ! "$PY" - "$CONFIG_PLIST" "$APPLY" "$KEXT_ACTUAL_NAME" "$EXEC_REL" "$MIN_KERNEL" "$MAX_KERNEL" \
    "$KEXT_COMMENT" "$FIX_IOMAPPER" "$DISABLE_CONFLICTS" "$CLEAN_LEGACY_ARGS" \
    "$SET_RXPATH" "$SET_CC" "$FLAG_NO_HE" "$FLAG_NO_VHT" "$FLAG_NO_HT40" "$FLAG_NO_AMSDU" \
    "$SET_PMF" "$SET_AUTORESET" "$SET_SYSPM" "$EXTRA_ARGS" <<'PYEOF'
import plistlib
import sys
from pathlib import Path

(
    plist_path,
    apply_s,
    kext_name,
    exec_rel,
    min_kernel,
    max_kernel,
    kext_comment,
    fix_iomapper_s,
    disable_conflicts_s,
    clean_legacy_s,
    set_rxpath,
    set_cc,
    flag_no_he,
    flag_no_vht,
    flag_no_ht40,
    flag_no_amsdu,
    set_pmf,
    set_autoreset,
    set_syspm,
    extra_args,
) = sys.argv[1:]

apply_mode = apply_s == "1"
fix_iomapper = fix_iomapper_s == "1"
disable_conflicts = disable_conflicts_s == "1"
clean_legacy = clean_legacy_s == "1"

path = Path(plist_path)
with path.open("rb") as f:
    cfg = plistlib.load(f)

changes = []

# 1. Kernel -> Add
kernel = cfg.setdefault("Kernel", {})
kadd = kernel.setdefault("Add", [])

CONFLICT_NAMES = {
    "AirportMtkWlan.kext",
    "SimpleMtkWlan.kext",
    "itlwm.kext",
    "AirportItlwm.kext",
    "MtkWireless.kext",
    "mtkwm.kext",
}

found_idx = None
for idx, entry in enumerate(kadd):
    bp = str(entry.get("BundlePath", ""))
    base = bp.split("/")[-1]
    if base == kext_name and found_idx is None:
        found_idx = idx
    elif disable_conflicts and base in CONFLICT_NAMES and entry.get("Enabled", False):
        changes.append(f"Kernel->Add[{idx}] ({bp}): Enabled True -> False (avoid conflicting Wi-Fi driver)")
        entry["Enabled"] = False

new_entry = {
    "Arch": "x86_64",
    "BundlePath": kext_name,
    "Comment": kext_comment,
    "Enabled": True,
    "ExecutablePath": exec_rel,
    "MaxKernel": max_kernel,
    "MinKernel": min_kernel,
    "PlistPath": "Contents/Info.plist",
}

if found_idx is not None:
    old = kadd[found_idx]
    changes.append(
        f"Kernel->Add[{found_idx}] ({kext_name}): update Enabled={old.get('Enabled')}->True, "
        f"MinKernel={old.get('MinKernel', '')!r}->{min_kernel!r}, MaxKernel={old.get('MaxKernel', '')!r}->{max_kernel!r}"
    )
    old.update(new_entry)
else:
    changes.append(f"Kernel->Add: append {kext_name} (MinKernel={min_kernel!r}, MaxKernel={max_kernel!r})")
    kadd.append(new_entry)

# 2. Kernel -> Quirks -> DisableIoMapper
quirks = kernel.setdefault("Quirks", {})
cur_iomapper = quirks.get("DisableIoMapper", False)
if not cur_iomapper:
    if fix_iomapper:
        changes.append("Kernel->Quirks->DisableIoMapper: False -> True (required for direct DMA)")
        quirks["DisableIoMapper"] = True
    else:
        changes.append("WARNING: Kernel->Quirks->DisableIoMapper is False (MT7902 requires True!)")
else:
    changes.append("Kernel->Quirks->DisableIoMapper: already True (OK)")

# 3. NVRAM -> Add -> 7C436110-AB2A-4BBB-A880-FE41995C9F82 -> boot-args
APPLE_GUID = "7C436110-AB2A-4BBB-A880-FE41995C9F82"
nvram = cfg.setdefault("NVRAM", {})
nv_add = nvram.setdefault("Add", {})
apple_nv = nv_add.setdefault(APPLE_GUID, {})
old_boot_args = str(apple_nv.get("boot-args", ""))
tokens = old_boot_args.split()

LEGACY_PREFIXES = (
    "mtk_skip=",
    "mtk7902nohome=",
    "mtk7902mcudiag=",
    "mtk7902scanwd=",
    "mtk7902keepaspm=",
)
present_legacy = [t for t in tokens if any(t.startswith(p) for p in LEGACY_PREFIXES)]
if present_legacy:
    if clean_legacy:
        tokens = [t for t in tokens if t not in present_legacy]
        changes.append(f"boot-args: removed obsolete experiment flags: {' '.join(present_legacy)}")
    else:
        changes.append(
            f"NOTE: obsolete pre-port flags still in boot-args ({' '.join(present_legacy)}); "
            f"pass --clean-legacy-args if you want to remove them"
        )

def set_kv(toks, key, val):
    out = [t for t in toks if not t.startswith(key + "=")]
    if val != "remove":
        out.append(f"{key}={val}")
    return out

def ensure_flag(toks, flag):
    if flag not in toks:
        toks.append(flag)
    return toks

if set_rxpath:
    tokens = set_kv(tokens, "mtk7902rxpath", set_rxpath)
if set_cc:
    tokens = set_kv(tokens, "mtk_cc", set_cc.upper() if set_cc != "remove" else "remove")
if flag_no_he == "1":
    tokens = ensure_flag(tokens, "-nohe")
if flag_no_vht == "1":
    tokens = ensure_flag(tokens, "-novht")
if flag_no_ht40 == "1":
    tokens = ensure_flag(tokens, "-noht40")
if flag_no_amsdu == "1":
    tokens = ensure_flag(tokens, "-mtknoamsdu")
if set_pmf:
    tokens = set_kv(tokens, "amtk_pmf", set_pmf)
if set_autoreset:
    tokens = set_kv(tokens, "amtk_autoreset", set_autoreset)
if set_syspm:
    tokens = set_kv(tokens, "amtk_syspm", set_syspm)
if extra_args.strip():
    for tok in extra_args.split():
        tokens = ensure_flag(tokens, tok)

new_boot_args = " ".join(tokens)
if new_boot_args != old_boot_args:
    changes.append(f"boot-args BEFORE: {old_boot_args}")
    changes.append(f"boot-args AFTER:  {new_boot_args}")
    apple_nv["boot-args"] = new_boot_args
else:
    changes.append(f"boot-args unchanged: {old_boot_args}")

# Also warn if boot-args is not in NVRAM->Delete so OpenCore actually applies new boot-args
nv_del = nvram.get("Delete", {}).get(APPLE_GUID, [])
if "boot-args" not in nv_del:
    changes.append("NOTE: NVRAM->Delete does not contain 'boot-args' — you may need a Reset NVRAM once in OpenCore picker for boot-args changes to take effect.")

print("=== Planned OpenCore config.plist Changes ===")
for line in changes:
    print("  -", line)

if apply_mode:
    tmp_path = path.with_name(f".{path.name}.mt7902-tmp")
    try:
        with tmp_path.open("wb") as f:
            plistlib.dump(cfg, f, sort_keys=False)
            f.flush()
            import os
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
PYEOF
then
    if [ "$APPLY" -eq 1 ]; then
        echo "ERROR: Failed to update config.plist! Rolling back EFI changes..." >&2
        cp -p "$BACKUP_DESKTOP/config.plist" "$CONFIG_PLIST" || true
        [ ! -e "$KEXTS_DIR/$KEXT_ACTUAL_NAME" ] || rm -rf "$KEXTS_DIR/$KEXT_ACTUAL_NAME"
        if [ "$LAST_ARCHIVED_OLD_KEXT" -eq 1 ] && [ -e "$BACKUP_DESKTOP/$KEXT_ACTUAL_NAME" ]; then
            /bin/cp -R "$BACKUP_DESKTOP/$KEXT_ACTUAL_NAME" "$KEXTS_DIR/$KEXT_ACTUAL_NAME" || true
        fi
        chown_user_if_sudo "$BACKUP_DESKTOP"
    fi
    exit 1
fi

if [ "$APPLY" -eq 1 ]; then
    if ! /usr/bin/plutil -lint "$CONFIG_PLIST" >/dev/null; then
        echo "ERROR: Updated config.plist failed plutil -lint! Restoring original config.plist immediately..." >&2
        cp -p "$BACKUP_DESKTOP/config.plist" "$CONFIG_PLIST"
        chown_user_if_sudo "$BACKUP_DESKTOP"
        exit 1
    fi
    # Ensure user owns their Desktop backup folder if run with sudo
    chown_user_if_sudo "$BACKUP_DESKTOP"
    [ -z "$BUILT_DIR" ] || chown_user_if_sudo "$BUILT_DIR"
    echo ""
    echo "SUCCESS! OpenCore EFI updated and validated (plutil -lint OK)."
    echo "  Kext installed:  $KEXTS_DIR/$KEXT_ACTUAL_NAME"
    echo "  EFI Backup:      $BACKUP_EFI (config.plist + metadata only)"
    echo "  Desktop Backup:  $BACKUP_DESKTOP (full backup)"
    echo ""
    echo "To roll back later if needed:"
    echo "  sudo ./tools/mt7902-efi-install.sh ${EFI_DISK:+--efi-disk $EFI_DISK }--restore \"$BACKUP_DESKTOP\" --apply"
    echo ""
    echo "Next steps (user-controlled):"
    echo "  1. Reboot manually when ready."
    echo "  2. After boot, run the live monitor to capture evidence:"
    echo "     sudo ./tools/mt7902-live-monitor.sh --bind-wifi"
else
    echo ""
    echo "[DRY-RUN COMPLETE] No files on your EFI were modified."
    echo "To apply these exact changes, re-run the same command with --apply."
fi
