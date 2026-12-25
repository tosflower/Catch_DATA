"""不访问实车，用伪串口和合成双目数据验证时间、方向、配对与落盘。"""
import csv
import os
from pathlib import Path
import pty
import select
import tempfile
import threading
import time
from types import SimpleNamespace
import unittest
import zlib

import cv2
import numpy as np

from collect_dataset import Rate, Recorder, capture
from dataset_sync import Sample, Telemetry, align, decode, REQUEST, REPLY

GEOMETRY = (.08, .22, .22)


def packet(seq, reply, end, diff=0, events=0):
    data = REPLY.pack(b"XTV2", seq, reply, end, 20000, 10, 10, 10, 10, 93, diff, events, 0)
    return data[:-4] + zlib.crc32(data[:-4]).to_bytes(4, "little")


class DatasetTest(unittest.TestCase):
    def test_alignment(self):
        samples = [Sample(t, 20000, (rpm,)*4, angle)
                   for t, rpm, angle in [(20000, 0, 12), (40000, 20, 90), (60000, 40, 120)]]
        offset = 1700000000000000000
        row = align(samples, offset+35000000, offset, 700000, GEOMETRY)
        self.assertEqual(row[4:9], (12, 25., 25., 25., 25.))
        self.assertEqual(row[9:12], (offset+30000000, offset+50000000, offset+20000000))
        self.assertIsNone(align(samples[::2], offset+35000000, offset, 1, GEOMETRY))
        self.assertIsNone(align(samples, offset+80000000, offset, 1, GEOMETRY))

    def test_protocol(self):
        data = packet(7, 22000, 20000)
        self.assertEqual(decode(data, 7)[1].angle, 93)
        self.assertIsNone(decode(data, 7)[1].record_presses)
        for count in (0, 1, 32767):
            tagged = packet(7, 22000, 20000, events=0x8000 | count)
            self.assertEqual(decode(tagged, 7)[1].record_presses, count)
        self.assertIsNone(decode(data, 6))
        self.assertIsNone(decode(data[:-1]+bytes([data[-1]^1]), 7))
        with self.assertRaises(RuntimeError):
            decode(packet(7, 22000, 20000, 1), 7)

    def test_rate(self):
        for hz in (1, 7.5, 10, 25, 30, 50):
            rate = Rate(hz)
            frames = [i for i in range(600) if rate.accept(10**18 + round(i*1e9/60))]
            self.assertEqual(len(frames), 10*hz)

    def test_serial_to_disk(self):
        master, slave = pty.openpty()
        telem = Telemetry(os.ttyname(slave))
        origin = time.monotonic_ns()-1000000000

        def board():
            while not telem.done.is_set():
                if not select.select([master], [], [], .05)[0]:
                    continue
                tag, seq = REQUEST.unpack(os.read(master, 8))
                if tag != b"XTV1":
                    return
                us = (time.monotonic_ns()-origin)//1000
                os.write(master, packet(seq, us, us-us%20000))

        class Mat:
            def get_data(self):
                return self.data

        class Camera:
            def grab(self):
                time.sleep(1/30)
                self.stamp = time.time_ns()
                return 0

            def get_timestamp(self, ref):
                return SimpleNamespace(get_nanoseconds=lambda: self.stamp)

            def retrieve_image(self, mat, view):
                mat.data = np.full((24, 32, 4), view, np.uint8)
                return 0

        sl = SimpleNamespace(Mat=Mat, VIEW=SimpleNamespace(LEFT=35, RIGHT=150),
                             ERROR_CODE=SimpleNamespace(SUCCESS=0), TIME_REFERENCE=SimpleNamespace(IMAGE=0))
        peer = threading.Thread(target=board, daemon=True)
        peer.start()
        telem.start()
        try:
            with tempfile.TemporaryDirectory() as tmp:
                root = Path(tmp)
                for eye in ("left","right"):
                    (root/eye).mkdir()
                # 等待独立进程完成启动，避免依赖固定的进程启动耗时。
                deadline = time.monotonic()+5
                while len(telem.samples)<5:
                    telem.check()
                    self.assertLess(time.monotonic(), deadline)
                    time.sleep(.01)
                rec = Recorder(root, telem, GEOMETRY, "png")
                rec.start()
                try:
                    capture(SimpleNamespace(hz=10, duration=.5), Camera(), sl, telem, rec, threading.Event())
                finally:
                    rec.finish()
                with (root/"motion.csv").open() as file:
                    rows = list(csv.DictReader(file))
                self.assertGreaterEqual(len(rows), 3)
                for index, row in enumerate(rows):
                    self.assertEqual(float(row["servo_target_deg"]), 93)
                    self.assertAlmostEqual(float(row["vx_m_s"]), .0418879, places=6)
                    self.assertLessEqual(int(row["wheel_before_ns"]), int(row["timestamp_ns"]))
                    self.assertGreaterEqual(int(row["wheel_after_ns"]), int(row["timestamp_ns"]))
                    for eye, val in (("left",35), ("right",150)):
                        path = root/row[eye]
                        self.assertEqual(row[eye], f"{eye}/{index:04d}.png")
                        self.assertEqual(cv2.imread(str(path)).mean(), val)
        finally:
            telem.done.set()
            telem.join(1)
            peer.join(1)
            os.close(master)
            os.close(slave)


if __name__ == "__main__":
    unittest.main()
