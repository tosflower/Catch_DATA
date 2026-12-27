"""微信采集网关，仅在可信局域网使用。"""
import asyncio
from contextlib import asynccontextmanager
import argparse
import getpass
import hashlib
import json
import os
from pathlib import Path
import secrets
import shutil
import socket
import subprocess
import time

import uvicorn
from fastapi import FastAPI, Header, HTTPException, WebSocket, WebSocketDisconnect
from pydantic import BaseModel, SecretStr
from dataset_gateway import Dataset, ROOT, attach, encode_frame

from dataset_sync import CENTER

CONFIG = Path.home() / ".config/zed-car/device.json"


class Login(BaseModel):
    password: SecretStr


def derive(password, salt):
    return hashlib.pbkdf2_hmac("sha256", password.encode(), bytes.fromhex(salt), 600000).hex()


def save(path, state):
    # 原子更新，文件只允许当前用户读取。
    path.parent.mkdir(mode=0o700, parents=True, exist_ok=True)
    tmp = path.with_suffix("." + secrets.token_hex(8))
    with os.fdopen(os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600), "w") as f:
        json.dump(state, f)
    tmp.replace(path)


def configure(path, password):
    salt = secrets.token_hex(16)
    save(path, dict(salt=salt, digest=derive(password, salt), sessions={}, device=secrets.token_hex(12)))


async def preview_stream(ws, dataset, authorize, view):
    # 手机每确认一帧才释放一个发送名额，慢连接不累积历史图像。
    auth = ws.headers.get("authorization", "")
    try:
        await authorize(auth)
        await ws.accept()
        last = None
        while True:
            if await asyncio.wait_for(ws.receive_text(), 4) != "next":
                break
            await authorize(auth)
            deadline = time.monotonic() + 2
            while time.monotonic() < deadline:
                with dataset.lock:
                    dataset.last_view = time.monotonic()
                    dataset.fast_until = dataset.last_view + 1
                    pair = dataset.latest_pair
                    stamp = dataset.state.get("frame_ms")
                if pair is not None and stamp != last and time.time_ns() // 1000000 - stamp < 200:
                    last = stamp
                    data = await asyncio.get_running_loop().run_in_executor(None, encode_frame, pair, view)
                    await asyncio.wait_for(ws.send_bytes(data), 2)
                    break
                await asyncio.sleep(.001)
            else:
                break
        await ws.close()
    except HTTPException:
        await ws.close(code=1008)
    except asyncio.TimeoutError:
        await ws.close(code=1011)
    except WebSocketDisconnect:
        pass


def create_app(path=CONFIG, camera_only=False):
    dataset = Dataset(ROOT / "datasets", allow_pad=not camera_only, camera_only=camera_only)

    @asynccontextmanager
    async def lifespan(app):
        try:
            yield
        finally:
            dataset.shutdown()

    app = FastAPI(lifespan=lifespan, docs_url=None, redoc_url=None, openapi_url=None)
    state = json.loads(path.read_text())
    failures = []

    @app.get("/api/device")
    async def device():
        return {"device": state["device"], "name": socket.gethostname()}

    @app.post("/api/login")
    async def login(body: Login):
        # 单进程内限制连续尝试次数。配置中只保存令牌摘要。
        now = time.time()
        failures[:] = [t for t in failures if now - t < 60]
        if len(failures) >= 5:
            raise HTTPException(429, "请稍后重试")
        password = body.password.get_secret_value()
        if not 6 <= len(password) <= 128 or not secrets.compare_digest(derive(password, state["salt"]), state["digest"]):
            failures.append(now)
            raise HTTPException(401, "设备密码错误")
        failures.clear()
        token = secrets.token_urlsafe(32)
        # 新令牌使用 null 表示无固定到期日，旧令牌仍按原时间过期。
        sessions = {k:v for k,v in state["sessions"].items() if v is None or v > now}
        if len(sessions) >= 8:
            del sessions[next(iter(sessions))]
        sessions[hashlib.sha256(token.encode()).hexdigest()] = None
        state["sessions"] = sessions
        save(path, state)
        return dict(token=token, device=state["device"])

    async def authorize(authorization: str = Header("")):
        digest = hashlib.sha256(authorization[7:].encode()).hexdigest()
        expires = state["sessions"].get(digest, 0)
        if not authorization.startswith("Bearer ") or (expires is not None and expires <= time.time()):
            raise HTTPException(401, "请重新登录")
        return digest

    @app.post("/api/logout")
    async def logout(authorization: str = Header("")):
        del state["sessions"][await authorize(authorization)]
        save(path, state)
        return {"ok": True}

    attach(app, authorize, dataset)

    @app.websocket("/api/preview")
    async def preview(ws: WebSocket, view: str = "stereo"):
        await preview_stream(ws, dataset, authorize, view)

    owner = asyncio.Lock()

    @app.websocket("/api/pad")
    async def pad(ws: WebSocket):
        auth = ws.headers.get("authorization", "")
        try:
            await authorize(auth)
        except HTTPException:
            await ws.close(code=1008)
            return
        await ws.accept()
        telem = dataset.telemetry
        if owner.locked() or telem is None:
            await ws.close(code=4001)
            return
        async with owner:
            # 按次询问手机当前输入，禁止在网络堵塞后重放积压的摇杆动作。
            started = time.monotonic()
            ready = False
            reset = False
            last_input = None
            try:
                while dataset.telemetry is telem and dataset.state["phase"] in ("preview","recording","starting","stopping"):
                    await authorize(auth)
                    with telem.lock:
                        sample = telem.samples[-1]
                    flags = sample.flags
                    tick = time.monotonic()
                    if flags & 14:
                        ready = True
                    elif ready:
                        # 串口短暂丢失控制标志时只发送回中包，等待板端重新确认。
                        ready, reset, started = False, True, tick
                        telem.remote[:] = [0, *CENTER]
                        print("虚拟手柄：ESP32 控制确认中断，等待回中", flush=True)
                    elif tick-started > .65:
                        print("虚拟手柄：ESP32 未确认控制权", flush=True)
                        await ws.close(code=4002)
                        return
                    await asyncio.wait_for(ws.send_json(dict(
                        gear=(flags >> 1) & 7, brake=bool(flags & 16),
                        diff=bool(flags & 1), rpm=sample.rpm, reset=reset)), .25)
                    # 连接可等待短暂抖动，运动指令仍由串口进程独立按 150 ms 过期。
                    values = await asyncio.wait_for(ws.receive_json(), .45)
                    now = time.monotonic()
                    if not isinstance(values,list) or len(values)!=4 or any(
                            type(n) is not int or not 0 <= n <= limit
                            for n,limit in zip(values,(255,255,255,65535))):
                        await ws.close(code=4004)
                        return
                    gap = now - (last_input if last_input is not None else tick)
                    last_input = now
                    late = max(now-tick, gap) >= .15
                    if late:
                        print(f"虚拟手柄：间隔 {gap*1000:.0f} ms，丢弃迟到输入并回中", flush=True)
                    x,y,r,buttons = values
                    report = CENTER
                    if late:
                        reset = True
                    elif not ready:
                        report = CENTER
                    elif reset:
                        # 必须有一条新鲜的全中位应答，禁止旧摇杆状态重新驱动车轮。
                        reset = values != [127,127,127,0]
                    else:
                        report = (x,y,r,127,8,buttons & 255,buttons >> 8)
                    telem.remote[:] = [time.monotonic_ns()+150_000_000, *report]
                    await asyncio.sleep(max(0, .035-(time.monotonic()-tick)))
                await ws.close(code=4005)
            except asyncio.TimeoutError:
                print("虚拟手柄：控制连接持续超时，已释放", flush=True)
                await ws.close(code=4003)
            except HTTPException:
                await ws.close(code=1008)
            except (ValueError, WebSocketDisconnect):
                pass
            finally:
                telem.remote[:] = [0, *CENTER]

    return app


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--reset-password", action="store_true")
    parser.add_argument("--camera-only", action="store_true")
    args = parser.parse_args()
    if args.reset_password or not CONFIG.exists():
        pwd = getpass.getpass("设置独立设备密码（8 至 128 位，勿使用系统密码）")
        if not 8 <= len(pwd) <= 128 or pwd != getpass.getpass("再次输入设备密码 "):
            raise SystemExit("密码长度或两次输入不符，未保存")
        configure(CONFIG, pwd)
        del pwd
    print("仅限可信局域网，手机可手动输入同网段 IPv4 地址")
    subprocess.run(["hostname", "-I"])
    publisher = None
    if shutil.which("avahi-publish-service"):
        publisher = subprocess.Popen(["avahi-publish-service", socket.gethostname()[:50], "_zedcar._tcp", "8080"])
    else:
        print("未安装 avahi-utils，请手动输入 IP")
    try:
        uvicorn.run(create_app(camera_only=args.camera_only), host="0.0.0.0", port=8080, access_log=False, ws_per_message_deflate=False)
    finally:
        if publisher:
            publisher.terminate()
            publisher.wait()
