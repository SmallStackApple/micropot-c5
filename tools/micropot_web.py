#!/usr/bin/env python3
"""micropot-web — integrated collection, observability and management.

PC-side operations console that multiplexes JSONL events and signed management
over persistent per-device TCP streams. Legacy UDP/TCP collection remains
available for old firmware, as does standalone log_collector.py.

    python3 tools/micropot_web.py
    python3 tools/micropot_web.py --bind 0.0.0.0 --token s3cret
    python3 tools/micropot_web.py --no-collector  # use an external collector

Devices are registered in devices.json (see devices.example.json) and can
also be added from the web UI. ``proto=stream`` uses one authenticated endpoint
for management and events. Only legacy multi-device collection needs
``event_host`` to identify each device's primary/source IP.
A PSK written as "${ENV_VAR}" is read from the environment instead of being
stored in plaintext.

The HTTP service uses FastAPI + Uvicorn. This module retains its original CLI
and thin helper wrappers for existing tools and regression tests.
"""
from __future__ import annotations

import argparse
import ipaddress
import os

from log_collector import Collector, serve as serve_collector  # compatibility
from micropot_proto import CtlError, call  # compatibility
from micropot_web_app import create_app
from micropot_web_app.journals import (
    CSV_COLUMNS, DEFAULT_LOG_LIMIT, LOG_TAIL_BYTES,
    export_csv as _export_csv,
    latest_perf as _latest_perf,
    list_log_files as _list_log_files,
    logs_dir,
    perf_history as _perf_history,
    read_log as _read_log,
)
from micropot_web_app.poller import (
    POLL_INTERVAL, POLL_INTERVAL_CHOICES, current_log_stats, device_items,
    device_schema, legacy_poller,
)
from micropot_web_app.server import run_server
from micropot_web_app.store import DeviceStore, expand_env as _expand_env

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
PROJECT_ROOT = os.path.dirname(SCRIPT_DIR)

# Legacy context for direct helper users only. FastAPI request handlers get the
# store and token from app.state/dependencies and never consult these globals.
STORE: DeviceStore | None = None
TOKEN = None


def poller(store: DeviceStore, stop):
    """Compatibility entrypoint; the application uses async PollerManager."""
    return legacy_poller(store, stop)


def _logs_dir(dev):
    """Resolve attributed journals first; external mode reads shared logs."""
    return logs_dir(STORE, dev)


def list_log_files(dev):
    return _list_log_files(STORE, dev)


def read_log(dev, fname, after, limit):
    return _read_log(STORE, dev, fname, after, limit)


def perf_history(dev, max_scan=2 * 1024 * 1024, limit=120):
    return _perf_history(STORE, dev, max_scan=max_scan, limit=limit)


def latest_perf(dev, max_scan=2 * 1024 * 1024):
    return _latest_perf(STORE, dev, max_scan=max_scan)


def export_csv(dev, fname):
    return _export_csv(STORE, dev, fname)


def _is_loopback(bind):
    if bind.lower() == "localhost":
        return True
    try:
        return ipaddress.ip_address(bind).is_loopback
    except ValueError:
        return False


def main():
    global STORE, TOKEN
    parser = argparse.ArgumentParser(
        description="micropot-c5 integrated operations console",
    )
    parser.add_argument(
        "--config", default=os.path.join(SCRIPT_DIR, "devices.json"),
        help="device registry file (default: tools/devices.json)",
    )
    parser.add_argument(
        "--bind", default="127.0.0.1",
        help="web bind address (default: 127.0.0.1, local only)",
    )
    parser.add_argument("--port", type=int, default=8080, help="web UI port")
    parser.add_argument(
        "--poll-interval", type=int, choices=POLL_INTERVAL_CHOICES,
        default=os.environ.get("MICROPOT_POLL_INTERVAL", str(int(POLL_INTERVAL))),
        help="device/page refresh interval in seconds (or env MICROPOT_POLL_INTERVAL)",
    )
    parser.add_argument(
        "--token", default=os.environ.get("MICROPOT_WEB_TOKEN"),
        help="access token required for /api/* (or env MICROPOT_WEB_TOKEN)",
    )
    parser.add_argument(
        "--no-collector", action="store_true",
        help="use an external log_collector.py and shared logs",
    )
    parser.add_argument(
        "--collect-host", default="0.0.0.0",
        help="embedded collector bind address",
    )
    parser.add_argument(
        "--collect-port", type=int, default=9999,
        help="embedded collector UDP/TCP port",
    )
    parser.add_argument(
        "--collect-proto", choices=["udp", "tcp", "both"], default="both",
        help="embedded collector transports",
    )
    parser.add_argument(
        "--log-dir", default="logs",
        help="combined and per-device JSONL root directory",
    )
    parser.add_argument(
        "--static-dir", default=os.path.join(PROJECT_ROOT, "web", "dist"),
        help="built React assets directory (default: web/dist)",
    )
    args = parser.parse_args()

    # The dashboard can change configuration and reboot devices. Never expose
    # that unauthenticated on a non-loopback listener.
    if not _is_loopback(args.bind) and not args.token:
        parser.error(
            "--token (or MICROPOT_WEB_TOKEN) is required when "
            "--bind is not a loopback address",
        )

    TOKEN = args.token
    STORE = DeviceStore(args.config, args.log_dir)
    if not STORE.devices:
        print(f"note: {args.config} 为空或不存在 — 可在网页中添加设备")
    mode = (
        "external collector" if args.no_collector else
        f"collecting {args.collect_proto} on "
        f"{args.collect_host}:{args.collect_port}"
    )
    warning = "" if _is_loopback(args.bind) else \
        "  WARNING: non-loopback listener requires token authentication.\n"
    print(
        f"micropot-web  http://{args.bind}:{args.port}  "
        f"({len(STORE.devices)} device(s)); {mode}\n{warning}",
    )
    try:
        run_server(
            STORE, bind=args.bind, port=args.port, token=args.token,
            static_dir=args.static_dir, log_dir=args.log_dir,
            collector_enabled=not args.no_collector,
            collect_host=args.collect_host, collect_port=args.collect_port,
            collect_proto=args.collect_proto, poll_interval=args.poll_interval,
        )
    except KeyboardInterrupt:
        pass
    finally:
        # Lifespan normally closes this already; close() is idempotent and this
        # also covers a Uvicorn startup failure before lifespan completion.
        STORE.close()


if __name__ == "__main__":
    main()
