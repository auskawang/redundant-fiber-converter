"""Plot Mac iperf3 receiver intervals and estimated scripted trip times."""
import argparse
import json
from pathlib import Path

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt


def read_receiver(path):
    data = json.loads(path.read_text(encoding="utf-8-sig"))
    receiver = data.get("server_output_json") or data
    if isinstance(receiver, str):
        receiver = json.loads(receiver)
    stamp = receiver["start"]["timestamp"]
    timestamp = stamp["timemillisecs"] / 1000 if "timemillisecs" in stamp else stamp["timesecs"]
    rows = [interval["sum"] for interval in receiver["intervals"]
            if "sum" in interval and not interval["sum"].get("omitted")]
    if not rows or any(row.get("sender") is True for row in rows) or not any("lost_packets" in row for row in rows):
        raise ValueError("Expected iperf3 UDP receiver intervals, including lost_packets.")
    return timestamp, rows


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("receiver_json", type=Path)
    parser.add_argument("events_jsonl", type=Path)
    parser.add_argument("--clock-offset", type=float, default=0, help="Mac clock minus Windows clock in seconds")
    parser.add_argument("--full-capture", action="store_true", help="Include the startup and trailing intervals")
    parser.add_argument("--output", type=Path, default=Path("frer-udp-throughput.png"))
    args = parser.parse_args()

    start, rows = read_receiver(args.receiver_json)
    markers = [json.loads(line) for line in args.events_jsonl.read_text().splitlines() if line.strip()]
    events = [(event, event["trip_utc"] + args.clock_offset - start) for event in markers]
    events = [(event, t) for event, t in events if rows[0]["start"] <= t <= rows[-1]["end"]]
    if not events:
        parser.error("No trip markers overlap the UDP receiver capture. Check the files and clocks.")
    if not args.full_capture:
        lower = min(t for _, t in events) - 10
        upper = max(t for _, t in events) + 10
        rows = [row for row in rows if row["end"] > lower and row["start"] < upper]
    bins = [row["start"] for row in rows] + [rows[-1]["end"]]
    rates = [row["bits_per_second"] / 1e6 for row in rows]
    loss = [100 * row.get("lost_packets", 0) / row["packets"] if row.get("packets") else 0
            for row in rows]
    fig, axes = plt.subplots(2, 1, figsize=(13, 7), sharex=True, layout="constrained")
    axes[0].stairs(rates, bins, color="#176b87", linewidth=.8)
    axes[1].stairs(loss, bins, color="#ad4b18", linewidth=.8)
    for ax, label in zip(axes, ("Received UDP (Mb/s)", "Datagrams lost (%)")):
        ax.set_ylabel(label)
        ax.grid(alpha=.2)
        labeled = set()
        for event, t in events:
            mode = event.get("mode", "gradual")
            color = "#ad4b18" if mode == "abrupt" else "#176b87"
            ax.axvline(t, color=color, alpha=.28, linewidth=.8,
                       label=f"{mode.title()} trigger" if mode not in labeled else None)
            labeled.add(mode)
        ax.legend(loc="lower right")
    axes[1].set_xlim(bins[0], bins[-1])
    axes[1].set_xlabel("Seconds since iperf3 receiver start")
    axes[0].set_title(
        f"1 Gb/s UDP characterization | {len(events)} estimated trip markers in capture\n"
        "Markers are approximate. Receiver timestamp granularity, clock offset, and SWD read latency affect alignment."
    )
    fig.savefig(args.output, dpi=180)
    tail = max(event["swd_half_window_s"] for event, _ in events)
    print(f"{args.output} | {len(events)}/{len(markers)} markers | receiver window {bins[0]:.1f}?{bins[-1]:.1f} s | largest SWD half-window {tail:.3f} s")


if __name__ == "__main__":
    main()
