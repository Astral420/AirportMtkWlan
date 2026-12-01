#!/usr/bin/env python3
"""Read-only host capture and optional pcap comparison for MT7902 0029."""
import argparse
from datetime import datetime
import math
from pathlib import Path
import re
import runpy
import sys
import tempfile

PROPERTY29 = "Mtk7902TxDoneDiag"
UUID = "9E898587-E22A-3C7F-9FC8-8D4F079B4208"
COUNTERS29 = ("events", "matched", "late", "duplicate", "conflict", "stale",
              "unissued", "wrong_wcid", "unsupported", "inner_empty", "short",
              "empty", "ignored", "wrapped", "samples")

# Reuse the 0028 settings and its 0027 recorder (snapshots, join windows,
# CTRL-C handling and optional pcap analysis) without changing either tool.
ENGINE = runpy.run_path(str(Path(__file__).with_name("mt7902-capture-0028.py")))
capture = ENGINE["capture"]
engine_globals = capture.__globals__


class Timeline(engine_globals["Timeline"]):
    def __init__(self, directory, baseline):
        super().__init__(directory, baseline)
        self.txdone = {}
        self.txdone_latest = None
        self.txdone_baseline = None

    def observe(self, raw, sample, source):
        super().observe(raw, sample, source)
        if self.last_status and "registry unavailable:" in self.last_status:
            return

        for line in self.previous.get(PROPERTY29, "").splitlines():
            if not line.startswith("0029 txdone "):
                continue
            fields = engine_globals["fields"](line)
            if line.startswith("0029 txdone epoch="):
                if all(fields.get(key, "").isdecimal() for key in COUNTERS29):
                    self.txdone_latest = {key: int(fields[key]) for key in COUNTERS29}
                    if source == "baseline":
                        self.txdone_baseline = self.txdone_latest
                continue
            if source == "baseline":
                continue
            at = fields.get("at_ms", "")
            if not at.isdecimal() or not fields.get("state"):
                continue
            at = int(at)
            if not self.baseline <= at <= int(sample["mono_ms"]) + 100:
                continue
            key = line
            self.txdone[key] = fields


def summary(timeline, outcome):
    base = ENGINE["summary"](timeline, outcome).replace(
        "MT7902 0028 capture", "MT7902 0029 capture", 1)
    lines = [base.rstrip("\n"),
             "MCU_EVENT_TX_DONE (0x0f) evidence for the retained 0028 first-AUTH requests",
             "Firmware completion and wireless result are independent observations.",
             "Outer status, reason and tx_cnt are raw firmware fields."]

    rows = sorted(timeline.txdone.values(),
                  key=lambda row: int(row["at_ms"]))
    by_join = {}
    anomalies = []
    for row in rows:
        join = row.get("join", "")
        start = row.get("start_ms", "")
        matched = (row.get("state") == "matched" and row.get("completion") == "observed"
                   and row.get("identity") in ("outer", "outer+inner")
                   and join.isdecimal() and start.isdecimal() and int(join) and int(start))
        if matched:
            by_join.setdefault((int(join), int(start)), []).append(row)
        else:
            anomalies.append(row)

    pairs = ({(join.number, join.started) for join in timeline.joins.values()}
             | timeline.txs.keys() | by_join.keys())
    for number, start in sorted(pairs, key=lambda item: item[1]):
        prefix = f"  Join {number} (start {start} ms)"
        matched = by_join.get((number, start), [])
        if not matched:
            lines.append(f"{prefix}: no correlated MCU TX_DONE observed. "
                         "Firmware completion unknown. ACK and timeout unknown.")
            continue
        for row in matched[:4]:
            submit = row.get("submit_ms", "")
            delta = (int(row["at_ms"]) - int(submit)
                     if submit.isdecimal() else None)
            detail = " ".join(f"{key}={row.get(key, '?')}" for key in
                              ("state", "identity", "late", "at_ms", "peer", "epoch", "token",
                               "submit_ms", "outer_pid",
                               "outer_wcid", "outer_status", "tx_cnt", "outer_reason",
                               "inner", "inner_words", "inner_format", "inner_pid", "inner_wcid"))
            timeouts = ("ack_timeout", "rts_timeout", "queue_timeout", "txop_timeout")
            if (row.get("identity") == "outer+inner" and row.get("inner") == "valid"
                    and row.get("inner_words") == "7" and row.get("inner_host") == "1"
                    and row.get("inner_format") in ("0", "1")
                    and row.get("inner_pid") == row.get("outer_pid")
                    and row.get("inner_wcid") == row.get("outer_wcid")
                    and row.get("ack") in ("error-bits-clear", "error-bits-set")
                    and all(row.get(key) in ("0", "1") for key in timeouts)):
                detail += " " + " ".join(f"{key}={row[key]}" for key in ("ack", *timeouts))
            else:
                detail += " ACK and timeout unknown."
            if delta is not None:
                detail += f" dt_ms={delta}"
            lines.append(f"{prefix}: firmware completion observed. {detail}")
        if len(matched) > 4:
            lines.append(f"{prefix}: {len(matched) - 4} more correlated rows follow in diagnostics.jsonl.")

    if not pairs:
        lines.append("  No join observed; no correlated MCU TX_DONE observed.")
    lines.append(f"Relevant MCU TX_DONE rows retained in this capture: {len(rows)}")
    if anomalies:
        lines.append("Anomalous or uncorrelated MCU TX_DONE rows (bounded):")
        for row in anomalies[:24]:
            lines.append("  " + " ".join(f"{key}={row.get(key, '?')}" for key in
                                         ("state", "at_ms", "len", "avail", "outer_pid",
                                          "outer_wcid", "outer_status", "tx_cnt",
                                          "outer_reason", "inner", "inner_words", "inner_pid",
                                          "inner_wcid")))
        if len(anomalies) > 24:
            lines.append(f"  {len(anomalies) - 24} more anomalous rows omitted.")
    if timeline.txdone_latest is None:
        lines.append("MCU TX_DONE counter publication unobserved.")
    else:
        latest = timeline.txdone_latest
        lines.append("Latest MCU TX_DONE totals: " +
                     " ".join(f"{key}={latest[key]}" for key in COUNTERS29))
        if timeline.txdone_baseline is not None and all(
                latest[key] >= timeline.txdone_baseline[key] for key in COUNTERS29):
            lines.append("MCU TX_DONE deltas since baseline: " + " ".join(
                f"{key}={latest[key] - timeline.txdone_baseline[key]}" for key in COUNTERS29))
        else:
            lines.append("MCU TX_DONE deltas unavailable; totals may include activity before this capture.")
    lines.append("Compare the MCU event with direct TXS, DMA cleanup, firmware TX-free, "
                 "and the independent radio capture.")
    return "\n".join(lines) + "\n"


engine_globals.update(
    UUID=UUID,
    KEYS=engine_globals["KEYS"][:-1] + (PROPERTY29, engine_globals["KEYS"][-1]),
    MARKERS=engine_globals["MARKERS"] + ("0029 txdone ",),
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
    mac = engine_globals["MAC"]
    if args.mode == "analyze" and (not all(mac.fullmatch(x) for x in (args.station, args.bssid))
                                  or args.station.lower() == args.bssid.lower()
                                  or not args.pcap.is_file()
                                  or not math.isfinite(args.offset) or abs(args.offset) > 86400
                                  or not 0 <= args.pad <= 60):
        cli.error("Supply a regular pcap file, two distinct MAC addresses, an offset within ±86400s and padding of 0–60s.")
    directory = Path(tempfile.mkdtemp(
        prefix=f"MT7902-0029-{args.mode}-{datetime.now():%Y%m%d-%H%M%S}.",
        dir=Path.home() / "Desktop"))
    print(f"Output: {directory}", flush=True)
    try:
        return capture(directory, args) if args.mode == "capture" else engine_globals["analyze"](directory, args)
    except (OSError, ValueError, KeyError) as exc:
        print(f"Capture tool stopped: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
