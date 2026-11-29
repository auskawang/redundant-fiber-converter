"""Local RAVEN telemetry dashboard. Read-only SWD; no third-party Python packages."""
import argparse
from collections import deque
from datetime import datetime
import math
from pathlib import Path
import queue
import re
import subprocess
import threading
import time
import tkinter as tk
from tkinter import ttk

RAILS = (
    ("3V3", 2.8), ("1V8", 2.0), ("1V15", 1.1), ("5V USB", 11), ("12V eFuse", 11),
    ("1V15 ETH SW", 1.1), ("1V15 ETH AL PHY", 1.1), ("1V15 ETH AL SD", 1.1),
    ("1V15 ETH PLL", 1.1), ("3V3 ETH SW LS", 2.8), ("3V3 ETH AH PHY", 2.8),
    ("3V3 ETH AH SD", 2.8),
)
INA_RAILS = ("3V3", "1V8", "1V15")
ALERT = {0: "Waiting", 1: "Armed", 2: "Passed", 3: "Failed", 4: "Precondition/programming failed"}
ADC_BASE, INA_BASE, VTOR, FAULTS = 0x34187000, 0x34187100, 0xE000ED08, 0xE000ED28
READS = ((ADC_BASE, 68), (ADC_BASE + 16, 4), (INA_BASE, 72),
         (INA_BASE + 8, 4), (VTOR, 4), (FAULTS, 8))


def read_snapshot(cli):
    args = [str(cli), "-c", "port=SWD", "mode=HOTPLUG", "freq=100"]
    for addr, size in READS:
        args.extend(("-r32", f"0x{addr:08X}", str(size)))
    result = subprocess.run(args, capture_output=True, text=True, errors="replace", timeout=8,
                            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    if result.returncode:
        errors = [line.strip() for line in result.stdout.splitlines() if "Error" in line or "Voltage" in line]
        raise RuntimeError(" | ".join(errors) or result.stderr.strip() or "SWD read failed")
    groups = []
    for line in result.stdout.splitlines():
        if "Reading 32-bit memory content" in line:
            groups.append([])
        match = re.match(r"^0x[0-9a-fA-F]{8}\s*:\s*([0-9a-fA-F ]+)$", line)
        if match and groups:
            groups[-1].extend(int(word, 16) for word in match[1].split())
    if [len(words) for words in groups] != [17, 1, 18, 1, 1, 2]:
        raise RuntimeError("Unexpected SWD response")
    return groups


def decode_snapshot(groups, reference):
    adc, adc_check, ina, ina_check, vector, faults = groups
    if adc[2] != 0x41444353 or ina[0] != 0x494E4134 or vector[0] != 0x34184000:
        raise RuntimeError("Start the combined RAM image with run-handoff.ps1 -BoardDiag")
    if adc[0] != 1 or ina[1]:
        raise RuntimeError(f"ADC status 0x{adc[0]:X}, INA status 0x{ina[1]:X}")
    if (not adc[4] or adc[4] & 1 or adc[4] != adc_check[0] or
            not ina[2] or ina[2] & 1 or ina[2] != ina_check[0]):
        return None  # Reject snapshots that overlap a firmware update.
    values, voltages, currents = {}, [], []
    for (name, scale), raw in zip(RAILS, adc[5:]):
        pin = raw * reference / 255
        rail = pin * scale
        voltages.append((name, raw, pin, rail))
        if raw < 255:
            values[f"{name} rail (V)"] = rail
        values[f"{name} ADC pin (V)"] = pin
    for index, name in enumerate(INA_RAILS):
        bits = ina[6 + 2 * index]
        raw = bits - 65536 if bits & 0x8000 else bits
        shunt_mv = raw * (0.000625 if ina[5] & (1 << index) else 0.0025)
        bus = ina[7 + 2 * index] * 0.0016
        ma = shunt_mv / 0.0025
        mw = bus * ma
        currents.append((name, bus, raw, shunt_mv, ma, mw))
        values[f"{name} current (mA)"] = ma
        values[f"{name} power (mW)"] = mw
        values[f"{name} INA bus (V)"] = bus
    alert = (ina[12], ina[15], bool(ina[16]), bool(ina[17]))
    return voltages, currents, values, adc[4] // 2, ina[2] // 2, adc[3], ina[4], alert, faults


def table(parent, labels, widths, rows):
    widget = ttk.Treeview(parent, columns=labels, show="headings", height=rows)
    for label, width in zip(labels, widths):
        widget.heading(label, text=label)
        widget.column(label, width=width, minwidth=55, anchor="w")
    return widget


class Dashboard:
    def __init__(self, window, cli, reference):
        self.window, self.reference = window, reference
        self.inbox = queue.Queue(maxsize=2)
        self.history = {}
        self.bounds = {}
        self.alarm_state = {}
        self.last_sequence = None
        self.last_alert = None
        self.epoch = time.monotonic()
        self.stop = threading.Event()
        window.title("RAVEN board diagnostics")
        window.geometry("1050x790")
        window.minsize(830, 690)
        window.protocol("WM_DELETE_WINDOW", self.close)

        content = ttk.Frame(window, padding=14)
        content.pack(fill="both", expand=True)
        ttk.Label(content, text="RAVEN board diagnostics", font=("Segoe UI", 19, "bold")).pack(anchor="w")
        self.status = tk.StringVar(value="Waiting for SWD telemetry")
        ttk.Label(content, textvariable=self.status).pack(anchor="w", pady=(4, 8))
        self.boot = tk.StringVar()
        self.alert = tk.StringVar()
        ttk.Label(content, textvariable=self.boot).pack(anchor="w")
        ttk.Label(content, textvariable=self.alert).pack(anchor="w", pady=(3, 10))

        tabs = ttk.Notebook(content)
        tabs.pack(fill="x")
        self.adc_table = table(tabs, ("Voltage sense", "Counts", "ADC pin (V)", "Rail (V)"), (230, 100, 120, 120), 12)
        self.ina_table = table(tabs, ("Rail", "Bus (V)", "Raw shunt", "Shunt (mV)", "Current (mA)", "Power (mW)"),
                               (110, 100, 100, 110, 110, 110), 5)
        tabs.add(self.adc_table, text="Voltage sense")
        tabs.add(self.ina_table, text="INA current and power")

        controls = ttk.Frame(content)
        controls.pack(fill="x", pady=(10, 4))
        metrics = ([f"{rail} {kind}" for rail, _ in RAILS for kind in ("rail (V)", "ADC pin (V)")] +
                   [f"{rail} {kind}" for rail in INA_RAILS for kind in ("current (mA)", "power (mW)", "INA bus (V)")])
        self.metric = tk.StringVar(value=metrics[0])
        chooser = ttk.Combobox(controls, values=metrics, textvariable=self.metric, state="readonly", width=34)
        chooser.pack(side="left", padx=(0, 12))
        chooser.bind("<<ComboboxSelected>>", self.choose_metric)
        self.low, self.high = tk.StringVar(), tk.StringVar()
        for label, variable in (("Low", self.low), ("High", self.high)):
            ttk.Label(controls, text=label).pack(side="left", padx=(0, 4))
            ttk.Entry(controls, textvariable=variable, width=8).pack(side="left", padx=(0, 10))
        ttk.Button(controls, text="Apply display limits", command=self.set_limits).pack(side="left")
        self.chart = tk.Canvas(content, height=185, bg="#f8fafc", highlightthickness=1, highlightbackground="#cbd5e1")
        self.chart.pack(fill="both", expand=True)
        self.chart.bind("<Configure>", lambda _: self.draw())
        self.events = tk.Listbox(content, height=4)
        self.events.pack(fill="x", pady=(8, 0))
        threading.Thread(target=self.poll, args=(cli,), daemon=True).start()
        window.after(150, self.update)

    def close(self):
        self.stop.set()
        self.window.destroy()

    def poll(self, cli):
        while not self.stop.is_set():
            try:
                snapshot = decode_snapshot(read_snapshot(cli), self.reference)
                if snapshot is not None:
                    self.publish(snapshot)
            except (RuntimeError, OSError, subprocess.TimeoutExpired) as error:
                self.publish(str(error))
            self.stop.wait(0.5)

    def publish(self, item):
        try:
            self.inbox.put_nowait(item)
        except queue.Full:
            pass

    def log(self, message):
        self.events.insert(0, f"{datetime.now():%H:%M:%S}  {message}")
        if self.events.size() > 100:
            self.events.delete(100, tk.END)

    def choose_metric(self, _):
        low, high = self.bounds.get(self.metric.get(), (None, None))
        self.low.set("" if low is None else str(low))
        self.high.set("" if high is None else str(high))
        self.draw()

    def set_limits(self):
        try:
            low, high = (float(item.get()) if item.get().strip() else None for item in (self.low, self.high))
            if any(value is not None and not math.isfinite(value) for value in (low, high)):
                raise ValueError
            if low is not None and high is not None and low >= high:
                raise ValueError
        except ValueError:
            self.log("Enter finite limits with Low below High. Leave either blank to disable it.")
            return
        metric = self.metric.get()
        self.bounds[metric] = (low, high)
        self.alarm_state.pop(metric, None)
        self.log(f"Display limits applied to {metric}")
        self.draw()

    def update(self):
        try:
            while True:
                item = self.inbox.get_nowait()
                if isinstance(item, str):
                    self.status.set(f"Telemetry unavailable | {item}")
                else:
                    self.show(item)
        except queue.Empty:
            pass
        self.window.after(150, self.update)

    def show(self, snapshot):
        adc, ina, values, sweep, sample, ref, device, alert, faults = snapshot
        self.status.set(f"Live SWD | {datetime.now():%H:%M:%S} | ADC sweep {sweep} | INA sample {sample}")
        self.boot.set(f"Boot: RAM application active (VTOR 0x34184000)  |  CFSR 0x{faults[0]:08X}  HFSR 0x{faults[1]:08X}")
        state, flags, asserted, released = alert
        self.alert.set(f"INA4235 0x{device:04X} | 1V15 alert test: {ALERT.get(state, state)} | FLAGS 0x{flags:04X} | "
                       f"PP10 low seen: {asserted} | Released: {released} | VREFINT {ref * self.reference / 255:.3f} V")
        if alert != self.last_alert and state >= 2:
            self.log(f"INA log-only self-test {ALERT.get(state, state)}, FLAGS 0x{flags:04X}")
        self.last_alert = alert
        seq = sweep, sample
        if seq == self.last_sequence:
            return
        if self.last_sequence and (sweep < self.last_sequence[0] or sample < self.last_sequence[1]):
            self.history.clear()
            self.alarm_state.clear()
            self.epoch = time.monotonic()
            self.log("Firmware restarted; plot history reset")
        self.last_sequence = seq
        self.fill(self.adc_table, ((name, raw, f"{pin:.3f}", f"{'>=' if raw == 255 else ''}{rail:.3f}")
                                   for name, raw, pin, rail in adc))
        self.fill(self.ina_table, ((name, f"{bus:.3f}", raw, f"{mv:.4f}", f"{ma:.2f}", f"{mw:.2f}")
                                   for name, bus, raw, mv, ma, mw in ina))
        now = time.monotonic() - self.epoch
        for metric, value in values.items():
            self.history.setdefault(metric, deque(maxlen=180)).append((now, value))
            low, high = self.bounds.get(metric, (None, None))
            outside = (low is not None and value < low) or (high is not None and value > high)
            if outside and not self.alarm_state.get(metric):
                self.log(f"Display limit crossed: {metric} = {value:.3f}")
            elif not outside and self.alarm_state.get(metric):
                self.log(f"Back within display limits: {metric}")
            self.alarm_state[metric] = outside
        self.draw()

    @staticmethod
    def fill(widget, rows):
        widget.delete(*widget.get_children())
        for row in rows:
            widget.insert("", "end", values=row)

    def draw(self):
        canvas = self.chart
        canvas.delete("all")
        name = self.metric.get()
        points = list(self.history.get(name, ()))
        canvas.create_text(12, 13, text=name, anchor="w", fill="#0f172a")
        if len(points) < 2:
            canvas.create_text(12, 38, text="Waiting for samples", anchor="w", fill="#475569")
            return
        low, high = self.bounds.get(name, (None, None))
        values = [value for _, value in points] + [v for v in (low, high) if v is not None]
        lo, hi = min(values), max(values)
        padding = max(0.003, (hi - lo) * 0.08)
        lo, hi = lo - padding, hi + padding
        first, last = points[0][0], points[-1][0]
        left, right, top, bottom = 66, max(80, canvas.winfo_width() - 14), 28, max(35, canvas.winfo_height() - 24)

        def y(value):
            return bottom - (value - lo) / (hi - lo) * (bottom - top)

        for value in (lo, (lo + hi) / 2, hi):
            canvas.create_line(left, y(value), right, y(value), fill="#cbd5e1")
            canvas.create_text(left - 5, y(value), text=f"{value:.3f}", anchor="e", fill="#475569")
        for value in (low, high):
            if value is not None:
                canvas.create_line(left, y(value), right, y(value), fill="#b45309", dash=(5, 4))
        xy = []
        for seconds, value in points:
            xy.extend((left + (seconds - first) / max(0.001, last - first) * (right - left), y(value)))
        canvas.create_line(*xy, fill="#0369a1", width=2)
        canvas.create_text(left, bottom + 13, text=f"{first:.1f} s", anchor="w", fill="#475569")
        canvas.create_text(right, bottom + 13, text=f"{last:.1f} s", anchor="e", fill="#475569")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cube-ide-root", type=Path, default=Path(r"C:\ST\STM32CubeIDE_2.3.0\STM32CubeIDE"))
    parser.add_argument("--reference", type=float, default=1.796)
    parser.add_argument("--once", action="store_true", help="Print one live snapshot without opening a window.")
    args = parser.parse_args()
    if not 1.1 <= args.reference <= 1.89:
        parser.error("--reference must be between 1.1 and 1.89 V")
    cli = next((args.cube_ide_root / "plugins").rglob("STM32_Programmer_CLI.exe"), None)
    if cli is None:
        parser.error("STM32CubeProgrammer CLI not found")
    if args.once:
        for _ in range(12):
            snapshot = decode_snapshot(read_snapshot(cli), args.reference)
            if snapshot is not None:
                adc, ina, _, sweep, sample, ref, device, alert, faults = snapshot
                print(f"RAM application | ADC sweep {sweep} | INA sample {sample} | Device 0x{device:04X}")
                print(f"Fault registers {faults} | ALERT {ALERT.get(alert[0])} FLAGS 0x{alert[1]:04X} asserted={alert[2]} released={alert[3]}")
                print(f"VREFINT {ref * args.reference / 255:.3f} V")
                for name, raw, pin, rail in adc:
                    print(f"{name:<18} ADC {raw:3}  pin {pin:.3f} V  rail {rail:.3f} V")
                for name, bus, raw, shunt, current, power in ina:
                    print(f"{name:<18} INA {bus:.3f} V  shunt {raw} ({shunt:.4f} mV)  {current:.2f} mA  {power:.2f} mW")
                return
        raise SystemExit("No complete ADC and INA snapshot received")
    window = tk.Tk()
    Dashboard(window, cli, args.reference)
    window.mainloop()


if __name__ == "__main__":
    main()
