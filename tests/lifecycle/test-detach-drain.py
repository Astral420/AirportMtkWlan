"""Run the HAL detach and task queue bodies with simulated workloop timing."""

import argparse
import hashlib
import json
from pathlib import Path
import re
import runpy
import subprocess
import sys


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--expect-current-gaps", action="store_true",
                        help="Require exact known ownership failures on the current baseline")
    args = parser.parse_args()
    source = args.source.resolve()
    test_dir = Path(__file__).resolve().parent
    inputs = [
        source / "mtk80211/openbsd/sys/_task.cpp",
        source / "SimpleMtkWlan/hal_mwx/MtkMwx.cpp",
        test_dir / "test-queue.py",
        test_dir / "detach-drain.cpp",
    ]
    queue, hal, _, harness = (path.read_text() for path in inputs)
    detach = re.search(r"^void\nMtkMwx::detach\(IOPCIDevice \*device\)\n\{.*?^\}", hal, re.M | re.S)
    if not detach:
        raise ValueError("Missing production HAL detach body")
    stubs = runpy.run_path(str(inputs[2]))["stubs"]
    sleep = "void IOSleep(unsigned ms){std::this_thread::sleep_for(std::chrono::milliseconds(ms));}"
    if stubs.count(sleep) != 1:
        raise ValueError("Queue fixture sleep anchor changed")
    stubs = stubs.replace(sleep, "void IOSleep(unsigned ms);")
    queue = re.sub(r"^#include[^\n]*\n", "", queue, flags=re.M)
    before, after = harness.split("// PRODUCTION DETACH")
    source_code = "\n".join((stubs, queue, before,
                             "#define taskq_destroy observeQueueRelease", detach[0],
                             "#undef taskq_destroy", after))

    output = args.output.absolute()
    output.mkdir()
    cpp = output / "detach-drain.cpp"
    cpp.write_text(source_code)
    executable = output / "detach-drain"
    compile_argv = ["clang++", "-std=c++14", "-pthread", "-save-temps=obj", "-g",
                    "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                    str(cpp), "-o", str(executable)]
    with (output / "compile.log").open("x") as log:
        result = subprocess.run(compile_argv, stdout=log, stderr=subprocess.STDOUT)
    manifest = {
        "inputs": {str(path): hashlib.sha256(path.read_bytes()).hexdigest() for path in inputs},
        "compile": compile_argv,
        "compile_exit": result.returncode,
        "status": "ERROR",
    }
    if result.returncode == 0:
        argv = [str(executable)]
        if args.expect_current_gaps:
            argv.append("--expect-current-gaps")
        run = subprocess.run(argv, capture_output=True, text=True, timeout=30)
        (output / "run.log").write_text(run.stdout + run.stderr)
        print(run.stdout + run.stderr, end="")
        manifest.update(run=argv, exit=run.returncode)
        if run.returncode == 0:
            manifest["status"] = "BASELINE CONFIRMED" if args.expect_current_gaps else "PASS"
        elif run.returncode == 1:
            manifest["status"] = "FAIL"
    else:
        print((output / "compile.log").read_text(), end="", file=sys.stderr)
    (output / "results.json").write_text(json.dumps(manifest, indent=2) + "\n")
    return int(manifest["status"] not in ("BASELINE CONFIRMED", "PASS"))


if __name__ == "__main__":
    sys.exit(main())
