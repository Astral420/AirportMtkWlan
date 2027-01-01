#!/usr/bin/env python3
"""Host tests for tools/mt7902-bt-efi-install.sh.

Verifies (using temporary mock EFI + Desktop directories, overriding HOME so
real ~/Desktop and real EFI are never touched):
  1. Bash 3.2 syntax check (bash -n).
  2. Dry-run preview leaves synthetic EFI completely untouched (SHA-256 identical),
     reports space and planned changes, and warns on low space with offload hint.
  3. --apply with --bt-dir (retained BT1/BT2 layout and flat layout) and with
     --bt1/--bt2 installs both kexts, preserves AirportMtkWlan.kext & mtk_cc=PH,
     orders AirportMtkBtPatcher.kext immediately after Lilu.kext and
     AirportMtkBtFw.kext immediately after Patcher, deduplicates entries, disables
     all conflicting BT kexts without deleting their files, sets Tahoe boot-args
     (strips -ibtcompatbeta) & NVRAM Add/Delete (preserving non-empty
     bluetoothInternalControllerInfo), sets DisableIoMapper=True, creates Desktop
     full backup and lightweight config-only EFI backup (no .kext on EFI).
  4. Fails clearly when Lilu.kext is missing or disabled (and succeeds with
     --allow-missing-lilu).
  5. Diagnostic boot-arg flags (--no-7902-srs, --clear-7902-srs, --2m-phy,
     --ext-scan-diag, --fw-reset-off, --extra-args), --os sequoia,
     --no-nvram-bt, --keep-conflicts, --no-fix-iomapper, and existing value
     preservation.
  6. Low-space pre-flight refusal with legacy offload hint + reclaimable-space
     accounting.
  7. Copy-failure rollback on BT1 after BT2 succeeds restores both kexts and
     leaves config.plist untouched with no staging dirs or stray EFI backup.
  8. --restore restores config.plist & backed-up BT kexts, and cleanly handles
     pre-BT backups (config.plist only, no .kext bundles).
  9. --uninstall (and --uninstall --remove-bt-nvram) cleanly removes BT entries
     (and optionally BT NVRAM/boot-args) while preserving Wi-Fi completely.
 10. Pre-flight bundle validation rejects wrong CFBundleIdentifier, missing/bad
     MT7902 VID:PID personality, missing Lilu dependency, and non-KEXTBUNDLE
     executables.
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
INSTALLER = REPO_ROOT / "tools/mt7902-bt-efi-install.sh"
APPLE_GUID = "7C436110-AB2A-4BBB-A880-FE41995C9F82"
BT1_NAME = "AirportMtkBtFw.kext"
BT2_NAME = "AirportMtkBtPatcher.kext"
BT1_EXEC_REL = "Contents/MacOS/AirportMtkBtFw"
BT2_EXEC_REL = "Contents/MacOS/AirportMtkBtPatcher"
BT1_ID = "com.arxusion.AirportMtkBtFw"
BT2_ID = "com.arxusion.AirportMtkBtPatcher"
MARGIN_KB = 2048

CONFLICTING_BT_KEXTS = [
    "BlueToolFixup.kext",
    "BrcmPatchRAM.kext",
    "BrcmPatchRAM2.kext",
    "BrcmPatchRAM3.kext",
    "BrcmBluetoothInjector.kext",
    "BrcmBluetoothInjectorLegacy.kext",
    "BrcmFirmwareData.kext",
    "BrcmFirmwareRepo.kext",
    "IntelBluetoothFirmware.kext",
    "IntelBluetoothInjector.kext",
    "IntelBTPatcher.kext",
    "MtkWirelessBT.kext",
    "SimpleMtkBtPatcher.kext",
    "SimpleMtkBtFw.kext",
]


def dir_size_kb(path: Path) -> int:
    out = subprocess.check_output(["du", "-sk", str(path)], text=True).strip()
    return int(out.split()[0])


def sha256_file(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def snapshot_tree(root: Path) -> dict[str, str]:
    snap: dict[str, str] = {}
    for p in sorted(root.rglob("*")):
        rel = str(p.relative_to(root))
        if p.is_file():
            snap[rel] = sha256_file(p)
        elif p.is_dir():
            snap[rel + "/"] = "<dir>"
    return snap


def build_stub_kext_macho(out_path: Path, marker: str, work_dir: Path) -> None:
    """Build a tiny real x86_64 KEXTBUNDLE Mach-O stub so otool/dwarfdump pass."""
    work_dir.mkdir(parents=True, exist_ok=True)
    src = work_dir / f"stub_{hashlib.md5(marker.encode()).hexdigest()[:8]}.c"
    obj = src.with_suffix(".o")
    pad_bytes = 256 * 1024
    src.write_text(
        f'const char test_marker[] = "MOCK-BT-{marker}";\n'
        f'const char test_pad[{pad_bytes}] = {{ 1 }};\n'
        'int _stub_start(void) { return 0; }\n'
        'int _stub_stop(void) { return 0; }\n',
        encoding="utf-8",
    )
    subprocess.run(
        ["/usr/bin/clang", "-target", "x86_64-apple-macos10.12", "-mkernel", "-fno-builtin", "-fno-common", "-nostdlib", "-c", str(src), "-o", str(obj)],
        check=True,
        capture_output=True,
    )
    out_path.parent.mkdir(parents=True, exist_ok=True)
    subprocess.run(
        ["/usr/bin/ld", "-arch", "x86_64", "-kext", "-static", "-macos_version_min", "10.12", "-undefined", "dynamic_lookup", "-o", str(out_path), str(obj)],
        check=True,
        capture_output=True,
    )
    out_path.chmod(0o755)


def make_bt1_bundle(
    parent: Path,
    marker: str,
    stub_work: Path,
    bundle_id: str = BT1_ID,
    include_mt7902: bool = True,
    vid: int = 5075,
    pid: int = 13718,
    fake_exec: bool = False,
) -> Path:
    bundle = parent / BT1_NAME
    info_path = bundle / "Contents" / "Info.plist"
    exec_path = bundle / BT1_EXEC_REL
    info_path.parent.mkdir(parents=True, exist_ok=True)
    exec_path.parent.mkdir(parents=True, exist_ok=True)

    personalities: dict = {}
    if include_mt7902:
        personalities["AirportMtkBtFw_MT7902_13d3_3596"] = {
            "CFBundleIdentifier": bundle_id,
            "IOClass": "AirportMtkBtFw",
            "IOProviderClass": "IOUSBHostDevice",
            "idVendor": vid,
            "idProduct": pid,
        }
    info = {
        "CFBundleExecutable": "AirportMtkBtFw",
        "CFBundleIdentifier": bundle_id,
        "CFBundleName": "AirportMtkBtFw",
        "CFBundlePackageType": "KEXT",
        "CFBundleShortVersionString": "2.4.8",
        "CFBundleVersion": "2.4.8",
        "IOKitPersonalities": personalities,
        "TestMarker": marker,
    }
    with info_path.open("wb") as f:
        plistlib.dump(info, f)

    if fake_exec:
        exec_path.write_bytes(b"NOT-A-MACHO-" + marker.encode("utf-8"))
        exec_path.chmod(0o755)
    else:
        build_stub_kext_macho(exec_path, f"BT1-{marker}", stub_work)
    return bundle


def make_bt2_bundle(
    parent: Path,
    marker: str,
    stub_work: Path,
    bundle_id: str = BT2_ID,
    include_lilu: bool = True,
    fake_exec: bool = False,
) -> Path:
    bundle = parent / BT2_NAME
    info_path = bundle / "Contents" / "Info.plist"
    exec_path = bundle / BT2_EXEC_REL
    info_path.parent.mkdir(parents=True, exist_ok=True)
    exec_path.parent.mkdir(parents=True, exist_ok=True)

    libs = {"com.apple.kpi.iokit": "12.0.0"}
    if include_lilu:
        libs["as.vit9696.Lilu"] = "1.2.0"

    info = {
        "CFBundleExecutable": "AirportMtkBtPatcher",
        "CFBundleIdentifier": bundle_id,
        "CFBundleName": "AirportMtkBtPatcher",
        "CFBundlePackageType": "KEXT",
        "CFBundleShortVersionString": "2.4.8",
        "CFBundleVersion": "2.4.8",
        "OSBundleLibraries": libs,
        "TestMarker": marker,
    }
    with info_path.open("wb") as f:
        plistlib.dump(info, f)

    if fake_exec:
        exec_path.write_bytes(b"NOT-A-MACHO-" + marker.encode("utf-8"))
        exec_path.chmod(0o755)
    else:
        build_stub_kext_macho(exec_path, f"BT2-{marker}", stub_work)
    return bundle


def kext_entry(bundle_path: str, enabled: bool = True, comment: str = "") -> dict:
    name = bundle_path.split("/")[-1].removesuffix(".kext")
    return {
        "Arch": "x86_64",
        "BundlePath": bundle_path,
        "Comment": comment or name,
        "Enabled": enabled,
        "ExecutablePath": f"Contents/MacOS/{name}",
        "MaxKernel": "",
        "MinKernel": "",
        "PlistPath": "Contents/Info.plist",
    }


def make_base_config(
    *,
    include_lilu: bool = True,
    lilu_enabled: bool = True,
    include_conflicts: bool = True,
    include_dupes: bool = True,
    boot_args: str = "keepsyms=1 debug=0x100 mtk_cc=PH -ibtcompatbeta",
    ctrl_info: bytes | None = None,
    disable_iomapper: bool = False,
) -> dict:
    kadd: list[dict] = []
    if include_lilu:
        kadd.append(kext_entry("Lilu.kext", enabled=lilu_enabled, comment="Lilu"))
    kadd.append(kext_entry("VirtualSMC.kext", enabled=True, comment="VirtualSMC"))
    kadd.append(
        {
            "Arch": "x86_64",
            "BundlePath": "AirportMtkWlan.kext",
            "Comment": "MT7902 Wi-Fi",
            "Enabled": True,
            "ExecutablePath": "Contents/MacOS/AirportMtkWlan",
            "MaxKernel": "25.99.99",
            "MinKernel": "25.0.0",
            "PlistPath": "Contents/Info.plist",
        }
    )
    if include_conflicts:
        for name in CONFLICTING_BT_KEXTS:
            kadd.append(kext_entry(name, enabled=True, comment=f"Conflict {name}"))
    if include_dupes:
        kadd.append(kext_entry("SimpleMtkBtFw.kext", enabled=True, comment="Duplicate SimpleMtkBtFw"))
        kadd.append(kext_entry("AirportMtkBtPatcher.kext", enabled=False, comment="Old Patcher 1"))
        kadd.append(kext_entry("AirportMtkBtPatcher.kext", enabled=True, comment="Old Patcher 2"))
        kadd.append(kext_entry("AirportMtkBtFw.kext", enabled=True, comment="Old Fw"))

    apple_nv: dict = {"boot-args": boot_args}
    if ctrl_info is not None:
        apple_nv["bluetoothInternalControllerInfo"] = ctrl_info

    return {
        "Kernel": {
            "Add": kadd,
            "Quirks": {"DisableIoMapper": disable_iomapper},
        },
        "NVRAM": {
            "Add": {APPLE_GUID: apple_nv},
            "Delete": {APPLE_GUID: ["boot-args"]},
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


def make_mock_efi(
    case_root: Path,
    stub_work: Path,
    *,
    config: dict | None = None,
    with_existing_bt: bool = False,
    with_conflict_files: bool = False,
    legacy_backup_kexts: int = 0,
) -> tuple[Path, Path]:
    efi = case_root / "mock-efi"
    oc = efi / "EFI" / "OC"
    kexts = oc / "Kexts"
    kexts.mkdir(parents=True, exist_ok=True)
    cfg_path = oc / "config.plist"
    with cfg_path.open("wb") as f:
        plistlib.dump(config if config is not None else make_base_config(), f)

    # Always include AirportMtkWlan.kext placeholder to verify Wi-Fi is never touched
    wifi_exec = kexts / "AirportMtkWlan.kext" / "Contents" / "MacOS" / "AirportMtkWlan"
    wifi_exec.parent.mkdir(parents=True, exist_ok=True)
    wifi_exec.write_bytes(b"WIFI-UNTOUCHED")

    if with_existing_bt:
        make_bt1_bundle(kexts, marker="OLD", stub_work=stub_work)
        make_bt2_bundle(kexts, marker="OLD", stub_work=stub_work)

    if with_conflict_files:
        for name in ("BlueToolFixup.kext", "IntelBluetoothFirmware.kext", "SimpleMtkBtFw.kext"):
            p = kexts / name / "Contents" / "Info.plist"
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_bytes(b"placeholder")

    for i in range(legacy_backup_kexts):
        bdir = oc / "_mt7902-bt-backups" / f"2026120{i+1}-120000"
        bdir.mkdir(parents=True, exist_ok=True)
        with (bdir / "config.plist").open("wb") as f:
            plistlib.dump(make_base_config(), f)
        make_bt1_bundle(bdir, marker=f"LEG{i}", stub_work=stub_work)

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
    print("[PASS] bash -n tools/mt7902-bt-efi-install.sh")


def test_dry_run_preview(work: Path, stub_work: Path) -> None:
    case = work / "dry-run"
    efi, _ = make_mock_efi(case, stub_work, with_existing_bt=True, legacy_backup_kexts=1)
    bt_dir = case / "retained-run"
    make_bt1_bundle(bt_dir / "BT1", "NEW", stub_work)
    make_bt2_bundle(bt_dir / "BT2", "NEW", stub_work)
    before = snapshot_tree(efi)

    env = make_env(case, avail_kb=20000)
    res = run_installer(["--efi-path", str(efi), "--bt-dir", str(bt_dir), "--os", "tahoe"], env)
    assert res.returncode == 0, f"dry-run failed: {res.stderr}\n{res.stdout}"
    for expected in ("DRY-RUN PREVIEW", "BT1 UUID:", "BT2 UUID:", "EFI Space:", "-> OK", "Planned OpenCore config.plist Changes"):
        assert expected in res.stdout, f"Missing {expected!r} in:\n{res.stdout}"
    assert snapshot_tree(efi) == before
    assert not (case / "home/Desktop/mt7902-bt-efi-backups").exists()

    # Low-space dry-run warns and prints offload hint without modifying EFI
    env_low = make_env(case, avail_kb=500)
    res_low = run_installer(["--efi-path", str(efi), "--bt-dir", str(bt_dir), "--os", "tahoe"], env_low)
    assert res_low.returncode == 0, f"low-space dry-run should exit 0: {res_low.stderr}\n{res_low.stdout}"
    assert "INSUFFICIENT" in res_low.stdout
    assert "WARNING: Insufficient free space" in res_low.stdout
    assert "Legacy .kext backup(s) found" in res_low.stdout
    assert "mv " in res_low.stdout
    assert snapshot_tree(efi) == before
    print("[PASS] dry-run preview (zero modifications + low-space warning + offload hint)")


def test_apply_bt_dir_and_explicit_paths(work: Path, stub_work: Path) -> None:
    # 1. Retained BT1/BT2 layout with existing non-empty bluetoothInternalControllerInfo
    case = work / "apply-bt-dir"
    custom_ctrl = bytes.fromhex("112233445566778899aabbccddeeff")
    efi, cfg_path = make_mock_efi(
        case,
        stub_work,
        config=make_base_config(ctrl_info=custom_ctrl),
        with_existing_bt=True,
        with_conflict_files=True,
    )
    bt_dir = case / "retained-run"
    new_bt1 = make_bt1_bundle(bt_dir / "BT1", "NEW", stub_work)
    new_bt2 = make_bt2_bundle(bt_dir / "BT2", "NEW", stub_work)
    old_bt1_sha = sha256_file(efi / "EFI/OC/Kexts" / BT1_NAME / BT1_EXEC_REL)
    old_bt2_sha = sha256_file(efi / "EFI/OC/Kexts" / BT2_NAME / BT2_EXEC_REL)
    new_bt1_sha = sha256_file(new_bt1 / BT1_EXEC_REL)
    new_bt2_sha = sha256_file(new_bt2 / BT2_EXEC_REL)
    cfg_before = cfg_path.read_bytes()

    env = make_env(case, avail_kb=25000)
    res = run_installer(["--efi-path", str(efi), "--bt-dir", str(bt_dir) + "/", "--os", "tahoe", "--apply"], env)
    assert res.returncode == 0, f"--apply --bt-dir failed: {res.stderr}\n{res.stdout}"
    assert "SUCCESS!" in res.stdout

    # Both kexts installed cleanly, Wi-Fi and conflict kext files preserved on disk
    assert sha256_file(efi / "EFI/OC/Kexts" / BT1_NAME / BT1_EXEC_REL) == new_bt1_sha
    assert sha256_file(efi / "EFI/OC/Kexts" / BT2_NAME / BT2_EXEC_REL) == new_bt2_sha
    assert (efi / "EFI/OC/Kexts/AirportMtkWlan.kext/Contents/MacOS/AirportMtkWlan").read_bytes() == b"WIFI-UNTOUCHED"
    for name in ("BlueToolFixup.kext", "IntelBluetoothFirmware.kext", "SimpleMtkBtFw.kext"):
        assert (efi / "EFI/OC/Kexts" / name / "Contents/Info.plist").exists()
    assert not list((efi / "EFI/OC/Kexts").glob("*.staging-*"))

    # Desktop backup contains config.plist + old BT1 + old BT2
    db_dirs = list((case / "home/Desktop/mt7902-bt-efi-backups").iterdir())
    assert len(db_dirs) == 1
    db = db_dirs[0]
    assert (db / "config.plist").read_bytes() == cfg_before
    assert sha256_file(db / BT1_NAME / BT1_EXEC_REL) == old_bt1_sha
    assert sha256_file(db / BT2_NAME / BT2_EXEC_REL) == old_bt2_sha

    # EFI backup is lightweight (NO .kext bundles)
    eb_dirs = list((efi / "EFI/OC/_mt7902-bt-backups").iterdir())
    assert len(eb_dirs) == 1
    eb = eb_dirs[0]
    assert sorted(p.name for p in eb.iterdir()) == ["BACKUP_INFO.txt", "config.plist"]
    assert (eb / "config.plist").read_bytes() == cfg_before
    assert not list((efi / "EFI/OC/_mt7902-bt-backups").rglob("*.kext"))

    # Check config.plist structure, ordering, conflicts, Wi-Fi preservation, NVRAM
    assert subprocess.run(["/usr/bin/plutil", "-lint", str(cfg_path)], capture_output=True).returncode == 0
    cfg = plistlib.loads(cfg_path.read_bytes())
    assert cfg["Kernel"]["Quirks"]["DisableIoMapper"] is True
    kadd = cfg["Kernel"]["Add"]
    names = [e["BundlePath"] for e in kadd]
    assert names.count(BT2_NAME) == 1
    assert names.count(BT1_NAME) == 1
    assert names.count("SimpleMtkBtFw.kext") == 1
    lilu_idx = names.index("Lilu.kext")
    assert names[lilu_idx + 1] == BT2_NAME
    assert names[lilu_idx + 2] == BT1_NAME
    assert "AirportMtkWlan.kext" in names
    by_bundle = {e["BundlePath"]: e for e in kadd}
    assert by_bundle["AirportMtkWlan.kext"]["Enabled"] is True
    assert by_bundle["AirportMtkWlan.kext"]["MinKernel"] == "25.0.0"
    for c_name in CONFLICTING_BT_KEXTS:
        assert by_bundle[c_name]["Enabled"] is False, f"{c_name} should be disabled"

    apple_nv = cfg["NVRAM"]["Add"][APPLE_GUID]
    args = apple_nv["boot-args"].split()
    assert "mtk_cc=PH" in args
    assert "keepsyms=1" in args
    assert "-ibtcompatbeta" not in args
    assert "bt_pcie_srs=1" in args
    assert "bt-transport-override=0" in args
    assert apple_nv["bluetoothInternalControllerInfo"] == custom_ctrl
    assert apple_nv["bluetoothExternalDongleFailed"] == b"\x00"
    del_list = cfg["NVRAM"]["Delete"][APPLE_GUID]
    assert "bluetoothInternalControllerInfo" in del_list
    assert "bluetoothExternalDongleFailed" in del_list

    # 2. Flat --bt-dir and explicit --bt1/--bt2 with missing ctrl_info -> sets 14 zero bytes
    case2 = work / "apply-explicit"
    efi2, cfg2_path = make_mock_efi(case2, stub_work, config=make_base_config(ctrl_info=None))
    flat_dir = case2 / "flat"
    bt1_f = make_bt1_bundle(flat_dir, "FLAT", stub_work)
    bt2_f = make_bt2_bundle(flat_dir, "FLAT", stub_work)
    env2 = make_env(case2, avail_kb=25000)
    res2 = run_installer(["--efi-path", str(efi2), "--bt1", str(bt1_f), "--bt2", str(bt2_f), "--apply"], env2)
    assert res2.returncode == 0, f"--apply --bt1/--bt2 failed: {res2.stderr}\n{res2.stdout}"
    cfg2 = plistlib.loads(cfg2_path.read_bytes())
    assert cfg2["NVRAM"]["Add"][APPLE_GUID]["bluetoothInternalControllerInfo"] == b"\x00" * 14

    case3 = work / "apply-flat-dir"
    efi3, _ = make_mock_efi(case3, stub_work)
    env3 = make_env(case3, avail_kb=25000)
    res3 = run_installer(["--efi-path", str(efi3), "--bt-dir", str(flat_dir), "--apply"], env3)
    assert res3.returncode == 0, f"--apply flat --bt-dir failed: {res3.stderr}\n{res3.stdout}"
    assert sha256_file(efi3 / "EFI/OC/Kexts" / BT1_NAME / BT1_EXEC_REL) == sha256_file(bt1_f / BT1_EXEC_REL)
    print("[PASS] --apply (--bt-dir retained/flat, --bt1/--bt2, ordering, conflicts, Tahoe NVRAM, backups)")


def test_lilu_requirement(work: Path, stub_work: Path) -> None:
    bt_dir = work / "lilu-bts"
    make_bt1_bundle(bt_dir / "BT1", "LILU", stub_work)
    make_bt2_bundle(bt_dir / "BT2", "LILU", stub_work)

    # Missing Lilu
    case_m = work / "lilu-missing"
    efi_m, cfg_m = make_mock_efi(case_m, stub_work, config=make_base_config(include_lilu=False))
    before_m = cfg_m.read_bytes()
    env_m = make_env(case_m, avail_kb=25000)
    res_m = run_installer(["--efi-path", str(efi_m), "--bt-dir", str(bt_dir), "--apply"], env_m)
    assert res_m.returncode != 0
    assert "Lilu.kext is missing" in (res_m.stdout + res_m.stderr)
    assert cfg_m.read_bytes() == before_m
    assert not (efi_m / "EFI/OC/Kexts" / BT1_NAME).exists()

    # Disabled Lilu
    case_d = work / "lilu-disabled"
    efi_d, cfg_d = make_mock_efi(case_d, stub_work, config=make_base_config(include_lilu=True, lilu_enabled=False))
    before_d = cfg_d.read_bytes()
    env_d = make_env(case_d, avail_kb=25000)
    res_d = run_installer(["--efi-path", str(efi_d), "--bt-dir", str(bt_dir), "--apply"], env_d)
    assert res_d.returncode != 0
    assert "Lilu.kext is disabled" in (res_d.stdout + res_d.stderr)
    assert cfg_d.read_bytes() == before_d

    # Override with --allow-missing-lilu
    res_ok = run_installer(["--efi-path", str(efi_m), "--bt-dir", str(bt_dir), "--allow-missing-lilu", "--apply"], env_m)
    assert res_ok.returncode == 0, f"--allow-missing-lilu failed: {res_ok.stderr}\n{res_ok.stdout}"
    print("[PASS] Lilu.kext requirement (missing/disabled fail clearly, --allow-missing-lilu overrides)")


def test_diagnostic_and_config_flags(work: Path, stub_work: Path) -> None:
    bt_dir = work / "diag-bts"
    make_bt1_bundle(bt_dir / "BT1", "DIAG", stub_work)
    make_bt2_bundle(bt_dir / "BT2", "DIAG", stub_work)

    # All diagnostic flags
    case = work / "diag-flags"
    efi, cfg_path = make_mock_efi(
        case,
        stub_work,
        config=make_base_config(boot_args="mtk_cc=PH bt_pcie_srs=0 -mtkbtno7902srs"),
    )
    env = make_env(case, avail_kb=25000)
    res = run_installer(
        [
            "--efi-path", str(efi),
            "--bt-dir", str(bt_dir),
            "--os", "tahoe",
            "--clear-7902-srs",
            "--2m-phy",
            "--ext-scan-diag",
            "--fw-reset-off",
            "--extra-args", "-mtkbtnoaaclc custom=1",
            "--keep-conflicts",
            "--no-fix-iomapper",
            "--apply",
        ],
        env,
    )
    assert res.returncode == 0, f"diag flags failed: {res.stderr}\n{res.stdout}"
    cfg = plistlib.loads(cfg_path.read_bytes())
    assert cfg["Kernel"]["Quirks"]["DisableIoMapper"] is False
    by_bundle = {e["BundlePath"]: e for e in cfg["Kernel"]["Add"]}
    assert by_bundle["BlueToolFixup.kext"]["Enabled"] is True
    args = cfg["NVRAM"]["Add"][APPLE_GUID]["boot-args"].split()
    assert "mtk_cc=PH" in args
    assert "bt_pcie_srs=0" in args  # respected existing user value
    assert "bt-transport-override=0" in args
    assert "-mtkbtno7902srs" not in args
    for tok in ("-mtkbt2mphy", "-mtkbtextscan", "-mtkbtfwresetoff", "-mtkbtnoaaclc", "custom=1"):
        assert tok in args, f"Missing {tok} in {args}"

    # --no-7902-srs + --os sequoia
    case2 = work / "diag-sequoia"
    efi2, cfg2_path = make_mock_efi(case2, stub_work, config=make_base_config(boot_args="mtk_cc=PH -ibtcompatbeta"))
    env2 = make_env(case2, avail_kb=25000)
    res2 = run_installer(["--efi-path", str(efi2), "--bt-dir", str(bt_dir), "--os", "sequoia", "--no-7902-srs", "--apply"], env2)
    assert res2.returncode == 0, f"sequoia --no-7902-srs failed: {res2.stderr}\n{res2.stdout}"
    cfg2 = plistlib.loads(cfg2_path.read_bytes())
    args2 = cfg2["NVRAM"]["Add"][APPLE_GUID]["boot-args"].split()
    assert "-mtkbtno7902srs" in args2
    assert "-ibtcompatbeta" not in args2
    assert not any(t.startswith("bt_pcie_srs=") for t in args2)

    # --no-nvram-bt leaves NVRAM untouched
    case3 = work / "diag-no-nvram"
    orig_cfg = make_base_config(boot_args="mtk_cc=PH -ibtcompatbeta")
    efi3, cfg3_path = make_mock_efi(case3, stub_work, config=orig_cfg)
    env3 = make_env(case3, avail_kb=25000)
    res3 = run_installer(["--efi-path", str(efi3), "--bt-dir", str(bt_dir), "--no-nvram-bt", "--apply"], env3)
    assert res3.returncode == 0
    cfg3 = plistlib.loads(cfg3_path.read_bytes())
    assert cfg3["NVRAM"] == orig_cfg["NVRAM"]
    print("[PASS] diagnostic/config flags (--no-7902-srs, --clear-7902-srs, --2m-phy, --ext-scan-diag, --fw-reset-off, --extra-args, sequoia, --no-nvram-bt)")


def test_space_guard_and_reclaim(work: Path, stub_work: Path) -> None:
    bt_dir = work / "space-bts"
    bt1 = make_bt1_bundle(bt_dir / "BT1", "SPC", stub_work)
    bt2 = make_bt2_bundle(bt_dir / "BT2", "SPC", stub_work)
    incoming_kb = dir_size_kb(bt1) + dir_size_kb(bt2)

    # Low space refusal with legacy hint
    case_low = work / "space-low"
    efi_l, cfg_l = make_mock_efi(case_low, stub_work, with_existing_bt=True, legacy_backup_kexts=1)
    before_l = snapshot_tree(efi_l)
    res_l = run_installer(["--efi-path", str(efi_l), "--bt-dir", str(bt_dir), "--apply"], make_env(case_low, avail_kb=500))
    assert res_l.returncode != 0
    combined = res_l.stdout + res_l.stderr
    assert "INSUFFICIENT" in combined and "Legacy .kext backup(s) found" in combined and "Refusing to modify EFI" in combined
    assert snapshot_tree(efi_l) == before_l

    # Reclaimable allows replace when avail < incoming+margin but avail+existing >= incoming+margin
    case_rep = work / "space-reclaim"
    efi_r, _ = make_mock_efi(case_rep, stub_work, with_existing_bt=True)
    reclaim_kb = dir_size_kb(efi_r / "EFI/OC/Kexts" / BT1_NAME) + dir_size_kb(efi_r / "EFI/OC/Kexts" / BT2_NAME)
    avail_kb = incoming_kb + MARGIN_KB - reclaim_kb + 128
    assert avail_kb < incoming_kb + MARGIN_KB
    res_r = run_installer(["--efi-path", str(efi_r), "--bt-dir", str(bt_dir), "--apply"], make_env(case_rep, avail_kb=avail_kb))
    assert res_r.returncode == 0, f"reclaim replace failed: {res_r.stderr}\n{res_r.stdout}"
    assert "relies on reclaiming" in res_r.stdout

    # Same avail_kb refused on fresh install
    case_fresh = work / "space-fresh"
    efi_f, _ = make_mock_efi(case_fresh, stub_work, with_existing_bt=False)
    res_f = run_installer(["--efi-path", str(efi_f), "--bt-dir", str(bt_dir), "--apply"], make_env(case_fresh, avail_kb=avail_kb))
    assert res_f.returncode != 0
    assert "INSUFFICIENT" in res_f.stdout
    print(f"[PASS] space guard & reclaimable accounting (avail={avail_kb} KB)")


def test_copy_failure_rollback_both_bts(work: Path, stub_work: Path) -> None:
    case = work / "copy-rollback"
    efi, cfg_path = make_mock_efi(case, stub_work, with_existing_bt=True)
    bt_dir = case / "bts"
    make_bt1_bundle(bt_dir / "BT1", "NEW", stub_work)
    make_bt2_bundle(bt_dir / "BT2", "NEW", stub_work)
    old_bt1_sha = sha256_file(efi / "EFI/OC/Kexts" / BT1_NAME / BT1_EXEC_REL)
    old_bt2_sha = sha256_file(efi / "EFI/OC/Kexts" / BT2_NAME / BT2_EXEC_REL)
    cfg_before = cfg_path.read_bytes()

    # Succeed copying BT2, fail mid-copy on BT1
    fake_cp = case / "fake-cp-bt1-fail.sh"
    fake_cp.write_text(
        """#!/usr/bin/env bash
set -euo pipefail
src="$2"
dst="$3"
case "$src" in
    *AirportMtkBtFw.kext)
        mkdir -p "$dst/Contents/MacOS"
        printf 'TRUNCATED' > "$dst/Contents/MacOS/AirportMtkBtFw"
        echo "cp: fcopyfile failed: No space left on device" >&2
        exit 1
        ;;
    *)
        /bin/cp -R "$src" "$dst"
        ;;
esac
""",
        encoding="utf-8",
    )
    fake_cp.chmod(fake_cp.stat().st_mode | stat.S_IXUSR)

    env = make_env(case, avail_kb=25000, copy_bin=fake_cp)
    res = run_installer(["--efi-path", str(efi), "--bt-dir", str(bt_dir), "--apply"], env)
    assert res.returncode != 0
    assert "No space left on device" in (res.stdout + res.stderr)
    assert "Rolled back AirportMtkBtPatcher.kext" in (res.stdout + res.stderr)

    # Both BT1 and BT2 must be restored to OLD, no staging dirs, config.plist untouched, no EFI backup
    assert sha256_file(efi / "EFI/OC/Kexts" / BT1_NAME / BT1_EXEC_REL) == old_bt1_sha
    assert sha256_file(efi / "EFI/OC/Kexts" / BT2_NAME / BT2_EXEC_REL) == old_bt2_sha
    assert not list((efi / "EFI/OC/Kexts").glob("*.staging-*"))
    assert cfg_path.read_bytes() == cfg_before
    assert not (efi / "EFI/OC/_mt7902-bt-backups").exists()
    print("[PASS] copy-failure rollback restores both BT2 and BT1 cleanly")


def test_restore_and_uninstall(work: Path, stub_work: Path) -> None:
    # 1. Restore with BT bundles
    case = work / "restore-bt"
    efi, cfg_path = make_mock_efi(case, stub_work, with_existing_bt=True)
    bt_dir = case / "bts"
    new_bt1 = make_bt1_bundle(bt_dir / "BT1", "NEW", stub_work)
    new_bt2 = make_bt2_bundle(bt_dir / "BT2", "NEW", stub_work)
    orig_cfg = cfg_path.read_bytes()
    old_bt1_sha = sha256_file(efi / "EFI/OC/Kexts" / BT1_NAME / BT1_EXEC_REL)
    old_bt2_sha = sha256_file(efi / "EFI/OC/Kexts" / BT2_NAME / BT2_EXEC_REL)

    env = make_env(case, avail_kb=25000)
    res_a = run_installer(["--efi-path", str(efi), "--bt-dir", str(bt_dir), "--apply"], env)
    assert res_a.returncode == 0
    backup_dir = list((case / "home/Desktop/mt7902-bt-efi-backups").iterdir())[0]

    res_r = run_installer(["--efi-path", str(efi), "--restore", str(backup_dir), "--apply"], env)
    assert res_r.returncode == 0, f"--restore failed: {res_r.stderr}\n{res_r.stdout}"
    assert cfg_path.read_bytes() == orig_cfg
    assert sha256_file(efi / "EFI/OC/Kexts" / BT1_NAME / BT1_EXEC_REL) == old_bt1_sha
    assert sha256_file(efi / "EFI/OC/Kexts" / BT2_NAME / BT2_EXEC_REL) == old_bt2_sha
    assert not list((efi / "EFI/OC/_mt7902-bt-backups").rglob("*.kext"))

    # 2. Restore to pre-BT state (config.plist only, no .kext bundles)
    pre_bt_backup = case / "pre-bt-backup"
    pre_bt_backup.mkdir()
    pre_bt_cfg = make_base_config(include_conflicts=False, include_dupes=False, boot_args="mtk_cc=PH")
    with (pre_bt_backup / "config.plist").open("wb") as f:
        plistlib.dump(pre_bt_cfg, f)
    res_pre = run_installer(["--efi-path", str(efi), "--restore", str(pre_bt_backup), "--apply"], env)
    assert res_pre.returncode == 0, f"pre-BT --restore failed: {res_pre.stderr}\n{res_pre.stdout}"
    assert "config.plist only" in res_pre.stdout
    assert plistlib.loads(cfg_path.read_bytes()) == pre_bt_cfg

    # 3. Uninstall (with and without --remove-bt-nvram) preserves Wi-Fi
    case_u = work / "uninstall"
    efi_u, cfg_u = make_mock_efi(case_u, stub_work, with_existing_bt=False)
    env_u = make_env(case_u, avail_kb=25000)
    res_inst = run_installer(["--efi-path", str(efi_u), "--bt-dir", str(bt_dir), "--no-7902-srs", "--apply"], env_u)
    assert res_inst.returncode == 0
    assert sha256_file(efi_u / "EFI/OC/Kexts" / BT1_NAME / BT1_EXEC_REL) == sha256_file(new_bt1 / BT1_EXEC_REL)
    assert sha256_file(efi_u / "EFI/OC/Kexts" / BT2_NAME / BT2_EXEC_REL) == sha256_file(new_bt2 / BT2_EXEC_REL)

    # Dry-run uninstall changes nothing
    cfg_installed = cfg_u.read_bytes()
    res_udry = run_installer(["--efi-path", str(efi_u), "--uninstall", "--remove-bt-nvram"], env_u)
    assert res_udry.returncode == 0
    assert cfg_u.read_bytes() == cfg_installed

    # Apply uninstall --remove-bt-nvram
    res_u = run_installer(["--efi-path", str(efi_u), "--uninstall", "--remove-bt-nvram", "--apply"], env_u)
    assert res_u.returncode == 0, f"--uninstall failed: {res_u.stderr}\n{res_u.stdout}"
    after_u = plistlib.loads(cfg_u.read_bytes())
    names_u = [e["BundlePath"] for e in after_u["Kernel"]["Add"]]
    assert BT1_NAME not in names_u and BT2_NAME not in names_u
    assert "AirportMtkWlan.kext" in names_u
    assert "Lilu.kext" in names_u
    nv_u = after_u["NVRAM"]["Add"][APPLE_GUID]
    args_u = nv_u["boot-args"].split()
    assert "mtk_cc=PH" in args_u and "keepsyms=1" in args_u
    assert not any(t.startswith("bt_pcie_srs=") or t.startswith("bt-transport-override=") for t in args_u)
    assert "-mtkbtno7902srs" not in args_u
    assert "bluetoothInternalControllerInfo" not in nv_u
    assert "bluetoothExternalDongleFailed" not in nv_u
    assert "bluetoothInternalControllerInfo" not in after_u["NVRAM"]["Delete"][APPLE_GUID]
    assert "bluetoothExternalDongleFailed" not in after_u["NVRAM"]["Delete"][APPLE_GUID]
    print("[PASS] --restore (BT bundles + pre-BT config-only) and --uninstall (--remove-bt-nvram, Wi-Fi preserved)")


def test_bundle_validation_rejects_bad_kexts(work: Path, stub_work: Path) -> None:
    case = work / "validation"
    efi, _ = make_mock_efi(case, stub_work)
    env = make_env(case, avail_kb=25000)
    good_bt1 = make_bt1_bundle(case / "good", "G", stub_work)
    good_bt2 = make_bt2_bundle(case / "good", "G", stub_work)

    # Wrong BT1 bundle ID
    bad1_id = make_bt1_bundle(case / "bad1-id", "B1", stub_work, bundle_id="com.wrong.BtFw")
    res = run_installer(["--efi-path", str(efi), "--bt1", str(bad1_id), "--bt2", str(good_bt2)], env)
    assert res.returncode != 0 and "CFBundleIdentifier mismatch" in (res.stdout + res.stderr)

    # Missing MT7902 personality
    bad1_pers = make_bt1_bundle(case / "bad1-pers", "B2", stub_work, include_mt7902=False)
    res = run_installer(["--efi-path", str(efi), "--bt1", str(bad1_pers), "--bt2", str(good_bt2)], env)
    assert res.returncode != 0 and "AirportMtkBtFw_MT7902_13d3_3596" in (res.stdout + res.stderr)

    # Wrong VID:PID
    bad1_vid = make_bt1_bundle(case / "bad1-vid", "B3", stub_work, vid=1234, pid=5678)
    res = run_installer(["--efi-path", str(efi), "--bt1", str(bad1_vid), "--bt2", str(good_bt2)], env)
    assert res.returncode != 0 and "VID:PID mismatch" in (res.stdout + res.stderr)

    # Non-KEXTBUNDLE executable
    bad1_macho = make_bt1_bundle(case / "bad1-macho", "B4", stub_work, fake_exec=True)
    res = run_installer(["--efi-path", str(efi), "--bt1", str(bad1_macho), "--bt2", str(good_bt2)], env)
    assert res.returncode != 0 and "x86_64 KEXTBUNDLE Mach-O" in (res.stdout + res.stderr)

    # Wrong BT2 bundle ID
    bad2_id = make_bt2_bundle(case / "bad2-id", "B5", stub_work, bundle_id="com.wrong.BtPatcher")
    res = run_installer(["--efi-path", str(efi), "--bt1", str(good_bt1), "--bt2", str(bad2_id)], env)
    assert res.returncode != 0 and "CFBundleIdentifier mismatch" in (res.stdout + res.stderr)

    # Missing Lilu dependency in BT2
    bad2_lilu = make_bt2_bundle(case / "bad2-lilu", "B6", stub_work, include_lilu=False)
    res = run_installer(["--efi-path", str(efi), "--bt1", str(good_bt1), "--bt2", str(bad2_lilu)], env)
    assert res.returncode != 0 and "as.vit9696.Lilu" in (res.stdout + res.stderr)

    # Non-KEXTBUNDLE BT2 executable
    bad2_macho = make_bt2_bundle(case / "bad2-macho", "B7", stub_work, fake_exec=True)
    res = run_installer(["--efi-path", str(efi), "--bt1", str(good_bt1), "--bt2", str(bad2_macho)], env)
    assert res.returncode != 0 and "x86_64 KEXTBUNDLE Mach-O" in (res.stdout + res.stderr)

    print("[PASS] pre-flight bundle validation rejects invalid/wrong-id/bad-personality/non-Mach-O kexts")


def test_no_nvram_bt_still_applies_explicit_diag_flags(work: Path, stub_work: Path) -> None:
    case = work / "no-nvram-explicit-diag"
    efi, cfg_path = make_mock_efi(
        case,
        stub_work,
        config=make_base_config(boot_args="keepsyms=1 mtk_cc=PH", ctrl_info=None),
    )
    env = make_env(case, avail_kb=25000)
    bt1 = make_bt1_bundle(case / "src", "D", stub_work)
    bt2 = make_bt2_bundle(case / "src", "D", stub_work)

    res = run_installer(
        [
            "--efi-path", str(efi),
            "--bt1", str(bt1),
            "--bt2", str(bt2),
            "--no-nvram-bt",
            "--no-7902-srs",
            "--extra-args", "-mtkcustom",
            "--apply",
        ],
        env,
    )
    assert res.returncode == 0, res.stdout + res.stderr
    with cfg_path.open("rb") as f:
        after = plistlib.load(f)
    nv = after["NVRAM"]["Add"][APPLE_GUID]
    toks = nv["boot-args"].split()
    assert "-mtkbtno7902srs" in toks and "-mtkcustom" in toks and "mtk_cc=PH" in toks
    assert "bt_pcie_srs=1" not in toks and "bt-transport-override=0" not in toks
    assert "bluetoothInternalControllerInfo" not in nv
    assert "bluetoothExternalDongleFailed" not in nv
    print("[PASS] --no-nvram-bt skips BT NVRAM defaults while applying explicit diagnostic boot-args")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--work-dir", type=Path, default=None, help="Directory to retain test artifacts in")
    args = parser.parse_args()

    if args.work_dir is not None:
        work = args.work_dir.resolve()
        work.mkdir(parents=True, exist_ok=True)
    else:
        work = Path(tempfile.mkdtemp(prefix="mt7902-bt-efi-install-test-"))

    stub_work = work / "_macho-stubs"
    test_bash_syntax()
    test_dry_run_preview(work, stub_work)
    test_apply_bt_dir_and_explicit_paths(work, stub_work)
    test_lilu_requirement(work, stub_work)
    test_diagnostic_and_config_flags(work, stub_work)
    test_space_guard_and_reclaim(work, stub_work)
    test_copy_failure_rollback_both_bts(work, stub_work)
    test_restore_and_uninstall(work, stub_work)
    test_bundle_validation_rejects_bad_kexts(work, stub_work)
    test_no_nvram_bt_still_applies_explicit_diag_flags(work, stub_work)
    print(f"ALL PASS (artifacts retained in {work})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
