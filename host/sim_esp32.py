"""
模拟 ESP32 持续向 device/data 发布心跳数据
用法: python sim_esp32.py [--interval 1.0] [--count 0]
  --interval  发送间隔秒数（默认 1.0）
  --count     发送总条数，0 表示无限循环（默认 0）
"""
import argparse
import json
import math
import random
import time

import paho.mqtt.client as mqtt

BROKER    = "127.0.0.1"
PORT      = 1883
TOPIC     = "device/data"
BASE_HEAP = 200_000   # 模拟基准堆内存


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--interval", type=float, default=1.0)
    parser.add_argument("--count",    type=int,   default=0)
    args = parser.parse_args()

    client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id="esp32_sim")
    client.connect(BROKER, PORT, keepalive=30)
    client.loop_start()
    time.sleep(0.5)

    print(f"[SIM] 开始发布心跳到 {TOPIC}，间隔 {args.interval}s（Ctrl-C 停止）")

    seq = 0
    start = time.time()
    try:
        while args.count == 0 or seq < args.count:
            uptime = int(time.time() - start)
            # 模拟堆内存：基准值 + 正弦波动 + 随机噪声
            heap = int(
                BASE_HEAP
                + 20_000 * math.sin(seq * 0.3)
                + random.randint(-3000, 3000)
            )
            payload = json.dumps({"seq": seq, "uptime_s": uptime, "free_heap": heap})
            client.publish(TOPIC, payload)
            print(f"  ↑ seq={seq:4d}  uptime={uptime:4d}s  heap={heap:,}B")
            seq += 1
            time.sleep(args.interval)
    except KeyboardInterrupt:
        print(f"\n[SIM] 已停止，共发送 {seq} 条。")

    client.loop_stop()
    client.disconnect()


if __name__ == "__main__":
    main()
