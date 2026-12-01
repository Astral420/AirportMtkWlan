#!/bin/sh
set -eu

if ! command -v python3 >/dev/null 2>&1; then
    printf '%s\n' 'Install requires Python 3 on macOS.' >&2
    exit 1
fi

script_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P)
exec python3 -IB -c '
import argparse
import ctypes
import errno
import fcntl
import hashlib
import os
from pathlib import Path
import plistlib
import re
import shutil
import signal
import stat
import struct
import subprocess
import sys
import tempfile
import time
import uuid

BUNDLE = "AirportMtkWlan.kext"
EXECUTABLE = "AirportMtkWlan"
IDENTIFIER = "com.flxxxxddd.AirportMtkWlan"
EFI_TYPES = {"EFI", "C12A7328-F81F-11D2-BA4B-00A0C93EC93B"}
DISK_ID = re.compile(r"disk[0-9]+s[0-9]+")
OC_BOOT_PATH = "4D1FDA02-38C7-4A6A-9CC6-4BCCA8B30102:boot-path"
EFI_GLOBAL = "8BE4DF61-93CA-11D2-AA0D-00E098032B8C:"
OPENCORE_LOADER = r"\efi\oc\opencore.efi"
OPENCORE_BOOTER = r"\efi\boot\bootx64.efi"
BOOT_GUIDANCE = "Specify the intended EFI partition as diskNsM, or supply its mounted path."


def disk_info(volume):
    return plistlib.loads(subprocess.check_output(
        ["/usr/sbin/diskutil", "info", "-plist", str(volume)]
    ))


def read_nvram(name):
    result = subprocess.run(["/usr/sbin/nvram", "-x", name], capture_output=True)
    if result.returncode != 0:
        return None
    return plistlib.loads(result.stdout).get(name)


def opencore_boot_partition():
    # OpenCore publishes this variable with boot-service and runtime access only.
    value = read_nvram(OC_BOOT_PATH)
    if value is None:
        return None
    path = value.rstrip(b"\0").decode("ascii") if isinstance(value, bytes) else value
    node = re.search(r"(?:^|/)HD\([0-9]+,GPT,([0-9A-Fa-f-]{36}),"
                     r"(?:0x[0-9a-f]+|[0-9]+),(?:0x[0-9a-f]+|[0-9]+)\)/([^/,]+)$", path, re.I)
    if not node or path.upper().count("HD(") != 1 or ")," in path:
        raise ValueError("The OpenCore boot path does not identify one GPT partition")
    loader = node[2].lower()
    if not loader.startswith("\\"):
        loader = "\\" + loader
    if loader not in {OPENCORE_LOADER, OPENCORE_BOOTER}:
        raise ValueError("The OpenCore boot path does not name a supported OpenCore loader")
    return uuid.UUID(node[1])


def firmware_boot_partition():
    current = read_nvram(EFI_GLOBAL + "BootCurrent")
    namespace = EFI_GLOBAL
    if current is None:
        current = read_nvram("BootCurrent")
        namespace = ""
    if not isinstance(current, bytes) or len(current) != 2:
        return None
    number = int.from_bytes(current, "little")
    option = read_nvram(namespace + f"Boot{number:04X}")
    if not isinstance(option, bytes) or len(option) < 8:
        return None

    # EFI_LOAD_OPTION has a UTF-16 description before its device path list.
    for offset in range(6, len(option) - 1, 2):
        if option[offset:offset + 2] == b"\0\0":
            break
    else:
        return None
    start = offset + 2
    end = start + int.from_bytes(option[4:6], "little")
    if end > len(option):
        return None

    partition = None
    loader = None
    while start + 4 <= end:
        kind, subtype, size = struct.unpack_from("<BBH", option, start)
        if size < 4 or start + size > end:
            return None
        data = option[start + 4:start + size]
        start += size
        if kind == 0x7F:
            if (subtype == 0xFF and size == 4 and start == end
                    and loader == OPENCORE_LOADER):
                return partition
            return None  # A multi-instance path or a generic EFI booter is inconclusive.
        if (kind, subtype) == (4, 1):
            if partition is not None or len(data) != 38 or data[-2:] != b"\x02\x02":
                return None
            partition = uuid.UUID(bytes_le=data[20:36])
        elif (kind, subtype) == (4, 4):
            if partition is None or loader is not None or not data.endswith(b"\0\0"):
                return None
            loader = data[:-2].decode("utf-16-le").lower()
        elif partition is not None:
            return None
    return None


def boot_disk():
    try:
        opencore = opencore_boot_partition()
        firmware = firmware_boot_partition()
    except (ValueError, TypeError) as error:
        raise ValueError(f"Could not read the current OpenCore boot path. {BOOT_GUIDANCE}\n{error}") from error
    if opencore and firmware and opencore != firmware:
        raise ValueError(f"Current OpenCore and firmware boot paths disagree. {BOOT_GUIDANCE}")
    boot_partition = opencore or firmware
    if not boot_partition or boot_partition.int == 0:
        raise ValueError(f"Current boot metadata does not identify the OpenCore EFI. {BOOT_GUIDANCE}")

    disks = plistlib.loads(subprocess.check_output(["/usr/sbin/diskutil", "list", "-plist"]))
    matches = [part for disk in disks["AllDisksAndPartitions"]
               for part in disk.get("Partitions", [])
               if str(part.get("DiskUUID", "")).lower() == str(boot_partition)]
    if len(matches) != 1 or str(matches[0].get("Content", "")).upper() not in EFI_TYPES:
        raise ValueError(f"Boot partition {boot_partition} did not match a unique EFI. {BOOT_GUIDANCE}")
    return matches[0]["DeviceIdentifier"], boot_partition


def partition_identity(info, disk):
    if (info.get("DeviceIdentifier") != disk
            or info.get("PartitionMapPartition") is not True
            or str(info.get("Content", "")).upper() not in EFI_TYPES):
        raise ValueError(f"Expected an EFI System Partition: {disk}")
    identity = uuid.UUID(info.get("DiskUUID", ""))
    if identity.int == 0:
        raise ValueError(f"Partition UUID is unavailable: {disk}")
    return identity


def mount_partition(disk, expected_uuid=None):
    if not DISK_ID.fullmatch(disk):
        raise ValueError(f"Expected a disk partition identifier such as disk0s1: {disk}")
    info = disk_info(f"/dev/{disk}")
    identity = partition_identity(info, disk)
    if expected_uuid is not None and identity != expected_uuid:
        raise ValueError(f"The selected boot partition changed: {disk}")
    volume = info.get("MountPoint")
    if not volume:
        result = subprocess.run(["/usr/sbin/diskutil", "mount", f"/dev/{disk}"],
                                capture_output=True, text=True)
        info = disk_info(f"/dev/{disk}")
        if partition_identity(info, disk) != identity:
            raise ValueError(f"Partition identity changed while mounting {disk}")
        volume = info.get("MountPoint")
        if not volume:
            detail = (result.stderr or result.stdout).strip()
            raise ValueError(f"Could not mount {disk}. If administrator permission is required, "
                             f"run sudo /usr/sbin/diskutil mount /dev/{disk} and rerun the installer.\n{detail}")
    volume = Path(volume)
    if not volume.is_absolute():
        raise ValueError(f"Invalid mount point for {disk}: {volume}")
    return volume, (disk, identity)


def directory(path, device=None):
    data = path.lstat()
    if not stat.S_ISDIR(data.st_mode) or (device is not None and data.st_dev != device):
        raise ValueError(f"Expected a real directory on the selected volume: {path}")
    return data.st_dev, data.st_ino


def open_regular(path):
    fd = os.open(path, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK)
    handle = os.fdopen(fd, "rb")
    if not stat.S_ISREG(os.fstat(fd).st_mode):
        handle.close()
        raise ValueError(f"Expected a regular file: {path}")
    return handle


def validate_volume(volume, partition=None):
    device, _ = directory(volume)
    if volume.resolve(strict=True) != volume:
        raise ValueError(f"Use the actual EFI mount path: {volume}")
    info = disk_info(volume)
    if (info.get("MountPoint") != str(volume)
            or str(info.get("Content", "")).upper() not in EFI_TYPES
            or info.get("WritableVolume") is not True):
        raise ValueError(f"Expected the root of a mounted, writable EFI System Partition: {volume}")
    if partition is not None and partition_identity(info, partition[0]) != partition[1]:
        raise ValueError(f"The mount path no longer refers to the selected partition: {volume}")
    return device


def bundle_manifest(bundle):
    device, _ = directory(bundle)

    def walk(folder):
        for child in sorted(folder.iterdir()):
            relative = child.relative_to(bundle)
            details = child.lstat()
            if details.st_dev != device:
                raise ValueError(f"Bundle crosses a filesystem boundary: {child}")
            if stat.S_ISDIR(details.st_mode):
                yield relative, None
                yield from walk(child)
            elif stat.S_ISREG(details.st_mode):
                digest = hashlib.sha256()
                with open_regular(child) as handle:
                    for block in iter(lambda: handle.read(1024 * 1024), b""):
                        digest.update(block)
                yield relative, digest.hexdigest()
            else:
                raise ValueError(f"Unsupported bundle entry: {child}")

    files = dict(walk(bundle))
    for relative in ("Contents/Info.plist", "Contents/MacOS/AirportMtkWlan"):
        if not files.get(Path(relative)):
            raise ValueError(f"Missing bundle file: {bundle / relative}")
    with open_regular(bundle / "Contents/Info.plist") as handle:
        info = plistlib.load(handle)
    if (info.get("CFBundleIdentifier") != IDENTIFIER
            or info.get("CFBundleExecutable") != EXECUTABLE
            or info.get("CFBundlePackageType") != "KEXT"):
        raise ValueError(f"Unexpected kext identity: {bundle}")
    return files


def copy_bundle(source, stage, manifest):
    for relative, digest in manifest.items():
        destination = stage / relative
        if digest is None:
            destination.mkdir()
            continue
        with open_regular(source / relative) as original:
            mode = stat.S_IMODE(os.fstat(original.fileno()).st_mode)
            fd = os.open(destination, os.O_WRONLY | os.O_CREAT | os.O_EXCL, mode)
            with os.fdopen(fd, "wb") as copied:
                shutil.copyfileobj(original, copied)
                copied.flush()
                os.fsync(copied.fileno())


def rename_bundle(folder, fd, source, destination):
    target = folder / destination
    if os.path.lexists(target):
        raise FileExistsError(f"Rename destination already exists: {target}")

    # Darwin can enforce no replacement on filesystems with RENAME_EXCL.
    # FSKit FAT mounts can return ENOTSUP, so fall back under the installer lock.
    rename = ctypes.CDLL(None, use_errno=True).renameatx_np
    rename.argtypes = (ctypes.c_int, ctypes.c_char_p, ctypes.c_int,
                       ctypes.c_char_p, ctypes.c_uint)
    rename.restype = ctypes.c_int
    rename_excl = 0x00000004
    if rename(fd, os.fsencode(source), fd, os.fsencode(destination), rename_excl) == 0:
        return
    code = ctypes.get_errno()
    if code != errno.ENOTSUP:
        raise OSError(code, os.strerror(code), str(target))
    if os.path.lexists(target):
        raise FileExistsError(f"Rename destination already exists: {target}")
    os.rename(source, destination, src_dir_fd=fd, dst_dir_fd=fd)


def install(source, volume, partition=None):
    if source.name != BUNDLE:
        raise ValueError(f"Source bundle must be named {BUNDLE}")
    directory(source)
    source = source.resolve(strict=True)
    device = validate_volume(volume, partition)
    efi = volume / "EFI"
    oc = efi / "OC"
    folder = oc / "Kexts"
    for path in (efi, oc):
        directory(path, device)
    folder_identity = directory(folder, device)
    current = folder / BUNDLE
    directory(current, device)
    if source == current.resolve(strict=True):
        raise ValueError("Source and installed kext resolve to the same bundle")
    with open_regular(oc / "OpenCore.efi"):
        pass

    with open_regular(oc / "config.plist") as config:
        # Use the existing OpenCore config as the advisory lock for each volume.
        fcntl.flock(config, fcntl.LOCK_EX | fcntl.LOCK_NB)
        entries = plistlib.load(config).get("Kernel", {}).get("Add", [])
        if not any(isinstance(item, dict) and item.get("BundlePath") == BUNDLE
                   for item in entries):
            raise ValueError(f"{BUNDLE} is missing from Kernel/Add in {oc}/config.plist")
        old_manifest = bundle_manifest(current)
        new_manifest = bundle_manifest(source)
        stage = Path(tempfile.mkdtemp(prefix=".AirportMtkWlan-stage-", dir=folder))
        token = stage.name.rsplit("-", 1)[-1]
        timestamp = time.strftime("%Y%m%dT%H%M%SZ", time.gmtime())
        backup = folder / f"{BUNDLE}.{timestamp}-{token}.bak"
        try:
            copy_bundle(source, stage, new_manifest)
            if bundle_manifest(stage) != new_manifest:
                raise ValueError("Staged bundle differs from the source")
            if bundle_manifest(current) != old_manifest:
                raise ValueError("Installed bundle changed during staging")
            fd = os.open(folder, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
            try:
                opened = os.fstat(fd)
                if (opened.st_dev, opened.st_ino) != folder_identity:
                    raise ValueError("EFI Kexts directory changed during staging")
                activate(folder, fd, stage, backup, old_manifest, new_manifest)
            finally:
                os.close(fd)
        except BaseException:
            print(f"Preserved staging path if present: {stage}", file=sys.stderr)
            raise

    executable = Path("Contents/MacOS") / EXECUTABLE
    print(f"Installed {current}")
    print(f"Previous bundle {backup}")
    print(f"Installed executable SHA-256 {new_manifest[executable]}")


def activate(folder, fd, stage, backup, old_manifest, new_manifest):
    current = folder / BUNDLE
    old_moved = False
    new_moved = False
    blocked = {signal.SIGINT, signal.SIGTERM, signal.SIGHUP}
    previous_mask = signal.pthread_sigmask(signal.SIG_BLOCK, blocked)
    try:
        rename_bundle(folder, fd, BUNDLE, backup.name)
        old_moved = True
        if bundle_manifest(backup) != old_manifest:
            raise ValueError("Backup verification failed")
        rename_bundle(folder, fd, stage.name, BUNDLE)
        new_moved = True
        if bundle_manifest(current) != new_manifest:
            raise ValueError("Installed bundle verification failed")
        os.sync()
    except BaseException:
        if old_moved:
            try:
                if new_moved:
                    rename_bundle(folder, fd, BUNDLE, stage.name)
                rename_bundle(folder, fd, backup.name, BUNDLE)
                if bundle_manifest(current) != old_manifest:
                    raise ValueError("Restored bundle failed verification")
                os.sync()
                print(f"Restored the previous bundle at {current}", file=sys.stderr)
            except BaseException as error:
                print(f"Automatic restore failed: {error}", file=sys.stderr)
                print(f"Inspect {current}, {backup} and {stage}", file=sys.stderr)
        raise
    finally:
        signal.pthread_sigmask(signal.SIG_SETMASK, previous_mask)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(
        prog="install-airportmtkwlan.sh",
        description="Mount the OpenCore EFI, replace AirportMtkWlan, and keep a .bak backup.")
    parser.add_argument("target", nargs="?", default="boot",
                        help="Current boot EFI (boot, the default), partition ID, or mounted EFI path")
    parser.add_argument("source", type=Path, nargs="?", default=Path(sys.argv[1]) / BUNDLE,
                        help="Source kext, defaulting to the kext next to this script")
    args = parser.parse_args(sys.argv[2:])
    if sys.platform != "darwin":
        parser.exit(1, "This installer requires macOS.\n")
    try:
        disk = args.target[5:] if args.target.startswith("/dev/") else args.target
        if args.target == "boot":
            volume, partition = mount_partition(*boot_disk())
        elif DISK_ID.fullmatch(disk):
            volume, partition = mount_partition(disk)
        else:
            volume, partition = Path(args.target).absolute(), None
        install(args.source.absolute(), volume, partition)
    except (OSError, ValueError, TypeError, AttributeError, KeyError, subprocess.CalledProcessError,
            KeyboardInterrupt) as error:
        parser.exit(1, f"Install stopped: {error}\n")
' "$script_dir" "$@"
