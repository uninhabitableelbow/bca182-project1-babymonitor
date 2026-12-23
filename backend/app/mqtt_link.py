"""MQTT connection of the backend. It reconnects by itself."""
from __future__ import annotations

import logging
from typing import Any

import paho.mqtt.client as mqtt

from .config import Config
from .monitor import Monitor
from .wire import MODELS

log = logging.getLogger("babymonitor.mqtt")


class MqttLink:
    def __init__(self, cfg: Config, monitor: Monitor) -> None:
        self.cfg, self.monitor = cfg, monitor
        self.ready = False
        # A persistent session: the broker keeps QoS 1 events while the backend is down.
        self.client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=f"p1-backend-{cfg.device_id}",
                                  clean_session=False)
        self.client.username_pw_set(cfg.mqtt_user, cfg.mqtt_pass)
        self.client.reconnect_delay_set(1, 10)
        self.client.on_connect = self._on_connect
        self.client.on_subscribe = self._on_subscribe
        self.client.on_disconnect = self._on_disconnect
        self.client.on_message = lambda _c, _u, m: monitor.on_message(m.topic, bytes(m.payload), m.retain)
        monitor.publish = self.publish

    def start(self) -> None:
        self.client.connect_async(self.cfg.mqtt_host, self.cfg.mqtt_port, keepalive=20)
        self.client.loop_start()

    def stop(self) -> None:
        self.client.disconnect()
        self.client.loop_stop()
        self.ready = False

    def publish(self, topic: str, payload: bytes) -> bool:
        return self.ready and self.client.publish(topic, payload, qos=1).rc == mqtt.MQTT_ERR_SUCCESS

    def _on_connect(self, client: mqtt.Client, _u: Any, _f: Any, reason: Any, _p: Any) -> None:
        if reason.is_failure:
            log.error("broker refused the connection: %s", reason)
            return
        client.subscribe([(self.cfg.base_topic + kind, 1) for kind in MODELS])

    def _on_subscribe(self, _c: mqtt.Client, _u: Any, _mid: int, reasons: Any, _p: Any) -> None:
        self.ready = not any(r.is_failure for r in reasons)
        if self.ready:
            log.info("broker connected")
        else:
            log.error("broker refused a subscription, check the ACL file")

    def _on_disconnect(self, _c: mqtt.Client, _u: Any, _f: Any, reason: Any, _p: Any) -> None:
        self.ready = False
        log.warning("broker disconnected: %s", reason)
