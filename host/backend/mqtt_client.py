from __future__ import annotations

import asyncio
import json
import logging
import os
import threading
import time

import paho.mqtt.client as mqtt

from processor import heartbeat_processor
from ws_manager import manager as ws_manager

logger = logging.getLogger(__name__)

BROKER   = os.getenv("MQTT_BROKER", "10.216.163.94")
PORT     = int(os.getenv("MQTT_PORT", "1883"))
TOPIC_UP = "device/data"

_msg_queue: asyncio.Queue[bytes] = asyncio.Queue()
_paho_client: mqtt.Client | None = None


def get_paho_client() -> mqtt.Client | None:
    return _paho_client


async def run_mqtt():
    global _paho_client
    loop = asyncio.get_event_loop()

    def on_connect(client, userdata, connect_flags, reason_code, properties):
        if reason_code == 0:
            logger.info("mqtt_client: CONNECTED to broker, subscribing to %s", TOPIC_UP)
            client.subscribe(TOPIC_UP)
        else:
            logger.warning("mqtt_client: connect FAILED reason=%s", reason_code)

    def on_subscribe(client, userdata, mid, reason_code_list, properties):
        logger.info("mqtt_client: SUBSCRIBED (mid=%d)", mid)

    def on_message(client, userdata, msg):
        logger.info("mqtt_client: MESSAGE received %d bytes on %s", len(msg.payload), msg.topic)
        loop.call_soon_threadsafe(_msg_queue.put_nowait, msg.payload)

    def on_disconnect(client, userdata, disconnect_flags, reason_code, properties):
        logger.warning("mqtt_client: DISCONNECTED reason=%s", reason_code)

    client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2)
    client.on_connect    = on_connect
    client.on_subscribe  = on_subscribe
    client.on_message    = on_message
    client.on_disconnect = on_disconnect
    _paho_client = client

    def _paho_thread():
        while True:
            try:
                logger.info("mqtt_client: connecting to %s:%d ...", BROKER, PORT)
                client.connect(BROKER, PORT, keepalive=60)
                client.loop_forever()
            except Exception as exc:
                logger.warning("mqtt_client: paho error: %s — retrying in 5s", exc)
                time.sleep(5)

    t = threading.Thread(target=_paho_thread, daemon=True)
    t.start()
    logger.info("mqtt_client: paho thread started")

    # 主循环：从队列取消息广播到 WebSocket
    while True:
        payload = await _msg_queue.get()
        try:
            raw = payload.decode("utf-8", errors="replace").strip()
            processed = heartbeat_processor.process(raw)
            frame = json.dumps({
                "raw":    processed.raw,
                "parsed": processed.parsed,
                "tags":   processed.tags,
            })
            await ws_manager.broadcast(frame)
        except Exception as exc:
            logger.warning("mqtt_client: broadcast error: %s", exc)
