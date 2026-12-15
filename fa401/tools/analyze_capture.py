"""Summarize a FA401 Windows Raw Input CSV, including a sustained one-finger window."""
import argparse
import csv
import json
from pathlib import Path
from statistics import median


def analyze(path):
    totals = {"packets": 0, "max_records": 0, "right_presses": 0, "right_releases": 0}
    previous_right = False
    last_id = last_xy = None
    segment, runs = [], []
    with path.open(encoding="utf-8", newline="") as stream:
        for row in csv.DictReader(stream):
            raw = bytes.fromhex(row["report_hex"])
            if len(raw) != 20 or raw[0] not in (4, 10):
                raise ValueError("Expected a 20-byte FA401 HID contact report")
            now = float(row["host_ms"])
            count, right = raw[18], bool(raw[19] & 2)
            totals["packets"] += 1
            totals["max_records"] = max(totals["max_records"], count)
            totals["right_presses"] += right and not previous_right
            totals["right_releases"] += previous_right and not right
            previous_right = right
            ident, xy = raw[1] >> 4, raw[2:6]
            valid = count == 1 and raw[1] & 3 == 3
            if segment and (not valid or ident != last_id or now-segment[-1] > 150):
                runs.append(segment)
                segment = []
                last_xy = None
            if valid and xy != last_xy:
                segment.append(now)
            last_id, last_xy = (ident, xy) if valid else (None, None)
    if segment:
        runs.append(segment)
    for run in runs:
        if run[-1] - run[0] < 10000:
            continue
        end = run[0] + 10000
        batch, previous = [], None
        for arrival in run:
            if arrival >= end:
                break
            if previous is None or arrival-previous >= 2:
                batch.append(arrival)
            previous = arrival
        gaps = sorted(b-a for a, b in zip(batch, batch[1:]))
        totals["first_10s"] = {"start_ms": run[0], "batches": len(batch), "hz": len(batch)/10,
                               "median_ms": round(median(gaps), 3) if gaps else None,
                               "p95_ms": round(gaps[(95*len(gaps)-1)//100], 3) if gaps else None}
        break
    totals["longest_motion_s"] = round(max((r[-1]-r[0] for r in runs), default=0)/1000, 3)
    return totals


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("csv", type=Path)
    print(json.dumps(analyze(parser.parse_args().csv), indent=2))
