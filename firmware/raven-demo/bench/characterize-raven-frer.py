"""Run repeated optical-policy handoffs in SRAM while external traffic is running."""
import argparse
import csv
from contextlib import nullcontext
import importlib.util
import json
from pathlib import Path
import re
import socket
import subprocess
import time

MAGIC = 0x52544336
LONG_RAMP_MAGIC = 0x52544335
SHORT_RAMP_MAGIC = 0x52544334
STEP_RAMP_MAGIC = 0x52544333
ABRUPT_MAGIC = 0x52544332
LEGACY_MAGIC = 0x52544331
FIELDS = (
    "trial", "board", "from_lane", "to_lane", "result", "replication_observed",
    "receiver_duplicate_delta", "arm_ms_raven2", "warning_ms_raven2", "trip_ms_raven2",
    "warning_dwell_ms", "transition_start_ms", "standby_only_ms", "frer_handoff_ms",
    "break_ms", "make_ms", "break_to_make_ms", "trip_to_standby_ms_raven2",
    "mode", "programmed_route_break",
)


def viewer_module():
    path = Path(__file__).resolve().parent.parent / "raven-telemetry.py"
    spec = importlib.util.spec_from_file_location("raven_telemetry", path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


class Probe:
    def __init__(self, cli):
        self.cli = cli

    def run(self, *args):
        return subprocess.check_output(
            [str(self.cli), "-c", "port=SWD", "mode=HOTPLUG", "freq=100", *args],
            text=True, timeout=12, stderr=subprocess.STDOUT,
        )

    def read(self):
        output = self.run("-r32", "0x341879B0", "32")
        words = []
        for line in output.splitlines():
            if re.match(r"^\s*0x341879[BC]0\s*:", line, re.I):
                words.extend(int(word, 16) for word in line.split(":", 1)[1].split())
        if len(words) != 8 or words[0] not in (MAGIC, LONG_RAMP_MAGIC, SHORT_RAMP_MAGIC, STEP_RAMP_MAGIC, ABRUPT_MAGIC, LEGACY_MAGIC):
            raise RuntimeError("Expected scripted SRAM firmware on the ST-LINK target.")
        return words

    def snapshots(self):
        # Scripted demo DMA layout: 34 descriptors, 34 frame buffers, four indices.
        peer_cache = 0x34189000 + 34 * (16 + 1536) + 16
        peer_management = peer_cache + (15 + 35) * 4
        peer_metadata = peer_cache + 306 * 4
        blocks = ((0x34187700, 59), (peer_management, 59), (peer_metadata, 3), (0x3418792C, 1))
        output = self.run(*(arg for address, count in blocks for arg in
                            ("-r32", f"0x{address:08X}", str(count * 4))))
        memory = {}
        for line in output.splitlines():
            match = re.match(r"^\s*(0x[0-9a-f]{8})\s*:\s*((?:[0-9a-f]{8}\s*)+)$", line, re.I)
            if match:
                address = int(match[1], 16)
                for offset, value in enumerate(match[2].split()):
                    memory[address + 4 * offset] = int(value, 16)

        def block(address, count):
            return [memory.get(address + 4 * index) for index in range(count)]

        def decode(words, board, discards):
            if None in words or words[:2] != [0x52415632, board] or not words[2]:
                return None
            return dict(
                board=board, uptime_ms=words[2], route={2: "SFP0", 3: "SFP1"}.get(words[24], "blocked"),
                route_state=words[26], tx_mask=words[55], break_ms=words[27], make_ms=words[28],
                frer_transition_start_ms=words[56], frer_standby_only_ms=words[57],
                frer_transition_ms=(words[57] - words[56]) & 0xffffffff if words[56] and words[57] else None,
                frer_discards=discards,
            )

        samples = {}
        local_words = block(*blocks[0])
        discards = memory.get(0x3418792C)
        local = decode(local_words, 2, discards)
        if not local or discards is None:
            raise RuntimeError("RAVEN2 management SRAM was missing or invalid.")
        samples[2] = local
        received_ms, _, valid = block(*blocks[2])
        peer = block(*blocks[1])
        if valid is not None and valid & 0xff == 1 and received_ms is not None and (
            (local["uptime_ms"] - received_ms) & 0xffffffff
        ) <= 5000 and None not in peer:
            remote = decode([int.from_bytes(word.to_bytes(4, "little"), "big") for word in peer], 1, None)
            if remote:
                samples[1] = remote
        return samples

    def clock_anchor(self):
        start = time.time()
        output = self.run("-r32", "0x34187708", "4")
        end = time.time()
        match = re.search(r"0x34187708\s*:\s*([0-9a-f]{8})\b", output, re.I)
        if not match:
            raise RuntimeError("Could not read RAVEN2 uptime for the throughput timeline.")
        return (start + end) / 2, int(match[1], 16), (end - start) / 2

    def command(self, value):
        self.run("-w32", "0x341879B4", str(value))


def complete(sample, previous, target):
    return (sample["route"] == target and sample["route_state"] == 3 and
            sample["make_ms"] != previous["make_ms"] and
            sample["uptime_ms"] >= previous["uptime_ms"])


def snapshots(viewer, local, peer, poll_errors):
    samples = {}
    for sock, magic, board in ((local, b"RTL1", 1), (peer, b"RTP1", 2)):
        try:
            samples[board] = viewer.poll(sock, magic, board)
        except (OSError, ValueError) as error:
            poll_errors[board] = str(error)
        else:
            poll_errors.pop(board, None)
    return samples


def open_telemetry_socket(timeout):
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        sock.bind(("192.168.50.10", 0))
        sock.connect(("192.168.50.42", 5004))
        sock.settimeout(timeout)
    except OSError:
        sock.close()
        raise
    return sock


def poll_only(viewer):
    errors = {}
    with open_telemetry_socket(1.5) as local, open_telemetry_socket(.6) as peer:
        for attempt in range(1, 6):
            samples = snapshots(viewer, local, peer, errors)
            for board in (1, 2):
                if board in samples:
                    sample = samples[board]
                    print(f"Poll {attempt} RAVEN{board} | uptime {sample['uptime_ms']} ms | "
                          f"route {sample['route']} | TX mask 0x{sample['tx_mask']:02x}")
                else:
                    print(f"Poll {attempt} RAVEN{board} | {errors[board]}")
            time.sleep(.4)


def check_probe(args, probe):
    initial = probe.read()
    if args.mode in ("ramp", "ramp-abrupt") and initial[0] != MAGIC:
        raise RuntimeError("Load the ramp-capable scripted firmware on RAVEN2.")
    if args.mode in ("abrupt", "both") and initial[0] == LEGACY_MAGIC:
        raise RuntimeError("Reload the updated scripted SRAM firmware for abrupt LOS testing.")
    if initial[2] != 0:
        raise RuntimeError("Reload or clear the RAVEN2 SRAM test before starting.")
    board = probe.run("-r32", "0x34187704", "4")
    if not re.search(r"0x34187704\s*:\s*00000002\b", board, re.I):
        raise RuntimeError("Move ST-LINK to RAVEN2.")


def trial_mode(args, trial):
    if args.mode in ("both", "ramp-abrupt"):
        if trial > args.trials:
            return "abrupt"
        return "ramp" if args.mode == "ramp-abrupt" else "gradual"
    return args.mode


def run_trials(args, probe, viewer, local, peer, writer, output, first_trial, events):
    poll_errors = {}

    def read_snapshots():
        if not args.swd_telemetry:
            return snapshots(viewer, local, peer, poll_errors)
        try:
            return probe.snapshots()
        except (RuntimeError, OSError, subprocess.SubprocessError) as error:
            poll_errors[2] = str(error)
            return {}

    for trial in range(first_trial, args.total + 1):
        mode = trial_mode(args, trial)
        baseline_deadline = time.monotonic() + args.settle_timeout
        stable_since = None
        stable_route = None
        replies = {1: 0, 2: 0}
        before = {}
        latest_baseline = {}
        baseline_updated = {}
        poll_errors.clear()
        while time.monotonic() < baseline_deadline:
            updates = read_snapshots()
            now = time.monotonic()
            for board, sample in updates.items():
                replies[board] += 1
                previous = latest_baseline.get(board)
                if previous is None or previous["uptime_ms"] != sample["uptime_ms"]:
                    baseline_updated[board] = now
                latest_baseline[board] = sample
            before = {board: sample for board, sample in latest_baseline.items()
                      if now - baseline_updated[board] <= 5.0}
            eligible = len(before) == 2 and before[1]["route"] in ("SFP0", "SFP1") and all(
                s["route"] == before[1]["route"] and s["route_state"] == 3 and
                s["tx_mask"] == (32 if s["route"] == "SFP0" else 64) for s in before.values()
            )
            if eligible:
                route = before[1]["route"]
                if stable_route != route:
                    stable_route, stable_since = route, time.monotonic()
                if time.monotonic() - stable_since >= args.recover_seconds:
                    break
            else:
                stable_since = stable_route = None
            time.sleep(0.15)
        else:
            status = ", ".join(
                f"RAVEN{board} route={sample['route']} TX mask=0x{sample['tx_mask']:02x}"
                + f" age={time.monotonic() - baseline_updated[board]:.1f}s"
                for board, sample in latest_baseline.items()
            ) or "no telemetry replies"
            errors = ", ".join(f"RAVEN{board}: {error}" for board, error in poll_errors.items())
            raise RuntimeError(f"Trial {trial} was not armed. Baseline did not settle ({status}). Replies RAVEN1={replies[1]}, RAVEN2={replies[2]}."
                               + (f" Last poll errors: {errors}." if errors else ""))

        source = before[1]["route"]
        target = "SFP1" if source == "SFP0" else "SFP0"
        before_duplicates = before[2]["frer_discards"]
        commands = {"gradual": 1000 + args.warning_ms, "abrupt": 62000, "ramp": 63000}
        long_abrupt = mode == "abrupt" and args.mode == "ramp-abrupt"
        probe.command(64000 if long_abrupt else commands[mode])
        # The firmware profile runs on the MCU clock. Under load it can advance
        # more slowly than wall time, so allow extra time before clearing it.
        timeout = {"gradual": args.warning_ms / 1000 + 22,
                   "abrupt": 75 if long_abrupt else 22, "ramp": 100}
        deadline = time.monotonic() + timeout[mode]
        done = {}
        replicated = False
        last = before.copy()
        while time.monotonic() < deadline:
            latest = read_snapshots()
            last.update(latest)
            replicated |= latest.get(1, {}).get("tx_mask") == 96
            for board, sample in latest.items():
                if complete(sample, before[board], target):
                    done[board] = sample
            if len(done) == 2:
                break
            time.sleep(0.15)
        timing = probe.read()
        if timing[6]:
            try:
                utc, uptime, uncertainty = probe.clock_anchor()
            except (RuntimeError, OSError, subprocess.SubprocessError) as error:
                print(f"Trial {trial} UTC alignment unavailable: {error}")
            else:
                age = (uptime - timing[6]) & 0xffffffff
                if age < 120000:
                    events.write(json.dumps(dict(
                        trial=trial, mode=mode, from_lane=source, to_lane=target,
                        trip_utc=utc - age / 1000, swd_half_window_s=uncertainty,
                        baseline_hold_ms=10000 if mode == "ramp" else 20000 if long_abrupt else None,
                        ramp_duration_ms=10000 if mode == "ramp" else None
                    )) + "\n")
                    events.flush()
        duplicate_delta = (last[2]["frer_discards"] - before_duplicates) & 0xffffffff
        for board in (1, 2):
            sample = done.get(board)
            result = "timeout"
            if not timing[6]:
                result = "trigger_missing"
            elif sample:
                result = "no_route_break" if sample["frer_transition_ms"] is not None else (
                    "route_break" if sample["break_ms"] else "timing_missing")
            row = dict(trial=trial, board=board, mode=mode, from_lane=source, to_lane=target, result=result,
                       programmed_route_break=True if result == "route_break" else (
                           False if result == "no_route_break" else None),
                       replication_observed=replicated, receiver_duplicate_delta=duplicate_delta,
                       arm_ms_raven2=timing[4] or None, warning_ms_raven2=timing[5] or None,
                       trip_ms_raven2=timing[6] or None,
                       warning_dwell_ms=(timing[6]-timing[5]) & 0xffffffff if timing[5] and timing[6] else None)
            if sample:
                row.update(transition_start_ms=sample["frer_transition_start_ms"] or None,
                           standby_only_ms=sample["frer_standby_only_ms"] or None,
                           frer_handoff_ms=sample["frer_transition_ms"],
                           break_ms=sample["break_ms"] or None, make_ms=sample["make_ms"],
                           break_to_make_ms=(sample["make_ms"]-sample["break_ms"]) & 0xffffffff
                           if sample["break_ms"] else None)
                if board == 2 and timing[6] and sample["frer_standby_only_ms"] >= timing[6]:
                    row["trip_to_standby_ms_raven2"] = sample["frer_standby_only_ms"] - timing[6]
            writer.writerow(row)
        output.flush()
        if len(done) != 2 or not timing[6]:
            print(f"  Trigger phase {timing[2]} | warning {timing[5] or '-'} | trip {timing[6] or '-'}")
            for board, sample in sorted(last.items()):
                elapsed = (sample["uptime_ms"] - before[board]["uptime_ms"]) & 0xffffffff
                print(f"  RAVEN{board} last observed | route {sample['route']} | "
                      f"state {sample['route_state']} | TX mask 0x{sample['tx_mask']:02x} | "
                      f"make {sample['make_ms']} ms | observed uptime advance {elapsed} ms")
            for board, error in sorted(poll_errors.items()):
                print(f"  RAVEN{board} last poll error: {error}")
        probe.command(1)
        if timing[6] and (mode == "ramp" or long_abrupt):
            # Keep the receiver window clear of the next scripted fault.
            time.sleep(11)
        print(f"{trial}/{args.total} {mode} {source} -> {target} | completed {len(done)}/2 | "
              f"replication {'observed' if replicated else 'not sampled'} | RX duplicate delta {duplicate_delta}")


def plot(csv_path):
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt

    with csv_path.open(newline="", encoding="utf-8") as source:
        rows = list(csv.DictReader(source))
    if not rows:
        print("No recorded trials to plot.")
        return
    metrics = (("frer_handoff_ms", "FRER handoff"), ("break_to_make_ms", "Break-to-make"),
               ("trip_to_standby_ms_raven2", "Local trip to standby-only"))
    fig, axes = plt.subplots(1, 3, figsize=(12, 4), layout="constrained")
    for ax, (key, title) in zip(axes, metrics):
        for mode in sorted({row.get("mode", "gradual") for row in rows}):
            for board in ("1", "2"):
                values = sorted(float(r[key]) for r in rows if r["board"] == board and
                                r.get("mode", "gradual") == mode and r[key])
                if values:
                    ax.step([values[0], *values], [0, *(i / len(values) for i in range(1, len(values) + 1))],
                            where="post", label=f"{mode.title()} RAVEN{board} (n={len(values)})")
        ax.set(title=title, xlabel="Milliseconds", ylabel="Cumulative fraction", ylim=(0, 1.02))
        ax.grid(alpha=.25)
        if ax.lines:
            ax.legend(fontsize=7)
        else:
            ax.text(.5, .5, "No measurements", ha="center", transform=ax.transAxes)
    fig.suptitle("RAVEN scripted handoff timing")
    for mode in sorted({row.get("mode", "gradual") for row in rows}):
        group = [row for row in rows if row.get("mode", "gradual") == mode]
        trials = {row["trial"] for row in group}
        known = {trial for trial in trials if all(
            row["result"] in ("route_break", "no_route_break")
            for row in group if row["trial"] == trial)}
        broken = {row["trial"] for row in group if row["result"] == "route_break"}
        print(f"{mode}: {len(broken & known)}/{len(known)} fully observed trials with a programmed "
              f"route break | {len(trials - known)} incomplete")
    destination = csv_path.with_suffix(".png")
    fig.savefig(destination, dpi=160)
    print(f"Plot {destination}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--trials", type=int, default=20, help="Trials per mode")
    parser.add_argument("--mode", choices=("gradual", "abrupt", "both", "ramp", "ramp-abrupt"), default="gradual")
    parser.add_argument("--warning-ms", type=int, default=5000)
    parser.add_argument("--recover-seconds", type=float, default=2)
    parser.add_argument("--settle-timeout", type=float, default=45)
    parser.add_argument("--resume", action="store_true", help="Append up to the requested total trial count")
    parser.add_argument("--csv", type=Path, default=Path("raven-frer-characterization.csv"))
    parser.add_argument("--cli", type=Path)
    parser.add_argument("--swd-telemetry", action="store_true", help="Read timing from RAVEN2 SRAM over ST-LINK")
    parser.add_argument("--poll-only", action="store_true", help="Check local and peer replies without ST-LINK or trials")
    parser.add_argument("--plot-only", action="store_true")
    args = parser.parse_args()
    if args.plot_only:
        plot(args.csv)
        return
    if not 1 <= args.trials <= 1000 or not 1 <= args.warning_ms <= 60000 or not 0 <= args.recover_seconds <= 8:
        parser.error("Check trial count, warning duration, or recovery time.")
    if not 5 <= args.settle_timeout <= 300:
        parser.error("--settle-timeout must be 5?300 seconds.")
    args.total = args.trials * (2 if args.mode in ("both", "ramp-abrupt") else 1)
    first_trial = 1
    if args.resume:
        with args.csv.open(newline="", encoding="utf-8-sig") as source:
            reader = csv.DictReader(source)
            if tuple(reader.fieldnames or ()) != FIELDS:
                parser.error("CSV header does not match this runner.")
            completed = {}
            for row in reader:
                trial = int(row["trial"])
                mode = trial_mode(args, trial)
                if row["mode"] != mode:
                    parser.error("Resume with the original mode and phase boundary.")
                completed.setdefault(trial, []).append(row["board"])
        if any(sorted(boards) != ["1", "2"] for boards in completed.values()):
            parser.error("Resume requires two saved board rows for every prior trial.")
        first_trial = max(completed, default=0) + 1
        if first_trial > args.total:
            plot(args.csv)
            return
    if args.swd_telemetry and args.poll_only:
        parser.error("--poll-only is for Ethernet telemetry.")
    viewer = None
    if not args.swd_telemetry:
        viewer = viewer_module()
        viewer.ensure_neighbor(1, "192.168.50.10", "192.168.50.42")
    if args.poll_only:
        poll_only(viewer)
        return
    cli = args.cli or next(Path(r"C:\ST\STM32CubeIDE_2.3.0\STM32CubeIDE\plugins").rglob("STM32_Programmer_CLI.exe"), None)
    if not cli:
        parser.error("Pass --cli with the path to STM32_Programmer_CLI.exe.")
    probe = Probe(cli)
    check_probe(args, probe)
    socket_context = nullcontext if args.swd_telemetry else open_telemetry_socket
    with socket_context(.4) as local, socket_context(.4) as peer, \
         args.csv.open("a" if args.resume else "x", newline="", encoding="utf-8") as output, \
         args.csv.with_suffix(".events.jsonl").open("a" if args.resume else "x", encoding="utf-8") as events:
        writer = csv.DictWriter(output, fieldnames=FIELDS)
        if not args.resume:
            writer.writeheader()
        try:
            run_trials(args, probe, viewer, local, peer, writer, output, first_trial, events)
        except (RuntimeError, OSError, subprocess.SubprocessError) as error:
            details = (getattr(error, "output", None) or "").strip()
            failure = f"{error}\n{details}".rstrip()
        else:
            failure = None
        finally:
            try:
                probe.command(1)
            except (OSError, subprocess.SubprocessError) as error:
                print(f"Could not clear the SRAM trigger: {error}")
    try:
        plot(args.csv)
    except ImportError:
        print("CSV saved. Install matplotlib to generate the plot with --plot-only.")
    if failure:
        raise SystemExit(failure)


if __name__ == "__main__":
    main()
