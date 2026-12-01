#!/usr/bin/env python3
"""Read-only host capture and optional pcap comparison for MT7902 0028."""
import argparse
from datetime import datetime
import math
from pathlib import Path
import re
import runpy
import sys
import tempfile

PROPERTY = "Mtk7902AuthTxStatus"
UUID = "9DB51600-4BE5-34F6-891B-07C212CC0F32"
COUNTERS = ("issued", "unmatched", "malformed", "skipped", "unmatched_samples")

# Isolate the 0028 settings in this process and reuse the 0027 recorder,
# including snapshots, join-window detection and optional pcap analysis.
ENGINE = runpy.run_path(str(Path(__file__).with_name("mt7902-capture-0027.py")))
capture = ENGINE["capture"]
engine_globals = capture.__globals__


class Timeline(ENGINE["Timeline"]):
    def __init__(self, directory, baseline):
        super().__init__(directory, baseline)
        self.txs = {}
        self.txs_baseline = None
        self.txs_latest = None
        self.txs_unmatched = []

    def observe(self, raw, sample, source):
        super().observe(raw, sample, source)
        if self.last_status and "registry unavailable:" in self.last_status:
            return

        for line in self.previous.get(PROPERTY, "").splitlines():
            if not line.startswith("0028 txs "):
                continue
            fields = ENGINE["fields"](line)
            if all(fields.get(key, "").isdecimal() for key in COUNTERS):
                self.txs_latest = {key: int(fields[key]) for key in COUNTERS}
                if source == "baseline":
                    self.txs_baseline = self.txs_latest
            elif source != "baseline" and all(fields.get(key, "").isdecimal() for key in ("join", "start_ms", "pid")):
                start, number, pid = (int(fields[key]) for key in ("start_ms", "join", "pid"))
                if self.baseline <= start <= int(sample["mono_ms"]) + 100 and 3 <= pid <= 127:
                    key = (number, start)
                    previous = self.txs.get(key)
                    if not previous or previous["state"] != "matched":
                        if fields.get("state") in ("pending", "matched", "reset"):
                            self.txs[key] = fields

        if source == "baseline":
            return
        for line in sorted(self.markers):
            if "0028 txs unmatched " not in line:
                continue
            at = ENGINE["fields"](line).get("at_ms", "")
            if at.isdecimal() and self.baseline <= int(at) <= int(sample["mono_ms"]) + 100:
                if line not in self.txs_unmatched:
                    self.txs_unmatched.append(line)


def summary(timeline, outcome):
    lines = [ENGINE["summary"](timeline, outcome).replace("MT7902 0027 capture", "MT7902 0028 capture", 1),
             "Host TX status (TXS) for the first eligible AUTH submission per join"]
    observed = {(join.number, join.started) for join in timeline.joins.values()}
    for number, start in sorted(observed | timeline.txs.keys(), key=lambda item: item[1]):
        row = timeline.txs.get((number, start))
        prefix = f"  Join {number} (start {start} ms)"
        if not row:
            lines.append(f"{prefix}: request unobserved; ACK and timeout unknown.")
            continue
        context = " ".join(f"{key}={row.get(key, '?')}" for key in
                           ("peer", "epoch", "token", "wcid", "pid", "submit_ms"))
        if row["state"] != "matched":
            lines.append(f"{prefix}: report absent through latest TXS sample ({row['state']}); "
                         f"ACK and timeout unknown. {context}")
            continue
        status = " ".join(f"{key}={row.get(key, '?')}" for key in
                          ("report_ms", "late", "ack", "ack_error", "ack_timeout",
                           "rts_timeout", "queue_timeout", "txop_timeout", "raw"))
        lines.append(f"{prefix}: matched {context} {status}")
    if not observed and not timeline.txs:
        lines.append("  No join or TXS request observed; ACK and timeout unknown.")
    if timeline.txs_latest is None:
        lines.append("TXS counter publication unobserved.")
    else:
        latest = timeline.txs_latest
        lines.append("Latest driver-instance totals: " + " ".join(f"{key}={latest[key]}" for key in COUNTERS))
        if timeline.txs_baseline is not None and all(latest[k] >= timeline.txs_baseline[k] for k in COUNTERS):
            lines.append("Counter deltas since baseline: " + " ".join(
                f"{key}={latest[key] - timeline.txs_baseline[key]}" for key in COUNTERS))
        else:
            lines.append("Counter deltas unavailable; totals may include activity before this capture.")
    lines.append(f"Unmatched TXS samples observed in this capture: {len(timeline.txs_unmatched)}")
    lines.extend(f"  {line}" for line in timeline.txs_unmatched)
    lines.append("TXS is independent of DMA cleanup and TX-free. Compare with the external radio capture.")
    return "\n".join(lines) + "\n"


engine_globals.update(
    UUID=UUID,
    KEYS=ENGINE["KEYS"][:-1] + (PROPERTY, ENGINE["KEYS"][-1]),
    MARKERS=ENGINE["MARKERS"] + ("0028 txs unmatched ",),
    Timeline=Timeline,
    summary=summary,
)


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
    mac = ENGINE["MAC"]
    if args.mode == "analyze" and (not all(mac.fullmatch(x) for x in (args.station, args.bssid))
                                  or args.station.lower() == args.bssid.lower()
                                  or not args.pcap.is_file()
                                  or not math.isfinite(args.offset) or abs(args.offset) > 86400
                                  or not 0 <= args.pad <= 60):
        cli.error("Supply a regular pcap file, two distinct MAC addresses, an offset within ±86400s and padding of 0–60s.")
    directory = Path(tempfile.mkdtemp(
        prefix=f"MT7902-0028-{args.mode}-{datetime.now():%Y%m%d-%H%M%S}.",
        dir=Path.home() / "Desktop"))
    print(f"Output: {directory}", flush=True)
    try:
        return capture(directory, args) if args.mode == "capture" else ENGINE["analyze"](directory, args)
    except (OSError, ValueError, KeyError) as exc:
        print(f"Capture tool stopped: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
