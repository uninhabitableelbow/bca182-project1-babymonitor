"""Start the service: python -m app"""
from __future__ import annotations

import logging

import uvicorn

from .api import create_app
from .config import load
from .db import Database
from .monitor import Monitor
from .mqtt_link import MqttLink


def main() -> None:
    logging.basicConfig(level=logging.INFO, format="%(asctime)s %(levelname)s %(name)s %(message)s")
    cfg = load()
    if not (cfg.tls_cert and cfg.tls_cert.exists() and cfg.tls_key and cfg.tls_key.exists()):
        raise SystemExit("No TLS certificate. Run scripts/make_tls.py first. Plain HTTP is not offered.")
    db = Database(cfg.db_path, cfg.device_id, cfg.db_busy_s)
    monitor = Monitor(cfg, db)
    app = create_app(cfg, monitor, MqttLink(cfg, monitor))
    logging.getLogger("babymonitor").info("device %s, database %s", cfg.device_id, cfg.db_path.name)
    try:
        uvicorn.run(app, host=cfg.api_host, port=cfg.api_port, ssl_certfile=str(cfg.tls_cert),
                    ssl_keyfile=str(cfg.tls_key), server_header=False, timeout_graceful_shutdown=3)
    finally:
        db.close()


if __name__ == "__main__":
    main()
