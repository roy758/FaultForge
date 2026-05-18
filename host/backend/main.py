from __future__ import annotations

import asyncio
import json
import logging

from fastapi import FastAPI, WebSocket, WebSocketDisconnect
from fastapi.middleware.cors import CORSMiddleware

from mqtt_client import run_mqtt, get_paho_client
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


@app.on_event("startup")
async def startup():
    asyncio.create_task(run_mqtt())


@app.websocket("/ws")
async def websocket_endpoint(ws: WebSocket):
    await manager.connect(ws)
    try:
        while True:
            data = await ws.receive_text()
            client = get_paho_client()
            if client:
                try:
                    client.publish(TOPIC_DOWN, data.encode())
                except Exception as exc:
                    await ws.send_text(json.dumps({"error": str(exc)}))
            else:
                await ws.send_text(json.dumps({"error": "MQTT client not ready"}))
    except WebSocketDisconnect:
        pass
    finally:
        await manager.disconnect(ws)


@app.get("/health")
async def health():
    return {"status": "ok"}
