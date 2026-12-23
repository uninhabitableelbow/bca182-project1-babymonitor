"""SIMULATED board, for tests on this PC only. Its data is synthetic and is not evidence.

Safety: the device id is fixed to "babymon-01-sim". The real broker's ACL has no rule for that topic, the real
backend does not subscribe to it, and the backend refuses to mix "-sim" with the real database.
It has its own HMAC code on purpose, so a mistake in app/wire.py is not hidden.
"""
from __future__ import annotations

import hashlib
import hmac
import json
import threading
import time
from typing import Any

import paho.mqtt.client as mqtt

SIM_ID = "babymon-01-sim"
BASE = f"bca182/p1/{SIM_ID}/"


def seal(key: bytes, topic: str, body: dict[str, Any]) -> bytes:
    text = json.dumps(body, separators=(",", ":")).encode()
    return text + b"\n" + hmac.new(key, topic.encode() + b"\n" + text, hashlib.sha256).hexdigest().encode()


class SimBoard:
    def __init__(self, key: bytes, user: str, password: str, port: int, boot: int = 1, clock_set: bool = False) -> None:
        if port == 1883:
            raise ValueError("the simulator must not use the real broker port")
        self.key, self.boot, self.seq, self.event_no, self.last_n = key, boot, 0, 0, 0
        self.clock_set, self.muted, self.alarm = clock_set, False, "none"
        self.commands: list[dict[str, Any]] = []
        self.refused = 0
        self.connected = threading.Event()
        self._lock = threading.Lock()
        self.port = port
        self.client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=f"{SIM_ID}-SIMULATED")
        self.client.username_pw_set(user, password)
        self.client.will_set(BASE + "status", b'{"state":"offline"}', qos=1, retain=True)
        self.client.reconnect_delay_set(1, 2)
        self.client.on_connect = self._on_connect
        self.client.on_disconnect = lambda *_a: self.connected.clear()
        self.client.on_message = self._on_command

    def start(self) -> None:
        self.client.connect_async("127.0.0.1", self.port, keepalive=5)
        self.client.loop_start()

    def stop(self, crash: bool = False) -> None:
        if crash:
            self.client.loop_stop()
            self.client.socket().close()
        else:
            self.client.disconnect()
            self.client.loop_stop()

    def send(self, kind: str, qos: int = 0, retain: bool = False, **fields: Any) -> bytes:
        with self._lock:
            self.seq += 1
            payload = seal(self.key, BASE + kind, {"v": 1, "boot": self.boot, "seq": self.seq, **fields})
            self.client.publish(BASE + kind, payload, qos=qos, retain=retain)
        return payload

    def telemetry(self, **changes: Any) -> bytes:
        fields = {"ts": int(time.time()) if self.clock_set else 0, "temp_c": 29.4, "rh": 74.1, "lux": 12.3, "prox": 4,
                  "tilt_deg": 1.2, "moved": False, "cry_p": 0.03, "cry": "none", "alarm": self.alarm, "muted": self.muted,
                  "rssi": -60, "up_s": 900, "heap_min": 16000, "faults": 0 if self.clock_set else 32}
        return self.send("telemetry", **(fields | changes))

    def event(self, kind: str, value: float | None = None, age_s: int = 0) -> str:
        self.event_no += 1
        event_id = f"{self.boot}-{self.event_no}"
        ts = int(time.time()) - age_s if self.clock_set else 0
        self.send("event", qos=1, ts=ts, id=event_id, type=kind, value=value, age_s=age_s)
        return event_id

    def _on_connect(self, client: mqtt.Client, _u: Any, _f: Any, reason: Any, _p: Any) -> None:
        if not reason.is_failure:
            client.subscribe(BASE + "cmd", 1)
            self.send("status", qos=1, retain=True, state="online", fw="SIMULATED")
            self.connected.set()

    def _on_command(self, _c: mqtt.Client, _u: Any, msg: mqtt.MQTTMessage) -> None:
        text, _, mac = msg.payload.rpartition(b"\n")
        good = hmac.new(self.key, msg.topic.encode() + b"\n" + text, hashlib.sha256).hexdigest().encode()
        if mac != good:
            self.refused += 1
            return
        cmd = json.loads(text)
        if cmd["n"] <= self.last_n:
            self.refused += 1
            return
        self.last_n = cmd["n"]
        self.commands.append(cmd)
        if cmd["cmd"] == "time":
            self.clock_set = True
        elif cmd["cmd"] == "mute":
            self.muted = cmd["seconds"] > 0
        self.send("cmd_ack", qos=1, cid=cmd["cid"], ok=True, err="", alarm=self.alarm, muted=self.muted)
        if cmd["cmd"] == "test":
            self.event("test")
