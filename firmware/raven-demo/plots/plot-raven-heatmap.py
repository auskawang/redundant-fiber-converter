"""Plot trip-aligned throughput with a one-second centered moving average."""
import argparse
import json
from pathlib import Path
import runpy

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("receiver", type=Path)
    parser.add_argument("events", type=Path)
    parser.add_argument("--output", type=Path, default=Path("frer-heatmap.png"))
    parser.add_argument("--window", type=float, default=10, help="Seconds on each side of trip")
    parser.add_argument("--clock-offset", type=float, default=0, help="Mac clock minus Windows clock, in seconds")
    args = parser.parse_args()
    if args.window < 1:
        parser.error("--window must be at least one second")
    read = runpy.run_path(str(Path(__file__).with_name("plot-raven-throughput.py")))["read_receiver"]
    epoch, rows = read(args.receiver)
    starts, ends, rates = np.array([(r["start"], r["end"], r["bits_per_second"] / 1e6) for r in rows]).T
    events = [json.loads(line) for line in args.events.read_text(encoding="utf-8-sig").splitlines() if line.strip()]
    edges = np.linspace(-args.window, args.window, round(20 * args.window) + 1)
    centers = (edges[:-1] + edges[1:]) / 2
    groups = {"Gradual Degradation": [], "Abrupt Loss of Signal": []}
    for event in sorted(events, key=lambda e: (e["from_lane"], e["trial"])):
        group = {"ramp": "Gradual Degradation", "abrupt": "Abrupt Loss of Signal"}.get(event["mode"])
        if not group:
            continue
        trip = event["trip_utc"] + args.clock_offset - epoch
        if not starts[0] <= trip <= ends[-1]:
            print(f"Trial {event['trial']} lies outside the receiver capture")
            continue
        nearby = (ends > trip - args.window - .5) & (starts < trip + args.window + .5)
        lo, hi, rate = starts[nearby], ends[nearby], rates[nearby]
        cells = []
        for t in centers + trip:
            weights = np.maximum(0, np.minimum(hi, t + .5) - np.maximum(lo, t - .5))
            coverage = weights.sum()
            cells.append(weights @ rate / coverage if coverage >= .999 else np.nan)
        groups[group].append((f"{event['trial']}  {event['from_lane']} → {event['to_lane']}", cells))
    if not any(groups.values()):
        parser.error("No gradual ramp or abrupt events overlap this receiver capture")
    fig, axes = plt.subplots(2, 1, figsize=(11, 8), sharex=True, layout="constrained")
    cmap = plt.get_cmap("viridis").copy()
    cmap.set_bad("#d1d5db")
    for ax, (title, trials) in zip(axes, groups.items()):
        ax.set(title=title, ylabel="Trial and Direction", xlim=(edges[0], edges[-1]))
        if not trials:
            ax.text(.5, .5, "No overlapping trials", transform=ax.transAxes, ha="center")
            ax.set_yticks([])
            continue
        labels, cells = zip(*trials)
        mesh = ax.pcolormesh(edges, np.arange(len(trials) + 1), np.ma.masked_invalid(cells),
                             cmap=cmap, vmin=0, vmax=900)
        stride = max(1, (len(trials) + 14) // 15)
        ax.set_yticks(np.arange(len(trials))[::stride] + .5, labels[::stride])
        ax.invert_yaxis()
        ax.axvline(0, color="white", ls="--", lw=1)
    axes[-1].set_xlabel("Time from Estimated Trip (s)")
    fig.colorbar(mesh, ax=axes, label="UDP Throughput (Mb/s), 1 s Centered Average")
    fig.savefig(args.output, dpi=220)
    print(args.output)


if __name__ == "__main__":
    main()

