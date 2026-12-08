# Log and capture ignore rules — 2026-12-04

Updated the root `.gitignore` with rules limited to raw output from the existing 0029 recorder and timestamped archive bundles for those runs. The recorder documents this directory form: `docs/findings/mt7902-0029-nohome0-<UTC>.<random>/`.

## Rules added

- `/docs/findings/mt7902-0029-nohome0-????????T??????Z.??????/` ignores a recorder output directory and all its raw snapshots, logs, and metadata. The fixed timestamp/random-token shape keeps unrelated `docs/findings` entries visible.
- The same timestamped basename with `.zip`, `.tar`, `.tar.gz`, or `.tgz` ignores a compressed bundle of a recorder run. The repository already has broad `*.zip` and `*.tar.gz` rules; these added scoped rules document the capture-bundle intent and cover `.tar` and `.tgz` too.

No rule was added for `docs/findings` as a whole, for general `.log`/`.plist` files, or for test, patch, script, or report paths.

## Checks

`git check-ignore -v` matched real files beneath all three current recorder directories:

- `docs/findings/mt7902-0029-nohome0-20261202T175427Z.mUzERx/`
- `docs/findings/mt7902-0029-nohome0-20261202T175624Z.R51pMH/`
- `docs/findings/mt7902-0029-nohome0-20261202T180735Z.C4QOij/`

Pattern-only queries for timestamped `.zip`, `.tar`, `.tar.gz`, and `.tgz` bundle names matched their respective rules; these were not existing files and no sample artifacts were created. No matching capture archive was present in the inventory. Existing raw capture files remain on disk and are now reported as ignored.

`git check-ignore -v` produced no match for the existing comprehensive audit report, a port-regression log and mutation script, the migration audit report, the 0030 patch, MT7902 test sources, or the capture script. They remain visible to Git. This includes concurrent backlog test sources under `tests/mt7902`; no broad findings or tests rule was introduced.

The tracked-file query found no raw hardware capture directory or captured log bundle in the index. Tracked `tools/mt7902-capture-0027.py`, `-0028.py`, and `-0029.py` remain tracked. The general `*.zip` and `*.tar.gz` rules predate this change and also apply to other archives, including the 0030 delivery ZIP.

No files were removed, moved, or staged. The pre-existing `.gitignore` blank-line change was preserved.
