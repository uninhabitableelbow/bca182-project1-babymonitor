from __future__ import annotations

import json
import sqlite3
import threading
import time

import httpx
import pytest
import uvicorn
from conftest import TOKEN, wait_for
from fastapi.testclient import TestClient

from app.api import create_app

AUTH = {"Authorization": f"Bearer {TOKEN}"}


class FakeLink:
    ready = True

    def start(self): ...
    def stop(self): ...


@pytest.fixture
def api(rig):
    app = create_app(rig.cfg, rig.mon, FakeLink())
    rig.mon.notify = lambda kind, data: rig.pushed.append((kind, data))
    return TestClient(app, headers=AUTH, raise_server_exceptions=False)


ROUTES = [("GET", "state"), ("GET", "events"), ("GET", "readings"), ("GET", "limits"), ("PUT", "limits"), ("POST", "mute"),
          ("POST", "test"), ("POST", "alerts/1/ack"), ("POST", "alerts/1/shown"), ("GET", "stream")]


@pytest.mark.parametrize(("method", "path"), ROUTES)
@pytest.mark.parametrize("header", ["", "Bearer", "Bearer wrong", f"Basic {TOKEN}", f"Bearer {TOKEN}x"])
def test_every_route_needs_the_token(api, method, path, header):
    r = api.request(method, f"/api/v1/{path}", headers={"Authorization": header})
    assert r.status_code == 401
    assert isinstance(r.json()["detail"], str)


def test_health_and_no_public_docs(api):
    r = api.get("/health", headers={"Authorization": ""})
    assert (r.status_code, r.json()) == (200, {"ok": True, "broker": True, "db": True})
    assert api.get("/docs").status_code == api.get("/openapi.json").status_code == 404


def test_state_matches_the_contract(rig, api):
    rig.telemetry()
    rig.event("cry_start")
    s = api.get("/api/v1/state").json()
    assert set(s) == {"server_time", "device", "reading", "active_alerts", "limits"}
    assert set(s["device"]) == {"online", "last_seen", "age_s", "stale", "fw"}
    assert {"boot", "seq", "ts", "temp_c", "rh", "lux", "prox", "tilt_deg", "moved", "cry_p", "cry", "alarm", "muted", "rssi",
            "up_s", "heap_min", "faults"} <= set(s["reading"])
    assert set(s["limits"]) == {"temp_lo", "temp_hi", "rh_lo", "rh_hi", "cry_thr"}
    assert s["active_alerts"][0]["type"] == "cry_start"


def test_events_pagination_and_filters(rig, api):
    for i in range(7):
        rig.clock.now += 1
        rig.event("cry_start" if i % 2 else "temp_high")
    seen, before = [], None
    while True:
        page = api.get("/api/v1/events", params={"limit": 3} | ({"before_id": before} if before else {})).json()
        seen += [e["id"] for e in page["items"]]
        before = page["next_before_id"]
        if before is None:
            break
    assert seen == [7, 6, 5, 4, 3, 2, 1]
    get = lambda **p: [e["id"] for e in api.get("/api/v1/events", params=p).json()["items"]]  # noqa: E731
    assert get(type="cry_start") == [6, 4, 2]
    assert get(q="cry") == get(q="CRY start") == [6, 4, 2]
    assert get(q="3-7") == [7]
    assert get(q="%") == get(q="' OR 1=1 --") == []
    assert get(**{"from": rig.clock.now - 1}) == [7, 6]
    assert get(to=rig.clock.now - 5) == [2, 1]
    assert set(api.get("/api/v1/events").json()["items"][0]) == {
        "id", "device_event_id", "type", "value", "device_ts", "received_ts", "acked_ts", "acked_by"}


def test_readings_returns_the_newest_in_time_order(rig, api):
    for i in range(5):
        rig.clock.now += 5
        rig.telemetry(temp_c=20 + i)
    assert [r["temp_c"] for r in api.get("/api/v1/readings?limit=3").json()["items"]] == [22, 23, 24]


@pytest.mark.parametrize("query", ["limit=0", "limit=201", "limit=x", "before_id=0", "from=nan", "to=-1", "before_id=1e99"])
def test_bad_queries(api, query):
    r = api.get(f"/api/v1/events?{query}")
    assert r.status_code == 422
    assert isinstance(r.json()["detail"], str)


def test_ack_flow(rig, api):
    rig.telemetry()
    rig.event("cry_start")
    r = api.post("/api/v1/alerts/1/ack", json={"by": "caregiver"})
    assert r.status_code == 200
    assert r.json()["acked_by"] == "caregiver"
    assert r.json()["acked_ts"] == rig.clock.now
    rig.clock.now += 5
    assert api.post("/api/v1/alerts/1/ack", json={"by": "other"}).json() == r.json()  # the first one counts
    assert b'"cmd":"ack"' in rig.sent[0][1]
    assert len(rig.sent) == 1
    assert rig.count("acks") == 1
    assert api.get("/api/v1/state").json()["active_alerts"] == []
    assert api.post("/api/v1/alerts/99/ack", json={"by": "x"}).status_code == 404
    assert api.post("/api/v1/alerts/1/ack", json={"by": "a\nb"}).status_code == 422
    assert api.post("/api/v1/alerts/1/ack", json={"by": "x" * 41}).status_code == 422


def test_ack_is_saved_when_the_board_is_offline(rig, api):
    rig.event("cry_start")
    assert api.post("/api/v1/alerts/1/ack", json={"by": "caregiver"}).json()["acked_ts"]
    assert rig.sent == []


def test_shown(rig, api):
    rig.event("cry_start")
    assert api.post("/api/v1/alerts/1/shown", json={"shown_ts": rig.clock.now + 0.5}).status_code == 200
    api.post("/api/v1/alerts/1/shown", json={"shown_ts": rig.clock.now + 50})
    assert rig.db.one("SELECT shown_ts FROM alerts")[0] == rig.clock.now + 0.5
    assert api.post("/api/v1/alerts/1/shown", json={"shown_ts": 5}).status_code == 422
    assert api.post("/api/v1/alerts/9/shown", json={"shown_ts": rig.clock.now}).status_code == 404


def test_limits(rig, api):
    assert api.put("/api/v1/limits", json={"temp_hi": 30}).json()["temp_hi"] == 30
    assert api.get("/api/v1/limits").json()["temp_hi"] == 30
    for bad in ({"temp_lo": 31}, {"temp_lo": 28.5}, {"rh_lo": 81},
                {"rh_lo": 90, "rh_hi": 80}, {"cry_thr": 2}, {"extra": 1}, {"temp_hi": "x"}):
        assert api.put("/api/v1/limits", json=bad).status_code == 422
    assert api.get("/api/v1/limits").json()["temp_lo"] == 18


def test_mute_and_test_commands(rig, api):
    r = api.post("/api/v1/mute", json={"seconds": 300})
    assert r.status_code == 503
    assert "offline" in r.json()["detail"]
    rig.telemetry()
    r = api.post("/api/v1/mute", json={"seconds": 300}).json()
    assert (r["sent"], r["confirmed"]) == (True, False)
    rig.broker_up = False
    r = api.post("/api/v1/test")
    assert r.status_code == 503
    assert "broker" in r.json()["detail"]
    assert api.post("/api/v1/mute", json={"seconds": 3601}).status_code == 422


def test_locked_database_gives_503(rig, api):
    rig.event("cry_start")
    other = sqlite3.connect(rig.cfg.db_path, isolation_level=None)
    other.execute("BEGIN IMMEDIATE")
    r = api.post("/api/v1/alerts/1/ack", json={"by": "x"})
    assert r.status_code == 503
    assert "busy" in r.json()["detail"]
    assert api.get("/api/v1/state").status_code == 200  # WAL: reading still works
    other.close()
    assert api.post("/api/v1/alerts/1/ack", json={"by": "x"}).status_code == 200


def test_large_body_is_refused(api):
    assert api.post("/api/v1/mute", content=b"x" * 5000).status_code == 413
    assert api.post("/api/v1/mute", content=iter([b"x"])).status_code == 413


@pytest.fixture
def live(rig):
    """A real HTTP server (localhost only), because a test client cannot read an endless stream."""
    app = create_app(rig.cfg, rig.mon, FakeLink())
    server = uvicorn.Server(uvicorn.Config(app, host="127.0.0.1", port=0, log_level="error", timeout_graceful_shutdown=1))
    thread = threading.Thread(target=server.run)
    thread.start()
    wait_for(lambda: server.started, what="server")
    yield f"http://127.0.0.1:{server.servers[0].sockets[0].getsockname()[1]}"
    server.should_exit = True
    thread.join(10)


def read_events(response):
    event, event_id = None, None
    for line in response.iter_lines():
        if line.startswith("event: "):
            event = line[7:]
        elif line.startswith("id: "):
            event_id = int(line[4:])
        elif line.startswith("data: "):
            yield event, event_id, json.loads(line[6:])
            event_id = None


def test_stream_state_alert_heartbeat_and_catch_up(rig, live):
    with httpx.Client(base_url=live, headers=AUTH, timeout=15) as http:
        with http.stream("GET", "/api/v1/stream") as r:
            assert r.headers["content-type"].startswith("text/event-stream")
            events = read_events(r)
            assert next(events)[0] == "state"
            rig.event("cry_start")
            name, event_id, data = next(events)
            assert (name, event_id, data["type"]) == ("alert", 1, "cry_start")
            assert {"id", "type", "value", "device_ts", "received_ts"} <= set(data)
            name, _, data = next(events)
            assert (name, len(data["active_alerts"])) == ("state", 1)
            start = time.monotonic()
            assert next(events)[0] == "state"  # nothing changed: heartbeat
            assert 5 < time.monotonic() - start < 10
        rig.event("temp_high")  # while the app is disconnected
        with http.stream("GET", "/api/v1/stream", headers={"Last-Event-ID": "1"}) as r:
            events = read_events(r)
            name, event_id, data = next(events)
            assert (name, event_id, data["type"]) == ("alert", 2, "temp_high")
            assert next(events)[0] == "state"
