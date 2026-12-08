#!/usr/bin/env python3
"""
pc_timesync.py - the PC measures the synchronization error between the two ESP32-S3

How it works
------------
Each board toggles GPIO4 at every whole second of its time base and, right
after the toggle, prints one line on its USB serial port:

    EDGE,<edge index>,<board time in us>

    master -> its own clock
    slave  -> its synchronized clock (local clock + offset)

The PC reads BOTH serial ports at the same time (one thread per port) and
stamps every EDGE line with ONE common clock: time.perf_counter_ns().
For the same edge index n:

    delta_t(n) = t_pc(slave, n) - t_pc(master, n)

delta_t is the residual synchronization error seen by the PC
(it replaces the oscilloscope measurement of Phase 4.3).

The slave's SYNC lines are also saved to slave_log.txt, ready for
    python analyze.py drift slave_log.txt

Usage (close every idf.py monitor first: a COM port can only be opened once)
-----
    python pc_timesync.py COM5 COM6             (master port, slave port)
    python pc_timesync.py COM5 COM6 --minutes 10

Stop at any time with Ctrl+C: statistics are printed and the CSV is saved.
Needs pyserial (already in the ESP-IDF Python environment; otherwise
"pip install pyserial").
"""
import argparse
import csv
import statistics as st
import sys
import threading
import time
from pathlib import Path

try:
    import serial
except ImportError:
    sys.exit("pyserial is missing: run   pip install pyserial")

BAUD = 115200
OUT_DIR = Path(__file__).resolve().parent.parent / "results"

lock = threading.Lock()
edges = {"master": {}, "slave": {}}     # index -> PC arrival time (ns)
board_time = {"master": {}, "slave": {}}
stop = threading.Event()


def open_port(name):
    """Open the port WITHOUT resetting the board (DTR/RTS kept released)."""
    s = serial.Serial()
    s.port = name
    s.baudrate = BAUD
    s.timeout = 0.5
    s.dtr = False
    s.rts = False
    s.open()
    s.reset_input_buffer()
    return s


def reader(role, port, sync_log):
    while not stop.is_set():
        raw = port.readline()
        t_pc = time.perf_counter_ns()          # stamp FIRST, parse after
        if not raw:
            continue
        line = raw.decode(errors="ignore").strip()
        if line.startswith("EDGE,"):
            try:
                _, idx, t_board = line.split(",")
                idx, t_board = int(idx), int(t_board)
            except ValueError:
                continue
            with lock:
                edges[role][idx] = t_pc
                board_time[role][idx] = t_board
        elif role == "slave" and "SYNC," in line and sync_log:
            sync_log.write(line + "\n")
            sync_log.flush()


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("master_port")
    ap.add_argument("slave_port")
    ap.add_argument("--minutes", type=float, default=0,
                    help="stop automatically after N minutes (0 = until Ctrl+C)")
    args = ap.parse_args()

    OUT_DIR.mkdir(exist_ok=True)
    stamp = time.strftime("%Y%m%d_%H%M%S")
    csv_path = OUT_DIR / f"pc_delta_{stamp}.csv"
    log_path = OUT_DIR / "slave_log.txt"

    m = open_port(args.master_port)
    s = open_port(args.slave_port)
    sync_log = open(log_path, "a", encoding="utf-8")

    threads = [threading.Thread(target=reader, args=("master", m, None), daemon=True),
               threading.Thread(target=reader, args=("slave", s, sync_log), daemon=True)]
    for t in threads:
        t.start()

    print(f"Reading master on {args.master_port} and slave on {args.slave_port} ...")
    print("Waiting for EDGE lines (one per second). Ctrl+C to stop.\n")
    print(f"{'edge':>8} {'delta_t (ms)':>14}")

    results = []           # (index, delta_ms)
    done = set()
    t_end = time.time() + args.minutes * 60 if args.minutes > 0 else None
    try:
        while t_end is None or time.time() < t_end:
            time.sleep(0.2)
            with lock:
                common = sorted(set(edges["master"]) & set(edges["slave"]) - done)
                for idx in common:
                    d_ms = (edges["slave"][idx] - edges["master"][idx]) / 1e6
                    results.append((idx, d_ms))
                    done.add(idx)
                    print(f"{idx:>8} {d_ms:>14.3f}")
    except KeyboardInterrupt:
        pass
    stop.set()
    time.sleep(0.6)
    m.close()
    s.close()
    sync_log.close()

    if not results:
        print("\nNo common edge received. Check the ports and that the slave shows SYNC lines.")
        return

    # Drop the first edges: the slave may still be acquiring its first offset.
    steady = results[3:] if len(results) > 6 else results
    vals = [d for _, d in steady]
    with open(csv_path, "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(["edge index", "delta_t (ms)"])
        w.writerows(results)

    print("\n===== Synchronization error measured by the PC =====")
    print(f"  edges used         : {len(vals)} (first {len(results) - len(vals)} ignored)")
    print(f"  mean               : {st.mean(vals):.3f} ms")
    print(f"  standard deviation : {st.stdev(vals) if len(vals) > 1 else 0:.3f} ms")
    print(f"  min / max          : {min(vals):.3f} / {max(vals):.3f} ms")
    print(f"  mean |delta_t|     : {st.mean(abs(v) for v in vals):.3f} ms")
    print(f"\n  table   -> {csv_path}")
    print(f"  SYNC log -> {log_path}")


if __name__ == "__main__":
    main()
