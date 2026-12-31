#!/usr/bin/env python3
"""Verify Phase 4 WCL LQM contracts, boundary resets, MT7902 AWDL gates, and P4-7 first-fault tracking."""

import argparse
from pathlib import Path
import re
import subprocess


def extract_block(source, pattern):
    match = re.search(pattern, source, re.M | re.S)
    if not match:
        raise ValueError("Missing block: " + pattern)
    return match[0]


def extract_fn(source, name):
    match = re.search(rf"^static void\n{name}\(.*?^\}}", source, re.M | re.S)
    if not match:
        raise ValueError("Missing production function: " + name)
    return match[0]


def build_and_run(template, wcl_hpp, hal, output, name, target_macro, wcl_mut=None, hal_mut=None):
    wcl_copy = output / f"{name}-WCL.hpp"
    wcl_text = wcl_hpp
    if wcl_mut:
        old, new = wcl_mut
        if wcl_text.count(old) != 1:
            raise ValueError("WCL mutation anchor changed: " + old)
        wcl_text = wcl_text.replace(old, new)
    wcl_copy.write_text(wcl_text)

    structs = "\n\n".join((
        extract_block(hal, r"^enum mwx_ff_phase : uint32_t \{.*?^\};"),
        extract_block(hal, r"^#define MWX_FF_LOG_BUDGET .*?$"),
        extract_block(hal, r"^struct mwx_first_fault \{.*?^\};"),
    ))
    bodies = "\n\n".join((
        extract_fn(hal, "mwx_ff_begin_generation"),
        extract_fn(hal, "mwx_ff_record_phase"),
    ))
    if hal_mut:
        old, new = hal_mut
        if bodies.count(old) != 1:
            raise ValueError("HAL mutation anchor changed: " + old)
        bodies = bodies.replace(old, new)

    src_text = (
        template
        .replace('#include "WCL_HEADER"', f'#include "{wcl_copy.name}"')
        .replace("// PRODUCTION STRUCTS", structs)
        .replace("// PRODUCTION BODIES", bodies)
    )
    src = output / f"{name}.cpp"
    src.write_text(src_text)
    exe = output / name
    cmd = [
        "clang++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
        "-Wno-unused-function", "-Wno-unused-parameter",
        f"-D__IO80211_TARGET={target_macro}",
        "-D__MAC_15_2=150200", "-D__MAC_26_0=260000",
        f"-I{output}", str(src), "-o", str(exe),
    ]
    subprocess.run(cmd, check=True)
    return subprocess.run([str(exe)], stdout=subprocess.DEVNULL if (wcl_mut or hal_mut) else None).returncode


def verify_wcl_and_awdl_gates(source_root):
    wcl_cpp = (source_root / "AirportMtkWlan/WCL/WCL.cpp").read_text()
    itlwm_cpp = (source_root / "AirportMtkWlan/AirportItlwmV2.cpp").read_text()
    skywalk_cpp = (source_root / "AirportMtkWlan/AirportItlwmSkywalkInterface.cpp").read_text()
    hal_hpp = (source_root / "include/HAL/MtkHalService.hpp").read_text()
    mwx_cpp = (source_root / "SimpleMtkWlan/hal_mwx/MtkMwx.cpp").read_text()

    # 1. WCL LQM & beacon state reset at all 5 join/leave/fail/stop/deauth boundaries
    assert wcl_cpp.count("wclLqmBeacons = 0;") >= 5, "wclLqmBeacons must reset across startJoin/failJoin/leave/stop/deauth"
    assert wcl_cpp.count("wclLqmReportedBeacons = 0;") >= 5, "wclLqmReportedBeacons must reset across all 5 boundaries"
    assert wcl_cpp.count("wclAssociatedBeacons = 0;") >= 5, "wclAssociatedBeacons must reset across all 5 boundaries"

    # 2. Null-safe isMT7902() exposed on HAL boundary and controller
    assert "virtual bool isMT7902() { return false; }" in hal_hpp
    assert "MtkMwx::isMT7902()" in mwx_cpp
    assert "AirportItlwm::isMT7902()" in itlwm_cpp

    # 3. MT7902 AWDL rejected at every entry point (B4 full-suite & legacy) while MT7921/22 preserved
    assert 'else if (isMT7902()) {\n            setProperty("MtkAwdlAutoArmed", false);\n            setProperty("MtkAwdlDisableReason", "unsupported-chip");' in itlwm_cpp
    assert "const bool awdlProbe = !isMT7902() && mtk_awdl_diagnostics_enabled();" in itlwm_cpp
    assert "if (!no_awdl && !isMT7902()) {" in itlwm_cpp
    assert "if (no_awdl || isMT7902()) {" in itlwm_cpp
    assert "if (!isMT7902() && mtk_awdl_diagnostics_enabled() && role == APPLE80211_VIF_AWDL && address)" in itlwm_cpp
    assert skywalk_cpp.count("instance->isMT7902()") >= 3, "Skywalk RSDB and VIRTUAL_IF_CREATE must reject MT7902"
    assert "(sc->sc_hwtype == MWX_HW_MT7922 || sc->sc_hwtype == MWX_HW_MT7921)" in mwx_cpp

    # 4. Health publisher exposes P4-7 first-fault properties safely and preserves MTKWiFiLastMCUCmd
    assert "if (!com || com->sc_detaching || !mwxController())" in mwx_cpp
    for prop in (
        "MTKWiFiLastMCUCmd",
        "MTKWiFiFFGeneration",
        "MTKWiFiFFLastPhase",
        "MTKWiFiFFFirstErrPhase",
        "MTKWiFiFFFirstErrCode",
        "MTKWiFiFFLogUsed",
        "MTKWiFiFFLogSuppressed",
    ):
        assert f'"{prop}"' in mwx_cpp, f"Missing published property {prop}"
    print("PASS wcl-lqm-awdl structural & chip-gate checks")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()

    wcl_hpp = (args.source / "AirportMtkWlan/WCL/WCL.hpp").read_text()
    hal = (args.source / "SimpleMtkWlan/hal_mwx/MtkMwx.cpp").read_text()
    template = Path(__file__).with_name("wcl-lqm-awdl-checks.cpp").read_text()
    output = args.output.absolute()
    output.mkdir()

    verify_wcl_and_awdl_gates(args.source)

    ok = True
    ok &= build_and_run(template, wcl_hpp, hal, output, "tahoe", "__MAC_26_0") == 0
    ok &= build_and_run(template, wcl_hpp, hal, output, "sequoia", "__MAC_15_2") == 0

    # Mutation controls
    controls = (
        ("lqm-drop-snapshot-valid", ("out.snapshotValid = 1;", "out.snapshotValid = 0;"), None),
        ("ff-exceed-log-budget", None, (
            'if (sc->sc_ff.log_used < MWX_FF_LOG_BUDGET) {\n\t\tsc->sc_ff.log_used++;\n\t\tMWX_DEV_LOG(sc, "ff gen=%u phase=%u rv=%d cid=0x%x seq=%u\\n",',
            'if (1) {\n\t\tsc->sc_ff.log_used++;\n\t\tMWX_DEV_LOG(sc, "ff gen=%u phase=%u rv=%d cid=0x%x seq=%u\\n",',
        )),
        ("ff-overwrite-first-error", None, ("if (rv != 0 && !sc->sc_ff.first_err_latched) {", "if (rv != 0) {")),
    )
    for name, wcl_mut, hal_mut in controls:
        detected = build_and_run(template, wcl_hpp, hal, output, name, "__MAC_26_0", wcl_mut, hal_mut) != 0
        print(("DETECTED " if detected else "MISSED ") + name)
        ok &= detected

    raise SystemExit(0 if ok else 1)


if __name__ == "__main__":
    main()
