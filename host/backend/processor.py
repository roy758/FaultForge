from __future__ import annotations

import json
from dataclasses import dataclass, field
from typing import Any, Dict, List, Optional


@dataclass
class ProcessedMessage:
    raw: str
    parsed: Optional[Dict[str, Any]]
    tags: List[str] = field(default_factory=list)


class HeartbeatProcessor:
    """Parses ESP32 heartbeat JSON: {"seq":N, "uptime_s":N, "free_heap":N}"""

    REQUIRED_KEYS = {"seq", "uptime_s", "free_heap"}

    def process(self, raw: str) -> ProcessedMessage:
        parsed = None
        tags: List[str] = []
        try:
            obj = json.loads(raw)
            if isinstance(obj, dict) and self.REQUIRED_KEYS.issubset(obj):
                parsed = obj
                tags.append("heartbeat")
        except (json.JSONDecodeError, ValueError):
            pass
        return ProcessedMessage(raw=raw, parsed=parsed, tags=tags)


heartbeat_processor = HeartbeatProcessor()
