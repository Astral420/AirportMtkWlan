#!/usr/bin/env python3
"""Summarize an AirportMtkWlan / MT7902 Bluetooth live-monitor capture into DIGEST.md.

Reads the two-tier Bluetooth capture directory (00-startup/, live/, 99-finish/, raw/),
never modifies or deletes existing capture artifacts, and with --write-events emits
repeat-squashed live/bt-stack-events.log and parsed live/hci-wire-events.log.
"""

from __future__ import annotations

import argparse
from collections import OrderedDict
from pathlib import Path
import re
import struct
import sys
from typing import Dict, List, Optional, Sequence, Tuple


# Standard Bluetooth SIG + MediaTek WMT + Apple vendor HCI opcodes
HCI_OPCODE_NAMES: Dict[int, str] = {
    0x0401: "Inquiry",
    0x0402: "Inquiry Cancel",
    0x0405: "Create Connection",
    0x0406: "Disconnect",
    0x0409: "Accept Connection Request",
    0x040B: "Link Key Request Reply",
    0x040C: "Link Key Request Negative Reply",
    0x0419: "Remote Name Request",
    0x0C01: "Set Event Mask",
    0x0C03: "Reset",
    0x0C05: "Set Event Filter",
    0x0C13: "Change Local Name",
    0x0C14: "Read Local Name",
    0x0C1A: "Write Scan Enable",
    0x0C24: "Write Class of Device",
    0x0C33: "Host Buffer Size",
    0x0C52: "Write Extended Inquiry Response",
    0x0C56: "Write Simple Pairing Mode",
    0x0C58: "Write Inquiry Mode",
    0x0C63: "Set Event Mask Page 2",
    0x0C6D: "Write LE Host Support",
    0x1001: "Read Local Version Info",
    0x1002: "Read Local Supported Commands",
    0x1003: "Read Local Supported Features",
    0x1004: "Read Local Extended Features",
    0x1005: "Read Buffer Size",
    0x1009: "Read BD_ADDR",
    0x1405: "Read RSSI",
    0x1407: "Read Clock",
    0x2001: "LE Set Event Mask",
    0x2002: "LE Read Buffer Size",
    0x2003: "LE Read Local Supported Features",
    0x2005: "LE Set Random Address",
    0x2006: "LE Set Advertising Params",
    0x2007: "LE Read Adv Channel Tx Power",
    0x2008: "LE Set Advertising Data",
    0x2009: "LE Set Scan Response Data",
    0x200A: "LE Set Advertising Enable",
    0x200B: "LE Set Scan Parameters",
    0x200C: "LE Set Scan Enable",
    0x200D: "LE Create Connection",
    0x200E: "LE Create Connection Cancel",
    0x200F: "LE Read Accept List Size",
    0x2010: "LE Clear Accept List",
    0x2011: "LE Add Device to Accept List",
    0x2013: "LE Connection Update",
    0x2016: "LE Read Remote Features",
    0x2018: "LE Encrypt",
    0x2019: "LE Start Encryption",
    0x201C: "LE Read Supported States",
    0x2022: "LE Set Data Length",
    0x2027: "LE Add Device to Resolving List",
    0x2029: "LE Clear Resolving List",
    0x202D: "LE Set Address Resolution Enable",
    0x202F: "LE Read Max Data Length",
    0x2031: "LE Set Default PHY",
    0x2032: "LE Set PHY",
    0x2035: "LE Set Adv Set Random Address",
    0x2036: "LE Set Ext Adv Params",
    0x2037: "LE Set Ext Adv Data",
    0x2038: "LE Set Ext Scan Response Data",
    0x2039: "LE Set Ext Adv Enable",
    0x203A: "LE Read Max Adv Data Length",
    0x203B: "LE Read Num Supported Adv Sets",
    0x203C: "LE Remove Adv Set",
    0x203D: "LE Clear Adv Sets",
    0x2041: "LE Set Ext Scan Params",
    0x2042: "LE Set Ext Scan Enable",
    0x2043: "LE Ext Create Connection",
    0x2085: "LE Ext Create Connection V2",
    0xFC6F: "MTK WMT",
    0xFD53: "Apple Vendor Multi-Adv",
    0xFD54: "Apple Vendor Scan Enh",
}

WMT_OP_NAMES: Dict[int, str] = {
    0x01: "PATCH_DWNLD",
    0x06: "FUNC_CTRL",
    0x17: "SEMAPHORE",
}

HCI_ERROR_NAMES: Dict[int, str] = {
    0x00: "Success",
    0x01: "Unknown HCI Command",
    0x02: "Unknown Connection ID",
    0x03: "Hardware Failure",
    0x04: "Page Timeout",
    0x05: "Authentication Failure",
    0x0C: "Command Disallowed",
    0x11: "Unsupported Feature/Param",
    0x12: "Invalid HCI Command Params",
    0x1F: "Unspecified Error",
    0x42: "Unknown Advertising Identifier",
}

PKLG_TYPE_NAMES: Dict[int, str] = {
    0x00: "HCI_CMD",
    0x01: "HCI_EVT",
    0x02: "ACL_OUT",
    0x03: "ACL_IN",
    0x04: "SCO_OUT",
    0x05: "SCO_IN",
    0x08: "SCO_OUT",
    0x09: "SCO_IN",
    0xFE: "NOTE",
    0xFF: "SYSLOG",
}

TRACKED_PROP_KEYS = {
    "idVendor",
    "idProduct",
    "bcdDevice",
    "locationID",
    "PortNum",
    "FirmwareLoaded",
    "MtkBtFwStatus",
    "MtkBtFwResetAttempts",
    "fw_name",
    "CFBundleVersion",
    "Address",
    "BluetoothAddress",
    "PowerState",
    "ControllerPowerState",
    "Powered",
    "Transport",
    "port-status",
    "kPortStatConnectCount",
    "kPortStatResetCount",
    "PortPowered",
    "PortEnabled",
}
IDENTITY_PROP_KEYS = {
    "idVendor",
    "idProduct",
    "FirmwareLoaded",
    "MtkBtFwStatus",
    "MtkBtFwResetAttempts",
    "fw_name",
    "Address",
    "BluetoothAddress",
    "Transport",
}

TS_PREFIX_RE = re.compile(
    r"^(?:\[)?(\d{4}-\d{2}-\d{2}[T ]\d{2}:\d{2}:\d{2}(?:\.\d+)?(?:[+-]\d{4})?|\d{2}:\d{2}:\d{2}(?:\.\d+)?)(?:\])?\s*"
)

# Log filters
BT_STACK_NOISE_RE = re.compile(
    r"(rssiUpdate|batteryLevelChanged|deviceRSSI|metrics.*heartbeat|logPeriodicStats|"
    r"CBUUID.*cached|BLEAdvertiser.*tick|advertisingPowerLevel)",
    re.IGNORECASE,
)
BT_STACK_ERR_RE = re.compile(
    r"(\berr(or)?\b|\bfail(ed|ure)?\b|timeout|timed out|sigbus|crash|restart bit|"
    r"STATUS\s+(?:1205|3601)|command disallowed|reason\s+654|0xFFFF|"
    r"Failed to read BT clock|kIOReturn|-53687\d+|abort|panic|rejected|denied|exited|zombie)",
    re.IGNORECASE,
)
BT_STACK_KEY_RE = re.compile(
    r"(AirportMtkBt|MtkBt|IOBluetooth|\[BAM\]|\[CS\]|\[PATCH\]|bluetoothd|BlueTool|"
    r"Wake reason|Sleep cause|Previous sleep|IOUSBHost|3596|3568|"
    r"Found_USB_Dongle|FindTransportType|BTDeviceDestroy|OI_HciIfc_Init|"
    r"A2DP|AAC-LC|AAC-ELD|AirDrop|Continuity|AWDL|ExtAdv|SRS_7922)",
    re.IGNORECASE,
)

BTFW_MILESTONE_RE = re.compile(
    r"(probe|vendorID=|dev_id=|fw_version=|firmware file|Found device firmware|"
    r"HW/SW Version|section \d+/\d+|WMT op=|FUNC_CTRL|HCI verify|HCI handoff verified|"
    r"LE 2M PHY|LE Set Default PHY|subsystemReset|re-enumerate|setup complete|"
    r"BT shutdown|systemWillShutdown|Driver Start|Driver Stop)",
    re.IGNORECASE,
)
BTFW_ERROR_RE = re.compile(
    r"(\berr(or)?\b|\bfail(ed|ure)?\b|timeout|timed out|invalid|unexpected|wrong|"
    r"rejected|unsupported|too short|too small|exhausted|not found|uncompress|"
    r"could not open|reset-for-reenum|attempt=[1-9])",
    re.IGNORECASE,
)

BTPATCH_MILESTONE_RE = re.compile(
    r"(interface published|remapped to|\[BAM\]|\[PATCH\]|\[CS\]|HCI op=|DIAG op=|"
    r"Replayed 0x2035|Sent 0x2005|LE event mask|Patched bluetoothd|Patched BlueTool)",
    re.IGNORECASE,
)
BTPATCH_ERROR_RE = re.compile(
    r"(\berr(or)?\b|\bfail(ed|ure)?\b|warning|skipping route|timeout|invalid|"
    r"no VID/PID|ret=0x[1-9a-f]|ret=-(?!0\b))",
    re.IGNORECASE,
)

# HCI opcode extraction patterns
HCI_OP_LOG_RE = re.compile(
    r"\b(?:HCI|DIAG)\s+op=0x([0-9a-fA-F]{4})\b|"
    r"\bHCI\s+(?:verify\s+send\s+op=|handoff\s+(?:command|event|completion(?:\s+for)?)\s+)(?:0x)?([0-9a-fA-F]{4})\b|"
    r"\bopcode[:=\s]+0x([0-9a-fA-F]{4})\b|"
    r"\bSent\s+0x([0-9a-fA-F]{4})\b|"
    r"\bReplayed\s+0x([0-9a-fA-F]{4})\b",
    re.IGNORECASE,
)
HCI_ERR_RE = re.compile(
    r"(\bfail(ed|ure)?\b|timeout|timed out|disallowed|0x0c\b|0x42\b|"
    r"STATUS\s+(?:1205|3601)|status=0x0?[1-9a-f]|ret=0x[1-9a-f]|"
    r"invalid hci|error\s+(?:code\s+)?(?:0x[1-9a-f]|-?\d*[1-9]\d*))",
    re.IGNORECASE,
)
WMT_STATUS_RE = re.compile(
    r"WMT\s+op=0x([0-9a-fA-F]{2})(?:\s+->\s+status=(\d+)\s+evtLen=(\d+))?",
    re.IGNORECASE,
)
WMT_SHUTDOWN_RE = re.compile(r"BT shutdown FUNC_CTRL reply:\s*ack=(\d+)\s+rv=(0x[0-9a-fA-F]+)\s+len=(\d+)")
HEX_OPCODE_IN_LINE_RE = re.compile(r"\b(0x(?:0c03|1001|1009|fc6f|20[0-9a-f]{2}|fd5[0-9a-f]))\b", re.IGNORECASE)


def read_text(path: Optional[Path]) -> str:
    if path is None or not path.is_file():
        return ""
    return path.read_text(encoding="utf-8", errors="replace")


def read_lines(path: Optional[Path]) -> List[str]:
    text = read_text(path)
    return text.splitlines() if text else []


def first_existing(paths: Sequence[Path]) -> Optional[Path]:
    for p in paths:
        if p.is_file():
            return p
    return None


def human_bytes(n: int) -> str:
    if n < 1024:
        return f"{n} B"
    if n < 1024 * 1024:
        return f"{n / 1024:.1f} KB"
    return f"{n / (1024 * 1024):.2f} MB"


def short_ts(raw_ts: str) -> str:
    m = re.search(r"(\d{2}:\d{2}:\d{2}(?:\.\d+)?)", raw_ts)
    return m.group(1) if m else raw_ts


def opcode_label(op: int) -> str:
    return HCI_OPCODE_NAMES.get(op, f"Opcode 0x{op:04X}")


def fmt_usb_id(raw: str) -> str:
    s = raw.strip().strip('"').rstrip(",")
    if not s or s in ("(absent)", "NONE", "?"):
        return s or "(absent)"
    if s.lower().startswith("0x"):
        try:
            return f"0x{int(s, 16):04X}"
        except ValueError:
            return s
    try:
        return f"0x{int(s):04X} ({s})"
    except ValueError:
        return s


def normalize_for_squash(line: str) -> str:
    s = TS_PREFIX_RE.sub("", line.strip())
    s = re.sub(r"\b0x[0-9a-fA-F]+\b", "0x#", s)
    s = re.sub(r"\b\d+\.\d+\b", "#.#", s)
    s = re.sub(r"\b\d+\b", "#", s)
    return s


def squash_lines(lines: Sequence[str], max_unique_out: Optional[int] = None) -> Tuple[List[str], int]:
    order: List[str] = []
    counts: Dict[str, int] = {}
    first_sample: Dict[str, str] = {}
    last_sample: Dict[str, str] = {}

    for line in lines:
        s = line.strip()
        if not s:
            continue
        key = normalize_for_squash(s)
        if key not in counts:
            order.append(key)
            counts[key] = 1
            first_sample[key] = s
            last_sample[key] = s
        else:
            counts[key] += 1
            last_sample[key] = s

    out: List[str] = []
    for key in order:
        c = counts[key]
        sample = first_sample[key]
        if c == 1:
            out.append(sample)
        else:
            last_ts = ""
            m_last = TS_PREFIX_RE.match(last_sample[key])
            if m_last:
                last_ts = f", last {short_ts(m_last.group(1))}"
            out.append(f"{sample}  [x{c}{last_ts}]")

    omitted = 0
    if max_unique_out is not None and len(out) > max_unique_out:
        head = max_unique_out // 2
        tail = max_unique_out - head
        omitted = len(out) - max_unique_out
        out = out[:head] + [f"... ({omitted} grouped lines omitted; see full file) ..."] + out[-tail:]
    return out, omitted


def parse_system_info(path: Optional[Path]) -> Dict[str, object]:
    lines = read_lines(path)
    info: Dict[str, object] = {
        "timestamp": "",
        "host": "",
        "macos": "",
        "boot_time": "",
        "wake_time": "",
        "boot_args": "",
        "kexts": [],
        "classes": OrderedDict(),
    }
    in_kexts = False
    in_classes = False
    prod_ver = ""
    build_ver = ""
    for line in lines:
        s = line.strip()
        if s.startswith("=== Timestamp:"):
            info["timestamp"] = s.replace("=== Timestamp:", "").strip(" =")
            in_kexts = in_classes = False
        elif s.startswith("Host:"):
            info["host"] = s.split(":", 1)[1].strip()
        elif s.startswith("ProductVersion:"):
            prod_ver = s.split(":", 1)[1].strip()
        elif s.startswith("BuildVersion:"):
            build_ver = s.split(":", 1)[1].strip()
        elif s.startswith("Boot time:"):
            info["boot_time"] = s.split(":", 1)[1].strip()
        elif s.startswith("Wake time:"):
            info["wake_time"] = s.split(":", 1)[1].strip()
        elif s.startswith("Boot args:"):
            ba = s.split(":", 1)[1].strip()
            ba = re.sub(r"^boot-args\s+", "", ba)
            info["boot_args"] = ba
        elif s.startswith("=== Loaded BT") or s.startswith("=== Loaded Wi-Fi"):
            in_kexts = True
            in_classes = False
        elif s.startswith("=== IOClass Counts"):
            in_classes = True
            in_kexts = False
        elif s.startswith("==="):
            in_kexts = in_classes = False
        elif in_kexts and s and not s.startswith("("):
            info["kexts"].append(s)  # type: ignore[union-attr]
        elif in_classes and s:
            parts = s.split()
            if len(parts) >= 2:
                info["classes"][parts[0]] = parts[-1]  # type: ignore[index]
    if prod_ver:
        info["macos"] = f"{prod_ver} ({build_ver})" if build_ver else prod_ver
    return info


def parse_bt_stack_snapshot(path: Optional[Path]) -> Dict[str, object]:
    lines = read_lines(path)
    out: Dict[str, object] = {
        "nvram": OrderedDict(),
        "daemons": OrderedDict(),
        "sp_fields": OrderedDict(),
    }
    section = ""
    for line in lines:
        s = line.strip()
        if s.startswith("=== ") and s.endswith(" ==="):
            section = s.strip("= ").lower()
            continue
        if not s:
            continue
        if "nvram" in section:
            parts = s.split(None, 1)
            if len(parts) == 2:
                out["nvram"][parts[0]] = parts[1].strip()  # type: ignore[index]
        elif "daemon" in section:
            m = re.match(r"^([A-Za-z0-9_.-]+)\s+pid=(.+)$", s)
            if m:
                out["daemons"][m.group(1)] = m.group(2).strip()  # type: ignore[index]
        elif "spbluetoothdatatype" in section:
            if ":" in s:
                k, v = s.split(":", 1)
                k = k.strip()
                v = v.strip()
                if v and k not in out["sp_fields"]:  # type: ignore[operator]
                    out["sp_fields"][k] = v  # type: ignore[index]
    return out


def parse_ioreg_properties(path: Optional[Path]) -> OrderedDict:
    props: OrderedDict = OrderedDict()
    prop_re = re.compile(r'"([^"]+)"\s*=\s*(.+)$')
    for line in read_lines(path):
        s = line.strip()
        if s.startswith("port="):
            props["XHCI_PortStatus"] = s
            continue
        m = prop_re.search(line)
        if not m:
            continue
        key, val = m.group(1), m.group(2).strip().rstrip(",")
        if key in ("MtkBtFwLog", "MtkBtPatcherLog", "MtkDebugLog"):
            continue
        if key in TRACKED_PROP_KEYS or key.startswith("MtkBt"):
            if key not in props or (props[key] in ("", '""', "<>") and val):
                props[key] = val
    return props


def parse_xhci_port(path: Optional[Path]) -> str:
    for line in read_lines(path):
        s = line.strip()
        if s.startswith("port="):
            return s
    return ""


def parse_timeline(path: Optional[Path]) -> Dict[str, object]:
    lines = read_lines(path)
    blocks: List[Dict[str, str]] = []
    cur: Optional[Dict[str, str]] = None
    hdr_re = re.compile(r"^===\s+\[([^\]]+)\]\s+Poll\s+#(\d+)(?:\s+\(([^)]+)\))?\s+===")

    for line in lines:
        s = line.strip()
        m = hdr_re.match(s)
        if m:
            if cur:
                blocks.append(cur)
            cur = {"ts": short_ts(m.group(1)), "poll": m.group(2), "reason": m.group(3) or ""}
            continue
        if cur is None or not s:
            continue
        if s.startswith("daemons:"):
            cur["daemons"] = s.split(":", 1)[1].strip()
        elif s.startswith("usb:"):
            cur["usb"] = s.split(":", 1)[1].strip()
        elif s.startswith("xhci:"):
            cur["xhci"] = s.split(":", 1)[1].strip()
        elif s.startswith("iobt:"):
            cur["iobt"] = s.split(":", 1)[1].strip()
        elif s.startswith("ioreg_changed="):
            cur["ioreg"] = s
        elif s.startswith("power_event:"):
            cur["power_event"] = s.split(":", 1)[1].strip()
    if cur:
        blocks.append(cur)

    btd_pids: List[Tuple[str, str]] = []
    btd_restarts: List[str] = []
    sleep_wakes: List[str] = []
    transitions: List[str] = []
    prev_btd: Optional[str] = None
    prev_sig: Optional[Tuple[str, ...]] = None

    for idx, b in enumerate(blocks):
        daemons = b.get("daemons", "")
        m_pid = re.search(r"bluetoothd=([^\s]+)", daemons)
        btd_pid = m_pid.group(1) if m_pid else "?"
        if not btd_pids or btd_pids[-1][1] != btd_pid:
            btd_pids.append((b["ts"], btd_pid))
        if prev_btd is not None and prev_btd != btd_pid:
            if prev_btd != "ABSENT" and btd_pid != "ABSENT":
                btd_restarts.append(f"[{b['ts']}] poll #{b['poll']}: bluetoothd PID {prev_btd} -> {btd_pid}")
            elif btd_pid == "ABSENT":
                btd_restarts.append(f"[{b['ts']}] poll #{b['poll']}: bluetoothd exited (was PID {prev_btd})")
            elif prev_btd == "ABSENT":
                btd_restarts.append(f"[{b['ts']}] poll #{b['poll']}: bluetoothd started (PID {btd_pid})")
        prev_btd = btd_pid

        pe = b.get("power_event", "")
        if pe:
            sleep_wakes.append(f"[{b['ts']}] poll #{b['poll']}: {pe}")

        sig = (btd_pid, b.get("usb", ""), b.get("iobt", ""), b.get("xhci", ""), pe)
        is_edge = idx == 0 or idx == len(blocks) - 1
        if is_edge or sig != prev_sig or "ioreg_changed=YES" in b.get("ioreg", ""):
            transitions.append(
                f"#{b['poll']} [{b['ts']}] btd={btd_pid} | {b.get('usb', '')} | "
                f"{b.get('iobt', '')} | {b.get('xhci', '')}"
                + (f" | POWER={pe}" if pe else "")
            )
        prev_sig = sig

    if len(transitions) > 30:
        transitions = transitions[:15] + [f"... ({len(transitions) - 29} transitions omitted) ..."] + transitions[-14:]

    return {
        "poll_count": len(blocks),
        "btd_pids": btd_pids,
        "btd_restarts": btd_restarts,
        "sleep_wakes": sleep_wakes,
        "transitions": transitions,
    }


def parse_ioreg_changes(path: Optional[Path]) -> Tuple[int, List[str]]:
    lines = read_lines(path)
    change_count = 0
    highlights: List[str] = []
    for line in lines:
        if line.startswith("=== ["):
            change_count += 1
            highlights.append(f"**{line.strip('= ')}**")
        elif (line.startswith("+") or line.startswith("-")) and not (line.startswith("+++") or line.startswith("---")):
            if len(highlights) < 35:
                highlights.append(f"  `{line[:140]}`")
    return change_count, highlights


def combine_ring_log(
    startup_path: Optional[Path],
    delta_path: Optional[Path],
    finish_path: Optional[Path],
    milestone_re: re.Pattern[str],
    error_re: re.Pattern[str],
) -> Dict[str, object]:
    startup_lines = [l for l in read_lines(startup_path) if l.strip()]
    finish_lines = [l for l in read_lines(finish_path) if l.strip()]
    delta_raw = [l for l in read_lines(delta_path) if l.strip() and not l.startswith("=== [")]

    # Preserve true line multiplicity (so repeated HCI opcodes & post-wake events are counted accurately).
    if delta_raw:
        session_new = list(delta_raw)
        combined = list(startup_lines) + list(delta_raw)
    else:
        # Derive post-startup tail from finish_lines when no delta log was recorded.
        overlap = 0
        if startup_lines and finish_lines:
            max_ov = min(len(startup_lines), len(finish_lines))
            for k in range(max_ov, 0, -1):
                if startup_lines[-k:] == finish_lines[:k]:
                    overlap = k
                    break
        session_new = finish_lines[overlap:]
        combined = list(startup_lines) + list(session_new)

    milestones, _ = squash_lines([l for l in combined if milestone_re.search(l)], max_unique_out=40)
    errors, _ = squash_lines([l for l in combined if error_re.search(l)], max_unique_out=30)
    new_squashed, _ = squash_lines(session_new, max_unique_out=35)

    return {
        "startup_count": len(startup_lines),
        "finish_count": len(finish_lines),
        "new_count": len(session_new),
        "combined": combined,
        "milestones": milestones,
        "errors": errors,
        "session_new": new_squashed,
    }


def parse_pklg_file(path: Path) -> Dict[str, object]:
    """Parse Apple PacketLogger (.pklg) big-endian binary format safely.

    Record layout:
      4B big-endian length (excludes these 4 bytes)
      8B big-endian timestamp
      1B packet type (0x00=HCI_CMD, 0x01=HCI_EVT, 0x02=ACL_OUT, 0x03=ACL_IN, ...)
      (length - 9) bytes payload
    """
    data = path.read_bytes()
    off = 0
    total = len(data)
    type_counts: Dict[str, int] = OrderedDict()
    opcodes: List[Tuple[int, bool, str]] = []  # (opcode, is_error, detail)
    evt_errors: List[str] = []
    truncated = False
    records = 0

    while off + 4 <= total:
        (rec_len,) = struct.unpack_from(">I", data, off)
        if rec_len < 9 or off + 4 + rec_len > total:
            truncated = True
            break
        (_ts, ptype) = struct.unpack_from(">QB", data, off + 4)
        payload = data[off + 13 : off + 4 + rec_len]
        off += 4 + rec_len
        records += 1

        tname = PKLG_TYPE_NAMES.get(ptype, f"TYPE_0x{ptype:02X}")
        type_counts[tname] = type_counts.get(tname, 0) + 1

        if ptype == 0x00 and len(payload) >= 2:
            (op,) = struct.unpack_from("<H", payload, 0)
            opcodes.append((op, False, "pklg_cmd"))
        elif ptype == 0x01 and len(payload) >= 2:
            evt_code = payload[0]
            if evt_code == 0x0E and len(payload) >= 6:
                (op,) = struct.unpack_from("<H", payload, 3)
                status = payload[5]
                if status != 0:
                    err_name = HCI_ERROR_NAMES.get(status, f"0x{status:02X}")
                    opcodes.append((op, True, f"cmd_complete status=0x{status:02X} ({err_name})"))
                    evt_errors.append(
                        f"HCI_EVT CmdComplete op=0x{op:04X} ({opcode_label(op)}) status=0x{status:02X} ({err_name})"
                    )
            elif evt_code == 0x0F and len(payload) >= 6:
                status = payload[2]
                (op,) = struct.unpack_from("<H", payload, 4)
                if status != 0:
                    err_name = HCI_ERROR_NAMES.get(status, f"0x{status:02X}")
                    opcodes.append((op, True, f"cmd_status status=0x{status:02X} ({err_name})"))
                    evt_errors.append(
                        f"HCI_EVT CmdStatus op=0x{op:04X} ({opcode_label(op)}) status=0x{status:02X} ({err_name})"
                    )

    return {
        "file": path.name,
        "bytes": total,
        "records": records,
        "truncated": truncated,
        "type_counts": type_counts,
        "opcodes": opcodes,
        "evt_errors": evt_errors,
    }


def analyze_hci_wire(
    stream_path: Optional[Path],
    fw_lines: Sequence[str],
    patch_lines: Sequence[str],
    pklg_dir: Optional[Path],
    events_out: Optional[Path] = None,
) -> Dict[str, object]:
    # op -> {"count": int, "errors": int, "sources": set, "first": str, "last": str}
    op_table: Dict[int, Dict[str, object]] = OrderedDict()
    wmt_ops: Dict[Tuple[int, str], int] = OrderedDict()
    hci_errors: List[str] = []
    parsed_event_lines: List[str] = []
    stream_raw_lines = read_lines(stream_path)

    def record_op(op: int, src: str, ts: str = "", is_err: bool = False) -> None:
        entry = op_table.get(op)
        if entry is None:
            op_table[op] = {
                "count": 1,
                "errors": 1 if is_err else 0,
                "sources": {src},
                "first": ts,
                "last": ts,
            }
        else:
            entry["count"] = int(entry["count"]) + 1
            if is_err:
                entry["errors"] = int(entry["errors"]) + 1
            entry["sources"].add(src)  # type: ignore[union-attr]
            if ts:
                if not entry["first"]:
                    entry["first"] = ts
                entry["last"] = ts

    def scan_lines(lines: Sequence[str], src: str, emit_parsed: bool) -> None:
        for line in lines:
            s = line.strip()
            if not s or s.startswith("#") or s.startswith("Filtering the log data"):
                continue
            m_ts = TS_PREFIX_RE.match(s)
            ts = short_ts(m_ts.group(1)) if m_ts else ""
            is_err = bool(HCI_ERR_RE.search(s))
            matched_any_op = False
            decoded_tags: List[str] = []

            for m_op in HCI_OP_LOG_RE.finditer(s):
                hx = next((g for g in m_op.groups() if g is not None), None)
                if hx:
                    op = int(hx, 16)
                    record_op(op, src, ts=ts, is_err=is_err)
                    matched_any_op = True
                    decoded_tags.append(f"0x{op:04X}={opcode_label(op)}")

            if not matched_any_op:
                for m_hx in HEX_OPCODE_IN_LINE_RE.finditer(s):
                    op = int(m_hx.group(1), 16)
                    record_op(op, src, ts=ts, is_err=is_err)
                    matched_any_op = True
                    decoded_tags.append(f"0x{op:04X}={opcode_label(op)}")

            m_wmt = WMT_STATUS_RE.search(s)
            if m_wmt:
                wop = int(m_wmt.group(1), 16)
                wstatus = m_wmt.group(2) if m_wmt.group(2) is not None else "sent"
                wmt_ops[(wop, wstatus)] = wmt_ops.get((wop, wstatus), 0) + 1
                wname = WMT_OP_NAMES.get(wop, f"0x{wop:02X}")
                decoded_tags.append(f"WMT:{wname}={wstatus}")
            elif WMT_SHUTDOWN_RE.search(s):
                ms = WMT_SHUTDOWN_RE.search(s)
                assert ms is not None
                wmt_ops[(0x06, f"shutdown_ack={ms.group(1)}")] = wmt_ops.get((0x06, f"shutdown_ack={ms.group(1)}"), 0) + 1

            if is_err:
                hci_errors.append(f"[{src}] {s}")

            if emit_parsed:
                tag_str = f"  [{', '.join(dict.fromkeys(decoded_tags))}]" if decoded_tags else ""
                parsed_event_lines.append(f"{s}{tag_str}")

    scan_lines(stream_raw_lines, "hci_stream", emit_parsed=True)
    scan_lines(patch_lines, "MtkBtPatcherLog", emit_parsed=False)
    scan_lines(fw_lines, "MtkBtFwLog", emit_parsed=False)

    # Binary PKLG files in raw/hci-pklg/
    pklg_summaries: List[Dict[str, object]] = []
    if pklg_dir is not None and pklg_dir.is_dir():
        for pf in sorted(pklg_dir.iterdir()):
            if pf.is_file() and pf.suffix.lower() == ".pklg":
                ps = parse_pklg_file(pf)
                pklg_summaries.append(ps)
                for op, is_err, _detail in ps["opcodes"]:  # type: ignore[union-attr]
                    record_op(op, f"pklg:{pf.name}", is_err=is_err)
                for er in ps["evt_errors"]:  # type: ignore[union-attr]
                    hci_errors.append(f"[pklg:{pf.name}] {er}")

    squashed_events, _ = squash_lines(parsed_event_lines, max_unique_out=None)
    if events_out is not None:
        events_out.parent.mkdir(parents=True, exist_ok=True)
        header = [
            "# Parsed & repeat-squashed HCI wire events",
            f"# Source: {stream_path.name if stream_path else 'none'} ({len(stream_raw_lines)} raw lines -> {len(parsed_event_lines)} kept -> {len(squashed_events)} grouped)",
            "",
        ]
        events_out.write_text("\n".join(header + squashed_events) + "\n", encoding="utf-8")

    err_squashed, _ = squash_lines(hci_errors, max_unique_out=30)

    return {
        "raw_stream_lines": len(stream_raw_lines),
        "kept_stream_lines": len(parsed_event_lines),
        "grouped_stream_lines": len(squashed_events),
        "op_table": op_table,
        "wmt_ops": wmt_ops,
        "hci_errors": err_squashed,
        "hci_error_count": len(hci_errors),
        "pklg_summaries": pklg_summaries,
    }


def analyze_bt_stack_stream(
    stream_path: Optional[Path],
    events_out: Optional[Path] = None,
) -> Dict[str, object]:
    raw_lines = read_lines(stream_path)
    total_raw = len(raw_lines)
    filtered_noise = 0
    filtered_events: List[str] = []
    errors: List[str] = []
    key_lines: List[str] = []

    for line in raw_lines:
        s = line.strip()
        if not s or s.startswith("#") or s.startswith("Filtering the log data"):
            continue
        if BT_STACK_NOISE_RE.search(s):
            filtered_noise += 1
            continue
        is_err = bool(BT_STACK_ERR_RE.search(s))
        is_key = bool(BT_STACK_KEY_RE.search(s))
        if is_err or is_key:
            filtered_events.append(s)
            if is_err:
                errors.append(s)
            elif is_key:
                key_lines.append(s)

    squashed_events, _ = squash_lines(filtered_events, max_unique_out=None)
    if events_out is not None:
        events_out.parent.mkdir(parents=True, exist_ok=True)
        header = [
            "# Filtered & repeat-squashed Bluetooth stack/daemon events",
            f"# Source: {stream_path.name if stream_path else 'none'} ({total_raw} raw lines -> {len(filtered_events)} kept -> {len(squashed_events)} grouped; {filtered_noise} chatter lines dropped)",
            "",
        ]
        events_out.write_text("\n".join(header + squashed_events) + "\n", encoding="utf-8")

    err_squashed, _ = squash_lines(errors, max_unique_out=30)
    key_squashed, _ = squash_lines(key_lines, max_unique_out=35)
    return {
        "total_raw": total_raw,
        "filtered_noise": filtered_noise,
        "kept_events": len(filtered_events),
        "grouped_events": len(squashed_events),
        "errors": err_squashed,
        "key_lines": key_squashed,
    }


def detect_bam_remap(props_start: OrderedDict, props_end: OrderedDict, patch_lines: Sequence[str]) -> str:
    vid0 = fmt_usb_id(props_start.get("idVendor", ""))
    pid0 = fmt_usb_id(props_start.get("idProduct", ""))
    vid1 = fmt_usb_id(props_end.get("idVendor", ""))
    pid1 = fmt_usb_id(props_end.get("idProduct", ""))
    log_remaps = [l for l in patch_lines if "remapped to" in l.lower() or "[bam] remapped" in l.lower()]

    if "0x13D3" in vid1 and "0x3568" in pid1:
        if "0x3596" in pid0:
            return "REMAPPED (0x13D3:0x3596 -> 0x13D3:0x3568 BAM SRS_7922)"
        return "BAM-REMAPPED (0x13D3:0x3568 SRS_7922)"
    if log_remaps:
        return f"REMAPPED ({log_remaps[-1].strip()})"
    if "0x13D3" in vid1 and "0x3596" in pid1:
        return "RAW MT7902 (0x13D3:0x3596, NOT remapped)"
    if vid1 not in ("(absent)", "") and pid1 not in ("(absent)", ""):
        return f"{vid1}:{pid1}"
    return "(not detected)"


def build_file_index(session_dir: Path) -> Tuple[List[str], List[str]]:
    primary: List[str] = []
    raw_files: List[str] = []
    state_count = 0
    state_bytes = 0

    for p in sorted(session_dir.rglob("*")):
        if not p.is_file():
            continue
        rel = p.relative_to(session_dir).as_posix()
        sz = p.stat().st_size
        if "/.state/" in f"/{rel}":
            state_count += 1
            state_bytes += sz
            continue
        try:
            line_cnt = sum(1 for _ in p.open("rb"))
        except OSError:
            line_cnt = 0
        if p.suffix.lower() in (".pklg", ".btsnoop"):
            row = f"| `{rel}` | binary | {human_bytes(sz)} |"
        else:
            row = f"| `{rel}` | {line_cnt} | {human_bytes(sz)} |"
        if rel.startswith("raw/"):
            raw_files.append(row)
        else:
            primary.append(row)

    if state_count:
        raw_files.append(f"| `raw/.state/*` ({state_count} internal state files) | - | {human_bytes(state_bytes)} |")
    return primary, raw_files


def generate_digest(
    session_dir: Path,
    bt_events_out: Optional[Path] = None,
    hci_events_out: Optional[Path] = None,
) -> str:
    sys_start = parse_system_info(session_dir / "00-startup/system-boot.txt")
    sys_end = parse_system_info(session_dir / "99-finish/system-finish.txt")
    stk_start = parse_bt_stack_snapshot(session_dir / "00-startup/bt-stack.txt")
    stk_end = parse_bt_stack_snapshot(session_dir / "99-finish/bt-stack.txt")
    props_start = parse_ioreg_properties(session_dir / "00-startup/ioreg-properties.txt")
    props_end = parse_ioreg_properties(session_dir / "99-finish/ioreg-properties.txt")
    xhci_start = parse_xhci_port(session_dir / "00-startup/xhci-port.txt")
    xhci_end = parse_xhci_port(session_dir / "99-finish/xhci-port.txt")

    tl_path = first_existing([
        session_dir / "raw/bt-stack-timeline.raw.log",
        session_dir / "live/events-timeline.log",
    ])
    tl = parse_timeline(tl_path)
    ioreg_chg_count, ioreg_chg_highlights = parse_ioreg_changes(session_dir / "live/ioreg-changes.log")

    fw_digest = combine_ring_log(
        session_dir / "00-startup/mtkbtfwlog.txt",
        session_dir / "live/mtkbtfwlog-delta.log",
        session_dir / "99-finish/mtkbtfwlog.txt",
        BTFW_MILESTONE_RE,
        BTFW_ERROR_RE,
    )
    patch_digest = combine_ring_log(
        session_dir / "00-startup/mtkbtpatcherlog.txt",
        session_dir / "live/mtkbtpatcherlog-delta.log",
        session_dir / "99-finish/mtkbtpatcherlog.txt",
        BTPATCH_MILESTONE_RE,
        BTPATCH_ERROR_RE,
    )

    hci_stream_path = first_existing([session_dir / "raw/hci-wire-stream.raw.log"])
    hci_digest = analyze_hci_wire(
        hci_stream_path,
        fw_digest["combined"],  # type: ignore[arg-type]
        patch_digest["combined"],  # type: ignore[arg-type]
        session_dir / "raw/hci-pklg",
        events_out=hci_events_out,
    )

    bt_stream_path = first_existing([session_dir / "raw/bt-stack-stream.raw.log"])
    bt_stream_digest = analyze_bt_stack_stream(bt_stream_path, events_out=bt_events_out)

    # Property deltas
    all_keys = list(OrderedDict.fromkeys(list(props_start.keys()) + list(props_end.keys())))
    changed_props: List[Tuple[str, str, str]] = []
    unchanged_props: List[Tuple[str, str]] = []
    for k in all_keys:
        v0 = props_start.get(k, "(absent)")
        v1 = props_end.get(k, "(absent)")
        if v0 != v1:
            changed_props.append((k, v0, v1))
        elif k in IDENTITY_PROP_KEYS or k.startswith("MtkBt") or v1 not in ("0", "No", "false", '""', "<>", "(absent)"):
            unchanged_props.append((k, v1))

    # IOClass count deltas
    cls_start: Dict[str, str] = sys_start["classes"]  # type: ignore[assignment]
    cls_end: Dict[str, str] = sys_end["classes"]  # type: ignore[assignment]
    cls_changes = [
        f"{c}: {cls_start.get(c, '?')} -> {cls_end.get(c, '?')}"
        for c in OrderedDict.fromkeys(list(cls_start.keys()) + list(cls_end.keys()))
        if cls_start.get(c, "?") != cls_end.get(c, "?")
    ]

    bam_status = detect_bam_remap(props_start, props_end, patch_digest["combined"])  # type: ignore[arg-type]
    boot_args = str(sys_end["boot_args"] or sys_start["boot_args"] or "(unreadable)")
    bt_flags = [
        tok for tok in boot_args.split()
        if re.search(r"(mtkbt|smbt|btfw|7902|bt_pcie_srs|bt-transport-override|ibtcompat|brcmfx|bluetool)", tok, re.IGNORECASE)
    ]
    kexts: List[str] = sys_end["kexts"] or sys_start["kexts"]  # type: ignore[assignment]
    sp_end: Dict[str, str] = stk_end["sp_fields"]  # type: ignore[assignment]
    sp_start: Dict[str, str] = stk_start["sp_fields"]  # type: ignore[assignment]
    nvram_end: Dict[str, str] = stk_end["nvram"] or stk_start["nvram"]  # type: ignore[assignment]
    btd_restarts: List[str] = tl["btd_restarts"]  # type: ignore[assignment]
    sleep_wakes: List[str] = tl["sleep_wakes"]  # type: ignore[assignment]
    op_table: Dict[int, Dict[str, object]] = hci_digest["op_table"]  # type: ignore[assignment]

    def pfinal(k: str) -> str:
        return props_end.get(k, props_start.get(k, "-"))

    quick_health = [
        f"BAM={bam_status}",
        f"FwLoaded={pfinal('FirmwareLoaded')}",
        f"FwStatus={pfinal('MtkBtFwStatus')}",
        f"ResetAtt={pfinal('MtkBtFwResetAttempts')}",
        f"btdRestarts={len(btd_restarts)}",
        f"sleepWake={len(sleep_wakes)}",
        f"HCIops={len(op_table)}",
        f"HCIerrs={hci_digest['hci_error_count']}",
    ]

    out: List[str] = []
    out.append(f"# MT7902 Bluetooth Capture Digest — `{session_dir.name}`")
    out.append("")
    out.append("> Read this digest first. Drill into `live/bt-stack-events.log`, `live/hci-wire-events.log`, or `raw/*` only for timestamp windows flagged below.")
    out.append("")

    # Section 0: Session & Platform
    out.append("## 0. Session & Platform")
    out.append("")
    out.append("| Field | Value |")
    out.append("|---|---|")
    out.append(f"| Window | `{sys_start['timestamp'] or '?'}` -> `{sys_end['timestamp'] or '?'}` (polls: {tl['poll_count']}) |")
    out.append(f"| Host / macOS | `{sys_start['host'] or '?'}` / `{sys_start['macos'] or '?'}` |")
    out.append(f"| Loaded BT/MTK Kexts | `{'; '.join(kexts[:8]) if kexts else '(none)'}` |")
    out.append(f"| BT Boot-Args | `{' '.join(bt_flags) if bt_flags else '(none)'}` (full: `{boot_args}`) |")
    nvram_summary = " | ".join(f"{k}={v}" for k, v in nvram_end.items() if k != "boot-args") or "(unset)"
    out.append(f"| NVRAM BT Keys | `{nvram_summary}` |")
    out.append(f"| Quick Health | `{' | '.join(quick_health)}` |")
    out.append("")

    # Section 1: BT Controller & Startup -> Finish Deltas
    out.append("## 1. Bluetooth Controller & Startup -> Finish Deltas")
    out.append("")
    out.append("| Field | Startup | Finish |")
    out.append("|---|---|---|")
    out.append(f"| USB VID:PID | `{fmt_usb_id(props_start.get('idVendor', '(absent)'))}:{fmt_usb_id(props_start.get('idProduct', '(absent)'))}` | `{fmt_usb_id(props_end.get('idVendor', '(absent)'))}:{fmt_usb_id(props_end.get('idProduct', '(absent)'))}` |")
    out.append(f"| BAM Remap Status | — | `{bam_status}` |")
    for label, key in (
        ("FirmwareLoaded", "FirmwareLoaded"),
        ("MtkBtFwStatus", "MtkBtFwStatus"),
        ("MtkBtFwResetAttempts", "MtkBtFwResetAttempts"),
        ("fw_name", "fw_name"),
        ("BD_ADDR (IOReg)", "Address"),
    ):
        out.append(f"| {label} | `{props_start.get(key, '-')}` | `{props_end.get(key, '-')}` |")
    for label, sp_key in (
        ("SPBluetooth State", "State"),
        ("SPBluetooth Address", "Address"),
        ("SPBluetooth Chipset", "Chipset"),
        ("SPBluetooth Firmware", "Firmware Version"),
        ("SPBluetooth Transport", "Transport"),
    ):
        out.append(f"| {label} | `{sp_start.get(sp_key, '-')}` | `{sp_end.get(sp_key, '-')}` |")
    sp_vp_start = f"{sp_start.get('Vendor ID', '-')} / {sp_start.get('Product ID', '-')}"
    sp_vp_end = f"{sp_end.get('Vendor ID', '-')} / {sp_end.get('Product ID', '-')}"
    out.append(f"| SPBluetooth Vendor / Product | `{sp_vp_start}` | `{sp_vp_end}` |")
    out.append(f"| XHCI Port | `{xhci_start or '-'}` | `{xhci_end or '-'}` |")
    out.append("")

    if changed_props:
        out.append("### Changed or Newly Appeared Properties")
        out.append("")
        out.append("| Property | Startup | Finish |")
        out.append("|---|---|---|")
        for k, v0, v1 in changed_props:
            out.append(f"| `{k}` | `{v0}` | `{v1}` |")
        out.append("")
    else:
        out.append("_No tracked BT/USB/XHCI IORegistry properties changed between startup and finish._")
        out.append("")

    if unchanged_props:
        out.append("### Unchanged Identity & Non-Zero Properties")
        out.append("")
        out.append("| Property | Value |")
        out.append("|---|---|")
        for k, v in unchanged_props:
            out.append(f"| `{k}` | `{v}` |")
        out.append("")

    if cls_changes:
        out.append(f"- **IOClass count changes**: `{' ; '.join(cls_changes)}`")
        out.append("")

    # Section 2: Stack & Daemon Timeline
    out.append("## 2. Stack & Daemon Timeline")
    out.append("")
    daemons_end: Dict[str, str] = stk_end["daemons"] or stk_start["daemons"]  # type: ignore[assignment]
    if daemons_end:
        out.append("| Daemon | Startup PID | Finish PID |")
        out.append("|---|---|---|")
        d0: Dict[str, str] = stk_start["daemons"]  # type: ignore[assignment]
        d1: Dict[str, str] = stk_end["daemons"]  # type: ignore[assignment]
        for name in OrderedDict.fromkeys(list(d0.keys()) + list(d1.keys())):
            out.append(f"| `{name}` | `{d0.get(name, '-')}` | `{d1.get(name, '-')}` |")
        out.append("")

    btd_pids: List[Tuple[str, str]] = tl["btd_pids"]  # type: ignore[assignment]
    if btd_pids:
        seq = " -> ".join(f"{pid} (@{ts})" for ts, pid in btd_pids)
        out.append(f"- **`bluetoothd` PID sequence**: `{seq}`")
    if btd_restarts:
        out.append(f"- **`bluetoothd` restarts / exits ({len(btd_restarts)})**:")
        for r in btd_restarts:
            out.append(f"  - `{r}`")
    else:
        out.append("- **`bluetoothd` stability**: no restarts observed during capture.")
    if sleep_wakes:
        out.append(f"- **Sleep/wake events ({len(sleep_wakes)})**:")
        for sw in sleep_wakes:
            out.append(f"  - `{sw}`")
    out.append("")

    transitions: List[str] = tl["transitions"]  # type: ignore[assignment]
    if transitions:
        out.append("### State-Transition Timeline")
        out.append("```text")
        out.extend(transitions)
        out.append("```")
        out.append("")

    if ioreg_chg_count:
        out.append(f"- **IORegistry path transitions during run**: `{ioreg_chg_count}` (full diff in `live/ioreg-changes.log`)")
        for h in ioreg_chg_highlights:
            out.append(f"  - {h}")
        out.append("")

    # Section 3: MtkBtFwLog & MtkBtPatcherLog Digest
    out.append(
        f"## 3. MtkBtFwLog & MtkBtPatcherLog Digest "
        f"(fw: {fw_digest['startup_count']}->{fw_digest['finish_count']}L new={fw_digest['new_count']}L | "
        f"patcher: {patch_digest['startup_count']}->{patch_digest['finish_count']}L new={patch_digest['new_count']}L)"
    )
    out.append("")
    if fw_digest["errors"]:
        out.append("### `MtkBtFwLog` Errors / Warnings / Timeouts")
        out.append("```text")
        out.extend(fw_digest["errors"])  # type: ignore[arg-type]
        out.append("```")
        out.append("")
    if fw_digest["session_new"]:
        out.append("### `MtkBtFwLog` New Lines During Session")
        out.append("```text")
        out.extend(fw_digest["session_new"])  # type: ignore[arg-type]
        out.append("```")
        out.append("")
    if fw_digest["milestones"]:
        out.append("### `MtkBtFwLog` Milestones")
        out.append("```text")
        out.extend(fw_digest["milestones"])  # type: ignore[arg-type]
        out.append("```")
        out.append("")

    if patch_digest["errors"]:
        out.append("### `MtkBtPatcherLog` Errors / Warnings")
        out.append("```text")
        out.extend(patch_digest["errors"])  # type: ignore[arg-type]
        out.append("```")
        out.append("")
    if patch_digest["session_new"]:
        out.append("### `MtkBtPatcherLog` New Lines During Session")
        out.append("```text")
        out.extend(patch_digest["session_new"])  # type: ignore[arg-type]
        out.append("```")
        out.append("")
    if patch_digest["milestones"]:
        out.append("### `MtkBtPatcherLog` Milestones & BAM Remaps")
        out.append("```text")
        out.extend(patch_digest["milestones"])  # type: ignore[arg-type]
        out.append("```")
        out.append("")

    # Section 4: HCI Wire Protocol Summary
    out.append(
        f"## 4. HCI Wire Protocol Summary "
        f"(stream raw={hci_digest['raw_stream_lines']}L -> kept={hci_digest['kept_stream_lines']}L -> "
        f"grouped={hci_digest['grouped_stream_lines']}L; errors/timeouts={hci_digest['hci_error_count']})"
    )
    out.append("")
    if op_table:
        out.append("### Decoded HCI Opcode Table")
        out.append("")
        out.append("| Opcode | Name | Count | Errors/Timeouts | Sources | Window |")
        out.append("|---|---|---:|---:|---|---|")
        sorted_ops = sorted(
            op_table.items(),
            key=lambda kv: (-int(kv[1]["errors"]), -int(kv[1]["count"]), kv[0]),
        )
        for op, meta in sorted_ops[:40]:
            srcs = ", ".join(sorted(meta["sources"]))  # type: ignore[arg-type]
            first_ts = str(meta["first"])
            last_ts = str(meta["last"])
            win = f"{first_ts}..{last_ts}" if first_ts and last_ts and first_ts != last_ts else (first_ts or "-")
            out.append(f"| `0x{op:04X}` | {opcode_label(op)} | {meta['count']} | {meta['errors']} | `{srcs}` | `{win}` |")
        if len(sorted_ops) > 40:
            out.append(f"| ... | _({len(sorted_ops) - 40} more opcodes in `live/hci-wire-events.log`)_ | | | | |")
        out.append("")
    else:
        out.append("_No HCI opcodes captured._")
        out.append("")

    wmt_ops: Dict[Tuple[int, str], int] = hci_digest["wmt_ops"]  # type: ignore[assignment]
    if wmt_ops:
        out.append("### MediaTek WMT Status Summary")
        out.append("")
        out.append("| WMT Op | Name | Status / Result | Count |")
        out.append("|---|---|---|---:|")
        for (wop, st), cnt in sorted(wmt_ops.items()):
            out.append(f"| `0x{wop:02X}` | {WMT_OP_NAMES.get(wop, f'WMT 0x{wop:02X}')} | `{st}` | {cnt} |")
        out.append("")

    if hci_digest["hci_errors"]:
        out.append("### HCI Errors & Timeouts (repeat-collapsed)")
        out.append("```text")
        out.extend(hci_digest["hci_errors"])  # type: ignore[arg-type]
        out.append("```")
        out.append("")

    pklg_summaries: List[Dict[str, object]] = hci_digest["pklg_summaries"]  # type: ignore[assignment]
    if pklg_summaries:
        out.append("### PacketLogger (`.pklg`) Binary Archive Summary")
        out.append("")
        for ps in pklg_summaries:
            tcounts = ", ".join(f"{k}={v}" for k, v in ps["type_counts"].items())  # type: ignore[union-attr]
            trunc = " (truncated tail skipped)" if ps["truncated"] else ""
            out.append(f"- **`raw/hci-pklg/{ps['file']}`**: {human_bytes(int(ps['bytes']))}, `{ps['records']}` records{trunc} — {tcounts or 'empty'}")
        out.append("")

    # Section 5: BT Stack & Daemon Log Digest
    out.append(
        f"## 5. Bluetooth Stack & Daemon Log Digest "
        f"(raw={bt_stream_digest['total_raw']}L -> kept={bt_stream_digest['kept_events']}L -> "
        f"grouped={bt_stream_digest['grouped_events']}L; chatter_dropped={bt_stream_digest['filtered_noise']}L)"
    )
    out.append("")
    if bt_stream_digest["errors"]:
        out.append("### Daemon, Crash & USB Errors (repeat-collapsed)")
        out.append("```text")
        out.extend(bt_stream_digest["errors"])  # type: ignore[arg-type]
        out.append("```")
        out.append("")
    if bt_stream_digest["key_lines"]:
        out.append("### High-Signal BT / Continuity / Wake Lines (repeat-collapsed)")
        out.append("```text")
        out.extend(bt_stream_digest["key_lines"])  # type: ignore[arg-type]
        out.append("```")
        out.append("")

    # Section 6: Drill-Down File Index
    primary_rows, raw_rows = build_file_index(session_dir)
    out.append("## 6. Drill-Down File Index")
    out.append("")
    out.append("### Primary Files (compact)")
    out.append("")
    out.append("| File | Lines | Size |")
    out.append("|---|---:|---:|")
    out.extend(primary_rows)
    out.append("")
    if raw_rows:
        out.append("### Raw Archive (grep / timestamp-slice only — do not read wholesale)")
        out.append("")
        out.append("| File | Lines | Size |")
        out.append("|---|---:|---:|")
        out.extend(raw_rows)
        out.append("")

    return "\n".join(out)


def main(argv: Sequence[str]) -> int:
    parser = argparse.ArgumentParser(
        description="Summarize an mt7902-bt-live-monitor.sh capture into a compact DIGEST.md."
    )
    parser.add_argument("session_dir", type=Path, help="Path to mt7902-bt-monitor-<timestamp> directory")
    parser.add_argument("--out", type=Path, default=None, help="Output markdown path (default: <session_dir>/DIGEST.md)")
    parser.add_argument(
        "--write-events",
        action="store_true",
        help="Also write live/bt-stack-events.log and live/hci-wire-events.log",
    )
    parser.add_argument("--bt-events-out", type=Path, default=None, help="Custom path for filtered BT stack events log")
    parser.add_argument("--hci-events-out", type=Path, default=None, help="Custom path for parsed HCI wire events log")
    args = parser.parse_args(argv)

    session_dir = args.session_dir.resolve()
    if not session_dir.is_dir():
        print(f"ERROR: session directory not found: {session_dir}", file=sys.stderr)
        return 1

    out_path = args.out if args.out is not None else (session_dir / "DIGEST.md")
    bt_events_out = args.bt_events_out or (session_dir / "live/bt-stack-events.log" if args.write_events else None)
    hci_events_out = args.hci_events_out or (session_dir / "live/hci-wire-events.log" if args.write_events else None)

    digest = generate_digest(session_dir, bt_events_out=bt_events_out, hci_events_out=hci_events_out)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(digest, encoding="utf-8")
    print(f"Wrote digest: {out_path} ({len(digest.splitlines())} lines, {human_bytes(len(digest.encode('utf-8')))})")
    for p in (bt_events_out, hci_events_out):
        if p is not None and p.is_file():
            ev_sz = p.stat().st_size
            ev_lines = sum(1 for _ in p.open("rb"))
            print(f"Wrote events: {p} ({ev_lines} lines, {human_bytes(ev_sz)})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
