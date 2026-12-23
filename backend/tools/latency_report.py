"""Capture-to-notification report from the database. It only reports what was measured.

  python tools/latency_report.py [--type cry_start] [--from UNIX] [--to UNIX] [--serial-log FILE] [--csv FILE]

--serial-log: a saved board console log. Its "CRYEVT id=3-17 t_ms=..." lines are the list of triggered
events, so events that never reached the backend are counted as failures too.
"""
from __future__ import annotations

import argparse
import csv
import re
import sqlite3
import statistics
import sys
from pathlib import Path
from typing import Any

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from app.config import load

NEEDED = 10
STEPS = (
    ("event_to_received_s", "device event -> backend"),
    ("received_to_shown_s", "backend -> phone (phone clock)"),
    ("received_to_confirm_s", "backend -> phone confirmed (server clock)"),
    ("event_to_shown_s", "device event -> notification shown"),
)
QUERY = """SELECT e.id,e.device_event_id,e.type,e.device_ts,e.device_ts_source,e.received_ts,e.late,
a.id IS NOT NULL AS alerted,a.shown_ts,a.shown_received_ts FROM events e LEFT JOIN alerts a ON a.id=e.id
WHERE e.source='device' AND e.type=? AND e.received_ts>=? AND e.received_ts<=? ORDER BY e.id"""


def rows(path: Path, kind: str, start: float, end: float) -> tuple[str, list[dict[str, Any]]]:
    con = sqlite3.connect(f"{path.resolve().as_uri()}?mode=ro", uri=True)
    con.row_factory = sqlite3.Row
    try:
        device = con.execute("SELECT value FROM meta WHERE key='device_id'").fetchone()[0]
        out = [dict(r) for r in con.execute(QUERY, (kind, start, end))]
    finally:
        con.close()
    for r in out:
        event = r["device_ts"] if r["device_ts_source"] == "rtc" else None  # never use an estimated time here
        def gap(a: float | None, b: float | None) -> float | None:
            return None if a is None or b is None else round(b - a, 3)
        r["event_to_received_s"] = gap(event, r["received_ts"])
        r["received_to_shown_s"] = gap(r["received_ts"], r["shown_ts"])
        r["received_to_confirm_s"] = gap(r["received_ts"], r["shown_received_ts"])
        r["event_to_shown_s"] = gap(event, r["shown_ts"])
    return device, out


def report(device: str, data: list[dict[str, Any]], serial_ids: list[str] | None = None) -> str:
    lines = []
    if device.endswith("-sim"):
        lines.append("*** SIMULATED DATA - NOT EVIDENCE OF THE REAL SYSTEM ***")
    fresh = [r for r in data if not r["late"]]
    alerted = [r for r in fresh if r["alerted"]]
    shown = [r for r in alerted if r["shown_ts"] is not None]
    lines += [
        f"device {device}",
        f"events received            : {len(data)} ({len(data) - len(fresh)} late: sent after an offline period, no alert)",
        f"alerts raised              : {len(alerted)}",
        f"suppressed by debounce     : {len(fresh) - len(alerted)}",
        f"shown on phone (success)   : {len(shown)}",
        f"no 'shown' report (failed) : {len(alerted) - len(shown)}",
    ]
    if serial_ids is None:
        lines.append("events lost before backend : NOT YET MEASURED (give --serial-log)")
    else:
        known = {r["device_event_id"] for r in data}
        lost = [i for i in serial_ids if i not in known]
        lines.append(f"events lost before backend : {len(lost)} of {len(serial_ids)} in the serial log {lost or ''}".rstrip())
    for key, title in STEPS:
        values = [r[key] for r in shown if r[key] is not None]
        if values:
            lines.append(f"{title}: n={len(values)} min={min(values):.2f} median={statistics.median(values):.2f} "
                         f"mean={statistics.fmean(values):.2f} max={max(values):.2f} s")
        else:
            lines.append(f"{title}: NOT YET MEASURED")
        if any(v < 0 for v in values):
            lines.append("  WARNING: negative times. The clocks do not agree, so do not use this line.")
    complete = sum(r["event_to_shown_s"] is not None for r in shown)
    if complete < NEEDED:
        lines.append(f"NOT ENOUGH DATA: {complete} complete trial(s), the project needs at least {NEEDED}.")
    lines += [
        "Limits: the board clock has 1 s steps and is set over the network, so times that start at the device event",
        "can be wrong by about 1 to 2 s. The phone clock can differ from the PC clock. The device event time is the",
        "time in the event message (when the board confirmed the event), not the first sound.",
    ]
    return "\n".join(lines)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--db", type=Path)
    parser.add_argument("--type", default="cry_start")
    parser.add_argument("--from", dest="start", type=float, default=0)
    parser.add_argument("--to", dest="end", type=float, default=1e12)
    parser.add_argument("--serial-log", type=Path)
    parser.add_argument("--csv", type=Path)
    args = parser.parse_args()
    path = args.db
    if path is None:
        path = load().db_path
    if not path.exists():
        raise SystemExit(f"NOT ENOUGH DATA: {path} does not exist yet. Nothing was measured.")
    device, data = rows(path, args.type, args.start, args.end)
    ids = None
    if args.serial_log:
        text = args.serial_log.read_text(encoding="utf-8", errors="replace")
        ids = list(dict.fromkeys(re.findall(r"CRYEVT id=([A-Za-z0-9_-]+)", text)))
    print(report(device, data, ids))
    if args.csv and data:
        with args.csv.open("w", newline="", encoding="utf-8") as fh:
            writer = csv.DictWriter(fh, fieldnames=list(data[0]))
            writer.writeheader()
            writer.writerows(data)
        print(f"rows written to {args.csv}")


if __name__ == "__main__":
    main()
