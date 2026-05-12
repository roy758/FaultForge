from __future__ import annotations

import asyncio
from typing import List

from fastapi import WebSocket


class WebSocketManager:
    def __init__(self):
        self._clients: List[WebSocket] = []
        self._lock = asyncio.Lock()

    async def connect(self, ws: WebSocket):
        await ws.accept()
        async with self._lock:
            self._clients.append(ws)

    async def disconnect(self, ws: WebSocket):
        async with self._lock:
            self._remove(ws)

    def _remove(self, ws: WebSocket):
        try:
            self._clients.remove(ws)
        except ValueError:
            pass  # already removed

    async def broadcast(self, data: str):
        async with self._lock:
            targets = list(self._clients)
        dead: List[WebSocket] = []
        for ws in targets:
            try:
                await ws.send_text(data)
            except Exception:
                dead.append(ws)
        if dead:
            async with self._lock:
                for ws in dead:
                    self._remove(ws)


manager = WebSocketManager()
