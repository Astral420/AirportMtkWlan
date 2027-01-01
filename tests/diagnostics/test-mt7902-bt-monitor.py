#!/usr/bin/env python3
"""Tests for tools/mt7902-bt-live-monitor.sh and tools/mt7902-bt-summarize-capture.py.

Verifies:
  1. Bash 3.2 syntax check of tools/mt7902-bt-live-monitor.sh.
  2. CLI validation & refusal of pre-existing --out directory.
  3. Live short run of tools/mt7902-bt-live-monitor.sh with SIGINT cleanup,
     expected two-tier outputs, no leaked live/state-* files, and no stray
     background processes.
  4. Ring-wrap-aware delta preservation for both MtkBtFwLog and MtkBtPatcherLog
     (normal growth, unchanged poll, shorter wrap, growing wrap, evicted anchor,
     and single-line escaped \\n ioreg format).
  5. Synthetic capture summarization: startup->finish deltas, BAM remap
     (0x13D3:0x3596 -> 0x13D3:0x3568), XHCI connect count delta, bluetoothd PID
     restart detection, sleep/wake detection, HCI opcode decoding from log
     stream + MtkBtPatcherLog + MtkBtFwLog, WMT status summary, synthetic Apple
     PKLG binary parsing (including truncated tail), --write-events outputs, and
     raw archive preservation.
"""

from __future__ import annotations

import argparse
from pathlib import Path
import signal
import struct
import subprocess
import sys
import tempfile
import time


REPO_ROOT = Path(__file__).resolve().parents[2]
MONITOR = REPO_ROOT / "tools/mt7902-bt-live-monitor.sh"
SUMMARIZER = REPO_ROOT / "tools/mt7902-bt-summarize-capture.py"


def write_text(path: Path, text: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8")


def pklg_record(ts_us: int, ptype: int, payload: bytes) -> bytes:
    """Build one Apple PacketLogger (.pklg) big-endian record."""
    rec_len = 8 + 1 + len(payload)
    return struct.pack(">IQB", rec_len, ts_us, ptype) + payload


def build_synthetic_pklg(path: Path) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    chunks = [
        # HCI_CMD: 0x0C03 Reset
        pklg_record(1000, 0x00, struct.pack("<HB", 0x0C03, 0)),
        # HCI_EVT: Command Complete for 0x0C03, status=0x00 (Success)
        pklg_record(2000, 0x01, bytes([0x0E, 0x04, 0x01]) + struct.pack("<H", 0x0C03) + bytes([0x00])),
        # HCI_CMD: 0x2035 LE Set Adv Set Random Address
        pklg_record(3000, 0x00, struct.pack("<HB", 0x2035, 7) + bytes([0x00, 1, 2, 3, 4, 5, 0xC0])),
        # HCI_EVT: Command Complete for 0x2035, status=0x42 (Unknown Advertising Identifier)
        pklg_record(4000, 0x01, bytes([0x0E, 0x04, 0x01]) + struct.pack("<H", 0x2035) + bytes([0x42])),
        # HCI_EVT: Command Status for 0x2043 LE Ext Create Connection, status=0x0C (Command Disallowed)
        pklg_record(5000, 0x01, bytes([0x0F, 0x04, 0x0C, 0x01]) + struct.pack("<H", 0x2043)),
        # ACL_OUT & ACL_IN
        pklg_record(6000, 0x02, b"\x01\x20\x04\x00\xAA\xBB\xCC\xDD"),
        pklg_record(7000, 0x03, b"\x01\x20\x04\x00\x11\x22\x33\x44"),
        # Truncated trailing record (must be skipped safely without crashing)
        b"\x00\x00\x00\x40\x01\x02",
    ]
    path.write_bytes(b"".join(chunks))


def build_bt_fixture(root: Path) -> Path:
    d = root / "mt7902-bt-monitor-fixture"
    (d / "00-startup").mkdir(parents=True)
    (d / "live").mkdir(parents=True)
    (d / "99-finish").mkdir(parents=True)
    (d / "raw/hci-pklg").mkdir(parents=True)
    (d / "raw/.state").mkdir(parents=True)

    write_text(
        d / "00-startup/system-boot.txt",
        """=== Timestamp: 2027-01-01T12:00:00+0800 ===
Script Version: 1.0.0
Host: Rogs-Mac-Pro.local
macOS:
ProductName:		macOS
ProductVersion:		26.5.2
BuildVersion:		25F84
Boot time: { sec = 1798776000, usec = 0 }
Wake time: { sec = 0, usec = 0 }
Boot args: boot-args keepsyms=1 -mtkbtextscan

=== Loaded BT / MTK / Lilu / USB Kexts (kmutil showloaded) ===
  101    0 0xffffff7f91000000 0x10000 0x10000 com.flxxxxddd.AirportMtkBtFw (1.0.0) AAAA1111-2222-3333-4444-555566667777
  102    0 0xffffff7f91020000 0x08000 0x08000 com.flxxxxddd.AirportMtkBtPatcher (1.0.0) BBBB1111-2222-3333-4444-555566668888

=== IOClass Counts ===
AirportMtkBtFw                   1
IOBluetoothHostController        0
IOBluetoothDevice                0
""",
    )
    write_text(
        d / "99-finish/system-finish.txt",
        """=== Timestamp: 2027-01-01T12:03:00+0800 ===
Script Version: 1.0.0
Host: Rogs-Mac-Pro.local
macOS:
ProductName:		macOS
ProductVersion:		26.5.2
BuildVersion:		25F84
Boot time: { sec = 1798776000, usec = 0 }
Wake time: { sec = 1798776100, usec = 0 }
Boot args: boot-args keepsyms=1 -mtkbtextscan

=== Loaded BT / MTK / Lilu / USB Kexts (kmutil showloaded) ===
  101    0 0xffffff7f91000000 0x10000 0x10000 com.flxxxxddd.AirportMtkBtFw (1.0.0) AAAA1111-2222-3333-4444-555566667777
  102    0 0xffffff7f91020000 0x08000 0x08000 com.flxxxxddd.AirportMtkBtPatcher (1.0.0) BBBB1111-2222-3333-4444-555566668888

=== IOClass Counts ===
AirportMtkBtFw                   1
IOBluetoothHostController        1
IOBluetoothDevice                2
""",
    )

    write_text(
        d / "00-startup/bt-stack.txt",
        """=== Timestamp: 2027-01-01T12:00:00+0800 ===

=== NVRAM Bluetooth Keys ===
boot-args                          boot-args keepsyms=1 -mtkbtextscan
bluetoothInternalControllerInfo    %00%01%02
bluetoothActiveControllerInfo      (unset)
bluetoothExternalDongleFailed      %00

=== Bluetooth & Continuity Daemons ===
bluetoothd           pid=200
BlueTool             pid=ABSENT
sharingd             pid=301
rapportd             pid=302
wirelessproxd        pid=303
bluetoothuserd       pid=304

=== SPBluetoothDataType Summary ===
      State: Off
      Transport: USB
""",
    )
    write_text(
        d / "99-finish/bt-stack.txt",
        """=== Timestamp: 2027-01-01T12:03:00+0800 ===

=== NVRAM Bluetooth Keys ===
boot-args                          boot-args keepsyms=1 -mtkbtextscan
bluetoothInternalControllerInfo    %00%01%02
bluetoothActiveControllerInfo      %aa%bb%cc
bluetoothExternalDongleFailed      %00

=== Bluetooth & Continuity Daemons ===
bluetoothd           pid=455
BlueTool             pid=ABSENT
sharingd             pid=301
rapportd             pid=302
wirelessproxd        pid=303
bluetoothuserd       pid=304

=== SPBluetoothDataType Summary ===
      Address: 50:BB:B5:30:D0:D1
      State: On
      Chipset: SRS_7922
      Transport: USB
      Vendor ID: 0x13D3
""",
    )

    write_text(
        d / "00-startup/ioreg-properties.txt",
        """=== Timestamp: 2027-01-01T12:00:00+0800 ===
  "idVendor" = 5075
  "idProduct" = 13718
  "FirmwareLoaded" = No
  "MtkBtFwStatus" = "fw-upload"
  "MtkBtFwResetAttempts" = 0
  "MtkBtCoexProfileActive" = 0
""",
    )
    write_text(
        d / "99-finish/ioreg-properties.txt",
        """=== Timestamp: 2027-01-01T12:03:00+0800 ===
  "idVendor" = 5075
  "idProduct" = 13672
  "FirmwareLoaded" = Yes
  "MtkBtFwStatus" = "ok"
  "MtkBtFwResetAttempts" = 1
  "fw_name" = "BT_RAM_CODE_MT7902_1_1_hdr.bin"
  "Address" = "50:BB:B5:30:D0:D1"
  "MtkBtCoexProfileActive" = 1
""",
    )

    write_text(d / "00-startup/xhci-port.txt", "port=HS08@00800000 num=8 port-status=1 connect=1 reset=0 powered=Yes enabled=Yes On=100ms Sus=0ms\n")
    write_text(d / "99-finish/xhci-port.txt", "port=HS08@00800000 num=8 port-status=3 connect=2 reset=1 powered=Yes enabled=Yes On=5000ms Sus=1200ms\n")

    write_text(
        d / "00-startup/mtkbtfwlog.txt",
        "\n".join([
            "Driver Start()",
            "MediaTek dev_id=0x7902 fw_version=0x00000000 fw_flavor=0",
            "MediaTek firmware file: BT_RAM_CODE_MT7902_1_1_hdr.bin",
            "WMT op=0x01 flag=0x00 dlen=13",
            "WMT op=0x01 -> status=0 evtLen=7",
        ]) + "\n",
    )
    write_text(
        d / "live/mtkbtfwlog-delta.log",
        "\n".join([
            "=== [2027-01-01T12:00:30+0800] +5 new MtkBtFwLog lines ===",
            "WMT op=0x06 flag=0x00 dlen=1",
            "WMT op=0x06 -> status=5 evtLen=9",
            "HCI verify send op=0x0c03 ok, waiting event",
            "HCI verify send op=0x1001 ok, waiting event",
            "HCI handoff command 0x1009 timed out",
            "HCI handoff verified: Reset, Read Local Version, Read BD_ADDR",
        ]) + "\n",
    )
    write_text(
        d / "99-finish/mtkbtfwlog.txt",
        (d / "00-startup/mtkbtfwlog.txt").read_text()
        + "\n".join([
            "WMT op=0x06 flag=0x00 dlen=1",
            "WMT op=0x06 -> status=5 evtLen=9",
            "HCI verify send op=0x0c03 ok, waiting event",
            "HCI verify send op=0x1001 ok, waiting event",
            "HCI handoff command 0x1009 timed out",
            "HCI handoff verified: Reset, Read Local Version, Read BD_ADDR",
        ])
        + "\n",
    )

    write_text(
        d / "00-startup/mtkbtpatcherlog.txt",
        "\n".join([
            "interface published vid=0x13d3 pid=0x3596 dev=Wireless_Device",
            "  -> remapped to 0x13d3:0x3568",
            "HCI op=0x0c03 len=0 bmReq=0x20",
        ]) + "\n",
    )
    write_text(
        d / "live/mtkbtpatcherlog-delta.log",
        "\n".join([
            "=== [2027-01-01T12:01:00+0800] +3 new MtkBtPatcherLog lines ===",
            "DIAG op=0x2041 len=8: 41 20 05 01 00 01 00 00",
            "HCI op=0x2005 len=6 bmReq=0x20",
            "LE event mask: set LE Extended Advertising Report bit ret=0x0",
        ]) + "\n",
    )
    write_text(
        d / "99-finish/mtkbtpatcherlog.txt",
        (d / "00-startup/mtkbtpatcherlog.txt").read_text()
        + "\n".join([
            "DIAG op=0x2041 len=8: 41 20 05 01 00 01 00 00",
            "HCI op=0x2005 len=6 bmReq=0x20",
            "LE event mask: set LE Extended Advertising Report bit ret=0x0",
        ])
        + "\n",
    )

    write_text(
        d / "live/ioreg-changes.log",
        """=== [2027-01-01T12:00:25+0800] IORegistry Path/Node Change #1 (Poll #2) ===
-  "idProduct" = 13718
+  "idProduct" = 13672
""",
    )

    write_text(
        d / "raw/bt-stack-timeline.raw.log",
        """=== [2027-01-01T12:00:05+0800] Poll #1 ===
daemons: bluetoothd=200 BlueTool=ABSENT sharingd=301 rapportd=302 wirelessproxd=303 bluetoothuserd=304
usb: vid_pid=0x13d3:0x3596 fw_loaded=No fw_status=fw-upload reset_attempts=0 fw_name=none
xhci: port=HS08@00800000 num=8 port-status=1 connect=1 reset=0 powered=Yes enabled=Yes On=100ms Sus=0ms
iobt: present=0 class=NONE addr=NONE power=NONE transport=NONE connected_devs=0
ioreg_changed=no mtkbtfwlog_lines=5 mtkbtpatcherlog_lines=3

=== [2027-01-01T12:01:20+0800] Poll #5 ===
daemons: bluetoothd=455 BlueTool=ABSENT sharingd=301 rapportd=302 wirelessproxd=303 bluetoothuserd=304 [bluetoothd_restarted:200->455]
usb: vid_pid=0x13d3:0x3568 fw_loaded=Yes fw_status=ok reset_attempts=1 fw_name=BT_RAM_CODE_MT7902_1_1_hdr.bin
xhci: port=HS08@00800000 num=8 port-status=3 connect=2 reset=1 powered=Yes enabled=Yes On=5000ms Sus=1200ms
iobt: present=1 class=IOBluetoothHostController addr=50:BB:B5:30:D0:D1 power=1 transport=USB connected_devs=2
ioreg_changed=YES mtkbtfwlog_lines=11 mtkbtpatcherlog_lines=6
power_event: wake_detected({ sec = 1798776100, usec = 0 })
""",
    )

    # Noisy BT stack stream
    stack_lines = ["# Started: 2027-01-01T12:00:00+0800"]
    for i in range(100):
        stack_lines.append(f"2027-01-01 12:00:{i%60:02d}.010 Df bluetoothd[200] deviceRSSI rssiUpdate=-52")
    stack_lines.extend([
        "2027-01-01 12:00:25.100 Df kernel[0] AirportMtkBtPatcher: [BAM] Remapped IORegistry 0x13d3:0x3596 -> 0x13d3:0x3568 on Wireless_Device",
        "2027-01-01 12:01:15.200 E  bluetoothd[200] HCI command disallowed STATUS 3601 on Scan Enhancement",
        "2027-01-01 12:01:16.300 E  bluetoothd[200] SIGBUS Page has restart bit set",
        "2027-01-01 12:01:20.400 Df kernel[0] Wake reason: XHC1",
    ])
    write_text(d / "raw/bt-stack-stream.raw.log", "\n".join(stack_lines) + "\n")

    # HCI wire stream
    hci_lines = [
        "# Started: 2027-01-01T12:00:00+0800",
        "2027-01-01 12:00:26.100 Df kernel[0] AirportMtkBtPatcher: [PATCH] Sent 0x2005 before 0x2041 ret=0x0",
        "2027-01-01 12:00:27.200 Df kernel[0] AirportMtkBtPatcher: [PATCH] Replayed 0x2035 handle=0 ret=0x0",
        "2027-01-01 12:00:28.300 Df bluetoothd[455] HCI Command Complete opcode=0x1009 status=0x00",
        "2027-01-01 12:00:29.400 E  bluetoothd[455] HCI Command Complete opcode=0x2043 status=0x0c command disallowed",
        "2027-01-01 12:00:30.500 Df bluetoothd[455] HCI Command Complete opcode=0x2031 status=0x00",
        "2027-01-01 12:00:31.600 Df kernel[0] AirportMtkBtFw: WMT op=0x06 -> status=5 evtLen=9",
        "2027-01-01 12:00:32.700 Df kernel[0] AirportMtkBtFw: BT shutdown FUNC_CTRL reply: ack=1 rv=0x0 len=9",
    ]
    write_text(d / "raw/hci-wire-stream.raw.log", "\n".join(hci_lines) + "\n")

    build_synthetic_pklg(d / "raw/hci-pklg/session.pklg")
    return d


def test_bash_syntax() -> None:
    res = subprocess.run(["/bin/bash", "-n", str(MONITOR)], capture_output=True, text=True)
    assert res.returncode == 0, f"bash -n failed: {res.stderr}"
    print("[PASS] bash -n tools/mt7902-bt-live-monitor.sh")


def test_cli_validation(work: Path) -> None:
    res = subprocess.run(["/bin/bash", str(MONITOR), "--help"], capture_output=True, text=True)
    assert res.returncode == 0 and "--watch-pklg" in res.stdout and "--no-hci-stream" in res.stdout

    res = subprocess.run(["/bin/bash", str(MONITOR), "--bogus-flag"], capture_output=True, text=True)
    assert res.returncode == 2, f"expected exit 2 for unknown flag, got {res.returncode}"

    res = subprocess.run(["/bin/bash", str(MONITOR), "--poll-interval", "0"], capture_output=True, text=True)
    assert res.returncode == 2, f"expected exit 2 for poll-interval 0, got {res.returncode}"

    existing = work / "already-exists"
    existing.mkdir(parents=True, exist_ok=True)
    marker = existing / "keep.txt"
    marker.write_text("do not overwrite\n", encoding="utf-8")
    res = subprocess.run(["/bin/bash", str(MONITOR), "--out", str(existing)], capture_output=True, text=True)
    assert res.returncode == 1, f"expected exit 1 for existing --out, got {res.returncode}"
    assert marker.read_text(encoding="utf-8") == "do not overwrite\n"
    print("[PASS] CLI validation & refusal of existing --out")


def test_ring_wrap_both_logs(work: Path) -> None:
    """Verify ring-wrap delta preservation for both MtkBtFwLog and MtkBtPatcherLog."""
    wrap_dir = work / "bt-ring-wrap-test"
    wrap_dir.mkdir(parents=True, exist_ok=True)

    def make_ioreg_dump(prop: str, lines: list[str], escaped: bool = False) -> str:
        body = ("\\n".join(lines) + "\\n") if escaped else ("\n".join(lines) + "\n")
        return (
            '+-o Wireless_Device@00800000  <class IOUSBHostDevice>\n'
            '    {\n'
            f'      "{prop}" = "{body}"\n'
            '      "FirmwareLoaded" = Yes\n'
            '    }\n'
        )

    s0 = [f"[00{i}] startup {i}" for i in range(1, 10)]
    s1 = s0 + [f"[01{i}] growth {i}" for i in range(1, 4)]
    s2 = s1[7:] + ["[100] wrap-short 1", "[101] wrap-short 2", "[102] wrap-short 3"]
    s3 = s2[2:] + [f"[20{i}] wrap-grow {i}" for i in range(1, 7)]
    s4 = [f"[3{i:02d}] evicted-anchor {i}" for i in range(1, 61)]

    for name, prop, escaped in (
        ("fw", "MtkBtFwLog", False),
        ("patch", "MtkBtPatcherLog", False),
        ("fw_esc", "MtkBtFwLog", True),
    ):
        for i, seq in enumerate((s0, s1, s2, s3, s4)):
            write_text(wrap_dir / f"{name}_{i}.txt", make_ioreg_dump(prop, seq, escaped=escaped))

    monitor_src = MONITOR.read_text(encoding="utf-8")
    func_slice = monitor_src.split("extract_ioreg_log_prop_from_file()", 1)[1].split("extract_mtk_usb_summary_from_file()", 1)[0]
    harness = wrap_dir / "run_bt_wrap_harness.sh"
    write_text(
        harness,
        "#!/bin/bash\nset -euo pipefail\n"
        f"CURR_BTFWLOG_FILE='{wrap_dir}/curr_fw.txt'\n"
        f"CURR_BTPATCHLOG_FILE='{wrap_dir}/curr_patch.txt'\n"
        f"BTFWLOG_DELTA='{wrap_dir}/delta_fw.log'\n"
        f"BTPATCHLOG_DELTA='{wrap_dir}/delta_patch.log'\n"
        ': > "$BTFWLOG_DELTA"; : > "$BTPATCHLOG_DELTA"\n'
        "PREV_BTFWLOG_LINES=0; PREV_BTFWLOG_LAST=''\n"
        "PREV_BTPATCHLOG_LINES=0; PREV_BTPATCHLOG_LAST=''\n"
        "BTFWLOG_GREW=0; BTPATCHLOG_GREW=0\n"
        "extract_ioreg_log_prop_from_file()" + func_slice + "\n"
        f"extract_ioreg_log_prop_from_file MtkBtFwLog '{wrap_dir}/fw_0.txt' > '{wrap_dir}/seed_fw.txt'\n"
        f"PREV_BTFWLOG_LINES=\"$(wc -l < '{wrap_dir}/seed_fw.txt' | tr -d ' ')\"\n"
        f"PREV_BTFWLOG_LAST=\"$(mtklog_last_nonempty_line '{wrap_dir}/seed_fw.txt')\"\n"
        f"extract_ioreg_log_prop_from_file MtkBtPatcherLog '{wrap_dir}/patch_0.txt' > '{wrap_dir}/seed_patch.txt'\n"
        f"PREV_BTPATCHLOG_LINES=\"$(wc -l < '{wrap_dir}/seed_patch.txt' | tr -d ' ')\"\n"
        f"PREV_BTPATCHLOG_LAST=\"$(mtklog_last_nonempty_line '{wrap_dir}/seed_patch.txt')\"\n"
        "echo \"SEED fw=$PREV_BTFWLOG_LINES patch=$PREV_BTPATCHLOG_LINES\"\n"
        f"poll_mtkbt_logs T1 '{wrap_dir}/fw_1.txt' '{wrap_dir}/patch_1.txt'; echo \"P1 fw=$BTFWLOG_GREW patch=$BTPATCHLOG_GREW\"\n"
        f"poll_mtkbt_logs T1b '{wrap_dir}/fw_1.txt' '{wrap_dir}/patch_1.txt'; echo \"P1b fw=$BTFWLOG_GREW patch=$BTPATCHLOG_GREW\"\n"
        f"poll_mtkbt_logs T2 '{wrap_dir}/fw_2.txt' '{wrap_dir}/patch_2.txt'; echo \"P2 fw=$BTFWLOG_GREW patch=$BTPATCHLOG_GREW\"\n"
        f"poll_mtkbt_logs T3 '{wrap_dir}/fw_3.txt' '{wrap_dir}/patch_3.txt'; echo \"P3 fw=$BTFWLOG_GREW patch=$BTPATCHLOG_GREW\"\n"
        f"poll_mtkbt_logs T4 '{wrap_dir}/fw_4.txt' '{wrap_dir}/patch_4.txt'; echo \"P4 fw=$BTFWLOG_GREW patch=$BTPATCHLOG_GREW\"\n"
        f"echo \"ESC_LINES=$(extract_ioreg_log_prop_from_file MtkBtFwLog '{wrap_dir}/fw_esc_2.txt' | wc -l | tr -d ' ')\"\n",
    )

    res = subprocess.run(["/bin/bash", str(harness)], capture_output=True, text=True)
    assert res.returncode == 0, f"ring-wrap harness failed:\n{res.stdout}\n{res.stderr}"
    lines = res.stdout.strip().splitlines()
    assert lines == [
        "SEED fw=9 patch=9",
        "P1 fw=3 patch=3",
        "P1b fw=0 patch=0",
        "P2 fw=3 patch=3",
        "P3 fw=6 patch=6",
        "P4 fw=60 patch=60",
        "ESC_LINES=8",
    ], lines

    for delta_path in (wrap_dir / "delta_fw.log", wrap_dir / "delta_patch.log"):
        delta = delta_path.read_text(encoding="utf-8")
        assert "startup 9" not in delta, delta
        assert "=== [T1b]" not in delta, delta
        for expected in ("[011] growth 1", "[100] wrap-short 1", "[206] wrap-grow 6", "[301] evicted-anchor 1", "[360] evicted-anchor 60"):
            assert expected in delta, f"Missing {expected!r} in {delta_path.name}"
    print("[PASS] MtkBtFwLog & MtkBtPatcherLog ring-wrap + escaped-newline preservation")


def test_bt_summarizer(work: Path) -> None:
    fx = build_bt_fixture(work)
    raw_hci_before = (fx / "raw/hci-wire-stream.raw.log").read_bytes()
    raw_pklg_before = (fx / "raw/hci-pklg/session.pklg").read_bytes()

    res = subprocess.run(
        [sys.executable, "-B", str(SUMMARIZER), str(fx), "--write-events"],
        capture_output=True,
        text=True,
    )
    assert res.returncode == 0, f"summarizer failed: {res.stderr}\n{res.stdout}"

    digest_path = fx / "DIGEST.md"
    bt_events_path = fx / "live/bt-stack-events.log"
    hci_events_path = fx / "live/hci-wire-events.log"
    assert digest_path.is_file()
    assert bt_events_path.is_file()
    assert hci_events_path.is_file()

    # Raw archive untouched
    assert (fx / "raw/hci-wire-stream.raw.log").read_bytes() == raw_hci_before
    assert (fx / "raw/hci-pklg/session.pklg").read_bytes() == raw_pklg_before

    digest = digest_path.read_text(encoding="utf-8")
    for expected in (
        "## 0. Session & Platform",
        "## 1. Bluetooth Controller & Startup -> Finish Deltas",
        "## 2. Stack & Daemon Timeline",
        "## 3. MtkBtFwLog & MtkBtPatcherLog Digest",
        "## 4. HCI Wire Protocol Summary",
        "## 5. Bluetooth Stack & Daemon Log Digest",
        "## 6. Drill-Down File Index",
        "AAAA1111-2222-3333-4444-555566667777",
        "-mtkbtextscan",
        "REMAPPED (0x13D3:0x3596 -> 0x13D3:0x3568 BAM SRS_7922)",
        "BT_RAM_CODE_MT7902_1_1_hdr.bin",
        "50:BB:B5:30:D0:D1",
        "connect=2",
        "bluetoothd PID 200 -> 455",
        "wake_detected",
        "0x0C03",
        "Reset",
        "0x1001",
        "Read Local Version Info",
        "0x1009",
        "Read BD_ADDR",
        "0x2005",
        "LE Set Random Address",
        "0x2031",
        "LE Set Default PHY",
        "0x2035",
        "LE Set Adv Set Random Address",
        "0x2041",
        "LE Set Ext Scan Params",
        "0x2043",
        "LE Ext Create Connection",
        "PATCH_DWNLD",
        "FUNC_CTRL",
        "Unknown Advertising Identifier",
        "Command Disallowed",
        "raw/hci-pklg/session.pklg",
        "truncated tail skipped",
        "HCI_CMD=2",
        "HCI_EVT=3",
        "ACL_OUT=1",
        "ACL_IN=1",
        "SIGBUS Page has restart bit set",
    ):
        assert expected in digest, f"Missing {expected!r} in DIGEST.md:\n{digest}"

    assert "deviceRSSI rssiUpdate" not in digest
    hci_events = hci_events_path.read_text(encoding="utf-8")
    assert "LE Set Default PHY" in hci_events
    bt_events = bt_events_path.read_text(encoding="utf-8")
    assert "rssiUpdate" not in bt_events
    print(f"[PASS] BT summarizer ({len(digest.splitlines())} lines DIGEST.md, PKLG + HCI + restarts + BAM remap)")


def test_live_monitor_smoke(work: Path) -> None:
    out_dir = work / "bt-live-smoke"
    proc = subprocess.Popen(
        [
            "/bin/bash",
            str(MONITOR),
            "--out",
            str(out_dir),
            "--poll-interval",
            "1",
            "--no-log-stream",
            "--no-hci-stream",
        ],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    try:
        # Verify it runs continuously past poll #1 and stays alive until SIGINT
        deadline = time.time() + 20.0
        while time.time() < deadline:
            tl = out_dir / "live/events-timeline.log"
            if tl.is_file() and tl.stat().st_size > 0:
                break
            if proc.poll() is not None:
                break
            time.sleep(0.25)
        time.sleep(2.2)
        assert proc.poll() is None, "monitor exited prematurely before SIGINT"
        proc.send_signal(signal.SIGINT)
        stdout, stderr = proc.communicate(timeout=25)
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait()

    assert proc.returncode == 0, f"live monitor exited {proc.returncode}\nstderr:\n{stderr}\nstdout:\n{stdout}"

    required = [
        "DIGEST.md",
        "SUMMARY.txt",
        "00-startup/system-boot.txt",
        "00-startup/bt-stack.txt",
        "00-startup/ioreg-paths.txt",
        "00-startup/ioreg-properties.txt",
        "00-startup/mtkbtfwlog.txt",
        "00-startup/mtkbtpatcherlog.txt",
        "00-startup/airportitlwm-mtkbt.txt",
        "00-startup/xhci-port.txt",
        "00-startup/hci-capture-capabilities.txt",
        "99-finish/system-finish.txt",
        "99-finish/bt-stack.txt",
        "99-finish/ioreg-paths.txt",
        "99-finish/ioreg-properties.txt",
        "99-finish/mtkbtfwlog.txt",
        "99-finish/mtkbtpatcherlog.txt",
        "99-finish/airportitlwm-mtkbt.txt",
        "99-finish/xhci-port.txt",
        "99-finish/ioreg-paths-startup-vs-finish.diff",
        "99-finish/ioreg-properties-startup-vs-finish.diff",
        "99-finish/pklg-archive-status.txt",
        "live/events-timeline.log",
        "live/mtkbtfwlog-delta.log",
        "live/mtkbtpatcherlog-delta.log",
        "live/bt-stack-events.log",
        "live/hci-wire-events.log",
        "raw/bt-stack-timeline.raw.log",
        "raw/bt-stack-stream.raw.log",
        "raw/hci-wire-stream.raw.log",
        "raw/00-startup-spbluetooth-full.txt",
        "raw/99-finish-spbluetooth-full.txt",
    ]
    for rel in required:
        assert (out_dir / rel).is_file(), f"Missing expected output file: {rel}"

    leaked_state = list((out_dir / "live").glob("state-*"))
    assert not leaked_state, f"State files leaked into live/: {leaked_state}"

    # Verify no stray child processes remain for this session
    ps_out = subprocess.run(["/bin/ps", "-ax", "-o", "pid=,command="], capture_output=True, text=True).stdout
    stray = [l for l in ps_out.splitlines() if str(out_dir) in l]
    assert not stray, f"Stray processes left referencing {out_dir}: {stray}"

    digest = (out_dir / "DIGEST.md").read_text(encoding="utf-8")
    summary = (out_dir / "SUMMARY.txt").read_text(encoding="utf-8")
    assert "# MT7902 Bluetooth Capture Digest" in digest
    assert "AGENT DIGEST:" in summary and "DIGEST.md" in summary
    print(f"[PASS] live BT monitor smoke run ({len(digest.splitlines())} lines DIGEST.md, exit=0, no stray procs)")


def test_usb_filter_and_iousbhostdevice_fwlog(work: Path) -> None:
    """Verify AzureWave 0x13D3 webcam exclusion, child interface dedup, and MtkBtFwLog on IOUSBHostDevice."""
    src = MONITOR.read_text(encoding="utf-8")
    cut = src.index("# --- Startup Banner")
    defs = src[:cut]
    # Remove top-level CLI parsing / directory setup so we can source just the functions
    fn_start = defs.index("extract_ioreg_log_prop_from_file()")
    fn_block = defs[fn_start:]

    usb_dump = work / "usb_webcam_and_bt.txt"
    usb_dump.write_text(
        """+-o USB2.0 HD UVC WebCam@00200000  <class IOUSBHostDevice, id 0x100001100, registered, matched, active>
  | {
  |   "idVendor" = 5075
  |   "idProduct" = 22178
  |   "bDeviceClass" = 239
  |   "USB Product Name" = "USB2.0 HD UVC WebCam"
  | }
+-o Wireless_Device@00100000  <class IOUSBHostDevice, id 0x100001535, registered, matched, active>
  | {
  |   "idVendor" = 5075
  |   "idProduct" = 13718
  |   "bDeviceClass" = 239
  |   "USB Product Name" = "Wireless_Device"
  |   "MtkBtFwLog" = "Driver Start()\\nMediaTek dev_id=0x7902\\n"
  | }
  +-o BT_ACL_If@0  <class IOUSBHostInterface, id 0x10000153d, registered, matched, active>
    | {
    |   "idVendor" = 5075
    |   "idProduct" = 13718
    | }
""",
        encoding="utf-8",
    )
    empty_btfw = work / "empty_btfw.txt"
    empty_btfw.write_text("", encoding="utf-8")
    delta_fw = work / "fw_delta.txt"
    delta_patch = work / "patch_delta.txt"
    curr_fw = work / "curr_fw.txt"
    curr_patch = work / "curr_patch.txt"

    script = work / "test_usb_filter.sh"
    script.write_text(
        f"""#!/usr/bin/env bash
set -u
CURR_BTFWLOG_FILE="{curr_fw}"
CURR_BTPATCHLOG_FILE="{curr_patch}"
BTFWLOG_DELTA="{delta_fw}"
BTPATCHLOG_DELTA="{delta_patch}"
PREV_BTFWLOG_LINES=0
PREV_BTFWLOG_LAST=""
PREV_BTPATCHLOG_LINES=0
PREV_BTPATCHLOG_LAST=""
BTFWLOG_GREW=0
BTPATCHLOG_GREW=0
{fn_block}
SUM="$(extract_mtk_usb_summary_from_file "{usb_dump}")"
printf 'SUM_BEGIN\\n%s\\nSUM_END\\n' "$SUM"
STATE="$(parse_mtk_bt_usb_state "$SUM" "{empty_btfw}")"
printf 'STATE=%s\\n' "$STATE"
poll_mtkbt_logs "2027-01-01T12:00:01+0800" "{empty_btfw}" "{empty_btfw}" "{usb_dump}"
printf 'FW_GREW=%s FW_LINES=%s\\n' "$BTFWLOG_GREW" "$PREV_BTFWLOG_LINES"
""",
        encoding="utf-8",
    )
    res = subprocess.run(["/bin/bash", str(script)], capture_output=True, text=True, check=True)
    out = res.stdout
    assert "USB2.0 HD UVC WebCam" not in out, f"Webcam leaked into MTK USB summary:\n{out}"
    assert "BT_ACL_If@0" not in out, f"Child IOUSBHostInterface duplicated in summary:\n{out}"
    assert "STATE=vid_pid=0x13d3:0x3596" in out, f"Expected MT7902 0x13d3:0x3596, got:\n{out}"
    assert "FW_GREW=2 FW_LINES=2" in out, f"Expected MtkBtFwLog extracted from IOUSBHostDevice:\n{out}"
    assert "MediaTek dev_id=0x7902" in delta_fw.read_text(encoding="utf-8")

    # Also verify summarizer surfaces bt_pcie_srs=1 & bt-transport-override=0 in BT Boot-Args
    fix = work / "bootargs-fixture"
    (fix / "00-startup").mkdir(parents=True)
    (fix / "99-finish").mkdir(parents=True)
    (fix / "live").mkdir(parents=True)
    (fix / "raw").mkdir(parents=True)
    write_text(
        fix / "00-startup/system-boot.txt",
        "=== Timestamp: 2027-01-01T12:00:00+0800 ===\n"
        "Boot args: boot-args keepsyms=1 mtk_cc=PH bt_pcie_srs=1 bt-transport-override=0\n",
    )
    write_text(fix / "99-finish/system-finish.txt", (fix / "00-startup/system-boot.txt").read_text())
    subprocess.run([sys.executable, "-B", str(SUMMARIZER), str(fix)], check=True, capture_output=True)
    dig = (fix / "DIGEST.md").read_text(encoding="utf-8")
    assert "`bt_pcie_srs=1 bt-transport-override=0`" in dig, f"Tahoe BT boot-args missing from DIGEST.md:\n{dig}"
    print("[PASS] USB webcam exclusion, child-interface dedup, IOUSBHostDevice MtkBtFwLog polling, & Tahoe BT boot-args")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--work-dir", type=Path, default=None, help="Directory to retain test artifacts in")
    args = parser.parse_args()

    if args.work_dir is not None:
        work = args.work_dir.resolve()
        work.mkdir(parents=True, exist_ok=True)
    else:
        work = Path(tempfile.mkdtemp(prefix="mt7902-bt-monitor-test-"))

    test_bash_syntax()
    test_cli_validation(work)
    test_ring_wrap_both_logs(work)
    test_bt_summarizer(work)
    test_usb_filter_and_iousbhostdevice_fwlog(work)
    test_live_monitor_smoke(work)
    print(f"ALL PASS (artifacts retained in {work})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
