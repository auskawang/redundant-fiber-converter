"""Poll a locally attached RAVEN and record decoded and raw telemetry."""
import argparse
import contextlib
import io
from itertools import zip_longest
import datetime
import json
import math
import os
import random
import secrets
import shutil
import socket
import struct
import subprocess
import sys
import time

REPLY = struct.Struct("!4sI306I")
ADC_NAMES = (
    "3V3", "1V8", "1V15", "5V USB", "12V eFuse", "1V15 ETH SW",
    "1V15 ETH AL PHY", "1V15 ETH AL SD", "1V15 ETH PLL", "3V3 ETH SW LS",
    "3V3 ETH AH PHY", "3V3 ETH AH SD",
)
ADC_SCALES = (2.8, 2, 1.1, 11, 11, 1.1, 1.1, 1.1, 1.1, 2.8, 2.8, 2.8)
ROUTES = {0: "unknown", 1: "blocked", 2: "SFP0", 3: "SFP1"}


def dbm(raw):
    return 10 * math.log10(raw / 10000) if raw else None


def decode(words):
    frame, optics, mgmt = words[:15], words[15:50], words[50:109]
    dom, frer = words[109:173], words[173:185]
    power, ina, adc = words[185:270], words[270:288], words[288:]
    now = mgmt[2]
    modules = []
    for index in range(4):
        offset = 6 * index
        seq, stamp, status = dom[offset:offset + 3]
        age = (now - stamp) & 0xffffffff
        module = {
            "board": mgmt[1] if index < 2 else 3 - mgmt[1],
            "lane": index % 2, "sample": seq, "status": status,
            "age_ms": age if seq else None,
        }
        if seq and status == 5 and age <= 5000:
            raw = struct.pack("<3I", *dom[offset + 3:offset + 6])
            temp, volts, bias, tx, rx = struct.unpack_from("!h4H", raw)
            module.update(temp_c=temp / 256, volts=volts / 10000, bias_ma=bias / 500,
                          tx_uw=tx / 10, rx_uw=rx / 10, tx_dbm=dbm(tx), rx_dbm=dbm(rx))
        if index < 2:
            pins, pcs = optics[31 + index], optics[33 + index]
            base = 4 + 9 * index
            shadow = 25 + 13 * index
            module.update(
                mod_abs=bool(pins & 1), tx_fault=bool(pins & 2),
                los=bool(pins & 4), flt_n=bool(pins & 8),
                pcs=pcs, sync=pcs != 0xffffffff and bool(pcs & 1),
                link=pcs != 0xffffffff and bool(pcs & 16),
                heartbeat_tx=mgmt[base], heartbeat_rx=mgmt[base + 1],
                peer_flags=mgmt[base + 5],
                heartbeat_age_ms=(now - mgmt[base + 4]) & 0xffffffff if mgmt[base + 1] else None,
                optical_flags=dom[shadow], low_samples=dom[shadow + 2],
                board_temp_c=(dom[shadow + 6] * 1.796 / 255 - .5) * 100 if dom[shadow + 7] else None,
            )
        modules.append(module)

    rails = {}
    if adc[0] == 1 and adc[2] == 0x41444353 and adc[4] and not adc[4] & 1:
        for name, scale, counts in zip(ADC_NAMES, ADC_SCALES, adc[5:17]):
            pin_v = counts * 1.796 / 255
            rails[name] = {"adc_counts": counts, "adc_pin_v": pin_v,
                           "estimated_v": pin_v * scale, "adc_saturated": counts == 255}
    if ina[0] == 0x494e4134 and not ina[1] and ina[2] and not ina[2] & 1:
        for i, name in enumerate(ADC_NAMES[:3]):
            raw = ina[6 + 2 * i]
            signed = raw - 65536 if raw & 0x8000 else raw
            current = signed * (.25 if ina[5] & (1 << i) else 1)
            volts = ina[7 + 2 * i] * .0016
            rails.setdefault(name, {}).update(bus_v=volts, current_ma=current, power_mw=current * volts)
    return {
        "received_utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
        "board": mgmt[1], "uptime_ms": now, "route": ROUTES.get(mgmt[24], "unknown"),
        "tx_mask": mgmt[55], "route_state": mgmt[26], "break_ms": mgmt[27], "make_ms": mgmt[28],
        "frer_transition_start_ms": mgmt[56], "frer_standby_only_ms": mgmt[57],
        "frer_transition_ms": (mgmt[57] - mgmt[56]) & 0xffffffff if mgmt[56] and mgmt[57] else None,
        "frer_setup": frer[9], "frer_passed": frer[10], "frer_discards": frer[11],
        "frer_tx_classified": frer[2],
        "mask_write_errors": mgmt[58], "eth1_rx_errors": frame[6], "eth1_tx_errors": frame[8],
        "eth1_rx_unavailable": mgmt[54], "power_phase": power[1], "power_fault": power[2],
        "boot_rail_mv": power[4:7], "boot_events": [power[12 + 9*i:21 + 9*i] for i in range(min(power[11], 8))],
        "modules": modules, "rails": rails, "raw_words": words,
    }


def fixed_number(value, digits):
    return "-" if value is None else f"{value:.{digits}f}"


def print_grid(title, columns, rows, *, left=(0,)):
    panel_width = 82
    widths = [width for _, width in columns]
    extra = panel_width - (sum(widths) + 3 * len(widths) + 1)
    for i in range(extra):
        widths[i % len(widths)] += 1
    rule = "+" + "+".join("-" * (width + 2) for width in widths) + "+"

    def line(values):
        cells = []
        for i, (value, width) in enumerate(zip(values, widths)):
            alignment = "<" if i in left else ">"
            cells.append(f"{str(value)[:width]:{alignment}{width}}")
        return "| " + " | ".join(cells) + " |"

    print(f"\n{title}")
    print(rule)
    print(line(heading for heading, _ in columns))
    print(rule)
    for row in rows:
        print(line(row))
    print(rule)


def power_stages(sample):
    events = {event[0]: event for event in sample["boot_events"] if len(event) == 9}
    failure = events.get(8)
    stages = (
        ("Main 3.3 V and rails off", 1, (2,), "160 ms off check complete"),
        ("Switched 3.3 V and FLT_N", 2, (3,), "Load rail qualified"),
        ("Core 1.15 V and PGOOD", 3, (4, 5), "Core rail qualified"),
        ("Clock settle and reset guard", 5, (6,), "Clock wait elapsed"),
        ("Supervisor and reset release", 6, (7,), "Supervisor wait elapsed"),
    )
    for name, phase, completions, check in stages:
        completed = next((events[n] for n in completions if n in events), None)
        if failure and failure[7] == phase and not completed:
            yield name, "FAIL", failure[1], f"Fault code {failure[6]}"
        elif completed:
            yield name, "PASS", completed[1], check
        else:
            yield name, "-", "-", "-"
    if failure:
        yield "Power fault", "FAIL", failure[1], f"Code {failure[6]} / phase {failure[7]}"


def render(sample):
    send = {0: "Blocked", 32: "SFP0", 64: "SFP1", 96: "SFP0 + SFP1"}
    transition = sample["frer_transition_ms"]
    break_ms, make_ms = sample["break_ms"], sample["make_ms"]
    if break_ms and sample["route_state"] == 3 and make_ms:
        break_to_make = str((make_ms - break_ms) & 0xffffffff)
    elif break_ms and sample["route_state"] == 2:
        break_to_make = "Pending"
    elif sample.get("frer_transition_start_ms"):
        break_to_make = "No route break"
    else:
        break_to_make = "-"

    label = f"RAVEN{sample['board']}  /  Live telemetry"
    print(label)
    print("=" * len(label))
    print(f"  Uptime {sample['uptime_ms'] / 1000:>8.1f} s    "
          f"Active {sample['route']:<7}    TX {send.get(sample['tx_mask'], '?'):<11}")
    print_grid("Ethernet power startup", (
        ("Stage", 29), ("Result", 7), ("Time ms", 8), ("Recorded check", 25)
    ), power_stages(sample), left=(0, 1, 3))

    rails = []
    for name in ADC_NAMES:
        rail = sample["rails"].get(name, {})
        rails.append((name, *(fixed_number(rail.get(key), 3) for key in (
            "estimated_v", "bus_v", "current_ma", "power_mw"
        )), "Held" if rail.get("held") else ("Fresh" if rail else "-")))
    print_grid("Local power rails", (
        ("Rail", 18), ("ADC est. V", 10), ("INA bus V", 9), ("Current mA", 10),
        ("Power mW", 9), ("Sample", 6)
    ), rails, left=(0, 5))

    print_grid("Forwarding and Ethernet", (
        ("Metric", 22), ("Value", 14), ("Metric", 19), ("Value", 14)
    ), (
        ("FRER setup", f"{sample['frer_setup']}/3", "Mask write errors", sample["mask_write_errors"]),
        ("TX frames classified", f"{sample.get('frer_tx_classified', 0):,}", "", ""),
        ("RX frames passed", f"{sample['frer_passed']:,}", "RX errors", sample["eth1_rx_errors"]),
        ("RX duplicates dropped", f"{sample['frer_discards']:,}", "TX errors", sample["eth1_tx_errors"]),
        ("Last FRER handoff ms", str(transition) if transition is not None else "-",
         "RX unavailable", sample["eth1_rx_unavailable"]),
        ("Transition start ms", sample.get("frer_transition_start_ms") or "-",
         "Standby-only ms", sample.get("frer_standby_only_ms") or "-"),
        ("Break-to-make ms", break_to_make, "", ""),
    ), left=(0, 2))

    optics = []
    links = []
    for module in sample["modules"]:
        name = f"RAVEN{module['board']} SFP{module['lane']}"
        optics.append((name, *(fixed_number(module.get(key), digits) for key, digits in (
            ("temp_c", 2), ("volts", 4), ("bias_ma", 3), ("tx_dbm", 2), ("rx_dbm", 2), ("age_ms", 0)
        ))))
        if "pcs" in module:
            flags = module["optical_flags"]
            state = "Unavailable" if not flags & 16 else (
                "Tripped" if flags & 4 else "Pending" if flags & 2 else "Warning" if flags & 1 else "Clear"
            )
            links.append((
                f"SFP{module['lane']}", f"{module['pcs']:08X}",
                f"{int(module['sync'])}/{int(module['link'])}",
                f"{int(module['mod_abs'])}/{int(module['tx_fault'])}/{int(module['los'])}/{int(module['flt_n'])}",
                state, module["low_samples"], fixed_number(module["board_temp_c"], 1)
            ))
    print_grid("Optical modules / local and peer", (
        ("Module", 11), ("Temp C", 6), ("Vcc V", 7), ("Bias mA", 7),
        ("TX dBm", 7), ("RX dBm", 7), ("Age ms", 8)
    ), optics)
    print_grid("Local link health", (
        ("Port", 4), ("PCS", 8), ("Sync/Link", 9), ("ABS/FLT/LOS/FN", 14),
        ("RX state", 11), ("Low", 3), ("Board C", 7)
    ), links, left=(0, 4))
    print("  Status bits are MOD_ABS / TX_FAULT / LOS / FLT_N.")


def ensure_neighbor(board, source, target):
    mac = f"02:52:41:56:45:{0x4d + board:02x}"
    if os.name == "nt":
        command = (
            "$ErrorActionPreference = 'Stop'; "
            f"$nic = Get-NetIPAddress -IPAddress '{source}' -AddressFamily IPv4; "
            "if (@($nic).Count -ne 1) { throw 'Expected one wired bench interface.' }; "
            f"$neighbor = Get-NetNeighbor -InterfaceIndex $nic.InterfaceIndex -IPAddress '{target}' "
            "-ErrorAction SilentlyContinue; "
            f"$params = @{{InterfaceIndex=$nic.InterfaceIndex; IPAddress='{target}'; "
            f"LinkLayerAddress='{mac.replace(':', '-')}'; State='Permanent'}}; "
            "if (!$neighbor) { New-NetNeighbor @params | Out-Null } "
            "elseif ($neighbor.State -ne 'Permanent' -or "
            "$neighbor.LinkLayerAddress -ne $params.LinkLayerAddress) { Set-NetNeighbor @params | Out-Null }"
        )
        subprocess.run(["powershell.exe", "-NoProfile", "-Command", command], check=True)
    elif sys.platform == "darwin":
        interfaces = subprocess.check_output(["/sbin/ifconfig"], text=True)
        interface_for_source = None
        current = None
        for line in interfaces.splitlines():
            if line and not line[0].isspace():
                current = line.split(":", 1)[0]
            elif line.split()[:2] == ["inet", source]:
                interface_for_source = current
                break
        if not interface_for_source:
            raise RuntimeError(f"Assign {source}/24 to the Mac Ethernet adapter first")
        route = subprocess.check_output(["/sbin/route", "-n", "get", target], text=True)
        interface = next((line.split(":", 1)[1].strip() for line in route.splitlines()
                          if line.strip().startswith("interface:")), None)
        if interface != interface_for_source:
            raise RuntimeError(f"{target} routes through {interface or 'no interface'}, "
                               f"but {source} is on {interface_for_source}")
        check = subprocess.run(["/usr/sbin/arp", "-n", target], capture_output=True, text=True)
        entry = check.stdout.lower()
        if mac not in entry or f"on {interface} permanent" not in entry:
            subprocess.run(["sudo", "/usr/sbin/arp", "-s", target, mac, "ifscope", interface], check=True)
    else:
        raise RuntimeError("Automatic neighbor setup is available on Windows and macOS")


def display_rails(sample, previous):
    """Keep display values between sweeps. The JSONL still records each reply as received."""
    fields = ("estimated_v", "bus_v", "current_ma", "power_mw")
    now = sample["uptime_ms"]
    rows = {}
    for name in ADC_NAMES:
        current = sample["rails"].get(name, {})
        display = {}
        for field in fields:
            key = (name, field)
            if field in current:
                previous[key] = (current[field], now)
            if key in previous:
                value, stamp = previous[key]
                if now - stamp <= (30000 if field == "estimated_v" else 5000):
                    display[field] = value
                    if field not in current:
                        display["held"] = True
        rows[name] = display
    return {**sample, "rails": rows}


def poll(sock, magic, board):
    token = secrets.randbits(32)
    sock.send(struct.pack("!4sI", magic, token))
    timeout = sock.gettimeout()
    deadline = time.monotonic() + timeout
    try:
        while True:
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise TimeoutError("no matching telemetry reply")
            sock.settimeout(remaining)
            packet = sock.recv(REPLY.size + 1)
            if len(packet) != REPLY.size:
                continue
            received_magic, echoed, *words = REPLY.unpack(packet)
            if received_magic == magic and echoed == token and words[51] == board:
                return decode(words)
    finally:
        sock.settimeout(timeout)


def render_system(samples, local_board, peer_age, width):
    panels = []
    for board in (1, 2):
        sample = samples.get(board)
        info = "Direct connection" if board == local_board else (
            f"Via RAVEN{local_board} | {'stale' if peer_age > 3 else 'updated'} {peer_age:.1f} s ago"
        )
        if sample is None:
            panels.append([f"RAVEN{board}  /  Live telemetry", "Waiting for peer snapshot"])
            continue
        with contextlib.redirect_stdout(io.StringIO()) as output:
            render(sample)
        lines = output.getvalue().splitlines()
        lines.insert(3, info)
        panels.append(lines)

    if width >= 168:
        for left, right in zip_longest(*panels, fillvalue=""):
            print(f"{left:<82}    {right}".rstrip())
    else:
        print("\n\n".join("\n".join(lines) for lines in panels))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--board", type=int, choices=(1, 2), required=True)
    parser.add_argument("--log", help="JSONL capture file (defaults to a timestamped filename)")
    parser.add_argument("--skip-neighbor", action="store_true", help="Use an existing Ethernet neighbor entry")
    parser.add_argument("--local-only", action="store_true", help="Show only the directly connected board")
    parser.add_argument("--interval", type=float, default=1.0, help="Local polling interval in seconds (minimum 0.1)")
    parser.add_argument("--once", action="store_true")
    args = parser.parse_args()
    if not 0.1 <= args.interval <= 60:
        parser.error("--interval must be between 0.1 and 60 seconds")
    path = args.log or f"raven{args.board}-{datetime.datetime.now():%Y%m%d-%H%M%S}.jsonl"
    target = f"192.168.50.{41 + args.board}"
    source = f"192.168.50.{9 + args.board}"

    if not args.skip_neighbor:
        try:
            ensure_neighbor(args.board, source, target)
        except (OSError, subprocess.CalledProcessError, RuntimeError) as error:
            raise SystemExit(f"Could not configure the Ethernet neighbor for {target}. "
                             f"{error}. On Windows, use Administrator PowerShell for setup.") from error
    previous = {board: {} for board in (1, 2)}
    samples = {}
    peer_board = 3 - args.board
    peer_updated = time.monotonic()
    next_peer_poll = 0.0
    last_local_update = None
    with (
        socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock,
        socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as peer_sock,
        open(path, "a", encoding="utf-8") as log,
    ):
        sock.bind((source, 0))
        sock.connect((target, 5004))
        if not args.local_only:
            peer_sock.bind((source, 0))
            peer_sock.connect((target, 5004))
            peer_sock.settimeout(0.4)
        while True:
            cycle_start = time.monotonic()
            sock.settimeout(max(0.5, min(1.5, args.interval)))
            local_error = None
            try:
                for attempt in range(3 if args.once else 1):
                    try:
                        local = poll(sock, b"RTL1", args.board)
                        break
                    except TimeoutError:
                        if not args.once or attempt == 2:
                            raise
                        time.sleep(0.05)
            except (OSError, ValueError) as error:
                if args.once:
                    raise SystemExit(f"RAVEN{args.board} at {target}: {error}") from error
                local_error = error
            else:
                last_local_update = time.monotonic()
                updates = [local]
                if not args.local_only and cycle_start >= next_peer_poll:
                    next_peer_poll = cycle_start + 1.0
                    for _ in range(1 if args.interval < 0.5 else 3):
                        # ETH1 shares one pending transmit slot with management heartbeats.
                        time.sleep(0.03)
                        try:
                            peer = poll(peer_sock, b"RTP1", peer_board)
                        except (OSError, ValueError):
                            continue
                        old_peer = samples.get(peer_board)
                        if old_peer is None or old_peer["uptime_ms"] != peer["uptime_ms"]:
                            updates.append(peer)
                            peer_updated = time.monotonic()
                        break
                for sample in updates:
                    board = sample["board"]
                    if board in samples and sample["uptime_ms"] < samples[board]["uptime_ms"]:
                        previous[board].clear()
                    log.write(json.dumps(sample, allow_nan=False) + "\n")
                    samples[board] = display_rails(sample, previous[board])
                log.flush()
            if not args.once and sys.stdout.isatty():
                if os.name == "nt":
                    os.system("cls")
                else:
                    print("\033[2J\033[H", end="")
            if args.board in samples:
                if args.local_only:
                    render(samples[args.board])
                else:
                    render_system(samples, args.board, time.monotonic() - peer_updated,
                                  shutil.get_terminal_size().columns)
                if local_error is not None:
                    age = time.monotonic() - last_local_update
                    print(f"\nRAVEN{args.board} local snapshot held | {age:.1f} s since last reply")
                print(f"\nRecording to {path}", flush=True)
                if args.once:
                    return
            elif local_error is not None:
                print(f"Waiting for RAVEN{args.board} at {target} ({local_error})", flush=True)
            delay = args.interval * random.uniform(0.9, 1.1)
            time.sleep(max(0, cycle_start + delay - time.monotonic()))


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        pass
