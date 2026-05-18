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
    DATA_KEYS = {"seq", "uptime_s", "free_heap"}

    def process(self, raw: str) -> ProcessedMessage:
        parsed = None
        tags: List[str] = []
        try:
            obj = json.loads(raw)
            if isinstance(obj, dict):
                msg_type = obj.get("type", "")
                if msg_type == "DATA" or self.DATA_KEYS.issubset(obj):
                    parsed = obj
                    tags.append("heartbeat")
                elif "msg" in obj:
                    parsed = obj
                    tags.append("hello")
                elif msg_type == "WAVE" or "wave" in obj or "value" in obj:
                    parsed = obj
                    tags.append("wave")
        except (json.JSONDecodeError, ValueError):
            pass
        return ProcessedMessage(raw=raw, parsed=parsed, tags=tags)


heartbeat_processor = HeartbeatProcessor()
