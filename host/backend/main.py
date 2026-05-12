from __future__ import annotations

import asyncio
import json
import logging
import os

import aiomqtt
from fastapi import FastAPI, WebSocket, WebSocketDisconnect
from fastapi.middleware.cors import CORSMiddleware

from mqtt_client import run_mqtt
from ws_manager import manager

logging.basicConfig(level=logging.INFO)

app = FastAPI(title="ESP32 Gateway Backend")

app.add_middleware(
    CORSMiddleware,
    allow_origins=["*"],
    allow_methods=["*"],
    allow_headers=["*"],
)

TOPIC_DOWN = "device/cmd"
BROKER     = os.getenv("MQTT_BROKER", "127.0.0.1")
PORT       = int(os.getenv("MQTT_PORT", "1883"))


@app.on_event("startup")
async def startup():
    asyncio.create_task(run_mqtt())


@app.websocket("/ws")
async def websocket_endpoint(ws: WebSocket):
    await manager.connect(ws)
    try:
        while True:
            data = await ws.receive_text()
            # Forward text commands from frontend to ESP32 via MQTT
            try:
                async with aiomqtt.Client(BROKER, PORT) as client:
                    await client.publish(TOPIC_DOWN, data.encode())
            except Exception as exc:
                await ws.send_text(json.dumps({"error": str(exc)}))
    except WebSocketDisconnect:
        pass
    finally:
        await manager.disconnect(ws)


@app.get("/health")
async def health():
    return {"status": "ok"}
