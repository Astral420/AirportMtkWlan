"""Shared file and source receipts for the retained MT7902 runners."""

import hashlib
import json
import os
from pathlib import Path
import subprocess


def sha256(path):
    with path.open("rb") as file:
        if hasattr(hashlib, "file_digest"):
            return hashlib.file_digest(file, "sha256").hexdigest()
        digest = hashlib.sha256()
        for chunk in iter(lambda: file.read(65536), b""):
            digest.update(chunk)
        return digest.hexdigest()


def hashes(root, paths):
    return {str(path.relative_to(root)): sha256(path) for path in sorted(paths) if path.is_file()}


def write_json(path, value):
    with path.open("x") as file:
        json.dump(value, file, indent=2, sort_keys=True)
        file.write("\n")


def git(source, *args):
    return subprocess.check_output(["git", "--no-optional-locks", "-C", str(source), *args])


def source_receipt(source, output):
    for name, args in {
        "working.diff": ("diff", "--binary", "HEAD", "--"),
        "untracked.paths": ("ls-files", "--others", "--exclude-standard", "-z"),
    }.items():
        with (output / name).open("xb") as file:
            file.write(git(source, *args))
    return {"head": git(source, "rev-parse", "HEAD").decode().strip(), "path": str(source)}


def fresh_output(source, path, protected_dirs):
    # Resolve the parent, but retain the final component so mkdir rejects symlinks too.
    output = path.parent.resolve(strict=True) / path.name
    for directory in protected_dirs:
        if output.is_relative_to(source / directory):
            raise ValueError(f"Output must be outside {source / directory}")
    output.mkdir()
    return output


def retained_environment(output):
    scratch = output / "tmp"
    scratch.mkdir()
    return {
        **os.environ,
        "TMPDIR": str(scratch),
        "PYTHONDONTWRITEBYTECODE": "1",
        "GIT_OPTIONAL_LOCKS": "0",
    }


def record_command(argv, output, label, *, env, cwd):
    log = Path(output) / (label + ".log")
    with log.open("xb") as file:
        result = subprocess.run(argv, env=env, cwd=cwd, stdout=file, stderr=subprocess.STDOUT)
    return {"argv": argv, "cwd": str(cwd), "exit": result.returncode, "log": log.name}
