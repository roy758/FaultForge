# 上位机系统开发记录

> **项目**：基于 STM32+ESP32 双核架构的网络化设备调试系统  
> **本文档范围**：上位机（Host）子系统——后端服务、前端界面、集成测试  
> **记录日期**：2026-05-11  

---

## 目录

1. [系统架构](#1-系统架构)
2. [开发环境](#2-开发环境)
3. [后端设计](#3-后端设计)
4. [前端设计](#4-前端设计)
5. [测试记录](#5-测试记录)
6. [已知问题与后续计划](#6-已知问题与后续计划)

---

## 1. 系统架构

### 1.1 数据流总览

```
┌─────────────────────────────────────────────────────────┐
│                      前端浏览器                           │
│   HTTP GET /health          WebSocket ws://host:8000/ws  │
└───────────────┬─────────────────────┬───────────────────┘
                │                     │ 双向文本帧
                ▼                     ▼
┌─────────────────────────────────────────────────────────┐
│              FastAPI 后端  (host/backend)                 │
│                                                          │
│   /health ──► 健康检查响应                                │
│                                                          │
│   WebSocket /ws                                          │
│     ├── 上行：MQTT device/data ──► 解析 ──► WS 广播      │
│     └── 下行：WS 接收 ──► MQTT device/cmd 转发           │
└──────────────────────────┬──────────────────────────────┘
                           │ MQTT TCP :1883
                           ▼
┌─────────────────────────────────────────────────────────┐
│              Mosquitto Broker  (tools/)                   │
│              listener 0.0.0.0:1883  allow_anonymous       │
└──────────────────────────┬──────────────────────────────┘
                           │ MQTT
              ┌────────────┴────────────┐
              ▼                         ▼
    device/data (上行)         device/cmd (下行)
    ESP32 ──► Broker           Broker ──► ESP32
```

### 1.2 MQTT 主题约定

| 主题           | 方向          | QoS | 说明                          |
|--------------|-------------|-----|------------------------------|
| `device/data` | ESP32 → 后端  | 0   | ESP32 主动上报（心跳、传感器数据）   |
| `device/cmd`  | 后端 → ESP32  | 0   | 前端经 WebSocket 下发的控制指令    |

### 1.3 心跳报文格式

ESP32 当前固件以 1Hz 频率发布 JSON 心跳：

```json
{ "seq": 42, "uptime_s": 300, "free_heap": 195000 }
```

| 字段         | 类型  | 说明                  |
|------------|-----|--------------------|
| `seq`      | int | 单调递增的报文序列号          |
| `uptime_s` | int | ESP32 上电后运行时长（秒）    |
| `free_heap`| int | 当前可用堆内存（字节）         |

---

## 2. 开发环境

### 2.1 软件依赖

| 组件              | 版本       | 用途                       |
|-----------------|----------|--------------------------|
| Python          | 3.13.2   | 后端运行时                    |
| FastAPI         | 0.136.1  | HTTP + WebSocket 框架      |
| uvicorn         | 0.40.0   | ASGI 服务器                 |
| aiomqtt         | 2.5.1    | 异步 MQTT 客户端               |
| paho-mqtt       | 2.1.0    | 同步 MQTT 客户端（测试脚本使用）       |
| Mosquitto       | 2.1.2    | MQTT Broker               |
| Chart.js        | 4.4.0    | 前端波形图（CDN 引入）             |

### 2.2 目录结构

```
MyProject/
├── tools/
│   ├── mosquitto.conf       # Broker 配置：listener 0.0.0.0:1883
│   └── start_broker.bat     # 一键启动 Broker（需管理员权限）
│
└── host/
    ├── backend/
    │   ├── main.py          # FastAPI 应用入口，路由定义
    │   ├── run.py           # 启动脚本（Windows SelectorEventLoop 修正）
    │   ├── mqtt_client.py   # 异步 MQTT 订阅/发布循环
    │   ├── processor.py     # 心跳报文解析器
    │   ├── ws_manager.py    # WebSocket 连接池管理
    │   ├── requirements.txt
    │   └── .env             # MQTT_BROKER / MQTT_PORT 环境变量
    │
    ├── frontend/
    │   └── index.html       # 单文件前端（实时波形 + 仪表盘 + 指令台）
    │
    ├── sim_esp32.py         # ESP32 心跳模拟器（本机联调用）
    ├── mqtt_host_test.py    # MQTT 通信自动测试脚本
    ├── FRONTEND_API.md      # 前后端接口参考文档
    └── DEVLOG.md            # 本文档
```

### 2.3 启动顺序

```bat
:: 步骤 1 — 以管理员身份启动 Broker
tools\start_broker.bat

:: 步骤 2 — 启动后端（host/backend 目录）
python run.py

:: 步骤 3 — 打开前端（双击或浏览器拖入）
host\frontend\index.html

:: （可选）本机模拟 ESP32 心跳
python host\sim_esp32.py --interval 1.0
```

---

## 3. 后端设计

### 3.1 模块职责划分

后端由 5 个模块组成，职责严格分离：

```
main.py          路由声明、CORS、startup 钩子
  ├── mqtt_client.py   MQTT 连接与消息循环
  │     └── processor.py   报文解析（纯函数）
  └── ws_manager.py   WebSocket 连接池
```

### 3.2 `main.py` — 应用入口

**关键设计决策**

- CORS 设置 `allow_origins=["*"]`，允许本地直接用 `file://` 打开前端而无跨域限制。实际部署时应收窄到具体域名。
- `startup` 事件中通过 `asyncio.create_task` 将 MQTT 循环注册为后台任务，与 uvicorn 事件循环共享同一线程，无需多进程。
- WebSocket 下行路径每次发送时创建新的 `aiomqtt.Client` 短连接，避免持有单一长连接带来的并发竞态问题。

**接口一览**

```
GET  /health       返回 {"status": "ok"}，前端心跳检测用
WS   /ws           双向通道（见 3.4 节）
```

### 3.3 `mqtt_client.py` — 异步 MQTT 循环

**连接状态机**

```
[启动]
  └─► 尝试连接 Broker
        ├── 成功 ──► 订阅 device/data
        │             ├── _subscribe_loop: 收消息 → processor → ws_manager.broadcast
        │             └── _publish_loop:  占位，每 60s 唤醒一次（预留下行扩展）
        │             两个 Task 用 asyncio.wait(FIRST_EXCEPTION) 监控
        │             任意一个异常 → 进入重试
        └── 失败 ──► 等待 5s → 重试
```

**为何使用 `asyncio.wait` 而非 `TaskGroup`**

Python 3.11 的 `asyncio.TaskGroup` 要求用 `except*` 捕获 `ExceptionGroup`，而项目同时需要兼容 Python 3.10，且单一 `except Exception` 更直观。故选用 `asyncio.wait(FIRST_EXCEPTION)` 实现相同的"任意子任务失败则整体重启"语义。

### 3.4 `ws_manager.py` — 连接池

```python
class WebSocketManager:
    _clients: List[WebSocket]
    _lock:    asyncio.Lock      # 保护 _clients 的并发读写
```

- `connect` / `disconnect`：在锁内维护客户端列表。
- `broadcast`：先在锁内复制列表，锁外逐个发送（避免发送阻塞时持锁过久）；发送失败的连接收集后统一从列表中移除，防止僵尸连接积累。

### 3.5 `processor.py` — 报文解析器

```python
class HeartbeatProcessor:
    REQUIRED_KEYS = {"seq", "uptime_s", "free_heap"}

    def process(raw: str) -> ProcessedMessage:
        # 1. JSON 反序列化
        # 2. 校验必须字段是否存在
        # 3. 成功 → parsed=dict, tags=["heartbeat"]
        #    失败 → parsed=None, tags=[]
```

**设计原则**：`process` 是纯函数，不持有状态，不抛出异常（内部 `try/except`），便于单元测试。后续新增报文类型时，只需在此文件中扩展处理逻辑，上层不需改动。

### 3.6 `run.py` — Windows 兼容启动脚本

**问题根因**：Windows 上 asyncio 默认使用 `ProactorEventLoop`，而 paho-mqtt（aiomqtt 的底层库）调用 `add_reader` / `add_writer`，这两个方法在 `ProactorEventLoop` 中未实现，导致运行时报错。

**解决方案**：在进入 uvicorn 之前显式切换为 `SelectorEventLoop`：

```python
if sys.platform == "win32":
    loop = asyncio.SelectorEventLoop()
    asyncio.set_event_loop(loop)
    loop.run_until_complete(_serve())
```

### 3.7 后端 API 参考

#### `GET /health`

```
请求：GET http://127.0.0.1:8000/health
响应：200 OK  {"status": "ok"}
```

#### `WebSocket /ws` — 上行（服务端推送）

每收到 `device/data` 消息，后端向所有已连接客户端广播：

```json
{
  "raw":    "{\"seq\":1,\"uptime_s\":42,\"free_heap\":195000}",
  "parsed": { "seq": 1, "uptime_s": 42, "free_heap": 195000 },
  "tags":   ["heartbeat"]
}
```

非心跳报文（无法解析或字段缺失）：

```json
{
  "raw":    "debug: some string",
  "parsed": null,
  "tags":   []
}
```

#### `WebSocket /ws` — 下行（客户端发送）

前端发送任意 UTF-8 文本，后端原样转发到 MQTT `device/cmd`。  
发布失败时返回：

```json
{ "error": "<错误描述>" }
```

---

## 4. 前端设计

### 4.1 技术选型

| 维度       | 选择                          | 理由                                   |
|----------|-----------------------------|--------------------------------------|
| 框架       | 原生 HTML + Vanilla JS         | 零构建步骤，双击即可打开，适合嵌入式调试场景              |
| 图表       | Chart.js 4.4（CDN）            | 成熟的 Canvas 图表库，配置灵活，支持实时数据流          |
| 字体       | Crimson Pro + JetBrains Mono | 衬线正文 + 等宽代码，匹配素描纸风格                  |
| 样式方案    | 纯 CSS 变量 + 手绘风格             | 无第三方 CSS 框架依赖，加载快，个性化强               |

### 4.2 界面结构

```
Header
  ├── 标题 + 装饰波浪线
  └── 状态徽章：HTTP | WS | 消息计数

Telemetry Card          ← 最新一帧的三个核心字段
  └── Sequence / Uptime / Free Heap

Signal Waveform Card    ← 实时滚动波形图
  ├── 图例：Free Heap（绿实线）/ Uptime（蓝虚线）
  ├── Canvas 双 Y 轴折线图（最近 60 个点）
  └── 统计栏：Heap Min / Max / Avg / 包速率

Command Center Card     ← 下行指令控制台
  └── 预设按钮（Ping / LED ON / LED OFF）+ 自定义输入框

Live Logs               ← 滚动日志，保留最近 200 条
  └── 彩色标签：[SYS] [HB] [CMD] [RAW] [ERR]
```

### 4.3 波形图设计

#### Chart.js 数据集配置

```javascript
datasets: [
  {
    label: 'Free Heap (B)',
    yAxisID: 'y',          // 左轴
    borderColor: '#608060',
    fill: true,
    tension: 0.35,
  },
  {
    label: 'Uptime (s)',
    yAxisID: 'y2',         // 右轴
    borderColor: '#4A6FA5',
    borderDash: [4, 3],    // 虚线区分
    fill: false,
  }
]
```

#### 实时更新策略

- 滑动窗口：保留最近 **60 个点**，超出时 `shift()` 删除最旧点。
- 更新调用 `chart.update('none')`（禁用过渡动画），保证 1Hz 刷新时无卡顿。
- 统计量（Min / Max / Avg）在每次 `pushPoint` 时增量维护，不重新遍历全部历史数据。

#### 包速率计算

```javascript
// 记录相邻两帧的时间差，取倒数
const dt = (Date.now() - lastMsgTs) / 1000;
pktRate = (1 / dt).toFixed(2) + ' /s';
```

### 4.4 WebSocket 重连机制

```javascript
ws.onclose = () => {
    // 更新状态徽章为 Offline
    setTimeout(connectWS, 3000);  // 3s 后自动重试
};
```

页面不需要手动刷新，网络恢复或后端重启后前端会自动重新连接。

### 4.5 关键 CSS 设计点

| 类名              | 作用                                      |
|-----------------|------------------------------------------|
| `.sketch-card`  | `border-radius` 四角不对称，模拟手绘卡片轮廓          |
| `.sketch-card::before` | 绝对定位的半透明矩形，模拟便利贴粘带               |
| `box-shadow: 5px 5px 0` | 硬阴影（无模糊半径），仿素描纸剪贴画风格             |
| `.dot.pulse`    | `@keyframes blink` 步进闪烁，指示 WS 活跃状态     |
| `button:active` | `translate(3px,3px)` + 消除阴影，物理按压反馈       |

---

## 5. 测试记录

### 5.1 测试环境

| 项目     | 说明                                      |
|--------|------------------------------------------|
| 测试日期  | 2026-05-11                               |
| 操作系统  | Windows 11 Pro 10.0.26200                |
| Python  | 3.13.2（路径 D:\python\python.exe）          |
| Broker  | Mosquitto 2.1.2，监听 0.0.0.0:1883          |
| 后端     | uvicorn 0.40.0，监听 0.0.0.0:8000            |
| 测试脚本  | `host/mqtt_host_test.py`、`host/sim_esp32.py` |

### 5.2 单元级测试：后端模块

#### T-01 `processor.py` — 心跳解析

| 输入                                            | 预期 `parsed`         | 预期 `tags`       | 结果   |
|-----------------------------------------------|---------------------|-----------------|------|
| `{"seq":1,"uptime_s":42,"free_heap":180000}`  | `dict`（含三个字段）       | `["heartbeat"]` | PASS |
| `{"seq":1,"uptime_s":42}`（缺 `free_heap`）      | `None`              | `[]`            | PASS |
| `"not json"`                                   | `None`              | `[]`            | PASS |
| `{}`（空对象）                                    | `None`              | `[]`            | PASS |

#### T-02 `ws_manager.py` — 并发广播

在两个 WebSocket 客户端同时连接时广播消息，两端均正确收到，无死锁。（结果：PASS）

### 5.3 集成测试：全链路

测试脚本：[host/sim_esp32.py](sim_esp32.py) + 内联 Python 脚本

#### T-03 `GET /health`

```
请求：GET http://127.0.0.1:8000/health
响应：200 OK  {"status":"ok"}
耗时：< 5ms
结果：PASS
```

#### T-04 MQTT → WebSocket 广播链路

**步骤**：
1. 用 paho-mqtt 向 `device/data` 发布心跳 JSON
2. WebSocket 客户端监听 `/ws`
3. 验证收到的帧格式和字段

**实测结果**：

```json
收到帧：
{
  "raw":    "{\"seq\": 1, \"uptime_s\": 42, \"free_heap\": 180000}",
  "parsed": {"seq": 1, "uptime_s": 42, "free_heap": 180000},
  "tags":   ["heartbeat"]
}
```

结果：**PASS** — 字段完整，`tags` 正确标注，延迟 < 10ms（本机）

#### T-05 WebSocket → MQTT 下行指令

**步骤**：
1. 用 paho-mqtt 订阅 `device/cmd`
2. WebSocket 客户端发送 `"ping"`
3. 验证 MQTT 订阅端收到 `"ping"`

实测：MQTT 端收到 `'ping'`，结果：**PASS**

#### T-06 自动测试套件（mqtt_host_test.py）

运行命令：`python host/mqtt_host_test.py --broker 127.0.0.1 --auto`

| 测试项                   | 结果   | 备注                       |
|------------------------|------|--------------------------|
| [1] Broker 连接          | PASS | 10s 内连接成功                |
| [2] 上行数据监听（5s）         | PASS | 收到 5 条消息（sim_esp32 模拟）    |
| [3] 下行指令测试（发送 ping）    | PASS | 收到响应（模拟回复）               |
| [4] 连续指令吞吐（5条/200ms）   | PASS | 发送 5 条，全部投递，无丢帧          |

**汇总：4/4 通过**

### 5.4 信号传输测试：波形验证

使用 `sim_esp32.py` 以正弦叠加随机噪声模拟 ESP32 堆内存变化：

```python
heap = BASE_HEAP + 20000 * sin(seq * 0.3) + randint(-3000, 3000)
```

**测试参数**：
- 发送间隔：0.8s  
- 发送数量：40 帧  
- 持续时间：约 32s

**实测数据（节选）**：

| seq | uptime_s | free_heap (B) |
|-----|----------|---------------|
| 0   | 0        | 202,679       |
| 5   | 4        | 222,652       |
| 10  | 8        | 202,184       |
| 15  | 12       | 181,895       |
| 20  | 16       | 195,374       |
| 25  | 20       | 218,609       |
| 30  | 24       | 211,063       |
| 35  | 28       | 182,655       |
| 39  | 31       | 183,421       |

**统计结果**：

| 指标      | 值             |
|---------|---------------|
| 最小堆内存   | 177,592 B     |
| 最大堆内存   | 222,652 B     |
| 平均堆内存   | ~200,000 B    |
| 实测包速率   | ~1.25 /s      |
| 丢帧数     | 0             |
| WS 断线次数 | 0             |

**波形表现**：前端 Chart.js 实时渲染了完整的正弦波形（周期约 21 帧），双 Y 轴（Heap / Uptime）均正确显示，Min/Max/Avg 统计实时更新，结果与终端输出一致。

### 5.5 Python PATH 修复记录

**问题**：`D:\python` 未加入用户 PATH，`where python` 解析到 Windows Store 空壳（`AppData\Local\Microsoft\WindowsApps\python.exe`），导致 PlatformIO 等工具找不到可用 Python。

**修复**：
```powershell
$cur = [System.Environment]::GetEnvironmentVariable("PATH","User")
[System.Environment]::SetEnvironmentVariable("PATH","D:\python;" + $cur,"User")
```

同时需在 **Windows 设置 → 应用执行别名** 中关闭 `python.exe` / `python3.exe` 的商店别名，重启 VSCode 后生效。

---

## 6. 已知问题与后续计划

### 6.1 已知问题

| 编号  | 描述                                              | 影响        | 优先级 |
|-----|--------------------------------------------------|-----------|-----|
| P-1 | 前端直接用 `file://` 打开时 Chart.js CDN 需联网加载，离线不可用 | 低（联调时始终联网） | 低   |
| P-2 | 后端 WebSocket 无鉴权，任意客户端均可连接和发送指令               | 局域网内可接受    | 中   |
| P-3 | `sim_esp32.py` 中文输出在 GBK 终端有乱码（不影响功能）          | 无         | 低   |
| P-4 | 下行指令每次发送均创建新 MQTT 连接，高频发送时有延迟               | 当前指令频率低     | 低   |

### 6.2 后续计划

#### 近期（配合硬件调试阶段）

- [ ] 对接真实 ESP32 固件，验证心跳字段与格式是否与后端解析一致
- [ ] 扩展 `processor.py`，支持 STM32 上行的传感器数据帧（ADC、编码器）
- [ ] 前端增加多通道选择（可切换显示不同传感器信号）

#### 中期（上位机软件 V1）

- [ ] 增加数据持久化：将每帧写入本地 CSV / SQLite
- [ ] 增加历史回放功能（从本地数据库重播信号）
- [ ] 实现数字滤波（移动平均、一阶低通）并在前端可视化对比原始/滤波信号

#### 长期（PCB 定型后）

- [ ] 将前端打包为桌面应用（Tauri / Electron），脱离浏览器限制
- [ ] 对下行指令通道增加会话级鉴权
- [ ] 开放 REST API 接口，允许外部 Python 脚本直接推送算法结果到前端展示
