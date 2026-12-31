#!/usr/bin/env python3
"""Host tests for tools/mt7902-efi-install.sh ENOSPC hardening.

Verifies (using temporary mock EFI + Desktop directories, no sudo, no real EFI):
  1. Bash 3.2 syntax check of tools/mt7902-efi-install.sh.
  2. Dry-run preview reports EFI free/required space and makes zero modifications
     (including low-space warning + legacy offload hint).
  3. Successful --apply installs the new kext, archives the previous kext ONLY
     to Desktop (never inside EFI/OC/_mt7902-backups/), stores config.plist +
     BACKUP_INFO.txt on EFI, and updates config.plist cleanly (--rxpath remove).
  4. Low-space pre-flight refusal exits non-zero BEFORE modifying EFI or creating
     backup dirs, and prints a non-destructive mv offload command when legacy
     _mt7902-backups/*.kext directories exist.
  5. Reclaimable-space accounting allows replacing an existing ~3.4 MB kext when
     free space alone < incoming + margin, while refusing the same free space
     for a fresh install with no existing bundle to reclaim.
  6. Copy-failure rollback (simulated mid-copy ENOSPC truncation) restores the
     previous working kext cleanly, leaves no staging dir, and leaves
     config.plist untouched.
  7. --restore from a Desktop backup works, checks EFI space, archives full
     pre-restore kext on Desktop, and keeps EFI pre-restore backup config-only.
"""

from __future__ import annotations

import argparse
import hashlib
import os
from pathlib import Path
import plistlib
import stat
import subprocess
import tempfile


REPO_ROOT = Path(__file__).resolve().parents[2]
INSTALLER = REPO_ROOT / "tools/mt7902-efi-install.sh"
APPLE_GUID = "7C436110-AB2A-4BBB-A880-FE41995C9F82"
KEXT_NAME = "AirportMtkWlan.kext"
EXEC_REL = "Contents/MacOS/AirportMtkWlan"
MARGIN_KB = 2048


def dir_size_kb(path: Path) -> int:
    out = subprocess.check_output(["du", "-sk", str(path)], text=True).strip()
    return int(out.split()[0])


def sha256_file(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def make_mock_kext(parent: Path, marker: str, size_bytes: int = 3_500_000, name: str = KEXT_NAME) -> Path:
    bundle = parent / name
    info_path = bundle / "Contents" / "Info.plist"
    exec_path = bundle / EXEC_REL
    info_path.parent.mkdir(parents=True, exist_ok=True)
    exec_path.parent.mkdir(parents=True, exist_ok=True)

    info = {
        "CFBundleExecutable": "AirportMtkWlan",
        "CFBundleIdentifier": "com.flxxxxddd.AirportMtkWlan",
        "CFBundleName": "AirportMtkWlan",
        "CFBundlePackageType": "KEXT",
        "CFBundleShortVersionString": "2.4.2",
        "CFBundleVersion": "2.4.2",
        "IOKitPersonalities": {
            "MT7902": {
                "IOPCIPrimaryMatch": "0x790214c3",
            }
        },
        "TestMarker": marker,
    }
    with info_path.open("wb") as f:
        plistlib.dump(info, f)

    header = f"MOCK-KEXT-{marker}\n".encode("utf-8")
    pad_byte = marker[0].encode("ascii")
    payload = header + pad_byte * max(0, size_bytes - len(header))
    exec_path.write_bytes(payload)
    exec_path.chmod(0o755)
    return bundle


def make_base_config(boot_args: str = "keepsyms=1 debug=0x100 mtk7902rxpath=1") -> dict:
    return {
        "Kernel": {
            "Add": [
                {
                    "Arch": "x86_64",
                    "BundlePath": "SimpleMtkWlan.kext",
                    "Comment": "Conflicting standalone",
                    "Enabled": True,
                    "ExecutablePath": "Contents/MacOS/SimpleMtkWlan",
                    "MaxKernel": "",
                    "MinKernel": "",
                    "PlistPath": "Contents/Info.plist",
                },
                {
                    "Arch": "x86_64",
                    "BundlePath": KEXT_NAME,
                    "Comment": "Old AirportMtkWlan",
                    "Enabled": True,
                    "ExecutablePath": EXEC_REL,
                    "MaxKernel": "25.99.99",
                    "MinKernel": "25.0.0",
                    "PlistPath": "Contents/Info.plist",
                },
            ],
            "Quirks": {
                "DisableIoMapper": False,
            },
        },
        "NVRAM": {
            "Add": {
                APPLE_GUID: {
                    "boot-args": boot_args,
                }
            },
            "Delete": {
                APPLE_GUID: ["boot-args"],
            },
        },
    }


def make_env(case_root: Path, avail_kb: int | None = None, copy_bin: Path | None = None) -> dict[str, str]:
    home = case_root / "home"
    (home / "Desktop").mkdir(parents=True, exist_ok=True)
    env = os.environ.copy()
    env["HOME"] = str(home)
    env.pop("SUDO_USER", None)
    env.pop("MTK_EFI_AVAIL_KB_OVERRIDE", None)
    env.pop("MTK_EFI_COPY_BIN", None)
    if avail_kb is not None:
        env["MTK_EFI_AVAIL_KB_OVERRIDE"] = str(avail_kb)
    if copy_bin is not None:
        env["MTK_EFI_COPY_BIN"] = str(copy_bin)
    return env


def make_mock_efi(case_root: Path, with_existing_kext: bool = True, legacy_backup_kexts: int = 0) -> tuple[Path, Path]:
    efi = case_root / "mock-efi"
    oc = efi / "EFI" / "OC"
    kexts = oc / "Kexts"
    kexts.mkdir(parents=True, exist_ok=True)
    cfg_path = oc / "config.plist"
    with cfg_path.open("wb") as f:
        plistlib.dump(make_base_config(), f)

    if with_existing_kext:
        make_mock_kext(kexts, marker="OLD", size_bytes=3_500_000)

    for i in range(legacy_backup_kexts):
        bdir = oc / "_mt7902-backups" / f"2026120{i+1}-120000"
        bdir.mkdir(parents=True, exist_ok=True)
        with (bdir / "config.plist").open("wb") as f:
            plistlib.dump(make_base_config(), f)
        make_mock_kext(bdir, marker=f"LEG{i}", size_bytes=3_500_000)

    return efi, cfg_path


def run_installer(args: list[str], env: dict[str, str]) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        ["/bin/bash", str(INSTALLER), *args],
        env=env,
        capture_output=True,
        text=True,
    )


def test_bash_syntax() -> None:
    res = subprocess.run(["/bin/bash", "-n", str(INSTALLER)], capture_output=True, text=True)
    assert res.returncode == 0, f"bash -n failed: {res.stderr}"
    print("[PASS] bash -n tools/mt7902-efi-install.sh")


def test_dry_run_preview(work: Path) -> None:
    case = work / "dry-run"
    efi, cfg_path = make_mock_efi(case, with_existing_kext=True, legacy_backup_kexts=1)
    src_root = case / "src"
    new_kext = make_mock_kext(src_root, marker="NEW", size_bytes=3_500_000)
    cfg_before = cfg_path.read_bytes()
    old_exec_sha = sha256_file(efi / "EFI/OC/Kexts" / KEXT_NAME / EXEC_REL)

    # Normal headroom dry-run
    env = make_env(case, avail_kb=20000)
    res = run_installer(["--efi-path", str(efi), "--kext", str(new_kext), "--os", "tahoe", "--rxpath", "remove"], env)
    assert res.returncode == 0, f"dry-run failed: {res.stderr}\n{res.stdout}"
    for expected in ("DRY-RUN PREVIEW", "EFI Space:", "Available:", "Incoming kext:", "Reclaimable:", "Safety margin:", "Effective free:", "-> OK"):
        assert expected in res.stdout, f"Missing {expected!r} in dry-run output:\n{res.stdout}"
    assert cfg_path.read_bytes() == cfg_before
    assert sha256_file(efi / "EFI/OC/Kexts" / KEXT_NAME / EXEC_REL) == old_exec_sha
    assert not (case / "home/Desktop/mt7902-efi-backups").exists()

    # Low-space dry-run warns and prints offload hint without modifying anything
    env_low = make_env(case, avail_kb=500)
    res_low = run_installer(["--efi-path", str(efi), "--kext", str(new_kext), "--os", "tahoe", "--rxpath", "remove"], env_low)
    assert res_low.returncode == 0, f"low-space dry-run should still exit 0: {res_low.stderr}\n{res_low.stdout}"
    assert "INSUFFICIENT" in res_low.stdout
    assert "WARNING: Insufficient free space" in res_low.stdout
    assert "Legacy .kext backup(s) found" in res_low.stdout
    assert "mv " in res_low.stdout
    assert cfg_path.read_bytes() == cfg_before
    assert sha256_file(efi / "EFI/OC/Kexts" / KEXT_NAME / EXEC_REL) == old_exec_sha
    assert not (case / "home/Desktop/mt7902-efi-backups").exists()
    print("[PASS] dry-run preview (space report + low-space warning + zero modifications)")


def test_apply_desktop_primary_backup(work: Path) -> None:
    case = work / "apply-ok"
    efi, cfg_path = make_mock_efi(case, with_existing_kext=True)
    src_root = case / "src"
    new_kext = make_mock_kext(src_root, marker="NEW", size_bytes=3_500_000)
    old_exec_sha = sha256_file(efi / "EFI/OC/Kexts" / KEXT_NAME / EXEC_REL)
    new_exec_sha = sha256_file(new_kext / EXEC_REL)
    cfg_before = cfg_path.read_bytes()

    env = make_env(case, avail_kb=25000)
    res = run_installer(
        [
            "--efi-path", str(efi),
            "--kext", str(new_kext) + "/",  # verify trailing slash handling too
            "--os", "tahoe",
            "--rxpath", "remove",
            "--cc", "US",
            "--apply",
        ],
        env,
    )
    assert res.returncode == 0, f"--apply failed: {res.stderr}\n{res.stdout}"
    assert "SUCCESS!" in res.stdout

    # New kext installed intact
    installed_exec = efi / "EFI/OC/Kexts" / KEXT_NAME / EXEC_REL
    assert sha256_file(installed_exec) == new_exec_sha
    assert not list((efi / "EFI/OC/Kexts").glob("*.staging-*"))

    # Desktop backup contains config.plist + old kext
    desktop_root = case / "home/Desktop/mt7902-efi-backups"
    desktop_backups = [p for p in desktop_root.iterdir() if p.is_dir()]
    assert len(desktop_backups) == 1
    db = desktop_backups[0]
    assert (db / "config.plist").read_bytes() == cfg_before
    assert sha256_file(db / KEXT_NAME / EXEC_REL) == old_exec_sha

    # EFI backup contains ONLY config.plist + BACKUP_INFO.txt (NO .kext bundles!)
    efi_backup_root = efi / "EFI/OC/_mt7902-backups"
    efi_backups = [p for p in efi_backup_root.iterdir() if p.is_dir()]
    assert len(efi_backups) == 1
    eb = efi_backups[0]
    eb_names = sorted(p.name for p in eb.iterdir())
    assert eb_names == ["BACKUP_INFO.txt", "config.plist"], f"Unexpected EFI backup contents: {eb_names}"
    assert (eb / "config.plist").read_bytes() == cfg_before
    info_text = (eb / "BACKUP_INFO.txt").read_text(encoding="utf-8")
    assert str(db) in info_text
    assert eb.name in info_text

    # config.plist updated cleanly and passes plutil -lint
    lint = subprocess.run(["/usr/bin/plutil", "-lint", str(cfg_path)], capture_output=True, text=True)
    assert lint.returncode == 0
    with cfg_path.open("rb") as f:
        cfg = plistlib.load(f)
    assert cfg["Kernel"]["Quirks"]["DisableIoMapper"] is True
    by_bundle = {e["BundlePath"]: e for e in cfg["Kernel"]["Add"]}
    assert by_bundle["SimpleMtkWlan.kext"]["Enabled"] is False
    assert by_bundle[KEXT_NAME]["Enabled"] is True
    assert by_bundle[KEXT_NAME]["MinKernel"] == "25.0.0"
    assert by_bundle[KEXT_NAME]["MaxKernel"] == "25.99.99"
    boot_args = cfg["NVRAM"]["Add"][APPLE_GUID]["boot-args"].split()
    assert not any(t.startswith("mtk7902rxpath=") for t in boot_args)
    assert "mtk_cc=US" in boot_args
    assert "keepsyms=1" in boot_args
    print("[PASS] --apply installs kext, Desktop-only kext backup, config-only EFI backup, config.plist update")


def test_low_space_refusal_with_legacy_hint(work: Path) -> None:
    case = work / "low-space-refuse"
    efi, cfg_path = make_mock_efi(case, with_existing_kext=True, legacy_backup_kexts=2)
    src_root = case / "src"
    new_kext = make_mock_kext(src_root, marker="NEW", size_bytes=3_500_000)
    cfg_before = cfg_path.read_bytes()
    old_exec_sha = sha256_file(efi / "EFI/OC/Kexts" / KEXT_NAME / EXEC_REL)
    legacy_dirs_before = sorted(p.name for p in (efi / "EFI/OC/_mt7902-backups").iterdir())

    env = make_env(case, avail_kb=1000)
    res = run_installer(["--efi-path", str(efi), "--kext", str(new_kext), "--os", "tahoe", "--apply"], env)
    assert res.returncode != 0, f"Expected refusal on low space, got rc=0:\n{res.stdout}"
    combined = res.stdout + "\n" + res.stderr
    assert "INSUFFICIENT" in combined
    assert "Legacy .kext backup(s) found" in combined
    assert "2 bundle(s)" in combined
    assert "mv " in combined
    assert "Refusing to modify EFI" in combined

    # Nothing modified on EFI or Desktop; legacy backups preserved
    assert cfg_path.read_bytes() == cfg_before
    assert sha256_file(efi / "EFI/OC/Kexts" / KEXT_NAME / EXEC_REL) == old_exec_sha
    assert sorted(p.name for p in (efi / "EFI/OC/_mt7902-backups").iterdir()) == legacy_dirs_before
    assert not (case / "home/Desktop/mt7902-efi-backups").exists()
    print("[PASS] low-space pre-flight refuses cleanly before touching EFI and prints legacy offload hint")


def test_reclaimable_space_accounting(work: Path) -> None:
    # Replacing an existing ~3.4 MB kext when avail < incoming + margin, but avail + existing >= incoming + margin
    case_replace = work / "reclaim-replace"
    efi_r, cfg_r = make_mock_efi(case_replace, with_existing_kext=True)
    src_r = case_replace / "src"
    new_kext_r = make_mock_kext(src_r, marker="NEW", size_bytes=3_500_000)
    incoming_kb = dir_size_kb(new_kext_r)
    existing_kb = dir_size_kb(efi_r / "EFI/OC/Kexts" / KEXT_NAME)
    # Pick avail strictly below (incoming + margin) but >= (incoming + margin - existing)
    avail_kb = incoming_kb + MARGIN_KB - existing_kb + 256
    assert avail_kb < incoming_kb + MARGIN_KB
    assert avail_kb + existing_kb >= incoming_kb + MARGIN_KB

    env_r = make_env(case_replace, avail_kb=avail_kb)
    res_r = run_installer(["--efi-path", str(efi_r), "--kext", str(new_kext_r), "--os", "tahoe", "--apply"], env_r)
    assert res_r.returncode == 0, f"Expected reclaimable replace to succeed (avail={avail_kb}): {res_r.stderr}\n{res_r.stdout}"
    assert "relies on reclaiming" in res_r.stdout
    assert sha256_file(efi_r / "EFI/OC/Kexts" / KEXT_NAME / EXEC_REL) == sha256_file(new_kext_r / EXEC_REL)
    assert not list((efi_r / "EFI/OC/_mt7902-backups").rglob("*.kext"))

    # Exact same avail_kb on a FRESH install (no existing kext to reclaim) must be refused!
    case_fresh = work / "reclaim-fresh"
    efi_f, cfg_f = make_mock_efi(case_fresh, with_existing_kext=False)
    src_f = case_fresh / "src"
    new_kext_f = make_mock_kext(src_f, marker="NEW", size_bytes=3_500_000)
    cfg_f_before = cfg_f.read_bytes()

    env_f = make_env(case_fresh, avail_kb=avail_kb)
    res_f = run_installer(["--efi-path", str(efi_f), "--kext", str(new_kext_f), "--os", "tahoe", "--apply"], env_f)
    assert res_f.returncode != 0, f"Expected fresh install without reclaim to be refused (avail={avail_kb}):\n{res_f.stdout}"
    assert "INSUFFICIENT" in res_f.stdout
    assert cfg_f.read_bytes() == cfg_f_before
    assert not (efi_f / "EFI/OC/Kexts" / KEXT_NAME).exists()
    print(f"[PASS] reclaimable-space accounting (replace succeeded, fresh refused at avail={avail_kb} KB)")


def test_copy_failure_rollback(work: Path) -> None:
    case = work / "copy-rollback"
    efi, cfg_path = make_mock_efi(case, with_existing_kext=True)
    src_root = case / "src"
    new_kext = make_mock_kext(src_root, marker="NEW", size_bytes=3_500_000)
    old_exec_sha = sha256_file(efi / "EFI/OC/Kexts" / KEXT_NAME / EXEC_REL)
    cfg_before = cfg_path.read_bytes()

    # Fake cp that simulates mid-copy ENOSPC leaving a truncated kext bundle
    fake_cp = case / "fake-cp-enospc.sh"
    fake_cp.write_text(
        """#!/usr/bin/env bash
set -euo pipefail
# Invoked as: fake-cp -R <src> <dst>
dst="$3"
mkdir -p "$dst/Contents/MacOS"
printf 'TRUNCATED' > "$dst/Contents/MacOS/AirportMtkWlan"
echo "cp: fcopyfile failed: No space left on device" >&2
exit 1
""",
        encoding="utf-8",
    )
    fake_cp.chmod(fake_cp.stat().st_mode | stat.S_IXUSR)

    env = make_env(case, avail_kb=25000, copy_bin=fake_cp)
    res = run_installer(["--efi-path", str(efi), "--kext", str(new_kext), "--os", "tahoe", "--rxpath", "remove", "--apply"], env)
    assert res.returncode != 0, f"Expected failure on simulated ENOSPC:\n{res.stdout}"
    combined = res.stdout + "\n" + res.stderr
    assert "No space left on device" in combined
    assert "Rollback OK: restored previous" in combined

    # Previous working kext must be intact, no staging dir left, config.plist untouched
    assert sha256_file(efi / "EFI/OC/Kexts" / KEXT_NAME / EXEC_REL) == old_exec_sha
    assert not list((efi / "EFI/OC/Kexts").glob("*.staging-*"))
    assert cfg_path.read_bytes() == cfg_before
    # No EFI backup should have been written for the aborted install
    assert not (efi / "EFI/OC/_mt7902-backups").exists()
    # Intact Desktop backup must still exist
    desktop_backups = list((case / "home/Desktop/mt7902-efi-backups").iterdir())
    assert len(desktop_backups) == 1
    assert sha256_file(desktop_backups[0] / KEXT_NAME / EXEC_REL) == old_exec_sha
    print("[PASS] copy-failure rollback restores previous kext cleanly and leaves config.plist untouched")


def test_restore_from_desktop_backup(work: Path) -> None:
    case = work / "restore-flow"
    efi, cfg_path = make_mock_efi(case, with_existing_kext=True)
    src_root = case / "src"
    new_kext = make_mock_kext(src_root, marker="NEW", size_bytes=3_500_000)
    orig_cfg = cfg_path.read_bytes()
    old_exec_sha = sha256_file(efi / "EFI/OC/Kexts" / KEXT_NAME / EXEC_REL)
    new_exec_sha = sha256_file(new_kext / EXEC_REL)

    # First apply update so Desktop backup holds original state
    env = make_env(case, avail_kb=25000)
    res_apply = run_installer(
        ["--efi-path", str(efi), "--kext", str(new_kext), "--os", "tahoe", "--rxpath", "remove", "--apply"],
        env,
    )
    assert res_apply.returncode == 0, f"setup --apply failed: {res_apply.stderr}\n{res_apply.stdout}"
    apply_cfg = cfg_path.read_bytes()
    assert apply_cfg != orig_cfg
    desktop_root = case / "home/Desktop/mt7902-efi-backups"
    desktop_backup = [p for p in desktop_root.iterdir() if p.is_dir()][0]

    # Dry-run restore checks space and modifies nothing
    res_dry = run_installer(["--efi-path", str(efi), "--restore", str(desktop_backup)], env)
    assert res_dry.returncode == 0, f"restore dry-run failed: {res_dry.stderr}\n{res_dry.stdout}"
    assert "EFI Space:" in res_dry.stdout
    assert "DRY-RUN" in res_dry.stdout
    assert cfg_path.read_bytes() == apply_cfg
    assert sha256_file(efi / "EFI/OC/Kexts" / KEXT_NAME / EXEC_REL) == new_exec_sha

    # Low-space restore refuses before touching anything
    env_low = make_env(case, avail_kb=500)
    res_low = run_installer(["--efi-path", str(efi), "--restore", str(desktop_backup), "--apply"], env_low)
    assert res_low.returncode != 0
    assert "INSUFFICIENT" in res_low.stdout
    assert cfg_path.read_bytes() == apply_cfg
    assert sha256_file(efi / "EFI/OC/Kexts" / KEXT_NAME / EXEC_REL) == new_exec_sha

    # Successful restore from Desktop backup
    res_restore = run_installer(["--efi-path", str(efi), "--restore", str(desktop_backup), "--apply"], env)
    assert res_restore.returncode == 0, f"restore --apply failed: {res_restore.stderr}\n{res_restore.stdout}"
    assert cfg_path.read_bytes() == orig_cfg
    assert sha256_file(efi / "EFI/OC/Kexts" / KEXT_NAME / EXEC_REL) == old_exec_sha

    # EFI pre-restore backup must NOT contain any .kext bundle
    pre_efi_dirs = [p for p in (efi / "EFI/OC/_mt7902-backups").iterdir() if p.name.startswith("pre-restore-")]
    assert len(pre_efi_dirs) == 1
    assert sorted(p.name for p in pre_efi_dirs[0].iterdir()) == ["BACKUP_INFO.txt", "config.plist"]
    assert not list((efi / "EFI/OC/_mt7902-backups").rglob("*.kext"))

    # Desktop pre-restore backup holds the replaced NEW kext + apply config.plist
    pre_desk_dirs = [p for p in desktop_root.iterdir() if p.name.startswith("pre-restore-")]
    assert len(pre_desk_dirs) == 1
    assert (pre_desk_dirs[0] / "config.plist").read_bytes() == apply_cfg
    assert sha256_file(pre_desk_dirs[0] / KEXT_NAME / EXEC_REL) == new_exec_sha
    print("[PASS] --restore from Desktop backup (dry-run, low-space refusal, apply, config-only EFI backup)")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--work-dir", type=Path, default=None, help="Directory to retain test artifacts in")
    args = parser.parse_args()

    if args.work_dir is not None:
        work = args.work_dir.resolve()
        work.mkdir(parents=True, exist_ok=True)
    else:
        work = Path(tempfile.mkdtemp(prefix="mt7902-efi-install-test-"))

    test_bash_syntax()
    test_dry_run_preview(work)
    test_apply_desktop_primary_backup(work)
    test_low_space_refusal_with_legacy_hint(work)
    test_reclaimable_space_accounting(work)
    test_copy_failure_rollback(work)
    test_restore_from_desktop_backup(work)
    print(f"ALL PASS (artifacts retained in {work})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
