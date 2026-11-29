"""Sequence-numbered UDP probe for the two RAVEN bench laptops."""

import argparse
import csv
import socket
import struct
import time

HEADER = struct.Struct("!4sII")
MAGIC = b"RVN1"


def send(args):
    interval = 1 / args.rate
    sent = 0
    print(
        f"Sending {args.count} probes from {args.bind} to {args.to}:{args.port}"
        f" at a target of {args.rate}/s (~{args.count * interval:.1f} s)",
        flush=True,
    )
    try:
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
            sock.bind((args.bind, 0))
            deadline = time.monotonic()
            next_report = deadline + 5
            for sequence in range(args.count):
                remaining = deadline - time.monotonic()
                if remaining > 0:
                    time.sleep(remaining)
                sock.sendto(HEADER.pack(MAGIC, sequence, args.count), (args.to, args.port))
                sent += 1
                now = time.monotonic()
                if now >= next_report:
                    print(f"Sent {sent}/{args.count}", flush=True)
                    next_report = now + 5
                deadline = max(deadline + interval, now)
    except KeyboardInterrupt:
        print(f"Interrupted after sending {sent}/{args.count}. Receiver totals are partial.")
        return 130
    print(f"Sent {sent} probes from {args.bind} to {args.to}:{args.port}")
    return 0



def receive(args):
    seen = set()
    highest = -1
    duplicates = reordered = 0
    first = last = None
    max_gap = 0
    deadline = time.monotonic() + args.idle
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock, open(
        args.csv, "x", newline="", encoding="utf-8"
    ) as logfile:
        sock.bind((args.bind, args.port))
        writer = csv.writer(logfile)
        writer.writerow(("sequence", "elapsed_ms", "status"))
        print(f"Listening on {args.bind}:{args.port}", flush=True)
        while True:
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                break
            sock.settimeout(remaining)
            try:
                packet, source = sock.recvfrom(2048)
            except TimeoutError:
                break
            if len(packet) != HEADER.size or source[0] != args.source:
                continue
            magic, sequence, count = HEADER.unpack(packet)
            if magic != MAGIC or count != args.count or sequence >= count:
                continue
            now = time.monotonic_ns()
            deadline = time.monotonic() + args.idle
            if first is None:
                first = now
            if sequence in seen:
                duplicates += 1
                status = "duplicate"
            else:
                status = "reordered" if sequence < highest else "received"
                reordered += status == "reordered"
                highest = max(highest, sequence)
                seen.add(sequence)
                if last is not None:
                    max_gap = max(max_gap, now - last)
                last = now
            writer.writerow((sequence, f"{(now - first) / 1e6:.3f}", status))
    print(
        f"Unique {len(seen)}/{args.count} | missing {args.count - len(seen)}"
        f" | duplicates {duplicates} | reordered {reordered}"
        f" | max unique arrival gap {max_gap / 1e6:.3f} ms"
    )
    print(f"CSV {args.csv}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    modes = parser.add_subparsers(dest="mode", required=True)
    sender = modes.add_parser("send")
    sender.add_argument("--to", required=True)
    sender.add_argument("--rate", type=int, default=200)
    receiver = modes.add_parser("receive")
    receiver.add_argument("--source", required=True)
    receiver.add_argument("--csv", default="raven-frer.csv")
    receiver.add_argument("--idle", type=float, default=20)
    for mode in (sender, receiver):
        mode.add_argument("--bind", required=True)
        mode.add_argument("--port", type=int, default=5002)
        mode.add_argument("--count", type=int, default=6000)
    args = parser.parse_args()
    if not 0 < args.count < 2**32 or not 1 <= args.port <= 65535:
        parser.error("count or UDP port out of range")
    if args.mode == "send":
        if not 1 <= args.rate <= 2000:
            parser.error("rate must be between 1 and 2000 probes/sec")
        return send(args)
    else:
        if args.idle <= 0:
            parser.error("idle must be positive")
        receive(args)


if __name__ == "__main__":
    raise SystemExit(main())