"""Paged management-plane reads and independent asynchronous device pollers."""
from __future__ import annotations

import asyncio

from micropot_proto import CtlError

POLL_INTERVAL = 2.0
POLL_INTERVAL_CHOICES = (1, 2, 5, 10)
MAX_PAGES = 1024
MAX_ITEMS = 10000


def current_log_stats(store, name, status):
    """Use unified status when available, falling back to older firmware."""
    if "log_dropped" in status and "log_queued" in status:
        return {
            "dropped": status["log_dropped"],
            "queued": status["log_queued"],
        }
    try:
        return store.ctl(name, "log.stats", timeout=2.5)
    except CtlError:
        return None


def _next_offset(page, command, seen):
    try:
        nxt = int(page.get("next", 0) or 0)
    except (TypeError, ValueError):
        raise CtlError(f"bad {command} pagination offset") from None
    if nxt < 0:
        raise CtlError(f"bad {command} pagination offset")
    if nxt and nxt in seen:
        raise CtlError(f"{command} pagination loop")
    seen.add(nxt)
    return nxt


def device_schema(store, name):
    """Collect the bounded paged schema into a key -> effective-value map."""
    cfg = {}
    offset = 0
    seen = {0}
    for _ in range(MAX_PAGES):
        page = store.ctl(name, "schema", value=str(offset))
        if not isinstance(page, dict) or not isinstance(page.get("items", []), list):
            raise CtlError("bad schema reply")
        for item in page.get("items", []):
            if not isinstance(item, dict):
                raise CtlError("bad schema reply")
            key = item.get("key")
            if key:
                cfg[key] = item.get("value", "")
        offset = _next_offset(page, "schema", seen)
        if not offset:
            return cfg
    raise CtlError("schema pagination limit exceeded")


def device_items(store, name, command):
    """Collect one bounded snapshot from a paged control-plane command."""
    items = []
    offset = 0
    seen = {0}
    for _ in range(MAX_PAGES):
        page = store.ctl(name, command, value=str(offset))
        if not isinstance(page, dict) or not isinstance(page.get("items", []), list):
            raise CtlError(f"bad {command} reply")
        page_items = page.get("items", [])
        if len(items) + len(page_items) > MAX_ITEMS:
            raise CtlError(f"{command} item limit exceeded")
        items.extend(page_items)
        offset = _next_offset(page, command, seen)
        if not offset:
            return items
    raise CtlError(f"{command} pagination limit exceeded")


def poll_once(store, name):
    """Synchronous unit of polling work, intended for ``asyncio.to_thread``."""
    try:
        status = store.ctl(name, "status", timeout=2.5)
        if not isinstance(status, dict):
            raise CtlError("bad status reply")
        stats = current_log_stats(store, name, status)
        store.poll_succeeded(name, status, stats)
    except CtlError as exc:
        store.poll_failed(name, exc)


class PollerManager:
    """Supervise one independent task per registered device."""

    def __init__(self, store, interval=POLL_INTERVAL):
        self.store = store
        self.interval = interval
        self._tasks = {}
        self._supervisor = None
        self._stopping = None

    def set_interval(self, interval):
        """Apply a UI/API change now instead of waiting out the old delay."""
        self.interval = interval
        if self._stopping is not None:
            for task in self._tasks.values():
                task.cancel()
            self._reconcile()

    async def start(self):
        if self._supervisor and not self._supervisor.done():
            return
        self._stopping = asyncio.Event()
        self._reconcile()
        self._supervisor = asyncio.create_task(
            self._supervise(), name="micropot-poller-supervisor",
        )

    def _reconcile(self):
        names = set(self.store.names())
        for name in list(self._tasks):
            if name not in names:
                self._tasks.pop(name).cancel()
        for name in names:
            task = self._tasks.get(name)
            if task is None or task.done():
                self._tasks[name] = asyncio.create_task(
                    self._run_device(name), name=f"micropot-poller-{name}",
                )

    async def _supervise(self):
        try:
            while not self._stopping.is_set():
                try:
                    await asyncio.wait_for(self._stopping.wait(), timeout=0.5)
                except asyncio.TimeoutError:
                    self._reconcile()
        except asyncio.CancelledError:
            pass

    async def _run_device(self, name):
        try:
            while not self._stopping.is_set():
                # A slow/offline node occupies only its own worker and task.
                await asyncio.to_thread(poll_once, self.store, name)
                try:
                    await asyncio.wait_for(
                        self._stopping.wait(), timeout=self.interval,
                    )
                except asyncio.TimeoutError:
                    pass
        except asyncio.CancelledError:
            pass

    async def stop(self):
        tasks = []
        if self._supervisor:
            self._supervisor.cancel()
            tasks.append(self._supervisor)
        if self._stopping:
            self._stopping.set()
        tasks.extend(self._tasks.values())
        for task in self._tasks.values():
            task.cancel()
        if tasks:
            await asyncio.gather(*tasks, return_exceptions=True)
        self._tasks.clear()
        self._supervisor = None
        self._stopping = None


def legacy_poller(store, stop):
    """Compatibility loop for callers of the former synchronous ``poller``."""
    import time
    while not stop.is_set():
        for name in store.names():
            if stop.is_set():
                break
            poll_once(store, name)
        stop.wait(POLL_INTERVAL)
