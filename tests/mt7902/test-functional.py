"""Host functional tests, extracting unmodified driver function bodies.

Run: python3 tests/mt7902/test-functional.py
Use --source-root PATH for a cleaned future checkout, or --source-ref d23a3a2
for a read-only Git baseline. --suite and --case select a regression. Baseline
comparisons with ordinary valid inputs (no sanitizer/crash reproduction):
  --source-ref d23a3a2 --suite driver --case channel-initial
  --source-ref d23a3a2 --suite driver --case darwin-errors
  --source-ref d23a3a2 --suite scan --case initial
  --source-ref d23a3a2 --suite power --case batches

All generated code, executables, logs and input hashes go to a fresh system
temporary directory, or an explicit --output-dir. No hardware is accessed.
Diagnostic helpers are included when present, using their actual disabled-mode
paths. Their absence is supported; functional bodies are never rewritten.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile


def function(source, name, optional=False):
    match = re.search(r"(?m)^([^\n;{}]+)\n" + name + r"\(", source)
    if match is None:
        if optional:
            return ""
        raise ValueError(f"Missing production function: {name}")
    end = source.index("\n}", match.end()) + 2
    return source[match.start():end]


def structure(header, name):
    return re.search(r"(?ms)^struct " + name + r" \{.*?^} __packed;", header)[0]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source-root", type=Path, default=Path(__file__).resolve().parents[2])
    parser.add_argument("--source-ref")
    parser.add_argument("--output-dir", type=Path)
    parser.add_argument("--suite", choices=("driver", "scan", "power"))
    parser.add_argument("--case", default="all")
    args = parser.parse_args()
    root = args.source_root.resolve()
    output = args.output_dir or Path(tempfile.mkdtemp(prefix="mt7902-functional-"))
    output.mkdir(parents=True, exist_ok=True)

    def read(path):
        if args.source_ref:
            return subprocess.check_output(["git", "show", f"{args.source_ref}:{path}"], cwd=root).decode()
        return (root / path).read_text()

    source = read("SimpleMtkWlan/hal_mwx/MtkMwx.cpp")
    header = read("SimpleMtkWlan/hal_mwx/if_mwxreg.h")
    frequency = read("mtk80211/openbsd/net80211/ieee80211.c")
    cases = {
        "driver": (["mt76_connac_bss_basic_tlv"], [
            "mwx_mcu_send_wait", "mt7921_mcu_set_chan_info", "mt7921_mcu_uni_add_dev", "mwx_init_hw"]),
        "scan": (["mt76_connac_mcu_scan_ssid", "mt76_connac_mcu_scan_channel", "mt76_connac_hw_scan_req"], [
            "mwx_mcu_send_wait", "mt7921_mcu_hw_scan", "mwx_scan", "mwx_newstate", "mwx_newstate_task"]),
        "power": (["mt76_connac_sku_tlv", "mt76_connac_tx_power_limit_tlv"], [
            "mwx_mcu_alloc_msg", "mwx_mcu_set_len", "mt7921_mcu_build_sku",
            "mt7921_mcu_rate_txpower_band", "mt7921_mcu_set_rate_txpower"]),
    }
    records = {"source_root": str(root), "source_ref": args.source_ref,
               "source_sha256": hashlib.sha256(source.encode()).hexdigest(),
               "header_sha256": hashlib.sha256(header.encode()).hexdigest(), "runs": []}
    failed = False
    print(f"Artifacts: {output}", flush=True)
    for suite, (structs, names) in cases.items():
        if args.suite and args.suite != suite:
            continue
        helpers = []
        if suite in ("driver", "scan"):
            for helper in ("mwx_mcu_diag_mmio_only", "mwx_mcu_diag_probe", "mwx_mcu_diag_send_wait"):
                found = function(source, helper, optional=True)
                if found:
                    helpers.append(found)
        # The driver suite also exercises real default-off RX-path gating.
        rx_path = function(source, "mwx_mt7902_start_rx_path", optional=True) if suite == "driver" else ""
        parts = [structure(header, name) for name in structs]
        if suite == "scan":
            wcl = read("AirportMtkWlan/WCL/WCL.hpp")
            parts.append("namespace AirportWCL {\n" + "\n".join(
                re.search(r"(?ms)^inline bool " + name + r"\(.*?^}", wcl)[0]
                for name in ("scanUsesProbes", "scanChannelSelected")) + "\n}")
        declarations = []
        bodies = [function(source, name) for name in names]
        for body in bodies + helpers + ([rx_path] if rx_path else []):
            signature = body[:body.index("\n{")]
            signature = signature.replace("mwx_diag24_channel *observed", "mwx_diag24_channel *observed = nullptr")
            signature = signature.replace("uint32_t diag_generation)", "uint32_t diag_generation = 0)")
            signature = signature.replace("bool activation)", "bool activation = false)")
            signature = signature.replace("uint32_t bss_setup)", "uint32_t bss_setup = 0)")
            declarations.append(signature + ";")
        parts.extend(declarations)
        parts.extend(helpers)
        if rx_path:
            parts.append(rx_path)
        if suite in ("driver", "scan"):
            parts.append(function(frequency, "ieee80211_mhz2ieee"))
        parts.extend(bodies)
        template = Path(__file__).with_name(f"functional-{suite}.cpp").read_text()
        cpp = output / f"{suite}.cpp"
        cpp.write_text(template.replace("// PRODUCTION_FUNCTIONS", "\n\n".join(parts)))
        for mode in (["wcl", "standalone"] if suite == "scan" else ["host"]):
            binary = output / f"{suite}-{mode}"
            command = [os.environ.get("CXX", "clang++"), "-std=c++14", "-O1", "-g",
                       "-I", str(Path(__file__).resolve().parent),
                       "-Wno-macro-redefined", "-fsanitize=address,undefined",
                       "-fno-sanitize-recover=all"]
            if mode == "wcl":
                command.append("-DAIRPORT_WCL")
            command += [str(cpp), "-o", str(binary)]
            print("+ " + shlex.join(command), flush=True)
            result = subprocess.run(command, capture_output=True, text=True)
            (output / f"{suite}-{mode}-compile.log").write_text(result.stdout + result.stderr)
            record = {"suite": suite, "mode": mode, "compile": command, "compile_exit": result.returncode}
            records["runs"].append(record)
            if result.returncode:
                print(result.stderr)
                failed = True
                continue
            run = [str(binary), args.case]
            print("+ " + shlex.join(run), flush=True)
            result = subprocess.run(run, capture_output=True, text=True)
            (output / f"{suite}-{mode}-result.log").write_text(result.stdout + result.stderr)
            print(result.stdout + result.stderr, end="", flush=True)
            record.update(run=run, exit=result.returncode)
            failed |= result.returncode != 0
    (output / "inputs.json").write_text(json.dumps(records, indent=2) + "\n")
    return int(failed)


if __name__ == "__main__":
    raise SystemExit(main())
