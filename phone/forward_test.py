"""四轮架空测试：USB3 直连，低速前进并记录编码器反馈。"""
import argparse
from pathlib import Path
import time
from types import SimpleNamespace

import serial
from control import Controller, ZERO
from usb_link import UsbLink


def run(link, seconds, report):
    car = SimpleNamespace(ctrl=Controller())
    # 仅握手阶段放宽写入等待。运动时沿用原来的短超时。
    normal_timeout = link.port.write_timeout
    link.port.write_timeout = 1.0
    attempts = 0
    deadline = time.monotonic() + 5
    start = None
    last_feedback = [0.0] * 4
    last_print = -1.0
    while True:
        now = time.monotonic()
        link.receive(car, now)
        if start is None:
            if now >= deadline:
                raise RuntimeError(f"已写入 {attempts} 个零速握手包，未收到有效 XTS2 应答。未发送前进指令。")
            if not link.ready:
                if now - link.sent >= .16:
                    attempts += 1
                    try:
                        link.transmit(ZERO, now)
                    except serial.SerialTimeoutException as exc:
                        raise RuntimeError(f"第 {attempts} 个零速握手包写超时（1 秒），未发送前进指令。") from exc
                time.sleep(.005)
                continue
            link.port.write_timeout = normal_timeout
            report(f"USB3 握手成功，板端运行时间 {link.stamp / 1000:.2f} 秒，四轮 RPM {car.wheels}")
            if seconds == 0:
                return
            if car.wheels is None or any(abs(r) > 3 for r in car.wheels):
                raise RuntimeError("初始轮速无效或车轮仍在转动，取消测试。")
            start = now
            report("开始前进 0.08 m/s，轮速顺序为 M1 M2 M3 M4。")
        elapsed = now - start
        if elapsed >= seconds:
            return
        # 丢失会话后不得自动重启前进。
        if not link.session or now - car.wheels_at > .22:
            raise RuntimeError("USB 应答超时，终止测试。")
        if link.ready and now - link.sent >= .05:
            rpm = car.wheels
            if rpm is None:
                raise RuntimeError("轮速数据无效。")
            if elapsed - last_print >= .2:
                report(f"{elapsed:4.1f}s RPM " + " ".join(f"{r:6.1f}" for r in rpm))
                last_print = elapsed
            for i, r in enumerate(rpm):
                if r > 1:
                    last_feedback[i] = elapsed
                if r < -5 or r > 60:
                    raise RuntimeError(f"M{i+1} 轮速异常 {r:.1f} RPM。")
            missing = [f"M{i+1}" for i, t in enumerate(last_feedback) if elapsed-t > .8]
            if missing:
                raise RuntimeError("、".join(missing) + " 持续未检测到正向轮速，提前结束。")
            link.transmit((.08, 0, 0), now)
        time.sleep(.005)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check-only", action="store_true", help="只发送零速握手，不发前进指令")
    parser.add_argument("--seconds", type=int, default=5, choices=range(1, 31), metavar="1-30")
    args = parser.parse_args()
    port = "/dev/ttyACM0"
    serial_id = Path("/sys/class/tty/ttyACM0/device/../serial")
    if not serial_id.exists() or serial_id.read_text().strip() != "E8:F6:0A:DC:55:70":
        raise SystemExit("未找到当前小车的 USB3 串口，未发送指令。")
    log = Path(__file__).resolve().parents[1] / "build" / "forward-test.log"
    log.parent.mkdir(exist_ok=True)
    with log.open("a", encoding="utf-8") as out:
        def report(message):
            print(message, flush=True)
            print(time.strftime("%F %T"), message, file=out, flush=True)

        try:
            link = UsbLink(port)
            try:
                run(link, 0 if args.check_only else args.seconds, report)
                report("零速检查完成。" if args.check_only else "已达到设定时长。")
            finally:
                # close 发送零速握手释放 USB 控制，随后关闭串口。
                link.close()
                report("已结束发送并关闭串口。")
        except KeyboardInterrupt:
            report("手动中断。")
        except (RuntimeError, serial.SerialException) as exc:
            report(str(exc))
            raise SystemExit(1)


if __name__ == "__main__":
    main()
