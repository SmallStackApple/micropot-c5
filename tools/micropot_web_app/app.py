"""FastAPI application, authentication, security, API routes, and SPA serving."""
from __future__ import annotations

import asyncio
import hmac
import json
import os
import time
from contextlib import asynccontextmanager
from dataclasses import dataclass
from pathlib import Path
from urllib.parse import quote, urlsplit

from fastapi import APIRouter, Depends, FastAPI, Request
from fastapi.responses import FileResponse, JSONResponse, StreamingResponse
from starlette.datastructures import Headers, MutableHeaders
from starlette.exceptions import HTTPException as StarletteHTTPException

from log_collector import Collector, serve as serve_collector
from micropot_proto import CtlError

from .journals import (
    DEFAULT_LOG_LIMIT, iter_csv, list_log_files, log_path, perf_history,
    read_log,
)
from .poller import POLL_INTERVAL, PollerManager, current_log_stats, device_items, device_schema
from .schemas import InputError, validate_command, validate_device, validate_poll_interval
from .store import DeviceStore

MAX_BODY_BYTES = 64 * 1024
PROJECT_ROOT = Path(__file__).resolve().parents[2]
DEFAULT_STATIC_DIR = PROJECT_ROOT / "web" / "dist"


@dataclass(frozen=True)
class CollectorSettings:
    enabled: bool = False
    host: str = "0.0.0.0"
    port: int = 9999
    proto: str = "both"
    log_dir: str = "logs"


@dataclass(frozen=True)
class AppSettings:
    token: str | None = None
    static_dir: str = os.fspath(DEFAULT_STATIC_DIR)
    allow_query_token: bool = True
    background: bool = True
    poll_interval: float = POLL_INTERVAL
    collector: CollectorSettings = CollectorSettings()


class APIError(Exception):
    def __init__(self, message, status_code=400):
        super().__init__(message)
        self.message = message
        self.status_code = status_code


def error_response(message, status_code=400):
    return JSONResponse(
        {"ok": False, "err": str(message)}, status_code=status_code,
        headers={"Cache-Control": "no-store"},
    )


def _same_origin(origin, request):
    try:
        parsed = urlsplit(origin)
        expected_scheme = request.url.scheme
        expected_host = request.headers.get("host", "")
        return (
            parsed.scheme.lower() == expected_scheme.lower()
            and parsed.netloc.lower() == expected_host.lower()
            and not parsed.path and not parsed.query and not parsed.fragment
            and parsed.username is None and parsed.password is None
        )
    except (TypeError, ValueError):
        return False


class SecurityMiddleware:
    """Pure ASGI middleware for bounded bodies, CSRF origin checks and headers."""

    def __init__(self, app):
        self.app = app

    @staticmethod
    def _secure_send(send, api_path):
        async def wrapped(message):
            if message["type"] == "http.response.start":
                headers = MutableHeaders(raw=message["headers"])
                headers["X-Content-Type-Options"] = "nosniff"
                headers["X-Frame-Options"] = "DENY"
                headers["Referrer-Policy"] = "no-referrer"
                headers["Content-Security-Policy"] = (
                    "default-src 'self'; script-src 'self'; "
                    "style-src 'self' 'unsafe-inline'; img-src 'self' data: blob:; "
                    "font-src 'self' data:; connect-src 'self'; object-src 'none'; "
                    "base-uri 'self'; frame-ancestors 'none'; form-action 'self'"
                )
                if api_path:
                    headers["Cache-Control"] = "no-store"
            await send(message)
        return wrapped

    async def __call__(self, scope, receive, send):
        if scope["type"] != "http":
            await self.app(scope, receive, send)
            return
        path = scope.get("path", "")
        send = self._secure_send(send, path == "/api" or path.startswith("/api/"))
        request = Request(scope, receive)
        method = scope["method"].upper()
        state_changing = method in {"POST", "PUT", "PATCH", "DELETE"}

        if state_changing:
            origin = request.headers.get("origin")
            if origin is not None and not _same_origin(origin, request):
                await error_response("cross-origin request rejected", 403)(
                    scope, receive, send,
                )
                return
            content_type = request.headers.get("content-type", "")
            if (
                method == "POST" and path.startswith("/api/")
                and content_type.split(";", 1)[0].strip().lower()
                != "application/json"
            ):
                await error_response("Content-Type must be application/json", 415)(
                    scope, receive, send,
                )
                return

        if state_changing:
            length = request.headers.get("content-length")
            if length is not None:
                try:
                    declared = int(length)
                except ValueError:
                    await error_response("invalid Content-Length", 400)(
                        scope, receive, send,
                    )
                    return
                if declared < 0:
                    await error_response("invalid Content-Length", 400)(
                        scope, receive, send,
                    )
                    return
                if declared > MAX_BODY_BYTES:
                    await error_response("body too large", 413)(
                        scope, receive, send,
                    )
                    return

            chunks = []
            size = 0
            more_body = True
            while more_body:
                message = await receive()
                if message["type"] == "http.disconnect":
                    return
                chunk = message.get("body", b"")
                size += len(chunk)
                if size > MAX_BODY_BYTES:
                    await error_response("body too large", 413)(
                        scope, receive, send,
                    )
                    return
                chunks.append(chunk)
                more_body = message.get("more_body", False)
            body = b"".join(chunks)
            delivered = False

            async def replay():
                nonlocal delivered
                if delivered:
                    return {"type": "http.request", "body": b"", "more_body": False}
                delivered = True
                return {"type": "http.request", "body": body, "more_body": False}

            receive = replay
        await self.app(scope, receive, send)


def _token_matches(supplied, expected):
    # Encoding avoids compare_digest's ASCII-only restriction for str inputs.
    return hmac.compare_digest(
        (supplied or "").encode("utf-8"), expected.encode("utf-8"),
    )


def get_store(request: Request) -> DeviceStore:
    return request.app.state.store


def authenticate(request: Request):
    expected = request.app.state.settings.token
    if not expected:
        return
    supplied = request.headers.get("X-Token")
    if supplied is None and request.app.state.settings.allow_query_token:
        supplied = request.query_params.get("token")
    if supplied is None or not _token_matches(supplied, expected):
        raise APIError("unauthorized", 401)


def require_device(store, name):
    if not store.has(name):
        raise APIError("unknown device", 404)
    return store.device(name)


async def parse_body(request):
    try:
        raw = await request.body()
        return json.loads(raw or b"{}")
    except (json.JSONDecodeError, UnicodeDecodeError):
        raise InputError("invalid JSON body") from None


def _status_snapshot(store, name):
    status = store.ctl(name, "status")
    if not isinstance(status, dict):
        raise CtlError("bad status reply")
    return status, current_log_stats(store, name, status)


def _slots_snapshot(store, name):
    return {
        "cfg": device_schema(store, name),
        "personas": device_items(store, name, "personas"),
        "services": device_items(store, name, "services"),
        "instances": device_items(store, name, "instances"),
    }


def _download_name(name):
    # ASCII fallback plus RFC 5987 UTF-8 name supports Unicode device names.
    fallback = "".join(c if 32 <= ord(c) < 127 and c not in {'"', '\\'} else "_" for c in name)
    return f'attachment; filename="{fallback}"; filename*=UTF-8\'\'{quote(name)}'


async def _collector_main(app, collector, settings, stop, ready):
    try:
        await serve_collector(
            collector, settings.host, settings.port, settings.proto, stop, ready,
        )
    except asyncio.CancelledError:
        raise
    except Exception as exc:
        app.state.store.collector_failed(str(exc))
        ready.set()


async def _wait_collector_ready(task, ready, timeout=5.0):
    deadline = time.monotonic() + timeout
    while not ready.is_set():
        if task.done():
            await task
            return
        if time.monotonic() >= deadline:
            raise RuntimeError("listener startup timed out")
        await asyncio.sleep(0.01)


def create_app(
    store: DeviceStore,
    token: str | None = None,
    static_dir: str | os.PathLike | None = None,
    *,
    collector: CollectorSettings | None = None,
    background: bool = True,
    poll_interval: float = POLL_INTERVAL,
    allow_query_token: bool = True,
):
    """Build an app with all mutable request state attached to ``app.state``."""
    static_root = Path(static_dir or DEFAULT_STATIC_DIR).resolve()
    collector_settings = collector or CollectorSettings()
    settings = AppSettings(
        token=token, static_dir=os.fspath(static_root),
        allow_query_token=allow_query_token, background=background,
        poll_interval=poll_interval, collector=collector_settings,
    )
    pollers = PollerManager(store, poll_interval)

    @asynccontextmanager
    async def lifespan(app):
        app.state.collector = None
        app.state.collector_task = None
        app.state.collector_stop = None
        started_pollers = False
        collector_instance = None
        collector_task = None
        collector_stop = None
        try:
            if settings.background:
                # The JSONL sink is needed for unified streams even when the
                # legacy UDP/TCP listener is disabled with --no-collector.
                collector_instance = Collector(
                    collector_settings.log_dir, quiet=True, on_event=store.ingest,
                )
                store.set_stream_sink(collector_instance.handle_line)
                if store.has_streams():
                    store.enable_streaming()
                if collector_settings.enabled:
                    store.enable_collection(
                        collector_settings.host, collector_settings.port,
                        collector_settings.proto,
                    )
                    collector_stop = asyncio.Event()
                    ready = __import__("threading").Event()
                    collector_task = asyncio.create_task(
                        _collector_main(
                            app, collector_instance, collector_settings,
                            collector_stop, ready,
                        ),
                        name="micropot-collector",
                    )
                    app.state.collector_task = collector_task
                    app.state.collector_stop = collector_stop
                    try:
                        await _wait_collector_ready(collector_task, ready)
                    except RuntimeError:
                        store.collector_failed("listener startup timed out")
                    if store.collector.get("error"):
                        raise RuntimeError(
                            "collector error: " + store.collector["error"],
                        )
                app.state.collector = collector_instance
                await pollers.start()
                started_pollers = True
            yield
        finally:
            if started_pollers:
                await pollers.stop()
            if collector_stop is not None:
                collector_stop.set()
            if collector_task is not None:
                try:
                    await asyncio.wait_for(asyncio.shield(collector_task), timeout=1.0)
                except (asyncio.TimeoutError, asyncio.CancelledError):
                    collector_task.cancel()
                    await asyncio.gather(collector_task, return_exceptions=True)
            # Stop every stream reader before closing its collector/journals;
            # close() also wakes requests still running in cancelled to_threads.
            store.close()
            if collector_instance is not None:
                collector_instance.close()

    app = FastAPI(
        title="MicroPot operations API", version="1.0.0",
        docs_url=None, redoc_url=None, openapi_url=None, lifespan=lifespan,
    )
    app.state.store = store
    app.state.settings = settings
    app.state.poller = pollers
    app.add_middleware(SecurityMiddleware)
    router = APIRouter(prefix="/api", dependencies=[Depends(authenticate)])

    @app.exception_handler(APIError)
    async def api_error_handler(_request, exc):
        return error_response(exc.message, exc.status_code)

    @app.exception_handler(CtlError)
    async def ctl_error_handler(_request, exc):
        return error_response(str(exc), 400)

    @app.exception_handler(InputError)
    async def input_error_handler(_request, exc):
        return error_response(str(exc), 400)

    @app.exception_handler(StarletteHTTPException)
    async def http_error_handler(request, exc):
        if request.url.path == "/api" or request.url.path.startswith("/api/"):
            return error_response(exc.detail, exc.status_code)
        return error_response(exc.detail, exc.status_code)

    @router.get("/state")
    async def state(request: Request, store=Depends(get_store)):
        return {
            "ok": True, **store.state(),
            "poll_interval": request.app.state.poller.interval,
        }

    @router.post("/settings/poll")
    async def set_poll_interval(request: Request):
        interval = validate_poll_interval(await parse_body(request))
        request.app.state.poller.set_interval(interval)
        return {"ok": True, "poll_interval": interval}

    @router.get("/openapi.json", include_in_schema=False)
    async def openapi():
        return JSONResponse(app.openapi())

    @router.get("/dev/{name}/status")
    async def status(name: str, store=Depends(get_store)):
        require_device(store, name)
        status_value, stats = await asyncio.to_thread(_status_snapshot, store, name)
        store.poll_succeeded(name, status_value, stats)
        return {"ok": True, "status": status_value, "logstats": stats}

    @router.get("/dev/{name}/slots")
    async def slots(name: str, store=Depends(get_store)):
        require_device(store, name)
        snapshot = await asyncio.to_thread(_slots_snapshot, store, name)
        return {"ok": True, **snapshot}

    @router.get("/dev/{name}/cfg")
    async def cfg(name: str, store=Depends(get_store)):
        require_device(store, name)
        return {
            "ok": True,
            "cfg": await asyncio.to_thread(device_schema, store, name),
        }

    @router.get("/dev/{name}/tasks")
    async def tasks(name: str, store=Depends(get_store)):
        require_device(store, name)
        return {
            "ok": True,
            "tasks": await asyncio.to_thread(device_items, store, name, "tasks"),
        }

    @router.get("/dev/{name}/perf")
    async def perf(name: str, store=Depends(get_store)):
        dev = require_device(store, name)
        history, fname = await asyncio.to_thread(perf_history, store, dev)
        return {
            "ok": True, "perf": history[-1] if history else None,
            "history": history, "file": fname,
        }

    @router.get("/dev/{name}/logs")
    async def logs(
        name: str, request: Request, store=Depends(get_store),
    ):
        dev = require_device(store, name)
        files = list_log_files(store, dev)
        fname = request.query_params.get("file", files[-1] if files else "")
        if not fname:
            return {
                "ok": True, "files": [], "file": "", "events": [],
                "offset": 0, "size": 0, "eof": True,
            }
        after_text = request.query_params.get("after")
        limit_text = request.query_params.get("limit", str(DEFAULT_LOG_LIMIT))
        try:
            after = int(after_text) if after_text not in (None, "") else None
            limit = int(limit_text)
        except ValueError:
            raise InputError("after and limit must be integers") from None
        data = await asyncio.to_thread(read_log, store, dev, fname, after, limit)
        return {"ok": True, "files": files, "file": fname, **data}

    @router.get("/dev/{name}/export")
    async def export(
        name: str, request: Request, store=Depends(get_store),
    ):
        dev = require_device(store, name)
        files = list_log_files(store, dev)
        fname = request.query_params.get("file", files[-1] if files else "")
        if fname not in files:
            raise APIError("unknown log file", 404)
        fmt = request.query_params.get("fmt", "jsonl")
        base = f"{name}-{fname.rsplit('.', 1)[0]}"
        if fmt == "csv":
            return StreamingResponse(
                iter_csv(store, dev, fname), media_type="text/csv; charset=utf-8",
                headers={
                    "Content-Disposition": _download_name(base + ".csv"),
                    "Cache-Control": "no-store",
                },
            )
        if fmt == "jsonl":
            path = log_path(store, dev, fname)
            return FileResponse(
                path, media_type="application/x-ndjson", filename=fname,
                headers={"Cache-Control": "no-store"},
            )
        raise InputError("fmt must be jsonl or csv")

    @router.post("/devices")
    async def add_device(request: Request, store=Depends(get_store)):
        cfg_value = validate_device(await parse_body(request))
        await asyncio.to_thread(store.add, cfg_value)
        store.alert("info", cfg_value["name"], "设备已添加")
        return {"ok": True}

    @router.post("/dev/{name}/cmd")
    async def command(name: str, request: Request, store=Depends(get_store)):
        require_device(store, name)
        cmd, key, value = validate_command(await parse_body(request))
        result = await asyncio.to_thread(store.ctl, name, cmd, key, value)
        return {"ok": True, "result": result}

    async def delete_device(name: str, store):
        require_device(store, name)
        await asyncio.to_thread(store.remove, name)
        return {"ok": True}

    @router.post("/dev/{name}/delete")
    async def delete_device_post(name: str, store=Depends(get_store)):
        return await delete_device(name, store)

    @router.delete("/dev/{name}/delete")
    async def delete_device_delete(name: str, store=Depends(get_store)):
        return await delete_device(name, store)

    @router.api_route(
        "/{path:path}", methods=["GET", "POST", "PUT", "PATCH", "DELETE"],
        include_in_schema=False,
    )
    async def api_not_found(path: str):
        del path
        raise APIError("not found", 404)

    app.include_router(router)

    @app.get("/{full_path:path}", include_in_schema=False)
    async def static_files(full_path: str):
        if full_path == "api" or full_path.startswith("api/"):
            raise APIError("not found", 404)
        index = static_root / "index.html"
        candidate = (static_root / full_path).resolve()
        try:
            inside = candidate.is_relative_to(static_root)
        except AttributeError:
            inside = os.path.commonpath((os.fspath(static_root), os.fspath(candidate))) == os.fspath(static_root)
        if inside and candidate.is_file():
            return FileResponse(candidate)
        # Unknown asset filenames remain real 404s; extensionless client routes
        # receive the built SPA shell when a production build is available.
        if (not full_path or "." not in Path(full_path).name) and index.is_file():
            return FileResponse(index)
        raise APIError("not found", 404)

    return app
