"""Check exact MCU wire bytes of the MT7902 Phase 3 helpers using the real bodies."""

import argparse
from pathlib import Path
import re
import subprocess

FUNCTIONS = (
    ("int", "mt7921_mcu_set_rx_filter"),
    ("int", "mt7921_mcu_uni_add_dev"),
    ("int", "mt7921_mcu_set_chan_info"),
    ("void", "mt7921_mcu_build_sku"),
    ("int", "mt7921_mcu_rate_txpower_band"),
    ("int", "mwx_mt7902_start_rx_path"),
)
DEFINES = (
    r"MCU_CE_CMD_SET_RX_FILTER|MT7921_FILTER_ENABLE|MCU_EXT_CMD_CHANNEL_SWITCH|MCU_CE_CMD_SET_RATE_TX_POWER|MCU_EXT_CMD_SET_RX_PATH|MT_SKU_POWER_LIMIT|MT_TX_PWR_BAND_\w+|MCU_UNI_CMD_DEV_INFO_UPDATE|MCU_UNI_CMD_BSS_INFO_UPDATE|"
    r"UNI_BSS_INFO_BASIC|DEV_INFO_ACTIVE|STA_TYPE_\w+|NETWORK_\w+"
)
STRUCTS = (
    r"^struct mt76_connac_bss_basic_tlv \{.*?^\}[^\n]*;",
    r"^enum \{\s*CMD_CBW_20MHZ,.*?^\};",
    r"^enum \{\s*CH_SWITCH_NORMAL = 0,.*?^\};",
    r"^struct mt76_connac_sku_tlv \{.*?^\} __packed;",
    r"^struct mt76_connac_tx_power_limit_tlv \{.*?^\} __packed;",
)


def extract(source, kind, name):
    match = re.search(rf"^{kind}\n{name}\(.*?^\}}", source, re.M | re.S)
    if not match:
        raise ValueError(f"Missing production function: {name}")
    return match[0]


def build(template, hal, regs, output, name, mutation=None):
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
    for kind, function in FUNCTIONS:
        body = extract(hal, kind, function)
        if mutation and mutation[0] == function:
            if body.count(mutation[1]) != 1:
                raise ValueError("mutation anchor changed: " + mutation[1])
            body = body.replace(mutation[1], mutation[2])
        bodies.append(body)
    source = output / f"{name}.cpp"
    source.write_text("\n".join((prelude.replace("// REG-DEFINITIONS", definitions), "\n".join(bodies), checks)))
    executable = output / name
    subprocess.run(["clang++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
                    "-Wno-unused-function", "-Wno-unused-parameter", "-Wno-missing-field-initializers", "-Wno-reorder-init-list", str(source), "-o", str(executable)],
                   check=True)
    return executable


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    hal = (args.source / "SimpleMtkWlan/hal_mwx/MtkMwx.cpp").read_text()
    regs = (args.source / "SimpleMtkWlan/hal_mwx/if_mwxreg.h").read_text()
    template = Path(__file__).with_name("init-bytes-checks.cpp").read_text()
    output = args.output.absolute()
    output.mkdir()
    ok = subprocess.run([str(build(template, hal, regs, output, "init-bytes"))]).returncode == 0
    controls = (
        ("wrong-filter-mode", ("mt7921_mcu_set_rx_filter", ".mode = (uint8_t)(fif ? 1 : 2),", ".mode = 2,")),
        ("filter-error-dropped", ("mt7921_mcu_set_rx_filter", "return mwx_mcu_send_msg(sc, MCU_CE_CMD_SET_RX_FILTER, &req, sizeof(req),\n\t    NULL);", "mwx_mcu_send_msg(sc, MCU_CE_CMD_SET_RX_FILTER, &req, sizeof(req),\n\t    NULL); return 0;")),
        ("keep-node-wcid-on-initial-bss", ("mt7921_mcu_uni_add_dev", "if (sc->sc_hwtype == MWX_HW_MT7902 && enable) {\n\t\t\tbasic_req.basic.bmc_tx_wlan_idx = 0;", "if (0) {\n\t\t\tbasic_req.basic.bmc_tx_wlan_idx = 0;")),
        ("channel-6-fallback-on-7902", ("mt7921_mcu_set_chan_info", "if (sc->sc_hwtype == MWX_HW_MT7902 &&\n\t    (channel == NULL", "if (0 &&\n\t    (channel == NULL")),
        ("tail-count-not-applied", ("mt7921_mcu_rate_txpower_band", "if (sc->sc_hwtype == MWX_HW_MT7902)\n\t\t\ttx_power_tlv->n_chan = num_ch;", "")),
        ("rx-path-status-ignored", ("mwx_mt7902_start_rx_path", "if (status != 0) {", "if (0) {")),
        ("rx-path-not-armed", ("mwx_mt7902_start_rx_path", "sc->sc_rx_path_strict = true;", "")),
        ("rx-path-armed-forever", ("mwx_mt7902_start_rx_path", "sc->sc_rx_path_strict = false;", "")),
        ("rx-path-always-on", ("mwx_mt7902_start_rx_path", "if (enabled == 0) {", "if (0) {")),
        ("rx-path-default-off", ("mwx_mt7902_start_rx_path", "int enabled = 1, seq = 0, rv;", "int enabled = 0, seq = 0, rv;")),
        ("send-bss-after-failed-dev", ("mt7921_mcu_uni_add_dev", "if (rv < 0 || (sc->sc_hwtype == MWX_HW_MT7902 && enable && rv != 0))", "if (rv < 0)")),
    )
    for name, mutation in controls:
        executable = build(template, hal, regs, output, name, mutation)
        detected = subprocess.run([str(executable)], stdout=subprocess.DEVNULL).returncode != 0
        print(("DETECTED " if detected else "MISSED ") + name)
        ok &= detected
    raise SystemExit(0 if ok else 1)


if __name__ == "__main__":
    main()
