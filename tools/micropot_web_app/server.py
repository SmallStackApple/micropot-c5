"""Uvicorn runner for the integrated collector and FastAPI application."""
from __future__ import annotations

import uvicorn

from .app import CollectorSettings, create_app
from .poller import POLL_INTERVAL


def run_server(
    store, *, bind, port, token, static_dir, log_dir,
    collector_enabled, collect_host, collect_port, collect_proto,
    poll_interval=POLL_INTERVAL,
):
    collector = CollectorSettings(
        enabled=collector_enabled, host=collect_host, port=collect_port,
        proto=collect_proto, log_dir=log_dir,
    )
    app = create_app(
        store, token=token, static_dir=static_dir, collector=collector,
        background=True, poll_interval=poll_interval,
    )
    uvicorn.run(app, host=bind, port=port, lifespan="on")
