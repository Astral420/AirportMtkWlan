#!/usr/bin/env python3
"""Summarize an AirportMtkWlan / MT7902 live-monitor capture into a compact DIGEST.md.

Reads either the v2 two-tier layout (with raw/) or the legacy v1 layout, never
modifies or deletes existing capture artifacts, and optionally emits a filtered,
repeat-squashed live/kernel-wifi-events.log for chronological drill-down.
"""

from __future__ import annotations

import argparse
from collections import Counter, OrderedDict
from pathlib import Path
import re
import sys
from typing import Dict, Iterable, List, Optional, Sequence, Tuple


# Tracked IORegistry property prefixes and exact keys
TRACKED_PROP_PREFIXES = (
    "MTKWiFi",
    "MTKSysPM",
    "MTKSleep",
    "MTKWake",
    "MtkAwdl",
    "MtkThroughput",
    "IO80211",
)
TRACKED_PROP_EXACT = {
    "IOMACAddress",
    "IOLinkStatus",
    "BSD Name",
    "CFBundleVersion",
    "IOUserClientClass",
}
IDENTITY_KEYS = {
    "IO80211HardwareVersion",
    "IO80211DriverVersion",
    "IO80211CountryCode",
    "IO80211InterfaceRole",
    "IOMACAddress",
    "BSD Name",
    "IOLinkStatus",
    "MtkAwdlDisableReason",
    "MTKWiFiFFFirstErrPhase",
    "MTKWiFiFFLastPhase",
    "MTKWiFiLastMCUCmd",
    "MTKWiFiCountry",
}

# Known high-volume userspace chatter to strip from kernel-wifi-events
STREAM_NOISE_RE = re.compile(
    r"(\[GET INTF NAME\]|APPLE80211_M_RSSI_CHANGED|Per-MLO link stats|"
    r"Incoming QoS|INTERFACE ADDED EVENT|rssi=\s*-\d+\s+cca=|"
    r"WiFiVelocity|CWFAutoJoinStatistics|__WiFiManagerLog|"
    r"updateAutoJoinTrigger|copyCachedScanResults:\s*0\b|"
    r"Apple80211Get\(\d+\)\s+for\s+en\d+:\s*0\b)",
    re.IGNORECASE,
)

# High-signal MtkDebugLog patterns
MTK_MILESTONE_RE = re.compile(
    r"(probe|chip id|hwrev|MT7902|MT792[12]|ASPM|LNKCTL|WFSYS|DMA|txwi|rxq|"
    r"patch|ram_code|firmware loaded|firmware ready|EEPROM|MAC|2ghz=|preinit|"
    r"ff gen=|attach complete|HAL enable|init_hw|RX path|SET_CHAN_DOMAIN|"
    r"UNI_ADD_DEV|WTBL|SET_TX|SET_RX_FILTER|START_HW_SCAN|scan done|"
    r"deferred initial scan|newstate|->\s*(INIT|SCAN|AUTH|ASSOC|RUN)|"
    r"S_(INIT|SCAN|AUTH|ASSOC|RUN)|set key|LINK_STATE|suspend|resume|detach|"
    r"rx_fail=|nodes_before=|scanResultsCount=)",
    re.IGNORECASE,
)
MTK_ERROR_RE = re.compile(
    r"(\berr(or)?\b|\bfail(ed|ure)?\b|timeout|unhandled|reset|stall|"
    r"badchan|invalid channel|deauth|disassoc|rx_fail=[1-9]|"
    r"nodes_before=|scanResultsCount=|input packets with|active scans started|"
    r"panic|abort|not ready|rejected|dropped|rv=-?[1-9])",
    re.IGNORECASE,
)

# High-signal kernel / daemon stream lines
IOCTL_RE = re.compile(
    r"EXTERNAL:\s+(Get|Set)\s+type=<([^>]+)>.*?"
    r"(?:isDriverAvailable=<([^>]+)>.*?)?res=<([^>]+)>",
    re.IGNORECASE,
)
STREAM_KEY_RE = re.compile(
    r"(mwx\d*|mtk|AirportMtk|SimpleMtk|AirportItlwm|itlwm|WCL|pci14c3|"
    r"EXTERNAL:\s+(?:Get|Set)\s+type=<|isDriverAvailable=|nodes_before=|"
    r"scanResultsCount=|ieee80211_reset_scan|START_HW_SCAN|scan done|"
    r"badchan|invalid channel|Apple80211SetPower|setPOWER|"
    r"Failed to set Wi-Fi|LINK_STATE|EAPOL|AUTH|ASSOC|DEAUTH|DISASSOC|"
    r"DHCP|en\d+\s+link|rx_fail|ff phase=|MTKWiFi|MTKSysPM)",
    re.IGNORECASE,
)
DAEMON_ERR_RE = re.compile(
    r"\b(fail(ed|ure)?|error|fault|denied|timeout|reject(ed)?|panic|"
    r"invalid|unable|cannot|not ready|kIOReturn|-53687\d+)\b",
    re.IGNORECASE,
)
TS_PREFIX_RE = re.compile(
    r"^(?:\[)?(\d{4}-\d{2}-\d{2}[T ]\d{2}:\d{2}:\d{2}(?:\.\d+)?(?:[+-]\d{4})?|\d{2}:\d{2}:\d{2}(?:\.\d+)?)(?:\])?\s*"
)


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


def find_ping_log(session_dir: Path) -> Optional[Path]:
    for sub in ("raw", "live"):
        d = session_dir / sub
        if d.is_dir():
            matches = sorted(d.glob("ping-*.log"))
            if matches:
                return matches[0]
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


def normalize_for_squash(line: str) -> str:
    # Strip leading timestamp and PID/thread noise for repeat grouping
    s = TS_PREFIX_RE.sub("", line.strip())
    s = re.sub(r"\b0x[0-9a-fA-F]+\b", "0x#", s)
    s = re.sub(r"\b\d+\.\d+\b", "#.#", s)
    s = re.sub(r"\b\d+\b", "#", s)
    return s


def squash_lines(lines: Sequence[str], max_unique_out: Optional[int] = None) -> Tuple[List[str], int]:
    """Collapse repeated/near-identical lines while preserving order and counts."""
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
        "boot_args": "",
        "kexts": [],
        "classes": OrderedDict(),
    }
    in_classes = False
    in_kexts = False
    prod_ver = ""
    build_ver = ""
    for line in lines:
        s = line.strip()
        if s.startswith("=== Timestamp:"):
            info["timestamp"] = s.replace("=== Timestamp:", "").strip(" =")
            in_classes = in_kexts = False
        elif s.startswith("Host:"):
            info["host"] = s.split(":", 1)[1].strip()
        elif s.startswith("ProductVersion:"):
            prod_ver = s.split(":", 1)[1].strip()
        elif s.startswith("BuildVersion:"):
            build_ver = s.split(":", 1)[1].strip()
        elif s.startswith("Boot time:"):
            info["boot_time"] = s.split(":", 1)[1].strip()
        elif s.startswith("Boot args:"):
            ba = s.split(":", 1)[1].strip()
            ba = re.sub(r"^boot-args\s+", "", ba)
            info["boot_args"] = ba
        elif s.startswith("=== Loaded Wi-Fi"):
            in_kexts = True
            in_classes = False
        elif s.startswith("=== IOClass Counts"):
            in_classes = True
            in_kexts = False
        elif s.startswith("==="):
            in_classes = in_kexts = False
        elif in_kexts and s and not s.startswith("("):
            if re.search(r"(mtk|airport|itlwm)", s, re.IGNORECASE):
                info["kexts"].append(s)  # type: ignore[union-attr]
        elif in_classes and s:
            parts = s.split()
            if len(parts) >= 2:
                info["classes"][parts[0]] = parts[-1]  # type: ignore[index]
    if prod_ver:
        info["macos"] = f"{prod_ver} ({build_ver})" if build_ver else prod_ver
    return info


def parse_ioreg_properties(path: Optional[Path]) -> OrderedDict:
    """Extract deduplicated tracked IORegistry key/value pairs."""
    props: OrderedDict = OrderedDict()
    lines = read_lines(path)
    prop_re = re.compile(r'"([^"]+)"\s*=\s*(.+)$')
    for line in lines:
        m = prop_re.search(line)
        if not m:
            continue
        key, val = m.group(1), m.group(2).strip()
        if key == "MtkDebugLog":
            continue
        if key in TRACKED_PROP_EXACT or key.startswith(TRACKED_PROP_PREFIXES):
            # Prefer non-empty/more-specific value if duplicated across classes
            if key not in props or (props[key] in ("", '""', "<>") and val):
                props[key] = val
    return props


def parse_pci_identity(paths_file: Optional[Path], props_file: Optional[Path]) -> Dict[str, str]:
    ident: Dict[str, str] = {}
    for p in (paths_file, props_file):
        for line in read_lines(p):
            s = line.strip()
            if s.startswith("NODE:") and "node" not in ident:
                m = re.search(r"\+-o\s+([^\s]+)", s)
                if m:
                    ident["node"] = m.group(1)
            for k in ("IOName", "pcidebug", "vendor-id", "device-id", "subsystem-vendor-id", "subsystem-id", "BSD Name"):
                if k in ident:
                    continue
                m = re.search(rf'"{re.escape(k)}"\s*=\s*(.+)$', s)
                if m:
                    ident[k] = m.group(1).strip().strip('"')
    return ident


def parse_network_snapshot(path: Optional[Path]) -> Dict[str, str]:
    out: Dict[str, str] = {}
    lines = read_lines(path)
    section = ""
    for line in lines:
        s = line.strip()
        if s.startswith("=== ") and s.endswith(" ==="):
            section = s.strip("= ").lower()
            continue
        if s.startswith("Detected Wi-Fi Interface:"):
            out["iface"] = s.split(":", 1)[1].strip()
        elif "Wi-Fi Power" in s:
            out["power"] = s.split(":", 1)[1].strip() if ":" in s else s
        elif s.startswith("Current Wi-Fi Network:"):
            out["network"] = s.split(":", 1)[1].strip()
        elif "not associated" in s.lower() and "network" not in out:
            out["network"] = s
        elif section.startswith("ipconfig getsummary"):
            for k in ("SSID", "BSSID", "RSSI", "Noise", "LinkRate", "Channel", "Security"):
                if s.startswith(f"{k} :"):
                    out[k.lower()] = s.split(" : ", 1)[1].strip()
        elif section.startswith("route -n get"):
            if s.startswith("interface:"):
                out["route_if"] = s.split(":", 1)[1].strip()
            elif s.startswith("gateway:"):
                out["route_gw"] = s.split(":", 1)[1].strip()
        elif section.startswith("ifconfig"):
            if s.startswith("inet "):
                out["ipv4"] = s.split()[1]
            elif s.startswith("status:"):
                out["status"] = s.split(":", 1)[1].strip()
        elif section == "wdutil info":
            for k in ("Power", "SSID", "BSSID", "RSSI", "Noise", "Channel", "Tx Rate", "Security", "Country Code"):
                if s.startswith(f"{k}") and ":" in s:
                    val = s.split(":", 1)[1].strip()
                    if val and f"wd_{k.lower()}" not in out:
                        out[f"wd_{k.lower()}"] = val
    return out


def parse_ping_log(path: Optional[Path]) -> Tuple[Dict[str, object], List[str]]:
    lines = read_lines(path)
    recv = 0
    fail = 0
    bind_err = 0
    cur_fail = 0
    max_fail = 0
    rtts: List[float] = []
    intervals: List[Dict[str, object]] = []

    def classify(body: str) -> Tuple[str, Optional[float]]:
        m_rtt = re.search(r"time=([0-9.]+)", body)
        if "bytes from" in body:
            return "OK", float(m_rtt.group(1)) if m_rtt else None
        if "BIND_ERROR" in body:
            m_reason = re.search(r"BIND_ERROR\s+(.+)$", body)
            return f"BIND_ERROR {m_reason.group(1).strip() if m_reason else ''}".strip(), None
        if "Request timeout" in body:
            return "Request timeout", None
        if "No route" in body:
            return "No route to host", None
        if "Host is down" in body:
            return "Host is down", None
        if re.search(r"sendmsg|cannot assign|100(\.0)?% packet loss", body):
            return "FAIL", None
        return "", None

    for line in lines:
        s = line.strip()
        if not s or s.startswith("#"):
            continue
        m_ts = TS_PREFIX_RE.match(s)
        ts = short_ts(m_ts.group(1)) if m_ts else ""
        body = s[m_ts.end():] if m_ts else s
        state, rtt = classify(body)
        if not state:
            continue
        if state == "OK":
            recv += 1
            cur_fail = 0
            if rtt is not None:
                rtts.append(rtt)
        else:
            fail += 1
            cur_fail += 1
            if cur_fail > max_fail:
                max_fail = cur_fail
            if state.startswith("BIND_ERROR"):
                bind_err += 1

        if intervals and intervals[-1]["state"] == state:
            iv = intervals[-1]
            iv["end"] = ts
            iv["count"] = int(iv["count"]) + 1
            if rtt is not None:
                iv["rtts"].append(rtt)  # type: ignore[union-attr]
        else:
            intervals.append({
                "state": state,
                "start": ts,
                "end": ts,
                "count": 1,
                "rtts": [rtt] if rtt is not None else [],
            })

    tot = recv + fail
    stats: Dict[str, object] = {
        "samples": tot,
        "received": recv,
        "failed": fail,
        "bind_errors": bind_err,
        "loss_pct": (fail * 100.0 / tot) if tot else 0.0,
        "max_consecutive_failures": max_fail,
        "rtt_min": min(rtts) if rtts else None,
        "rtt_avg": (sum(rtts) / len(rtts)) if rtts else None,
        "rtt_max": max(rtts) if rtts else None,
    }

    iv_lines: List[str] = []
    for iv in intervals:
        ts_range = f"{iv['start']}..{iv['end']}" if iv["start"] != iv["end"] else f"{iv['start']}"
        extra = ""
        iv_rtts: List[float] = iv["rtts"]  # type: ignore[assignment]
        if iv_rtts:
            extra = f" (rtt {min(iv_rtts):.1f}..{max(iv_rtts):.1f} ms)"
        iv_lines.append(f"{ts_range} ({iv['count']}x): {iv['state']}{extra}")
    if len(iv_lines) > 25:
        iv_lines = iv_lines[:12] + [f"... ({len(iv_lines) - 24} intervals omitted) ..."] + iv_lines[-12:]
    return stats, iv_lines


def parse_timeline_transitions(path: Optional[Path]) -> Tuple[int, List[str]]:
    """Parse poll blocks and keep only meaningful state transitions (plus first/last)."""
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
        if s.startswith("iface="):
            cur["iface_line"] = s
        elif s.startswith("ssid="):
            cur["ssid_line"] = s
        elif s.startswith("netstat_delta:"):
            cur["netstat"] = s.split(":", 1)[1].strip()
        elif s.startswith("mtk_pci_nodes="):
            cur["pci_line"] = s
        elif s.startswith("health:"):
            cur["health"] = s.split(":", 1)[1].strip()
        elif s.startswith("mtkdebuglog_lines="):
            cur["mtklog"] = s.split("=", 1)[1].strip()
        elif s.startswith("ping_latest:"):
            cur["ping"] = s.split(":", 1)[1].strip()
    if cur:
        blocks.append(cur)

    if not blocks:
        return 0, []

    def ping_bucket(p: str) -> str:
        if "bytes from" in p:
            return "OK"
        if "BIND_ERROR" in p:
            return "BIND_ERR"
        if "waiting" in p:
            return "WAIT"
        return "FAIL"

    def signature(b: Dict[str, str]) -> Tuple[str, ...]:
        return (
            b.get("iface_line", ""),
            b.get("ssid_line", ""),
            b.get("pci_line", ""),
            b.get("health", ""),
            ping_bucket(b.get("ping", "")),
        )

    transitions: List[str] = []
    prev_sig: Optional[Tuple[str, ...]] = None
    for idx, b in enumerate(blocks):
        sig = signature(b)
        is_edge = idx == 0 or idx == len(blocks) - 1
        err_nonzero = bool(re.search(r"(rx_errs|tx_errs)=\+[1-9]", b.get("netstat", "")))
        ioreg_chg = "ioreg_changed=YES" in b.get("pci_line", "")
        if is_edge or sig != prev_sig or err_nonzero or ioreg_chg:
            p_short = b.get("ping", "")
            if len(p_short) > 70:
                p_short = p_short[:67] + "..."
            transitions.append(
                f"#{b['poll']} [{b['ts']}] {b.get('iface_line', '')} | "
                f"{b.get('ssid_line', '')} | {b.get('netstat', '')} | "
                f"log={b.get('mtklog', '?')}L | ping={p_short}"
            )
        prev_sig = sig

    if len(transitions) > 30:
        transitions = transitions[:15] + [f"... ({len(transitions) - 29} transitions omitted) ..."] + transitions[-14:]
    return len(blocks), transitions


def parse_ioreg_changes(path: Optional[Path]) -> Tuple[int, List[str]]:
    lines = read_lines(path)
    change_count = 0
    highlights: List[str] = []
    cur_hdr = ""
    for line in lines:
        if line.startswith("=== ["):
            change_count += 1
            cur_hdr = line.strip("= ")
            highlights.append(f"**{cur_hdr}**")
        elif (line.startswith("+") or line.startswith("-")) and not (line.startswith("+++") or line.startswith("---")):
            if len(highlights) < 35:
                highlights.append(f"  `{line[:140]}`")
    return change_count, highlights


def extract_mtkdebuglog_digest(
    startup_path: Optional[Path],
    delta_path: Optional[Path],
    finish_path: Optional[Path],
) -> Dict[str, object]:
    startup_lines = [l for l in read_lines(startup_path) if l.strip()]
    finish_lines = [l for l in read_lines(finish_path) if l.strip()]

    delta_raw = [
        l for l in read_lines(delta_path)
        if l.strip() and not l.startswith("=== [")
    ]

    # Build combined ordered lines (startup + any new lines in delta/finish)
    startup_set = set(startup_lines)
    combined: List[str] = list(startup_lines)
    seen = set(startup_lines)
    session_new: List[str] = []

    source_after = delta_raw if delta_raw else finish_lines
    for l in source_after:
        if l not in startup_set:
            session_new.append(l)
        if l not in seen:
            combined.append(l)
            seen.add(l)
    # Include any tail lines present in finish that delta missed
    for l in finish_lines:
        if l not in seen:
            combined.append(l)
            seen.add(l)
            if l not in startup_set:
                session_new.append(l)

    milestones_raw = [l for l in combined if MTK_MILESTONE_RE.search(l)]
    errors_raw = [l for l in combined if MTK_ERROR_RE.search(l)]

    milestones, _ = squash_lines(milestones_raw, max_unique_out=45)
    errors, _ = squash_lines(errors_raw, max_unique_out=35)
    new_squashed, _ = squash_lines(session_new, max_unique_out=45)

    return {
        "startup_count": len(startup_lines),
        "finish_count": len(finish_lines),
        "new_count": len(session_new),
        "milestones": milestones,
        "errors": errors,
        "session_new": new_squashed,
    }


def analyze_kernel_stream(
    stream_path: Optional[Path],
    events_out: Optional[Path] = None,
) -> Dict[str, object]:
    raw_lines = read_lines(stream_path)
    total_raw = len(raw_lines)
    filtered_noise = 0
    filtered_events: List[str] = []

    # (op, ioctl, drv_avail, res) -> {"count": int, "first": str, "last": str}
    ioctls: Dict[Tuple[str, str, str, str], Dict[str, object]] = OrderedDict()
    drv_avail_transitions: List[str] = []
    last_drv_avail: Optional[str] = None
    key_lines: List[str] = []
    daemon_errs: List[str] = []

    for line in raw_lines:
        s = line.strip()
        if not s or s.startswith("#") or s.startswith("Filtering the log data"):
            continue
        if STREAM_NOISE_RE.search(s):
            filtered_noise += 1
            continue

        m_ts = TS_PREFIX_RE.match(s)
        ts = short_ts(m_ts.group(1)) if m_ts else ""

        m_ioc = IOCTL_RE.search(s)
        if m_ioc:
            op, ioc_name, drv_avail, res = m_ioc.group(1), m_ioc.group(2), m_ioc.group(3) or "?", m_ioc.group(4)
            k = (op, ioc_name, drv_avail, res)
            if k not in ioctls:
                ioctls[k] = {"count": 1, "first": ts, "last": ts}
            else:
                ioctls[k]["count"] = int(ioctls[k]["count"]) + 1
                ioctls[k]["last"] = ts
            if drv_avail != "?" and drv_avail != last_drv_avail:
                drv_avail_transitions.append(f"[{ts}] isDriverAvailable: {last_drv_avail or 'init'} -> {drv_avail} (via {op} {ioc_name} {res})")
                last_drv_avail = drv_avail
            filtered_events.append(s)
            continue

        is_key = bool(STREAM_KEY_RE.search(s))
        is_daemon_err = bool(
            re.search(r"\b(airportd|WiFiAgent|wifivelocityd|kernelmanagerd)\b", s)
            and DAEMON_ERR_RE.search(s)
        )

        if is_key or is_daemon_err:
            filtered_events.append(s)
            if is_key:
                key_lines.append(s)
            if is_daemon_err:
                daemon_errs.append(s)

    squashed_events, _ = squash_lines(filtered_events, max_unique_out=None)
    if events_out is not None:
        events_out.parent.mkdir(parents=True, exist_ok=True)
        header = [
            f"# Filtered & repeat-squashed kernel/Wi-Fi events",
            f"# Source: {stream_path.name if stream_path else 'none'} ({total_raw} raw lines -> {len(filtered_events)} kept -> {len(squashed_events)} grouped; {filtered_noise} chatter lines dropped)",
            "",
        ]
        events_out.write_text("\n".join(header + squashed_events) + "\n", encoding="utf-8")

    key_squashed, _ = squash_lines(key_lines, max_unique_out=40)
    err_squashed, _ = squash_lines(daemon_errs, max_unique_out=25)

    return {
        "total_raw": total_raw,
        "filtered_noise": filtered_noise,
        "kept_events": len(filtered_events),
        "grouped_events": len(squashed_events),
        "ioctls": ioctls,
        "drv_avail_transitions": drv_avail_transitions,
        "key_lines": key_squashed,
        "daemon_errs": err_squashed,
    }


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
        if "/.state/" in f"/{rel}" or rel.startswith("live/state-"):
            state_count += 1
            state_bytes += sz
            continue
        try:
            line_cnt = sum(1 for _ in p.open("rb"))
        except OSError:
            line_cnt = 0
        row = f"| `{rel}` | {line_cnt} | {human_bytes(sz)} |"
        if rel.startswith("raw/") or rel in ("live/kernel-wifi-stream.log", "live/ioreg-paths-timeline.log"):
            raw_files.append(row)
        else:
            primary.append(row)

    if state_count:
        raw_files.append(f"| `raw/.state/*` ({state_count} internal state files) | - | {human_bytes(state_bytes)} |")
    return primary, raw_files


def generate_digest(session_dir: Path, events_out: Optional[Path] = None) -> str:
    sys_start = parse_system_info(session_dir / "00-startup/system-boot.txt")
    sys_end = parse_system_info(session_dir / "99-finish/system-finish.txt")

    props_start = parse_ioreg_properties(session_dir / "00-startup/ioreg-properties.txt")
    props_end = parse_ioreg_properties(session_dir / "99-finish/ioreg-properties.txt")
    pci_ident = parse_pci_identity(
        first_existing([session_dir / "99-finish/ioreg-paths.txt", session_dir / "00-startup/ioreg-paths.txt"]),
        first_existing([session_dir / "99-finish/ioreg-properties.txt", session_dir / "00-startup/ioreg-properties.txt"]),
    )

    net_start = parse_network_snapshot(session_dir / "00-startup/network-wifi.txt")
    net_end = parse_network_snapshot(session_dir / "99-finish/network-wifi.txt")

    ping_path = find_ping_log(session_dir)
    ping_stats, ping_intervals = parse_ping_log(ping_path)

    timeline_path = first_existing([
        session_dir / "live/events-timeline.log",
        session_dir / "raw/wifi-driver-timeline.raw.log",
        session_dir / "live/wifi-driver-timeline.log",
    ])
    poll_count, transitions = parse_timeline_transitions(timeline_path)
    ioreg_chg_count, ioreg_chg_highlights = parse_ioreg_changes(session_dir / "live/ioreg-changes.log")

    mtk_digest = extract_mtkdebuglog_digest(
        session_dir / "00-startup/mtkdebuglog.txt",
        session_dir / "live/mtkdebuglog-delta.log",
        session_dir / "99-finish/mtkdebuglog.txt",
    )

    stream_path = first_existing([
        session_dir / "raw/kernel-wifi-stream.raw.log",
        session_dir / "live/kernel-wifi-stream.log",
    ])
    stream_digest = analyze_kernel_stream(stream_path, events_out=events_out)

    # Compute property deltas
    all_keys = list(OrderedDict.fromkeys(list(props_start.keys()) + list(props_end.keys())))
    changed_props: List[Tuple[str, str, str]] = []
    unchanged_interesting: List[Tuple[str, str]] = []
    unchanged_zero_count = 0
    for k in all_keys:
        v0 = props_start.get(k, "(absent)")
        v1 = props_end.get(k, "(absent)")
        if v0 != v1:
            changed_props.append((k, v0, v1))
        else:
            if k in IDENTITY_KEYS or v1 not in ("0", "No", "false", '""', "<>", "(absent)"):
                unchanged_interesting.append((k, v1))
            else:
                unchanged_zero_count += 1

    # Class count deltas
    cls_start: Dict[str, str] = sys_start["classes"]  # type: ignore[assignment]
    cls_end: Dict[str, str] = sys_end["classes"]  # type: ignore[assignment]
    cls_changes = []
    for c in OrderedDict.fromkeys(list(cls_start.keys()) + list(cls_end.keys())):
        a, b = cls_start.get(c, "?"), cls_end.get(c, "?")
        if a != b:
            cls_changes.append(f"{c}: {a} -> {b}")

    # Quick health bar
    def prop_final(k: str) -> str:
        return props_end.get(k, props_start.get(k, "-"))

    health_bits = [
        f"FFFirstErrPhase={prop_final('MTKWiFiFFFirstErrPhase')}",
        f"FFLastPhase={prop_final('MTKWiFiFFLastPhase')}",
        f"LastMCUCmd={prop_final('MTKWiFiLastMCUCmd')}",
        f"MCUTimeouts={prop_final('MTKWiFiMCUTimeouts')}",
        f"FullResets={prop_final('MTKWiFiFullResets')}",
        f"RxDeafResets={prop_final('MTKWiFiRxDeafResets')}",
        f"RxNormalMCU={prop_final('MTKWiFiRxNormalMCUPackets')}",
    ]
    if ping_stats["samples"]:
        health_bits.append(
            f"Ping={ping_stats['received']}/{ping_stats['samples']} ok ({ping_stats['loss_pct']:.1f}% loss)"
        )

    out: List[str] = []
    out.append(f"# MT7902 Capture Digest — `{session_dir.name}`")
    out.append("")
    out.append("> Read this digest first. Drill into `live/kernel-wifi-events.log` or `raw/*` only for timestamp windows flagged below.")
    out.append("")

    # Header metadata
    kexts: List[str] = sys_end["kexts"] or sys_start["kexts"]  # type: ignore[assignment]
    boot_args = str(sys_end["boot_args"] or sys_start["boot_args"] or "(unreadable)")
    mtk_flags = [tok for tok in boot_args.split() if re.search(r"(mtk|amtk|nohe|novht|noht40|7902)", tok, re.IGNORECASE)]
    iface = net_end.get("iface") or net_start.get("iface") or pci_ident.get("BSD Name") or "(none)"

    out.append("## 0. Session & Platform")
    out.append("")
    out.append("| Field | Value |")
    out.append("|---|---|")
    out.append(f"| Window | `{sys_start['timestamp'] or '?'}` -> `{sys_end['timestamp'] or '?'}` (polls: {poll_count}) |")
    out.append(f"| Host / macOS | `{sys_start['host'] or '?'}` / `{sys_start['macos'] or '?'}` |")
    out.append(f"| Loaded MTK Kext | `{'; '.join(kexts) if kexts else '(none)'}` |")
    out.append(f"| Wi-Fi Boot-Args | `{' '.join(mtk_flags) if mtk_flags else '(none)'}` (full: `{boot_args}`) |")
    pci_desc = " ".join(
        f"{k}={v}" for k, v in pci_ident.items() if k in ("node", "IOName", "pcidebug", "subsystem-id")
    ) or "(not found)"
    out.append(f"| MediaTek PCI / Iface | `{pci_desc}` / iface=`{iface}` |")
    out.append(f"| Quick Health | `{' | '.join(health_bits)}` |")
    out.append("")

    # Section 1: Telemetry & Property Deltas
    out.append("## 1. Startup -> Finish Telemetry & Driver Properties")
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
        out.append("_No tracked IORegistry properties changed between startup and finish._")
        out.append("")

    if unchanged_interesting:
        out.append("### Unchanged Identity & Non-Zero Properties")
        out.append("")
        out.append("| Property | Value |")
        out.append("|---|---|")
        for k, v in unchanged_interesting:
            out.append(f"| `{k}` | `{v}` |")
        out.append("")
    if unchanged_zero_count:
        out.append(f"_({unchanged_zero_count} other tracked fault/telemetry counters stayed at 0/false/empty.)_")
        out.append("")
    if cls_changes:
        out.append(f"- **IOClass count changes**: `{' ; '.join(cls_changes)}`")
        out.append("")

    # Section 2: Wi-Fi, Network & Ping
    out.append("## 2. Wi-Fi, Network & Ping")
    out.append("")
    out.append("| Metric | Startup | Finish |")
    out.append("|---|---|---|")
    for label, key in (
        ("Interface", "iface"),
        ("Link Status", "status"),
        ("Wi-Fi Power", "power"),
        ("Network / SSID", "ssid"),
        ("BSSID", "bssid"),
        ("RSSI / Noise", "rssi"),
        ("Channel", "channel"),
        ("IPv4", "ipv4"),
        ("Route Iface / GW", "route_if"),
    ):
        if key == "ssid":
            v0 = net_start.get("ssid") or net_start.get("network") or net_start.get("wd_ssid") or "-"
            v1 = net_end.get("ssid") or net_end.get("network") or net_end.get("wd_ssid") or "-"
        elif key == "rssi":
            v0 = f"{net_start.get('rssi', net_start.get('wd_rssi', '-'))} / {net_start.get('noise', net_start.get('wd_noise', '-'))}"
            v1 = f"{net_end.get('rssi', net_end.get('wd_rssi', '-'))} / {net_end.get('noise', net_end.get('wd_noise', '-'))}"
        elif key == "route_if":
            v0 = f"{net_start.get('route_if', '-')} (gw {net_start.get('route_gw', '-')})"
            v1 = f"{net_end.get('route_if', '-')} (gw {net_end.get('route_gw', '-')})"
        else:
            v0 = net_start.get(key) or net_start.get(f"wd_{key}") or "-"
            v1 = net_end.get(key) or net_end.get(f"wd_{key}") or "-"
        out.append(f"| {label} | `{v0}` | `{v1}` |")
    out.append("")

    if ping_stats["samples"]:
        rtt_str = (
            f", rtt min/avg/max=`{ping_stats['rtt_min']:.2f}/{ping_stats['rtt_avg']:.2f}/{ping_stats['rtt_max']:.2f} ms`"
            if ping_stats["rtt_min"] is not None
            else ""
        )
        out.append(
            f"- **Ping Totals**: samples=`{ping_stats['samples']}`, ok=`{ping_stats['received']}`, "
            f"failed=`{ping_stats['failed']}` (bind_errors=`{ping_stats['bind_errors']}`), "
            f"loss=`{ping_stats['loss_pct']:.2f}%`, max_consec_fail=`{ping_stats['max_consecutive_failures']}`{rtt_str}"
        )
        if ping_intervals:
            out.append("- **Ping Intervals**:")
            for iv in ping_intervals:
                out.append(f"  - `{iv}`")
    else:
        out.append("- **Ping**: no ping samples recorded.")
    out.append("")

    # Section 3: State-Transition Timeline & IORegistry Changes
    out.append("## 3. State-Transition Timeline & IORegistry Changes")
    out.append("")
    if transitions:
        out.append("```text")
        out.extend(transitions)
        out.append("```")
    else:
        out.append("_No poll timeline entries found._")
    out.append("")
    if ioreg_chg_count:
        out.append(f"- **IORegistry transitions during run**: `{ioreg_chg_count}` (full diff in `live/ioreg-changes.log`)")
        for h in ioreg_chg_highlights:
            out.append(f"  - {h}")
        out.append("")

    # Section 4: MtkDebugLog Digest
    out.append(
        f"## 4. MtkDebugLog Digest (startup={mtk_digest['startup_count']}L, "
        f"finish={mtk_digest['finish_count']}L, new_during_run={mtk_digest['new_count']}L)"
    )
    out.append("")
    if mtk_digest["errors"]:
        out.append("### Errors, Warnings, Drops & `net80211_ifstats`")
        out.append("```text")
        out.extend(mtk_digest["errors"])  # type: ignore[arg-type]
        out.append("```")
        out.append("")
    if mtk_digest["session_new"]:
        out.append("### New Lines Added During Monitor Session (repeat-collapsed)")
        out.append("```text")
        out.extend(mtk_digest["session_new"])  # type: ignore[arg-type]
        out.append("```")
        out.append("")
    if mtk_digest["milestones"]:
        out.append("### Key Boot / Init / Scan / State Milestones")
        out.append("```text")
        out.extend(mtk_digest["milestones"])  # type: ignore[arg-type]
        out.append("```")
        out.append("")

    # Section 5: Kernel & Wi-Fi Daemon Stream Digest
    out.append(
        f"## 5. Kernel & Wi-Fi Daemon Digest "
        f"(raw={stream_digest['total_raw']}L -> kept={stream_digest['kept_events']}L -> "
        f"grouped={stream_digest['grouped_events']}L; chatter_dropped={stream_digest['filtered_noise']}L)"
    )
    out.append("")
    if stream_digest["drv_avail_transitions"]:
        out.append("### `isDriverAvailable` Transitions")
        for tr in stream_digest["drv_avail_transitions"]:  # type: ignore[union-attr]
            out.append(f"- `{tr}`")
        out.append("")
    ioctls: Dict[Tuple[str, str, str, str], Dict[str, object]] = stream_digest["ioctls"]  # type: ignore[assignment]
    if ioctls:
        out.append("### IOCTL Summary (`EXTERNAL: Get/Set`)")
        out.append("")
        out.append("| Op | IOCTL | `isDriverAvailable` | Result | Count | Window |")
        out.append("|---|---|---|---|---|---|")
        # Sort FAIL results first, then by count descending
        sorted_iocs = sorted(
            ioctls.items(),
            key=lambda kv: (0 if "FAIL" in kv[0][3] else 1, -int(kv[1]["count"])),
        )
        for (op, name, avail, res), meta in sorted_iocs[:30]:
            win = f"{meta['first']}..{meta['last']}" if meta["first"] != meta["last"] else str(meta["first"])
            out.append(f"| `{op}` | `{name}` | `{avail}` | `{res}` | {meta['count']} | `{win}` |")
        if len(sorted_iocs) > 30:
            out.append(f"| ... | _({len(sorted_iocs) - 30} more IOCTL groups in `live/kernel-wifi-events.log`)_ | | | | |")
        out.append("")
    if stream_digest["daemon_errs"]:
        out.append("### Wi-Fi Daemon & KernelManager Errors (repeat-collapsed)")
        out.append("```text")
        out.extend(stream_digest["daemon_errs"])  # type: ignore[arg-type]
        out.append("```")
        out.append("")
    if stream_digest["key_lines"]:
        out.append("### High-Signal Kernel / WCL / Scan Lines (repeat-collapsed)")
        out.append("```text")
        out.extend(stream_digest["key_lines"])  # type: ignore[arg-type]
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
        description="Summarize an mt7902-live-monitor.sh capture into a compact DIGEST.md."
    )
    parser.add_argument("session_dir", type=Path, help="Path to mt7902-monitor-<timestamp> directory")
    parser.add_argument("--out", type=Path, default=None, help="Output markdown path (default: <session_dir>/DIGEST.md)")
    parser.add_argument("--write-events", action="store_true", help="Also write filtered live/kernel-wifi-events.log")
    parser.add_argument("--events-out", type=Path, default=None, help="Custom path for filtered kernel-wifi events log")
    args = parser.parse_args(argv)

    session_dir = args.session_dir.resolve()
    if not session_dir.is_dir():
        print(f"ERROR: session directory not found: {session_dir}", file=sys.stderr)
        return 1

    out_path = args.out if args.out is not None else (session_dir / "DIGEST.md")
    events_out = args.events_out
    if events_out is None and args.write_events:
        events_out = session_dir / "live/kernel-wifi-events.log"

    digest = generate_digest(session_dir, events_out=events_out)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(digest, encoding="utf-8")
    print(f"Wrote digest: {out_path} ({len(digest.splitlines())} lines, {human_bytes(len(digest.encode('utf-8')))})")
    if events_out is not None and events_out.is_file():
        ev_sz = events_out.stat().st_size
        ev_lines = sum(1 for _ in events_out.open("rb"))
        print(f"Wrote events: {events_out} ({ev_lines} lines, {human_bytes(ev_sz)})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
