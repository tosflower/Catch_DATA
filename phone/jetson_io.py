"""Jetson host metrics and latest-frame camera adapters. Capture never blocks the drive loop."""
from pathlib import Path
import os
import threading
import time


class Camera:
    def __init__(self, source):
        self.source = source
        self.kind = source.partition(":")[0]
        self.frame = (0., b"")
        self.message = "未启用相机" if source == "none" else "等待视频源"
        self.done = threading.Event()
        if self.kind not in ("none", "ros"):
            threading.Thread(target=self.run, daemon=True).start()

    def latest(self):
        stamp, data = self.frame
        return data if time.monotonic()-stamp < 1.5 else b""

    def put(self, data):
        if 0 < len(data) <= 2000000 and data.startswith(b"\xff\xd8") and data.endswith(b"\xff\xd9"):
            self.frame = (time.monotonic(), data)
            self.message = "画面已过期"

    def run(self):
        if self.kind == "file":
            path = Path(self.source[5:])
            prev = None
            while not self.done.wait(.08):
                try:
                    stamp = path.stat().st_mtime_ns
                    if stamp != prev:
                        self.put(path.read_bytes())
                        prev = stamp
                except OSError:
                    self.message = "等待 Jetson 写入 JPEG"
            return
        try:
            import cv2
        except ImportError:
            self.message = "缺少 python3-opencv"
            return
        arg = self.source.partition(":")[2]
        while not self.done.is_set():
            cap = None
            try:
                if self.kind == "usb":
                    cap = cv2.VideoCapture(int(arg) if arg.isdecimal() else arg)
                elif self.kind == "gst":
                    cap = cv2.VideoCapture(arg, cv2.CAP_GSTREAMER)
                elif self.kind == "stream":
                    cap = cv2.VideoCapture(arg)
                else:
                    self.message = "未知视频源"
                    return
                cap.set(cv2.CAP_PROP_BUFFERSIZE, 1)
                last = 0.
                while not self.done.is_set() and cap.isOpened():
                    ok, image = cap.read()
                    if not ok:
                        break
                    now = time.monotonic()
                    if now-last < .1:
                        continue
                    last = now
                    h, w = image.shape[:2]
                    if w > 800:
                        image = cv2.resize(image, (800, max(1, round(800*h/w))))
                    ok, buf = cv2.imencode(".jpg", image, [cv2.IMWRITE_JPEG_QUALITY, 75])
                    if ok:
                        self.put(buf.tobytes())
            except Exception:
                self.message = "视频读取失败"
            finally:
                if cap is not None:
                    cap.release()
            self.message = "相机未连接，正在重试"
            self.done.wait(2)

    def attach(self, node):
        from sensor_msgs.msg import CompressedImage
        from rclpy.qos import QoSProfile, ReliabilityPolicy
        node.create_subscription(CompressedImage, self.source[4:], lambda msg:self.put(bytes(msg.data)),
                                 QoSProfile(depth=1,reliability=ReliabilityPolicy.BEST_EFFORT))


class System:
    def __init__(self):
        self.last = -10.
        self.prev = None
        self.state = {}

    def read(self, now):
        if now-self.last < 2:
            return self.state
        self.last = now
        try:
            cpu = list(map(int,Path("/proc/stat").read_text().splitlines()[0].split()[1:9]))
            total, idle = sum(cpu), sum(cpu[3:5])
            if self.prev and total > self.prev[0]:
                self.state["cpu"] = round(100*(1-(idle-self.prev[1])/(total-self.prev[0])))
            self.prev = total,idle
            mem = {s.split(':')[0]:int(s.split()[1]) for s in Path("/proc/meminfo").read_text().splitlines()}
            self.state["memory"] = round(100*(1-mem["MemAvailable"]/mem["MemTotal"]))
            self.state["load"] = round(os.getloadavg()[0],2)
            temps = []
            for path in Path("/sys/class/thermal").glob("thermal_zone*/temp"):
                try:
                    temp = float(path.read_text())/1000
                    if 0 < temp < 150:
                        temps.append(temp)
                except (OSError,ValueError):
                    pass
            if temps:
                self.state["temp"] = round(max(temps),1)
        except (OSError,KeyError,ValueError,AttributeError):
            pass
        return self.state
