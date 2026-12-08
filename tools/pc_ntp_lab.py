#!/usr/bin/env python3
"""
pc_ntp_lab.py - the PC is the NTP server AND measures the error between the two boards

    +---------------------------+
    |  PC  (this program)       |
    |  - NTP server (UDP)  <----+---- Wi-Fi ----  board A, board B  (NTP clients)
    |  - serial readers    <----+---- USB -------  EDGE lines, 1 per second
    +---------------------------+

One single clock is used for everything: pc_now_ns()
(Unix time read once at start, then advanced with the high-resolution
performance counter, so it is precise and never jumps).

1) NTP server: answers every NTP request (mode 3) with T2 (receive) and
   T3 (transmit) taken from pc_now_ns(). The boards compute their offset
   theta = ((T2-T1)+(T3-T4))/2 and run on the PC time.

2) Measurement: each board prints "EDGE,<second>,<time>" right after its
   GPIO edge at every whole second of its synchronized time. The PC stamps
   each line with pc_now_ns() and computes, for the same second n:

       delta_AB(n) = t_pc(B, n) - t_pc(A, n)      <- error between the boards
       err_A(n)    = t_pc(A, n) - n * 1e9         <- board A vs the PC clock
       err_B(n)    = t_pc(B, n) - n * 1e9            (includes USB latency)

The boards send their EDGE and SYNC lines BOTH over USB and over Wi-Fi
(UDP, port 12301). So two measurement modes exist:

    Wi-Fi mode (default, boards need POWER ONLY, no data cable):
        python pc_ntp_lab.py
        python pc_ntp_lab.py --minutes 10

    USB mode (two data cables, lower latency; close idf.py monitor first):
        python pc_ntp_lab.py COM5 COM6 --minutes 10

    NTP server alone:
        python pc_ntp_lab.py --server-only

Ctrl+C stops: statistics are printed, CSV and SYNC logs are saved in ../results
Windows asks once to allow Python on the network: click "Allow".
"""
import argparse
import csv
import socket
import statistics as st
import struct
import sys
import threading
import time
from pathlib import Path

NTP_UNIX_OFFSET = 2208988800
OUT_DIR = Path(__file__).resolve().parent.parent / "results"

# ---------------------------------------------------------------- PC clock --
_BASE_UNIX_NS = time.time_ns()
_BASE_PERF_NS = time.perf_counter_ns()


def pc_now_ns():
    return _BASE_UNIX_NS + (time.perf_counter_ns() - _BASE_PERF_NS)


def to_ntp(ns):
    sec, rem = divmod(ns, 1_000_000_000)
    return struct.pack("!II", (sec + NTP_UNIX_OFFSET) & 0xFFFFFFFF,
                       (rem << 32) // 1_000_000_000)


# -------------------------------------------------------------- NTP server --
ntp_stats = {"requests": 0, "clients": set()}
stop = threading.Event()


def ntp_server(port):
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    try:
        sock.bind(("0.0.0.0", port))
    except OSError as e:
        print(f"!! cannot open UDP port {port}: {e}")
        stop.set()
        return
    sock.settimeout(0.5)
    while not stop.is_set():
        try:
            data, addr = sock.recvfrom(512)
        except socket.timeout:
            continue
        t2 = pc_now_ns()                                   # receive time
        if len(data) < 48 or (data[0] & 0x07) != 3:        # only client requests
            continue
        reply = bytearray(48)
        reply[0] = (0 << 6) | (4 << 3) | 4                 # LI=0, VN=4, mode=4
        reply[1] = 1                                       # stratum 1 (reference)
        reply[2] = data[2]                                 # poll
        reply[3] = 0xEC                                    # precision ~ 2^-20 s
        reply[12:16] = b"LOCL"                             # reference id
        reply[16:24] = to_ntp(t2)                          # reference timestamp
        reply[24:32] = data[40:48]                         # originate = client T1
        reply[32:40] = to_ntp(t2)                          # receive   T2
        reply[40:48] = to_ntp(pc_now_ns())                 # transmit  T3 (last)
        sock.sendto(reply, addr)
        ntp_stats["requests"] += 1
        if addr[0] not in ntp_stats["clients"]:
            ntp_stats["clients"].add(addr[0])
            print(f"   [NTP] new client: {addr[0]}")
    sock.close()


# ---------------------------------------------------------- serial readers --
lock = threading.Lock()
edges = {"A": {}, "B": {}}


def open_port(name):
    import serial
    s = serial.Serial()
    s.port, s.baudrate, s.timeout = name, 115200, 0.5
    s.dtr = False          # do not reset the board when opening the port
    s.rts = False
    s.open()
    s.reset_input_buffer()
    return s


def reader(role, port, sync_log):
    while not stop.is_set():
        raw = port.readline()
        t_pc = pc_now_ns()                 # stamp FIRST, parse after
        if not raw:
            continue
        line = raw.decode(errors="ignore").strip()
        if line.startswith("EDGE,"):
            try:
                idx = int(line.split(",")[1])
            except (ValueError, IndexError):
                continue
            with lock:
                edges[role][idx] = t_pc
        elif "SYNC," in line:
            sync_log.write(line + "\n")
            sync_log.flush()
        elif "Connected - IP" in line or "server found" in line or "No reply" in line:
            print(f"   [{role}] {line}")


board_ids = []          # board id -> role, in order of first appearance


def udp_reader(port, logs):
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    sock.bind(("0.0.0.0", port))
    sock.settimeout(0.5)
    while not stop.is_set():
        try:
            data, addr = sock.recvfrom(256)
        except socket.timeout:
            continue
        t_pc = pc_now_ns()                 # stamp FIRST, parse after
        parts = data.decode(errors="ignore").strip().split(",")
        if len(parts) < 3:
            continue
        bid, kind = parts[0], parts[1]
        if bid not in board_ids:
            if len(board_ids) >= 2:
                continue
            board_ids.append(bid)
            print(f"   [UDP] board {'AB'[len(board_ids) - 1]} = id {bid} ({addr[0]})")
        role = "AB"[board_ids.index(bid)]
        if kind == "EDGE":
            try:
                idx = int(parts[2])
            except ValueError:
                continue
            with lock:
                edges[role][idx] = t_pc
        elif kind == "SYNC":
            logs[role].write(",".join(parts[1:]) + "\n")
            logs[role].flush()
    sock.close()


def local_ips():
    try:
        return sorted({a[4][0] for a in socket.getaddrinfo(socket.gethostname(), None, socket.AF_INET)})
    except OSError:
        return []


def summary(name, vals, unit="ms"):
    print(f"  {name}")
    print(f"     mean {st.mean(vals):9.3f} {unit} | std {st.stdev(vals) if len(vals) > 1 else 0:7.3f} {unit}"
          f" | min {min(vals):8.3f} | max {max(vals):8.3f}")


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("port_a", nargs="?", help="serial port of board A (e.g. COM5)")
    ap.add_argument("port_b", nargs="?", help="serial port of board B (e.g. COM6)")
    ap.add_argument("--port", type=int, default=12300, help="NTP UDP port (default 12300)")
    ap.add_argument("--minutes", type=float, default=0, help="stop after N minutes")
    ap.add_argument("--server-only", action="store_true", help="run only the NTP server")
    args = ap.parse_args()

    print(f"PC IP address(es): {', '.join(local_ips()) or 'unknown'}")
    print(f"NTP server listening on UDP port {args.port}")
    threading.Thread(target=ntp_server, args=(args.port,), daemon=True).start()

    if args.server_only:
        try:
            while not stop.is_set():
                time.sleep(1)
        except KeyboardInterrupt:
            pass
        print(f"\nNTP requests answered: {ntp_stats['requests']}")
        return

    OUT_DIR.mkdir(exist_ok=True)
    stamp = time.strftime("%Y%m%d_%H%M%S")
    logs = {r: open(OUT_DIR / f"sync_{r}_{stamp}.txt", "w", encoding="utf-8") for r in "AB"}
    ports = []
    if args.port_a and args.port_b:
        try:
            import serial  # noqa: F401
        except ImportError:
            sys.exit("pyserial is missing: run   pip install pyserial")
        mode = "USB"
        ports = [open_port(args.port_a), open_port(args.port_b)]
        for role, port in zip("AB", ports):
            threading.Thread(target=reader, args=(role, port, logs[role]), daemon=True).start()
        print(f"USB mode: board A on {args.port_a}, board B on {args.port_b}. Ctrl+C to stop.\n")
    else:
        mode = "Wi-Fi"
        threading.Thread(target=udp_reader, args=(args.port + 1, logs), daemon=True).start()
        print(f"Wi-Fi mode: waiting for the two boards on UDP port {args.port + 1}. Ctrl+C to stop.\n")

    print(f"{'second':>12} {'B-A (ms)':>10} {'A-PC (ms)':>10} {'B-PC (ms)':>10}")

    rows, done = [], set()
    t_end = time.time() + args.minutes * 60 if args.minutes > 0 else None
    try:
        while (t_end is None or time.time() < t_end) and not stop.is_set():
            time.sleep(0.2)
            with lock:
                for idx in sorted(set(edges["A"]) & set(edges["B"]) - done):
                    ta, tb = edges["A"][idx], edges["B"][idx]
                    ref = idx * 1_000_000_000
                    row = (idx, (tb - ta) / 1e6, (ta - ref) / 1e6, (tb - ref) / 1e6)
                    rows.append(row)
                    done.add(idx)
                    print(f"{row[0]:>12} {row[1]:>10.3f} {row[2]:>10.3f} {row[3]:>10.3f}")
    except KeyboardInterrupt:
        pass
    stop.set()
    time.sleep(0.6)
    for p in ports:
        p.close()
    for f in logs.values():
        f.close()

    if not rows:
        print("\nNo common edge received. Check Wi-Fi, ports and that both boards show SYNC lines.")
        return
    steady = rows[3:] if len(rows) > 6 else rows
    csv_path = OUT_DIR / f"ntp_delta_{stamp}.csv"
    with open(csv_path, "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(["second", "delta B-A (ms)", "A - PC (ms)", "B - PC (ms)"])
        w.writerows(rows)

    print(f"\n===== NTP synchronization measured by the PC ({mode} mode) =====")
    print(f"  edges used: {len(steady)} (first {len(rows) - len(steady)} ignored)"
          f" | NTP requests answered: {ntp_stats['requests']}")
    summary("Error between the boards  B - A", [r[1] for r in steady])
    summary(f"Board A vs PC clock (incl. {mode} latency)", [r[2] for r in steady])
    summary(f"Board B vs PC clock (incl. {mode} latency)", [r[3] for r in steady])
    print(f"\n  table     -> {csv_path}")
    print(f"  SYNC logs -> {OUT_DIR}")


if __name__ == "__main__":
    main()
