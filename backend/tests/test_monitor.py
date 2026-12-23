from __future__ import annotations

import json
import sqlite3

import pytest
from conftest import KEY, T0
from new_device_epoch import reset
from simulator import BASE, SIM_ID, seal

from app import wire
from app.config import Config
from app.db import Database


# ---- message format ----
def test_hmac_known_vector():
    """Fixed vector, computed with openssl. The firmware can use the same one."""
    topic = "bca182/p1/babymon-01/event"
    body = {"v": 1, "boot": 3, "seq": 121, "ts": 0, "id": "3-17", "type": "cry_start", "value": 0.91, "age_s": 0}
    payload = wire.sign(KEY, topic, body)
    assert payload == (b'{"v":1,"boot":3,"seq":121,"ts":0,"id":"3-17","type":"cry_start","value":0.91,"age_s":0}\n'
                       b"3e04708758d4c507e120ce31db0a25d7203ae853c0f7b3d0afc3d57a35122e59")
    assert wire.verify(KEY, topic, payload) == body


@pytest.mark.parametrize("damage", [
    lambda p: p[:-1] + (b"0" if p[-1:] != b"0" else b"1"),
    lambda p: p.replace(b"29.4", b"19.4"),
    lambda p: p.rpartition(b"\n")[0],
    lambda p: p.rpartition(b"\n")[0] + b"\n",
    lambda p: p[:-64] + p[-64:].upper().replace(b"0", b"A"),
    lambda _p: b"",
    lambda _p: b"\xff\xfe\n" + b"0" * 64,
    lambda p: b" " * 600 + p,
])
def test_forged_messages_are_dropped_and_counted(rig, damage):
    body = {"temp_c": 29.4}
    rig.mon.on_message(BASE + "telemetry", damage(seal(KEY, BASE + "telemetry", body)))
    assert rig.count("readings") == 0
    assert sum(rig.rejects().values()) == 1


def test_message_signed_for_another_topic_is_dropped(rig):
    rig.mon.on_message(BASE + "event", seal(KEY, BASE + "telemetry", {"v": 1}))
    assert rig.rejects() == {"bad_hmac": 1}


@pytest.mark.parametrize("changes", [
    {"v": 2}, {"boot": -1}, {"seq": "5"}, {"ts": None}, {"temp_c": 900}, {"temp_c": "29"}, {"temp_c": True}, {"rh": 101},
    {"lux": -1}, {"prox": -1}, {"tilt_deg": 181}, {"moved": 1}, {"cry_p": 1.1}, {"cry": "maybe"}, {"alarm": "<b>"},
    {"muted": None}, {"rssi": -200}, {"up_s": -1}, {"heap_min": 1.5}, {"faults": 70000},
])
def test_bad_telemetry_field_is_dropped(rig, changes):
    rig.telemetry(**changes)
    assert rig.count("readings") == 0
    assert rig.rejects() == {"bad_field": 1}
    assert not rig.mon.is_online()


@pytest.mark.parametrize("changes", [{"type": "hack"}, {"id": "a b"}, {"id": ""}, {"value": "x"}, {"age_s": -1}])
def test_bad_event_field_is_dropped(rig, changes):
    rig.event("cry_start", **changes)
    assert rig.count("events") == 0
    assert rig.rejects() == {"bad_field": 1}


@pytest.mark.parametrize("text", [b"[]", b"1", b"{", b'{"v":NaN}', b"[" * 400])
def test_signed_but_malformed_json(rig, text):
    topic = BASE + "telemetry"
    rig.mon.on_message(topic, text + b"\n" + wire._mac(KEY, topic, text))
    assert rig.rejects() == {"bad_json": 1}


def test_null_sensor_values_are_accepted(rig):
    rig.telemetry(temp_c=None, rh=None, lux=None, prox=None, tilt_deg=None, moved=None, cry_p=None, rssi=None, faults=15)
    reading = rig.mon.state()["reading"]
    assert reading["temp_c"] is None
    assert reading["faults"] == 15


# ---- replay ----
def test_replay_is_dropped(rig):
    first = rig.telemetry()
    rig.raw("telemetry", first)
    rig.raw("telemetry", first | {"seq": 0})
    rig.raw("telemetry", first | {"boot": 2, "seq": 999})
    assert rig.count("readings") == 1
    assert rig.rejects() == {"replay": 3}
    rig.raw("telemetry", first | {"boot": 4, "seq": 1})
    assert rig.count("readings") == 2


def test_replay_state_survives_a_restart(rig):
    first = rig.telemetry()
    rig.db.close()
    rig.db = rig.mon.db = Database(rig.cfg.db_path, SIM_ID, 0.05)
    rig.raw("telemetry", first)
    assert rig.count("readings") == 1


def test_event_resent_after_newer_telemetry_is_kept(rig):
    rig.telemetry(seq=50)
    rig.event("cry_start", seq=49)
    assert rig.alerts() == ["cry_start"]


def test_new_epoch_accepts_an_erased_board(rig):
    rig.event("cry_start", boot=9, id="9-1")
    rig.event("cry_start", boot=1, seq=1, id="9-1")
    assert rig.count("events") == 1
    assert reset(rig.db) == 1
    rig.event("cry_start", boot=1, seq=1, id="9-1")
    assert rig.count("events") == 2


# ---- events and alerts ----
def test_events_are_deduplicated_by_id(rig):
    rig.event("cry_start", id="3-17")
    rig.clock.now += 100
    rig.event("cry_start", id="3-17")
    assert rig.count("events") == 1
    assert rig.alerts() == ["cry_start"]


def test_debounce_60_s_per_type(rig):
    for step in (0, 30, 29, 1):
        rig.clock.now += step
        rig.event("temp_high")
    rig.event("hum_high")
    assert rig.alerts() == ["temp_high", "temp_high", "hum_high"]
    assert rig.count("events") == 5  # nothing is missing from the history


def test_cry_alert_rearms_after_cry_end(rig):
    rig.event("cry_start")
    rig.clock.now += 5
    rig.event("cry_start")
    assert rig.alerts() == ["cry_start"]
    rig.event("cry_end")
    rig.event("cry_start")
    assert rig.alerts() == ["cry_start"] * 2


def test_cry_alert_rearms_after_acknowledgement(rig):
    rig.event("cry_start")
    rig.mon.ack(1, "caregiver")
    rig.clock.now += 5
    rig.event("cry_start")
    assert rig.alerts() == ["cry_start"] * 2


def test_history_only_events_do_not_notify(rig):
    for kind in ("cry_end", "dark", "light", "sensor_ok", "boot", "ack_local"):
        rig.event(kind)
    assert rig.alerts() == []


@pytest.mark.parametrize(("changes", "alerts"), [
    ({"ts": 0, "age_s": 599}, 1), ({"ts": 0, "age_s": 601}, 0),
    ({"ts": int(T0) - 599}, 1), ({"ts": int(T0) - 601}, 0),
])
def test_late_events_stay_in_history_without_a_notification(rig, changes, alerts):
    rig.event("cry_start", **changes)
    row = rig.db.one("SELECT * FROM events")
    assert row["device_ts"] == T0 - (changes["age_s"] or 0) if "age_s" in changes else changes["ts"]
    assert len(rig.alerts()) == alerts
    assert row["late"] == 1 - alerts


def test_wrong_board_clock_does_not_hide_a_cry(rig):
    rig.telemetry(ts=int(T0) - 5000)
    rig.event("cry_start", ts=int(T0) - 5000)
    assert rig.alerts() == ["cry_start"]


def test_button_acknowledges_only_older_alerts(rig):
    rig.event("cry_start")
    rig.clock.now += 100
    rig.event("temp_high")
    rig.event("ack_local", ts=0, age_s=50)
    active = rig.mon.state()["active_alerts"]
    assert [a["type"] for a in active] == ["temp_high"]
    assert rig.mon.alert(1)["acked_by"] == "device button"


# ---- stale and offline ----
def test_never_seen_device_is_stale(rig):
    state = rig.mon.state()
    assert state["reading"] is None
    assert state["device"] == {"online": False, "last_seen": None, "age_s": None, "stale": True, "fw": None}


def test_silent_device_becomes_a_fault(rig):
    rig.telemetry()
    rig.clock.now += 20
    rig.mon.tick()
    assert rig.mon.state()["device"]["online"]
    rig.clock.now += 1
    rig.mon.tick()
    rig.mon.tick()
    state = rig.mon.state()
    assert state["device"]["stale"]
    assert not state["device"]["online"]
    assert rig.alerts() == ["device_offline"]
    assert [a["type"] for a in state["active_alerts"]] == ["device_offline"]
    rig.telemetry()
    assert rig.mon.is_online()
    assert [r["type"] for r in rig.db.all("SELECT type FROM events ORDER BY id")] == ["device_offline", "device_online"]


def test_last_will_marks_offline_at_once(rig):
    rig.telemetry()
    rig.mon.on_message(BASE + "status", b'{"state":"offline"}')
    assert not rig.mon.is_online()
    assert rig.alerts() == ["device_offline"]


@pytest.mark.parametrize("payload", [b'{"state":"online"}', b'{"state":"offline","x":1}'])
def test_no_other_unsigned_status_is_accepted(rig, payload):
    rig.telemetry()
    rig.mon.on_message(BASE + "status", payload)
    assert rig.mon.is_online()
    assert rig.rejects() == {"no_hmac": 1}


def test_retained_online_status_is_no_proof_of_life(rig):
    body = {"v": 1, "boot": 3, "seq": 1, "state": "online", "fw": "p1-1.0"}
    rig.raw("status", body, retain=True)
    rig.raw("status", body, retain=True)
    assert not rig.mon.is_online()
    assert rig.mon.state()["device"]["fw"] == "p1-1.0"
    assert rig.rejects() == {}


# ---- commands ----
def commands(rig):
    return [wire.verify(KEY, topic, payload) for topic, payload in rig.sent]


def test_commands_are_signed_and_n_increases(rig):
    rig.telemetry()
    rig.mon.command("test")
    rig.mon.command("mute", seconds=300)
    rig.clock.now -= 1000  # the PC clock goes back
    rig.db.set_meta("last_seen", str(rig.clock.now))
    rig.mon.command("ack")
    sent = commands(rig)
    assert [c["cmd"] for c in sent] == ["test", "mute", "ack"]
    assert sent[0]["n"] < sent[1]["n"] < sent[2]["n"]
    assert sent[1]["seconds"] == 300
    assert {topic for topic, _ in rig.sent} == {BASE + "cmd"}


def test_time_command_when_clock_is_not_set(rig):
    rig.telemetry(ts=0, faults=32)
    rig.clock.now += 5
    rig.telemetry(ts=0, faults=32)
    assert [c["cmd"] for c in commands(rig)] == ["time"]
    assert commands(rig)[0]["ts"] == int(T0)
    rig.clock.now += 30
    rig.telemetry(ts=0, faults=32)
    assert len(rig.sent) == 2


def test_limits_wait_for_an_offline_board_and_for_its_answer(rig):
    limits = {"temp_lo": 20.0, "temp_hi": 31.0, "rh_lo": 30.0, "rh_hi": 80.0, "cry_thr": 0.7}
    rig.mon.set_limits(limits)
    assert rig.sent == []
    rig.telemetry()
    assert commands(rig)[0]["cmd"] == "set_limits"
    rig.clock.now += 10
    rig.telemetry()
    assert len(rig.sent) == 2  # no answer yet: sent again
    rig.raw("cmd_ack", {"v": 1, "boot": 3, "seq": 500, "cid": commands(rig)[1]["cid"], "ok": True, "err": "",
                        "alarm": "none", "muted": False})
    rig.clock.now += 10
    rig.telemetry()
    assert len(rig.sent) == 2
    rig.telemetry(boot=4)
    assert len(rig.sent) == 3  # after a board restart


# ---- storage ----
def test_locked_database_delays_but_does_not_lose_an_event(rig):
    other = sqlite3.connect(rig.cfg.db_path, isolation_level=None)
    other.execute("BEGIN IMMEDIATE")
    rig.event("cry_start")
    rig.event("cry_end")
    assert rig.alerts() == []
    other.execute("ROLLBACK")
    other.close()
    rig.clock.now += 3
    rig.mon.tick()
    assert rig.alerts() == ["cry_start"]
    assert [tuple(r) for r in rig.db.all("SELECT type,received_ts FROM events")] == [("cry_start", T0), ("cry_end", T0)]


def test_retention(rig):
    rig.telemetry()
    rig.event("cry_start")
    rig.mon.ack(1, "caregiver")
    rig.clock.now += 15 * 86400
    rig.mon.prune()
    assert (rig.count("readings"), rig.count("events")) == (0, 1)
    rig.clock.now += 170 * 86400
    rig.mon.prune()
    assert (rig.count("events"), rig.count("alerts"), rig.count("acks")) == (0, 0, 0)


def test_simulated_and_real_data_cannot_mix(rig, tmp_path):
    good = {"hmac_key": KEY, "api_token": "x" * 30}
    with pytest.raises(ValueError, match="SIMULATED"):
        Config(db_path=tmp_path / "babymonitor.db", device_id=SIM_ID, **good)
    with pytest.raises(ValueError, match="SIMULATED"):
        Config(db_path=tmp_path / "x-SIMULATED.db", device_id="babymon-01", **good)
    with pytest.raises(RuntimeError, match="belongs to device"):
        Database(rig.cfg.db_path, "babymon-01")
    assert KEY.hex() not in repr(rig.cfg)
    assert json.dumps(repr(rig.cfg)).find("test-token") == -1
