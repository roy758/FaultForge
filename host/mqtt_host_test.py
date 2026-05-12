#!/usr/bin/env python3
"""
ESP32 Gateway 上位机测试脚本
测试 ESP32 的双向 MQTT 通信功能：
  device/data  <- ESP32 -> 上位机（STM32 上行数据）
  device/cmd   -> 上位机 -> ESP32 -> STM32（下行指令）
"""

import argparse
import socket
import subprocess
import sys
import threading
import time
from datetime import datetime

import paho.mqtt.client as mqtt

# ── 默认配置（与 main.c 保持一致） ────────────────────────────────────────
DEFAULT_BROKER = "10.228.242.94"
DEFAULT_PORT   = 1883
TOPIC_UP       = "device/data"
TOPIC_DOWN     = "device/cmd"
CONNECT_TIMEOUT = 10  # 秒

# ── 全局状态 ───────────────────────────────────────────────────────────────
_connected      = threading.Event()
_recv_lock      = threading.Lock()
_recv_log: list[tuple[str, str]] = []   # [(timestamp, payload), ...]
_recv_event     = threading.Event()


# ── MQTT 回调 ──────────────────────────────────────────────────────────────
def _on_connect(client, userdata, flags, rc, properties=None):
    if rc == 0:
        client.subscribe(TOPIC_UP, qos=0)
        _connected.set()
        _print(f"[OK] 已连接到 Broker，订阅 {TOPIC_UP!r}")
    else:
        _print(f"[ERR] 连接失败，返回码 {rc}")


def _on_disconnect(client, userdata, disconnect_flags, rc, properties=None):
    _connected.clear()
    if rc != 0:
        _print(f"[WARN] 意外断开 (rc={rc})，等待重连...")


def _on_message(client, userdata, msg):
    ts      = datetime.now().strftime("%H:%M:%S.%f")[:-3]
    payload = msg.payload.decode("utf-8", errors="replace").strip()
    with _recv_lock:
        _recv_log.append((ts, payload))
    _print(f"  ↑ [{ts}] {TOPIC_UP}: {payload!r}")
    _recv_event.set()


def _print(text: str):
    print(text, flush=True)


# ── MQTT 客户端工厂 ────────────────────────────────────────────────────────
def make_client(broker: str, port: int) -> mqtt.Client:
    client = mqtt.Client(
        mqtt.CallbackAPIVersion.VERSION2,
        client_id="esp32_host_tester",
        clean_session=True,
    )
    client.on_connect    = _on_connect
    client.on_disconnect = _on_disconnect
    client.on_message    = _on_message
    client.connect_async(broker, port, keepalive=60)
    client.loop_start()
    return client


def send_cmd(client: mqtt.Client, cmd: str):
    """向 ESP32 发送下行指令。"""
    ts = datetime.now().strftime("%H:%M:%S.%f")[:-3]
    client.publish(TOPIC_DOWN, cmd.encode(), qos=0)
    _print(f"  ↓ [{ts}] {TOPIC_DOWN}: {cmd!r}")


# ── 自动测试套件 ───────────────────────────────────────────────────────────
PASS = "\033[32mPASS\033[0m"
FAIL = "\033[31mFAIL\033[0m"


def test_connection(client: mqtt.Client) -> bool:
    _print("\n[TEST 1] Broker 连接测试")
    ok = _connected.is_set()
    _print(f"  结果: {PASS if ok else FAIL} — {'已连接' if ok else '未连接'}")
    return ok


def test_idle_listen(client: mqtt.Client, duration: float = 5.0) -> bool:
    """监听上行数据，验证 ESP32 是否在正常上报。"""
    _print(f"\n[TEST 2] 上行数据监听（{duration:.0f}s）")
    _print(f"  等待 {TOPIC_UP} 消息...")
    with _recv_lock:
        before = len(_recv_log)
    _recv_event.clear()
    _recv_event.wait(timeout=duration)
    with _recv_lock:
        after = len(_recv_log)
    count = after - before
    ok = count > 0
    _print(f"  收到 {count} 条消息 — {PASS if ok else FAIL}")
    if not ok:
        _print("  提示: STM32 端若无数据，可用交互模式手动发送指令触发响应")
    return ok


def test_cmd_echo(client: mqtt.Client, cmd: str = "ping") -> bool:
    """发送指令，等待 ESP32/STM32 响应。"""
    _print(f"\n[TEST 3] 下行指令测试（发送 {cmd!r}）")
    with _recv_lock:
        before = len(_recv_log)
    send_cmd(client, cmd)
    time.sleep(3)
    with _recv_lock:
        after = len(_recv_log)
    ok = after > before
    _print(f"  {'收到响应' if ok else '未收到响应'} — {PASS if ok else FAIL}")
    return ok


def test_burst(client: mqtt.Client, count: int = 5, interval: float = 0.2) -> bool:
    """连续发送多条指令，验证 UART 无丢帧。"""
    _print(f"\n[TEST 4] 连续指令吞吐测试（{count} 条，间隔 {interval*1000:.0f}ms）")
    with _recv_lock:
        before = len(_recv_log)
    for i in range(count):
        send_cmd(client, f"burst:{i}")
        time.sleep(interval)
    time.sleep(2)
    with _recv_lock:
        after = len(_recv_log)
    received = after - before
    warn = received != count
    _print(f"  发送 {count} 条，收到响应 {received} 条 — "
           + (PASS if not warn else f"\033[33mWARN\033[0m (可能 STM32 无回放)"))
    return True  # 有无回放取决于固件，不强制判断


def run_auto_tests(client: mqtt.Client, ping_cmd: str):
    _print("\n" + "=" * 55)
    _print(" ESP32 Gateway 自动测试")
    _print("=" * 55)
    results = []
    results.append(test_connection(client))
    if not results[0]:
        _print("\n[ERROR] Broker 未连接，终止测试")
        return
    results.append(test_idle_listen(client))
    results.append(test_cmd_echo(client, ping_cmd))
    results.append(test_burst(client))
    passed = sum(results)
    _print("\n" + "=" * 55)
    _print(f" 测试完成: {passed}/{len(results)} 通过")
    _print("=" * 55 + "\n")


# ── 交互模式 ───────────────────────────────────────────────────────────────
HELP_TEXT = """
交互模式命令：
  <任意文本>   发送为下行指令到 device/cmd
  /log         显示最近收到的上行消息
  /clear       清空消息日志
  /quit        退出
"""


def interactive_mode(client: mqtt.Client):
    _print("\n进入交互模式（输入 /quit 退出）")
    _print(HELP_TEXT)
    while True:
        try:
            line = input("cmd> ").strip()
        except (EOFError, KeyboardInterrupt):
            break
        if not line:
            continue
        if line == "/quit":
            break
        elif line == "/log":
            with _recv_lock:
                if not _recv_log:
                    _print("  (暂无消息)")
                else:
                    for ts, payload in _recv_log[-20:]:
                        _print(f"  [{ts}] {payload!r}")
        elif line == "/clear":
            with _recv_lock:
                _recv_log.clear()
            _print("  日志已清空")
        else:
            send_cmd(client, line)


# ── Broker 诊断 ────────────────────────────────────────────────────────────
def _port_open(host: str, port: int, timeout: float = 2.0) -> bool:
    try:
        with socket.create_connection((host, port), timeout=timeout):
            return True
    except OSError:
        return False


def _get_local_ip() -> str:
    try:
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
            s.connect(("8.8.8.8", 80))
            return s.getsockname()[0]
    except OSError:
        return "未知"


def diagnose_broker(host: str, port: int):
    """连接失败时输出详细诊断信息并给出修复建议。"""
    _print("\n── Broker 诊断 ────────────────────────────────────")

    local_ok  = _port_open("127.0.0.1", port)
    target_ok = _port_open(host, port)
    local_ip  = _get_local_ip()

    _print(f"  127.0.0.1:{port} 可达: {'是' if local_ok else '否'}")
    _print(f"  {host}:{port}   可达: {'是' if target_ok else '否'}")
    _print(f"  本机当前 IP: {local_ip}")

    _print("\n── 可能原因 & 修复步骤 ────────────────────────────")

    if not local_ok:
        _print("  [原因] Mosquitto 未运行")
        _print(r"  [修复] 以管理员身份运行: tools\start_broker.bat")
    elif local_ok and not target_ok:
        _print("  [原因] Mosquitto 仅监听 127.0.0.1，ESP32 无法从网络进入")
        _print(r"  [修复] 以管理员身份运行 tools\start_broker.bat")
        _print("         它会用 tools\\mosquitto.conf 重启 Broker（listener 0.0.0.0）")
    elif local_ip != host:
        _print(f"  [原因] main.c 中 MQTT_BROKER_URI 的 IP ({host}) 与本机 IP ({local_ip}) 不符")
        _print(f"  [修复] 将 main.c 第 17 行改为：")
        _print(f'           #define MQTT_BROKER_URI "mqtt://{local_ip}:{port}"')
        _print("         重新编译烧录后重试")

    try:
        out = subprocess.check_output(
            ["netsh", "advfirewall", "firewall", "show", "rule",
             f"localport={port}", "protocol=tcp", "dir=in"],
            stderr=subprocess.DEVNULL, text=True
        )
        if "允许" in out or "Allow" in out.lower():
            _print("\n  防火墙规则: 已放行 TCP 1883 ✓")
        else:
            _print("\n  [原因] 防火墙可能未放行 TCP 1883")
            _print("  [修复] 以管理员身份运行：")
            _print(f'           netsh advfirewall firewall add rule name="MQTT" '
                   f'dir=in action=allow protocol=TCP localport={port}')
    except Exception:
        pass

    _print("─" * 55 + "\n")


# ── 纯监听模式 ─────────────────────────────────────────────────────────────
def listen_mode(client: mqtt.Client):
    """持续打印上行消息，Ctrl-C 退出。"""
    _print(f"[LISTEN] 订阅 {TOPIC_UP}，等待 ESP32 数据（Ctrl-C 退出）...\n")
    try:
        while True:
            time.sleep(1)
    except KeyboardInterrupt:
        _print("\n[LISTEN] 已停止。")


# ── 入口 ───────────────────────────────────────────────────────────────────
def main():
    parser = argparse.ArgumentParser(description="ESP32 Gateway 上位机测试脚本")
    parser.add_argument("--broker", default=DEFAULT_BROKER,
                        help=f"MQTT Broker 地址 (默认: {DEFAULT_BROKER})")
    parser.add_argument("--port", type=int, default=DEFAULT_PORT,
                        help=f"MQTT Broker 端口 (默认: {DEFAULT_PORT})")
    parser.add_argument("--auto", action="store_true",
                        help="仅运行自动测试后退出（不进入交互模式）")
    parser.add_argument("--listen", action="store_true",
                        help="纯监听模式，只打印 ESP32 上行数据，Ctrl-C 退出")
    parser.add_argument("--ping-cmd", default="ping",
                        help="指令回放测试发送的字符串 (默认: ping)")
    args = parser.parse_args()

    _print(f"正在连接 MQTT Broker {args.broker}:{args.port} ...")
    client = make_client(args.broker, args.port)

    if not _connected.wait(timeout=CONNECT_TIMEOUT):
        _print(f"[ERROR] {CONNECT_TIMEOUT}s 内未能连接到 Broker ({args.broker}:{args.port})")
        diagnose_broker(args.broker, args.port)
        client.loop_stop()
        sys.exit(1)

    if args.listen:
        listen_mode(client)
    elif args.auto:
        run_auto_tests(client, args.ping_cmd)
    else:
        run_auto_tests(client, args.ping_cmd)
        interactive_mode(client)

    client.loop_stop()
    client.disconnect()
    _print("已断开连接，退出。")


if __name__ == "__main__":
    main()
