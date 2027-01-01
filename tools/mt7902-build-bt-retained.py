#!/usr/bin/env python3
"""Build BT1 (AirportMtkBtFw.kext) and BT2 (AirportMtkBtPatcher.kext) in a fresh retained directory.

Never deletes or overwrites files: refuses any pre-existing --out-root/<run-id> directory
and never invokes bluetooth/build-bluetooth.sh directly.
"""

import argparse
from datetime import datetime, timezone
import hashlib
from pathlib import Path
import plistlib
import re
import subprocess
import sys
import zlib

sys.dont_write_bytecode = True
from mt7902_retained import (
    fresh_output, git, hashes, record_command, retained_environment, sha256,
    source_receipt, write_json,
)

# Audited bluetooth/build-bluetooth.sh on upstream v2.4.8+3 (b3f1a1d).
UPSTREAM_BT_RECIPE = "858e8a47c7b18f3313905eaa8448ad3a50ebe457503a56fe67a811cb34ec2b6d"
INPUT_DIRS = (
    "bluetooth",
    "include/Lilu",
    "MacKernelSDK",
)
PROTECTED_DIRS = (
    "SimpleMtkWlan", "AirportMtkWlan", "mtk80211", "include", "mtkwifi",
    "MacKernelSDK", "SimpleMtkWlan.xcodeproj", "bluetooth", ".git", "tools", "tests",
)

EXPECTED_BT_BLOBS = {
    "BT_RAM_CODE_MT7922_1_1_hdr.bin": (
        515478, "da48eb99e63b13f7630f5e3bfb542e4faf7a6c17a9671116ff0d67089ae70fee",
    ),
    "BT_RAM_CODE_MT7961_1_2_hdr.bin": (
        532910, "5eaa24adfccaac37daffec8c591e31e7b4a4860e4d6baf6a62d5aae3bfa4f853",
    ),
    "BT_RAM_CODE_MT7961_1a_2_hdr.bin": (
        494321, "42b9acd8b18835c7e06b5288f1d80638ba8cb0206319187be4b8fbac615c9dd1",
    ),
    "BT_RAM_CODE_MT7902_1_1_hdr.bin": (
        509320, "4f53b5e02fbd933172e18caf952bda410a877eaad00561781528cb4aff58dc38",
    ),
}

BT1_SOURCES = (
    "bluetooth/AirportMtkBtFw/BtMtk.cpp",
    "bluetooth/AirportMtkBtFw/FwBinary.cpp",
    "bluetooth/AirportMtkBtFw/AirportMtkBtFw.cpp",
    "bluetooth/AirportMtkBtFw/USBDeviceController.cpp",
    "bluetooth/AirportMtkBtFw/zutil.c",
)

BT2_SOURCES = (
    "bluetooth/AirportMtkBtPatcher/plugin_start.cpp",
    "bluetooth/AirportMtkBtPatcher/AirportMtkBtPatcher.cpp",
)


def input_hashes(source: Path) -> dict:
    paths = []
    for rel in INPUT_DIRS:
        directory = source / rel
        if directory.is_dir():
            paths.extend(path for path in directory.rglob("*") if ".git" not in path.parts)
    return hashes(source, paths)


def render_plist(src: Path, dst: Path, version: str, name: str, bundle_id: str) -> None:
    text = src.read_text()
    replacements = {
        "$(DEVELOPMENT_LANGUAGE)": "en",
        "$(EXECUTABLE_NAME)": name,
        "$(PRODUCT_BUNDLE_IDENTIFIER)": bundle_id,
        "$(PRODUCT_NAME)": name,
        "$(PRODUCT_NAME:rfc1034identifier)": name,
        "$(PRODUCT_BUNDLE_PACKAGE_TYPE)": "KEXT",
        "$(MODULE_VERSION)": version,
        "$(CURRENT_PROJECT_VERSION)": version,
        "$(MARKETING_VERSION)": version,
    }
    for key, value in replacements.items():
        text = text.replace(key, value)
    if "$(" in text:
        raise ValueError(f"Unresolved placeholder remaining in rendered Info.plist for {name}")
    with dst.open("x") as handle:
        handle.write(text)


def verify_bt_firmware_receipt(source: Path, binary: bytes) -> dict:
    content = (source / "bluetooth/AirportMtkBtFw/FwBinary.cpp").read_text()
    fw_num_match = re.search(r"const\s+int\s+fwNumber\s*=\s*(\d+)\s*;", content)
    if not fw_num_match or int(fw_num_match.group(1)) != len(EXPECTED_BT_BLOBS):
        raise ValueError(f"Unexpected fwNumber in FwBinary.cpp: {fw_num_match and fw_num_match.group(1)}")

    ptr_map = dict(re.findall(
        r"const\s+unsigned\s+char\s+\*(\w+)\s*=\s*(firmware_[0-9a-f]+)\s*;", content
    ))
    desc_entries = re.findall(
        r'MTK_BT_FW\("([^"]+)",\s*(\w+),\s*(\w+)\)', content
    )
    if sorted(name for name, _, _ in desc_entries) != sorted(EXPECTED_BT_BLOBS):
        raise ValueError(f"fwList entries mismatch: {[n for n, _, _ in desc_entries]}")

    receipt = {}
    for fw_name, ptr_var, size_var in desc_entries:
        if ptr_var not in ptr_map or size_var != f"{ptr_var}_size":
            raise ValueError(f"Inconsistent pointer/size symbols for {fw_name}")
        arr_sym = ptr_map[ptr_var]
        arr_match = re.search(
            rf"const\s+unsigned\s+char\s+{re.escape(arr_sym)}\[\]\s*=\s*\{{([^}}]+)\}}\s*;",
            content,
        )
        if not arr_match:
            raise ValueError(f"Missing byte array {arr_sym} for {fw_name}")
        compressed = bytes.fromhex("".join(re.findall(r"0x([0-9a-fA-F]{2})\b", arr_match.group(1))))
        if compressed not in binary:
            raise ValueError(f"Compressed firmware bytes missing from linked kext binary: {fw_name}")
        raw = zlib.decompress(compressed)
        digest = hashlib.sha256(raw).hexdigest()
        expected_len, expected_sha = EXPECTED_BT_BLOBS[fw_name]
        if (len(raw), digest) != (expected_len, expected_sha):
            raise ValueError(
                f"Firmware parity mismatch for {fw_name}: got ({len(raw)}, {digest}), "
                f"expected ({expected_len}, {expected_sha})"
            )
        disk_path = source / "bluetooth/AirportMtkBtFw/fw" / fw_name
        if not disk_path.is_file() or sha256(disk_path) != expected_sha:
            raise ValueError(f"On-disk firmware parity mismatch: {disk_path}")
        receipt[fw_name] = {
            "raw_bytes": len(raw),
            "compressed_bytes": len(compressed),
            "raw_sha256": digest,
            "compressed_sha256": hashlib.sha256(compressed).hexdigest(),
        }
    return receipt


def resolve_tool(name: str, env: dict) -> str:
    return subprocess.check_output(["xcrun", "-f", name], env=env, text=True).strip()


def build_bt1(source: Path, target_dir: Path, version: str, tools: dict, run) -> dict:
    sdkhdr = source / "MacKernelSDK/Headers"
    libkmod = source / "MacKernelSDK/Library/x86_64/libkmod.a"
    obj_dir = target_dir / "obj-AirportMtkBtFw"
    bundle_dir = target_dir / "AirportMtkBtFw.kext"
    macos_dir = bundle_dir / "Contents/MacOS"
    obj_dir.mkdir()
    macos_dir.mkdir(parents=True)

    flags = [
        "-target", "x86_64-apple-macos10.12", "-x", "c++", "-std=gnu++14",
        "-mkernel", "-fapple-kext", "-fno-rtti", "-fno-exceptions", "-fno-builtin",
        "-fno-common", "-nostdlib", "-fno-use-cxa-atexit", "-fno-asynchronous-unwind-tables",
        "-DKERNEL", "-D__PRIVATE_SPI__",
        f'-DMODULE_VERSION="{version}"',
        '-DPRODUCT_NAME="AirportMtkBtFw"',
        "-O2", "-Wno-deprecated-register", "-Wno-everything", "-Werror=return-type",
        "-I", str(sdkhdr),
        "-I", str(source / "bluetooth/AirportMtkBtFw"),
    ]

    objects = []
    for src_rel in BT1_SOURCES:
        src_path = source / src_rel
        obj_path = obj_dir / f"{src_path.name}.o"
        objects.append(obj_path)
        run([tools["clang++"], *flags, "-c", str(src_path), "-o", str(obj_path)],
            f"bt1-compile-{src_path.name}")

    kmod_c = obj_dir / "kmod_info.c"
    with kmod_c.open("x") as handle:
        handle.write(
            "#include <mach/kmod.h>\n"
            "extern kern_return_t _start(kmod_info_t *, void *);\n"
            "extern kern_return_t _stop(kmod_info_t *, void *);\n"
            '__attribute__((visibility("default"))) kmod_start_func_t *_realmain = 0;\n'
            '__attribute__((visibility("default"))) kmod_stop_func_t *_antimain = 0;\n'
            '__attribute__((visibility("default"))) kmod_info_t kmod_info = {\n'
            f'    0, KMOD_INFO_VERSION, -1U, "com.arxusion.AirportMtkBtFw", "{version}", -1, 0, 0, 0, 0, _start, _stop,\n'
            "};\n"
        )
    kmod_o = obj_dir / "kmod_info.o"
    run([
        tools["clang"], "-target", "x86_64-apple-macos10.12", "-mkernel",
        "-fno-builtin", "-fno-common", "-nostdlib", "-DKERNEL",
        "-I", str(sdkhdr), "-c", str(kmod_c), "-o", str(kmod_o),
    ], "bt1-compile-kmod_info.c")
    objects.append(kmod_o)

    executable = macos_dir / "AirportMtkBtFw"
    run([
        tools["ld"], "-arch", "x86_64", "-kext", "-static",
        "-macos_version_min", "10.12", "-undefined", "dynamic_lookup",
        "-o", str(executable), *[str(o) for o in objects], str(libkmod),
    ], "bt1-link")

    plist_path = bundle_dir / "Contents/Info.plist"
    render_plist(
        source / "bluetooth/AirportMtkBtFw/Info.plist",
        plist_path,
        version,
        "AirportMtkBtFw",
        "com.arxusion.AirportMtkBtFw",
    )
    run(["plutil", "-lint", str(plist_path)], "bt1-plutil")
    plist = plistlib.loads(plist_path.read_bytes())
    if plist["CFBundleIdentifier"] != "com.arxusion.AirportMtkBtFw" or plist["CFBundleExecutable"] != "AirportMtkBtFw":
        raise ValueError("BT1 bundle identity mismatch")
    personalities = plist["IOKitPersonalities"]
    mt7902_entry = personalities.get("AirportMtkBtFw_MT7902_13d3_3596")
    if not mt7902_entry or mt7902_entry.get("idVendor") != 5075 or mt7902_entry.get("idProduct") != 13718:
        raise ValueError("BT1 Info.plist missing expected AirportMtkBtFw_MT7902_13d3_3596 (5075:13718) personality")

    file_out = run(["file", str(executable)], "bt1-file")
    if "x86_64" not in file_out or "kext bundle" not in file_out.lower():
        raise ValueError(f"BT1 file(1) unexpected output: {file_out.strip()}")
    lipo_out = run(["lipo", "-info", str(executable)], "bt1-lipo")
    if "x86_64" not in lipo_out:
        raise ValueError(f"BT1 lipo unexpected output: {lipo_out.strip()}")
    mach_hdr = run([tools["otool"], "-hv", str(executable)], "bt1-otool-hv")
    if "X86_64" not in mach_hdr or "KEXTBUNDLE" not in mach_hdr:
        raise ValueError("BT1 expected x86_64 KEXTBUNDLE Mach-O")
    exports = set(run([tools["nm"], "-gUj", str(executable)], "bt1-nm-exports").splitlines())
    if "_kmod_info" not in exports:
        raise ValueError(f"BT1 missing _kmod_info export: {sorted(exports)}")
    imports = run([tools["nm"], "-uj", str(executable)], "bt1-nm-imports")
    otool_sym = run([tools["otool"], "-Iv", str(executable)], "bt1-otool-imports")
    if "IOUSBHostDevice" not in imports or "IOService" not in imports:
        raise ValueError("BT1 missing expected IOKit/IOUSBHostDevice imports")
    uuid_out = run([tools["dwarfdump"], "--uuid", str(executable)], "bt1-uuid")
    uuid_match = re.search(r"UUID:\s+([\w-]+)\s+\(x86_64\)", uuid_out)
    if not uuid_match:
        raise ValueError(f"BT1 missing x86_64 UUID: {uuid_out.strip()}")

    firmware = verify_bt_firmware_receipt(source, executable.read_bytes())
    return {
        "bundle": str(bundle_dir),
        "executable": str(executable),
        "executable_sha256": sha256(executable),
        "plist_sha256": sha256(plist_path),
        "bundle_id": plist["CFBundleIdentifier"],
        "version": plist["CFBundleVersion"],
        "uuid": uuid_match.group(1),
        "personalities_count": len(personalities),
        "exports": sorted(exports),
        "otool_imports_lines": len(otool_sym.splitlines()),
        "firmware": firmware,
    }


def build_bt2(source: Path, target_dir: Path, version: str, tools: dict, run) -> dict:
    sdkhdr = source / "MacKernelSDK/Headers"
    libkmod = source / "MacKernelSDK/Library/x86_64/libkmod.a"
    obj_dir = target_dir / "obj-AirportMtkBtPatcher"
    bundle_dir = target_dir / "AirportMtkBtPatcher.kext"
    macos_dir = bundle_dir / "Contents/MacOS"
    obj_dir.mkdir()
    macos_dir.mkdir(parents=True)

    flags = [
        "-target", "x86_64-apple-macos10.12", "-x", "c++", "-std=gnu++14",
        "-mkernel", "-fapple-kext", "-fno-rtti", "-fno-exceptions", "-fno-builtin",
        "-fno-common", "-nostdlib", "-fno-use-cxa-atexit", "-fno-asynchronous-unwind-tables",
        "-DKERNEL",
        f'-DMODULE_VERSION="{version}"',
        "-DPRODUCT_NAME=AirportMtkBtPatcher",
        '-DPRODUCT_NAME_VALUE="AirportMtkBtPatcher"',
        "-O2", "-Wno-deprecated-register", "-Wno-everything", "-Werror=return-type",
        "-I", str(sdkhdr),
        "-I", str(source / "include/Lilu"),
        "-I", str(source / "bluetooth/AirportMtkBtPatcher"),
    ]

    objects = []
    for src_rel in BT2_SOURCES:
        src_path = source / src_rel
        obj_path = obj_dir / f"{src_path.name}.o"
        objects.append(obj_path)
        run([tools["clang++"], *flags, "-c", str(src_path), "-o", str(obj_path)],
            f"bt2-compile-{src_path.name}")

    kmod_c = obj_dir / "kmod_info.c"
    with kmod_c.open("x") as handle:
        handle.write(
            "#include <mach/kmod.h>\n"
            "extern kern_return_t AirportMtkBtPatcher_kern_start(kmod_info_t *, void *);\n"
            "extern kern_return_t AirportMtkBtPatcher_kern_stop(kmod_info_t *, void *);\n"
            '__attribute__((visibility("default"))) kmod_start_func_t *_realmain = 0;\n'
            '__attribute__((visibility("default"))) kmod_stop_func_t *_antimain = 0;\n'
            '__attribute__((visibility("default"))) kmod_info_t kmod_info = {\n'
            f'    0, KMOD_INFO_VERSION, -1U, "com.arxusion.AirportMtkBtPatcher", "{version}", -1, 0, 0, 0, 0,\n'
            "    AirportMtkBtPatcher_kern_start, AirportMtkBtPatcher_kern_stop,\n"
            "};\n"
        )
    kmod_o = obj_dir / "kmod_info.o"
    run([
        tools["clang"], "-target", "x86_64-apple-macos10.12", "-mkernel",
        "-fno-builtin", "-fno-common", "-nostdlib", "-DKERNEL",
        "-I", str(sdkhdr), "-c", str(kmod_c), "-o", str(kmod_o),
    ], "bt2-compile-kmod_info.c")
    objects.append(kmod_o)

    executable = macos_dir / "AirportMtkBtPatcher"
    run([
        tools["ld"], "-arch", "x86_64", "-kext", "-static",
        "-macos_version_min", "10.12", "-undefined", "dynamic_lookup",
        "-o", str(executable), *[str(o) for o in objects], str(libkmod),
    ], "bt2-link")

    plist_path = bundle_dir / "Contents/Info.plist"
    render_plist(
        source / "bluetooth/AirportMtkBtPatcher/Info.plist",
        plist_path,
        version,
        "AirportMtkBtPatcher",
        "com.arxusion.AirportMtkBtPatcher",
    )
    run(["plutil", "-lint", str(plist_path)], "bt2-plutil")
    plist = plistlib.loads(plist_path.read_bytes())
    if plist["CFBundleIdentifier"] != "com.arxusion.AirportMtkBtPatcher" or plist["CFBundleExecutable"] != "AirportMtkBtPatcher":
        raise ValueError("BT2 bundle identity mismatch")
    if "as.vit9696.Lilu" not in plist.get("OSBundleLibraries", {}):
        raise ValueError("BT2 Info.plist missing as.vit9696.Lilu dependency")

    file_out = run(["file", str(executable)], "bt2-file")
    if "x86_64" not in file_out or "kext bundle" not in file_out.lower():
        raise ValueError(f"BT2 file(1) unexpected output: {file_out.strip()}")
    lipo_out = run(["lipo", "-info", str(executable)], "bt2-lipo")
    if "x86_64" not in lipo_out:
        raise ValueError(f"BT2 lipo unexpected output: {lipo_out.strip()}")
    mach_hdr = run([tools["otool"], "-hv", str(executable)], "bt2-otool-hv")
    if "X86_64" not in mach_hdr or "KEXTBUNDLE" not in mach_hdr:
        raise ValueError("BT2 expected x86_64 KEXTBUNDLE Mach-O")
    exports = set(run([tools["nm"], "-gUj", str(executable)], "bt2-nm-exports").splitlines())
    if "_kmod_info" not in exports:
        raise ValueError(f"BT2 missing _kmod_info export: {sorted(exports)}")
    imports = run([tools["nm"], "-uj", str(executable)], "bt2-nm-imports")
    otool_sym = run([tools["otool"], "-Iv", str(executable)], "bt2-otool-imports")
    if "_lilu" not in imports or "KernelPatcher" not in imports or "IOService" not in imports:
        raise ValueError("BT2 missing expected Lilu/IOKit imports")
    uuid_out = run([tools["dwarfdump"], "--uuid", str(executable)], "bt2-uuid")
    uuid_match = re.search(r"UUID:\s+([\w-]+)\s+\(x86_64\)", uuid_out)
    if not uuid_match:
        raise ValueError(f"BT2 missing x86_64 UUID: {uuid_out.strip()}")

    return {
        "bundle": str(bundle_dir),
        "executable": str(executable),
        "executable_sha256": sha256(executable),
        "plist_sha256": sha256(plist_path),
        "bundle_id": plist["CFBundleIdentifier"],
        "version": plist["CFBundleVersion"],
        "uuid": uuid_match.group(1),
        "exports": sorted(exports),
        "otool_imports_lines": len(otool_sym.splitlines()),
    }


def build(args) -> None:
    source = args.source.resolve(strict=True)
    recipe = source / "bluetooth/build-bluetooth.sh"
    if sha256(recipe) != UPSTREAM_BT_RECIPE:
        raise ValueError(
            f"bluetooth/build-bluetooth.sh sha256 {sha256(recipe)} differs from audited {UPSTREAM_BT_RECIPE}"
        )

    out_root = args.out_root.expanduser()
    out_root.mkdir(parents=True, exist_ok=True)
    out_root = out_root.resolve(strict=True)
    if out_root.is_relative_to(source):
        raise ValueError(f"--out-root must be outside source tree ({source})")

    head_short = git(source, "rev-parse", "--short", "HEAD").decode().strip()
    run_id = args.run_id or f"{datetime.now(timezone.utc).strftime('%Y%m%dT%H%M%SZ')}-{head_short}-bt"
    if not re.fullmatch(r"[A-Za-z0-9._-]+", run_id):
        raise ValueError(f"Invalid --run-id: {run_id}")

    run_dir = fresh_output(source, out_root / run_id, PROTECTED_DIRS)
    bt1_dir = run_dir / "BT1"
    bt2_dir = run_dir / "BT2"
    bt1_dir.mkdir()
    bt2_dir.mkdir()

    manifest = {
        "run_id": run_id,
        "version": args.version,
        "recipe_sha256": UPSTREAM_BT_RECIPE,
        "commands": [],
        "status": "ERROR",
    }
    try:
        env = retained_environment(run_dir)
        for key in ("BASH_ENV", "ENV", "MODULE_VERSION", "MACKERNELSDK"):
            env.pop(key, None)

        manifest["source"] = source_receipt(source, run_dir)
        manifest["inputs"] = input_hashes(source)
        manifest["kernel_sdk_head"] = git(source / "MacKernelSDK", "rev-parse", "HEAD").decode().strip()

        tools = {
            "clang++": resolve_tool("clang++", env),
            "clang": resolve_tool("clang", env),
            "ld": resolve_tool("ld", env),
            "otool": resolve_tool("otool", env),
            "nm": resolve_tool("nm", env),
            "dwarfdump": resolve_tool("dwarfdump", env),
        }
        manifest["tools"] = tools

        def run(argv, label):
            record = record_command(argv, run_dir, label, env=env, cwd=source)
            manifest["commands"].append(record)
            if record["exit"] != 0:
                raise ValueError(f"{label} exited {record['exit']}; see {run_dir / record['log']}")
            return (run_dir / record["log"]).read_text()

        run(["xcrun", "--sdk", "macosx", "--show-sdk-path"], "sdk")
        run([tools["clang++"], "--version"], "compiler")

        manifest["BT1"] = build_bt1(source, bt1_dir, args.version, tools, run)
        manifest["BT2"] = build_bt2(source, bt2_dir, args.version, tools, run)

        if input_hashes(source) != manifest["inputs"]:
            raise ValueError("Source inputs changed during the Bluetooth build")
        manifest["status"] = "PASS"
    except (OSError, ValueError, KeyError, subprocess.SubprocessError) as error:
        manifest["error"] = str(error)
        raise
    finally:
        manifest["outputs"] = hashes(
            run_dir,
            (
                *run_dir.glob("BT*/obj-*/*.o"),
                *run_dir.glob("BT*/*.kext/Contents/Info.plist"),
                *run_dir.glob("BT*/*.kext/Contents/MacOS/*"),
            ),
        )
        write_json(run_dir / "manifest.json", manifest)

    print(f"PASS BT1 AirportMtkBtFw.kext:      {manifest['BT1']['bundle']}  UUID={manifest['BT1']['uuid']}")
    print(f"PASS BT2 AirportMtkBtPatcher.kext: {manifest['BT2']['bundle']}  UUID={manifest['BT2']['uuid']}")
    print(f"MANIFEST: {run_dir / 'manifest.json'}")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", required=True, type=Path)
    parser.add_argument("--out-root", required=True, type=Path)
    parser.add_argument("--run-id", default=None)
    parser.add_argument("--version", default="2.4.8")
    try:
        build(parser.parse_args())
    except (OSError, ValueError, KeyError, subprocess.SubprocessError) as error:
        parser.exit(1, f"ERROR: {error}\n")


if __name__ == "__main__":
    main()
