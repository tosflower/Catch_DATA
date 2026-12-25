"""Jetson 单机一体与双手机控制台。与 server.py 共用 ROS 2 / USB 底盘接口。"""
import argparse
import asyncio
import hmac
import ipaddress
import os
from pathlib import Path
import secrets
import socket
import time

from aiohttp import web
from coordinates import gcj, wgs
from pilot import Pilot, point, distance
from jetson_io import Camera, System
from server import Car, ZERO

HERE = Path(__file__).resolve().parent
ROLES = {"sensor":"车载传感器端","command":"手持指挥端","combined":"单机一体模式"}


def map_keys(filename):
    if not filename:
        return None
    env = {}
    for line in Path(filename).read_text(encoding="utf-8-sig").splitlines():
        k,_,v = line.partition("=")
        env[k.strip()] = v.strip().strip("'").strip('"')
    key = env.get("EXPO_PUBLIC_AMAP_JS_KEY")
    security = env.get("EXPO_PUBLIC_AMAP_JS_SECURITY")
    if not key or not security:
        raise ValueError("高德 JS 配置不完整")
    return dict(key=key,security=security)


class Station:
    def __init__(self, car, camera, keys):
        self.car, self.cam, self.keys = car, camera, keys
        self.c = car.ctrl
        self.system = System()
        self.tokens = {role:secrets.token_urlsafe(9) for role in ROLES}
        self.users = {}

    def status(self, role):
        s = self.car.status()
        # Never substitute ESP GNSS data for the phone's location.
        s.pop("fix",None)
        now = time.monotonic()
        s["role"] = role
        if role!="sensor":
            s["mapPos"] = gcj(s["pos"]) if s["pos"] else None
            s["system"] = self.system.read(now)
            s["camera"] = "实时画面" if self.cam.latest() else self.cam.message
            s["video"] = bool(self.cam.latest())
        return s

    async def image(self, req):
        token = req.headers.get("Authorization","").encode()
        if not any(hmac.compare_digest(token, ("Bearer "+self.tokens[r]).encode())
                   for r in ("command","combined") if r in self.users):
            raise web.HTTPForbidden()
        data = self.cam.latest()
        if not data:
            raise web.HTTPNoContent()
        return web.Response(body=data, content_type="image/jpeg",headers={"Cache-Control":"no-store"})

    def dispatch(self, role, msg, now):
        c = self.c
        if not isinstance(msg,dict):
            raise ValueError("无效数据")
        if role=="combined" and "sample" in msg:
            sample = msg["sample"]
            if not isinstance(sample,dict) or msg["op"] not in ("ping","manual"):
                raise ValueError("无效采样")
            self.dispatch("sensor",dict(sample,op="sample",stamp=msg["stamp"]),now)
        if role=="sensor":
            if msg["op"]!="sample" or (msg.get("simulated") and not self.car.demo):
                raise ValueError("传感器端只接受实时采样")
            c.sensor(msg,now)
        elif msg["op"]=="clear":
            c.invalidate("已取消路线")
        elif msg["op"]=="plan":
            if c.mode!="idle" or c.fault(now):
                raise ValueError("请先停车并检查手机传感器")
            if msg["kind"]=="direct":
                c.set_plan([c.pos,point(msg["destination"])],"空地直线",now)
            elif msg["kind"]=="amap":
                path = msg["path"]
                if not isinstance(path,list) or not 2<=len(path)<=5000:
                    raise ValueError("路线点数无效")
                points = [wgs(p) for p in path]
                if distance(points[-1], wgs(msg["destination"]))>12:
                    raise ValueError("规划终点离选点过远")
                c.set_plan(points,"高德步行",now)
            else:
                raise ValueError("未知规划方式")
        elif msg["op"]=="convert":
            return {"converted":gcj(msg["pos"])}
        else:
            c.receive(msg,now)

    async def ws(self, req):
        role = req.match_info["role"]
        if role not in ROLES or req.headers.get("Origin")!="http://"+req.host:
            raise web.HTTPForbidden()
        sock = web.WebSocketResponse(max_msg_size=2048 if role=="sensor" else 300000)
        await sock.prepare(req)
        try:
            auth = await sock.receive_str(timeout=5)
        except (TypeError,asyncio.TimeoutError):
            return sock
        if not hmac.compare_digest(auth.encode(), self.tokens[role].encode()):
            await sock.close(code=4001)
            return sock
        if role in self.users or "combined" in self.users or (role=="combined" and self.users):
            await sock.close(code=4002)
            return sock
        self.users[role] = sock
        try:
            first = self.status(role)
            if role!="sensor":
                first["mapConfig"] = self.keys
            await sock.send_json(first)
            async for msg in sock:
                if msg.type!=web.WSMsgType.TEXT:
                    break
                try:
                    result = self.dispatch(role,msg.json(),time.monotonic())
                    extra = result or {}
                except (KeyError,ValueError,TypeError,OverflowError,RecursionError) as exc:
                    if role!="command":
                        self.c.sensor_at = -float("inf")
                    self.c.stop("输入无效，已停车")
                    extra = {"error":str(exc)[:90] if isinstance(exc,ValueError) else "无效数据"}
                await sock.send_json(dict(self.status(role),**extra))
        finally:
            self.users.pop(role,None)
            self.c.invalidate(ROLES[role]+"断开")
            if role!="command":
                self.c.sensor_at = self.c.sample_at = self.c.fix_at = -float("inf")
        return sock

    def app(self):
        async def page(req):
            return web.FileResponse(HERE/"station.html",headers={"Cache-Control":"no-store","Referrer-Policy":"no-referrer"})
        app = web.Application()
        for role in ROLES:
            app.router.add_get("/"+role,page)
        app.router.add_get("/ws/{role}",self.ws)
        app.router.add_get("/frame.jpg",self.image)
        return app


def addresses(host):
    if host!="0.0.0.0":
        return [host]
    hosts={"127.0.0.1"}
    try:
        hosts.update(socket.gethostbyname_ex(socket.gethostname())[2])
    except OSError:
        pass
    for addr in ("192.0.2.1","10.42.0.2"):
        try:
            with socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as s:
                s.connect((addr,9))
                hosts.add(s.getsockname()[0])
        except OSError:
            pass
    return sorted(h for h in hosts if ipaddress.ip_address(h).is_private)


async def run(args):
    keys = map_keys(args.amap_env)
    car = Car(args.demo,args.usb,Pilot())
    camera = Camera(args.camera)
    station = Station(car,camera,keys)
    runner = web.AppRunner(station.app(),access_log=None)
    try:
        if camera.kind=="ros":
            camera.attach(car.node)
        await runner.setup()
        await web.TCPSite(runner,args.host,args.port).start()
        print("离线模拟" if car.demo else "USB 直连" if car.usb else "ROS 2",flush=True)
        for role in ROLES:
            print(ROLES[role],flush=True)
            for host in addresses(args.host):
                print(f"http://{host}:{args.port}/{role}#{station.tokens[role]}",flush=True)
        while car.demo or car.usb or car.ros.ok():
            car.update(time.monotonic())
            await asyncio.sleep(.05)
    finally:
        camera.done.set()
        if car.usb:
            car.usb.close()
        elif car.active:
            car.publish(ZERO)
        for ws in list(station.users.values()):
            await ws.close()
        await runner.cleanup()
        if not car.demo and not car.usb:
            car.node.destroy_node()
            car.ros.try_shutdown()


if __name__=="__main__":
    ap=argparse.ArgumentParser(description=__doc__)
    mode=ap.add_mutually_exclusive_group(required=True)
    mode.add_argument("--usb",nargs="?",const="auto")
    mode.add_argument("--ros",action="store_true")
    mode.add_argument("--demo",action="store_true")
    ap.add_argument("--host",default="0.0.0.0")
    ap.add_argument("--port",type=int,default=8765)
    ap.add_argument("--camera",default="none",help="none | usb:0 | gst:管线 | stream:地址 | file:路径 | ros:压缩图像话题")
    local_map = HERE / "amap.env"
    ap.add_argument("--amap-env", default=os.environ.get("AMAP_ENV") or
                    (local_map if local_map.is_file() else None),
                    help="默认读取同目录 amap.env，仅向指挥端和一体模式提供")
    args=ap.parse_args()
    if args.camera.startswith("ros:") and not args.ros:
        ap.error("ROS 图像话题需要 --ros")
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass
