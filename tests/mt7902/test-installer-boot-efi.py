from pathlib import Path
import plistlib
import struct
import subprocess
import unittest
from unittest.mock import Mock, patch
from uuid import UUID


SCRIPT = Path(__file__).resolve().parents[2] / "installer/install-airportmtkwlan.sh"
SOURCE = SCRIPT.read_text().split("-c '\n", 1)[1].rsplit("\n' ", 1)[0]
BOOT_UUID = UUID("21e63bc3-e658-455a-b396-64893cde6066")
OTHER_UUID = UUID("2bfc93ac-0ea1-433a-956f-a8327713c8d8")
DISK = "disk7s1"
MOUNT = "/Volumes/EFI 1"


def option(partition, path):
    hd = struct.pack("<BBHIQQ16sBB", 4, 1, 42, 1, 2048, 409600,
                     partition.bytes_le, 2, 2)
    filename = (path + "\0").encode("utf-16-le")
    device_path = hd + struct.pack("<BBH", 4, 4, len(filename) + 4) + filename + b"\x7f\xff\x04\x00"
    return struct.pack("<IH", 1, len(device_path)) + "OpenCore\0".encode("utf-16-le") + device_path


class BootEfiTests(unittest.TestCase):
    def setUp(self):
        self.installer = {"__name__": "installer_fixture"}
        exec(compile(SOURCE, str(SCRIPT), "exec"), self.installer)
        self.nvram = {}
        self.installer["read_nvram"] = self.nvram.get
        self.entry = {"Content": "EFI", "DiskUUID": str(BOOT_UUID).upper(), "DeviceIdentifier": DISK}
        self.entries = [{"Content": "EFI", "DiskUUID": str(OTHER_UUID), "DeviceIdentifier": "disk0s1"},
                        self.entry]

    def set_boot_path(self, path=r"\EFI\BOOT\BOOTx64.efi"):
        self.nvram[self.installer["OC_BOOT_PATH"]] = (
            f"PciRoot(0x0)/Pci(0x14,0x0)/HD(1,GPT,{BOOT_UUID},0x800,0x64000)/{path}\0".encode()
        )

    def set_firmware(self, partition=BOOT_UUID, path=r"\EFI\OC\OpenCore.efi"):
        prefix = self.installer["EFI_GLOBAL"]
        self.nvram[prefix + "BootCurrent"] = b"\x34\x12"
        self.nvram[prefix + "Boot1234"] = option(partition, path)

    def boot_disk(self):
        disks = {"AllDisksAndPartitions": [{"Partitions": [entry]} for entry in self.entries]}
        with patch.object(subprocess, "check_output", return_value=plistlib.dumps(disks)):
            return self.installer["boot_disk"]()

    def test_current_opencore_booter_path(self):
        self.set_boot_path()
        self.assertEqual(self.boot_disk(), (DISK, BOOT_UUID))

    def test_current_firmware_direct_loader(self):
        self.set_firmware()
        self.assertEqual(self.boot_disk(), (DISK, BOOT_UUID))

    def test_firmware_generic_launcher_is_inconclusive(self):
        self.set_firmware(path=r"\EFI\BOOT\BOOTx64.efi")
        with self.assertRaisesRegex(ValueError, "Current boot metadata"):
            self.boot_disk()

    def test_boot_order_and_boot_option_without_current_are_inconclusive(self):
        self.set_firmware()
        prefix = self.installer["EFI_GLOBAL"]
        self.nvram[prefix + "BootCurrent"] = None
        self.nvram[prefix + "BootOrder"] = b"\x34\x12"
        with self.assertRaisesRegex(ValueError, "Current boot metadata"):
            self.boot_disk()

    def test_current_boot_paths_disagree(self):
        self.set_boot_path()
        self.set_firmware(OTHER_UUID)
        with self.assertRaisesRegex(ValueError, "boot paths disagree"):
            self.boot_disk()

    def test_duplicate_partition_uuid(self):
        self.set_boot_path()
        self.entries.append(dict(self.entry, DeviceIdentifier="disk9s1"))
        with self.assertRaisesRegex(ValueError, "unique EFI"):
            self.boot_disk()

    def test_non_efi_partition(self):
        info = dict(self.entry, Content="Microsoft Basic Data", PartitionMapPartition=True)
        self.installer["disk_info"] = lambda _: info
        with patch.object(subprocess, "run") as mount:
            with self.assertRaisesRegex(ValueError, "Expected an EFI System Partition"):
                self.installer["mount_partition"](DISK)
            mount.assert_not_called()

    def test_mount_and_reuse(self):
        unmounted = dict(self.entry, PartitionMapPartition=True)
        mounted = dict(unmounted, MountPoint=MOUNT)
        self.installer["disk_info"] = Mock(side_effect=[unmounted, mounted, mounted])
        with patch.object(subprocess, "run") as mount:
            expected = Path(MOUNT), (DISK, BOOT_UUID)
            self.assertEqual(self.installer["mount_partition"](DISK, BOOT_UUID), expected)
            self.assertEqual(self.installer["mount_partition"](DISK), expected)
            mount.assert_called_once_with(["/usr/sbin/diskutil", "mount", f"/dev/{DISK}"],
                                          capture_output=True, text=True)

    def test_mount_permission_failure(self):
        info = dict(self.entry, PartitionMapPartition=True)
        self.installer["disk_info"] = lambda _: info
        result = subprocess.CompletedProcess([], 1, "", "Permission denied")
        with patch.object(subprocess, "run", return_value=result):
            with self.assertRaisesRegex(ValueError, "sudo /usr/sbin/diskutil mount"):
                self.installer["mount_partition"](DISK)

    def test_partition_changes_while_mounting(self):
        unmounted = dict(self.entry, PartitionMapPartition=True)
        replaced = dict(unmounted, MountPoint=MOUNT, DiskUUID=str(OTHER_UUID))
        self.installer["disk_info"] = Mock(side_effect=[unmounted, replaced])
        with patch.object(subprocess, "run"):
            with self.assertRaisesRegex(ValueError, "Partition identity changed"):
                self.installer["mount_partition"](DISK)


if __name__ == "__main__":
    unittest.main()
