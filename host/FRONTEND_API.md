# 前端与后端对接文档

## 架构概览

```
前端 (Browser)
    │  WebSocket ws://host:8000/ws
    │  HTTP GET  http://host:8000/health
    ▼
后端 FastAPI (host/backend)
    │  MQTT subscribe  device/data  ← ESP32 上行
    │  MQTT publish    device/cmd   → ESP32 下行
    ▼
Mosquitto Broker :1883
    │
    ▼
ESP32 (Gateway)
```

---

## 启动顺序

```bash
# 1. 以管理员身份启动 MQTT Broker
tools\start_broker.bat

# 2. 启动后端（在 host/backend 目录）
python run.py
# 后端监听 http://0.0.0.0:8000
```

---

## HTTP 接口

### GET /health

健康检查，用于前端判断后端是否在线。

**请求**
```
GET http://127.0.0.1:8000/health
```

**响应** `200 OK`
```json
{ "status": "ok" }
```

**前端示例**
```js
const res = await fetch('http://127.0.0.1:8000/health');
const { status } = await res.json();
console.log(status); // "ok"
```

---

## WebSocket 接口

### WS /ws

唯一双向通道。前端通过此连接：
- **接收** ESP32 上行数据（后端 MQTT→WS 广播）
- **发送** 下行指令（后端 WS→MQTT 转发到 `device/cmd`）

**连接地址**
```
ws://127.0.0.1:8000/ws
```

---

### 上行数据（后端 → 前端）

每当 ESP32 向 `device/data` 发布消息，后端会解析并广播给所有已连接的 WebSocket 客户端。

**消息格式**（JSON 字符串）
```json
{
  "raw":    "<原始字符串>",
  "parsed": { ... } ,
  "tags":   ["heartbeat"]
}
```

| 字段     | 类型              | 说明                                          |
|--------|-----------------|---------------------------------------------|
| `raw`  | string          | ESP32 发来的原始字符串，始终存在                       |
| `parsed` | object \| null | 解析成功时为结构化对象，解析失败时为 `null`                 |
| `tags` | string[]        | 消息类型标签，目前支持 `"heartbeat"`，未知消息为空数组 `[]` |

**心跳消息示例**（`tags` 包含 `"heartbeat"`）
```json
{
  "raw":    "{\"seq\":1,\"uptime_s\":42,\"free_heap\":180000}",
  "parsed": { "seq": 1, "uptime_s": 42, "free_heap": 180000 },
  "tags":   ["heartbeat"]
}
```

**心跳字段说明**

| 字段          | 类型   | 说明              |
|-------------|------|-----------------|
| `seq`       | int  | 心跳序列号，递增        |
| `uptime_s`  | int  | ESP32 运行时长（秒）   |
| `free_heap` | int  | 可用堆内存（字节）       |

**未知/非结构化消息示例**（`parsed` 为 null）
```json
{
  "raw":    "some debug string",
  "parsed": null,
  "tags":   []
}
```

---

### 下行指令（前端 → 后端 → ESP32）

前端向 WebSocket 发送任意文本，后端原样投递到 MQTT `device/cmd` 主题。

**规则**
- 发送内容为纯文本（或 JSON 字符串化后的文本）
- 后端不对内容做任何解析，ESP32 固件决定如何处理

**示例：发送 ping**
```js
ws.send('ping');
```

**示例：发送 JSON 指令**
```js
ws.send(JSON.stringify({ cmd: 'led', value: 1 }));
```

**错误响应**（MQTT 发布失败时后端回复）
```json
{ "error": "<错误描述>" }
```

---

## 前端完整示例（原生 JS）

```html
<!DOCTYPE html>
<html lang="zh">
<head><meta charset="UTF-8"><title>ESP32 Gateway</title></head>
<body>
<pre id="log"></pre>
<button onclick="sendCmd('ping')">Ping</button>
<button onclick="sendCmd('led:on')">LED ON</button>

<script>
const log = (msg) => { document.getElementById('log').textContent += msg + '\n'; };

// ── 健康检查 ─────────────────────────────────
fetch('http://127.0.0.1:8000/health')
  .then(r => r.json())
  .then(d => log('[HTTP] health: ' + d.status))
  .catch(() => log('[HTTP] 后端不可达'));

// ── WebSocket 连接 ───────────────────────────
const ws = new WebSocket('ws://127.0.0.1:8000/ws');

ws.onopen = () => log('[WS] 已连接');

ws.onmessage = (e) => {
  const frame = JSON.parse(e.data);

  if (frame.error) {
    log('[ERR] ' + frame.error);
    return;
  }

  if (frame.tags.includes('heartbeat')) {
    const hb = frame.parsed;
    log(`[心跳] seq=${hb.seq}  uptime=${hb.uptime_s}s  heap=${hb.free_heap}B`);
  } else {
    log('[RAW] ' + frame.raw);
  }
};

ws.onclose = () => log('[WS] 连接已断开');
ws.onerror = () => log('[WS] 连接错误');

// ── 发送下行指令 ─────────────────────────────
function sendCmd(cmd) {
  if (ws.readyState === WebSocket.OPEN) {
    ws.send(cmd);
    log('[CMD] 已发送: ' + cmd);
  } else {
    log('[CMD] WebSocket 未连接');
  }
}
</script>
</body>
</html>
```

---

## 前端完整示例（React）

```jsx
import { useEffect, useRef, useState } from 'react';

const WS_URL     = 'ws://127.0.0.1:8000/ws';
const HEALTH_URL = 'http://127.0.0.1:8000/health';

export default function App() {
  const wsRef    = useRef(null);
  const [logs, setLogs]     = useState([]);
  const [online, setOnline] = useState(false);

  const addLog = (msg) => setLogs(prev => [...prev.slice(-99), msg]);

  useEffect(() => {
    // 健康检查
    fetch(HEALTH_URL)
      .then(r => r.json())
      .then(d => addLog('[HTTP] health: ' + d.status))
      .catch(() => addLog('[HTTP] 后端不可达'));

    // WebSocket
    const ws = new WebSocket(WS_URL);
    wsRef.current = ws;

    ws.onopen  = () => { setOnline(true);  addLog('[WS] 已连接'); };
    ws.onclose = () => { setOnline(false); addLog('[WS] 已断开'); };

    ws.onmessage = (e) => {
      const frame = JSON.parse(e.data);
      if (frame.error) { addLog('[ERR] ' + frame.error); return; }
      if (frame.tags.includes('heartbeat')) {
        const { seq, uptime_s, free_heap } = frame.parsed;
        addLog(`[心跳] seq=${seq}  uptime=${uptime_s}s  heap=${free_heap}B`);
      } else {
        addLog('[RAW] ' + frame.raw);
      }
    };

    return () => ws.close();
  }, []);

  const sendCmd = (cmd) => {
    if (wsRef.current?.readyState === WebSocket.OPEN) {
      wsRef.current.send(cmd);
      addLog('[CMD] ' + cmd);
    }
  };

  return (
    <div>
      <p>状态: {online ? '已连接' : '断开'}</p>
      <button onClick={() => sendCmd('ping')}>Ping</button>
      <button onClick={() => sendCmd('led:on')}>LED ON</button>
      <pre>{logs.join('\n')}</pre>
    </div>
  );
}
```

---

## 常见问题

| 现象 | 原因 | 解决 |
|------|------|------|
| WebSocket 连接失败 | 后端未启动 | 运行 `python run.py` |
| `{"error": "..."}` | MQTT Broker 未运行 | 以管理员运行 `tools\start_broker.bat` |
| 收不到心跳 | ESP32 未上线或固件未烧录 | 检查 ESP32 串口日志 |
| CORS 错误 | 浏览器同源策略 | 后端已配置 `allow_origins=["*"]`，确认请求地址正确 |
| Windows 上端口冲突 | 8000 被占用 | `netstat -ano \| findstr :8000` 找到 PID 并结束进程 |

---

## MQTT 主题一览

| 主题           | 方向              | 说明                        |
|--------------|-----------------|---------------------------|
| `device/data` | ESP32 → 后端     | ESP32 主动上报（心跳、传感器数据等）    |
| `device/cmd`  | 后端 → ESP32     | 前端通过 WebSocket 发送的下行指令    |
