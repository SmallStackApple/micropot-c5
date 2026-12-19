"""Thread-safe device registry, runtime cache, and per-device journals."""
from __future__ import annotations

import json
import os
import re
import threading
import time
from datetime import datetime

from micropot_proto import CtlError, call

from .stream import UnifiedClient

_ENV_REF = re.compile(r"\$\{([A-Za-z_][A-Za-z0-9_]*)\}")


def expand_env(value):
    """Expand one complete ``${VAR}`` reference, or return *value* unchanged."""
    if isinstance(value, str):
        match = _ENV_REF.fullmatch(value)
        if match:
            return os.environ.get(match.group(1))
    return value


class DeviceStore:
    """Shared state used by collector callbacks and worker-thread ctl calls.

    The dictionaries and runtime snapshots remain thread-safe: signed calls run
    in worker threads, while collector callbacks run on the asyncio loop.
    ``ctl_locks`` serializes management traffic independently for each device.
    """

    def __init__(self, path, log_root="logs"):
        self.path = os.fspath(path)
        self.log_root = os.fspath(log_root)
        self.lock = threading.RLock()
        self.journal_lock = threading.Lock()
        self.ctl_locks = {}
        self.devices = {}
        self.runtime = {}
        self.alerts = []
        self.journals = {}
        self.stream_clients = {}
        self.stream_sink = None
        self.routed_logs = False
        self.collector = {
            "enabled": False, "streaming": False, "routed": 0, "unmatched": 0,
            "log_root": self.log_root,
        }
        self._alert_id = 0
        self.load()

    @staticmethod
    def _new_runtime():
        return {
            "online": False, "status": None, "logstats": None,
            "last_error": None, "last_seen": None, "fails": 0,
        }

    def _make_device(self, cfg):
        raw_psk = cfg.get("psk", "")
        psk = expand_env(raw_psk)
        return {
            "name": cfg["name"],
            "host": cfg["host"],
            "event_host": cfg.get("event_host", ""),
            "port": int(cfg.get("port", 55555)),
            "proto": cfg.get("proto", "udp"),
            "psk": psk if psk is not None else "",
            "psk_saved": raw_psk,
            "psk_missing": psk is None,
            "logs": cfg.get("logs") or self.log_root,
        }

    def load(self):
        try:
            with open(self.path, encoding="utf-8") as fp:
                raw = json.load(fp)
        except FileNotFoundError:
            raw = {"devices": []}
        except (OSError, json.JSONDecodeError) as exc:
            raise SystemExit(f"error: cannot read {self.path}: {exc}")
        for cfg in raw.get("devices", []):
            dev = self._make_device(cfg)
            self.devices[dev["name"]] = dev
            self.ctl_locks[dev["name"]] = threading.RLock()
            self.runtime[dev["name"]] = self._new_runtime()

    def save(self):
        """Atomically persist configuration, retaining environment PSK refs."""
        out = {"devices": []}
        for dev in self.devices.values():
            out["devices"].append({
                "name": dev["name"], "host": dev["host"],
                "event_host": dev.get("event_host", ""),
                "port": dev["port"], "proto": dev["proto"],
                "psk": dev.get("psk_saved", dev["psk"]),
                "logs": dev["logs"],
            })
        parent = os.path.dirname(os.path.abspath(self.path))
        os.makedirs(parent, exist_ok=True)
        tmp = self.path + ".tmp"
        with open(tmp, "w", encoding="utf-8") as fp:
            json.dump(out, fp, indent=2, ensure_ascii=False)
        os.replace(tmp, self.path)

    def add(self, cfg):
        with self.lock:
            name = cfg["name"]
            self.devices[name] = self._make_device(cfg)
            self.ctl_locks.setdefault(name, threading.RLock())
            self.runtime.setdefault(name, self._new_runtime())
            self.save()

    def remove(self, name):
        with self.lock:
            client = self.stream_clients.pop(name, None)
        if client is not None:
            client.close()
        with self.lock:
            self.devices.pop(name, None)
            self.runtime.pop(name, None)
            self.save()
        self._close_journal(name)

    def has_streams(self):
        with self.lock:
            return any(dev["proto"] == "stream" for dev in self.devices.values())

    def names(self):
        with self.lock:
            return list(self.devices)

    def has(self, name):
        with self.lock:
            return name in self.devices

    def device(self, name):
        """Return the non-secret configuration needed by API log handlers."""
        with self.lock:
            dev = self.devices.get(name)
            if dev is None:
                raise CtlError("unknown device")
            return {
                "name": dev["name"], "host": dev["host"],
                "event_host": dev.get("event_host", ""),
                "port": dev["port"], "proto": dev["proto"],
                "logs": dev["logs"],
            }

    def enable_collection(self, host, port, proto):
        with self.lock:
            self.routed_logs = True
            self.collector.update(
                enabled=True, host=host, port=port, proto=proto, error=None,
            )

    def enable_streaming(self):
        """Unified events use per-device journals even without port 9999."""
        with self.lock:
            self.routed_logs = True
            self.collector["streaming"] = True

    def set_stream_sink(self, sink):
        with self.lock:
            self.stream_sink = sink

    def _stream_event(self, name, raw, evt):
        self.enable_streaming()
        with self.lock:
            sink = self.stream_sink
        if sink is not None:
            # The explicit registry identity replaces legacy source-IP routing.
            sink(raw, "stream", {"device": name})

    def _stream_client(self, name, dev):
        client = self.stream_clients.get(name)
        if client is None:
            client = UnifiedClient(
                dev["host"], dev["port"], dev["psk"],
                lambda raw, evt: self._stream_event(name, raw, evt),
            )
            self.stream_clients[name] = client
        return client

    def collector_failed(self, message):
        with self.lock:
            self.collector["error"] = str(message)

    @staticmethod
    def _peer_ip(peer):
        return peer[0] if isinstance(peer, (tuple, list)) and peer else ""

    def _route_event(self, _evt, peer):
        """Resolve by authenticated transport peer, never event-controlled IP."""
        peer_ip = self._peer_ip(peer)
        devices = list(self.devices.values())
        matches = [
            dev for dev in devices
            if peer_ip and peer_ip in (dev.get("event_host"), dev["host"])
        ]
        if not matches and len(devices) == 1:
            matches = devices
        return matches[0] if len(matches) == 1 else None

    def ingest(self, raw, evt, transport, peer):
        """Collector callback which also writes the attributed device journal."""
        with self.lock:
            if not self.routed_logs:
                return
            if transport == "stream":
                # Only UnifiedClient supplies this context, after the signed
                # subscription succeeds. Never infer identity from evt["sip"].
                device_name = peer.get("device") if isinstance(peer, dict) else None
                dev = self.devices.get(device_name)
            else:
                dev = self._route_event(evt, peer)
            if dev is None:
                self.collector["unmatched"] += 1
                return
            self.collector["routed"] += 1
            name = dev["name"]
            base = dev["logs"]
        safe_name = re.sub(r"[^\w.-]", "_", name)
        directory = os.path.join(base, "devices", safe_name)
        day = datetime.now().strftime("%Y%m%d")
        with self.journal_lock:
            current = self.journals.get(name)
            if current is None or current[0] != day:
                if current:
                    current[1].close()
                os.makedirs(directory, exist_ok=True)
                path = os.path.join(directory, f"micropot-{day}.jsonl")
                current = (day, open(path, "a", encoding="utf-8"))
                self.journals[name] = current
            current[1].write(raw + "\n")
            current[1].flush()

    def _close_journal(self, name):
        with self.journal_lock:
            current = self.journals.pop(name, None)
            if current:
                current[1].close()

    def close(self):
        with self.lock:
            clients = list(self.stream_clients.values())
            self.stream_clients.clear()
        for client in clients:
            client.close()
        with self.journal_lock:
            for _, fp in self.journals.values():
                fp.close()
            self.journals.clear()

    def journal_dir(self, dev):
        safe_name = re.sub(r"[^\w.-]", "_", dev["name"])
        return os.path.join(dev["logs"], "devices", safe_name)

    def ctl(self, name, cmd, key=None, value=None, timeout=3.0):
        # A device sees ordered requests even when its poller, a paged read and
        # a user command are executing on different worker threads. Other
        # devices use different locks and therefore cannot block this one.
        with self.lock:
            dev = self.devices.get(name)
            if dev is None:
                raise CtlError("unknown device")
            dev = dict(dev)
            ctl_lock = self.ctl_locks[name]
            stream_client = (
                self._stream_client(name, dev) if dev["proto"] == "stream" else None
            )
        if dev["psk_missing"]:
            raise CtlError("PSK 来自环境变量但未设置（${...}）")
        readonly = cmd in {
            "status", "log.stats", "schema", "personas", "services",
            "instances", "tasks", "list", "get", "ping",
        }
        with ctl_lock:
            for attempt in range(2 if readonly else 1):
                try:
                    if stream_client is not None:
                        return stream_client.call(
                            cmd, key, value, timeout=timeout,
                        )
                    return call(
                        dev["host"], dev["port"], dev["psk"], cmd, key, value,
                        tcp=(dev["proto"] == "tcp"), timeout=timeout,
                    )
                except CtlError as exc:
                    transient = str(exc).startswith(
                        ("no reply", "bad reply", "stale ts"),
                    )
                    if attempt or not readonly or not transient:
                        raise

    def alert(self, level, device, msg):
        with self.lock:
            self._alert_id += 1
            self.alerts.append({
                "id": self._alert_id, "ts": time.time(), "level": level,
                "device": device, "msg": msg,
            })
            del self.alerts[:-20]

    def poll_succeeded(self, name, status, stats):
        with self.lock:
            rt = self.runtime.get(name)
            if rt is None:
                return
            was_online = rt["online"]
            had_seen = rt["last_seen"] is not None
            had_stats = rt["logstats"] is not None
            previous = (rt["logstats"] or {}).get("dropped", 0)
            rt.update(
                online=True, status=status, logstats=stats, last_error=None,
                last_seen=time.time(), fails=0,
            )
            if not was_online and had_seen:
                self.alert("ok", name, "设备上线")
            if had_stats and stats and stats.get("dropped", 0) > previous:
                self.alert(
                    "danger", name,
                    f"日志丢包增加：{previous} → {stats['dropped']}",
                )

    def poll_failed(self, name, error):
        with self.lock:
            rt = self.runtime.get(name)
            if rt is None:
                return
            fails = rt.get("fails", 0) + 1
            rt["fails"] = fails
            rt["last_error"] = str(error)
            if fails >= 2:
                if rt["online"]:
                    self.alert("warn", name, "设备离线")
                rt["online"] = False

    def state(self):
        """Return a JSON-safe cache snapshot without any PSK or PSK reference."""
        with self.lock:
            devices = []
            for name, dev in self.devices.items():
                rt = self.runtime[name]
                devices.append({
                    "name": name, "host": dev["host"],
                    "event_host": dev.get("event_host", ""),
                    "port": dev["port"], "proto": dev["proto"],
                    "logs": dev["logs"], "online": rt["online"],
                    "status": rt["status"], "logstats": rt["logstats"],
                    "last_error": rt["last_error"],
                    "last_seen": rt["last_seen"],
                })
            return {
                "devices": devices, "alerts": list(self.alerts),
                "collector": dict(self.collector), "now": time.time(),
            }
