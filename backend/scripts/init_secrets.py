"""Create missing random values in secrets.ini. Never overwrites a value and never prints one.

The file lives outside the web root and outside Git. A lock file protects it,
because more than one setup script may write to it.
"""
from __future__ import annotations

import configparser
import os
import secrets
import sys
import time
from pathlib import Path

SECRETS_DIR = Path(os.environ.get("BCA182_SECRETS_DIR", str(Path.home() / "bca182-secrets")))
WANTED: dict[str, dict[str, str | None]] = {
    # None = leave blank for the user; "hex32"/"token" = random; other text = fixed user name
    "wifi": {"ssid": None, "password": None},
    "server": {"lan_ip": None},
    "mqtt": {
        "p1_device_user": "p1-device", "p1_device_pass": "token",
        "p1_backend_user": "p1-backend", "p1_backend_pass": "token",
        "p2_device_user": "p2-device", "p2_device_pass": "token",
        "p2_ingest_user": "p2-ingest", "p2_ingest_pass": "token",
        "p2_control_user": "p2-control", "p2_control_pass": "token",
    },
    "p1": {"hmac_key_hex": "hex32", "api_token": "token"},
    "p2": {"influx_token": "token", "influx_admin_pass": "token", "grafana_admin_pass": "token"},
}


def _new_value(kind: str | None) -> str:
    if kind is None:
        return ""
    if kind == "hex32":
        return secrets.token_hex(32)
    if kind == "token":
        return secrets.token_hex(24)  # hex only: safe in C strings, INI files and URLs
    return kind


def update(changes: dict[str, dict[str, str]] | None = None, directory: Path = SECRETS_DIR) -> list[str]:
    """Fill in missing values, then apply explicit non-secret `changes`. Returns changed key names."""
    directory.mkdir(parents=True, exist_ok=True)
    ini, lock = directory / "secrets.ini", directory / "secrets.ini.lock"
    deadline = time.monotonic() + 30
    while True:
        try:
            fd = os.open(lock, os.O_CREAT | os.O_EXCL | os.O_WRONLY)
            break
        except (FileExistsError, PermissionError):
            if time.monotonic() > deadline:
                raise SystemExit(f"Lock file still present after 30 s: {lock}") from None
            time.sleep(0.2)
    try:
        cfg = configparser.ConfigParser(interpolation=None)
        cfg.read(ini, encoding="utf-8-sig")
        touched = []
        for section, keys in WANTED.items():
            if not cfg.has_section(section):
                cfg.add_section(section)
            for key, kind in keys.items():
                have = cfg.get(section, key, fallback=None)
                if have is None or (have == "" and kind is not None):
                    cfg.set(section, key, _new_value(kind))
                    touched.append(f"{section}.{key}")
        for section, values in (changes or {}).items():
            for key, value in values.items():
                if cfg.get(section, key, fallback="") != value:
                    cfg.set(section, key, value)
                    touched.append(f"{section}.{key}")
        if touched:
            tmp = directory / "secrets.ini.tmp"
            with tmp.open("w", encoding="utf-8") as fh:
                cfg.write(fh)
            os.replace(tmp, ini)
        return touched
    finally:
        os.close(fd)
        lock.unlink(missing_ok=True)


if __name__ == "__main__":
    extra = {"server": {"lan_ip": sys.argv[2]}} if len(sys.argv) == 3 and sys.argv[1] == "--lan-ip" else None
    names = update(extra)
    print(f"{SECRETS_DIR / 'secrets.ini'}: set {len(names)} key(s): {', '.join(names) or 'nothing missing'}")
