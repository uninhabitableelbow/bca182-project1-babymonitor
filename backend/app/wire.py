"""Message format on MQTT: JSON + newline + HMAC-SHA256 hex, and validation of every field."""
from __future__ import annotations

import hashlib
import hmac
import json
import re
from typing import Annotated, Any, Literal

from pydantic import BaseModel, ConfigDict, Field, ValidationError

MAX_JSON = 512
MIN_VALID_TS = 1_704_067_200  # 2024-01-01; an older RTC value means "clock not set"
EVENT_TYPES = (
    "cry_start", "cry_end", "temp_high", "temp_low", "hum_high", "hum_low", "dark", "light",
    "moved", "sensor_fault", "sensor_ok", "ack_local", "boot", "test",
)
_HEX = re.compile(rb"[0-9a-f]{64}")


class Rejected(Exception):
    """The message must be dropped. `reason` is a short counter name."""

    def __init__(self, reason: str, detail: str = "") -> None:
        super().__init__(f"{reason}: {detail}" if detail else reason)
        self.reason = reason


def _mac(key: bytes, topic: str, body: bytes) -> bytes:
    return hmac.new(key, topic.encode() + b"\n" + body, hashlib.sha256).hexdigest().encode()


def sign(key: bytes, topic: str, obj: dict[str, Any]) -> bytes:
    body = json.dumps(obj, separators=(",", ":"), allow_nan=False).encode()
    if len(body) > MAX_JSON:
        raise ValueError("message is longer than 512 bytes")
    return body + b"\n" + _mac(key, topic, body)


def verify(key: bytes, topic: str, payload: bytes) -> dict[str, Any]:
    if len(payload) > MAX_JSON + 65:
        raise Rejected("too_long")
    body, sep, mac = payload.rpartition(b"\n")
    if not sep or not _HEX.fullmatch(mac):
        raise Rejected("no_hmac")
    if not hmac.compare_digest(mac, _mac(key, topic, body)):
        raise Rejected("bad_hmac")
    return parse(body)


def _no_constant(name: str) -> None:
    raise ValueError(f"{name} is not allowed")


def parse(body: bytes) -> dict[str, Any]:
    try:
        obj = json.loads(body.decode("utf-8"), parse_constant=_no_constant)
    except (ValueError, RecursionError) as exc:
        raise Rejected("bad_json") from exc
    if not isinstance(obj, dict):
        raise Rejected("bad_json", "not an object")
    return obj


U32 = Annotated[int, Field(ge=0, le=0xFFFFFFFF)]
Word = Annotated[str, Field(pattern=r"^[a-z0-9_]{1,24}$")]


def _num(lo: float, hi: float) -> Any:
    return Annotated[float, Field(ge=lo, le=hi, allow_inf_nan=False)]


class _Base(BaseModel):
    model_config = ConfigDict(strict=True, extra="ignore")
    v: Literal[1]
    boot: U32
    seq: U32


class Telemetry(_Base):
    ts: U32
    temp_c: _num(-40, 125) | None
    rh: _num(0, 100) | None
    lux: _num(0, 200000) | None
    prox: _num(0, 65535) | None
    tilt_deg: _num(0, 180) | None
    moved: bool | None
    cry_p: _num(0, 1) | None
    cry: Literal["none", "possible", "crying"]
    alarm: Word
    muted: bool
    rssi: Annotated[int, Field(ge=-128, le=30)] | None
    up_s: U32
    heap_min: U32
    faults: Annotated[int, Field(ge=0, le=0xFFFF)]


class Event(_Base):
    ts: U32
    id: Annotated[str, Field(pattern=r"^[A-Za-z0-9_-]{1,32}$")]
    type: Literal[EVENT_TYPES]
    value: _num(-1e9, 1e9) | None
    age_s: _num(0, 0xFFFFFFFF)


class Status(_Base):
    state: Literal["online", "offline"]
    fw: Annotated[str, Field(pattern=r"^[\x20-\x7e]{0,32}$")] = ""


class CmdAck(_Base):
    cid: Annotated[str, Field(pattern=r"^[A-Za-z0-9_-]{1,32}$")]
    ok: bool
    err: Annotated[str, Field(max_length=64)]
    alarm: Word
    muted: bool


MODELS: dict[str, type[_Base]] = {
    "telemetry": Telemetry, "event": Event, "status": Status, "cmd_ack": CmdAck,
}


def validate(kind: str, obj: dict[str, Any]) -> Any:
    try:
        return MODELS[kind].model_validate(obj)
    except ValidationError as exc:
        where = ",".join(".".join(map(str, e["loc"])) for e in exc.errors()[:4])
        raise Rejected("bad_field", where) from exc


def is_lwt(payload: bytes) -> bool:
    """The last-will message is the only unsigned message that is accepted."""
    if len(payload) > 64:
        return False
    try:
        return parse(payload) == {"state": "offline"}
    except Rejected:
        return False
