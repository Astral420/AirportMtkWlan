#!/usr/bin/env python3
"""Build a single upstream Wi-Fi product in a fresh retained directory."""

import argparse
import hashlib
from pathlib import Path
import plistlib
import re
import subprocess
import sys

sys.dont_write_bytecode = True
from mt7902_retained import (
    fresh_output, git, hashes, record_command, retained_environment, sha256,
    source_receipt, write_json,
)

# c475fa0. The retained recipe deliberately refuses unaudited build script changes.
UPSTREAM_RECIPE = "d5569a7c12051162053448f8b7f59b2ae601ecba4d7978c4a2758f71b68da360"
INPUT_DIRS = (
    "SimpleMtkWlan", "AirportMtkWlan", "mtk80211", "include", "mtkwifi",
    "MacKernelSDK", "SimpleMtkWlan.xcodeproj",
)
PRODUCT_IDS = {
    "SimpleMtkWlan": "com.laobamac.SimpleMtkWlan",
    "AirportMtkWlan": "com.flxxxxddd.AirportMtkWlan",
}
EXISTING_PCI = {"0x796114c3", "0x060814c3", "0x792214c3", "0x061614c3", "0x792014c3"}
MT7902_PCI = "0x790214c3"
UPSTREAM_BLOBS = {
    "mwx-mt7961_patch_mcu_1_2_hdr": (
        92192, "7085fc6ef8cd054e7ec29c9b4a4bf0ce34f43d479f8e7565c867cc5bb420ae5f",
    ),
    "mwx-mt7961_ram_code_1": (
        797300, "91f2a24c3238668a6e6d5b6c7ce69c1c1ed0e20238ffe594be95279d0fe8792c",
    ),
    "mwx-mt7922_patch_mcu_1_1_hdr": (
        137632, "7715c4f39283bc85a3d058d9cc1c587a3a3e490bd354de46c7600da0227418c2",
    ),
    "mwx-mt7922_ram_code_1": (
        1018692, "7d23466438c540586f123b7f2a3d93a9dad2b2495ea60184b11c43f747b84088",
    ),
    "mwx-mt7961_patch_mcu_1a_2_hdr": (
        100384, "ddd91ec6abe61883313ff336d3deb789b000646ce940b27e2126175ab07d3adb",
    ),
    "mwx-mt7961_ram_code_1a": (
        802808, "b0f3a8a8644be799b73df7a200d6a80932a055fff1791f65238677119834a5f3",
    ),
}
MT7902_BLOBS = {
    "mwx-mt7902_patch_mcu_1_1_hdr": (
        119328, "d73ba9e982f781221a2b9f10c42031f20a9dce046929fc0d55c791a417efe30a",
    ),
    "mwx-mt7902_ram_code_1": (
        716944, "b5958ac72c71fb8405e080f52d378d02b484812b9f1010c8843727056bbfc998",
    ),
}


def adapt_recipe(recipe):
    replacements = {
        'here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"': 'here="$MTK_RETAINED_SOURCE"',
        'out="$here/build/$config"': 'out="$MTK_RETAINED_OUTPUT"',
        'out="$here/build/$config/${AIRPORT_OS:-tahoe}"': 'out="$MTK_RETAINED_OUTPUT"',
        'rm -rf "$obj" "$bundle"; mkdir -p "$obj" "$bundle/Contents/MacOS"':
            'mkdir "$obj" "$bundle"; mkdir -p "$bundle/Contents/MacOS"',
        '"$clang" -target x86_64-apple-macos11 -isysroot "$sdk"':
            '"$clang" -save-temps=obj -target x86_64-apple-macos11 -isysroot "$sdk"',
    }
    for original, retained in replacements.items():
        if recipe.count(original) != 1:
            raise ValueError(f"Build recipe anchor changed: {original}")
        recipe = recipe.replace(original, retained)
    return recipe


def input_hashes(source):
    paths = [source / "build-macos.sh"]
    for name in INPUT_DIRS:
        directory = source / name
        paths.extend(path for path in directory.rglob("*") if ".git" not in path.parts)
    return hashes(source, paths)


def firmware_receipt(source, binary, expected):
    content = (source / "include/FwBinary.cpp").read_text()
    result = {}
    arrays = dict(re.findall(r"unsigned char (mwx_\w+)\[\]\s*=\s*\{([^}]+)\};", content))
    lengths = dict(re.findall(r"unsigned int (mwx_\w+)_len\s*=\s*(\d+)\s*;", content))
    bundle_names = re.findall(r'MTK_FW_DESC\("(mwx-[^"]+)",\s*(mwx_\w+),', content)
    if sorted(name for name, _ in bundle_names) != sorted(expected):
        raise ValueError("Embedded firmware table does not match the PCI identities")
    for name, array in bundle_names:
        data = bytes.fromhex("".join(re.findall(r"0x([0-9a-fA-F]{2})\b", arrays[array])))
        digest = hashlib.sha256(data).hexdigest()
        if len(data) != int(lengths[array]) or data not in binary:
            raise ValueError(f"Missing or incomplete linked firmware: {name}")
        if expected[name] != (len(data), digest):
            raise ValueError(f"Unexpected firmware bytes: {name}")
        result[name] = {"bytes": len(data), "sha256": digest}
    return result


def verify_bundle(source, output, product, run):
    contents = output / f"{product}.kext" / "Contents"
    executable = contents / "MacOS" / product
    plist_file = contents / "Info.plist"
    run(["plutil", "-lint", str(plist_file)], "plist")
    plist = plistlib.loads(plist_file.read_bytes())
    if plist["CFBundleIdentifier"] != PRODUCT_IDS[product] or plist["CFBundleExecutable"] != product:
        raise ValueError("Product identity mismatch")
    matches = {key: set() for key in ("IOPCIMatch", "IOPCIPrimaryMatch")}
    for personality in plist["IOKitPersonalities"].values():
        for key in matches:
            matches[key].update(personality.get(key, "").lower().split())
    pci = matches["IOPCIMatch"]
    if pci != matches["IOPCIPrimaryMatch"] or pci - {MT7902_PCI} != EXISTING_PCI:
        raise ValueError(f"Unexpected PCI matches: {matches}")

    header = run(["xcrun", "otool", "-hv", str(executable)], "mach-header")
    if "X86_64" not in header or "KEXTBUNDLE" not in header:
        raise ValueError("Expected an x86_64 KEXTBUNDLE")
    symbols = run(["xcrun", "nm", "-gUj", str(executable)], "exports").splitlines()
    if set(symbols) != {"_kmod_info", "__realmain", "__antimain"}:
        raise ValueError(f"Unexpected exports: {symbols}")
    imports = run(["xcrun", "nm", "-uj", str(executable)], "imports")
    if product == "AirportMtkWlan" and re.search(r"IOEthernetController.*Reserved", imports):
        raise ValueError("Unexpected reserved IOEthernetController imports")
    uuid_output = run(["xcrun", "dwarfdump", "--uuid", str(executable)], "uuid")
    uuid = re.search(r"UUID: ([\w-]+) \(x86_64\)", uuid_output)
    if not uuid:
        raise ValueError("Missing x86_64 binary UUID")
    expected = UPSTREAM_BLOBS | MT7902_BLOBS if MT7902_PCI in pci else UPSTREAM_BLOBS
    firmware = firmware_receipt(source, executable.read_bytes(), expected)
    return {"uuid": uuid[1], "pci_matches": sorted(pci), "firmware": firmware}


def build(args):
    source = args.source.resolve(strict=True)
    recipe = source / "build-macos.sh"
    if sha256(recipe) != UPSTREAM_RECIPE:
        raise ValueError("build-macos.sh differs from the audited upstream recipe")
    output = fresh_output(source, args.output, (*INPUT_DIRS, ".git", "tools", "tests"))
    manifest = {"commands": [], "config": args.config, "product": args.product, "status": "ERROR"}
    try:
        env = retained_environment(output)
        for key in ("BASH_ENV", "ENV", "MODULE_VERSION", "MACKERNELSDK"):
            env.pop(key, None)
        env.update(AIRPORT_OS=args.airport_os, WIFI_ONLY=args.wifi_only, AWDL="0",
                   MTK_PERF="0", MTK_RETAINED_OUTPUT=str(output), MTK_RETAINED_SOURCE=str(source))
        manifest["source"] = source_receipt(source, output)
        manifest["inputs"] = input_hashes(source)
        manifest["kernel_sdk_head"] = git(source / "MacKernelSDK", "rev-parse", "HEAD").decode().strip()
        manifest["configuration"] = {key: env[key] for key in ("AIRPORT_OS", "WIFI_ONLY", "AWDL", "MTK_PERF")}
        retained_recipe = output / "build-macos-retained.sh"
        retained_recipe.write_text(adapt_recipe(recipe.read_text()))
        manifest["retained_recipe_sha256"] = sha256(retained_recipe)

        def run(argv, label):
            record = record_command(argv, output, label, env=env, cwd=source)
            manifest["commands"].append(record)
            if record["exit"]:
                raise ValueError(f"{label} exited {record['exit']}; see {output / record['log']}")
            return (output / record["log"]).read_text()

        run(["xcrun", "--sdk", "macosx", "--show-sdk-path"], "sdk")
        run(["xcrun", "clang++", "--version"], "compiler")
        run(["/bin/bash", "-x", str(retained_recipe), args.config, args.product], "build")
        manifest.update(verify_bundle(source, output, args.product, run))
        if input_hashes(source) != manifest["inputs"]:
            raise ValueError("Source inputs changed during the build")
        manifest["status"] = "PASS"
    except (OSError, ValueError, KeyError, subprocess.SubprocessError) as error:
        manifest["error"] = str(error)
        raise
    finally:
        manifest["outputs"] = hashes(output, (*output.glob("obj-*/*.o"), *output.glob("*.kext/Contents/Info.plist"),
                                             *output.glob("*.kext/Contents/MacOS/*"), output / "mtkwifi"))
        write_json(output / "manifest.json", manifest)
    print(f"PASS {args.product}: {output}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--config", choices=("Debug", "Release"), required=True)
    parser.add_argument("--product", choices=PRODUCT_IDS, required=True)
    parser.add_argument("--airport-os", choices=("tahoe", "sequoia"), default="tahoe")
    parser.add_argument("--wifi-only", choices=("0", "1"), default="1")
    try:
        build(parser.parse_args())
    except (OSError, ValueError, KeyError, subprocess.SubprocessError) as error:
        parser.exit(1, f"ERROR: {error}\n")


if __name__ == "__main__":
    main()
