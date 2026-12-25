"""网页控制台。--usb 直连小车，--demo 离线模拟，不带参数时使用 ROS 2。"""
import argparse
import asyncio
import math
from pathlib import Path
import secrets
import socket
import time

from aiohttp import web
from control import Controller, ZERO


class Car:
    def __init__(self, demo, usb=None, controller=None):
        self.usb = None
        self.demo = demo
        self.ctrl = controller if controller is not None else Controller()
        self.wheels = self.fix = None
        self.fix_at = self.wheels_at = -math.inf
        self.last = time.monotonic()
        self.client = None
        self.token = secrets.token_urlsafe(9)
        self.zero_until = 0
        self.active = False
        if demo:
            self.ctrl.compass(325., self.last)
            return
        if usb:
            from usb_link import UsbLink
            self.usb = UsbLink(usb)
            return
        import rclpy
        from rclpy.node import Node
        from rclpy.qos import QoSProfile, ReliabilityPolicy
        from geometry_msgs.msg import Twist
        from std_msgs.msg import Float32, Float32MultiArray, Int32, String
        from sensor_msgs.msg import NavSatFix

        self.ros, self.twist, self.ros_string = rclpy, Twist, String
        rclpy.init(args=[])
        self.node = Node("phone_control")
        self.pub = self.node.create_publisher(Twist, "/cmd_vel", 1)
        self.cal_pub = self.node.create_publisher(String, "/compass/command", 1)
        sensor = QoSProfile(depth=1, reliability=ReliabilityPolicy.BEST_EFFORT)
        sub = self.node.create_subscription
        sub(Int32, "/esp32/heartbeat",
            lambda m: self.ctrl.heartbeat(m.data, time.monotonic()), 1)
        sub(Float32, "/compass/heading",
            lambda m: self.ctrl.compass(m.data, time.monotonic()), sensor)
        sub(Float32MultiArray, "/wheel_rpm", self.rpm, sensor)
        sub(NavSatFix, "/fix", self.position, sensor)

    def rpm(self, msg):
        self.wheels_at = time.monotonic()
        self.wheels = (list(msg.data) if len(msg.data) == 4
                       and all(map(math.isfinite, msg.data)) else None)

    def position(self, msg):
        self.fix_at = time.monotonic()
        self.fix = ([msg.latitude, msg.longitude] if msg.status.status >= 0
                    and math.isfinite(msg.latitude) and math.isfinite(msg.longitude) else None)

    def compass_command(self, action):
        actions = {
            "start": (1, "COMPASS:CAL:START"),
            "save": (2, "COMPASS:CAL:SAVE"),
            "cancel": (3, "COMPASS:CAL:CANCEL"),
            "reset": (4, "COMPASS:CAL:RESET"),
        }
        code, text = actions[action]
        if self.usb:
            self.usb.command(code)
        elif not self.demo and self.ros.ok():
            msg = self.ros_string()
            msg.data = text
            self.cal_pub.publish(msg)

    def publish(self, velocity):
        if not self.demo and self.ros.ok():
            msg = self.twist()
            msg.linear.x, msg.linear.y, msg.angular.z = velocity
            self.pub.publish(msg)

    def update(self, now):
        c = self.ctrl
        c.check(now)
        if self.demo:
            x, y, z = c.motion
            c.beat_at = self.wheels_at = now
            c.compass((c.heading - math.degrees(z * (now - self.last))) % 360, now)
            self.wheels = [v * 60 / (.08 * math.pi)
                           for v in (x-y+.22*z, x+y-.22*z, x-y-.22*z, x+y+.22*z)]
        elif self.usb:
            self.usb.receive(self, now)
        else:
            # 清空当前就绪的少量订阅，避免阻塞网络循环。
            for _ in range(5):
                self.ros.spin_once(self.node, timeout_sec=0)
            if c.mode != "idle" and self.node.count_publishers("/cmd_vel") > 1:
                c.stop("检测到其他速度发布者")
            now = time.monotonic()
        self.last = now
        velocity = c.tick(now)
        if self.active and c.mode == "idle":
            self.zero_until = now + .25
        self.active = c.mode != "idle"
        if self.usb:
            self.usb.transmit(velocity, now)
        elif self.active or now < self.zero_until:
            self.publish(velocity)

    def status(self):
        now = time.monotonic()
        return dict(**self.ctrl.state(now), demo=self.demo, usb=bool(self.usb),
                    compass=self.usb.compass if self.usb and self.usb.session else None,
                    wheels=self.wheels if now-self.wheels_at < 1 else None,
                    fix=self.fix if now-self.fix_at < 2.5 else None)

    async def websocket(self, request):
        if request.headers.get("Origin") != "http://" + request.host:
            raise web.HTTPForbidden()
        ws = web.WebSocketResponse(max_msg_size=1024)
        await ws.prepare(request)
        try:
            auth = await ws.receive_str(timeout=4)
        except (asyncio.TimeoutError, TypeError):
            return ws
        if not secrets.compare_digest(auth.encode(), self.token.encode()):
            await ws.close(code=4001)
            return ws
        if self.client is not None:
            await ws.close(code=4002)
            return ws
        self.client = ws
        try:
            await ws.send_json(self.status())
            async for msg in ws:
                if msg.type != web.WSMsgType.TEXT:
                    break
                try:
                    payload = msg.json()
                    if payload.get("op") == "cal":
                        self.compass_command(payload["action"])
                    elif payload.get("op") == "cal_export":
                        if self.usb:
                            self.usb.calibration = None
                            self.usb.command(5)
                            for _ in range(25):
                                if self.usb.calibration is not None:
                                    break
                                await asyncio.sleep(.02)
                            await ws.send_json({"cal_export": self.usb.calibration})
                        else:
                            await ws.send_json({"cal_export": None})
                        continue
                    elif payload.get("op") == "cal_import":
                        if not self.usb:
                            await ws.send_json({"cal_import": "仅 USB 直连模式支持导入"})
                            continue
                        try:
                            self.usb.calibration = None
                            self.usb.import_calibration(payload["data"])
                            for _ in range(25):
                                if self.usb.calibration is not None:
                                    break
                                await asyncio.sleep(.02)
                            await ws.send_json({"cal_import": "ok" if self.usb.calibration else "timeout"})
                        except (ValueError, TypeError, KeyError):
                            await ws.send_json({"cal_import": "JSON 格式无效"})
                        continue
                    else:
                        self.ctrl.receive(payload, time.monotonic())
                except (ValueError, TypeError, KeyError, OverflowError):
                    self.ctrl.stop("指令无效或延迟过高")
                await ws.send_json(self.status())
        finally:
            self.ctrl.stop("手机已断开")
            self.client = None
        return ws


async def home(request):
    return web.FileResponse(Path(__file__).with_name("index.html"),
                            headers={"Cache-Control": "no-store", "Referrer-Policy": "no-referrer"})


async def run(args):
    car = Car(args.demo, args.usb)
    if args.check:
        try:
            for _ in range(80):
                car.update(time.monotonic())
                await asyncio.sleep(.05)
            s = car.status()
            print("USB frames:", car.usb.count, "RPM:", s["wheels"], "compass:", s["compass"])
            if not s["online"] or car.usb.count < 10:
                raise SystemExit("未收到稳定的 USB 应答，请检查固件与串口")
        finally:
            car.usb.close()
        return
    app = web.Application()
    app.router.add_get("/", home)
    app.router.add_get("/ws", car.websocket)
    runner = web.AppRunner(app)
    try:
        await runner.setup()
        await web.TCPSite(runner, args.host, args.port).start()
        hosts = [args.host]
        if args.host == "0.0.0.0":
            hosts = sorted(set(socket.gethostbyname_ex(socket.gethostname())[2] + ["127.0.0.1"]))
            try:
                with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
                    s.connect(("192.0.2.1", 9))
                    hosts = sorted(set(hosts + [s.getsockname()[0]]))
            except OSError:
                pass
        print("模拟模式" if args.demo else "USB 直连模式" if car.usb else "ROS 2 实车模式")
        for host in hosts:
            url = f"http://{host}:{args.port}/#{car.token}"
            print(url, flush=True)
            if args.open and host == "127.0.0.1":
                import webbrowser
                webbrowser.open(url)
            if host != "127.0.0.1":
                try:
                    import qrcode
                except ImportError:
                    continue
                qr = qrcode.QRCode(border=2)
                qr.add_data(url)
                qr.print_ascii(invert=True)
        while car.demo or car.usb or car.ros.ok():
            car.update(time.monotonic())
            await asyncio.sleep(.05)
    finally:
        if car.usb:
            car.usb.close()
        elif car.active:
            car.publish(ZERO)
        if car.client is not None:
            await car.client.close()
        await runner.cleanup()
        if not car.demo and not car.usb:
            car.node.destroy_node()
            car.ros.try_shutdown()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--demo", action="store_true")
    mode.add_argument("--usb", nargs="?", const="auto", help="USB 直连，自动检测或指定 COM6")
    parser.add_argument("--open", action="store_true", help="打开本机浏览器")
    parser.add_argument("--check", action="store_true", help="仅发送零速并检测 USB 状态")
    parser.add_argument("--host", default="0.0.0.0")
    parser.add_argument("--port", type=int, default=8080)
    args = parser.parse_args()
    if args.check and not args.usb:
        parser.error("--check 需要 --usb")
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass
