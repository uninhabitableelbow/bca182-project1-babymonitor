from __future__ import annotations

import itertools
import time
from pathlib import Path

import pytest
from simulator import BASE, SIM_ID, seal

from app.config import Config
from app.db import Database
from app.monitor import Monitor

KEY = bytes(range(32))  # test-only key
TOKEN = "test-token-0123456789abcdef"
T0 = 1_800_000_000.0


class Clock:
    def __init__(self) -> None:
        self.now = T0

    def __call__(self) -> float:
        return self.now


class Rig:
    """A Monitor with a fake clock and a fake MQTT connection. All data is synthetic."""

    def __init__(self, tmp: Path, **settings) -> None:
        self.cfg = Config(db_path=tmp / "unit-SIMULATED.db", device_id=SIM_ID, hmac_key=KEY, api_token=TOKEN,
                          db_busy_s=0.05, cmd_wait_s=0.1, **settings)
        self.db = Database(self.cfg.db_path, SIM_ID, self.cfg.db_busy_s)
        self.clock = Clock()
        self.mon = Monitor(self.cfg, self.db, self.clock)
        self.sent: list[tuple[str, bytes]] = []
        self.pushed: list[tuple[str, dict | None]] = []
        self.broker_up = True
        self.ids = itertools.count(1)
        self.seq = itertools.count(1)
        self.mon.publish = self.publish
        self.mon.notify = lambda kind, data: self.pushed.append((kind, data))

    def publish(self, topic: str, payload: bytes) -> bool:
        if self.broker_up:
            self.sent.append((topic, payload))
        return self.broker_up

    def raw(self, kind: str, body: dict, retain: bool = False) -> bytes:
        payload = seal(KEY, BASE + kind, body)
        self.mon.on_message(BASE + kind, payload, retain)
        return payload

    def telemetry(self, **changes) -> dict:
        body = {"v": 1, "boot": 3, "seq": next(self.seq), "ts": int(self.clock.now), "temp_c": 29.4, "rh": 74.1, "lux": 12.3,
                "prox": 4, "tilt_deg": 1.2, "moved": False, "cry_p": 0.03, "cry": "none", "alarm": "none",
                "muted": False, "rssi": -60, "up_s": 900, "heap_min": 16000, "faults": 0} | changes
        self.raw("telemetry", body)
        return body

    def event(self, kind: str, **changes) -> dict:
        body = {"v": 1, "boot": 3, "seq": next(self.seq), "ts": int(self.clock.now), "id": f"3-{next(self.ids)}",
                "type": kind, "value": 0.91, "age_s": 0} | changes
        self.raw("event", body)
        return body

    def alerts(self) -> list[str]:
        return [data["type"] for kind, data in self.pushed if kind == "alert"]

    def count(self, table: str) -> int:
        return self.db.one(f"SELECT COUNT(*) FROM {table}")[0]

    def rejects(self) -> dict[str, int]:
        return {r["reason"]: r["count"] for r in self.db.all("SELECT * FROM rejects")}


@pytest.fixture
def rig(tmp_path):
    r = Rig(tmp_path)
    yield r
    r.db.close()


def wait_for(check, timeout: float = 15.0, what: str = "condition"):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        value = check()
        if value:
            return value
        time.sleep(0.05)
    raise AssertionError(f"timed out waiting for {what}")
