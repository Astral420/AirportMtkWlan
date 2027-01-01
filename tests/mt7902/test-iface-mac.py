"""Check MAC-change admission and interface publication on host fixtures.

The generated translation unit compiles the production reservation functions,
the gated stop prepare, and the Airport/Simple frontend callers. It is built
twice: with AIRPORT_WCL (WCL frontend) and without it (plain Ethernet path).
"""

import argparse
from pathlib import Path
import re
import subprocess


def extract(pattern, source):
    match = re.search(pattern, source, re.M | re.S)
    if not match:
        raise ValueError(f"Missing production definition: {pattern}")
    return match[0]


def build(source, here, output, variant, defines, baseline=False):
    code = output / f"{variant}.cpp"
    hal = (source / "SimpleMtkWlan/hal_mwx/MtkMwx.cpp").read_text()
    airport = (source / "AirportMtkWlan/AirportItlwmV2.cpp").read_text()
    simple = (source / "SimpleMtkWlan/SimpleMtkWlan.cpp").read_text()
    header = (source / "SimpleMtkWlan/hal_mwx/MtkMwx.hpp").read_text()
    host = (here / "iface-mac-host.hpp").read_text().replace("// PRODUCTION_LIFECYCLE", extract(r"^class MtkMwxLifecycle \{.*?^\};", header)).replace("// PRODUCTION_FRONTEND_CALL", extract(r"^class MtkMwxFrontendCall \{.*?^\};", header).replace("// Only access", "if (frontendLookupProbe) frontendLookupProbe();\n        // Only access"))
    host = host.replace("// PRODUCTION_SKYWALK_POWER", extract(r"    virtual IOReturn setPOWER\(IO80211SkywalkInterface.*?^    \}", (source / "AirportMtkWlan/AirportItlwmV2.hpp").read_text()).replace("virtual ", "").replace(" override", ""))

    hal_static = (
        "mwx_iface_claim_gated", "mwx_iface_change_gated", "mwx_iface_owned", "mwx_iface_release_gated", "mwx_iface_finish_gated", "mwx_mac_address_valid",
        "mwx_mac_drain_free", "mwx_mac_drain_complete_gated", "mwx_mac_drain_arm", "mwx_mac_drain_advance", "mwx_mac_drain_fire", "mwx_mac_drain_alloc",
        "mwx_mac_reserve_gated", "mwx_mac_finish_gated", "mwx_mac_release_gated", "mwx_mac_reconcile_finish", "mwx_mac_start_gated",
        "mwx_intr_pending", "mwx_intr", "mwx_intr_timeout", "mwx_intr_arm",
        "mwx_start", "mwx_stop_prepare_gated", "mwx_stop_begin", "mwx_stop_finish", "mwx_stop",
        "mwx_reset_admit_gated", "mwx_reset_request_submit", "mwx_request_fullreset", "mwx_syspm_collect_gated",
    )
    hal_member = (
        "reserveMacChange", "stopInterfaceOwned", "startInterfaceOwned",
        "finishMacChange", "runInterfaceWork", "beginFrontendCall",
    )
    airport_member = (
        "setHardwareAddress", "enable", "disable", "enableAdapter",
        "disableAdapter", "macDrain", "macReconcile", "macLatchGated", "macPublishGated", "setEAPOLTransportGated",
    )
    simple_member = ("setHardwareAddress", "enable", "disable", "macDrain", "macReconcile")
    if baseline:   # pre-owner sources (3397c90): keep only what they define
        hal_static = tuple(n for n in hal_static if re.search(rf"\n{n}\(", hal))
        airport_member = tuple(n for n in airport_member if f"AirportItlwm::{n}(" in airport)
        simple_member = tuple(n for n in simple_member if f"SimpleMtkWlan::{n}(" in simple)
    new_api = [] if baseline else [True]

    code.write_text("\n".join((
        "#include <cstdint>", "using IOReturn = int;", "#define IEEE80211_ADDR_LEN 6", "struct OSObject;", "struct mwx_mac_drain;", "using thread_call_param_t = void *;",
        *(extract(r"^enum \{ MWX_PUB_NONE.*?^enum mwx_mac_step \{[^}]*\};", header) for _ in new_api),
        extract(r"^struct mwx_stop_ctx \{.*?^\};", hal),
        extract(r"^struct mwx_iface_change \{.*?^\};", hal),
        extract(r"^struct mwx_mac_request \{.*?^\};", hal),
        *(extract(r"^#define MWX_MAC_DRAIN_BACKOFF_MS.*?\n#define MWX_MAC_DRAIN_BACKOFF_MAX_MS.*?\n", hal) for _ in new_api),
        extract(r"^struct mwx_reset_request \{.*?^\};", hal),
        extract(r"^struct mwx_mac_finish \{.*?^\};", hal),
        extract(r"^struct mwx_mac_reconcile \{.*?^\};", hal),
        host,
        *(extract(r"^struct mwx_mac_drain \{.*?^\};", hal) for _ in new_api),
        (here / "iface-mac-hardware.hpp").read_text(),
        extract(r"^int\nmwx_preinit\(.*?^\}", hal),
        extract(r"^int\nmwx_init\(.*?^\}", hal).replace("rv = mwx_init_hw(ifp);", "++inits; rv = mwx_init_hw(ifp);").replace("return mwx_init_hw(ifp);", "++inits; return mwx_init_hw(ifp);"),
        extract(r"^int\nmwx_init_hw\(.*?^\}", hal),
        *(extract(rf"^(?:static )?(?:int|void|bool|uint32_t|IOReturn|struct mwx_mac_drain \*)\n{name}\([^;{{]+^\{{.*?^\}}", hal)
          for name in hal_static),
        extract(r"^void\nmwx_reset\(.*?^\}", hal),
        *(extract(rf"^(?:static )?(?:int|void)\n{name}\([^;{{]+^\{{.*?^\}}", hal)
          for name in (("mwx_fullreset", "mwx_reset_task") if not baseline else ())),
        extract(r"^struct mwx_sync_work \{.*?^\};", hal),
        *(extract(rf"^static (?:void|IOReturn)\n{name}\(.*?^\}}", hal)
          for name in ("mwx_sync_drop", "mwx_sync_execute", "mwx_sync_complete_gated", "mwx_sync_task", "mwx_sync_wait_gated")),
        extract(r"^bool\nMtkMwx::onFrontendWorker\(.*?^\}", hal),
        extract(r"^void\nMtkMwx::closeFrontendCalls\(.*?^\}", hal),
        extract(r"^void\nMtkMwx::endFrontendCall\(.*?^\}", hal),
        extract(r"^bool\nMtkMwx::drainFrontendCalls\(.*?^\}", hal),
        *(extract(rf"^IOReturn\nMtkMwx::{name}\(.*?^\}}", hal)
          for name in hal_member),
        *(extract(rf"^IOReturn\nMtkMwx::{name}\(.*?^\}}", hal).replace(f"MtkMwx::{name}(", f"MtkMwx::{name}Real(") for name in ("enable", "disable")),
        extract(r"^bool\nMtkMwx::dataOutputAllowed\(.*?^\}", hal),
        *(extract(rf"^(?:IOReturn|UInt32) AirportItlwm::{name}\(.*?^\}}", airport)
          for name in ("outputStartGated", "outputPacketGated", "outputPacket", "enqueuePacket")),
        *(extract(rf"^(?:IOReturn|UInt32|bool) SimpleMtkWlan::{name}\(.*?^\}}", simple)
          for name in ("outputStartGated", "outputPacketGated", "outputPacket", "enqueuePacket")),
        *(extract(rf"^void AirportItlwm::{name}\(.*?^\}}", airport)
          for name in ("stopAdapterWatchdog", "releaseAdapterWatchdog", "watchdogAction")),
        extract(r"^IOReturn AirportItlwm::halDebugPollGated\(.*?^\}", airport),
        *(extract(rf"^IOReturn AirportItlwm::{name}\(.*?^\}}", airport)
          for name in airport_member),
        extract(r"^IOReturn AirportItlwm::\nsetPOWER\(.*?^\}", airport),
        "namespace AirportWCL {" + extract(r"^inline bool consumeMacReconfiguration\(.*?^\}", (source / "AirportMtkWlan/WCL/WCL.hpp").read_text()) + "}",
        extract(r"^bool AirportItlwm::\nsetLinkStatus\(.*?^\}", airport),
        extract(r"^bool SimpleMtkWlan::\nsetLinkStatus\(.*?^\}", simple),
        *(extract(rf"^IOReturn SimpleMtkWlan::{name}\(.*?^\}}", simple)
          for name in simple_member),
        *(extract(rf"^void {cls}::stopProvider\(.*?^\}}", body) for cls, body in (("AirportItlwm", airport), ("SimpleMtkWlan", simple))),
        *(extract(rf"^void {cls}::stop\(IOService \*provider\).*?^\}}", body) for cls, body in (("AirportItlwm", airport), ("SimpleMtkWlan", simple))),
        (here / "iface-mac-checks.cpp").read_text(),
    )))

    binary = output / variant
    command = ["clang++", "-std=c++14", "-save-temps=obj", "-g",
               "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
               *defines, str(code), "-o", str(binary)]
    with (output / f"{variant}-compile.log").open("x") as log:
        log.write(repr(command) + "\n")
        log.flush()
        subprocess.run(command, stdout=log, stderr=subprocess.STDOUT, check=True)
    with (output / f"{variant}-run.log").open("x") as log:
        result = subprocess.run([str(binary)], stdout=log, stderr=subprocess.STDOUT,
                                timeout=60)
    print((output / f"{variant}-run.log").read_text(), end="")
    return result.returncode


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--baseline", action="store_true",
                        help="source predates the deferred owner (3397c90): build only the negative control, which must FAIL")
    args = parser.parse_args()
    here = Path(__file__).resolve().parent
    output = args.output.resolve()
    output.mkdir()
    status = 0
    for variant, defines in (
        ("wcl", ["-DAIRPORT_WCL=1", "-D__PRIVATE_SPI__=1"]),
        ("plain", ["-D__PRIVATE_SPI__=1"]),
    ):
        status |= build(args.source, here, output, variant, defines + (["-DP2B_BASELINE=1"] if args.baseline else []), args.baseline)
    return status


if __name__ == "__main__":
    raise SystemExit(main())
