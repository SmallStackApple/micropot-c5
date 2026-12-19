"""Local UI review server with isolated fixtures; never loads devices.json.

Run from the repository root: python test/pc/serve_web_review.py
Synthetic records are test fixtures only and are never included in the UI build.
"""
from __future__ import annotations

import json
import math
import sys
import tempfile
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))

import uvicorn
from micropot_web_app.app import create_app
from micropot_web_app.store import DeviceStore


def main():
    with tempfile.TemporaryDirectory(prefix="micropot-review-") as folder:
        root = Path(folder)
        store = DeviceStore(root / "devices.json", root / "logs")
        cfg = {
            "persona": "linux-419", "vdev1.ip": "192.0.2.21",
            "vdev1.persona": "ipcam-01", "vdev2.ip": "", "vdev2.persona": "",
            "lnx.host": "lab-linux", "lnx.wire": "linux419",
            "lnx.http": "apache@2.4.38", "lnx.http.port": "80",
            "lnx.ssh": "openssh@7.9p1", "lnx.ssh.port": "22",
            "lnx.s1": "", "lnx.s1.port": "0", "cam.host": "lab-camera",
            "u1.enable": "false", "u1.id": "custom-1", "u1.brand": "linux_419",
            "log.host": "192.0.2.2", "log.port": "9999", "log.tcp": "true",
            "log.console": "false", "perf.int_ms": "30000", "perf.temp_warn_c": "75",
            "net.default": "wifi", "net.wifi_on": "true", "net.eth_on": "false",
            "wifi.ssid": "", "wifi.pass": "***", "ctl.psk": "***",
        }
        personas = [
            {"ns": "lnx", "id": "linux-419", "hostname": "lab-linux", "enabled": True},
            {"ns": "cam", "id": "ipcam-01", "hostname": "lab-camera", "enabled": True},
            {"ns": "u1", "id": "custom-1", "enabled": False, "custom": True},
        ]
        services = [
            {"kind": "http", "id": "apache", "version": "2.4.38", "port": 80},
            {"kind": "http", "id": "apache", "version": "2.4.49", "port": 80},
            {"kind": "ssh", "id": "openssh", "version": "7.9p1", "port": 22},
        ]
        instances = [{"persona": "linux-419", "slot": 1, **s} for s in services[:1]]
        for i, name in enumerate(("lab-linux", "lab-camera", "lab-router")):
            logs = root / "logs" / name
            logs.mkdir(parents=True)
            store.add({"name": name, "host": f"192.0.2.{10+i}", "psk": "review-only", "logs": str(logs)})
            status = {
                "version": "0.5.0", "uptime_s": 183456 + i * 120,
                "cpu_pct_x10": 73 + i * 20, "cpu_mhz": 240, "task_count": 18,
                "heap_free": 145408, "heap_min": 122880, "heap_largest": 98304,
                "psram_free": 6815744, "psram_min": 6291456,
                "sessions_active": 3 + i, "sessions_accepted": 842, "session_overloads": 0,
                "wolf_cur": 49152, "wolf_peak": 98304, "rssi": -48,
                "temp_c_x10": 426, "reset_reason": "power_on", "boot": 7,
                "log_dropped": 0, "log_queued": 2, "log_send_failed": 0, "log_reconnects": 1,
                "tcb": {"total": 8, "cap": 128, "estab": 3, "syn_recv": 1, "time_wait": 4},
                "syn_rx": 1240, "syn_dropped": 0, "retransmits": 2,
                "vdevs": [{"ip": "primary", "persona": "linux-419"}, {"ip": "192.0.2.21", "persona": "ipcam-01"}],
            }
            store.poll_succeeded(name, status, {"dropped": 0, "queued": 2})
            if i == 2:
                store.poll_failed(name, "no reply (review fixture)")
                store.poll_failed(name, "no reply (review fixture)")
            events = []
            for n in range(60):
                events.append({"v": 1, "boot": 7, "seq": n, "ts": (181650 + n * 30) * 1000, "proto": "system", "evt": "perf", "data": {"heap_free": 145408 + int(math.sin(n / 5) * 8192), "psram_free": 6815744, "cpu_pct_x10": 73 + int(math.sin(n / 4) * 20), "sessions": 3, "tcbs": 8, "wolf_cur": 49152, "log_queued": 2, "temp_c_x10": 426}})
            for n in range(8):
                events.append({"v": 1, "boot": 7, "seq": 100+n, "ts": 183450000+n*1000, "proto": "ssh" if n % 2 else "http", "evt": "auth_attempt" if n % 2 else "request", "sip": f"192.0.2.{50+n}", "sport": 42100+n, "dip": "192.0.2.10", "dport": 22 if n % 2 else 80, "data": {"user": "root", "result": "fail"} if n % 2 else {"method": "GET", "uri": "/cgi-bin/status"}})
            (logs / "micropot-20261218.jsonl").write_text("".join(json.dumps(e) + "\n" for e in events), encoding="utf-8")
        def fake_ctl(name, cmd, key=None, value=None, **_kwargs):
            if cmd == "schema": return {"items": [{"key": k, "value": v} for k, v in cfg.items()], "next": 0}
            if cmd == "personas": return {"items": personas, "next": 0}
            if cmd == "services": return {"items": services, "next": 0}
            if cmd == "instances": return {"items": instances, "next": 0}
            if cmd == "tasks": return {"items": [{"name": "IDLE", "state": "R", "priority": 0, "stack_hwm": 1024, "runtime_us": 12345678}, {"name": "mp_ctl", "state": "B", "priority": 5, "stack_hwm": 2048, "runtime_us": 456789}], "next": 0}
            if cmd == "status": return store.runtime[name]["status"]
            if cmd == "set": cfg[key] = value
            if cmd == "unset": cfg[key] = ""
            return {"accepted": True}
        app = create_app(store, static_dir=ROOT / "web" / "dist", background=False)
        with patch.object(store, "ctl", side_effect=fake_ctl):
            uvicorn.run(app, host="127.0.0.1", port=8086)


if __name__ == "__main__":
    main()
