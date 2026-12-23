"""End-to-end on localhost: real Mosquitto process, real HTTPS service process, SIMULATED board.

Everything runs with its own random secrets, its own ports and a *SIMULATED* database in a temporary folder.
"""
from __future__ import annotations

import configparser
import os
import socket
import subprocess
import sys
import threading
import time
from pathlib import Path

import ssl

import httpx
import init_secrets
import make_broker_config
import make_tls
import paho.mqtt.client as mqtt
import pytest
from conftest import wait_for
from simulator import BASE, SIM_ID, SimBoard, seal
from test_api import read_events

BACKEND = Path(__file__).resolve().parent.parent
MOSQUITTO = make_broker_config.MOSQUITTO
pytestmark = pytest.mark.skipif(not (MOSQUITTO / "mosquitto.exe").exists(), reason="Mosquitto is not unpacked")


def free_port() -> int:
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


class System:
    def __init__(self, tmp: Path) -> None:
        self.dir, self.mqtt_port, self.api_port = tmp, free_port(), free_port()
        init_secrets.update(directory=tmp)
        self.ini = configparser.ConfigParser(interpolation=None)
        self.ini.read(tmp / "secrets.ini")
        make_tls.ensure(tmp)
        self.conf = make_broker_config.build(tmp, self.mqtt_port, "127.0.0.1", SIM_ID)
        self.broker: subprocess.Popen | None = None
        self.api: subprocess.Popen | None = None
        m = self.ini["mqtt"]
        self.board = SimBoard(bytes.fromhex(self.ini["p1"]["hmac_key_hex"]), m["p1_device_user"], m["p1_device_pass"],
                              self.mqtt_port)
        trust = ssl.create_default_context(cafile=tmp / "tls" / "ca.crt")
        self.http = httpx.Client(base_url=f"https://127.0.0.1:{self.api_port}", verify=trust, timeout=10,
                                 headers={"Authorization": f"Bearer {self.ini['p1']['api_token']}"})

    def _spawn(self, name: str, args: list, **kw) -> subprocess.Popen:
        with (self.dir / f"{name}.log").open("ab") as log:
            return subprocess.Popen(args, stdout=log, stderr=log, stdin=subprocess.DEVNULL,
                                    creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0), **kw)

    def start_broker(self) -> None:
        self.broker = self._spawn("broker", [MOSQUITTO / "mosquitto.exe", "-c", self.conf])

        def listening() -> bool:
            with socket.socket() as s:
                return s.connect_ex(("127.0.0.1", self.mqtt_port)) == 0
        wait_for(listening, 30, "broker")

    def stop_broker(self) -> None:
        subprocess.run([MOSQUITTO / "mosquitto_signal.exe", "-p", str(self.broker.pid), "shutdown"], check=True, timeout=20)
        self.broker.wait(20)

    def start_api(self) -> None:
        env = os.environ | {"BCA182_SECRETS_DIR": str(self.dir), "P1_DEVICE_ID": SIM_ID, "P1_MQTT_PORT": str(self.mqtt_port),
                            "P1_API_HOST": "127.0.0.1", "P1_API_PORT": str(self.api_port)}
        # The base interpreter plus PYTHONPATH: a venv launcher would hide the real pid.
        env["PYTHONPATH"] = os.pathsep.join(p for p in sys.path if "site-packages" in p)
        self.api = self._spawn("api", [sys._base_executable, "-m", "app"], cwd=BACKEND, env=env)
        wait_for(lambda: self.health().get("ok"), 60, "backend")

    def stop_api(self) -> None:
        self.api.kill()
        self.api.wait(20)

    def health(self) -> dict:
        try:
            return self.http.get("/health").json()
        except httpx.HTTPError:
            return {}

    def get(self, path: str) -> dict:
        r = self.http.get(f"/api/v1/{path}")
        r.raise_for_status()
        return r.json()

    def event_types(self) -> list[str]:
        return [e["type"] for e in self.get("events")["items"]]

    def close(self) -> None:
        self.http.close()
        self.board.client.loop_stop()
        for process in (self.api, self.broker):
            if process and process.poll() is None:
                process.kill()
                process.wait(20)


@pytest.fixture(scope="module")
def system(tmp_path_factory):
    s = System(tmp_path_factory.mktemp("e2e"))
    try:
        s.start_broker()
        s.start_api()
        s.board.start()
        wait_for(s.board.connected.is_set, 20, "simulated board")
        yield s
    finally:
        s.close()


def test_1_telemetry_and_time_command(system):
    system.board.telemetry()
    wait_for(lambda: system.get("state")["device"]["online"], what="online")
    state = system.get("state")
    assert state["reading"]["temp_c"] == 29.4
    assert state["device"]["fw"] == "SIMULATED"
    wait_for(lambda: [c["cmd"] for c in system.board.commands] == ["time"], what="time command")


def test_2_cry_alert_reaches_a_stream_client_and_ack_reaches_the_board(system):
    got: list[dict] = []

    def listen() -> None:
        with system.http.stream("GET", "/api/v1/stream", timeout=30) as r:
            for name, _, data in read_events(r):
                got.append({"event": name, "at": time.time(), **data})
                if name == "alert":
                    return
    thread = threading.Thread(target=listen)
    thread.start()
    wait_for(lambda: got, what="first state event")
    system.board.telemetry(cry="crying", cry_p=0.93)
    system.board.event("cry_start", 0.93)
    thread.join(20)
    alert = got[-1]
    assert (alert["event"], alert["type"]) == ("alert", "cry_start")
    print(f"PC-only, SIMULATED: backend receive -> stream client {alert['at'] - alert['received_ts']:.3f} s")
    acked = system.http.post(f"/api/v1/alerts/{alert['id']}/ack", json={"by": "caregiver"})
    assert acked.json()["acked_by"] == "caregiver"
    wait_for(lambda: system.board.commands[-1]["cmd"] == "ack", what="ack command")


def test_3_mute_and_test_are_confirmed_by_the_board(system):
    system.board.telemetry()
    assert system.http.post("/api/v1/mute", json={"seconds": 60}).json()["confirmed"]
    assert system.board.muted
    assert system.http.post("/api/v1/test").json()["ok"]
    wait_for(lambda: "test" in system.event_types(), what="test event")
    assert system.board.refused == 0


def mqtt_client(system, user: str, password: str, client_id: str) -> tuple[mqtt.Client, list, list]:
    c = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=client_id, protocol=mqtt.MQTTv5)
    codes, results = [], []
    if user:
        c.username_pw_set(user, password)
    c.on_connect = lambda _c, _u, _f, rc, _p: codes.append(rc)
    c.on_publish = lambda _c, _u, _m, rc, _p: results.append(rc)
    c.on_subscribe = lambda _c, _u, _m, rcs, _p: results.extend(rcs)
    c.connect("127.0.0.1", system.mqtt_port)
    c.loop_start()
    wait_for(lambda: codes, what="connect answer")
    return c, codes, results


def test_4_broker_refuses_wrong_users_and_topics(system):
    m = system.ini["mqtt"]
    for user, password in (("", ""), (m["p1_device_user"], "wrong")):
        c, codes, _ = mqtt_client(system, user, password, "intruder")
        c.loop_stop()
        assert codes[0].is_failure
    real = "bca182/p1/babymon-01/"
    for who, denied, allowed in (("device", (BASE + "cmd", real + "telemetry"), BASE + "event"),
                                 ("backend", (BASE + "event", real + "cmd"), BASE + "cmd")):
        c, codes, results = mqtt_client(system, m[f"p1_{who}_user"], m[f"p1_{who}_pass"], f"acl-{who}")
        assert not codes[0].is_failure
        for i, topic in enumerate((*denied, allowed)):
            c.publish(topic, b"x", qos=1)
            wait_for(lambda n=i, r=results: len(r) > n, what="publish answer")
        assert [r.is_failure for r in results] == [True, True, False], (who, results)
        c.disconnect()
        c.loop_stop()


def test_5_forged_and_replayed_messages(system):
    n = len(system.get("events")["items"])
    body = {"v": 1, "boot": 99, "seq": 1, "ts": 0, "id": "99-1", "type": "cry_start", "value": 1, "age_s": 0}
    system.board.client.publish(BASE + "event", seal(b"\0" * 32, BASE + "event", body), qos=1)
    old = system.board.telemetry()
    system.board.telemetry()
    system.board.client.publish(BASE + "telemetry", old)
    system.board.event("dark")
    wait_for(lambda: system.event_types()[0] == "dark", what="marker event")
    assert len(system.get("events")["items"]) == n + 1
    log = (system.dir / "api.log").read_text()
    assert "rejected message: bad_hmac" in log
    assert "rejected message: replay" in log


def test_6_events_sent_while_the_backend_is_down_are_not_lost(system):
    system.stop_api()
    lost = system.board.event("temp_high", 35.0)
    time.sleep(1)
    system.start_api()
    item = wait_for(lambda: [e for e in system.get("events")["items"] if e["device_event_id"] == lost], what="queued event")[0]
    assert item["type"] == "temp_high"


def test_7_broker_down_and_up(system):
    system.board.telemetry()
    wait_for(lambda: system.get("state")["device"]["online"], what="online")
    system.stop_broker()
    wait_for(lambda: system.health() == {"ok": False, "broker": False, "db": True}, what="health shows broker down")
    assert system.http.get("/health").status_code == 503
    r = system.http.post("/api/v1/test")
    assert r.status_code == 503
    assert system.get("state")["reading"]["temp_c"] == 29.4  # history is still available
    system.start_broker()
    wait_for(lambda: system.health().get("ok"), 30, "backend reconnected")
    wait_for(system.board.connected.is_set, 30, "board reconnected")
    system.board.telemetry(temp_c=25.0)
    wait_for(lambda: system.get("state")["reading"]["temp_c"] == 25.0, what="telemetry after recovery")


def test_8_crashed_board_becomes_a_fault(system):
    system.board.telemetry()
    wait_for(lambda: system.get("state")["device"]["online"], what="online")
    system.board.stop(crash=True)
    state = wait_for(lambda: (s := system.get("state")) and not s["device"]["online"] and s, 30, "offline")
    assert "device_offline" in [a["type"] for a in state["active_alerts"]]


def test_9_secrets_do_not_appear_in_logs(system):
    text = "".join((system.dir / f"{n}.log").read_text() for n in ("api", "broker"))
    for section, key in (("mqtt", "p1_device_pass"), ("mqtt", "p1_backend_pass"), ("p1", "hmac_key_hex"), ("p1", "api_token")):
        assert system.ini[section][key] not in text
    assert "babymonitor-SIMULATED.db" in text
