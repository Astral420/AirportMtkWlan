#!/usr/bin/env python3
"""Read-only host capture for the MT7902 0027 DYWIFI test."""
import argparse
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
from datetime import datetime
import json
import math
from pathlib import Path
import plistlib
import re
import shlex
import subprocess
import sys
import tempfile
import time
from xml.parsers.expat import ExpatError

BUNDLE = "com.flxxxxddd.AirportMtkWlan"
UUID = "E6213563-F451-3943-A8CB-37553DBF811C"
REQUIRED = ("mtk_cc=PH", "mtk7902nohome=1", "mtk7902mcudiag=6", "mtk7902rxpath=1")
FORBIDDEN = ("mtk_skip", "mtk7902passive", "mtk7902scanwd")
KEYS = ("Mtk7902RxChanDiag", "Mtk7902JoinDiag", "Mtk7902AuthTxHistory", "MtkDebugLog")
MARKERS = ("0027 rxchan", "0026 arb", "0025 auth_tx", "0024 join=", "0022 RX path",
           "0011 scan", "0016 scan", "0017 scan", "AUTH retry", "ASSOC retry",
           "retries exhausted", "leave BSS")
PREDICATE = ('eventMessage CONTAINS[c] "handleMissedBeacons" OR '
             'eventMessage CONTAINS[c] "beacon miss" OR eventMessage CONTAINS[c] "WCLNetManager" OR '
             '(process == "kernel" AND eventMessage CONTAINS[c] "AirportMtkWlan")')
PCI = ["ioreg", "-a", "-l", "-w0", "-r", "-c", "IOPCIDevice", "-d", "1"]
FULL = ["ioreg", "-a", "-l", "-w0", "-p", "IOService"]
FULL_LIMIT = 24
MIB = 1024 * 1024


def wall(epoch):
    return datetime.fromtimestamp(epoch).astimezone().isoformat(timespec="milliseconds")


def clock():
    before = time.monotonic_ns()
    epoch = time.time()
    after = time.monotonic_ns()
    return {"epoch": epoch, "wall": wall(epoch), "mono_ms": (before + after) / 2e6,
            "clock_bracket_ms": (after - before) / 1e6}


def epoch_at(ms, sample):
    return sample["epoch"] + (ms - sample["mono_ms"]) / 1000


def write_new(path, data):
    with path.open("xb") as file:
        file.write(data if isinstance(data, bytes) else data.encode())


def record(path, data):
    with path.open("a", encoding="utf-8") as file:
        file.write(json.dumps(data) + "\n")


def command(argv, timeout=5):
    try:
        result = subprocess.run(argv, capture_output=True, timeout=timeout, check=False)
        error = result.stderr.decode(errors="replace").strip()
        return result.stdout, f"exit {result.returncode}: {error}" if result.returncode else error, result.returncode == 0
    except subprocess.TimeoutExpired as exc:
        return exc.stdout or b"", f"timed out after {timeout}s", False
    except OSError as exc:
        return b"", str(exc), False


def save_command(directory, name, argv, timeout=5, limit=MIB):
    out, error, ok = command(argv, timeout)
    if len(out) > limit:
        out = out[:limit]
        error += f"\nOutput exceeded {limit} bytes and was truncated."
        ok = False
    write_new(directory / name, out)
    if error:
        write_new(directory / (name + ".stderr"), error + "\n")
    return out.decode(errors="replace"), ok


def preflight(bootargs, loaded):
    issues = []
    args = shlex.split(bootargs)
    for required in REQUIRED:
        key = required.split("=")[0]
        values = [arg for arg in args if arg.split("=")[0] == key]
        if values != [required]:
            issues.append(f"Expected exactly {required}, found {values or 'absent'}")
    for arg in args:
        if arg.split("=")[0] in FORBIDDEN:
            issues.append(f"Expected unset, found {arg}")
    matches = [line for line in loaded.splitlines() if BUNDLE in line.split()]
    if len(matches) != 1 or UUID not in matches[0].upper().split():
        issues.append(f"Expected loaded {BUNDLE} UUID {UUID}; found {matches or 'no matching bundle'}")
    return issues


def walk(node):
    if isinstance(node, list):
        for child in node:
            yield from walk(child)
    elif isinstance(node, dict):
        yield node
        yield from walk(node.get("IORegistryEntryChildren", []))


def pci_diag(raw):
    devices = [entry for entry in walk(plistlib.loads(raw))
               if entry.get("IOName", "").lower() == "pci14c3,7902"]
    if len(devices) != 1:
        raise ValueError(f"expected one pci14c3,7902 node, found {len(devices)}")
    device = devices[0]
    return device.get("IORegistryEntryID"), {
        key: device[key] for key in KEYS if isinstance(device.get(key), str)
    }


def fields(line):
    return dict(re.findall(r"(\w+)=([^\s]+)", line))


class Join:
    def __init__(self, number, started, sample):
        self.number = number
        self.started = started
        self.start_epoch = epoch_at(started, sample)
        self.first_seen = sample["wall"]
        self.end = None
        self.connected = None
        self.latest = None
        self.snapshot = None
        self.first_snapshot = None
        self.first_rows = []
        self.rows = []
        self.chanspec = "unknown"

    def update(self, data, sample, rows=None):
        stage = data["stage"]
        at = int(data["at_ms"])
        if "request_chanspec" in data:
            self.chanspec = data["request_chanspec"]
        if "end_ms" in data:
            if stage == "complete" and data.get("active") == "1" and not self.connected:
                self.connected = (at, epoch_at(at, sample))
            end = int(data["end_ms"])
            if end and not self.end:
                self.end = (end, epoch_at(end, sample), stage)
            if not self.latest or at >= int(self.latest["at_ms"]):
                self.latest = data
        elif stage in ("leave", "replaced", "start-error", "driver-stopped", "wcl-stop"):
            if not self.end:
                self.end = (at, epoch_at(at, sample), stage)
        if rows is not None and (not self.snapshot or at >= int(self.snapshot["at_ms"])):
            if not self.first_snapshot:
                self.first_snapshot = data
                self.first_rows = rows
            self.snapshot, self.rows = data, rows

    def window(self):
        return {"join": self.number, "driver_start_ms": self.started,
                "start_epoch": self.start_epoch, "end_epoch": self.end[1] if self.end else None}


class Timeline:
    def __init__(self, directory, baseline):
        self.directory = directory
        self.baseline = baseline
        self.joins = {}
        self.previous = {}
        self.markers = set()
        self.node = None
        self.last_status = None
        self.last_sample = clock()

    def observe(self, raw, sample, source):
        self.last_sample = sample
        try:
            node, properties = pci_diag(raw)
            if self.node is None:
                self.node = node
            if node != self.node:
                raise ValueError(f"PCI registry identity changed from {self.node} to {node}")
        except (ValueError, plistlib.InvalidFileException, TypeError, ExpatError) as exc:
            self.status(f"{source} registry unavailable: {exc}", sample)
            return
        missing = [key for key in KEYS if key not in properties]
        self.status("Missing " + ", ".join(missing) if missing else "All diagnostic properties present", sample)
        changes = {key: properties.get(key) for key in KEYS[:-1]
                   if properties.get(key) != self.previous.get(key)}
        self.previous = properties
        fresh = []
        for line in properties.get("MtkDebugLog", "").splitlines():
            if any(marker in line for marker in MARKERS) and line not in self.markers:
                self.markers.add(line)
                fresh.append(line)
        if changes or fresh:
            record(self.directory / "diagnostics.jsonl",
                   {"sample": sample, "source": source, "properties": changes, "markers": fresh})
        for line in fresh:
            if "0024 join=" in line or "0027 rxchan join=" in line:
                self.update(fields(line), sample)
        for key in ("Mtk7902JoinDiag", "Mtk7902RxChanDiag"):
            lines = (changes.get(key) or "").splitlines()
            if lines:
                header = fields(lines[0])
                rows = [fields(line) for line in lines[1:]
                        if line.startswith("0027 rxchan ") and fields(line).get("join") == header.get("join")]
                self.update(header, sample, rows if key == "Mtk7902RxChanDiag" else None)

    def status(self, message, sample):
        if message != self.last_status:
            record(self.directory / "status.jsonl", {"sample": sample, "status": message})
            self.last_status = message

    def update(self, data, sample, rows=None):
        start = data.get("start_ms", data.get("started_ms", ""))
        required = ["join", "at_ms"]
        if "end_ms" in data:
            required += ["end_ms", "peer", "frames", "selected", "scanning", "off_channel", "unknown",
                         "pre_peer", "late", "fill_fail", "late_fill_fail", "retries", "join_chan",
                         "first_auth_ms", "first_auth_peer", "first_auth_frames"]
        if not data.get("stage") or not start.isdecimal() or not all(
            data.get(key, "").isdecimal() for key in required
        ):
            return
        started, number = int(start), int(data["join"])
        if not number or not self.baseline <= started <= int(sample["mono_ms"]) + 100:
            return
        if number not in self.joins:
            self.joins[number] = Join(number, started, sample)
        join = self.joins[number]
        if join.started == started:
            join.update(data, sample, rows)


def full_snapshot(directory, label):
    sample = clock()
    path = directory / f"{label}.plist"
    out, error, ok = command(FULL, 8)
    if len(out) > 48 * MIB:
        out = out[:48 * MIB]
        error += "\nSnapshot exceeded 48 MiB and was truncated."
        ok = False
    write_new(path, out)
    if error:
        write_new(path.with_suffix(".stderr"), error + "\n")
    record(directory / "snapshots.jsonl", {"sample": sample, "file": path.name,
                                          "finished": clock(), "complete": ok})
    return out, sample, ok


def summary(timeline, outcome):
    lines = [f"MT7902 0027 capture outcome: {outcome}",
             f"Last diagnostic status: {timeline.last_status or 'unavailable'}",
             "Driver times are mach_absolute_time milliseconds. Wall times are estimated using the host clock at observation.",
             "Poll samples and full snapshots can miss a property replaced by a quick retry. See diagnostics.jsonl.",
             "Rows are raw RXD3 values. Scan flags reflect driver state at host arrival; queued RX can cross a scan boundary.",
             "Late arrivals have a separate window of up to two seconds and can include new scan traffic."]
    if not timeline.joins:
        lines.append("No new driver join ID was observed. Missing or stale diagnostics leave join activity uncertain.")
    for join in sorted(timeline.joins.values(), key=lambda item: item.started):
        lines += ["", f"Join {join.number}: began {wall(join.start_epoch)} (driver {join.started} ms); "
                  f"first observed {join.first_seen}; requested chanspec {join.chanspec}"]
        if join.connected:
            lines.append(f"  WCL success {wall(join.connected[1])} (driver {join.connected[0]} ms)")
        if join.end:
            lines.append(f"  End {wall(join.end[1])} (driver {join.end[0]} ms, {join.end[2]})")
        else:
            lines.append("  End unobserved")
        if not join.latest:
            lines.append("  0027 counters unavailable; RX channel unknown")
            continue
        data = join.latest
        frames = int(data["frames"])
        latest_time = wall(join.start_epoch + (int(data["at_ms"]) - join.started) / 1000)
        lines.append(f"  Latest totals ~{latest_time} (driver {data['at_ms']} ms, {data['stage']}, peer {data['peer']}): "
                     + " ".join(f"{key}={data[key]}" for key in
                                ("frames", "selected", "scanning", "off_channel", "unknown",
                                 "pre_peer", "late", "fill_fail", "late_fill_fail", "retries")))
        if frames == 0:
            lines.append("  RX channel unknown: zero accepted active RX buffers through this sample.")
        lines.append(f"  Successful join channel recorded for this peer: {data['join_chan'] if data['join_chan'] != '0' else 'unknown'}")
        auth = int(data["first_auth_ms"])
        if auth:
            lines.append(f"  First AUTH doorbell driver {auth} ms (~{wall(join.start_epoch + (auth - join.started) / 1000)}), "
                         f"peer {data['first_auth_peer']}, prior active frames {data['first_auth_frames']}")
        else:
            lines.append("  First AUTH doorbell unobserved in these totals")
        if join.snapshot:
            first, last = join.first_snapshot, join.snapshot
            lines.append(f"  First/latest channel publications at driver {first['at_ms']}/{last['at_ms']} ms; "
                         f"latest rx_cons={last.get('rx_cons')} rx_dma={last.get('rx_dma')} delivered={last.get('delivered')}")
            if last["at_ms"] != data["at_ms"]:
                lines.append("  Channel rows and latest totals come from different observations.")
            if frames and not any(int(row.get("frames", 0)) for row in join.rows):
                lines.append("  Active RX channel unknown from retained rows.")
            publications = [("latest", join.rows)]
            if first is not last:
                publications.insert(0, ("first", join.first_rows))
            for label, rows in publications:
                lines.append(f"    {label} publication: " + ("rows below" if rows else "no populated rows"))
                for row in rows:
                    label = (f"raw channel {row['chan']}" if "chan" in row
                             else f"aggregate of {row.get('rows', '?')} other rows")
                    lines.append(f"      {label}: " + " ".join(f"{key}={row.get(key, '?')}" for key in
                                                               ("frames", "selected", "scanning", "late")))
        else:
            lines.append("  Per-channel property unavailable for this join; RX channel unknown.")
        if (not join.end and timeline.last_sample["mono_ms"] - int(data["at_ms"]) > 3000
                or join.end and int(data["at_ms"]) < join.end[0]):
            lines.append("  Latest 0027 totals may be stale or incomplete.")
    return "\n".join(lines) + "\n"


def capture(directory, args):
    bootargs, boot_ok = save_command(directory, "kernel-boot-args.txt", ["sysctl", "-n", "kern.bootargs"])
    loaded, loaded_ok = save_command(directory, "kextstat.txt", ["kextstat"])
    save_command(directory, "nvram-boot-args.txt", ["nvram", "boot-args"])
    save_command(directory, "boot-time.txt", ["sysctl", "kern.boottime"])
    try:
        issues = preflight(bootargs, loaded)
    except ValueError as exc:
        issues = [f"Could not parse effective boot arguments: {exc}"]
    if not boot_ok or not loaded_ok:
        issues.append("Effective boot arguments or loaded kext lookup failed. See the retained command output.")
    write_new(directory / "preflight.txt", "\n".join(issues) + "\n" if issues else "Effective arguments and loaded UUID verified.\n")
    if issues:
        print("\n".join(issues), file=sys.stderr)
        return 2

    if "mach_absolute_time" not in time.get_clock_info("monotonic").implementation:
        raise ValueError("Capture requires a Python 3 whose monotonic clock uses mach_absolute_time.")
    print(f"Verified loaded UUID {UUID} and effective MT7902 boot arguments.", flush=True)
    _, _, baseline_ok = full_snapshot(directory, "before-enable")
    raw, error, ok = command(PCI)
    sample = clock()
    timeline = Timeline(directory, int(sample["mono_ms"]))
    if ok:
        timeline.observe(raw, sample, "baseline")
    else:
        timeline.status(f"Baseline PCI query failed: {error}", sample)
    if not baseline_ok:
        print("Full baseline snapshot failed. See before-enable.stderr.", file=sys.stderr)
    ready = clock()
    timeline.baseline = int(ready["mono_ms"])
    write_new(directory / "ready.json", json.dumps(ready, indent=2) + "\n")
    print("Ready. Enable Wi-Fi and select DYWIFI manually now. Use Ctrl-C to end and save.", flush=True)

    started = time.monotonic()
    pending = {}
    scheduled = set()
    latest_ip = None
    next_ip = started
    last_ip_ok = False
    full_count = 0
    snapshot_job = None
    outcome = "capture interrupted"
    try:
        with ThreadPoolExecutor(max_workers=1) as worker:
            try:
                while True:
                    tick = time.monotonic()
                    raw, error, ok = command(PCI, 2)
                    sample = clock()
                    if ok:
                        timeline.observe(raw, sample, "PCI poll")
                    else:
                        timeline.status(f"PCI poll failed: {error}", sample)
                    now = time.monotonic()
                    if now >= next_ip:
                        ip, ip_error, last_ip_ok = command(["ipconfig", "getifaddr", args.interface], 2)
                        observed = (ip.decode(errors="replace").strip(), ip_error)
                        if observed != latest_ip:
                            record(directory / "ip-timeline.jsonl",
                                   {"sample": clock(), "address": observed[0], "error": observed[1]})
                            latest_ip = observed
                        next_ip = now + 2
                    for join in timeline.joins.values():
                        milestones = [("first-seen", now)]
                        if join.first_snapshot:
                            milestones.append(("first-channel-sample", now))
                        if join.connected:
                            milestones.append(("connected", now))
                        if join.end:
                            milestones.extend([("end", now), ("end-plus-3", join.end[0] / 1000 + 3)])
                        for label, due in milestones:
                            name = f"join-{join.number}-{label}"
                            if name not in scheduled:
                                scheduled.add(name)
                                pending[name] = due
                    due = [name for name, at in pending.items() if now >= at]
                    if snapshot_job and snapshot_job.done():
                        snapshot_job.result()
                        snapshot_job = None
                    if due and not snapshot_job:
                        for name in due:
                            del pending[name]
                            print(name, flush=True)
                        if full_count < FULL_LIMIT - 2:
                            full_count += 1
                            # Coalesce milestones observed in the same poll into one full snapshot.
                            label = f"event-{full_count:02d}"
                            record(directory / "events.jsonl",
                                   {"sample": clock(), "file": label + ".plist", "events": due})
                            snapshot_job = worker.submit(full_snapshot, directory, label)
                        else:
                            timeline.status("Full snapshot budget reached; continuing PCI polls", clock())

                    joins = list(timeline.joins.values())
                    active_success = [join for join in joins if join.connected and not join.end]
                    closed_success = [join for join in joins if join.connected and join.end]
                    closed = [join for join in joins if join.end]
                    if not joins and now - started >= args.wait:
                        outcome = "no new join observed before the wait limit"
                        break
                    if active_success and now >= active_success[-1].connected[0] / 1000 + args.connected:
                        outcome = "WCL success and observation complete"
                        break
                    if closed and len(joins) == len(closed) and now >= max(j.end[0] for j in closed) / 1000 + 10:
                        if closed_success or len(closed) >= args.attempts:
                            outcome = ("WCL success followed by closure" if closed_success
                                       else f"{len(closed)} closed joins observed")
                            break
                    if joins and not active_success and now - started >= args.timeout:
                        outcome = "join observation timed out"
                        break
                    if now - started >= max(args.wait, args.timeout) + args.connected:
                        outcome = "overall capture limit reached"
                        break
                    time.sleep(max(0, 0.6 - (time.monotonic() - tick)))
            except KeyboardInterrupt:
                print("\nEnding capture and saving evidence.", flush=True)
        if snapshot_job:
            snapshot_job.result()
    finally:
        out, sample, ok = full_snapshot(directory, "final")
        if ok:
            timeline.observe(out, sample, "final full snapshot")
        else:
            timeline.status("Final full registry snapshot failed", sample)
        _, final_ip = save_command(directory, f"{args.interface}-ip.txt", ["ipconfig", "getifaddr", args.interface])
        text = summary(timeline, outcome)
        text += f"\nIP on {args.interface}: " + ("present at final check" if final_ip
                                                  else "observed earlier" if last_ip_ok or any_ip(directory)
                                                  else "unavailable") + "\n"
        write_new(directory / "summary.txt", text)
        write_new(directory / "join-windows.json",
                  json.dumps({"capture_end_epoch": time.time(),
                              "windows": [join.window() for join in timeline.joins.values()]}, indent=2) + "\n")
        minutes = max(1, math.ceil((time.monotonic() - started) / 60) + 1)
        _, log_ok = save_command(directory, "wifi-events.log",
                                 ["/usr/bin/log", "show", "--last", f"{minutes}m", "--style", "syslog",
                                  "--info", "--debug", "--predicate", PREDICATE], 45, 16 * MIB)
        if not log_ok:
            print("Unified log collection failed or was truncated. See wifi-events.log.stderr.", file=sys.stderr)
        print(text, end="")
    return 0


def any_ip(directory):
    path = directory / "ip-timeline.jsonl"
    return path.exists() and any(json.loads(line)["address"] for line in path.read_text().splitlines())


MAC = re.compile(r"[0-9a-f]{2}(?::[0-9a-f]{2}){5}", re.I)
AIR_TYPES = re.compile(r"\b(Beacon|Probe Request|Probe Response|Authentication|"
                       r"(?:Re)?Association (?:Request|Response)|Disassociation|DeAuthentication)\b", re.I)
PACKET_LIMIT = 2_000_000


def analyze(directory, args):
    data = json.loads((args.capture_dir / "join-windows.json").read_text())
    windows = sorted(data["windows"], key=lambda item: item["start_epoch"])
    counts = [Counter() for _ in windows]
    evidence = [0] * len(windows)
    sta, ap = args.station.lower(), args.bssid.lower()
    first = last = None
    packets = 0
    ends = [air_end(item, windows, index, data) for index, item in enumerate(windows)]
    with (directory / "tcpdump.stderr").open("xb") as errors, (
        directory / "matched-frames.txt"
    ).open("x", encoding="utf-8") as matches:
        argv = ["tcpdump", "-nn", "-tt", "-e", "-l", "-r", str(args.pcap.resolve()), "-c", str(PACKET_LIMIT)]
        write_new(directory / "tcpdump-command.txt", shlex.join(argv) + "\n")
        with subprocess.Popen(argv, stdout=subprocess.PIPE, stderr=errors, text=True, errors="replace") as process:
            for line in process.stdout:
                timestamp, _, frame = line.partition(" ")
                try:
                    epoch = float(timestamp) + args.offset
                except ValueError:
                    continue
                packets += 1
                first = epoch if first is None else min(first, epoch)
                last = epoch if last is None else max(last, epoch)
                kind = AIR_TYPES.search(frame)
                if not kind:
                    continue
                addresses = {role: address.lower() for role, address in re.findall(
                    r"\b(SA|DA|BSSID):(" + MAC.pattern + ")", frame, re.I)}
                label = kind[0].lower()
                source, destination = addresses.get("SA"), addresses.get("DA")
                if label == "beacon" and addresses.get("BSSID") == ap:
                    group = "AP beacon"
                elif source == sta and destination == ap:
                    group = f"STA→AP {label}"
                elif source == ap and destination == sta:
                    group = f"AP→STA {label}"
                else:
                    continue
                for index, item in enumerate(windows):
                    if item["start_epoch"] - args.pad <= epoch <= ends[index] + args.pad:
                        counts[index][group] += 1
                        if evidence[index] < 80 and label != "beacon":
                            matches.write(f"join {item['join']} {wall(epoch)} {line}")
                            evidence[index] += 1
            status = process.wait()

    decoder = (directory / "tcpdump.stderr").read_text(errors="replace")
    result = [f"PCAP: {args.pcap.resolve()}", f"Station {sta}, AP {ap}",
              f"Applied offset {args.offset:+g}s to MacBook timestamps to estimate host time, "
              f"with ±{args.pad:g}s padding per window.",
              "MacBook clock offset and drift are unverified. Padded windows can overlap and count one frame for multiple joins.",
              "Counts cover decoded, address-matched management frames. Capture gaps, tuning, RF loss, and decode failures limit inference."]
    result.append(f"Decoded timestamped packets: {packets}. " +
                  (f"Aligned timestamp range {wall(first)} to {wall(last)}." if packets else "Coverage unavailable."))
    if status or packets >= PACKET_LIMIT or re.search(r"truncat|unsupported", decoder, re.I):
        result.append(f"Decode incomplete or capped (tcpdump exit {status}, limit {PACKET_LIMIT}). See tcpdump.stderr.")
    wireless = re.search(r"link-type (?:IEEE802_11|PRISM_HEADER)", decoder)
    if packets and not wireless:
        result.append("Could not verify an 802.11 link type. See tcpdump.stderr.")
    if not windows:
        result.append("No observed join windows to compare.")
    for index, item in enumerate(windows):
        start = item["start_epoch"]
        end = ends[index]
        coverage = (
            "outside decoded coverage" if first is None or end < first or start > last
            else "partial timestamp overlap" if start < first or end > last
            else "inside decoded timestamp range")
        end_label = "estimated end" if item["end_epoch"] is None else "driver end"
        result.append(f"Join {item['join']} ~{wall(start)} to ~{wall(end)} ({end_label}, {coverage}): "
                      + (", ".join(f"{kind}={count}" for kind, count in sorted(counts[index].items()))
                         or "zero matching decoded management frames"))
    text = "\n".join(result) + "\n"
    write_new(directory / "air-summary.txt", text)
    print(text, end="")
    return 1 if status or (packets and not wireless) else 0


def air_end(item, windows, index, data):
    if item["end_epoch"] is not None:
        return item["end_epoch"]
    if index + 1 < len(windows):
        return windows[index + 1]["start_epoch"]
    return data["capture_end_epoch"]


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    sub = cli.add_subparsers(dest="mode", required=True)
    live = sub.add_parser("capture", help="observe a manual Wi-Fi join")
    live.add_argument("--interface", default="en1")
    live.add_argument("--wait", type=int, default=120, choices=range(1, 301), metavar="SECONDS")
    live.add_argument("--timeout", type=int, default=300, choices=range(1, 601), metavar="SECONDS")
    live.add_argument("--connected", type=int, default=600, choices=range(1, 601), metavar="SECONDS")
    live.add_argument("--attempts", type=int, default=4, choices=range(1, 9), metavar="COUNT")
    air = sub.add_parser("analyze", help="read an existing MacBook pcap and host capture")
    air.add_argument("capture_dir", type=Path)
    air.add_argument("pcap", type=Path)
    air.add_argument("--station", required=True)
    air.add_argument("--bssid", required=True)
    air.add_argument("--offset", type=float, default=0, help="seconds to add to pcap timestamps")
    air.add_argument("--pad", type=float, default=2, help="seconds to pad each join boundary")
    args = cli.parse_args()
    if args.mode == "capture" and not re.fullmatch(r"en[0-9]+", args.interface):
        cli.error("--interface must be an en interface such as en1.")
    if args.mode == "analyze" and (not all(MAC.fullmatch(mac) for mac in (args.station, args.bssid))
                                  or args.station.lower() == args.bssid.lower()
                                  or not args.pcap.is_file()
                                  or not math.isfinite(args.offset) or abs(args.offset) > 86400
                                  or not 0 <= args.pad <= 60):
        cli.error("Supply a regular pcap file, two distinct MAC addresses, an offset within ±86400s and padding of 0–60s.")
    directory = Path(tempfile.mkdtemp(
        prefix=f"MT7902-0027-{args.mode}-{datetime.now():%Y%m%d-%H%M%S}.",
        dir=Path.home() / "Desktop"))
    print(f"Output: {directory}", flush=True)
    try:
        return capture(directory, args) if args.mode == "capture" else analyze(directory, args)
    except (OSError, ValueError, KeyError) as exc:
        print(f"Capture tool stopped: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
