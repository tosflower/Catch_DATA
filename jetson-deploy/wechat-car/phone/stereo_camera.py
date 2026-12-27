"""USB 双目相机。一次抓取一张左右拼接图，只解码需要预览或保存的帧。"""
import os
from pathlib import Path
import time

import cv2


def device_path():
    if os.getenv("STEREO_DEVICE"):
        return os.environ["STEREO_DEVICE"]
    devices = sorted(Path("/dev/v4l/by-id").glob("usb-Global_Shutter_Camera_*-video-index0"))
    if len(devices) > 1:
        raise RuntimeError("检测到多台双目相机，请指定 STEREO_DEVICE")
    return str(devices[0]) if devices else "/dev/video0"


def has_preview_strip(device):
    # 只匹配实测设备，避免设备节点重新编号或更换相机时误裁。
    try:
        node = Path(device).resolve(strict=True).name
        usb = Path("/sys/class/video4linux") / node / "device" / ".."
        identity = tuple((usb / key).read_text().strip()
                         for key in ("idVendor", "idProduct", "serial"))
    except OSError:
        return False
    return identity == ("32e4", "e234", "2612140752")


class InvalidFrame(RuntimeError):
    """单帧损坏，可跳过；连续异常由采集端终止。"""


class StereoCamera:
    def __init__(self, resolution="720", fps=30):
        self.size = {"720": (1280, 720), "1080": (1920, 1080)}[resolution]
        self.fps = fps
        self.last_stamp = 0
        self.device = device_path()
        self.crop_strip = has_preview_strip(self.device)
        self.cap = cv2.VideoCapture(self.device, cv2.CAP_V4L2)
        try:
            if not self.cap.isOpened():
                raise RuntimeError(f"无法打开 {self.device}，请检查连接、权限和设备占用")
            fourcc = cv2.VideoWriter_fourcc(*("YUYV" if fps == 30 else "MJPG"))
            for prop, value in (
                (cv2.CAP_PROP_FOURCC, fourcc),
                (cv2.CAP_PROP_FRAME_WIDTH, 4000), (cv2.CAP_PROP_FRAME_HEIGHT, 1200),
                (cv2.CAP_PROP_FPS, fps), (cv2.CAP_PROP_BUFFERSIZE, 2),
            ):
                self.cap.set(prop, value)
            if int(self.cap.get(cv2.CAP_PROP_FOURCC)) != fourcc:
                raise RuntimeError("相机不支持指定的视频格式，请检查 USB 3 连接")
            if round(self.cap.get(cv2.CAP_PROP_FPS)) != fps:
                raise RuntimeError(f"相机无法设置 {fps} FPS")
            # MJPEG 直接取压缩数据，避免 V4L2 在采集线程串行解码整张 480 万像素图。
            if fps == 60 and not self.cap.set(cv2.CAP_PROP_CONVERT_RGB, 0):
                raise RuntimeError("无法获取原始 MJPEG 帧")
            for attempt in range(5):
                self.grab()
                try:
                    self.images()
                    break
                except InvalidFrame:
                    if attempt == 4:
                        raise
            print(f"{self.device} 双目 4000×1200 @ {fps} FPS，输出每目 {self.size}", flush=True)
        except BaseException:
            self.close()
            raise

    def grab(self):
        # V4L2 的帧时间是单调时钟，以当前偏移转为与车辆数据一致的 Unix 纳秒。
        # 启动车辆进程时缓冲区可能积压，跳过旧帧，不以解码结束时间代替。
        deadline = time.monotonic() + 3
        while time.monotonic() < deadline:
            if not self.cap.grab():
                raise RuntimeError("USB 相机取帧失败")
            stamp = round(self.cap.get(cv2.CAP_PROP_POS_MSEC) * 1e6)
            age = time.monotonic_ns() - stamp
            # 驱动偶尔返回重复、回退或过期帧，跳过这些帧，保留真实采集时间。
            unix_ns = time.time_ns() - age
            if stamp > 0 and 0 <= age <= 250_000_000 and unix_ns > self.last_stamp:
                self.last_stamp = unix_ns
                return unix_ns
        raise RuntimeError("V4L2 帧时间戳无效或画面持续延迟")

    def read_frame(self):
        ok, frame = self.cap.retrieve()
        if not ok or frame is None or not frame.size:
            raise RuntimeError("USB 相机读取失败")
        return frame

    def images(self):
        return self.decode(self.read_frame())

    def decode(self, frame, preview=False):
        # retrieve 返回独立的 NumPy 缓冲区，工作线程只解码，不访问相机。
        if self.fps == 60:
            try:
                frame = cv2.imdecode(frame, cv2.IMREAD_REDUCED_COLOR_2 if preview else cv2.IMREAD_COLOR)
            except cv2.error as exc:
                raise InvalidFrame("MJPEG 解码失败") from exc
            if frame is None:
                raise InvalidFrame("MJPEG 图像不完整")
        scale = 2 if preview and self.fps == 60 else 1
        if frame is None or frame.shape != (1200 // scale, 4000 // scale, 3):
            raise InvalidFrame("需 4000×1200 左右拼接的 USB 双目视频")
        if preview and self.crop_strip:
            # 此设备码带结束于 x=160，左右画面分界在 x=2080。
            # 两侧各留 16 像素，取等大的 1888×1062 区域，兼容半尺寸 MJPEG 解码。
            return tuple(frame[70 // scale:1132 // scale, x // scale:(x + 1888) // scale]
                         for x in (176, 2096))
        if scale == 2:
            return tuple(frame[21:579, x+4:x+996] for x in (0, 1000))
        # 每目从 2000×1200 居中裁成 1984×1116，再等比缩放到 16:9。
        return tuple(cv2.resize(frame[42:1158, x+8:x+1992], self.size)
                     for x in (0, 2000))

    def close(self):
        self.cap.release()


if __name__ == "__main__":
    camera = StereoCamera()
    camera.close()
