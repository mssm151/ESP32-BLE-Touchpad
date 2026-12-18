"""Summarize a FA401 Windows Raw Input CSV, including a sustained one-finger window."""
import argparse
import csv
import json
from pathlib import Path
from statistics import median


def timing(gaps):
    if not gaps:
        return None
    ordered = sorted(gaps)
    n = len(gaps)
    span = sum(gaps)
    return {
        "intervals": n, "duration_s": round(span / 1000, 3),
        "hz": round(1000 * n / span, 2) if span else None,
        "median_ms": round(median(gaps), 3),
        "p95_ms": round(ordered[(95*n - 1)//100], 3),
        "max_ms": round(ordered[-1], 3),
        "under_2ms_pct": round(100 * sum(g < 2 for g in gaps) / n, 2),
        "at_least_12ms_pct": round(100 * sum(g >= 12 for g in gaps) / n, 2),
    }


def analyze(path):
    totals = {"packets": 0, "max_records": 0, "right_presses": 0, "right_releases": 0}
    previous_right = False
    last_id = last_xy = None
    last_time = last_tick = None
    host_gaps, board_gaps = [], []
    segment, runs = [], []
    with path.open(encoding="utf-8", newline="") as stream:
        for row in csv.DictReader(stream):
            raw = bytes.fromhex(row["report_hex"])
            if len(raw) == 50 and raw[0] == 5:
                ident, xy = raw[2:6], raw[6:10]
            elif len(raw) == 20 and raw[0] in (4, 10):
                ident, xy = raw[1] >> 4, raw[2:6]
            else:
                raise ValueError("Expected a 50-byte PTP or 20-byte legacy FA401 report")
            now = float(row["host_ms"])
            tick = int.from_bytes(raw[-4:-2], "little")
            count, right = raw[-2], bool(raw[-1] & 2)
            totals["packets"] += 1
            totals["max_records"] = max(totals["max_records"], count)
            totals["right_presses"] += right and not previous_right
            totals["right_releases"] += previous_right and not right
            previous_right = right
            valid = count == 1 and raw[1] & 3 == 3
            # Adjacent down reports only. Keep stationary points and long host
            # gaps; lift and multi-touch delimit runs. Scan Time wraps at 65536.
            if valid and ident == last_id:
                host_gaps.append(round(now - last_time, 3))
                board_gaps.append(((tick - last_tick) & 0xffff) / 10)
            last_time, last_tick = now, tick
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
    totals["one_finger_host"] = timing(host_gaps)
    totals["one_finger_firmware"] = timing(board_gaps)
    totals["one_finger_batches_hz"] = (
        round(1000 * sum(g >= 2 for g in host_gaps) / sum(host_gaps), 2)
        if sum(host_gaps) else None
    )
    return totals


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("csv", type=Path)
    print(json.dumps(analyze(parser.parse_args().csv), indent=2))
