#!/usr/bin/env python3
"""Tests for tools/mt7902-summarize-capture.py and tools/mt7902-live-monitor.sh.

Verifies:
  1. Bash 3.2 syntax check of tools/mt7902-live-monitor.sh.
  2. v2 two-tier capture summarization: telemetry deltas, IOCTL grouping,
     chatter stripping, repeat-squashing, ping interval collapsing, MtkDebugLog
     milestones/errors, compact DIGEST.md size, and raw archive preservation.
  3. Legacy v1 capture backward compatibility (live/kernel-wifi-stream.log,
     live/ping-1.1.1.1.log, live/wifi-driver-timeline.log, startup-duplicated
     mtkdebuglog-delta.log).
  4. End-to-end live monitor smoke execution with clean SIGINT finalization.
"""

from __future__ import annotations

import argparse
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
import time


REPO_ROOT = Path(__file__).resolve().parents[2]
SUMMARIZER = REPO_ROOT / "tools/mt7902-summarize-capture.py"
MONITOR = REPO_ROOT / "tools/mt7902-live-monitor.sh"


def write_text(path: Path, text: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8")


def build_v2_fixture(root: Path) -> Path:
    d = root / "mt7902-monitor-v2-fixture"
    (d / "00-startup").mkdir(parents=True)
    (d / "live").mkdir(parents=True)
    (d / "99-finish").mkdir(parents=True)
    (d / "raw/.state").mkdir(parents=True)

    write_text(
        d / "00-startup/system-boot.txt",
        """=== Timestamp: 2026-12-31T13:13:46+0800 ===
Script Version: 2.0.0
Host: Rogs-Mac-Pro.local
macOS:
ProductName:		macOS
ProductVersion:		26.5.2
BuildVersion:		25F84
Boot time: { sec = 1798693000, usec = 0 }
Boot args: boot-args keepsyms=1 mtk_cc=PH mtk7902rxpath=1

=== Loaded Wi-Fi / MTK / PCI Kexts (kmutil showloaded) ===
  123    0 0xffffff7f90000000 0x100000 0x100000 com.flxxxxddd.AirportMtkWlan (2.4.2) B181F196-A4A5-33FE-BA89-AEBC6B21C06D

=== IOClass Counts ===
AirportItlwm                       1
SimpleMtkWlan                      0
AirportItlwmSkywalkInterface       1
""",
    )
    write_text(
        d / "99-finish/system-finish.txt",
        """=== Timestamp: 2026-12-31T13:15:10+0800 ===
Script Version: 2.0.0
Host: Rogs-Mac-Pro.local
macOS:
ProductName:		macOS
ProductVersion:		26.5.2
BuildVersion:		25F84
Boot time: { sec = 1798693000, usec = 0 }
Boot args: boot-args keepsyms=1 mtk_cc=PH mtk7902rxpath=1

=== Loaded Wi-Fi / MTK / PCI Kexts (kmutil showloaded) ===
  123    0 0xffffff7f90000000 0x100000 0x100000 com.flxxxxddd.AirportMtkWlan (2.4.2) B181F196-A4A5-33FE-BA89-AEBC6B21C06D

=== IOClass Counts ===
AirportItlwm                       1
SimpleMtkWlan                      0
AirportItlwmSkywalkInterface       1
""",
    )
    write_text(
        d / "00-startup/ioreg-paths.txt",
        """# === MediaTek PCI (14c3) Nodes ===
NODE: +-o LN00@0  <class IOPCIDevice, id 0x1000002e0>
  "vendor-id" = <c3140000>
  "device-id" = <02790000>
  "subsystem-id" = <40600000>
  "IOName" = "pci14c3,7902"
  "pcidebug" = "10:0:0"
  "BSD Name" = "en1"
""",
    )
    write_text(d / "99-finish/ioreg-paths.txt", (d / "00-startup/ioreg-paths.txt").read_text())

    write_text(
        d / "00-startup/ioreg-properties.txt",
        """=== Timestamp: 2026-12-31T13:13:46+0800 ===
  "IO80211HardwareVersion" = "MT7902"
  "IO80211CountryCode" = "PH"
  "IOMACAddress" = <50bbb530d0d0>
  "MTKWiFiFFFirstErrPhase" = 0
  "MTKWiFiFFLastPhase" = 2
  "MTKWiFiLastMCUCmd" = 0
  "MTKWiFiMCUTimeouts" = 0
  "MTKWiFiFullResets" = 0
  "MTKWiFiRxDeafResets" = 0
  "MTKWiFiRxNormalMCUPackets" = 0
  "MtkAwdlDisableReason" = "unsupported-chip"
""",
    )
    write_text(
        d / "99-finish/ioreg-properties.txt",
        """=== Timestamp: 2026-12-31T13:15:10+0800 ===
  "IO80211HardwareVersion" = "MT7902"
  "IO80211CountryCode" = "PH"
  "IOMACAddress" = <4ade1cfad6b9>
  "MTKWiFiFFFirstErrPhase" = 0
  "MTKWiFiFFLastPhase" = 3
  "MTKWiFiLastMCUCmd" = 0
  "MTKWiFiMCUTimeouts" = 0
  "MTKWiFiFullResets" = 0
  "MTKWiFiRxDeafResets" = 0
  "MTKWiFiRxNormalMCUPackets" = 37
  "MTKSysPMSuspends" = 0
  "MTKSysPMResumes" = 0
  "MtkAwdlDisableReason" = "unsupported-chip"
""",
    )

    write_text(
        d / "00-startup/network-wifi.txt",
        """=== Timestamp: 2026-12-31T13:13:46+0800 ===
Detected Wi-Fi Interface: en1

=== networksetup Wi-Fi state (en1) ===
Wi-Fi Power (en1): Off
You are not associated with an AirPort network.

=== ifconfig en1 ===
en1: flags=8863<UP,BROADCAST,SMART,RUNNING,SIMPLEX,MULTICAST> mtu 1500
	status: inactive

=== route -n get 1.1.1.1 ===
   route to: 1.1.1.1
    gateway: 192.168.1.1
  interface: en0
""",
    )
    write_text(
        d / "99-finish/network-wifi.txt",
        """=== Timestamp: 2026-12-31T13:15:10+0800 ===
Detected Wi-Fi Interface: en1

=== networksetup Wi-Fi state (en1) ===
Wi-Fi Power (en1): On
Current Wi-Fi Network: Lab5G

=== ipconfig getsummary en1 ===
  SSID : Lab5G
  BSSID : aa:bb:cc:11:22:33
  RSSI : -44
  Noise : -91
  Channel : 36

=== ifconfig en1 ===
en1: flags=8863<UP,BROADCAST,SMART,RUNNING,SIMPLEX,MULTICAST> mtu 1500
	inet 192.168.1.42 netmask 0xffffff00 broadcast 192.168.1.255
	status: active

=== route -n get 1.1.1.1 ===
   route to: 1.1.1.1
    gateway: 192.168.1.1
  interface: en1
""",
    )

    write_text(
        d / "00-startup/mtkdebuglog.txt",
        "\n".join([
            "[0.450] mwx0: probe chip id=0x7902 hwrev=0x00",
            "[0.457] mwx0: unhandled interrupt 08000000",
            "[0.458] mwx0: unhandled interrupt 08000000",
            "[0.459] mwx0: unhandled interrupt 08000000",
            "[0.542] mwx0: firmware loaded and ready",
            "[0.550] mwx0: attach complete ff gen=1 phase=2 rv=0",
        ]) + "\n",
    )
    delta_lines = [
        "=== [2026-12-31T13:14:00+0800] +4 new MtkDebugLog lines ===",
        "[18.100] mwx0: HAL enable begin",
        "[18.200] mwx0: RX path ok control=1 ff phase=3 rv=0",
        "[18.937] mwx0: MCU_CE_CMD_START_HW_SCAN channels=41 2g=14 5g=27",
        "[20.765] mwx0: scan done state=7 version=4 rx_fail=0",
        "[20.770] net80211_ifstats: 16 input packets with invalid channel",
    ]
    write_text(d / "live/mtkdebuglog-delta.log", "\n".join(delta_lines) + "\n")
    write_text(
        d / "99-finish/mtkdebuglog.txt",
        (d / "00-startup/mtkdebuglog.txt").read_text() + "\n".join(delta_lines[1:]) + "\n",
    )

    # Large repetitive ping log (120 lines -> should collapse to 3 intervals)
    ping_lines = ["# Started: 2026-12-31T13:13:46+0800  Target: 1.1.1.1  Interval: 1s  BindWiFi: 1"]
    for i in range(1, 61):
        ping_lines.append(f"[2026-12-31T13:13:{i%60:02d}+0800] seq={i} BIND_ERROR iface=en1 no_ipv4_address")
    for i in range(61, 111):
        ping_lines.append(
            f"[2026-12-31T13:14:{(i-60)%60:02d}+0800] seq={i} iface=en1 src=192.168.1.42 rc=0 "
            f"64 bytes from 1.1.1.1: icmp_seq=0 ttl=58 time={5.0 + (i % 4):.2f} ms"
        )
    for i in range(111, 121):
        ping_lines.append(
            f"[2026-12-31T13:15:{(i-110)%60:02d}+0800] seq={i} iface=en1 src=192.168.1.42 rc=2 Request timeout for icmp_seq 0"
        )
    write_text(d / "raw/ping-1.1.1.1.log", "\n".join(ping_lines) + "\n")

    # Large noisy kernel stream (>1500 lines of chatter + repeated IOCTLs)
    stream_lines = ["# Started: 2026-12-31T13:13:46+0800"]
    for i in range(1200):
        stream_lines.append(f"2026-12-31 13:14:{i%60:02d}.001 Df airportd[123] [GET INTF NAME] en1")
        stream_lines.append(f"2026-12-31 13:14:{i%60:02d}.002 Df WiFiAgent[222] APPLE80211_M_RSSI_CHANGED rssi=-55")
    stream_lines.append(
        "2026-12-31 13:13:50.100 Df kernel[0] EXTERNAL: Set type=<APPLE80211_IOC_POWER> Int=<Infrastructure> isDriverAvailable=<0> res=<GOOD:0:0x0> handler=1"
    )
    stream_lines.append(
        "2026-12-31 13:13:51.200 Df kernel[0] EXTERNAL: Get type=<APPLE80211_IOC_POWER> Int=<Infrastructure> isDriverAvailable=<1> res=<GOOD:0:0x0> handler=1"
    )
    for i in range(25):
        stream_lines.append(
            f"2026-12-31 13:14:{i:02d}.300 Df kernel[0] EXTERNAL: Get type=<APPLE80211_IOC_CHANNELS_INFO> Int=<Infrastructure> isDriverAvailable=<1> res=<FAIL:-536870184:0xe00002d8> handler=1"
        )
        stream_lines.append(
            f"2026-12-31 13:14:{i:02d}.310 Df kernel[0] mwx0: ieee80211_reset_scan nodes_before=0 scanResultsCount=0"
        )
    for i in range(10):
        stream_lines.append(
            f"2026-12-31 13:14:{i:02d}.400 E  airportd[123] Failed to copy channels info, error -536870184"
        )
    write_text(d / "raw/kernel-wifi-stream.raw.log", "\n".join(stream_lines) + "\n")

    # Events timeline (mostly steady state with 1 transition)
    tl_lines = []
    for p in range(1, 16):
        st = "inactive" if p < 8 else "active"
        ip = "NONE" if p < 8 else "192.168.1.42"
        ping_s = "seq=1 BIND_ERROR iface=en1 no_ipv4_address" if p < 8 else "seq=80 64 bytes from 1.1.1.1: time=6.1 ms"
        tl_lines.extend([
            f"=== [2026-12-31T13:14:{p:02d}+0800] Poll #{p} ===",
            f"iface=en1 status={st} ipv4={ip} route_if=en1 route_gw=192.168.1.1",
            f"ssid={'NONE' if p < 8 else 'Lab5G'} bssid=NONE radio=NONE",
            "netstat_delta: rx_pkts=+0 tx_pkts=+0 rx_errs=+0 tx_errs=+0 (total rx=10 tx=10)",
            "mtk_pci_nodes=1 ioreg_changed=no classes: AirportItlwm=1 SimpleMtkWlan=0 Skywalk=1 IO80211=1",
            'health: "MTKWiFiLastMCUCmd" = 0',
            "mtkdebuglog_lines=10",
            f"ping_latest: {ping_s}",
            "",
        ])
    write_text(d / "live/events-timeline.log", "\n".join(tl_lines))
    return d


def build_v1_fixture(root: Path) -> Path:
    """Legacy v1 capture layout (files in live/ instead of raw/)."""
    d = root / "mt7902-monitor-v1-fixture"
    (d / "00-startup").mkdir(parents=True)
    (d / "live").mkdir(parents=True)
    (d / "99-finish").mkdir(parents=True)

    write_text(d / "00-startup/system-boot.txt", "=== Timestamp: 2026-12-31T12:50:10+0800 ===\nHost: Mac\nBoot args: boot-args mtk7902rxpath=1\n")
    write_text(d / "99-finish/system-finish.txt", "=== Timestamp: 2026-12-31T12:50:56+0800 ===\nHost: Mac\nBoot args: boot-args mtk7902rxpath=1\n")
    write_text(d / "00-startup/ioreg-properties.txt", '  "IO80211HardwareVersion" = "MT7902"\n')
    write_text(d / "99-finish/ioreg-properties.txt", '  "IO80211HardwareVersion" = "MT7902"\n  "MTKSysPMSuspends" = 0\n')
    write_text(d / "00-startup/mtkdebuglog.txt", "[0.542] mwx0: firmware loaded and ready\n")
    # v1 duplicated startup inside delta
    write_text(
        d / "live/mtkdebuglog-delta.log",
        "=== [2026-12-31T12:50:10+0800] Initial MtkDebugLog (1 lines) ===\n[0.542] mwx0: firmware loaded and ready\n",
    )
    write_text(d / "99-finish/mtkdebuglog.txt", "[0.542] mwx0: firmware loaded and ready\n")
    write_text(
        d / "live/kernel-wifi-stream.log",
        "2026-12-31 12:50:23.388 Df kernel[0] EXTERNAL: Set type=<APPLE80211_IOC_POWER> Int=<Infrastructure> isDriverAvailable=<0> res=<FAIL:-536870184:0xe00002d8> handler=1\n"
        "2026-12-31 12:50:23.390 E  airportd[111] Failed to set Wi-Fi power, returned error code -536870184\n",
    )
    write_text(
        d / "live/ping-1.1.1.1.log",
        "[2026-12-31T12:50:11+0800] seq=1 BIND_ERROR iface=en1 no_ipv4_address\n",
    )
    return d


def test_bash_syntax() -> None:
    res = subprocess.run(["/bin/bash", "-n", str(MONITOR)], capture_output=True, text=True)
    assert res.returncode == 0, f"bash -n failed: {res.stderr}"
    print("[PASS] bash -n tools/mt7902-live-monitor.sh")


def test_v2_summarizer(work: Path) -> None:
    fx = build_v2_fixture(work)
    raw_stream_before = (fx / "raw/kernel-wifi-stream.raw.log").read_bytes()

    res = subprocess.run(
        [sys.executable, "-B", str(SUMMARIZER), str(fx), "--write-events"],
        capture_output=True,
        text=True,
    )
    assert res.returncode == 0, f"summarizer failed: {res.stderr}\n{res.stdout}"

    digest_path = fx / "DIGEST.md"
    events_path = fx / "live/kernel-wifi-events.log"
    assert digest_path.is_file(), "DIGEST.md was not created"
    assert events_path.is_file(), "live/kernel-wifi-events.log was not created"
    # Raw archive untouched
    assert (fx / "raw/kernel-wifi-stream.raw.log").read_bytes() == raw_stream_before

    digest = digest_path.read_text(encoding="utf-8")
    digest_lines = digest.splitlines()
    events_lines = events_path.read_text(encoding="utf-8").splitlines()

    # Must stay compact despite 2460+ raw stream lines and 120 ping lines
    assert len(digest_lines) < 220, f"DIGEST.md too long: {len(digest_lines)} lines"
    assert len(events_lines) < 30, f"kernel-wifi-events.log failed to squash chatter: {len(events_lines)} lines"

    # Key diagnostic signals must be present
    for expected in (
        "B181F196-A4A5-33FE-BA89-AEBC6B21C06D",
        "mtk7902rxpath=1",
        "MTKWiFiRxNormalMCUPackets",
        "`0` | `37`",
        "MTKSysPMSuspends",
        "60x): BIND_ERROR iface=en1 no_ipv4_address",
        "50x): OK",
        "10x): Request timeout",
        "16 input packets with invalid channel",
        "[x3",
        "isDriverAvailable: 0 -> 1",
        "APPLE80211_IOC_CHANNELS_INFO",
        "FAIL:-536870184:0xe00002d8",
        "| 25 |",
        "chatter_dropped=2400L",
        "raw/kernel-wifi-stream.raw.log",
    ):
        assert expected in digest, f"Missing expected content in DIGEST.md: {expected!r}\n---\n{digest}"

    assert "[GET INTF NAME]" not in digest
    assert "APPLE80211_M_RSSI_CHANGED" not in digest
    print(f"[PASS] v2 summarizer ({len(digest_lines)} lines DIGEST.md, {len(events_lines)} lines filtered events from 2462 raw lines)")


def test_v1_compat(work: Path) -> None:
    fx = build_v1_fixture(work)
    res = subprocess.run(
        [sys.executable, "-B", str(SUMMARIZER), str(fx), "--write-events"],
        capture_output=True,
        text=True,
    )
    assert res.returncode == 0, f"v1 summarizer failed: {res.stderr}"
    digest = (fx / "DIGEST.md").read_text(encoding="utf-8")
    assert "MTKSysPMSuspends" in digest
    assert "APPLE80211_IOC_POWER" in digest
    assert "FAIL:-536870184:0xe00002d8" in digest
    assert "Failed to set Wi-Fi power" in digest
    # Startup-duplicated line must NOT be counted as session-new
    assert "new_during_run=0L" in digest, f"Expected new_during_run=0L in v1 digest:\n{digest}"
    print("[PASS] legacy v1 capture backward compatibility")


def test_mtkdebuglog_ring_wrap(work: Path) -> None:
    """Verify MtkDebugLog delta capture survives trailing newlines and ring wraps."""
    wrap_dir = work / "ring-wrap-test"
    wrap_dir.mkdir(parents=True, exist_ok=True)

    def make_ioreg_dump(lines: list[str]) -> str:
        # Mirror real ioreg output where MtkDebugLog ends with a trailing newline before the closing quote.
        body = "\n".join(lines) + "\n"
        return (
            '+-o AirportItlwm  <class AirportItlwm>\n'
            '    {\n'
            f'      "MtkDebugLog" = "{body}"\n'
            '      "MTKWiFiMCUTimeouts" = 0\n'
            '    }\n'
        )

    dump0 = wrap_dir / "dump0.txt"
    dump1 = wrap_dir / "dump1.txt"
    dump2 = wrap_dir / "dump2.txt"
    dump3 = wrap_dir / "dump3.txt"
    dump4 = wrap_dir / "dump4.txt"

    # Startup: 10 lines
    s0 = [f"[{i:03d}.000] mwx0: startup line {i}" for i in range(1, 11)]
    # Poll 1: normal growth (+3 lines -> 13 lines)
    s1 = s0 + [f"[01{i}.000] mwx0: normal growth {i}" for i in range(1, 4)]
    # Poll 2: ring wrap with fewer lines (drops lines 1..8, keeps 9..13, adds 4 wake lines -> 9 lines < 13)
    wake2 = [
        "[100.000] mwx0: full reset 2 start reason=0",
        "[100.050] mwx0: command 10 timeout (seq=4)",
        "[103.100] mwx0: full reset MT7902 stale misc=0x00000003; escalating to PCIe FLR",
        "[103.200] mwx0: full reset done rv=0",
    ]
    s2 = s1[8:] + wake2
    # Poll 3: ring wrap that ALSO grows past prev line count (drops 2 oldest, adds 6 new -> 13 lines > 9)
    burst3 = [f"[20{i}.000] mwx0: post-wrap burst {i}" for i in range(1, 7)]
    s3 = s2[2:] + burst3
    # Poll 4: ring wrap beyond anchor with 60 brand-new lines (must NOT truncate to 40)
    evicted4 = [f"[3{i:02d}.000] mwx0: evicted-anchor wake line {i}" for i in range(1, 61)]
    s4 = evicted4

    write_text(dump0, make_ioreg_dump(s0))
    write_text(dump1, make_ioreg_dump(s1))
    write_text(dump2, make_ioreg_dump(s2))
    write_text(dump3, make_ioreg_dump(s3))
    write_text(dump4, make_ioreg_dump(s4))

    # Extract function definitions from MONITOR up to start_ping_monitor and run them in bash 3.2
    monitor_src = MONITOR.read_text(encoding="utf-8")
    func_slice = monitor_src.split("extract_mtkdebuglog_from_file()", 1)[1].split("start_ping_monitor()", 1)[0]
    harness = wrap_dir / "run_wrap_harness.sh"
    write_text(
        harness,
        "#!/bin/bash\nset -euo pipefail\n"
        f"CURR_MTKLOG_FILE='{wrap_dir}/curr.txt'\n"
        f"MTKLOG_DELTA='{wrap_dir}/delta.log'\n"
        ": > \"$MTKLOG_DELTA\"\n"
        "PREV_MTKLOG_LINES=0\n"
        "PREV_MTKLOG_LAST=''\n"
        "MTKLOG_GREW=0\n"
        "extract_mtkdebuglog_from_file()" + func_slice + "\n"
        f"extract_mtkdebuglog_from_file '{dump0}' > '{wrap_dir}/startup.txt'\n"
        f"PREV_MTKLOG_LINES=\"$(wc -l < '{wrap_dir}/startup.txt' | tr -d ' ')\"\n"
        f"PREV_MTKLOG_LAST=\"$(mtklog_last_nonempty_line '{wrap_dir}/startup.txt')\"\n"
        "echo \"SEED lines=$PREV_MTKLOG_LINES last=$PREV_MTKLOG_LAST\"\n"
        f"poll_mtkdebuglog 'T1' '{dump1}'; echo \"P1 grew=$MTKLOG_GREW lines=$PREV_MTKLOG_LINES\"\n"
        f"poll_mtkdebuglog 'T1b' '{dump1}'; echo \"P1b grew=$MTKLOG_GREW lines=$PREV_MTKLOG_LINES\"\n"
        f"poll_mtkdebuglog 'T2' '{dump2}'; echo \"P2 grew=$MTKLOG_GREW lines=$PREV_MTKLOG_LINES\"\n"
        f"poll_mtkdebuglog 'T3' '{dump3}'; echo \"P3 grew=$MTKLOG_GREW lines=$PREV_MTKLOG_LINES\"\n"
        f"poll_mtkdebuglog 'T4' '{dump4}'; echo \"P4 grew=$MTKLOG_GREW lines=$PREV_MTKLOG_LINES\"\n",
    )

    res = subprocess.run(["/bin/bash", str(harness)], capture_output=True, text=True)
    assert res.returncode == 0, f"ring-wrap harness failed:\nstdout:\n{res.stdout}\nstderr:\n{res.stderr}"

    stdout_lines = res.stdout.strip().splitlines()
    assert stdout_lines[0] == "SEED lines=10 last=[010.000] mwx0: startup line 10", stdout_lines
    assert stdout_lines[1] == "P1 grew=3 lines=13", stdout_lines
    assert stdout_lines[2] == "P1b grew=0 lines=13", stdout_lines
    assert stdout_lines[3] == "P2 grew=4 lines=9", stdout_lines
    assert stdout_lines[4] == "P3 grew=6 lines=13", stdout_lines
    assert stdout_lines[5] == "P4 grew=60 lines=60", stdout_lines

    delta = (wrap_dir / "delta.log").read_text(encoding="utf-8")
    # Startup lines must never leak into delta
    assert "startup line 10" not in delta, delta
    # Every wake2, burst3, and all 60 evicted4 lines must be preserved
    for expected in (
        "[011.000] mwx0: normal growth 1",
        "[100.000] mwx0: full reset 2 start reason=0",
        "[100.050] mwx0: command 10 timeout (seq=4)",
        "[103.100] mwx0: full reset MT7902 stale misc=0x00000003; escalating to PCIe FLR",
        "[103.200] mwx0: full reset done rv=0",
        "[201.000] mwx0: post-wrap burst 1",
        "[206.000] mwx0: post-wrap burst 6",
        "[301.000] mwx0: evicted-anchor wake line 1",
        "[360.000] mwx0: evicted-anchor wake line 60",
    ):
        assert expected in delta, f"Missing expected line after ring wrap: {expected!r}\n---\n{delta}"
    # Unchanged poll T1b must not emit a header
    assert "=== [T1b]" not in delta, delta
    print("[PASS] MtkDebugLog ring-wrap & trailing-newline preservation")


def test_live_monitor_smoke(work: Path) -> None:
    out_dir = work / "live-smoke-session"
    proc = subprocess.Popen(
        [
            "/bin/bash",
            str(MONITOR),
            "--out",
            str(out_dir),
            "--no-log-stream",
            "--poll-interval",
            "1",
            "--ping-interval",
            "1",
            "--bind-wifi",
        ],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    try:
        # Wait until poll #1 completes (up to 15s)
        deadline = time.time() + 15.0
        while time.time() < deadline:
            if (out_dir / "live/events-timeline.log").is_file() and (out_dir / "live/events-timeline.log").stat().st_size > 0:
                break
            if proc.poll() is not None:
                break
            time.sleep(0.25)
        time.sleep(0.5)
        proc.send_signal(signal.SIGINT)
        stdout, stderr = proc.communicate(timeout=20)
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait()

    assert proc.returncode == 0, f"live monitor exited {proc.returncode}\nstderr:\n{stderr}\nstdout:\n{stdout}"
    required = [
        "DIGEST.md",
        "SUMMARY.txt",
        "00-startup/system-boot.txt",
        "00-startup/ioreg-paths.txt",
        "00-startup/ioreg-properties.txt",
        "00-startup/network-wifi.txt",
        "99-finish/system-finish.txt",
        "99-finish/ioreg-paths.txt",
        "99-finish/ioreg-properties.txt",
        "99-finish/ioreg-properties-startup-vs-finish.diff",
        "99-finish/network-wifi.txt",
        "live/events-timeline.log",
        "live/kernel-wifi-events.log",
        "raw/00-startup-network-full.txt",
        "raw/99-finish-network-full.txt",
        "raw/wifi-driver-timeline.raw.log",
        "raw/kernel-wifi-stream.raw.log",
    ]
    for rel in required:
        assert (out_dir / rel).is_file(), f"Missing expected output file: {rel}"

    # Internal state files must not clutter live/
    leaked_state = list((out_dir / "live").glob("state-*"))
    assert not leaked_state, f"State files leaked into live/: {leaked_state}"

    summary = (out_dir / "SUMMARY.txt").read_text(encoding="utf-8")
    assert "AGENT DIGEST:" in summary and "DIGEST.md" in summary
    digest = (out_dir / "DIGEST.md").read_text(encoding="utf-8")
    assert "# MT7902 Capture Digest" in digest
    print(f"[PASS] live monitor smoke run ({len(digest.splitlines())} lines DIGEST.md, exit=0)")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--work-dir", type=Path, default=None, help="Directory to retain test artifacts in")
    args = parser.parse_args()

    if args.work_dir is not None:
        work = args.work_dir.resolve()
        work.mkdir(parents=True, exist_ok=True)
    else:
        work = Path(tempfile.mkdtemp(prefix="mt7902-monitor-test-"))

    test_bash_syntax()
    test_v2_summarizer(work)
    test_v1_compat(work)
    test_mtkdebuglog_ring_wrap(work)
    test_live_monitor_smoke(work)
    print(f"ALL PASS (artifacts retained in {work})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
