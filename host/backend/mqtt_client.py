from __future__ import annotations

import asyncio
import json
import logging
import os

import aiomqtt

from processor import heartbeat_processor
from ws_manager import manager as ws_manager

logger = logging.getLogger(__name__)

BROKER   = os.getenv("MQTT_BROKER", "127.0.0.1")
PORT     = int(os.getenv("MQTT_PORT", "1883"))
TOPIC_UP = "device/data"


async def _subscribe_loop(client: aiomqtt.Client):
    """Receive MQTT messages and broadcast to WebSocket clients."""
    async for message in client.messages:
        try:
            raw = message.payload.decode("utf-8", errors="replace").strip()
            msg = heartbeat_processor.process(raw)
            frame = json.dumps({
                "raw":    msg.raw,
                "parsed": msg.parsed,
                "tags":   msg.tags,
            })
            await ws_manager.broadcast(frame)
        except Exception as exc:
            logger.warning("mqtt_client: message error: %s", exc)


async def _publish_loop(client: aiomqtt.Client):
    """Placeholder for future downlink publish tasks."""
    while True:
        await asyncio.sleep(60)


async def run_mqtt():
    """Connect to broker and run subscribe + publish loops.

    Uses asyncio.wait(FIRST_EXCEPTION) instead of TaskGroup so that
    a plain 'except Exception' handler can catch errors from either task
    without mixing 'except' and 'except*' on the same try block.
    """
    while True:
        try:
            async with aiomqtt.Client(BROKER, PORT) as client:
                await client.subscribe(TOPIC_UP)
                logger.info("mqtt_client: subscribed to %s on %s:%d", TOPIC_UP, BROKER, PORT)

                t_sub = asyncio.create_task(_subscribe_loop(client))
                t_pub = asyncio.create_task(_publish_loop(client))

                done, pending = await asyncio.wait(
                    {t_sub, t_pub},
                    return_when=asyncio.FIRST_EXCEPTION,
                )
                for task in pending:
                    task.cancel()
                for task in done:
                    if task.exception():
                        raise task.exception()

        except aiomqtt.MqttError as exc:
            logger.warning("mqtt_client: connection lost (%s), retrying in 5s...", exc)
            await asyncio.sleep(5)
        except Exception as exc:
            logger.error("mqtt_client: unexpected error (%s), retrying in 5s...", exc)
            await asyncio.sleep(5)
