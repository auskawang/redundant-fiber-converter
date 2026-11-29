"""Read-only browser dashboard for the RAVEN BoardDiag RAM application."""
import argparse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
from pathlib import Path
import runpy
import threading
import time

FOLDER = Path(__file__).resolve().parent
ASSETS = FOLDER / "dashboard-web"


class Telemetry:
    def __init__(self, cli, reference):
        self.cli = cli
        self.reference = reference
        self.read = runpy.run_path(str(FOLDER / "board-dashboard.py"))
        self.stop = threading.Event()
        self.value = {"error": "Waiting for SWD telemetry"}
        threading.Thread(target=self.poll, daemon=True).start()

    def poll(self):
        reader = self.read["read_snapshot"]
        decoder = self.read["decode_snapshot"]
        last_valid = 0.0
        while not self.stop.is_set():
            try:
                sample = decoder(reader(self.cli), self.reference)
                if sample is not None:
                    adc, ina, values, sweep, sequence, ref, device, alert, faults = sample
                    self.value = dict(adc=adc, ina=ina, signals=values, sweep=sweep, sample=sequence,
                                      vrefint=ref * self.reference / 255, reference=self.reference,
                                      device=device, alert=alert, faults=faults, time=time.time())
                    last_valid = time.monotonic()
                elif time.monotonic() - last_valid > 4:
                    self.value = {"error": "Waiting for a complete ADC and INA snapshot"}
            except (RuntimeError, OSError, self.read["subprocess"].TimeoutExpired) as error:
                self.value = {"error": str(error)}
            self.stop.wait(0.4)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", type=int, default=8765)
    parser.add_argument("--reference", type=float, default=1.796)
    parser.add_argument("--cube-ide-root", type=Path, default=Path(r"C:\ST\STM32CubeIDE_2.3.0\STM32CubeIDE"))
    args = parser.parse_args()
    if not 1.1 <= args.reference <= 1.89:
        parser.error("--reference must be between 1.1 and 1.89 V")
    cli = next((args.cube_ide_root / "plugins").rglob("STM32_Programmer_CLI.exe"), None)
    if cli is None:
        parser.error("STM32CubeProgrammer CLI not found")
    telemetry = Telemetry(cli, args.reference)
    routes = {
        "/": ("index.html", "text/html"),
        "/dashboard.js": ("dashboard.js", "text/javascript"),
        "/dashboard.css": ("dashboard.css", "text/css"),
    }

    class Handler(BaseHTTPRequestHandler):
        def do_GET(self):
            if self.path == "/api/telemetry":
                body = json.dumps(telemetry.value, allow_nan=False).encode("utf-8")
                kind = "application/json"
            elif self.path in routes:
                name, kind = routes[self.path]
                body = (ASSETS / name).read_bytes()
            else:
                self.send_error(404)
                return
            self.send_response(200)
            self.send_header("Content-Type", f"{kind}; charset=utf-8")
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            self.wfile.write(body)

        def log_message(self, *_):
            pass

    try:
        with ThreadingHTTPServer(("127.0.0.1", args.port), Handler) as server:
            print(f"RAVEN dashboard: http://127.0.0.1:{args.port}/", flush=True)
            server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        telemetry.stop.set()


if __name__ == "__main__":
    main()
