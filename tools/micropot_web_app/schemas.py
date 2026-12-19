"""Request validation helpers which preserve the original API error shapes."""
from __future__ import annotations

import ipaddress
import re

from .poller import POLL_INTERVAL_CHOICES

COMMAND_WHITELIST = {"set", "unset", "reset", "reboot", "log.test", "preset"}


class InputError(ValueError):
    pass


def require_object(body):
    if not isinstance(body, dict):
        raise InputError("JSON body must be an object")
    return body


def validate_poll_interval(body):
    body = require_object(body)
    value = body.get("poll_interval")
    if isinstance(value, bool) or value not in POLL_INTERVAL_CHOICES:
        choices = ", ".join(str(v) for v in POLL_INTERVAL_CHOICES)
        raise InputError(f"poll_interval must be one of: {choices}")
    return value


def validate_device(body):
    body = require_object(body)
    for field in ("name", "host"):
        if not body.get(field):
            raise InputError(f"missing field: {field}")
        if not isinstance(body[field], str):
            raise InputError(f"{field} must be a string")
    if not re.fullmatch(r"[\w.-]{1,32}", body["name"]):
        raise InputError("bad device name")
    if len(body["host"]) > 255:
        raise InputError("host is too long")
    proto = body.get("proto", "udp")
    if proto not in ("udp", "tcp", "stream"):
        raise InputError("proto must be stream, udp or tcp")
    event_host = body.get("event_host", "")
    if not isinstance(event_host, str):
        raise InputError("event_host must be an IPv4 address")
    try:
        if event_host:
            ipaddress.IPv4Address(event_host)
    except ipaddress.AddressValueError:
        raise InputError("event_host must be an IPv4 address") from None
    try:
        port = int(body.get("port", 55555))
    except (TypeError, ValueError):
        raise InputError("port must be an integer") from None
    if isinstance(body.get("port"), bool) or not 1 <= port <= 65535:
        raise InputError("port must be between 1 and 65535")
    psk = body.get("psk", "")
    if not isinstance(psk, str):
        raise InputError("psk must be a string")
    logs = body.get("logs")
    if logs is not None and not isinstance(logs, str):
        raise InputError("logs must be a string")
    return {
        "name": body["name"], "host": body["host"],
        "event_host": event_host, "port": port, "proto": proto,
        "psk": psk, "logs": logs,
    }


def validate_command(body):
    body = require_object(body)
    cmd = body.get("cmd", "")
    if cmd not in COMMAND_WHITELIST:
        raise InputError("unsupported cmd")
    return cmd, body.get("key"), body.get("value")
