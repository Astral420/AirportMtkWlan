#!/usr/bin/env python3
"""Run real production deauth/disassoc, WCL leave/scan, S_AUTH guard, and deaf-RX bodies."""

import argparse
from pathlib import Path
import re
import subprocess

INPUT_FUNCS = (
    ("void", "ieee80211_recv_deauth"),
    ("void", "ieee80211_recv_disassoc"),
)
WCL_FUNCS = (
    "IOReturn AirportItlwmSkywalkInterface::leaveWCLNetwork",
    "IOReturn AirportItlwmSkywalkInterface::beginWCLScan",
)
HAL_FUNCS = (
    ("static void", "mwx_scan_reset_rx_deaf"),
    ("static bool", "mwx_scan_check_rx_deaf"),
    ("void", "mwx_newstate_task"),
    ("int", "mt7921_mcu_hw_scan"),
)
DEFINES = (
    r"MCU_CE_CMD_START_HW_SCAN|SCAN_FUNC_RANDOM_MAC|SCAN_FUNC_SPLIT_SCAN|"
    r"MT76_HW_SCAN_IE_LEN|MT76_HW_SCAN_DONE_MAX_CHANNEL_NUM"
)
STRUCTS = (
    r"^struct mt76_connac_mcu_scan_ssid \{.*?^\} __packed;",
    r"^struct mt76_connac_mcu_scan_channel \{.*?^\} __packed;",
    r"^struct mt76_connac_mcu_scan_match \{.*?^\} __packed;",
    r"^struct mt76_connac_hw_scan_req \{.*?^\} __packed;",
    r"^struct mt76_connac_hw_scan_done \{.*?^\} __packed;",
)


def extract_c_fn(source, kind, name):
    match = re.search(rf"^{re.escape(kind)}\n{re.escape(name)}\(.*?^\}}", source, re.M | re.S)
    if not match:
        raise ValueError(f"Missing production function: {name}")
    return match[0]


def extract_cpp_method(source, sig):
    match = re.search(rf"^{re.escape(sig)}\(.*?^\}}", source, re.M | re.S)
    if not match:
        raise ValueError(f"Missing production method: {sig}")
    return match[0]


def build(template, inp, wcl, hal, regs, output, name, extra_flags=(), mutation=None):
    prelude, checks = template.split("// PRODUCTION BODIES")
    definitions = "\n".join(
        line for line in regs.replace("\\\n", " ").splitlines()
        if re.match(rf"^#define\s+(?:{DEFINES})\b", line)
    )
    for pattern in STRUCTS:
        match = re.search(pattern, regs, re.M | re.S)
        if not match:
            raise ValueError("Missing production struct: " + pattern)
        definitions += "\n" + match[0]

    bodies = []
    for kind, fn in INPUT_FUNCS:
        body = extract_c_fn(inp, kind, fn)
        if mutation and mutation[0] == fn:
            assert body.count(mutation[1]) == 1, f"mutation anchor changed: {mutation[1]!r}"
            body = body.replace(mutation[1], mutation[2])
        bodies.append(body)
    if "-DAIRPORT_WCL" in extra_flags:
        for sig in WCL_FUNCS:
            body = extract_cpp_method(wcl, sig)
            if mutation and mutation[0] == sig:
                assert body.count(mutation[1]) == 1, f"mutation anchor changed: {mutation[1]!r}"
                body = body.replace(mutation[1], mutation[2])
            bodies.append(body)
    for kind, fn in HAL_FUNCS:
        body = extract_c_fn(hal, kind, fn)
        if mutation and mutation[0] == fn:
            assert body.count(mutation[1]) == 1, f"mutation anchor changed: {mutation[1]!r}"
            body = body.replace(mutation[1], mutation[2])
        bodies.append(body)

    src = output / f"{name}.cpp"
    src.write_text("\n".join((prelude.replace("// REG-DEFINITIONS", definitions), "\n".join(bodies), checks)))
    exe = output / name
    subprocess.run([
        "clang++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
        "-Wno-unused-function", "-Wno-unused-parameter", "-Wno-unused-variable",
        "-Wno-unused-but-set-variable",
        "-Wno-missing-field-initializers", "-Wno-reorder-init-list", "-Wno-format",
        *extra_flags, str(src), "-o", str(exe),
    ], check=True)
    return exe


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()

    inp = (args.source / "mtk80211/openbsd/net80211/ieee80211_input.c").read_text()
    wcl = (args.source / "AirportMtkWlan/WCL/WCL.cpp").read_text()
    hal = (args.source / "SimpleMtkWlan/hal_mwx/MtkMwx.cpp").read_text()
    regs = (args.source / "SimpleMtkWlan/hal_mwx/if_mwxreg.h").read_text()
    template = Path(__file__).with_name("wcl-deauth-rxdeaf-checks.cpp").read_text()
    output = args.output.absolute()
    output.mkdir()

    ok = True
    ok &= subprocess.run([str(build(template, inp, wcl, hal, regs, output, "wcl-deauth-rxdeaf-wcl", ("-DAIRPORT_WCL",)))]).returncode == 0
    ok &= subprocess.run([str(build(template, inp, wcl, hal, regs, output, "wcl-deauth-rxdeaf-standalone"))]).returncode == 0

    controls = (
        ("drop-wcl-leaving-deauth", ("-DAIRPORT_WCL",), ("ieee80211_recv_deauth", "ic->ic_wcl_leaving", "false")),
        ("drop-wcl-leaving-set", ("-DAIRPORT_WCL",), ("IOReturn AirportItlwmSkywalkInterface::leaveWCLNetwork", "ic->ic_wcl_leaving = true;", "(void)0;")),
        ("restore-wcl-auth-on-deauth", ("-DAIRPORT_WCL",), ("ieee80211_recv_deauth", "ieee80211_new_state(ic, IEEE80211_S_SCAN, -1);", "ieee80211_new_state(ic, IEEE80211_S_AUTH, IEEE80211_FC0_SUBTYPE_DEAUTH);")),
        ("drop-sauth-bssid-guard", ("-DAIRPORT_WCL",), ("mwx_newstate_task", "IEEE80211_IS_MULTICAST(ic->ic_bss->ni_bssid) ||", "false ||")),
        ("drop-mt7902-deaf-wildcard-gate", ("-DAIRPORT_WCL",), ("mwx_scan_check_rx_deaf", "!sc->sc_scan_was_wildcard || complete_ch < 8", "false")),
        ("drop-mt7902-deaf-3scan-gate", ("-DAIRPORT_WCL",), ("mwx_scan_check_rx_deaf", "const uint32_t min_scans = (sc->sc_hwtype == MWX_HW_MT7902) ? 3U : 2U;", "const uint32_t min_scans = 2U;")),
    )
    for name, flags, mutation in controls:
        try:
            exe = build(template, inp, wcl, hal, regs, output, name, flags, mutation)
            detected = subprocess.run([str(exe)], stdout=subprocess.DEVNULL).returncode != 0
        except AssertionError:
            detected = False
        print(("DETECTED " if detected else "MISSED ") + name)
        ok &= detected

    raise SystemExit(0 if ok else 1)


if __name__ == "__main__":
    main()
