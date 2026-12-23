from __future__ import annotations

import configparser

import init_secrets
import make_tls
import pytest
from cryptography import x509
from latency_report import report, rows


def test_latency_report_says_when_there_is_not_enough_data(rig):
    device, data = rows(rig.cfg.db_path, "cry_start", 0, 1e12)
    text = report(device, data)
    assert "NOT ENOUGH DATA: 0 complete" in text
    assert "NOT YET MEASURED" in text


def test_latency_report_numbers(rig):
    start = rig.clock.now
    for i in range(11):
        rig.clock.now = start + 100 * i
        body = rig.event("cry_start")
        rig.clock.now += 0.5
        if i:  # the first notification is never shown
            alert_id = rig.db.one("SELECT MAX(id) FROM alerts")[0]
            rig.mon.shown(alert_id, rig.clock.now)
    rig.event("cry_start")  # debounced
    rig.event("cry_start", ts=0, age_s=900)  # late
    device, data = rows(rig.cfg.db_path, "cry_start", 0, 1e12)
    text = report(device, data, ["3-1", body["id"], "3-99"])
    assert "SIMULATED DATA - NOT EVIDENCE" in text
    assert "events received            : 13 (1 late" in text
    assert "alerts raised              : 11" in text
    assert "suppressed by debounce     : 1" in text
    assert "shown on phone (success)   : 10" in text
    assert "no 'shown' report (failed) : 1" in text
    assert "1 of 3 in the serial log ['3-99']" in text
    assert "backend -> phone (phone clock): n=10 min=0.50 median=0.50" in text
    assert "NOT ENOUGH DATA" not in text


def test_secrets_are_never_overwritten(tmp_path):
    first = init_secrets.update(directory=tmp_path)
    assert "p1.hmac_key_hex" in first
    before = (tmp_path / "secrets.ini").read_text()
    assert init_secrets.update(directory=tmp_path) == []
    assert (tmp_path / "secrets.ini").read_text() == before
    assert init_secrets.update({"server": {"lan_ip": "192.168.1.5"}}, tmp_path) == ["server.lan_ip"]
    ini = configparser.ConfigParser()
    ini.read(tmp_path / "secrets.ini")
    assert len(bytes.fromhex(ini["p1"]["hmac_key_hex"])) == 32
    assert ini["wifi"]["password"] == ""
    assert not (tmp_path / "secrets.ini.lock").exists()


def test_certificate_follows_the_lan_ip_and_keeps_the_ca(tmp_path):
    init_secrets.update({"server": {"lan_ip": "192.168.1.5"}}, tmp_path)
    assert make_tls.ensure(tmp_path) == ["ca.crt", "server.crt"]
    assert make_tls.ensure(tmp_path) == []
    ca = (tmp_path / "tls" / "ca.crt").read_bytes()
    assert b"PRIVATE" not in ca
    init_secrets.update({"server": {"lan_ip": "192.168.1.6"}}, tmp_path)
    assert make_tls.ensure(tmp_path) == ["server.crt"]
    assert (tmp_path / "tls" / "ca.crt").read_bytes() == ca
    cert = x509.load_pem_x509_certificate((tmp_path / "tls" / "server.crt").read_bytes())
    san = cert.extensions.get_extension_for_class(x509.SubjectAlternativeName).value
    assert {str(i) for i in san.get_values_for_type(x509.IPAddress)} == {"127.0.0.1", "192.168.1.6"}
    assert san.get_values_for_type(x509.DNSName) == ["localhost"]


def test_bad_lan_ip_is_an_error(tmp_path):
    init_secrets.update({"server": {"lan_ip": "not-an-ip"}}, tmp_path)
    with pytest.raises(ValueError, match="not-an-ip"):
        make_tls.ensure(tmp_path)
