#!/usr/bin/env python3
"""
analyze.py - statistics for the ESP32-S3 clock synchronization lab (Phase 4.4)

1) Drift from the slave serial log
   Save the slave monitor output to a text file (e.g. slave_log.txt), then:
       python analyze.py drift slave_log.txt
   It reads lines of the form  "SYNC,<n>,<local_ms>,<drift_ms>,<offset_us>"

2) Oscilloscope delta-t measurements
   Write the measured delta-t values (microseconds), one per line, in a text
   file (e.g. dt.txt), then:
       python analyze.py dt dt.txt

Outputs mean, standard deviation (sample, n-1), min, max, and writes a CSV
table ready to paste into the report (Appendix B tables).
"""
import csv
import re
import statistics as st
import sys
from pathlib import Path

SYNC_RE = re.compile(r"SYNC,(\d+),(-?\d+),(-?\d+),(-?\d+)(?:,(\d+))?")


def summary(values, unit):
    n = len(values)
    mean = st.mean(values)
    sd = st.stdev(values) if n > 1 else 0.0
    print(f"  samples            : {n}")
    print(f"  mean               : {mean:.3f} {unit}")
    print(f"  standard deviation : {sd:.3f} {unit}")
    print(f"  minimum / maximum  : {min(values):.3f} / {max(values):.3f} {unit}")
    return mean, sd


def analyze_drift(path):
    rows, ntp = [], False
    for line in Path(path).read_text(errors="ignore").splitlines():
        m = SYNC_RE.search(line)
        if m:
            g = m.groups()
            ntp = ntp or g[4] is not None
            rows.append((int(g[0]), int(g[1]) / 60000.0, int(g[2]), int(g[3])))
    if not rows:
        sys.exit("No SYNC lines found.")
    steady = rows[1:] if len(rows) > 1 else rows
    out = Path(path).with_suffix(".drift_table.csv")
    with out.open("w", newline="") as f:
        w = csv.writer(f)
        if ntp:
            # NTP format: SYNC,<round>,<local_ms>,<correction_us>,<delay_us>,<replies>
            print(f"NTP log ({path})  - first round excluded")
            print(" Correction applied at each round (clock drift between two rounds):")
            summary([r[2] for r in steady], "us")
            print(" Round-trip delay of the best NTP sample:")
            summary([r[3] for r in steady], "us")
            w.writerow(["Sample #", "Time since start (min)", "Correction (us)", "Delay (us)"])
        else:
            # ESP-NOW format: SYNC,<n>,<local_ms>,<drift_ms>,<offset_us>
            print(f"Drift reported by the slave ({path})")
            print(f"  (first SYNC excluded: initial offset = {rows[0][2]} ms)")
            summary([r[2] for r in steady], "ms")
            w.writerow(["Sample #", "Time since start (min)", "Drift (ms)", "Offset (us)"])
        for i, r in enumerate(steady, 1):
            w.writerow([i, f"{r[1]:.2f}", r[2], r[3]])
    print(f"  table written to   : {out}")


def analyze_dt(path):
    vals = []
    for line in Path(path).read_text().splitlines():
        line = line.strip().replace(",", ".")
        if line and not line.startswith("#"):
            vals.append(float(line.split()[0]))
    if not vals:
        sys.exit("No values found.")
    print(f"Residual synchronization error delta-t ({path})")
    summary(vals, "us")
    out = Path(path).with_suffix(".dt_table.csv")
    with out.open("w", newline="") as f:
        w = csv.writer(f)
        w.writerow(["Acquisition #", "delta-t (us)"])
        for i, v in enumerate(vals, 1):
            w.writerow([i, v])
    print(f"  table written to   : {out}")


if __name__ == "__main__":
    if len(sys.argv) != 3 or sys.argv[1] not in ("drift", "dt"):
        print(__doc__)
        sys.exit(1)
    # Windows cmd does not expand "*": do it here (newest matching file)
    import glob
    matches = sorted(glob.glob(sys.argv[2]), key=lambda f: Path(f).stat().st_mtime)
    target = matches[-1] if matches else sys.argv[2]
    (analyze_drift if sys.argv[1] == "drift" else analyze_dt)(target)
