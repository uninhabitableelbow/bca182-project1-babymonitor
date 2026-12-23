"""Settings. Secrets are read from secrets.ini outside the repository, never from code."""
from __future__ import annotations

import configparser
import os
from dataclasses import dataclass, field
from pathlib import Path

REAL_DEVICE_ID = "babymon-01"
SIM_SUFFIX = "-sim"
# Shown until a caregiver saves limits. The board keeps its own built-in limits until then.
DEFAULT_LIMITS = {"temp_lo": 18.0, "temp_hi": 32.0, "rh_lo": 30.0, "rh_hi": 85.0, "cry_thr": 0.6}


@dataclass
class Config:
    db_path: Path
    device_id: str
    hmac_key: bytes = field(repr=False)
    api_token: str = field(repr=False)
    mqtt_user: str = "p1-backend"
    mqtt_pass: str = field(default="", repr=False)
    mqtt_host: str = "127.0.0.1"
    mqtt_port: int = 1883
    api_host: str = "0.0.0.0"  # noqa: S104  # nosec B104 - the phone reaches the API over the LAN
    api_port: int = 8443
    tls_cert: Path | None = None
    tls_key: Path | None = None
    stale_s: float = 20.0
    debounce_s: float = 60.0
    late_s: float = 600.0
    db_busy_s: float = 2.0
    cmd_wait_s: float = 3.0
    keep_readings_days: float = 14.0
    keep_events_days: float = 180.0

    @property
    def base_topic(self) -> str:
        return f"bca182/p1/{self.device_id}/"

    def __post_init__(self) -> None:
        if len(self.hmac_key) != 32:
            raise ValueError("p1.hmac_key_hex must be 32 bytes")
        if len(self.api_token) < 24:
            raise ValueError("p1.api_token is missing or too short")
        simulated = self.device_id.endswith(SIM_SUFFIX)
        if simulated != ("SIMULATED" in self.db_path.name):
            raise ValueError("simulated data needs a database file named *SIMULATED*, real data must not use one")


def load() -> Config:
    """Read secrets.ini plus optional P1_* environment overrides (used by the tests)."""
    env = os.environ
    secrets_dir = Path(env.get("BCA182_SECRETS_DIR", str(Path.home() / "bca182-secrets")))
    ini = configparser.ConfigParser(interpolation=None)
    if not ini.read(secrets_dir / "secrets.ini", encoding="utf-8-sig"):
        raise SystemExit(f"Missing {secrets_dir / 'secrets.ini'}. Run scripts/init_secrets.py first.")
    runtime = Path(env.get("P1_RUNTIME_DIR", str(secrets_dir / "p1-runtime")))
    runtime.mkdir(parents=True, exist_ok=True)
    device_id = env.get("P1_DEVICE_ID", REAL_DEVICE_ID)
    name = "babymonitor-SIMULATED.db" if device_id.endswith(SIM_SUFFIX) else "babymonitor.db"
    return Config(
        db_path=runtime / name,
        device_id=device_id,
        hmac_key=bytes.fromhex(ini["p1"]["hmac_key_hex"]),
        api_token=ini["p1"]["api_token"],
        mqtt_user=ini["mqtt"]["p1_backend_user"],
        mqtt_pass=ini["mqtt"]["p1_backend_pass"],
        mqtt_host=env.get("P1_MQTT_HOST", "127.0.0.1"),
        mqtt_port=int(env.get("P1_MQTT_PORT", "1883")),
        api_host=env.get("P1_API_HOST", "0.0.0.0"),  # noqa: S104  # nosec B104 - LAN service, see above
        api_port=int(env.get("P1_API_PORT", "8443")),
        tls_cert=secrets_dir / "tls" / "server.crt",
        tls_key=secrets_dir / "tls" / "server.key",
    )
