"""Run the actual mwx_init_hw body against recording MCU/MMIO stubs."""

import argparse
from pathlib import Path
import re
import subprocess


def extract(source, kind, name):
    match = re.search(rf"^{kind}\n{name}\(.*?^\}}", source, re.M | re.S)
    if not match:
        raise ValueError(f"Missing production function: {name}")
    return match[0]


def build(template, hal, output, name, mutation=None):
    prelude, checks = template.split("// PRODUCTION BODIES")
    body = extract(hal, "int", "mwx_init_hw")
    if mutation:
        old, new = mutation
        if body.count(old) != 1:
            raise ValueError("mutation anchor changed: " + old)
        body = body.replace(old, new)
    source = output / f"{name}.cpp"
    source.write_text("\n".join((prelude, body, checks)))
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
    template = Path(__file__).with_name("init-sequence-checks.cpp").read_text()
    output = args.output.absolute()
    output.mkdir()
    ok = subprocess.run([str(build(template, hal, output, "init-sequence"))]).returncode == 0
    # Mutation controls: each must make the harness fail.
    controls = (
        ("drop-generic-sniffer", ("rv = mt7921_mcu_set_sniffer(sc, 0);", "rv = 0;")),
        ("ignore-channel-domain-failure", ("rv = mt7921_mcu_set_channel_domain(sc);\n\tif (rv) {", "rv = mt7921_mcu_set_channel_domain(sc);\n\tif (0) {")),
    )
    for name, mutation in controls:
        executable = build(template, hal, output, name, mutation)
        detected = subprocess.run([str(executable)], stdout=subprocess.DEVNULL).returncode != 0
        print(("DETECTED " if detected else "MISSED ") + name)
        ok &= detected
    raise SystemExit(0 if ok else 1)


if __name__ == "__main__":
    main()
