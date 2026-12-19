"""Loopback regression tests for the authenticated unified TCP channel."""
from __future__ import annotations

import hashlib
import hmac
import json
import socket
import sys
import threading
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))

from micropot_proto import CtlError  # noqa: E402
from micropot_web_app.stream import UnifiedClient  # noqa: E402

PSK = "stream-test-secret"


def reply(line, result):
    request = json.loads(json.dumps({"id": int(line.split(b" ", 1)[0][3:])}))
    request.update(ok=True, result=result)
    return json.dumps(request, separators=(",", ":")).encode() + b"\n"


class ScriptedDevice:
    """Small real TCP peer which verifies every request HMAC."""

    def __init__(self):
        self.listener = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.listener.bind(("127.0.0.1", 0))
        self.listener.listen(2)
        self.listener.settimeout(3)
        self.port = self.listener.getsockname()[1]
        self.requests = []
        self.connections = 0
        self.errors = []
        self.thread = threading.Thread(target=self._run, daemon=True)

    def __enter__(self):
        self.thread.start()
        return self

    def __exit__(self, *_):
        self.listener.close()
        self.thread.join(timeout=1)
        if self.errors:
            raise self.errors[0]

    def _readline(self, conn, buffered):
        while b"\n" not in buffered:
            chunk = conn.recv(4096)
            if not chunk:
                raise EOFError("client closed")
            buffered.extend(chunk)
        line, _, rest = buffered.partition(b"\n")
        return bytes(line), bytearray(rest)

    def _verify(self, line):
        message, separator, supplied = line.rpartition(b" mac=")
        if not separator:
            raise AssertionError("missing request MAC")
        expected = hmac.new(PSK.encode(), message, hashlib.sha256).hexdigest()
        if not hmac.compare_digest(supplied.decode(), expected):
            raise AssertionError("bad request MAC")
        self.requests.append(line)
        return next(
            part[4:].decode() for part in message.split(b" ") if part.startswith(b"cmd=")
        )

    def _run(self):
        try:
            # First connection: split a UTF-8 event and put it before the
            # subscription response, then coalesce an event and status reply.
            conn, _ = self.listener.accept()
            self.connections += 1
            conn.settimeout(3)
            buffered = bytearray()
            with conn:
                line, buffered = self._readline(conn, buffered)
                if self._verify(line) != "stream":
                    raise AssertionError("first command was not stream")
                event = json.dumps({
                    "v": 1, "evt": "net.up", "proto": "system",
                    "data": {"text": "雪"},
                }, ensure_ascii=False, separators=(",", ":")).encode() + b"\n"
                cut = event.index("雪".encode()) + 1
                conn.sendall(event[:cut])
                conn.sendall(event[cut:] + reply(line, "ready"))

                line, buffered = self._readline(conn, buffered)
                if self._verify(line) != "status":
                    raise AssertionError("expected status")
                second = b'{"v":1,"evt":"log.test","proto":"system","data":{}}\n'
                packet = second + reply(line, {"version": "test"})
                conn.sendall(packet[:11])
                conn.sendall(packet[11:])
                line, buffered = self._readline(conn, buffered)
                if self._verify(line) != "log.stats":
                    raise AssertionError("expected a second command on the stream")
                conn.sendall(reply(line, {"dropped": 0, "queued": 0}))
                # The next call must establish a fresh authenticated stream.
            conn, _ = self.listener.accept()
            self.connections += 1
            conn.settimeout(3)
            buffered = bytearray()
            with conn:
                line, buffered = self._readline(conn, buffered)
                if self._verify(line) != "stream":
                    raise AssertionError("reconnect did not subscribe")
                conn.sendall(reply(line, "ready"))
                line, buffered = self._readline(conn, buffered)
                if self._verify(line) != "ping":
                    raise AssertionError("expected ping after reconnect")
                conn.sendall(reply(line, "pong"))
        except (OSError, EOFError) as exc:
            # Listener close during test teardown is harmless; protocol and
            # connection failures while the script is active are not.
            if self.thread.is_alive() and not isinstance(exc, EOFError):
                self.errors.append(exc)
        except Exception as exc:
            self.errors.append(exc)


class UnifiedStreamTests(unittest.TestCase):
    def test_rejected_subscription_never_journals_early_event(self):
        listener = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        listener.bind(("127.0.0.1", 0))
        listener.listen(1)
        listener.settimeout(2)

        def reject():
            conn, _ = listener.accept()
            with conn:
                data = bytearray()
                while b"\n" not in data:
                    data.extend(conn.recv(4096))
                line = bytes(data).split(b"\n", 1)[0]
                request_id = int(line.split(b" ", 1)[0][3:])
                event = b'{"evt":"net.up","proto":"system"}\n'
                denial = json.dumps({
                    "id": request_id, "ok": False, "err": "auth",
                }, separators=(",", ":")).encode() + b"\n"
                conn.sendall(event + denial)

        thread = threading.Thread(target=reject, daemon=True)
        thread.start()
        events = []
        client = UnifiedClient(
            "127.0.0.1", listener.getsockname()[1], "wrong",
            lambda raw, evt: events.append((raw, evt)),
        )
        try:
            with self.assertRaisesRegex(CtlError, "auth"):
                client.call("status", timeout=1)
            self.assertEqual(events, [])
        finally:
            client.close()
            listener.close()
            thread.join(timeout=1)

    def test_auth_framing_event_dispatch_and_reconnect(self):
        events = []
        with ScriptedDevice() as device:
            client = UnifiedClient(
                "127.0.0.1", device.port, PSK,
                lambda raw, evt: events.append((raw, evt)),
            )
            try:
                self.assertEqual(client.call("status", timeout=1), {"version": "test"})
                self.assertEqual(
                    client.call("log.stats", timeout=1), {"dropped": 0, "queued": 0},
                )
                self.assertEqual(device.connections, 1)
                # A close can race the next send; the store's normal readonly
                # retry policy performs the same bounded second attempt.
                for attempt in range(2):
                    try:
                        result = client.call("ping", timeout=1)
                        break
                    except CtlError:
                        if attempt:
                            raise
                self.assertEqual(result, "pong")
                self.assertEqual([evt["evt"] for _, evt in events], ["net.up", "log.test"])
                self.assertEqual(events[0][1]["data"]["text"], "雪")
                self.assertTrue(all(raw.endswith(b"\n") for raw, _ in events))
                self.assertEqual(device.connections, 2)
                commands = [
                    next(part[4:] for part in line.split(b" ") if part.startswith(b"cmd="))
                    for line in device.requests
                ]
                self.assertEqual(
                    commands, [b"stream", b"status", b"log.stats", b"stream", b"ping"],
                )
            finally:
                client.close()


if __name__ == "__main__":
    unittest.main()
