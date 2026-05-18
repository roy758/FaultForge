"""
debug_monitor.py — 双通道数据对比工具
用法:
  python debug_monitor.py --stm32-port COM3 --stm32-baud 115200 \
                          --ws-url ws://localhost:8000/ws
"""

import argparse
import asyncio
import json
import struct
import time
import threading
from collections import defaultdict
from datetime import datetime

import serial
import websockets


# ── CRC16-MODBUS（与固件保持一致）─────────────────────────────
def crc16_modbus(data: bytes) -> int:
    crc = 0xFFFF
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = (crc >> 1) ^ 0xA001 if crc & 1 else crc >> 1
    return crc


# ── 协议帧解析器（对应 protocol.c 的状态机）──────────────────
class FrameParser:
    HEADER_B1, HEADER_B2 = 0xAA, 0x55
    MAX_DATA = 200

    def __init__(self):
        self.reset()

    def reset(self):
        self._buf = bytearray()
        self._state = 'H1'
        self._data_len = 0

    def feed(self, byte: int):
        """逐字节喂入；返回完整帧 dict 或 None"""
        if self._state == 'H1':
            if byte == self.HEADER_B1:
                self._buf = bytearray([byte])
                self._state = 'H2'
        elif self._state == 'H2':
            if byte == self.HEADER_B2:
                self._buf.append(byte)
                self._state = 'TYPE'
            else:
                self.reset()
                if byte == self.HEADER_B1:
                    self._buf = bytearray([byte])
                    self._state = 'H2'
        elif self._state == 'TYPE':
            self._buf.append(byte)
            self._state = 'LEN'
        elif self._state == 'LEN':
            if byte > self.MAX_DATA:
                self.reset()
            else:
                self._buf.append(byte)
                self._data_len = byte
                self._state = 'DATA' if byte else 'CRC_L'
        elif self._state == 'DATA':
            self._buf.append(byte)
            if len(self._buf) == 4 + self._data_len:
                self._state = 'CRC_L'
        elif self._state == 'CRC_L':
            self._buf.append(byte)
            self._state = 'CRC_H'
        elif self._state == 'CRC_H':
            self._buf.append(byte)
            result = self._try_parse()
            self.reset()
            return result
        return None

    def _try_parse(self):
        raw = bytes(self._buf)
        dlen = raw[3]
        expected = crc16_modbus(raw[2:4 + dlen])
        actual = raw[4 + dlen] | (raw[5 + dlen] << 8)
        if expected != actual:
            return None
        frame_type = raw[2]
        data = raw[4:4 + dlen]
        return {'type': frame_type, 'data': data, 'raw': raw}


FRAME_TYPES = {0x01: 'HB', 0x02: 'DATA', 0x03: 'CMD',
               0x04: 'ACK', 0x05: 'STATUS_REQ', 0x06: 'STATUS_RSP'}


def parse_heartbeat(data: bytes):
    if len(data) < 9:
        return {}
    device_id, seq, uptime = struct.unpack_from('<BII', data)
    return {'device_id': device_id, 'seq': seq, 'uptime_s': uptime}


# ── 颜色输出 ────────────────────────────────────────────────────
class C:
    GREEN  = '\033[92m'
    YELLOW = '\033[93m'
    RED    = '\033[91m'
    CYAN   = '\033[96m'
    RESET  = '\033[0m'
    BOLD   = '\033[1m'


def ts():
    return datetime.now().strftime('%H:%M:%S.%f')[:12]


# ── 统计 ────────────────────────────────────────────────────────
class Stats:
    def __init__(self):
        self.stm32_sent   = 0
        self.esp32_recv   = 0
        self.matched      = 0
        self.latencies    = []
        self.start        = time.time()
        self._pending: dict[int, float] = {}  # seq → send_time

    def stm32_frame(self, seq: int):
        self.stm32_sent += 1
        self._pending[seq] = time.time()

    def esp32_frame(self, seq: int):
        self.esp32_recv += 1
        if seq in self._pending:
            lat = (time.time() - self._pending.pop(seq)) * 1000
            self.latencies.append(lat)
            self.matched += 1
            return lat
        return None

    def summary(self):
        elapsed = time.time() - self.start
        lats = self.latencies
        print(f"\n{C.BOLD}=== {elapsed:.0f}s Summary ==={C.RESET}")
        print(f"  STM32 frames sent    : {self.stm32_sent}")
        print(f"  ESP32 frames received: {self.esp32_recv}")
        match_rate = (self.matched / self.stm32_sent * 100
                      if self.stm32_sent else 0)
        color = C.GREEN if match_rate >= 95 else C.YELLOW
        print(f"  Match rate           : {color}{match_rate:.1f}%{C.RESET}")
        if lats:
            print(f"  Avg latency         : {sum(lats)/len(lats):.1f} ms")
            print(f"  Max latency         : {max(lats):.1f} ms")
        self.start = time.time()


# ── STM32 调试串口监听线程 ──────────────────────────────────────
def stm32_listener(port: str, baud: int, stats: Stats, loop):
    parser = FrameParser()
    try:
        ser = serial.Serial(port, baud, timeout=0.1)
    except serial.SerialException as e:
        print(f"{C.RED}[ERR] Cannot open {port}: {e}{C.RESET}")
        return

    print(f"{C.GREEN}[SYS] STM32 port {port} opened{C.RESET}")

    while True:
        raw = ser.read(256)
        for b in raw:
            frame = parser.feed(b)
            if frame is None:
                continue
            ftype = FRAME_TYPES.get(frame['type'], f"0x{frame['type']:02X}")

            if frame['type'] == 0x01:   # 心跳帧
                hb = parse_heartbeat(frame['data'])
                seq = hb.get('seq', -1)
                stats.stm32_frame(seq)
                print(f"{ts()} {C.CYAN}[STM32-TX]{C.RESET} "
                      f"type={ftype} seq={seq} uptime={hb.get('uptime_s')}s")
            elif frame['type'] == 0x02:  # 数据帧
                seq = stats.stm32_sent  # 用计数替代
                stats.stm32_frame(seq)
                print(f"{ts()} {C.CYAN}[STM32-DATA]{C.RESET} "
                      f"len={len(frame['data'])} "
                      f"payload={frame['data'][:32]!r}")
            else:
                print(f"{ts()} {C.CYAN}[STM32]{C.RESET} "
                      f"type={ftype} len={len(frame['data'])}")


# ── WebSocket 监听协程 ──────────────────────────────────────────
async def ws_listener(ws_url: str, stats: Stats):
    print(f"{C.GREEN}[SYS] Connecting WebSocket {ws_url}{C.RESET}")
    while True:
        try:
            async with websockets.connect(ws_url) as ws:
                print(f"{C.GREEN}[SYS] WebSocket connected{C.RESET}")
                async for msg in ws:
                    try:
                        frame = json.loads(msg)
                    except json.JSONDecodeError:
                        continue

                    tags   = frame.get('tags', [])
                    parsed = frame.get('parsed') or {}
                    source = parsed.get('source', frame.get('source', '?'))

                    if 'heartbeat' in tags and source == 'esp32':
                        seq = parsed.get('seq', -1)
                        lat = stats.esp32_frame(seq)
                        lat_str = (f"{C.GREEN}latency={lat:.1f}ms{C.RESET}"
                                   if lat is not None else "")
                        match_str = (f"{C.GREEN}MATCH ✓{C.RESET}"
                                     if lat is not None else f"{C.YELLOW}NO-MATCH{C.RESET}")
                        print(f"{ts()} {C.GREEN}[ESP32-WS]{C.RESET} "
                              f"seq={seq} uptime={parsed.get('uptime_s')}s "
                              f"{lat_str} {match_str}")
                    elif source == 'stm32':
                        seq = parsed.get('seq', stats.esp32_recv)
                        lat = stats.esp32_frame(seq)
                        lat_str = (f"{C.GREEN}latency={lat:.1f}ms{C.RESET}"
                                   if lat is not None else "")
                        print(f"{ts()} {C.GREEN}[STM32-WS]{C.RESET} "
                              f"seq={seq} {lat_str}")
                    elif frame.get('raw'):
                        print(f"{ts()} {C.YELLOW}[RAW]{C.RESET} {frame['raw'][:80]}")

        except Exception as e:
            print(f"{C.RED}[ERR] WS: {e} — retry in 3s{C.RESET}")
            await asyncio.sleep(3)


# ── 定时汇总 ────────────────────────────────────────────────────
async def summary_loop(stats: Stats, interval: int = 10):
    while True:
        await asyncio.sleep(interval)
        stats.summary()


# ── 入口 ────────────────────────────────────────────────────────
async def main_async(args):
    stats = Stats()
    loop  = asyncio.get_event_loop()

    # STM32 串口在独立线程中运行（serial 是阻塞 IO）
    t = threading.Thread(target=stm32_listener,
                         args=(args.stm32_port, args.stm32_baud, stats, loop),
                         daemon=True)
    t.start()

    await asyncio.gather(
        ws_listener(args.ws_url, stats),
        summary_loop(stats, args.summary_interval),
    )


def main():
    parser = argparse.ArgumentParser(description='ESP32↔STM32 双通道对比监视器')
    parser.add_argument('--stm32-port',       default='COM3')
    parser.add_argument('--stm32-baud',       type=int, default=115200)
    parser.add_argument('--ws-url',           default='ws://localhost:8000/ws')
    parser.add_argument('--summary-interval', type=int, default=10,
                        help='汇总输出间隔（秒）')
    args = parser.parse_args()

    print(f"{C.BOLD}ESP32↔STM32 Debug Monitor{C.RESET}")
    print(f"  STM32 串口: {args.stm32_port} @ {args.stm32_baud}")
    print(f"  WebSocket : {args.ws_url}\n")

    asyncio.run(main_async(args))


if __name__ == '__main__':
    main()
