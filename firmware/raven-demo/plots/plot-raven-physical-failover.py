"""Plot RAVEN optical power and UDP delivery for one physical failover run."""
import argparse
from datetime import datetime
import json
from pathlib import Path
import runpy

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("receiver", type=Path)
    parser.add_argument("telemetry", type=Path)
    parser.add_argument("--board", type=int, choices=(1, 2), default=2)
    parser.add_argument("--lane", type=int, choices=(0, 1), default=0)
    parser.add_argument("--clock-offset", type=float, default=0,
                        help="Mac clock minus telemetry laptop clock, in seconds")
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    read_receiver = runpy.run_path(str(Path(__file__).with_name("plot-raven-throughput.py")))["read_receiver"]
    epoch, rows = read_receiver(args.receiver)
    samples = []
    for line in args.telemetry.read_text(encoding="utf-8-sig").splitlines():
        if not line.strip():
            continue
        row = json.loads(line)
        if row["board"] != args.board:
            continue
        t = datetime.fromisoformat(row["received_utc"]).timestamp() + args.clock_offset - epoch
        if rows[0]["start"] <= t <= rows[-1]["end"]:
            by_lane = {m["lane"]: m for m in row["modules"] if m["board"] == args.board}
            if args.lane in by_lane:
                samples.append((t, row, by_lane))
    if not samples:
        parser.error("No selected-board telemetry overlaps the receiver capture.")

    fig, (udp, loss, optical) = plt.subplots(3, 1, figsize=(11, 7), sharex=True, layout="constrained")
    edges = [row["start"] for row in rows] + [rows[-1]["end"]]
    udp.stairs([row["bits_per_second"] / 1e6 for row in rows], edges, baseline=None, color="#176B87")
    loss.stairs([row.get("lost_percent", 100 * row.get("lost_packets", 0) / max(1, row.get("packets", 0)))
                 for row in rows], edges, baseline=None, color="#AD4B18")
    for lane, color in ((0, "#176B87"), (1, "#AD4B18")):
        optical.plot([t for t, _, _ in samples],
                     [modules.get(lane, {}).get("rx_dbm") for _, _, modules in samples],
                     label=f"SFP{lane} RX", marker=".", color=color)
    for level, label in ((-12, "Warning threshold"), (-14, "Trip threshold")):
        optical.axhline(level, color="#64748B", linestyle="--", linewidth=.8, label=label)
    seen = set()
    initial_route = samples[0][1]["route"]
    for t, row, modules in samples:
        module = modules[args.lane]
        for label, condition in (
            ("Warning observed", bool(module.get("optical_flags", 0) & 1)),
            ("Trip observed", bool(module.get("optical_flags", 0) & 4)),
            ("LOS observed", module.get("los")),
            ("New route observed", row["route"] in ("SFP0", "SFP1") and row["route"] != initial_route),
        ):
            if condition and label not in seen:
                seen.add(label)
                for ax in (udp, loss, optical):
                    ax.axvline(t, color="#475569", linestyle=":", linewidth=1,
                               label=label if ax is udp else None)
    for ax, ylabel in zip((udp, loss, optical), ("Received UDP (Mb/s)", "Datagrams lost (%)", "RX power (dBm)")):
        ax.set_ylabel(ylabel)
        ax.grid(alpha=.2)
    udp.set_title(f"RAVEN{args.board} SFP{args.lane} physical failover")
    if seen:
        udp.legend(loc="lower left", ncol=2, fontsize=8)
    optical.legend(loc="best", ncol=2, fontsize=8)
    optical.set_xlabel("Seconds since receiver start · event markers are sampled observations")
    fig.savefig(args.output, dpi=180)
    print(f"{args.output} | {len(rows)} UDP intervals | {len(samples)} board snapshots")


if __name__ == "__main__":
    main()
