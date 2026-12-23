"""Write mosquitto.conf, the ACL file and the hashed password file from secrets.ini.

Output: <secrets dir>/p1-broker/. Nothing secret is printed or written into the repository.
"""
from __future__ import annotations

import argparse
import configparser
import os
import subprocess  # nosec B404 - runs mosquitto_passwd with fixed arguments
from pathlib import Path

HERE = Path(__file__).resolve().parent
MOSQUITTO = Path(os.environ.get("MOSQUITTO_DIR", str(Path.home() / "bca182-tools" / "mosquitto" / "dist")))


def build(secrets_dir: Path, port: int = 1883, bind: str = "", device: str = "babymon-01") -> Path:
    ini = configparser.ConfigParser(interpolation=None)
    if not ini.read(secrets_dir / "secrets.ini", encoding="utf-8-sig"):
        raise SystemExit("secrets.ini is missing. Run init_secrets.py first.")
    mqtt = ini["mqtt"]
    out = secrets_dir / "p1-broker"
    out.mkdir(parents=True, exist_ok=True)
    values = {
        "@PORT@": str(port), "@BIND@": f" {bind}" if bind else "", "@DIR@": out.as_posix(), "@DEVICE@": device,
        "@DEVICE_USER@": mqtt["p1_device_user"], "@BACKEND_USER@": mqtt["p1_backend_user"],
    }
    for template, target in (("mosquitto.conf.template", "mosquitto.conf"), ("acl.template", "acl")):
        text = (HERE.parent / "broker" / template).read_text(encoding="utf-8")
        for key, value in values.items():
            text = text.replace(key, value)
        (out / target).write_text(text, encoding="utf-8", newline="\n")
    # mosquitto_passwd -U hashes the file in place, so no password appears on a command line.
    tmp = out / "passwd.tmp"
    try:
        tmp.write_text("".join(f"{mqtt[f'p1_{who}_user']}:{mqtt[f'p1_{who}_pass']}\n" for who in ("device", "backend")),
                       encoding="utf-8", newline="\n")
        subprocess.run(  # noqa: S603  # nosec B603 - fixed program, no user input
            [MOSQUITTO / "mosquitto_passwd.exe", "-U", tmp], check=True, capture_output=True)
        if any(mqtt[f"p1_{who}_pass"] in tmp.read_text(encoding="utf-8") for who in ("device", "backend")):
            raise SystemExit("mosquitto_passwd did not hash the passwords")
        os.replace(tmp, out / "passwd")
    finally:
        tmp.unlink(missing_ok=True)
    return out / "mosquitto.conf"


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bind", default="", help="listen on this address only, for example 127.0.0.1")
    print(build(Path(os.environ.get("BCA182_SECRETS_DIR", str(Path.home() / "bca182-secrets"))), bind=parser.parse_args().bind))
