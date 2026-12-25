"""在原有 FastAPI 网关内挂载只读预览和数据集开关，复用登录令牌。"""
import base64
from datetime import datetime
import os
from pathlib import Path
from typing import Literal
import sys
import threading
import time

import cv2
from fastapi import Depends, HTTPException
from pydantic import BaseModel, confloat

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "phone"))
from collect_dataset import Rate, Recorder
from dataset_sync import Telemetry, sample_velocity

GEOMETRY = (.080, .220, .220)


class Settings(BaseModel):
    hz: confloat(gt=0, le=50, allow_inf_nan=False) = 10


class Dataset:
    """一个线程独占相机，切换录制不会二次打开相机或串口。"""
    def __init__(self, output, allow_pad=False):
        self.allow_pad = allow_pad
        self.telemetry = None
        self.output = output
        self.lock = threading.RLock()
        self.state = dict(phase="idle", hz=10, actual_hz=None, pad_toggle=False,
                          saved=0, dropped=0, folder="", error="")
        self.worker = None
        self.last_view = 0
        self.left_frame = None
        self.latest_pair = None
        self.fast_until = 0

    def status(self, view="stereo"):
        with self.lock:
            self.last_view = time.monotonic()
            snapshot = self.state.copy()
            left = self.left_frame
            pair = self.latest_pair
        snapshot["view"] = view
        if view == "meta":
            snapshot["preview"] = None
        elif view == "stereo" and pair is not None:
            # HTTP 兼容预览也在请求线程编码，不占用 ZED 采集线程。
            thumb = cv2.hconcat([cv2.resize(im, (480,270)) for im in pair])
            ok, jpeg = cv2.imencode(".jpg", thumb, [cv2.IMWRITE_JPEG_QUALITY, 70])
            if not ok:
                raise HTTPException(500, "预览编码失败")
            snapshot["preview"] = base64.b64encode(jpeg).decode("ascii")
        elif view == "left":
            # 取同一预览时刻的左目原图，按需在请求线程编码，避免阻塞采集。
            snapshot["preview"] = None
            if left is not None:
                ok, jpeg = cv2.imencode(".jpg", left, [cv2.IMWRITE_JPEG_QUALITY, 82])
                if not ok:
                    raise HTTPException(500, "左目预览编码失败")
                snapshot["preview"] = base64.b64encode(jpeg).decode("ascii")
        return snapshot

    def command(self, action, hz=10):
        with self.lock:
            phase = self.state["phase"]
            if action == "open" and phase in ("idle", "error"):
                self.last_view = time.monotonic()
                self.state.update(phase="opening", hz=hz, error="", preview=None, motion=None,
                                  pad_toggle=False, actual_hz=None, folder="", saved=0, dropped=0)
                self.worker = threading.Thread(target=self.run, daemon=True)
                self.worker.start()
            elif action == "configure" and phase == "preview":
                self.state.update(hz=hz, actual_hz=None)
            elif action == "start" and phase == "preview":
                self.state.update(phase="starting", hz=hz, actual_hz=None, saved=0, dropped=0, folder="")
            elif action == "stop" and phase in ("starting", "recording"):
                self.state["phase"] = "stopping"
            elif action == "close" and phase in ("preview", "opening"):
                self.state["phase"] = "closing"
            else:
                raise HTTPException(409, "状态已变化，请刷新后重试")
            return {"phase": self.state["phase"]}

    def shutdown(self):
        with self.lock:
            worker = self.worker
            if worker and worker.is_alive():
                self.state["phase"] = "closing"
        if worker:
            worker.join(10)

    def run(self):
        error = ""
        try:
            self.stream()
        except Exception as exc:
            error = str(exc) or type(exc).__name__
        finally:
            with self.lock:
                self.left_frame = self.latest_pair = None
                self.state.update(phase="error" if error else "idle", error=error,
                                  preview=None, motion=None)

    def stream(self):
        import pyzed.sl as sl
        cam = sl.Camera()
        telem = None
        options = sl.InitParameters()
        options.camera_resolution = sl.RESOLUTION.HD720
        options.camera_fps = 60
        options.depth_mode = sl.DEPTH_MODE.NONE
        try:
            result = cam.open(options)
            if result != sl.ERROR_CODE.SUCCESS:
                raise RuntimeError(f"ZED 初始化失败 {result}")
            if cam.grab() != sl.ERROR_CODE.SUCCESS:
                raise RuntimeError("ZED 预热失败")
            telem = Telemetry("auto", allow_pad=self.allow_pad)
            telem.start()
            deadline = time.monotonic()+7
            while time.monotonic() < deadline:
                telem.check()
                if len(telem.samples) >= 5:
                    break
                time.sleep(.02)
            else:
                raise RuntimeError("车辆数据准备超时")
            self.telemetry = telem
            self.capture(cam, sl, telem)
        finally:
            self.telemetry = None
            if telem and telem.worker.pid is not None:
                telem.done.set()
                telem.join()
            cam.close()

    def capture(self, cam, sl, telem):
        mats = (sl.Mat(), sl.Mat())
        rec = None
        last_frame = time.monotonic()
        next_view = 0
        # 进入预览前的按键只作为基线，不追溯启动之前的操作。
        with telem.lock:
            previous = telem.samples[-1].record_presses
        with self.lock:
            self.state["pad_toggle"] = previous is not None
            if self.state["phase"] == "opening":
                self.state["phase"] = "preview"
        try:
            while True:
                telem.check()
                with telem.lock:
                    presses = telem.samples[-1].record_presses
                with self.lock:
                    # 手机与手柄共用状态机。计数回绕时仍按新增按键的奇偶切换。
                    if presses is not None and previous is not None and (presses - previous) % 2:
                        if self.state["phase"] == "preview":
                            self.command("start", self.state["hz"])
                        elif self.state["phase"] in ("starting", "recording"):
                            self.command("stop")
                    previous = presses
                    phase = self.state["phase"]
                    if phase == "closing":
                        break
                    if phase == "preview" and time.monotonic()-self.last_view > 30:
                        self.state["phase"] = "closing"
                        break
                    if phase == "starting":
                        root = self.output / datetime.now().strftime("%Y%m%d_%H%M%S_%f")
                        root.mkdir(parents=True)
                        for side in ("left", "right"):
                            (root/side).mkdir()
                        rate = Rate(self.state["hz"], 60)
                        rec = Recorder(root, telem, GEOMETRY, "jpg")
                        rec.start()
                        self.state.update(folder=root.name, phase="recording")
                if phase == "stopping":
                    if rec:
                        finished, rec = rec, None
                        finished.finish()
                        self.counts(finished)
                    with self.lock:
                        if self.state["phase"] == "stopping":
                            self.last_view = time.monotonic()
                            self.state["phase"] = "preview"
                    continue
                if rec:
                    rec.check()
                if cam.grab() != sl.ERROR_CODE.SUCCESS:
                    if time.monotonic()-last_frame > 3:
                        raise RuntimeError("ZED 取帧超时")
                    time.sleep(.005)
                    continue
                last_frame = time.monotonic()
                stamp = cam.get_timestamp(sl.TIME_REFERENCE.IMAGE).get_nanoseconds()
                if abs(time.time_ns()-stamp) > 1_000_000_000:
                    raise RuntimeError("ZED 图像时间与主机时钟不一致")
                save = rec is not None and rate.accept(stamp)
                show = last_frame >= next_view or last_frame < self.fast_until
                if not (save or show):
                    continue
                images = []
                for mat, view in zip(mats, (sl.VIEW.LEFT, sl.VIEW.RIGHT)):
                    if cam.retrieve_image(mat, view) != sl.ERROR_CODE.SUCCESS:
                        raise RuntimeError(f"读取 {view} 失败")
                    images.append(cv2.cvtColor(mat.get_data(), cv2.COLOR_BGRA2BGR))
                if save:
                    if rec.pending.full():
                        rec.full += 1
                    else:
                        rec.pending.put_nowait((stamp, images))
                if show:
                    next_view = last_frame + .18
                    with telem.lock:
                        sample = telem.samples[-1]
                    with self.lock:
                        self.latest_pair = images
                        self.left_frame = images[0]
                        self.state.update(
                            motion=(*sample_velocity(sample, GEOMETRY), sample.angle),
                            frame_ms=stamp//1000000)
                    if rec:
                        self.counts(rec)
        finally:
            if rec:
                rec.finish()
                self.counts(rec)

    def counts(self, rec):
        with self.lock:
            self.state.update(saved=rec.saved, dropped=rec.full+rec.unmatched, actual_hz=rec.actual_hz)


def attach(app, require_auth, dataset):
    # 复用原网关 Bearer 会话，不接收任意命令、话题或文件路径。
    @app.get("/api/dataset", dependencies=[Depends(require_auth)])
    def status(view: Literal["stereo", "left", "meta"] = "stereo"):
        return dataset.status(view)

    @app.post("/api/dataset/{action}", dependencies=[Depends(require_auth)])
    def command(action: str, settings: Settings):
        return dataset.command(action, settings.hz)

    app.add_event_handler("shutdown", dataset.shutdown)


if __name__ == "__main__":
    sys.path.insert(0, str(Path(os.environ["CAR_APP_DIR"]) / "gateway"))
    import gateway
    attach(gateway.app, gateway.require_auth, Dataset(ROOT/"datasets"))
    gateway.main()
