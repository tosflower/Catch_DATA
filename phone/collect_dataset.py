"""ZED 2i 与 ESP32 麦轮车同步采集。按 Ctrl+C 结束并排空写入队列。"""
import argparse
import csv
from datetime import datetime
from pathlib import Path
import queue
import shutil
import signal
import threading
import time

import cv2

from dataset_sync import Telemetry
from wheel_velocity import body_velocity

HEADER = ("timestamp_ns", "left", "right", "vx_m_s", "vy_m_s", "speed_m_s",
          "wz_rad_s", "servo_target_deg", "m1_rpm", "m2_rpm", "m3_rpm", "m4_rpm",
          "wheel_before_ns", "wheel_after_ns", "servo_sample_ns",
          "host_minus_esp_ns", "sync_rtt_ns")


class Rate:
    """在相机帧中按固定时间网格抽取；不重复帧，也不补造缺失图像。"""
    def __init__(self, hz, camera_fps=60):
        self.camera_fps = camera_fps
        self.step = round(1e9/hz)
        self.due = None
        self.previous = 0

    def accept(self, stamp):
        if stamp <= self.previous:
            raise RuntimeError("相机时间戳无效或回退。")
        self.previous = stamp
        if self.due is None:
            # 时间格提前半个相机帧，避免帧间微小抖动导致整帧漏采。
            self.due = stamp - round(0.5e9/self.camera_fps)
        if stamp < self.due:
            return False
        self.due += (1 + (stamp-self.due)//self.step) * self.step
        return True


def save_pair(root, writer, stamp, images, state, ext, index):
    # 两幅图均保存成功后才添加 CSV 行。单侧失败时移除残片。
    # 用已保存的图像对数编号，跳过的帧不占号，时间戳仍写入 CSV。
    names = [f"{side}/{index:04d}.{ext}" for side in ("left", "right")]
    settings = [cv2.IMWRITE_JPEG_QUALITY, 95] if ext == "jpg" else [cv2.IMWRITE_PNG_COMPRESSION, 1]
    vx, vy, wz, speed, *rest = state
    try:
        for name, image in zip(names, images):
            if not cv2.imwrite(str(root/name), image, settings):
                raise OSError(f"无法写入 {name}")
        writer.writerow([stamp, *names, vx, vy, speed, wz, *rest])
    except Exception:
        for name in names:
            (root/name).unlink(missing_ok=True)
        raise


class Recorder(threading.Thread):
    def __init__(self, root, telem, geometry, ext):
        super().__init__(daemon=True)
        self.root, self.telem, self.geometry, self.ext = root, telem, geometry, ext
        self.pending = queue.Queue(maxsize=10)
        self.saved = self.unmatched = self.full = 0
        self.actual_hz = None
        self.error = None

    def run(self):
        try:
            with (self.root/"motion.csv").open("x", newline="", encoding="utf-8") as stream:
                writer = csv.writer(stream)
                writer.writerow(HEADER)
                first_saved = None
                while True:
                    item = self.pending.get()
                    if item is None:
                        return
                    stamp, images = item
                    state = self.telem.match(stamp, self.geometry)
                    if state is None:
                        self.unmatched += 1
                        if self.unmatched >= 10 and not self.saved:
                            raise RuntimeError("连续无法对齐，请检查相机时间戳及 USB 采样。")
                        continue
                    if self.saved % 20 == 0 and shutil.disk_usage(self.root).free < 512*1024**2:
                        raise OSError("磁盘剩余空间不足 512 MiB，停止采集。")
                    save_pair(self.root, writer, stamp, images, state, self.ext, self.saved)
                    stream.flush()
                    # 使用实际保存的图像时间戳，避免把手机预览频率当作采集频率。
                    if first_saved is None:
                        first_saved = stamp
                    elif stamp > first_saved:
                        self.actual_hz = self.saved * 1e9 / (stamp - first_saved)
                    self.saved += 1
        except Exception as error:
            self.error = error

    def check(self):
        if self.error:
            raise RuntimeError(f"数据写入失败：{self.error}") from self.error

    def finish(self):
        while self.is_alive():
            try:
                self.pending.put(None, timeout=.1)
                break
            except queue.Full:
                pass
        self.join()
        print(f"保存 {self.saved} 对，未对齐 {self.unmatched} 对，队列满跳过 {self.full} 对。")
        self.check()


def capture(args, cam, sl, telem, rec, stop):
    mats = (sl.Mat(), sl.Mat())
    views = (sl.VIEW.LEFT, sl.VIEW.RIGHT)
    rate = Rate(args.hz, 60 if args.hz > 30 else 30)
    first = None
    last_print = last_ok = time.monotonic()
    print("开始采集，使用手柄驾驶，Ctrl+C 结束。", flush=True)
    while not stop.is_set():
        rec.check()
        telem.check()
        result = cam.grab()
        if result != sl.ERROR_CODE.SUCCESS:
            if time.monotonic()-last_ok > 3:
                raise RuntimeError(f"相机抓帧失败：{result}")
            time.sleep(.005)
            continue
        last_ok = time.monotonic()
        stamp = cam.get_timestamp(sl.TIME_REFERENCE.IMAGE).get_nanoseconds()
        if abs(time.time_ns() - stamp) > 1_000_000_000:
            raise RuntimeError("ZED 图像时间与系统时间相差超过一秒。")
        if first is None:
            first = stamp
        if args.duration and stamp-first >= args.duration*1e9:
            break
        if not rate.accept(stamp):
            continue
        if rec.pending.full():
            rec.full += 1
            continue
        # 必须在下一次 grab 前获取同帧的两幅校正图，并复制出 SDK 复用的缓冲区。
        images = []
        for mat, view in zip(mats, views):
            if cam.retrieve_image(mat, view) != sl.ERROR_CODE.SUCCESS:
                raise RuntimeError(f"读取 {view} 失败")
            images.append(cv2.cvtColor(mat.get_data(), cv2.COLOR_BGRA2BGR))
        rec.pending.put_nowait((stamp, images))
        if last_ok-last_print >= 2:
            print(f"已保存 {rec.saved} 对，未对齐 {rec.unmatched}，积压 {rec.pending.qsize()}，"
                  f"队列满跳过 {rec.full}", flush=True)
            last_print = last_ok


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--hz", type=float, default=10, help="目标采集频率，默认 10 Hz")
    parser.add_argument("--duration", type=float, default=0, help="秒，0 表示持续采集")
    parser.add_argument("--resolution", choices=["720", "1080"], default="720")
    parser.add_argument("--format", choices=["jpg", "png"], default="jpg")
    parser.add_argument("--port", default="auto")
    parser.add_argument("--check-car", action="store_true", help="只验证车辆数据，不打开相机，不发运动指令")
    parser.add_argument("--output", type=Path, default=Path(__file__).resolve().parents[1]/"datasets")
    parser.add_argument("--diameter", type=float, default=.08)
    parser.add_argument("--wheelbase", type=float, default=.22)
    parser.add_argument("--track", type=float, default=.22)
    args = parser.parse_args()
    maximum = 50 if args.resolution == "720" else 30
    if not 0 < args.hz <= maximum or not 0 <= args.duration < float("inf"):
        parser.error(f"该分辨率要求 0 < hz <= {maximum}，duration 需为非负有限秒数")
    geometry = (args.diameter, args.wheelbase, args.track)
    body_velocity((0, 0, 0, 0), *geometry)
    cam = None
    stop = threading.Event()
    signal.signal(signal.SIGINT, lambda *_: stop.set())
    signal.signal(signal.SIGTERM, lambda *_: stop.set())
    telem = None
    try:
        if not args.check_car:
            import pyzed.sl as sl
            init = sl.InitParameters()
            init.camera_resolution = sl.RESOLUTION.HD720 if args.resolution == "720" else sl.RESOLUTION.HD1080
            init.camera_fps = 60 if args.hz > 30 else 30
            init.depth_mode = sl.DEPTH_MODE.NONE
            cam = sl.Camera()
            result = cam.open(init)
            if result != sl.ERROR_CODE.SUCCESS:
                raise RuntimeError(f"ZED 打开失败：{result}")
            # 在串口计时开始前完成首帧抓取和双目图像缓冲区初始化。
            warmup = sl.Mat()
            until = time.monotonic() + 5
            while cam.grab() != sl.ERROR_CODE.SUCCESS:
                if stop.is_set():
                    return
                if time.monotonic() >= until:
                    raise RuntimeError("ZED 首帧预热超时")
                time.sleep(.01)
            for eye in (sl.VIEW.LEFT, sl.VIEW.RIGHT):
                if cam.retrieve_image(warmup, eye) != sl.ERROR_CODE.SUCCESS:
                    raise RuntimeError(f"ZED 预热失败：{eye}")
            print("双目预热完成，启动独立车辆采集进程。", flush=True)
        if stop.is_set():
            return
        telem = Telemetry(args.port)
        telem.start()
        until = time.monotonic()+6
        while not stop.is_set():
            telem.check()
            with telem.lock:
                if len(telem.samples) >= 5:
                    break
            if time.monotonic() > until:
                raise RuntimeError("ESP32 采样准备超时")
            time.sleep(.02)
        if stop.is_set():
            return
        with telem.lock:
            sample = telem.samples[-1]
            rtt = telem.clocks[-1][1]
        print(f"车辆通信正常，板端时间 {sample.end_us/1e6:.2f} s，往返 {rtt/1e6:.2f} ms，"
              f"四轮 RPM {sample.rpm}，舵机目标 {sample.angle}°", flush=True)
        if args.check_car:
            return
        telem.check()
        root = args.output / datetime.now().strftime("%Y%m%d_%H%M%S_%f")
        root.mkdir(parents=True)
        for eye in ("left", "right"):
            (root/eye).mkdir()
        print(f"数据目录 {root}，目标 {args.hz:g} Hz，每目 HD{args.resolution}，{args.format}", flush=True)
        rec = Recorder(root, telem, geometry, args.format)
        rec.start()
        try:
            capture(args, cam, sl, telem, rec, stop)
        finally:
            rec.finish()
        if not rec.saved:
            raise RuntimeError("没有保存有效同步样本。")
    finally:
        if telem is not None and telem.worker.pid is not None:
            telem.done.set()
            telem.join(timeout=2)
        if cam is not None:
            cam.close()


if __name__ == "__main__":
    try:
        main()
    except (OSError, RuntimeError, ValueError, ImportError) as exc:
        raise SystemExit(str(exc)) from exc
