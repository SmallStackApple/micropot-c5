"""Bounded, traversal-safe JSONL journal reads and streaming exports."""
from __future__ import annotations

import csv
import io
import json
import os

from micropot_proto import CtlError

LOG_TAIL_BYTES = 256 * 1024
DEFAULT_LOG_LIMIT = 256 * 1024
MAX_LOG_LIMIT = 2 * 1024 * 1024
CSV_COLUMNS = [
    "ts", "boot", "seq", "sid", "evt", "proto", "persona", "sip", "sport",
    "dip", "dport", "data",
]


def logs_dir(store, dev):
    """Use attributed journals in routed mode, shared logs in external mode."""
    if store is not None and store.routed_logs:
        return store.journal_dir(dev)
    return dev["logs"]


def list_log_files(store, dev):
    try:
        names = [
            name for name in os.listdir(logs_dir(store, dev))
            if name.startswith("micropot-") and name.endswith(".jsonl")
        ]
    except OSError:
        return []
    return sorted(names)


def log_path(store, dev, fname):
    # Whitelisting against directory entries also rejects absolute paths, '..',
    # separators and symlink-like alternate spellings not created by collector.
    if fname not in list_log_files(store, dev):
        raise CtlError("unknown log file")
    return os.path.join(logs_dir(store, dev), fname)


def _empty_read(offset, size):
    return {"events": [], "offset": offset, "size": size, "eof": offset >= size}


def read_log(store, dev, fname, after=None, limit=DEFAULT_LOG_LIMIT):
    """Read complete newline-delimited events from a byte offset.

    A read may end in the middle of a UTF-8 character or JSON record. Only the
    prefix through the final newline is consumed. Consequently ``offset`` is
    always the first unread byte of the next incomplete/unread line, and a
    client can retry it after more data arrives or with a larger limit.
    """
    path = log_path(store, dev, fname)
    if not isinstance(limit, int) or isinstance(limit, bool):
        raise CtlError("limit must be an integer")
    if limit < 1 or limit > MAX_LOG_LIMIT:
        raise CtlError(f"limit must be between 1 and {MAX_LOG_LIMIT}")
    if after is not None and (not isinstance(after, int) or isinstance(after, bool)):
        raise CtlError("after must be a non-negative integer")
    if after is not None and after < 0:
        raise CtlError("after must be a non-negative integer")

    size = os.path.getsize(path)
    tail = after is None
    start = max(0, size - LOG_TAIL_BYTES) if tail else after
    if start > size:
        raise CtlError("after is beyond end of log file")
    with open(path, "rb") as fp:
        fp.seek(start)
        data = fp.read(limit)

    # A tail window can begin inside a record. Discard that one partial record,
    # but never discard a partial record at the end of the requested window.
    parse_start = start
    if tail and start > 0:
        newline = data.find(b"\n")
        if newline < 0:
            return _empty_read(start, size)
        parse_start = start + newline + 1
        data = data[newline + 1:]

    last_newline = data.rfind(b"\n")
    if last_newline < 0:
        return _empty_read(parse_start, size)
    complete = data[:last_newline + 1]
    offset = parse_start + len(complete)

    events = []
    for raw_line in complete.split(b"\n"):
        raw_line = raw_line.strip()
        if not raw_line:
            continue
        try:
            events.append(json.loads(raw_line.decode("utf-8", errors="replace")))
        except json.JSONDecodeError:
            # Malformed complete records are skipped just as they were by the
            # original reader. Incomplete records never reach this branch.
            continue
    return {
        "events": events, "offset": offset, "size": size,
        "eof": offset >= size,
    }


def perf_history(store, dev, max_scan=2 * 1024 * 1024, limit=120):
    """Return at most *limit* samples sorted by ``(boot, ts, seq)``."""
    files = list_log_files(store, dev)
    if not files:
        return [], None
    path = os.path.join(logs_dir(store, dev), files[-1])
    try:
        size = os.path.getsize(path)
        start = max(0, size - max_scan)
        with open(path, "rb") as fp:
            fp.seek(start)
            tail = fp.read(max_scan)
    except OSError:
        return [], files[-1]
    if start > 0:
        _, separator, tail = tail.partition(b"\n")
        if not separator:
            return [], files[-1]
    samples = {}
    for raw_line in tail.splitlines():
        if b'"perf"' not in raw_line:
            continue
        try:
            event = json.loads(raw_line.decode("utf-8", errors="replace"))
        except json.JSONDecodeError:
            continue
        if event.get("proto") != "system" or event.get("evt") != "perf":
            continue
        key = (
            event.get("boot") or 0, event.get("ts") or 0,
            event.get("seq") or 0,
        )
        samples[key] = event
    ordered = [samples[key] for key in sorted(samples)]
    return ordered[-limit:] if limit > 0 else [], files[-1]


def latest_perf(store, dev, max_scan=2 * 1024 * 1024):
    history, fname = perf_history(store, dev, max_scan=max_scan, limit=1)
    return (history[-1] if history else None), fname


def iter_csv(store, dev, fname):
    """Yield UTF-8 CSV rows incrementally; the data column holds compact JSON."""
    path = log_path(store, dev, fname)

    def render(row):
        buf = io.StringIO()
        writer = csv.DictWriter(
            buf, fieldnames=CSV_COLUMNS, extrasaction="ignore",
            lineterminator="\n",
        )
        if row is None:
            writer.writeheader()
        else:
            writer.writerow(row)
        return buf.getvalue().encode("utf-8")

    yield render(None)
    with open(path, encoding="utf-8", errors="replace") as fp:
        for line in fp:
            line = line.strip()
            if not line:
                continue
            try:
                event = json.loads(line)
            except json.JSONDecodeError:
                continue
            data = event.get("data")
            event["data"] = (
                json.dumps(data, ensure_ascii=False, separators=(",", ":"))
                if isinstance(data, (dict, list)) else data
            )
            yield render(event)


def export_csv(store, dev, fname):
    """Legacy in-memory helper; HTTP handlers use :func:`iter_csv` instead."""
    return b"".join(iter_csv(store, dev, fname))
