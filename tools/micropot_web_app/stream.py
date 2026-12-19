"""Authenticated, long-lived management and event multiplexing."""
from __future__ import annotations

import json
import logging
import queue
import socket
import threading

from micropot_proto import CtlError, build_line

_LOG = logging.getLogger(__name__)
_MAX_FRAME = 64 * 1024


def _request_id(payload: bytes) -> int:
    try:
        first = payload.split(b" ", 1)[0]
        if not first.startswith(b"id="):
            raise ValueError
        return int(first[3:])
    except (ValueError, IndexError):
        raise CtlError("cannot encode request id") from None


def _parse_frame(raw: bytes):
    try:
        obj = json.loads(raw)
    except (json.JSONDecodeError, UnicodeDecodeError):
        text = raw.decode(errors="replace")[:200]
        raise CtlError("bad reply: " + text) from None
    if not isinstance(obj, dict):
        raise CtlError("bad reply: expected a JSON object")
    return obj


class UnifiedClient:
    """One device connection with a reader thread and serialized requests.

    A signed ``stream`` command authenticates and activates the connection.
    Responses carry ``id``; asynchronous event frames carry ``evt``. Device
    attribution therefore comes from this authenticated registry connection,
    not from an event-controlled address or a separate source-IP mapping.
    """

    def __init__(self, host, port, psk, on_event):
        self.host = host
        self.port = port
        self.psk = psk
        self.on_event = on_event
        self._request_lock = threading.Lock()
        self._lock = threading.Lock()
        self._pending = {}
        self._socket = None
        self._reader = None
        self._closed = False

    def _event(self, raw, obj):
        if not isinstance(obj.get("evt"), str):
            raise CtlError("bad event frame")
        try:
            self.on_event(raw + b"\n", obj)
        except Exception:
            # A journal error must not strand management requests sharing the
            # connection. The exception remains visible in the service log.
            _LOG.exception("cannot journal event from %s", self.host)

    def _connect(self, timeout):
        if self._closed:
            raise CtlError("unified client is closed")
        try:
            sock = socket.create_connection((self.host, self.port), timeout=timeout)
            sock.settimeout(timeout)
            payload = build_line(self.psk, "stream")
            request_id = _request_id(payload)
            sock.sendall(payload)
            buffered = bytearray()
            early_events = []
            while True:
                chunk = sock.recv(4096)
                if not chunk:
                    raise CtlError("no reply (connection closed)")
                buffered.extend(chunk)
                if len(buffered) > _MAX_FRAME and b"\n" not in buffered:
                    raise CtlError("bad reply: frame too large")
                while b"\n" in buffered:
                    raw, _, rest = buffered.partition(b"\n")
                    buffered = bytearray(rest)
                    obj = _parse_frame(raw)
                    if "evt" in obj:
                        # Do not journal anything until the signed subscription
                        # has been accepted, even if a peer sends an event first.
                        early_events.append((raw, obj))
                        continue
                    if obj.get("id") != request_id:
                        raise CtlError("bad reply: mismatched request id")
                    if not obj.get("ok"):
                        err = str(obj.get("err", "unknown error"))
                        if err == "unknown cmd":
                            err = "firmware has no unified stream; flash new firmware or use udp/tcp"
                        raise CtlError(err)
                    sock.settimeout(1.0)
                    with self._lock:
                        if self._closed:
                            raise CtlError("unified client is closed")
                        self._socket = sock
                        reader = threading.Thread(
                            target=self._reader_loop,
                            args=(sock, bytes(buffered)),
                            name=f"micropot-stream-{self.host}",
                            daemon=True,
                        )
                        self._reader = reader
                    reader.start()
                    for raw, obj in early_events:
                        self._event(raw, obj)
                    return sock
        except CtlError:
            try:
                sock.close()
            except (OSError, UnboundLocalError):
                pass
            raise
        except (socket.timeout, TimeoutError):
            try:
                sock.close()
            except (OSError, UnboundLocalError):
                pass
            raise CtlError("no reply (timeout)") from None
        except OSError as exc:
            try:
                sock.close()
            except (OSError, UnboundLocalError):
                pass
            raise CtlError(str(exc)) from None

    def _drop(self, sock, error):
        with self._lock:
            if self._socket is not sock:
                return
            self._socket = None
            pending = list(self._pending.values())
            self._pending.clear()
        try:
            sock.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass
        try:
            sock.close()
        except OSError:
            pass
        failure = error if isinstance(error, CtlError) else CtlError(str(error))
        for waiter in pending:
            waiter.put(failure)

    def _reader_loop(self, sock, initial=b""):
        buffered = bytearray(initial)
        error = CtlError("connection closed")
        try:
            while True:
                while b"\n" in buffered:
                    raw, _, rest = buffered.partition(b"\n")
                    buffered = bytearray(rest)
                    if not raw:
                        continue
                    obj = _parse_frame(raw)
                    if "evt" in obj:
                        self._event(raw, obj)
                        continue
                    with self._lock:
                        waiter = self._pending.pop(obj.get("id"), None)
                    if waiter is not None:
                        waiter.put(obj)
                if len(buffered) > _MAX_FRAME:
                    raise CtlError("bad reply: frame too large")
                try:
                    chunk = sock.recv(4096)
                except socket.timeout:
                    continue
                if not chunk:
                    break
                buffered.extend(chunk)
        except (CtlError, OSError) as exc:
            error = exc if isinstance(exc, CtlError) else CtlError(str(exc))
        finally:
            self._drop(sock, error)

    def call(self, cmd, key=None, value=None, timeout=3.0):
        # Firmware timestamps are ordered per device and each request has one
        # waiter, so do not allow concurrent writes even if a caller bypasses
        # DeviceStore's per-device command lock.
        with self._request_lock:
            with self._lock:
                sock = self._socket
            if sock is None:
                sock = self._connect(timeout)
            payload = build_line(self.psk, cmd, key, value)
            request_id = _request_id(payload)
            waiter = queue.Queue(maxsize=1)
            with self._lock:
                if self._socket is not sock:
                    raise CtlError("connection closed")
                self._pending[request_id] = waiter
            try:
                sock.sendall(payload)
            except OSError as exc:
                with self._lock:
                    self._pending.pop(request_id, None)
                self._drop(sock, CtlError(str(exc)))
                raise CtlError(str(exc)) from None
            try:
                reply = waiter.get(timeout=timeout)
            except queue.Empty:
                with self._lock:
                    self._pending.pop(request_id, None)
                self._drop(sock, CtlError("no reply (timeout)"))
                raise CtlError("no reply (timeout)") from None
            if isinstance(reply, CtlError):
                raise reply
            if reply.get("ok"):
                return reply.get("result")
            raise CtlError(str(reply.get("err", "unknown error")))

    def close(self):
        with self._lock:
            self._closed = True
            sock = self._socket
            reader = self._reader
        if sock is not None:
            self._drop(sock, CtlError("client closed"))
        if reader is not None and reader is not threading.current_thread():
            reader.join(timeout=1.0)
