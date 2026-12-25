"""用模拟相机测试手机预览和开关，不访问实际 USB 设备。"""
import base64
import csv
from pathlib import Path
import tempfile
import threading
import time
from types import SimpleNamespace
import unittest

import cv2
import numpy as np
from fastapi import HTTPException

from dataset_gateway import Dataset, Settings


class Mat:
    def get_data(self):
        return self.data


class Camera:
    def grab(self):
        time.sleep(1/60)
        self.stamp = time.time_ns()
        return 0

    def get_timestamp(self, ref):
        return SimpleNamespace(get_nanoseconds=lambda: self.stamp)

    def retrieve_image(self, mat, view):
        mat.data = np.full((36, 64, 4), view, np.uint8)
        return 0


class Vehicle:
    lock = threading.Lock()
    def __init__(self):
        self.samples = [SimpleNamespace(rpm=(0, 0, 0, 0), angle=90, flags=0, record_presses=32767)]

    def check(self):
        pass

    def match(self, stamp, geometry):
        return (0, 0, 0, 0, 90, 0, 0, 0, 0, stamp, stamp, stamp, 0, 0)


class DebugDataset(Dataset):
    def stream(self):
        sdk = SimpleNamespace(Mat=Mat, VIEW=SimpleNamespace(LEFT=30, RIGHT=150),
                              ERROR_CODE=SimpleNamespace(SUCCESS=0), TIME_REFERENCE=SimpleNamespace(IMAGE=0))
        self.vehicle = Vehicle()
        self.capture(Camera(), sdk, self.vehicle)


class TestMonitor(unittest.TestCase):
    def test_pad_controls(self):
        with tempfile.TemporaryDirectory() as directory:
            api = DebugDataset(Path(directory))
            try:
                api.command("open", 15)
                self.wait_for(api, "phase", "preview")
                self.assertTrue(api.status()["pad_toggle"])
                api.command("configure", 10)
                # 跨计数回绕按一次 A 开始，稳定的计数不能触发停止。
                sample = api.vehicle.samples[0]
                sample.record_presses = 0
                self.wait_for(api, "phase", "recording")
                time.sleep(.45)
                self.assertEqual(api.status("left")["phase"], "recording")
                sample.record_presses = 1
                info = self.wait_for(api, "phase", "preview")
                self.assertEqual(info["hz"], 10)
                self.assertAlmostEqual(info["actual_hz"], 10, delta=2)
                self.assertGreaterEqual(info["saved"], 3)
                # 手机启动后可由手柄停止，反之亦然。
                api.command("start", 20)
                self.wait_for(api, "phase", "recording")
                sample.record_presses = 2
                self.wait_for(api, "phase", "preview")
                sample.record_presses = 3
                self.wait_for(api, "phase", "recording")
                api.command("stop")
                self.wait_for(api, "phase", "preview")
            finally:
                api.shutdown()

    def test_left_preview(self):
        # 全屏必须使用独立的左目源图，且不能替换普通客户端的双目画面。
        api = Dataset(None)
        api.left_frame = np.full((720, 1280, 3), 35, np.uint8)
        api.state.update(preview="stereo", phase="recording", frame_ms=123)
        result = api.status("left")
        pixels = cv2.imdecode(np.frombuffer(base64.b64decode(result["preview"]), np.uint8), 1)
        self.assertEqual(pixels.shape, (720, 1280, 3))
        self.assertEqual(result["frame_ms"], 123)
        self.assertEqual(api.status()["preview"], "stereo")

    def wait_for(self, api, key, expected):
        deadline = time.monotonic() + 3
        while time.monotonic() < deadline:
            status = api.status()
            self.assertFalse(status["error"], status["error"])
            if status.get(key) == expected:
                return status
            time.sleep(.01)
        self.fail(f"未等到 {key}={expected}")

    def test_monitor(self):
        with tempfile.TemporaryDirectory() as directory:
            api = DebugDataset(Path(directory))
            try:
                for n in [0, 51, float('nan')]:
                    with self.assertRaises(ValueError):
                        Settings(hz=n)
                with self.assertRaises(HTTPException):
                    api.command("start")
                api.command("open")
                self.wait_for(api, "phase", "preview")
                self.wait_for(api, "motion", (0., 0., 0., 0., 90))
                self.assertTrue(api.status()["preview"])
                self.assertEqual(list(Path(directory).iterdir()), [])
                for hz in (10, 20):
                    api.command("start", hz)
                    self.wait_for(api, "phase", "recording")
                    left = api.status("left")
                    pixels = cv2.imdecode(np.frombuffer(base64.b64decode(left["preview"]), np.uint8), 1)
                    self.assertEqual(pixels.shape, (36, 64, 3))
                    self.assertEqual(pixels.mean(), 30)
                    self.assertEqual(api.status()["phase"], "recording")
                    with self.assertRaises(HTTPException):
                        api.command("start")
                    time.sleep(.42)
                    api.command("stop")
                    info = self.wait_for(api, "phase", "preview")
                    self.assertEqual(info["hz"], hz)
                    folder = Path(directory)/info["folder"]
                    with (folder/"motion.csv").open() as file:
                        rows = list(csv.DictReader(file))
                    self.assertEqual(len(rows), info["saved"])
                    self.assertGreater(len(rows), 1)
                    for index, row in enumerate(rows):
                        for eye in ("left", "right"):
                            self.assertEqual(row[eye], f"{eye}/{index:04d}.jpg")
                            self.assertTrue((folder/row[eye]).exists())
                            self.assertEqual(cv2.imread(str(folder/row[eye])).mean(), 30 if eye == "left" else 150)
                self.assertEqual(len(list(Path(directory).iterdir())), 2)
                api.command("close")
                self.wait_for(api, "phase", "idle")
                self.assertIsNone(api.status("left")["preview"])
            finally:
                api.shutdown()


if __name__ == "__main__":
    unittest.main()
