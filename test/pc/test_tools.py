"""Standard-library regression tests for the integrated PC operations tools."""
from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))

import log_collector  # noqa: E402
import micropot_web  # noqa: E402


def perf_event(seq, heap, source="192.0.2.100"):
    return {
        "v": 1, "ts": seq * 1000, "boot": 1, "seq": seq,
        "proto": "system", "evt": "perf", "sip": "0.0.0.0",
        "dip": source, "data": {"heap_free": heap, "heap_largest": heap - 8,
                                 "psram_free": 8192, "psram_min": 4096,
                                 "sessions": seq, "sessions_accepted": seq + 5,
                                 "log_dropped": 0, "cpu_pct_x10": 125,
                                 "syn_dropped": seq - 1, "retransmits": 2,
                                 "s419_rx_bytes": seq * 1500},
    }


class DeviceJournalTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self.store = micropot_web.DeviceStore(
            str(self.root / "devices.json"), str(self.root / "logs"))
        self.store.enable_collection("0.0.0.0", 9999, "both")
        micropot_web.STORE = self.store

    def tearDown(self):
        self.store.close()
        micropot_web.STORE = None
        self.tmp.cleanup()

    def add(self, name, event_host):
        self.store.add({"name": name, "host": "198.51.100.10",
                        "event_host": event_host, "psk": "test"})

    def ingest(self, dev, evt, peer):
        raw = json.dumps(evt, separators=(",", ":"))
        self.store.ingest(raw, evt, "udp", (peer, 9999))
        return self.store.devices[dev]

    def test_single_device_fallback_and_history(self):
        self.add("one", "192.0.2.100")
        dev = self.ingest("one", perf_event(1, 100), "192.0.2.100")
        self.ingest("one", perf_event(2, 90), "192.0.2.100")
        history, fname = micropot_web.perf_history(dev)
        self.assertEqual([e["data"]["heap_free"] for e in history], [100, 90])
        self.assertEqual(history[-1]["data"]["cpu_pct_x10"], 125)
        self.assertEqual(history[-1]["data"]["syn_dropped"], 1)
        self.assertEqual(history[-1]["data"]["s419_rx_bytes"], 3000)
        self.assertTrue(fname.startswith("micropot-"))
        self.assertEqual(self.store.collector["routed"], 2)
        self.assertIn(str(Path("devices") / "one"),
                      micropot_web._logs_dir(dev))

    def test_multiple_devices_never_share_events(self):
        self.add("one", "192.0.2.100")
        self.add("two", "192.0.2.101")
        one = self.ingest("one", perf_event(1, 100), "192.0.2.100")
        two = self.ingest("two", perf_event(1, 200), "192.0.2.101")
        one_events = micropot_web.read_log(
            one, micropot_web.list_log_files(one)[-1], None, 65536)["events"]
        two_events = micropot_web.read_log(
            two, micropot_web.list_log_files(two)[-1], None, 65536)["events"]
        self.assertEqual(one_events[0]["data"]["heap_free"], 100)
        self.assertEqual(two_events[0]["data"]["heap_free"], 200)

    def test_ambiguous_event_is_not_guessed(self):
        self.add("one", "192.0.2.100")
        self.add("two", "192.0.2.101")
        evt = perf_event(1, 100, source="203.0.113.50")
        self.store.ingest(json.dumps(evt), evt, "udp", ("192.0.2.200", 9999))
        self.assertEqual(self.store.collector["unmatched"], 1)
        for dev in self.store.devices.values():
            self.assertEqual(micropot_web.list_log_files(dev), [])

    def test_stream_identity_does_not_depend_on_source_ip(self):
        self.store.add({"name": "one", "host": "192.0.2.20",
                        "proto": "stream", "psk": "one-secret"})
        self.store.add({"name": "two", "host": "192.0.2.20",
                        "proto": "stream", "psk": "two-secret"})
        self.store.enable_streaming()
        evt = perf_event(1, 321, source="203.0.113.99")
        self.store.ingest(
            json.dumps(evt), evt, "stream", {"device": "two"},
        )
        one = self.store.devices["one"]
        two = self.store.devices["two"]
        self.assertEqual(micropot_web.list_log_files(one), [])
        routed = micropot_web.read_log(
            two, micropot_web.list_log_files(two)[0], None, 65536,
        )["events"]
        self.assertEqual(routed[0]["data"]["heap_free"], 321)
        self.assertEqual(self.store.collector["unmatched"], 0)
        self.assertEqual(self.store.collector["routed"], 1)

    def test_event_host_is_persisted(self):
        self.add("one", "192.0.2.100")
        reloaded = micropot_web.DeviceStore(self.store.path, self.store.log_root)
        self.assertEqual(reloaded.devices["one"]["event_host"], "192.0.2.100")

    def test_environment_psk_reference_survives_registry_save(self):
        config = {"devices": [{"name": "env", "host": "198.51.100.10",
                               "psk": "${MICROPOT_TEST_PSK}"}]}
        Path(self.store.path).write_text(json.dumps(config), encoding="utf-8")
        with patch.dict("os.environ", {"MICROPOT_TEST_PSK": "expanded-secret"}):
            loaded = micropot_web.DeviceStore(self.store.path, self.store.log_root)
            self.assertEqual(loaded.devices["env"]["psk"], "expanded-secret")
            loaded.save()
        saved = json.loads(Path(self.store.path).read_text(encoding="utf-8"))
        self.assertEqual(saved["devices"][0]["psk"], "${MICROPOT_TEST_PSK}")


class CollectorReuseTests(unittest.TestCase):
    def test_unified_status_avoids_second_management_request(self):
        class FakeStore:
            def __init__(self):
                self.calls = 0

            def ctl(self, *args, **kwargs):
                self.calls += 1
                return {"dropped": 2, "queued": 1}

        fake = FakeStore()
        current = micropot_web.current_log_stats(
            fake, "node", {"log_dropped": 7, "log_queued": 3})
        self.assertEqual(current, {"dropped": 7, "queued": 3})
        self.assertEqual(fake.calls, 0)
        legacy = micropot_web.current_log_stats(fake, "node", {})
        self.assertEqual(legacy, {"dropped": 2, "queued": 1})
        self.assertEqual(fake.calls, 1)

    def test_collector_writes_combined_and_device_journal(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            store = micropot_web.DeviceStore(str(root / "devices.json"),
                                             str(root / "logs"))
            store.add({"name": "one", "host": "198.51.100.10",
                       "event_host": "192.0.2.100", "psk": "test"})
            store.enable_collection("0.0.0.0", 9999, "both")
            micropot_web.STORE = store
            collector = log_collector.Collector(str(root / "logs"), True,
                                                on_event=store.ingest)
            try:
                raw = json.dumps(perf_event(1, 123)).encode()
                collector.handle_line(raw, "udp", ("192.0.2.100", 12345))
                self.assertEqual(collector.total, 1)
                combined = Path(collector.path).read_text(encoding="utf-8")
                self.assertEqual(json.loads(combined)["data"]["heap_free"], 123)
                dev = store.devices["one"]
                routed = Path(micropot_web._logs_dir(dev),
                              micropot_web.list_log_files(dev)[0])
                self.assertEqual(json.loads(routed.read_text(encoding="utf-8"))
                                 ["data"]["heap_free"], 123)
            finally:
                collector.close()
                store.close()
                micropot_web.STORE = None

    def test_stream_writes_journals_without_legacy_listener(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            store = micropot_web.DeviceStore(str(root / "devices.json"),
                                             str(root / "logs"))
            store.add({"name": "one", "host": "192.0.2.20",
                       "proto": "stream", "psk": "test"})
            store.enable_streaming()
            collector = log_collector.Collector(str(root / "logs"), True,
                                                on_event=store.ingest)
            try:
                raw = json.dumps(perf_event(1, 456)).encode()
                collector.handle_line(raw, "stream", {"device": "one"})
                self.assertFalse(store.collector["enabled"])
                self.assertTrue(store.collector["streaming"])
                dev = store.devices["one"]
                routed = Path(micropot_web._logs_dir(dev),
                              micropot_web.list_log_files(dev)[0])
                self.assertEqual(json.loads(routed.read_text(encoding="utf-8"))
                                 ["data"]["heap_free"], 456)
                self.assertEqual(json.loads(Path(collector.path).read_text(encoding="utf-8"))
                                 ["data"]["heap_free"], 456)
            finally:
                collector.close()
                store.close()


if __name__ == "__main__":
    unittest.main()
