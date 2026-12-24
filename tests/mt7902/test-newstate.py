"""Run the real mwx_newstate_task AUTH/RUN paths against recording stubs."""

import argparse
from pathlib import Path
import re
import subprocess

FUNCTIONS = (
    ("int", "mt7921_mcu_set_chan_info"),
    ("int", "mt7921_set_channel"),
    ("void", "mwx_newstate_task"),
)
DEFINES = r"MCU_EXT_CMD_CHANNEL_SWITCH|MCU_EXT_CMD_SET_RX_PATH"
STRUCTS = (
    r"^enum \{\s*CMD_CBW_20MHZ,.*?^\};",
    r"^enum \{\s*CH_SWITCH_NORMAL = 0,.*?^\};",
)


def extract(source, kind, name):
    match = re.search(rf"^(?:static )?{kind}\n{name}\(.*?^\}}", source, re.M | re.S)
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
    subprocess.run(["clang++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
                    "-Wno-unused-parameter", "-Wno-missing-field-initializers", "-Wno-reorder-init-list", "-Wno-format",
                    str(source), "-o", str(executable)], check=True)
    return executable


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    hal = (args.source / "SimpleMtkWlan/hal_mwx/MtkMwx.cpp").read_text()
    regs = (args.source / "SimpleMtkWlan/hal_mwx/if_mwxreg.h").read_text()
    template = Path(__file__).with_name("newstate-checks.cpp").read_text()
    output = args.output.absolute()
    output.mkdir()
    ok = subprocess.run([str(build(template, hal, regs, output, "newstate"))]).returncode == 0
    controls = (
        ("auth-tune-failure-ignored", ("mwx_newstate_task", "rv = mt7921_set_channel(sc);\n\t\tif (rv)\n\t\t\tbreak;", "(void)mt7921_set_channel(sc);")),
        ("run-width-error-swallowed", ("mwx_newstate_task", "if (crv != 0 && sc->sc_hwtype == MWX_HW_MT7902) {", "if (0) {")),
        ("init-default-channel-reintroduced", ("mt7921_mcu_set_chan_info", "if (sc->sc_ic.ic_opmode == IEEE80211_M_STA &&\n\t    sc->sc_ic.ic_bss != NULL &&", "if (sc->sc_hwtype == MWX_HW_MT7902 && sc->sc_ic.ic_state == IEEE80211_S_INIT) {} else if (sc->sc_ic.ic_opmode == IEEE80211_M_STA &&\n\t    sc->sc_ic.ic_bss != NULL &&")),
        ("auth-tune-skipped", ("mwx_newstate_task", "rv = mt7921_set_channel(sc);\n\t\tif (rv)\n\t\t\tbreak;", "")),
    )
    for name, mutation in controls:
        detected = subprocess.run([str(build(template, hal, regs, output, name, mutation))],
                                  stdout=subprocess.DEVNULL).returncode != 0
        print(("DETECTED " if detected else "MISSED ") + name)
        ok &= detected
    raise SystemExit(0 if ok else 1)


if __name__ == "__main__":
    main()
