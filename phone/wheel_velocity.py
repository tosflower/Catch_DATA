"""通过 USB3 记录手柄驾驶时的麦轮底盘速度。运行时保持麦轮模式。"""
import argparse
import csv
import math
from datetime import datetime
from pathlib import Path
import time
from types import SimpleNamespace

from control import Controller, ZERO
from usb_link import UsbLink


def body_velocity(rpm, diameter=0.080, wheelbase=0.220, track=0.220):
    """按 main/drive.c 的 M1～M4 逻辑顺序，返回前进、左移、偏航和速率。"""
    if not all(math.isfinite(x) and x > 0 for x in (diameter, wheelbase, track)):
        raise ValueError("轮径、轴距、轮距必须是正数，单位为米")
    if not all(map(math.isfinite, rpm)):
        raise ValueError("编码器轮速无效")
    a, b, c, d = (r * math.pi * diameter / 60 for r in rpm)
    vx = (a + b + c + d) / 4
    vy = (-a + b - c + d) / 4
    wz = (a - b - c + d) / (2 * (wheelbase + track))
    return vx, vy, wz, math.hypot(vx, vy)


def record(link, stream, geometry):
    car = SimpleNamespace(ctrl=Controller())
    writer = csv.writer(stream)
    writer.writerow(["host_unix_ns", "board_reply_ms", "m1_rpm", "m2_rpm", "m3_rpm",
                     "m4_rpm", "vx_m_s", "vy_m_s", "wz_rad_s", "speed_m_s"])
    last_print = -math.inf
    deadline = time.monotonic() + 5
    while True:
        now = time.monotonic()
        count = link.count
        link.receive(car, now)
        if link.count != count:
            if car.wheels is None:
                raise ValueError("无效轮速，采集停止")
            # 板端时间是本次 USB 应答时刻，不是 PCNT 采样时刻。
            vx, vy, wz, speed = body_velocity(car.wheels, *geometry)
            writer.writerow([time.time_ns(), link.stamp, *car.wheels, vx, vy, wz, speed])
            deadline = now + 2
            if now - last_print >= .2:
                print(f"vx={vx:+.3f}  vy={vy:+.3f}  speed={speed:.3f} m/s  "
                      f"wz={wz:+.3f} rad/s", flush=True)
                stream.flush()
                last_print = now
        if now >= deadline:
            raise RuntimeError("未收到新的 USB 轮速反馈，请检查连接和串口占用。")
        # 只用零速请求交换反馈，不接管蓝牙手柄。轮速约每 20 ms 刷新。
        if now - link.sent >= .020:
            link.transmit(ZERO, now)
        time.sleep(.001)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", default="auto")
    parser.add_argument("--diameter", type=float, default=.080, help="轮径，米")
    parser.add_argument("--wheelbase", type=float, default=.220, help="轴距，米")
    parser.add_argument("--track", type=float, default=.220, help="轮距，米")
    args = parser.parse_args()
    geometry = (args.diameter, args.wheelbase, args.track)
    body_velocity((0, 0, 0, 0), *geometry)
    path = Path(__file__).resolve().parents[1] / "build" / datetime.now().strftime("wheel-velocity-%Y%m%d-%H%M%S.csv")
    path.parent.mkdir(exist_ok=True)
    link = UsbLink(args.port)
    try:
        with path.open("x", newline="", encoding="utf-8") as stream:
            print(f"保存至 {path}，按 Ctrl+C 结束采集")
            record(link, stream, geometry)
    except KeyboardInterrupt:
        print("采集已结束。")
    finally:
        link.close()


if __name__ == "__main__":
    try:
        main()
    except (OSError, RuntimeError, ValueError) as error:
        raise SystemExit(str(error)) from error
