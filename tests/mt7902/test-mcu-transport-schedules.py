"""Exercise deterministic MCU producer and DMA reset schedules with host stubs."""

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
    parser.add_argument("--expect-current-gaps", action="store_true")
    args = parser.parse_args()
    hal = (args.source / "SimpleMtkWlan/hal_mwx/MtkMwx.cpp").read_text()
    regs = (args.source / "SimpleMtkWlan/hal_mwx/if_mwxreg.h").read_text()
    macros = "\n".join(
        line for line in regs.replace("\\\n", " ").splitlines()
        if re.match(r"^#define\s+(?:MCU_|CMD_S2D_|MT_DMA_|MT_WFDMA0_GLO_CFG|MT_WFDMA0_HOST_INT_ENA|MT_TXD[01]_|MT_TX_|MT_HDR_FORMAT_CMD)", line)
    )
    descriptors = ("mwx_mcu_txd", "mwx_uni_txd")
    functions = (
        ("static inline int", "mwx_dma_free_slots"),
        ("int", "mwx_dma_tx_enqueue"), ("static IOReturn", "mwx_dma_rebuild_gated"),
        ("int", "mwx_dma_reset"),
        ("static uint8_t", "mwx_mcu_next_seq"),
        ("static bool", "mwx_mcu_is_uni_status_cmd"),
        ("int", "mwx_mcu_send_mbuf"), ("int", "mwx_mcu_wait_resp_int"),
        ("bool", "mwx_dma_rx_done"),
    )
    prelude, checks = Path(__file__).with_name("mcu-transport-schedules.cpp").read_text().split(
        "// PRODUCTION BODIES"
    )
    code = "\n".join((
        prelude,
        macros,
        *(extract(rf"^struct {name} \{{.*?^\}} __packed __aligned\(4\);", regs) for name in descriptors),
        *(extract(rf"^{kind}\n{name}\(.*?^\}}", hal) for kind, name in functions),
        checks,
    ))
    output = args.output.absolute()
    output.mkdir()
    cpp = output / "transport-schedules.cpp"
    cpp.write_text(code)
    executable = output / "transport-schedules"
    command = ["clang++", "-std=c++14", "-save-temps=obj", "-g",
               "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
               str(cpp), "-o", str(executable)]
    with (output / "compile.log").open("x") as log:
        log.write(repr(command) + "\n")
        log.flush()
        subprocess.run(command, stdout=log, stderr=subprocess.STDOUT, check=True)
    command = [str(executable)]
    if args.expect_current_gaps:
        command.append("--expect-current-gaps")
    result = subprocess.run(command, capture_output=True, text=True)
    (output / "run.log").write_text(result.stdout + result.stderr)
    print(result.stdout + result.stderr, end="")
    result.check_returncode()


if __name__ == "__main__":
    main()
