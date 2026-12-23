"""Monitoring rules: replay check, storage, alerts with debounce, stale detection, signed commands."""
from __future__ import annotations

import json
import logging
import secrets
import sqlite3
import threading
import time
from collections import deque
from collections.abc import Callable
from typing import Any

from . import wire
from .config import DEFAULT_LIMITS, Config
from .db import Database

log = logging.getLogger("babymonitor")

# Events that notify the caregiver. All other events are history only.
ALERT_TYPES = frozenset({
    "cry_start", "temp_high", "temp_low", "hum_high", "hum_low", "moved", "sensor_fault", "test", "device_offline",
})
READING_FIELDS = (
    "boot", "seq", "temp_c", "rh", "lux", "prox", "tilt_deg", "moved", "cry_p", "cry", "alarm", "muted",
    "rssi", "up_s", "heap_min", "faults",
)
FAULT_CLOCK = 1 << 5
TIME_CMD_EVERY_S = 30.0
MAX_CLOCK_ERROR_S = 30.0
EVENT_SQL = (
    "SELECT e.id,e.device_event_id,e.type,e.value,e.device_ts,e.received_ts,a.acked_ts,a.acked_by "
    "FROM events e LEFT JOIN alerts a ON a.id=e.id "
)
ALERT_SQL = EVENT_SQL.replace("LEFT JOIN", "JOIN")
Actions = list[Callable[[], None]]


class CommandError(Exception):
    """The command could not be sent to the board."""


class Monitor:
    def __init__(self, cfg: Config, db: Database, clock: Callable[[], float] = time.time) -> None:
        self.cfg, self.db, self.clock = cfg, db, clock
        self.publish: Callable[[str, bytes], bool] = lambda _topic, _payload: False
        self.notify: Callable[[str, dict[str, Any] | None], None] = lambda _kind, _data: None
        self._retry: deque[tuple[str, bytes, bool, float]] = deque()
        self._retry_lock = threading.Lock()
        self._waiting: dict[str, threading.Event] = {}
        self._last_time_cmd = 0.0
        self._last_limits_cmd = 0.0
        self._last_prune = 0.0
        self._clock_error: float | None = None

    # ---- receiving -------------------------------------------------------
    def on_message(self, topic: str, payload: bytes, retain: bool = False) -> None:
        """Called by the MQTT thread. If the database is busy, the message is kept and retried in order."""
        with self._retry_lock:
            self._retry.append((topic, payload, retain, self.clock()))
            if len(self._retry) > 2000:
                log.error("retry queue is full, oldest message dropped")
                self._retry.popleft()
        self.drain()

    def drain(self) -> None:
        with self._retry_lock:
            while self._retry:
                topic, payload, retain, received = self._retry[0]
                try:
                    self._handle(topic, payload, retain, received)
                except sqlite3.OperationalError as exc:
                    log.warning("database busy, %d message(s) waiting: %s", len(self._retry), exc)
                    return
                except Exception:
                    log.exception("message dropped after an unexpected error")
                self._retry.popleft()

    def _handle(self, topic: str, payload: bytes, retain: bool, now: float) -> None:
        kind = topic.removeprefix(self.cfg.base_topic)
        after: Actions = []
        try:
            if kind not in wire.MODELS or kind == topic:
                raise wire.Rejected("bad_topic")
            if kind == "status" and wire.is_lwt(payload):
                self._offline_message(now)
                return
            msg = wire.validate(kind, wire.verify(self.cfg.hmac_key, topic, payload))
            with self.db.tx() as con:
                if not self._is_new(con, kind, msg):
                    if retain:  # the broker re-sends the retained status after each subscribe; not an attack
                        return
                    raise wire.Rejected("replay", f"{kind} boot={msg.boot} seq={msg.seq}")
                getattr(self, f"_on_{kind}")(con, msg, now, after)
        except wire.Rejected as exc:
            log.warning("rejected message: %s", exc)
            with self.db.tx() as con:
                con.execute(
                    "INSERT INTO rejects VALUES(?,1,?) "
                    "ON CONFLICT(reason) DO UPDATE SET count=count+1,last_ts=excluded.last_ts", (exc.reason, now))
            return
        self._run(after)

    def _run(self, after: Actions) -> None:
        """Actions that must only happen after the data is saved."""
        for action in after:
            action()
        self.notify("state", None)

    @staticmethod
    def _is_new(con: sqlite3.Connection, kind: str, msg: Any) -> bool:
        """(boot, seq) must increase. Kept per topic: a QoS 1 re-send may arrive after a newer QoS 0 message."""
        last = con.execute("SELECT boot,seq FROM replay WHERE kind=?", (kind,)).fetchone()
        if last and (msg.boot, msg.seq) <= (last[0], last[1]):
            return False
        con.execute(
            "INSERT INTO replay VALUES(?,?,?) ON CONFLICT(kind) DO UPDATE SET boot=excluded.boot,seq=excluded.seq",
            (kind, msg.boot, msg.seq))
        return True

    def _on_telemetry(self, con: sqlite3.Connection, m: wire.Telemetry, now: float, after: Actions) -> None:
        device_ts = m.ts if m.ts >= wire.MIN_VALID_TS else None
        cols = ("received_ts", "device_ts", *READING_FIELDS)
        con.execute(
            f"INSERT INTO readings({','.join(cols)}) VALUES({','.join('?' * len(cols))})",  # nosec B608 - fixed names
            (now, device_ts, *(getattr(m, f) for f in READING_FIELDS)))
        # Only telemetry proves that the board is alive now: it is QoS 0, so the broker never queues it.
        link = self.db.get_meta("link")
        if link == "offline":
            self._add_event(con, now, "device_online", source="backend")
        for key, value in (("last_seen", now), ("said_offline", 0), ("link", "online")):
            self.db.set_meta(key, str(value))
        if self.db.get_meta("limits") and self.db.get_meta("limits_boot") != str(m.boot):
            self.db.set_meta("limits_pending", "1")
            self.db.set_meta("limits_boot", str(m.boot))
        self._clock_error = None if device_ts is None else now - device_ts
        clock_bad = device_ts is None or m.faults & FAULT_CLOCK or abs(now - device_ts) > MAX_CLOCK_ERROR_S
        if clock_bad and abs(now - self._last_time_cmd) >= TIME_CMD_EVERY_S:
            self._last_time_cmd = now
            after.append(lambda: self._try_command("time"))
        after.append(self._push_limits)

    def _on_event(self, con: sqlite3.Connection, m: wire.Event, now: float, after: Actions) -> None:
        epoch = int(self.db.get_meta("epoch") or 0)
        if con.execute("SELECT 1 FROM events WHERE epoch=? AND device_event_id=?", (epoch, m.id)).fetchone():
            log.info("event %s is already stored", m.id)
            return
        age = m.age_s
        device_ts: float | None = None
        ts_source = "none"
        if m.ts >= wire.MIN_VALID_TS:
            device_ts, ts_source = float(m.ts), "rtc"
            age = max(age, now - m.ts - (self._clock_error or 0.0))  # corrected for a wrong board clock
        elif m.age_s > 0:
            device_ts, ts_source = now - m.age_s, "age"
        late = age > self.cfg.late_s
        event_id = self._add_event(con, now, m.type, m.value, source="device", device_event_id=m.id, epoch=epoch,
                                   device_ts=device_ts, ts_source=ts_source, age_s=m.age_s, late=late)
        if m.type == "ack_local":
            # The button only acknowledges alerts that existed when it was pressed (2 s tolerance).
            for row in con.execute(
                    "SELECT id FROM alerts WHERE acked_ts IS NULL AND raised_ts<=? AND type!='device_offline'",
                    (now - max(age, 0.0) + 2.0,)).fetchall():
                self._store_ack(con, row[0], "device button", now, "device")
        if m.type in ALERT_TYPES and not late:
            self._raise_alert(con, event_id, m.type, now, after)

    def _on_status(self, con: sqlite3.Connection, m: wire.Status, now: float, after: Actions) -> None:
        con.execute("INSERT INTO status(received_ts,state,fw,boot,signed) VALUES(?,?,?,?,1)", (now, m.state, m.fw, m.boot))
        self.db.set_meta("fw", m.fw)
        self.db.set_meta("said_offline", str(int(m.state == "offline")))
        if m.state == "offline":
            self._link_lost(con, now, after)

    def _on_cmd_ack(self, con: sqlite3.Connection, m: wire.CmdAck, now: float, after: Actions) -> None:
        row = con.execute("SELECT cmd FROM commands WHERE cid=?", (m.cid,)).fetchone()
        if row is None:
            log.warning("reply to an unknown command")
            return
        con.execute("UPDATE commands SET reply_ts=?,ok=?,err=? WHERE cid=?", (now, m.ok, m.err, m.cid))
        if self.db.get_meta("limits_cid") == m.cid:
            if not m.ok:
                log.error("the board refused the limits: %r", m.err)
            self.db.set_meta("limits_pending", "0")
        waiter = self._waiting.get(m.cid)
        if waiter:
            after.append(waiter.set)

    def _offline_message(self, now: float) -> None:
        after: Actions = []
        with self.db.tx() as con:
            if self.db.get_meta("said_offline") == "1":
                return
            con.execute("INSERT INTO status(received_ts,state,signed) VALUES(?,'offline',0)", (now,))
            self.db.set_meta("said_offline", "1")
            self._link_lost(con, now, after)
        self._run(after)

    # ---- alerts ----------------------------------------------------------
    @staticmethod
    def _add_event(con: sqlite3.Connection, now: float, kind: str, value: float | None = None, *, source: str,
                   device_event_id: str | None = None, epoch: int = 0, device_ts: float | None = None,
                   ts_source: str = "none", age_s: float | None = None, late: bool = False) -> int:
        return con.execute(
            "INSERT INTO events(epoch,device_event_id,source,type,value,device_ts,device_ts_source,age_s,late,received_ts) "
            "VALUES(?,?,?,?,?,?,?,?,?,?)",
            (epoch, device_event_id, source, kind, value, device_ts, ts_source, age_s, late, now)).lastrowid

    def _raise_alert(self, con: sqlite3.Connection, event_id: int, kind: str, now: float, after: Actions) -> None:
        """At most one alert per type in 60 s. A cry alert re-arms early after cry_end or acknowledgement."""
        last = con.execute(
            "SELECT id,raised_ts,acked_ts FROM alerts WHERE type=? ORDER BY id DESC LIMIT 1", (kind,)).fetchone()
        if last and 0 <= now - last["raised_ts"] < self.cfg.debounce_s:
            rearmed = kind == "cry_start" and (last["acked_ts"] is not None or con.execute(
                "SELECT 1 FROM events WHERE type='cry_end' AND id>? LIMIT 1", (last["id"],)).fetchone())
            if not rearmed:
                log.info("alert %s suppressed by debounce", kind)
                return
        con.execute("INSERT INTO alerts(id,type,raised_ts) VALUES(?,?,?)", (event_id, kind, now))
        alert = dict(con.execute(ALERT_SQL + "WHERE e.id=?", (event_id,)).fetchone())
        after.append(lambda: self.notify("alert", alert))

    def _link_lost(self, con: sqlite3.Connection, now: float, after: Actions) -> None:
        """A silent device is a fault. It is never reported as a safe room."""
        if self.db.get_meta("link") != "online":
            return
        self.db.set_meta("link", "offline")
        event_id = self._add_event(con, now, "device_offline", source="backend")
        self._raise_alert(con, event_id, "device_offline", now, after)

    @staticmethod
    def _store_ack(con: sqlite3.Connection, alert_id: int, by: str, now: float, source: str) -> None:
        con.execute("UPDATE alerts SET acked_ts=?,acked_by=? WHERE id=?", (now, by, alert_id))
        con.execute("INSERT INTO acks(alert_id,acked_by,ts,source) VALUES(?,?,?,?)", (alert_id, by, now, source))

    def alert(self, alert_id: int) -> dict[str, Any] | None:
        row = self.db.one(ALERT_SQL + "WHERE e.id=?", (alert_id,))
        return dict(row) if row else None

    def alerts_after(self, alert_id: int) -> list[dict[str, Any]]:
        """Alerts missed by a reconnecting client: newer than `alert_id`, still open and not old."""
        return [dict(r) for r in self.db.all(
            ALERT_SQL + "WHERE e.id>? AND a.acked_ts IS NULL AND a.raised_ts>? ORDER BY e.id LIMIT 50",
            (alert_id, self.clock() - self.cfg.late_s))]

    def ack(self, alert_id: int, by: str) -> dict[str, Any] | None:
        first = False
        with self.db.tx() as con:
            row = con.execute("SELECT acked_ts FROM alerts WHERE id=?", (alert_id,)).fetchone()
            if row is None:
                return None
            if row["acked_ts"] is None:
                self._store_ack(con, alert_id, by, self.clock(), "app")
                first = True
        if first:
            self._try_command("ack")
            self.notify("state", None)
        return self.alert(alert_id)

    def shown(self, alert_id: int, shown_ts: float) -> dict[str, Any] | None:
        with self.db.tx() as con:
            con.execute("UPDATE alerts SET shown_ts=?,shown_received_ts=? WHERE id=? AND shown_ts IS NULL",
                        (shown_ts, self.clock(), alert_id))
        return self.alert(alert_id)

    # ---- queries ---------------------------------------------------------
    def is_online(self) -> bool:
        seen = self.db.get_meta("last_seen")
        return (seen is not None and self.clock() - float(seen) <= self.cfg.stale_s
                and self.db.get_meta("said_offline") != "1")

    def state(self) -> dict[str, Any]:
        now, seen = self.clock(), self.db.get_meta("last_seen")
        age = None if seen is None else max(0.0, now - float(seen))
        row = self.db.one("SELECT * FROM readings ORDER BY id DESC LIMIT 1")
        return {
            "server_time": now,
            "device": {
                "online": self.is_online(), "last_seen": None if seen is None else float(seen),
                "age_s": None if age is None else round(age, 1),
                "stale": age is None or age > self.cfg.stale_s, "fw": self.db.get_meta("fw"),
            },
            "reading": reading(row) if row else None,
            "active_alerts": [dict(r) for r in self.db.all(
                ALERT_SQL + "WHERE a.acked_ts IS NULL ORDER BY e.id DESC LIMIT 50")],
            "limits": self.limits(),
        }

    def limits(self) -> dict[str, float]:
        saved = self.db.get_meta("limits")
        return json.loads(saved) if saved else dict(DEFAULT_LIMITS)

    # ---- commands --------------------------------------------------------
    def command(self, cmd: str, wait: bool = False, **args: float) -> dict[str, Any]:
        """Sign and send one command. `n` is saved before sending, so it can never repeat after a crash."""
        cid = secrets.token_hex(4)
        now = self.clock()
        if not self.is_online():
            raise CommandError("device is offline, command not sent")
        with self.db.tx() as con:
            # At least the current time, so `n` still increases if the database file is ever lost.
            n = max(int(self.db.get_meta("last_n") or 0) + 1, int(now))
            self.db.set_meta("last_n", str(n))
            con.execute("INSERT INTO commands(cid,n,ts,cmd,args) VALUES(?,?,?,?,?)", (cid, n, now, cmd, json.dumps(args)))
            if cmd == "set_limits":
                self.db.set_meta("limits_cid", cid)
        waiter = self._waiting[cid] = threading.Event()
        try:
            topic = self.cfg.base_topic + "cmd"
            body = {"v": 1, "cid": cid, "n": n, "ts": int(now), "cmd": cmd, **args}
            if not self.publish(topic, wire.sign(self.cfg.hmac_key, topic, body)):
                raise CommandError("MQTT broker is not connected, command not sent")
            with self.db.tx() as con:
                con.execute("UPDATE commands SET sent=1 WHERE cid=?", (cid,))
            if wait:
                waiter.wait(self.cfg.cmd_wait_s)
        finally:
            self._waiting.pop(cid, None)
        row = self.db.one("SELECT ok,err FROM commands WHERE cid=?", (cid,))
        return {"cid": cid, "sent": True, "confirmed": row["ok"] is not None,
                "ok": None if row["ok"] is None else bool(row["ok"]), "err": row["err"] or ""}

    def _try_command(self, cmd: str, **args: float) -> None:
        try:
            self.command(cmd, **args)
        except (CommandError, sqlite3.OperationalError) as exc:
            log.warning("command %s was not sent: %s", cmd, exc)

    def set_limits(self, limits: dict[str, float]) -> None:
        with self.db.tx():
            self.db.set_meta("limits", json.dumps(limits))
            self.db.set_meta("limits_pending", "1")
        self._last_limits_cmd = 0.0
        self._push_limits()
        self.notify("state", None)

    def _push_limits(self) -> None:
        """Send saved limits until the board answers. They survive a board that is offline."""
        if self.db.get_meta("limits_pending") != "1" or not self.is_online():
            return
        if abs(self.clock() - self._last_limits_cmd) >= 10.0:
            self._last_limits_cmd = self.clock()
            self._try_command("set_limits", **self.limits())

    # ---- background work, once per second --------------------------------
    def tick(self) -> None:
        self.drain()
        now = self.clock()
        if self.db.get_meta("link") == "online" and not self.is_online():
            after: Actions = []
            with self.db.tx() as con:
                self._link_lost(con, now, after)
            self._run(after)
        if abs(now - self._last_prune) > 3600:
            self.prune()
            self._last_prune = now

    def prune(self) -> None:
        now = self.clock()
        old = (now - self.cfg.keep_events_days * 86400,)
        with self.db.tx() as con:
            con.execute("DELETE FROM readings WHERE received_ts<?", (now - self.cfg.keep_readings_days * 86400,))
            con.execute("DELETE FROM events WHERE received_ts<?", old)
            con.execute("DELETE FROM status WHERE received_ts<?", old)
            con.execute("DELETE FROM commands WHERE ts<?", old)


def reading(row: sqlite3.Row) -> dict[str, Any]:
    out = {k: row[k] for k in ("received_ts", "device_ts", *READING_FIELDS)}
    out["ts"] = int(row["device_ts"] or 0)
    out["muted"] = bool(out["muted"])
    out["moved"] = None if out["moved"] is None else bool(out["moved"])
    return out
