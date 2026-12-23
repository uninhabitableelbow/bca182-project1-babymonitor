"""HTTPS API and Server-Sent Events for the caregiver app."""
from __future__ import annotations

import asyncio
import hmac
import json
import logging
import sqlite3
import threading
from collections.abc import AsyncIterator
from contextlib import asynccontextmanager
from typing import Annotated, Any

from fastapi import Depends, FastAPI, Header, HTTPException, Path, Query, Request
from fastapi.exceptions import RequestValidationError
from fastapi.responses import JSONResponse, StreamingResponse
from pydantic import BaseModel, ConfigDict, Field
from starlette.exceptions import HTTPException as StarletteHTTPException

from .config import Config
from .monitor import EVENT_SQL, CommandError, Monitor, reading

log = logging.getLogger("babymonitor.api")
MAX_STREAMS = 10
MAX_BODY = 4096
HEARTBEAT_S = 8.0  # the contract asks for a state event at least every 10 s
FromTs = Annotated[float | None, Query(alias="from", ge=0, le=1e11, allow_inf_nan=False)]
ToTs = Annotated[float | None, Query(ge=0, le=1e11, allow_inf_nan=False)]
AlertId = Annotated[int, Path(ge=1, le=2**62)]


class Hub:
    """Passes changes from worker threads to all open streams."""

    def __init__(self) -> None:
        self.loop: asyncio.AbstractEventLoop | None = None
        self.queues: set[asyncio.Queue] = set()

    def publish(self, kind: str, data: dict[str, Any] | None) -> None:
        if self.loop and not self.loop.is_closed():
            self.loop.call_soon_threadsafe(self._fan_out, kind, data)

    def _fan_out(self, kind: str, data: dict[str, Any] | None) -> None:
        for queue in list(self.queues):
            if queue.full():  # the client is too slow: end the stream, it reconnects and catches up
                self.queues.discard(queue)
                queue.get_nowait()
                queue.put_nowait(("close", None))
            else:
                queue.put_nowait((kind, data))


class Body(BaseModel):
    model_config = ConfigDict(extra="forbid")


class AckBody(Body):
    by: Annotated[str, Field(min_length=1, max_length=40, pattern=r"^[^\x00-\x1f\x7f]+$")] = "caregiver"


class ShownBody(Body):
    shown_ts: Annotated[float, Field(gt=0, allow_inf_nan=False)]


class MuteBody(Body):
    seconds: Annotated[int, Field(ge=0, le=3600)]


class LimitsBody(Body):
    temp_lo: Annotated[float, Field(ge=-10, le=60)] | None = None
    temp_hi: Annotated[float, Field(ge=-10, le=60)] | None = None
    rh_lo: Annotated[float, Field(ge=0, le=100)] | None = None
    rh_hi: Annotated[float, Field(ge=0, le=100)] | None = None
    cry_thr: Annotated[float, Field(ge=0.05, le=0.99)] | None = None


class BodyLimit:
    """Refuse large or unmeasured request bodies before they are read."""

    def __init__(self, app: Any) -> None:
        self.app = app

    async def __call__(self, scope: Any, receive: Any, send: Any) -> None:
        if scope["type"] == "http":
            headers = dict(scope["headers"])
            size = headers.get(b"content-length", b"0")
            if b"transfer-encoding" in headers or not size.isdigit() or int(size) > MAX_BODY:
                await JSONResponse({"detail": "request body too large"}, 413)(scope, receive, send)
                return
        await self.app(scope, receive, send)


def _sse(event: str, data: dict[str, Any], event_id: int | None = None) -> str:
    head = f"id: {event_id}\n" if event_id is not None else ""
    return f"{head}event: {event}\ndata: {json.dumps(data, separators=(',', ':'))}\n\n"


def create_app(cfg: Config, monitor: Monitor, link: Any) -> FastAPI:
    hub = Hub()
    monitor.notify = hub.publish
    stop = threading.Event()

    def ticker() -> None:
        while not stop.wait(1.0):
            try:
                monitor.tick()
            except sqlite3.OperationalError as exc:
                log.warning("background work delayed, database busy: %s", exc)
            except Exception:
                log.exception("background work failed")

    @asynccontextmanager
    async def lifespan(_app: FastAPI) -> AsyncIterator[None]:
        hub.loop = asyncio.get_running_loop()
        link.start()
        worker = threading.Thread(target=ticker, daemon=True)
        worker.start()
        yield
        stop.set()
        await asyncio.to_thread(worker.join, 5)
        await asyncio.to_thread(link.stop)

    def auth(authorization: Annotated[str, Header()] = "") -> None:
        scheme, _, token = authorization.partition(" ")
        if scheme.lower() != "bearer" or not hmac.compare_digest(token.encode(), cfg.api_token.encode()):
            raise HTTPException(401, "missing or wrong API token", {"WWW-Authenticate": "Bearer"})

    app = FastAPI(title="Baby monitor", lifespan=lifespan, docs_url=None, redoc_url=None, openapi_url=None)
    app.add_middleware(BodyLimit)
    secured = [Depends(auth)]

    @app.exception_handler(StarletteHTTPException)
    async def http_error(_r: Request, exc: StarletteHTTPException) -> JSONResponse:
        return JSONResponse({"detail": str(exc.detail)}, exc.status_code, headers=exc.headers)

    @app.exception_handler(RequestValidationError)
    async def invalid(_r: Request, exc: RequestValidationError) -> JSONResponse:
        text = "; ".join(f"{'.'.join(map(str, e['loc'][1:])) or 'body'}: {e['msg']}" for e in exc.errors()[:5])
        return JSONResponse({"detail": text}, 422)

    @app.exception_handler(sqlite3.OperationalError)
    async def db_busy(_r: Request, _e: sqlite3.OperationalError) -> JSONResponse:
        return JSONResponse({"detail": "database is busy, try again"}, 503, headers={"Retry-After": "2"})

    @app.exception_handler(CommandError)
    async def not_sent(_r: Request, exc: CommandError) -> JSONResponse:
        return JSONResponse({"detail": str(exc)}, 503)

    @app.exception_handler(Exception)
    async def crash(_r: Request, _e: Exception) -> JSONResponse:
        return JSONResponse({"detail": "internal server error"}, 500)

    @app.get("/health")
    def health() -> JSONResponse:
        try:
            monitor.db.one("SELECT 1 FROM meta LIMIT 1")
            db_ok = True
        except sqlite3.Error:
            db_ok = False
        ok = db_ok and link.ready
        return JSONResponse({"ok": ok, "broker": link.ready, "db": db_ok}, 200 if ok else 503)

    @app.get("/api/v1/state", dependencies=secured)
    def state() -> dict[str, Any]:
        return monitor.state()

    @app.get("/api/v1/events", dependencies=secured)
    def events(
        limit: Annotated[int, Query(ge=1, le=200)] = 50,
        before_id: Annotated[int | None, Query(ge=1, le=2**62)] = None,
        type_: Annotated[str, Query(alias="type", max_length=32)] = "",
        q: Annotated[str, Query(max_length=64)] = "",
        from_: FromTs = None,
        to: ToTs = None,
    ) -> dict[str, Any]:
        where: list[str] = ["1"]
        args: list[Any] = []
        for sql, value in (("e.id<?", before_id), ("e.type=?", type_ or None),
                           ("e.received_ts>=?", from_), ("e.received_ts<=?", to)):
            if value is not None:
                where.append(sql)
                args.append(value)
        for word in q.replace("_", " ").split():
            like = "%" + word.replace("\\", "\\\\").replace("%", "\\%") + "%"
            where.append(r"(e.type LIKE ? ESCAPE '\' OR e.device_event_id LIKE ? ESCAPE '\' OR a.acked_by LIKE ? ESCAPE '\')")
            args += [like] * 3
        # Only fixed SQL text is joined here. All user input goes through "?" parameters.
        rows = monitor.db.all(f"{EVENT_SQL} WHERE {' AND '.join(where)} ORDER BY e.id DESC LIMIT ?",  # nosec B608
                              (*args, limit + 1))
        items = [dict(r) for r in rows[:limit]]
        return {"items": items, "next_before_id": items[-1]["id"] if len(rows) > limit else None}

    @app.get("/api/v1/readings", dependencies=secured)
    def readings(
        from_: FromTs = None, to: ToTs = None, limit: Annotated[int, Query(ge=1, le=2000)] = 500,
    ) -> dict[str, Any]:
        rows = monitor.db.all(
            "SELECT * FROM readings WHERE received_ts>=? AND received_ts<=? ORDER BY received_ts DESC,id DESC LIMIT ?",
            (from_ or 0, 1e12 if to is None else to, limit))
        return {"items": [reading(r) for r in reversed(rows)]}  # the newest `limit` readings, oldest first

    @app.post("/api/v1/alerts/{alert_id}/ack", dependencies=secured)
    def ack(alert_id: AlertId, body: AckBody | None = None) -> dict[str, Any]:
        alert = monitor.ack(alert_id, (body or AckBody()).by)
        if alert is None:
            raise HTTPException(404, "no such alert")
        return alert

    @app.post("/api/v1/alerts/{alert_id}/shown", dependencies=secured)
    def shown(alert_id: AlertId, body: ShownBody) -> dict[str, Any]:
        if abs(body.shown_ts - monitor.clock()) > 86400:
            raise HTTPException(422, "shown_ts must be Unix seconds near the current time")
        alert = monitor.shown(alert_id, body.shown_ts)
        if alert is None:
            raise HTTPException(404, "no such alert")
        return alert

    @app.get("/api/v1/limits", dependencies=secured)
    def get_limits() -> dict[str, float]:
        return monitor.limits()

    @app.put("/api/v1/limits", dependencies=secured)
    def put_limits(body: LimitsBody) -> dict[str, float]:
        new = monitor.limits() | body.model_dump(exclude_none=True)
        if new["temp_hi"] - new["temp_lo"] < 2 or new["rh_hi"] - new["rh_lo"] < 5:  # same rule as the firmware
            raise HTTPException(422, "high and low limits must be at least 2 degC and 5 %RH apart")
        monitor.set_limits(new)
        return new

    @app.post("/api/v1/mute", dependencies=secured)
    def mute(body: MuteBody) -> dict[str, Any]:
        return monitor.command("mute", wait=True, seconds=body.seconds)

    @app.post("/api/v1/test", dependencies=secured)
    def test() -> dict[str, Any]:
        return monitor.command("test", wait=True)

    @app.get("/api/v1/stream", dependencies=secured)
    async def stream(last_event_id: Annotated[str, Header()] = "") -> StreamingResponse:
        if len(hub.queues) >= MAX_STREAMS:
            raise HTTPException(503, "too many open streams")

        async def body() -> AsyncIterator[str]:
            queue: asyncio.Queue = asyncio.Queue(maxsize=100)
            hub.queues.add(queue)  # before the first query, so no alert can fall in between
            sent = int(last_event_id) if last_event_id.isdecimal() and len(last_event_id) < 19 else None
            try:
                if sent is not None:
                    for alert in await asyncio.to_thread(monitor.alerts_after, sent):
                        sent = alert["id"]
                        yield _sse("alert", alert, sent)
                kind, data = "state", None
                while kind != "close":
                    if kind == "state":
                        try:
                            yield _sse("state", await asyncio.to_thread(monitor.state))
                        except sqlite3.OperationalError:
                            yield ": database busy\n\n"
                    elif sent is None or data["id"] > sent:
                        sent = data["id"]
                        yield _sse("alert", data, sent)
                    try:
                        kind, data = await asyncio.wait_for(queue.get(), HEARTBEAT_S)
                    except TimeoutError:
                        kind, data = "state", None
            finally:
                hub.queues.discard(queue)

        return StreamingResponse(body(), media_type="text/event-stream",
                                 headers={"Cache-Control": "no-store", "X-Accel-Buffering": "no"})

    return app
