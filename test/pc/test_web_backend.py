"""Offline FastAPI backend regression tests; no hardware or network is used."""
from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))

from fastapi.testclient import TestClient  # noqa: E402
from micropot_proto import CtlError  # noqa: E402
from micropot_web_app.app import create_app  # noqa: E402
from micropot_web_app.poller import poll_once  # noqa: E402
from micropot_web_app.store import DeviceStore  # noqa: E402


class WebAPITests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self.logs = self.root / "logs"
        self.logs.mkdir()
        self.store = DeviceStore(str(self.root / "devices.json"), str(self.logs))
        self.store.add({
            "name": "node", "host": "198.51.100.10", "psk": "registry-secret",
        })
        self.calls = []

        def fake_call(host, port, psk, cmd, key=None, value=None,
                      tcp=False, timeout=5.0):
            self.calls.append((cmd, key, value))
            if cmd == "status":
                return {"version": "test", "log_dropped": 2, "log_queued": 1}
            if cmd == "log.stats":
                return {"dropped": 2, "queued": 1}
            if cmd in {"schema", "personas", "services", "instances"}:
                return {"items": [], "next": 0}
            if cmd == "tasks":
                if value == "0":
                    return {"items": [{"name": "IDLE"}], "next": 2}
                if value == "2":
                    return {"items": [{"name": "mp_ctl"}], "next": 0}
            return {"accepted": True}

        self.call_patcher = patch("micropot_web_app.store.call", side_effect=fake_call)
        self.call_patcher.start()
        self.app = create_app(self.store, token="web-secret", background=False)
        self.auth = {"X-Token": "web-secret"}

    def tearDown(self):
        self.call_patcher.stop()
        self.store.close()
        self.tmp.cleanup()

    def test_auth_is_constant_time_dependency_on_api_and_exports(self):
        with TestClient(self.app) as client:
            for path in ("/api/state", "/api/dev/node/export", "/api/openapi.json"):
                with self.subTest(path=path):
                    missing = client.get(path)
                    wrong = client.get(path, headers={"X-Token": "wrong"})
                    self.assertEqual(missing.status_code, 401)
                    self.assertEqual(wrong.status_code, 401)
                    self.assertEqual(missing.json(), {"ok": False, "err": "unauthorized"})
            state = client.get("/api/state", headers=self.auth)
            self.assertEqual(state.status_code, 200)
            # Browser download compatibility remains optional; normal API
            # clients use the X-Token header rather than putting it in URLs.
            self.assertEqual(client.get("/api/state?token=web-secret").status_code, 200)

    def test_state_is_cached_and_never_contains_registry_secrets(self):
        with TestClient(self.app) as client:
            response = client.get("/api/state", headers=self.auth)
            body = response.text
            self.assertEqual(response.status_code, 200)
            self.assertTrue(response.json()["ok"])
            self.assertEqual(self.calls, [])
            self.assertNotIn("registry-secret", body)
            self.assertNotIn("psk", body)
            status = client.get("/api/dev/node/status", headers=self.auth)
            self.assertEqual(status.json()["logstats"], {"dropped": 2, "queued": 1})
            self.assertEqual([call[0] for call in self.calls], ["status"])

    def test_poll_interval_is_configurable_and_validated(self):
        with TestClient(self.app) as client:
            state = client.get("/api/state", headers=self.auth).json()
            self.assertEqual(state["poll_interval"], 2)
            changed = client.post(
                "/api/settings/poll", headers=self.auth, json={"poll_interval": 1},
            )
            self.assertEqual(changed.status_code, 200)
            self.assertEqual(changed.json()["poll_interval"], 1)
            state = client.get("/api/state", headers=self.auth).json()
            self.assertEqual(state["poll_interval"], 1)
            for value in (0, 1.5, True, "1"):
                with self.subTest(value=value):
                    response = client.post(
                        "/api/settings/poll", headers=self.auth,
                        json={"poll_interval": value},
                    )
                    self.assertEqual(response.status_code, 400)
            self.assertEqual(
                client.post("/api/settings/poll", json={"poll_interval": 1}).status_code,
                401,
            )

    def test_security_headers_and_json_api_404(self):
        with TestClient(self.app) as client:
            response = client.get("/api/state", headers=self.auth)
            self.assertEqual(response.headers["X-Content-Type-Options"], "nosniff")
            self.assertEqual(response.headers["X-Frame-Options"], "DENY")
            self.assertEqual(response.headers["Referrer-Policy"], "no-referrer")
            self.assertIn("frame-ancestors 'none'", response.headers["Content-Security-Policy"])
            self.assertEqual(response.headers["Cache-Control"], "no-store")
            missing = client.get("/api/does-not-exist", headers=self.auth)
            self.assertEqual(missing.status_code, 404)
            self.assertEqual(missing.json(), {"ok": False, "err": "not found"})
            self.assertTrue(missing.headers["Content-Type"].startswith("application/json"))

    def test_invalid_input_content_type_origin_and_body_limit(self):
        with TestClient(self.app) as client:
            bad_name = client.post(
                "/api/devices", headers=self.auth,
                json={"name": "../bad", "host": "192.0.2.1"},
            )
            self.assertEqual(bad_name.status_code, 400)
            self.assertEqual(bad_name.json()["err"], "bad device name")
            bad_ip = client.post(
                "/api/devices", headers=self.auth,
                json={"name": "two", "host": "192.0.2.1", "event_host": "bad"},
            )
            self.assertEqual(bad_ip.status_code, 400)
            bad_cmd = client.post(
                "/api/dev/node/cmd", headers=self.auth, json={"cmd": "shell"},
            )
            self.assertEqual(bad_cmd.status_code, 400)
            self.assertEqual(bad_cmd.json()["err"], "unsupported cmd")
            wrong_type = client.post(
                "/api/dev/node/cmd", headers=self.auth, content="{}",
            )
            self.assertEqual(wrong_type.status_code, 415)
            malformed = client.post(
                "/api/dev/node/cmd",
                headers={**self.auth, "Content-Type": "application/json"},
                content="{",
            )
            self.assertEqual(malformed.status_code, 400)
            cross_origin = client.post(
                "/api/dev/node/cmd", headers={**self.auth, "Origin": "https://evil.example"},
                json={"cmd": "log.test"},
            )
            self.assertEqual(cross_origin.status_code, 403)
            too_large = client.post(
                "/api/dev/node/cmd",
                headers={**self.auth, "Content-Type": "application/json"},
                content=b" " * 65537,
            )
            self.assertEqual(too_large.status_code, 413)
            self.assertEqual(too_large.json()["err"], "body too large")

    def test_stream_device_needs_no_legacy_event_host(self):
        with TestClient(self.app) as client:
            response = client.post(
                "/api/devices", headers=self.auth,
                json={
                    "name": "unified", "host": "192.0.2.20",
                    "proto": "stream", "psk": "device-secret",
                },
            )
            self.assertEqual(response.status_code, 200)
            state = client.get("/api/state", headers=self.auth).json()
            added = next(dev for dev in state["devices"] if dev["name"] == "unified")
            self.assertEqual(added["proto"], "stream")
            self.assertEqual(added["event_host"], "")
            bad = client.post(
                "/api/devices", headers=self.auth,
                json={"name": "bad-proto", "host": "192.0.2.1", "proto": "tls"},
            )
            self.assertEqual(bad.status_code, 400)

    def test_command_whitelist_and_same_origin_request(self):
        with TestClient(self.app) as client:
            response = client.post(
                "/api/dev/node/cmd",
                headers={**self.auth, "Origin": "http://testserver"},
                json={"cmd": "set", "key": "log.port", "value": "9999"},
            )
            self.assertEqual(response.status_code, 200)
            self.assertEqual(response.json(), {"ok": True, "result": {"accepted": True}})
            self.assertEqual(self.calls[-1], ("set", "log.port", "9999"))

    def test_tasks_collects_pages_and_detects_loops(self):
        with TestClient(self.app) as client:
            response = client.get("/api/dev/node/tasks", headers=self.auth)
            self.assertEqual(response.status_code, 200)
            self.assertEqual(
                response.json(),
                {"ok": True, "tasks": [{"name": "IDLE"}, {"name": "mp_ctl"}]},
            )
            task_calls = [call for call in self.calls if call[0] == "tasks"]
            self.assertEqual([call[2] for call in task_calls], ["0", "2"])

        with patch("micropot_web_app.store.call", return_value={"items": [], "next": 1}):
            with TestClient(self.app) as client:
                loop = client.get("/api/dev/node/tasks", headers=self.auth)
                self.assertEqual(loop.status_code, 400)
                self.assertIn("pagination loop", loop.json()["err"])

    def test_slots_and_cfg_keep_response_shapes(self):
        with TestClient(self.app) as client:
            slots = client.get("/api/dev/node/slots", headers=self.auth).json()
            self.assertEqual(
                slots,
                {"ok": True, "cfg": {}, "personas": [], "services": [], "instances": []},
            )
            cfg = client.get("/api/dev/node/cfg", headers=self.auth).json()
            self.assertEqual(cfg, {"ok": True, "cfg": {}})

    def _write_log(self, data):
        self.logs.mkdir(exist_ok=True)
        path = self.logs / "micropot-20261218.jsonl"
        path.write_bytes(data)
        return path

    def test_log_read_limit_does_not_consume_partial_line(self):
        first = json.dumps({"seq": 1}, separators=(",", ":")).encode() + b"\n"
        second = json.dumps({"seq": 2}, separators=(",", ":")).encode() + b"\n"
        self._write_log(first + second)
        with TestClient(self.app) as client:
            response = client.get(
                f"/api/dev/node/logs?file=micropot-20261218.jsonl&after=0&limit={len(first) + 5}",
                headers=self.auth,
            ).json()
            self.assertEqual([event["seq"] for event in response["events"]], [1])
            self.assertEqual(response["offset"], len(first))
            resumed = client.get(
                f"/api/dev/node/logs?file=micropot-20261218.jsonl&after={response['offset']}",
                headers=self.auth,
            ).json()
            self.assertEqual([event["seq"] for event in resumed["events"]], [2])
            self.assertEqual(resumed["offset"], len(first + second))
            self.assertTrue(resumed["eof"])

    def test_incomplete_trailing_utf8_json_is_reread_after_append(self):
        first = b'{"seq":1}\n'
        complete_second = '{"seq":2,"data":"雪"}\n'.encode("utf-8")
        split = complete_second.index("雪".encode("utf-8")) + 1
        path = self._write_log(first + complete_second[:split])
        with TestClient(self.app) as client:
            initial = client.get(
                "/api/dev/node/logs?file=micropot-20261218.jsonl&after=0",
                headers=self.auth,
            ).json()
            self.assertEqual(initial["events"], [{"seq": 1}])
            self.assertEqual(initial["offset"], len(first))
            self.assertFalse(initial["eof"])
            with path.open("ab") as fp:
                fp.write(complete_second[split:])
            resumed = client.get(
                f"/api/dev/node/logs?file=micropot-20261218.jsonl&after={initial['offset']}",
                headers=self.auth,
            ).json()
            self.assertEqual(resumed["events"], [{"seq": 2, "data": "雪"}])
            self.assertEqual(resumed["offset"], len(first + complete_second))
            self.assertTrue(resumed["eof"])

    def test_log_traversal_and_pagination_validation(self):
        self._write_log(b'{"seq":1}\n')
        with TestClient(self.app) as client:
            traversal = client.get(
                "/api/dev/node/logs?file=..%2Fdevices.json", headers=self.auth,
            )
            self.assertEqual(traversal.status_code, 400)
            negative = client.get(
                "/api/dev/node/logs?file=micropot-20261218.jsonl&after=-1",
                headers=self.auth,
            )
            self.assertEqual(negative.status_code, 400)
            unlimited = client.get(
                "/api/dev/node/logs?file=micropot-20261218.jsonl&limit=-1",
                headers=self.auth,
            )
            self.assertEqual(unlimited.status_code, 400)

    def test_jsonl_and_csv_exports_and_perf_history(self):
        events = [
            {"boot": 1, "ts": 1000, "seq": 1, "proto": "system", "evt": "perf",
             "data": {"heap_free": 100}},
            {"boot": 1, "ts": 2000, "seq": 2, "proto": "system", "evt": "perf",
             "data": {"heap_free": 90}},
        ]
        self._write_log(b"".join(
            json.dumps(event, separators=(",", ":")).encode() + b"\n" for event in events
        ))
        with TestClient(self.app) as client:
            perf = client.get("/api/dev/node/perf", headers=self.auth).json()
            self.assertEqual(perf["perf"]["data"]["heap_free"], 90)
            self.assertEqual(len(perf["history"]), 2)
            jsonl = client.get(
                "/api/dev/node/export?file=micropot-20261218.jsonl&fmt=jsonl",
                headers=self.auth,
            )
            self.assertEqual(jsonl.status_code, 200)
            self.assertEqual(len(jsonl.content.splitlines()), 2)
            self.assertIn("attachment", jsonl.headers["Content-Disposition"])
            csv_response = client.get(
                "/api/dev/node/export?file=micropot-20261218.jsonl&fmt=csv",
                headers=self.auth,
            )
            self.assertEqual(csv_response.status_code, 200)
            lines = csv_response.text.splitlines()
            self.assertTrue(lines[0].startswith("ts,boot,seq"))
            self.assertIn('"{""heap_free"":100}"', lines[1])

    def test_spa_fallback_is_optional_and_does_not_capture_api(self):
        static = self.root / "dist"
        static.mkdir()
        (static / "index.html").write_text("<main>built app</main>", encoding="utf-8")
        app = create_app(
            self.store, token="web-secret", static_dir=static, background=False,
        )
        with TestClient(app) as client:
            self.assertEqual(client.get("/devices/node").text, "<main>built app</main>")
            missing = client.get("/api/missing", headers=self.auth)
            self.assertEqual(missing.status_code, 404)
            self.assertTrue(missing.headers["Content-Type"].startswith("application/json"))


class PollSemanticsTests(unittest.TestCase):
    def test_two_failures_before_offline_and_recovery_alert(self):
        with tempfile.TemporaryDirectory() as tmp:
            store = DeviceStore(str(Path(tmp) / "devices.json"), str(Path(tmp) / "logs"))
            store.add({"name": "node", "host": "192.0.2.1", "psk": "test"})
            try:
                with patch("micropot_web_app.store.call", return_value={
                    "log_dropped": 0, "log_queued": 0,
                }):
                    poll_once(store, "node")
                self.assertTrue(store.runtime["node"]["online"])
                with patch("micropot_web_app.store.call", side_effect=CtlError("no reply")):
                    poll_once(store, "node")
                    self.assertTrue(store.runtime["node"]["online"])
                    poll_once(store, "node")
                self.assertFalse(store.runtime["node"]["online"])
                self.assertEqual(store.state()["alerts"][-1]["msg"], "设备离线")
                with patch("micropot_web_app.store.call", return_value={
                    "log_dropped": 0, "log_queued": 0,
                }):
                    poll_once(store, "node")
                self.assertEqual(store.state()["alerts"][-1]["msg"], "设备上线")
            finally:
                store.close()


if __name__ == "__main__":
    unittest.main()
