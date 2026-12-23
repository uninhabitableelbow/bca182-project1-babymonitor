"""SQLite storage (WAL). One connection, one lock, short transactions."""
from __future__ import annotations

import sqlite3
import threading
from collections.abc import Iterator
from contextlib import contextmanager
from pathlib import Path
from typing import Any

SCHEMA = """
CREATE TABLE IF NOT EXISTS meta(key TEXT PRIMARY KEY, value TEXT NOT NULL) WITHOUT ROWID;
CREATE TABLE IF NOT EXISTS replay(kind TEXT PRIMARY KEY, boot INTEGER NOT NULL, seq INTEGER NOT NULL) WITHOUT ROWID;
CREATE TABLE IF NOT EXISTS readings(
  id INTEGER PRIMARY KEY, received_ts REAL NOT NULL, device_ts REAL, boot INTEGER NOT NULL, seq INTEGER NOT NULL,
  temp_c REAL, rh REAL, lux REAL, prox REAL, tilt_deg REAL, moved INTEGER, cry_p REAL, cry TEXT NOT NULL,
  alarm TEXT NOT NULL, muted INTEGER NOT NULL, rssi INTEGER, up_s INTEGER, heap_min INTEGER, faults INTEGER NOT NULL);
CREATE INDEX IF NOT EXISTS readings_ts ON readings(received_ts);
CREATE TABLE IF NOT EXISTS events(
  id INTEGER PRIMARY KEY AUTOINCREMENT, epoch INTEGER NOT NULL, device_event_id TEXT, source TEXT NOT NULL,
  type TEXT NOT NULL, value REAL, device_ts REAL, device_ts_source TEXT NOT NULL, age_s REAL, late INTEGER NOT NULL,
  received_ts REAL NOT NULL, UNIQUE(epoch, device_event_id));
CREATE INDEX IF NOT EXISTS events_ts ON events(received_ts);
CREATE TABLE IF NOT EXISTS status(
  id INTEGER PRIMARY KEY, received_ts REAL NOT NULL, state TEXT NOT NULL, fw TEXT, boot INTEGER, signed INTEGER NOT NULL);
CREATE TABLE IF NOT EXISTS alerts(
  id INTEGER PRIMARY KEY REFERENCES events(id) ON DELETE CASCADE, type TEXT NOT NULL, raised_ts REAL NOT NULL,
  acked_ts REAL, acked_by TEXT, shown_ts REAL, shown_received_ts REAL);
CREATE INDEX IF NOT EXISTS alerts_open ON alerts(acked_ts, id);
CREATE TABLE IF NOT EXISTS acks(
  id INTEGER PRIMARY KEY, alert_id INTEGER NOT NULL REFERENCES alerts(id) ON DELETE CASCADE,
  acked_by TEXT NOT NULL, ts REAL NOT NULL, source TEXT NOT NULL);
CREATE TABLE IF NOT EXISTS commands(
  cid TEXT PRIMARY KEY, n INTEGER NOT NULL UNIQUE, ts REAL NOT NULL, cmd TEXT NOT NULL, args TEXT NOT NULL,
  sent INTEGER NOT NULL DEFAULT 0, reply_ts REAL, ok INTEGER, err TEXT);
CREATE TABLE IF NOT EXISTS rejects(reason TEXT PRIMARY KEY, count INTEGER NOT NULL, last_ts REAL NOT NULL) WITHOUT ROWID;
"""


class Database:
    def __init__(self, path: Path, device_id: str, busy_s: float = 2.0) -> None:
        path.parent.mkdir(parents=True, exist_ok=True)
        self._lock = threading.RLock()
        self._con = sqlite3.connect(path, timeout=busy_s, isolation_level=None, check_same_thread=False)
        self._con.row_factory = sqlite3.Row
        self._con.execute("PRAGMA journal_mode=WAL")
        self._con.execute("PRAGMA synchronous=FULL")
        self._con.execute("PRAGMA foreign_keys=ON")
        self._con.executescript(f"BEGIN;{SCHEMA}COMMIT;")  # one disk sync, not twelve
        owner = self.get_meta("device_id")
        if owner is None:
            self.set_meta("device_id", device_id)
        elif owner != device_id:
            self._con.close()
            raise RuntimeError(f"{path.name} belongs to device {owner!r}, not {device_id!r}")

    @contextmanager
    def tx(self) -> Iterator[sqlite3.Connection]:
        """Write transaction. Everything inside is saved together or not at all."""
        with self._lock:
            self._con.execute("BEGIN IMMEDIATE")
            try:
                yield self._con
                self._con.execute("COMMIT")
            except BaseException:
                if self._con.in_transaction:
                    self._con.execute("ROLLBACK")
                raise

    def all(self, sql: str, args: tuple[Any, ...] = ()) -> list[sqlite3.Row]:
        with self._lock:
            return self._con.execute(sql, args).fetchall()

    def one(self, sql: str, args: tuple[Any, ...] = ()) -> sqlite3.Row | None:
        with self._lock:
            return self._con.execute(sql, args).fetchone()

    def get_meta(self, key: str) -> str | None:
        row = self.one("SELECT value FROM meta WHERE key=?", (key,))
        return row[0] if row else None

    def set_meta(self, key: str, value: str) -> None:
        with self._lock:
            self._con.execute(
                "INSERT INTO meta VALUES(?,?) ON CONFLICT(key) DO UPDATE SET value=excluded.value", (key, value))

    def close(self) -> None:
        with self._lock:
            self._con.close()
