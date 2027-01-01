"""Check HIF results through the production system power state machine."""

import argparse
from pathlib import Path
import re
import subprocess


def extract(pattern, source):
    match = re.search(pattern, source, re.M | re.S)
    if not match:
        raise ValueError(f"Missing production definition: {pattern}")
    return match[0]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    here = Path(__file__).resolve().parent
    hal = (args.source / "SimpleMtkWlan/hal_mwx/MtkMwx.cpp").read_text()
    regs = (args.source / "SimpleMtkWlan/hal_mwx/if_mwxreg.h").read_text()
    airport = (args.source / "AirportMtkWlan/AirportItlwmV2.cpp").read_text()
    simple_pm = (args.source / "SimpleMtkWlan/pm.cpp").read_text()
    commands = "\n".join(
        line for line in regs.replace("\\\n", " ").splitlines()
        if re.match(r"^#define\s+(?:MCU_UNI_CMD_(?:DEV_INFO_UPDATE|BSS_INFO_UPDATE|STA_REC_UPDATE|HIF_CTRL|OFFLOAD|SUSPEND)\b|PCIE_LPCR_HOST_OWN_SYNC\b|"
                    r"MT_WFDMA0_(?:RST|GLO_CFG_(?:CSR_DISP_BASE_PTR_CHAIN_EN|OMIT_)|"
                    r"GLO_CFG_EXT0|CSR_TX_DMASHDL_ENABLE)|MT_DMASHDL_(?:SW_CONTROL|DMASHDL_BYPASS))", line)
    )
    functions = (
        "mwx_intr_arm", "mwx_intr_arm_gated", "mwx_intr_publish", "mwx_intr_firmware_mask",
        "mwx_init", "mwx_fullreset", "mwx_poll", "mwx_dma_rings_allocated",
        "mwx_dma_disable", "mwx_dma_rebuild_gated", "mwx_dma_reset",
        "mwx_mcu_is_uni_status_cmd",
        "mwx_mcu_wait_resp_int", "mwx_mcu_send_wait", "mwx_mcu_set_hif_suspend",
        "mwx_syspm_quiesce_gated", "mwx_syspm_unquiesce_gated",
        "mwx_syspm_pending", "mwx_syspm_verify_wake", "mwx_syspm_close_gated",
        "mwx_syspm_park", "mwx_dma_reinit_gated", "mwx_dma_reinit_cond",
        "mwx_syspm_run_gated",
        "mwx_sys_suspend", "mwx_sys_resume_reload", "mwx_sys_resume_work", "mwx_syspm_begin_wake_gated",
        "mwx_suspend_legacy",
        "mwx_syspm_submit_gated", "mwx_syspm_complete_gated", "mwx_syspm_collect_gated",
        "mwx_syspm_task", "mwx_syspm_enabled",
        "mwx_resume_legacy",
        "mwx_iface_claim_gated", "mwx_iface_owned",
        "mwx_iface_change_gated", "mwx_iface_finish_gated",
        "mwx_stop_prepare_gated", "mwx_stop_begin",
    )
    output = args.output.resolve()
    output.mkdir()
    code = output / "syspm.cpp"
    code.write_text("\n".join((
        commands,
        "#include <cstdint>", "using IOReturn = int;",
        extract(r"^struct mwx_stop_ctx \{.*?^\};", hal),
        extract(r"^struct mwx_iface_change \{.*?^\};", hal),
        (here / "syspm-host.hpp").read_text(),
        extract(r"^enum \{\n\tMWX_SYSPM_STEP_NONE.*?^\};", hal),
        extract(r"^enum \{\n\tMWX_SYSPM_REQUEST_IDLE.*?^\};", hal),
        extract(r"^struct mwx_syspm_completion \{.*?^\};", hal),
        *(extract(rf"^(?:static )?(?:int|void|bool|uint32_t|IOReturn)\n{name}\([^;{{]+^\{{.*?^\}}", hal)
          for name in functions),
        extract(r"^IOReturn\nMtkMwx::systemPower\(bool doSuspend\).*?^\}", hal),
        extract(r"^IOReturn\nMtkMwx::legacyPower\(.*?^\}", hal),
        *(extract(rf"^IOReturn\nMtkMwx::{name}\(.*?^\}}", hal) for name in ("enable", "disable")),
        *(extract(rf"^void\nMtkMwx::{name}\(\).*?^\}}", hal) for name in ("suspend", "resume")),
        (here / "syspm-airport.hpp").read_text(),
        *(extract(rf"^IOReturn AirportItlwm::{name}\(.*?^\}}", airport) for name in ("enableAdapter", "disableAdapter")),
        extract(r"^void AirportItlwm::stopAdapterWatchdog\(\).*?^\}", airport),
        *(extract(rf"^IOReturn AirportItlwm::{name}\(\).*?^\}}", airport)
          for name in ("setPowerStateOn", "setPowerStateOff")),
        extract(r"^IOReturn AirportItlwm::setPowerState\(.*?^\}", airport),
        extract(r"^IOReturn AirportItlwm::registerWithPolicyMaker\(.*?^\}", airport),
        extract(r"^IOReturn AirportItlwm::\nsetPOWER\(.*?^\}", airport),
        *(extract(rf"^IOReturn SimpleMtkWlan::{name}\(\).*?^\}}", simple_pm)
          for name in ("setPowerStateOff", "setPowerStateOn")),
        extract(r"^IOReturn SimpleMtkWlan::setPowerState\(.*?^\}", simple_pm),
        extract(r"^IOReturn SimpleMtkWlan::registerWithPolicyMaker\(.*?^\}", simple_pm),
        (here / "pm-thread-checks.cpp").read_text(),
        (here / "syspm-checks.cpp").read_text(),
    )))
    binary = output / "syspm"
    command = ["clang++", "-std=c++14", "-save-temps=obj", "-g", "-fsanitize=address,undefined",
               "-fno-sanitize-recover=all", str(code), "-o", str(binary)]
    with (output / "compile.log").open("x") as log:
        log.write(repr(command) + "\n")
        log.flush()
        subprocess.run(command, stdout=log, stderr=subprocess.STDOUT, check=True)
    with (output / "run.log").open("x") as log:
        result = subprocess.run([str(binary)], stdout=log, stderr=subprocess.STDOUT, timeout=30)
    print((output / "run.log").read_text(), end="")
    return result.returncode


if __name__ == "__main__":
    raise SystemExit(main())
