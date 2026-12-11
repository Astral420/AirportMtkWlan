"""Check the link-down publication boundary on host fixtures (P2b-0).

Compiles the production AirportItlwmEthernetInterface::setLinkState and
AirportItlwm::setLinkStateGated against an SDK-semantics ifnet_set_flags
fixture, in both AIRPORT_WCL and plain variants. Run it against a checkout
that predates the correction to confirm the fixture detects the defect.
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


def build(source, here, output, variant, defines):
    airport = (source / "AirportMtkWlan/AirportItlwmV2.cpp").read_text()
    iface = (source / "AirportMtkWlan/AirportItlwmEthernetInterface.cpp").read_text()
    code = output / f"{variant}.cpp"
    code.write_text("\n".join((
        (here / "link-publication-host.hpp").read_text(),
        extract(r"^bool AirportItlwmEthernetInterface::\nsetLinkState\(IO80211LinkState state\)\n\{.*?^\}", iface),
        extract(r"^IOReturn AirportItlwm::\nsetLinkStateGated\(.*?^\}", airport),
        (here / "link-publication-checks.cpp").read_text(),
    )))
    binary = output / variant
    command = ["clang++", "-std=c++14", "-g", "-fsanitize=address,undefined",
               "-fno-sanitize-recover=all", *defines, str(code), "-o", str(binary)]
    subprocess.run(command, check=True)
    result = subprocess.run([str(binary)], capture_output=True, text=True, timeout=30)
    print(f"[{variant}] {result.stdout.strip()}")
    return result.returncode


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    here = Path(__file__).resolve().parent
    output = args.output.resolve()
    output.mkdir(parents=True)
    status = 0
    for variant, defines in (("wcl", ["-DAIRPORT_WCL=1"]), ("plain", [])):
        status |= build(args.source.resolve(), here, output, variant, defines)
    return status


if __name__ == "__main__":
    raise SystemExit(main())
