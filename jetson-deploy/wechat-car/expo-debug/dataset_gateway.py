"""在原有 FastAPI 网关内挂载只读预览和数据集开关，复用登录令牌。"""
import base64
from concurrent.futures import ThreadPoolExecutor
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
from stereo_camera import InvalidFrame, StereoCamera
from dataset_sync import Telemetry, sample_velocity

GEOMETRY = (.080, .220, .220)


def encode_frame(pair, view):
    # 仅降低传输分辨率，采集图片仍使用原图。
    if view == "left":
        image = cv2.resize(pair[0], (768, 432))
    else:
        image = cv2.hconcat([cv2.resize(im, (384, 216)) for im in pair])
    ok, jpeg = cv2.imencode(".jpg", image, [cv2.IMWRITE_JPEG_QUALITY, 60])
    if not ok:
        raise RuntimeError("预览编码失败")
    return jpeg.tobytes()


class Settings(BaseModel):
    hz: confloat(gt=0, le=50, allow_inf_nan=False) = 10


class Dataset:
    """一个线程独占相机，切换录制不会二次打开相机或串口。"""
    def __init__(self, output, allow_pad=False, camera_only=False):
        self.camera_only = camera_only
        self.allow_pad = allow_pad
        self.telemetry = None
        self.output = output
        self.lock = threading.RLock()
        self.state = dict(phase="idle", camera_only=camera_only, hz=10, actual_hz=None, pad_toggle=False,
                          saved=0, dropped=0, folder="", error="")
        self.worker = None
        self.last_view = 0
        self.latest_pair = None
        self.fast_until = 0

    def status(self, view="stereo"):
        with self.lock:
            self.last_view = time.monotonic()
            snapshot = self.state.copy()
            if view != "meta":
                self.fast_until = self.last_view + 1
            pair = self.latest_pair
        snapshot["view"] = view
        snapshot["preview"] = None
        if view != "meta" and pair is not None and time.time_ns() // 1000000 - snapshot["frame_ms"] < 200:
            snapshot["preview"] = base64.b64encode(encode_frame(pair, view)).decode("ascii")
        return snapshot

    def command(self, action, hz=10):
        with self.lock:
            phase = self.state["phase"]
            if phase == "preview" and action in ("start", "configure") and hz > self.state["camera_fps"]:
                raise HTTPException(409, "超过当前相机帧率，请关闭预览并设置目标频率后重开")
            if action == "open" and phase in ("idle", "error"):
                self.last_view = time.monotonic()
                fps = 30 if os.getenv("STEREO_FPS") == "30" and hz <= 30 else 60
                self.state.update(phase="opening", hz=hz, camera_fps=fps, error="", preview=None, motion=None,
                                  pad_toggle=False, frame_ms=0, preview_fps=0, preview_invalid=0, actual_hz=None, folder="", saved=0, dropped=0)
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
                self.latest_pair = None
                self.state.update(phase="error" if error else "idle", error=error,
                                  preview=None, motion=None, preview_fps=0)

    def stream(self):
        cam = StereoCamera(fps=self.state["camera_fps"])
        telem = None
        try:
            if self.camera_only:
                return self.capture(cam, None)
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
            self.capture(cam, telem)
        finally:
            self.telemetry = None
            if telem and telem.worker.pid is not None:
                telem.done.set()
                telem.join()
            cam.close()

    def capture(self, cam, telem):
        with ThreadPoolExecutor(max_workers=3) as preview_pool, ThreadPoolExecutor(max_workers=2) as save_pool:
            self.capture_loop(cam, telem, preview_pool, save_pool)

    def capture_loop(self, cam, telem, preview_pool, save_pool):
        rec = None
        next_view = 0
        # 预览最多三个并行解码任务，不排队。慢帧不能覆盖已发布的新帧。
        slots = threading.BoundedSemaphore(3)
        errors = []
        fps_start = time.monotonic()
        shown = 0

        def publish(raw, stamp, motion):
            nonlocal fps_start, shown
            try:
                pair = cam.decode(raw, preview=True)
                with self.lock:
                    if stamp // 1000000 <= self.state["frame_ms"]:
                        return
                    self.latest_pair = pair
                    self.state.update(motion=motion, frame_ms=stamp // 1000000)
                    shown += 1
                    now = time.monotonic()
                    if now - fps_start >= 1:
                        self.state["preview_fps"] = round(shown / (now - fps_start), 1)
                        fps_start, shown = now, 0
            except InvalidFrame:
                # USB 偶发的坏帧不应中断实时预览，也不重发上一帧。
                with self.lock:
                    self.state["preview_invalid"] += 1
            except Exception as exc:
                errors.append(exc)
            finally:
                slots.release()

        started = time.time_ns() // 1000000
        # 进入预览前的按键只作为基线，不追溯启动之前的操作。
        previous = None
        if telem:
            with telem.lock:
                previous = telem.samples[-1].record_presses
        with self.lock:
            self.state["pad_toggle"] = previous is not None
            if self.state["phase"] == "opening":
                self.state["phase"] = "preview"
        try:
            while True:
                presses = None
                if telem:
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
                        rate = Rate(self.state["hz"], cam.fps)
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
                stamp = cam.grab()
                last_frame = time.monotonic()
                save = rec is not None and rate.accept(stamp)
                show = last_frame >= next_view or last_frame < self.fast_until
                if errors:
                    raise errors[0]
                if stamp // 1000000 - (self.state["frame_ms"] or started) > 1500:
                    raise RuntimeError("连续无法解码相机画面，请检查 USB 连接或切换为 30 FPS")
                if not (save or show):
                    continue
                raw = cam.read_frame()
                if save:
                    if rec.pending.full():
                        rec.full += 1
                    else:
                        # 写入线程按时间顺序取结果，录制不经过预览压缩。
                        rec.pending.put_nowait((stamp, save_pool.submit(cam.decode, raw)))
                if show and slots.acquire(blocking=False):
                    next_view = last_frame + .18
                    motion = None
                    if telem:
                        with telem.lock:
                            sample = telem.samples[-1]
                        motion = (*sample_velocity(sample, GEOMETRY), sample.angle)
                    preview_pool.submit(publish, raw, stamp, motion)
                    if rec:
                        self.counts(rec)
        finally:
            if rec:
                rec.finish()
                self.counts(rec)

    def counts(self, rec):
        with self.lock:
            self.state.update(saved=rec.saved, dropped=rec.full+rec.unmatched+rec.invalid, actual_hz=rec.actual_hz)


def attach(app, require_auth, dataset):
    # 复用原网关 Bearer 会话，不接收任意命令、话题或文件路径。
    @app.get("/api/dataset", dependencies=[Depends(require_auth)])
    def status(view: Literal["stereo", "left", "meta"] = "stereo"):
        return dataset.status(view)

    @app.post("/api/dataset/{action}", dependencies=[Depends(require_auth)])
    def command(action: str, settings: Settings):
        return dataset.command(action, settings.hz)




if __name__ == "__main__":
    sys.path.insert(0, str(Path(os.environ["CAR_APP_DIR"]) / "gateway"))
    import gateway
    attach(gateway.app, gateway.require_auth, Dataset(ROOT/"datasets"))
    gateway.main()
