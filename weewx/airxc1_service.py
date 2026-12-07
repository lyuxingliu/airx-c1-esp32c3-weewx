"""
WeeWX Service for Airx C1 (ESP32-C3 + PM3007 Bypass Bridge) Air Quality Sensor(s).

Listens on a lightweight HTTP JSON endpoint (default: 0.0.0.0:8089/api/v1/airxc1)
and injects PM1.0 / PM2.5 / PM10 readings (ug/m^3) into WeeWX LOOP packets and
ARCHIVE records as `airx_pm1_0`, `airx_pm2_5`, and `airx_pm10`.

Completely isolated from VindriktningService (port 8088, `pm2_5`).
Compatible with WeeWX 4.x and 5.x.
"""

import hmac
import json
import logging
import re
import threading
import time
from http.server import BaseHTTPRequestHandler, HTTPServer

import weewx
from weewx.engine import StdService

log = logging.getLogger(__name__)
_VALID_PREFIX_RE = re.compile(r"^[A-Za-z_][A-Za-z0-9_]{0,47}$")


class _ThreadingHTTPServer(HTTPServer):
    allow_reuse_address = True
    daemon_threads = True


class AirxC1Service(StdService):
    """WeeWX StdService receiving PM1.0/PM2.5/PM10 data pushed from Airx-C1 ESP32-C3 bridges."""

    def __init__(self, engine, config_dict):
        super().__init__(engine, config_dict)

        svc_cfg = config_dict.get("AirxC1", {})
        self.bind_address = svc_cfg.get("bind_address", "0.0.0.0")
        self.port = int(svc_cfg.get("port", 8089))
        self.api_path = svc_cfg.get("api_path", "/api/v1/airxc1")
        self.api_token = svc_cfg.get("api_token", "").strip()
        self.stale_timeout = int(svc_cfg.get("stale_timeout", 300))

        # Optional multi-sensor mapping: device_id (e.g. AirxC1-1A2B) -> column prefix (default: "airx")
        self.device_map = {}
        raw_devices = svc_cfg.get("devices", {})
        if isinstance(raw_devices, dict):
            for dev_id, prefix in raw_devices.items():
                prefix_str = str(prefix).strip()
                if _VALID_PREFIX_RE.match(prefix_str):
                    self.device_map[str(dev_id).strip()] = prefix_str
                else:
                    log.warning("AirxC1 ignoring invalid prefix %r for %r", prefix, dev_id)

        self._lock = threading.Lock()
        self._readings = {}  # prefix -> ({"pm1_0": float, "pm2_5": float, "pm10": float}, ts)

        self._server = None
        if isinstance(engine, weewx.engine.DummyEngine):
            log.info("AirxC1Service running under DummyEngine; skipping HTTP listener.")
            return

        try:
            self._server = self._start_http_server()
        except OSError as exc:
            log.warning("AirxC1Service could not bind %s:%d (%s)", self.bind_address, self.port, exc)
            return

        self.bind(weewx.NEW_LOOP_PACKET, self._on_new_loop_packet)
        self.bind(weewx.NEW_ARCHIVE_RECORD, self._on_new_archive_record)
        log.info(
            "AirxC1Service listening on http://%s:%d%s (token_auth=%s, stale_timeout=%ds, devices=%d)",
            self.bind_address,
            self.port,
            self.api_path,
            bool(self.api_token),
            self.stale_timeout,
            len(self.device_map),
        )

    def _resolve_prefix(self, device_id):
        if device_id and device_id in self.device_map:
            return self.device_map[device_id]
        return "airx"

    @staticmethod
    def _parse_pm(data, key):
        if key not in data or data[key] is None:
            return None
        val = float(data[key])
        if val < 0.0 or val > 2000.0:
            raise ValueError(f"{key} out of range")
        return val

    def _start_http_server(self):
        service = self

        class RequestHandler(BaseHTTPRequestHandler):
            def log_message(self, fmt, *args):
                log.debug("AirxC1 HTTP: " + fmt, *args)

            def _send_json(self, status_code, payload):
                body = json.dumps(payload).encode("utf-8")
                self.send_response(status_code)
                self.send_header("Content-Type", "application/json; charset=utf-8")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            def do_GET(self):
                if self.path == "/health":
                    sensors = service.get_all_fresh()
                    primary = sensors.get("airx")
                    self._send_json(
                        200,
                        {
                            "ok": True,
                            "airx_pm1_0": primary["pm1_0"] if primary else None,
                            "airx_pm2_5": primary["pm2_5"] if primary else None,
                            "airx_pm10": primary["pm10"] if primary else None,
                            "age_sec": primary["age_sec"] if primary else None,
                            "sensors": sensors,
                        },
                    )
                    return
                self._send_json(404, {"ok": False, "error": "not found"})

            def do_POST(self):
                if self.path != service.api_path:
                    self._send_json(404, {"ok": False, "error": "not found"})
                    return

                if service.api_token:
                    auth_header = self.headers.get("Authorization", "")
                    expected = f"Bearer {service.api_token}"
                    if not hmac.compare_digest(auth_header, expected):
                        log.warning("AirxC1 unauthorized push from %s", self.client_address[0])
                        self._send_json(401, {"ok": False, "error": "unauthorized"})
                        return

                try:
                    content_length = int(self.headers.get("Content-Length", "0"))
                except ValueError:
                    self._send_json(400, {"ok": False, "error": "invalid content-length"})
                    return

                if content_length <= 0 or content_length > 2048:
                    self._send_json(400, {"ok": False, "error": "invalid payload size"})
                    return

                raw = self.rfile.read(content_length)
                try:
                    data = json.loads(raw.decode("utf-8"))
                except Exception:
                    self._send_json(400, {"ok": False, "error": "invalid json"})
                    return

                if "pm2_5" not in data:
                    self._send_json(400, {"ok": False, "error": "missing pm2_5"})
                    return

                try:
                    pm1_0 = service._parse_pm(data, "pm1_0")
                    pm2_5 = service._parse_pm(data, "pm2_5")
                    pm10 = service._parse_pm(data, "pm10")
                except (TypeError, ValueError) as exc:
                    self._send_json(400, {"ok": False, "error": str(exc)})
                    return

                device_id = str(data.get("device_id", "")).strip()
                prefix = service._resolve_prefix(device_id)
                service.update_reading(prefix, pm1_0, pm2_5, pm10)
                log.info(
                    "AirxC1 received %s (PM1.0=%s, PM2.5=%.1f, PM10=%s ug/m^3) from %s (%s)",
                    prefix,
                    f"{pm1_0:.1f}" if pm1_0 is not None else "n/a",
                    pm2_5,
                    f"{pm10:.1f}" if pm10 is not None else "n/a",
                    device_id or "unknown",
                    self.client_address[0],
                )
                self._send_json(
                    200,
                    {
                        "ok": True,
                        "prefix": prefix,
                        "pm1_0": pm1_0,
                        "pm2_5": pm2_5,
                        "pm10": pm10,
                    },
                )

        server = _ThreadingHTTPServer((self.bind_address, self.port), RequestHandler)
        thread = threading.Thread(
            target=server.serve_forever,
            name="AirxC1HTTPThread",
            daemon=True,
        )
        thread.start()
        return server

    def update_reading(self, prefix, pm1_0, pm2_5, pm10):
        with self._lock:
            self._readings[prefix] = (
                {"pm1_0": pm1_0, "pm2_5": pm2_5, "pm10": pm10},
                time.time(),
            )

    def get_all_fresh(self):
        now = time.time()
        fresh = {}
        with self._lock:
            for prefix, (vals, ts) in self._readings.items():
                age = now - ts
                if age <= self.stale_timeout:
                    fresh[prefix] = {
                        "pm1_0": vals["pm1_0"],
                        "pm2_5": vals["pm2_5"],
                        "pm10": vals["pm10"],
                        "age_sec": round(age, 1),
                    }
        return fresh

    def _inject(self, packet):
        fresh = self.get_all_fresh()
        for prefix, info in fresh.items():
            if info["pm1_0"] is not None:
                packet[f"{prefix}_pm1_0"] = info["pm1_0"]
            if info["pm2_5"] is not None:
                packet[f"{prefix}_pm2_5"] = info["pm2_5"]
            if info["pm10"] is not None:
                packet[f"{prefix}_pm10"] = info["pm10"]

    def _on_new_loop_packet(self, event):
        self._inject(event.packet)

    def _on_new_archive_record(self, event):
        self._inject(event.record)

    def shutDown(self):
        if self._server:
            log.info("Shutting down AirxC1Service HTTP server")
            self._server.shutdown()
            self._server.server_close()
            self._server = None
