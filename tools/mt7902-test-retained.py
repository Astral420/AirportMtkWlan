#!/usr/bin/env python3
"""Run audited host tests on a retained copy of a port or experiment source tree."""

import argparse
import ast
import json
from pathlib import Path
import shutil
import subprocess
import sys

sys.dont_write_bytecode = True
from mt7902_retained import fresh_output, hashes, record_command, retained_environment, source_receipt, write_json


SOURCE_DIRS = ("AirportMtkWlan", "SimpleMtkWlan", "include", "mtk80211")
UPSTREAM_TESTS = (
    "throughput/test_dma_allocation.py", "throughput/test-rx-raw-ring.py",
    "throughput/test-recovery-phase1.py", "throughput/test-perf-fixes.py",
    "throughput/test_tx_wtbl_ba.py", "throughput/test_amsdu_sublen.py",
    "throughput/test_amsdu_chain.py", "throughput/test_amsdu_tid_identity.py",
    "throughput/test_amsdu_timeout.py",
    "lifecycle/test-basics.py", "lifecycle/test-detach.py", "lifecycle/test-queue.py",
    "lifecycle/test-power-cycle.py", "tx-free/test-free.py", "tx-free/test-node.py",
    "tx-free/test-unwind.py", "rx-input/test-input.py", "tx-output/test-output-config.py",
    "association/bss-context-test.py", "association/peer-test.py", "association/reassoc-rsn-test.py",
    "awdl/test-sequoia-awdl-guard.py", "awdl/test-mcu-timeout.py", "awdl/test-peer-wcid.py",
    "awdl/test-awdl-rate.py", "awdl/test-configuration.py", "awdl/test-transport.py",
    "awdl/test-window-events.py", "awdl/test-peer-selection.py",
)
UPSTREAM_FIXTURES = ("awdl/mcu-timeout.cpp", "awdl/window-events.cpp")
EXPERIMENT_TESTS = (
    "mt7902/test-port-regressions.py", "mt7902/test-backlog-contracts.py",
    "mt7902/test-security-host.py", "mt7902/test-beacon-lifecycle.py",
    "mt7902/test-enable-safety.py", "mt7902/test-scan-request-lifecycle.py",
)
EXPERIMENT_FIXTURES = (
    "mt7902/test-functional.py", "mt7902/test-beacon-lqm.py", "mt7902/functional-host.hpp",
    "mt7902/functional-driver.cpp", "mt7902/functional-power.cpp", "mt7902/functional-scan.cpp",
    "mt7902/fixtures/0011-mcu-add-dev.cpp",
)
FIXED_TEMP_TESTS = {
    "association/reassoc-rsn-test.py": "test-reassoc-rsn",
    "awdl/test-peer-selection.py": "test-peer-selection",
}
PROCESS_ADAPTER = '''
import json
import os
from pathlib import Path
import subprocess
import tempfile

class RetainedDirectory:
    def __init__(self, *args, **kwargs):
        self.name = tempfile.mkdtemp(*args, **kwargs)

    def __enter__(self):
        return self.name

    def __exit__(self, *_):
        return False

original_run = subprocess.run

def run(argv, *args, **kwargs):
    argv = list(argv)
    if argv[0] in ("clang", "clang++"):
        argv.insert(1, "-save-temps=obj")
    receipt = {"argv": argv, "cwd": str(kwargs.get("cwd", Path.cwd()))}
    try:
        result = original_run(argv, *args, **kwargs)
        receipt["exit"] = result.returncode
        return result
    except subprocess.CalledProcessError as error:
        receipt["exit"] = error.returncode
        raise
    except (subprocess.TimeoutExpired, OSError) as error:
        receipt["error"] = str(error)
        raise
    finally:
        with Path(os.environ["MTK_RETAINED_COMMANDS"]).open("a") as log:
            log.write(json.dumps(receipt, default=os.fspath) + "\\n")

subprocess.run = run
'''


def adapt_test(name, original, snapshot_head):
    script = original.replace("tempfile.TemporaryDirectory(", "_mtk_retained.RetainedDirectory(")
    if name in FIXED_TEMP_TESTS:
        prefix = FIXED_TEMP_TESTS[name]
        script = script.replace(f'Path("/tmp/{prefix}', f'Path("build/{prefix}')
        script = script.replace("    src.unlink(missing_ok=True)\n    exe.unlink(missing_ok=True)", "    pass")
    if snapshot_head and name == "mt7902/test-port-regressions.py":
        original_head = ('(root_head := subprocess.check_output(["git", "rev-parse", "HEAD"], '
                         'cwd=root).decode().strip())')
        if script.count(original_head) != 1:
            raise ValueError("Experiment identity anchor changed")
        script = script.replace(original_head, f"root_head = {snapshot_head!r}")
    for node in ast.walk(ast.parse(script)):
        if isinstance(node, ast.Attribute) and node.attr in {"unlink", "remove", "rmtree", "rmdir", "TemporaryDirectory"}:
            raise ValueError(f"Unaudited cleanup call in {name}:{node.lineno}")
        if isinstance(node, ast.Constant) and isinstance(node.value, str) and node.value.startswith("/tmp/"):
            raise ValueError(f"Unaudited fixed temporary path in {name}:{node.lineno}")
    return "import _mtk_retained\n" + script


def snapshot_receipt(source, output, baseline):
    if (source / ".git").exists():
        return source_receipt(source, output), None
    if baseline != "experiment":
        raise ValueError("The upstream baseline must be a Git checkout")
    archive = source.parent
    receipt = json.loads((archive / "verification.json").read_text())
    for name in ("git-status.txt", "refs.txt", "working.diff", "verification.json"):
        shutil.copyfile(archive / name, output / name)
    return {"head": receipt["head"], "path": str(source)}, receipt["head"]


def run_tests(args):
    source = args.source.resolve(strict=True)
    output = fresh_output(source, args.output, (*SOURCE_DIRS, ".git", "tools", "tests"))
    manifest = {"baseline": args.baseline, "tests": [], "status": "ERROR"}
    try:
        env = retained_environment(output)
        env.update(PYTHONPATH=str(output), PYTHONOPTIMIZE="", CXX="clang++",
                   MTK_RETAINED_COMMANDS=str(output / "child-commands.jsonl"))
        env.pop("MTK_TEST_BUILD_DIR", None)
        manifest["source"], snapshot_head = snapshot_receipt(source, output, args.baseline)
        workspace = output / "workspace"
        workspace.mkdir()
        (workspace / "build").mkdir()
        (workspace / "docs" / "findings").mkdir(parents=True)
        if not snapshot_head:
            env["GIT_DIR"] = subprocess.check_output(
                ["git", "-C", str(source), "rev-parse", "--absolute-git-dir"], text=True,
            ).strip()
            env["GIT_WORK_TREE"] = str(workspace)
        for directory in SOURCE_DIRS:
            shutil.copytree(source / directory, workspace / directory)
        tests, fixtures = (
            (EXPERIMENT_TESTS, EXPERIMENT_FIXTURES) if args.baseline == "experiment"
            else (UPSTREAM_TESTS, UPSTREAM_FIXTURES)
        )
        helper = output / "_mtk_retained.py"
        helper.write_text(PROCESS_ADAPTER)
        paths = [workspace / directory for directory in SOURCE_DIRS]
        inputs = [path for directory in paths for path in directory.rglob("*") if path.is_file()]
        manifest["inputs"] = hashes(workspace, inputs)
        manifest["test_inputs"] = hashes(source, [source / "tests" / name for name in (*tests, *fixtures)])
        for name in (*tests, *fixtures):
            original = source / "tests" / name
            destination = workspace / "tests" / name
            destination.parent.mkdir(parents=True, exist_ok=True)
            if original.suffix == ".py":
                destination.write_text(adapt_test(name, original.read_text(), snapshot_head))
            else:
                shutil.copyfile(original, destination)
        manifest["adapted_test_inputs"] = hashes(workspace, (workspace / "tests").rglob("*"))
        for label, argv in (
            ("compiler", ["clang++", "--version"]),
            ("sdk", ["xcrun", "--sdk", "macosx", "--show-sdk-path"]),
        ):
            record = record_command(argv, output, label, env=env, cwd=workspace)
            if record["exit"]:
                raise ValueError(f"{label} unavailable; see {output / record['log']}")
        for name in tests:
            command = [sys.executable, str(workspace / "tests" / name)]
            record = record_command(command, output, name.replace("/", "-"), env=env, cwd=workspace)
            status = "ERROR" if record["exit"] else "PASS"
            manifest["tests"].append({"name": name, "status": status, **record})
            print(f"{status} {name}", flush=True)
        if all(test["status"] == "PASS" for test in manifest["tests"]):
            manifest["status"] = "PASS"
    except (OSError, SyntaxError, ValueError, KeyError, subprocess.SubprocessError) as error:
        manifest["error"] = str(error)
        raise
    finally:
        write_json(output / "manifest.json", manifest)
    print(f"Retained output: {output}")
    return int(manifest["status"] != "PASS")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--baseline", choices=("upstream", "experiment"), required=True)
    try:
        return run_tests(parser.parse_args())
    except (OSError, SyntaxError, ValueError, KeyError, subprocess.SubprocessError) as error:
        parser.exit(1, f"ERROR: {error}\n")


if __name__ == "__main__":
    sys.exit(main())
