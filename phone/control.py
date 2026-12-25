"""单一操作者的速度状态机。所有时间均来自主机 monotonic 时钟。"""
import math

ZERO = (0., 0., 0.)


def number(value, low, high):
    if type(value) not in (int, float) or not low <= value <= high:
        raise ValueError("参数超出范围")
    return float(value)


def error_deg(target, current):
    return (target - current + 180) % 360 - 180


class Controller:
    def __init__(self):
        self.heading = None
        self.beat_at = self.heading_at = self.phone_at = -math.inf
        self.beat = None
        self.deadline = 0
        self.target = 0
        self.generation = 0
        self.stop("等待操作")

    def stop(self, reason):
        self.mode = "idle"
        self.motion = ZERO
        self.reason = reason
        self.generation += 1

    def heartbeat(self, value, now):
        if self.beat is not None and value <= self.beat:
            self.stop("车辆会话已重置")
            self.heading = None
        self.beat, self.beat_at = value, now

    def compass(self, heading, now):
        self.heading = heading if 0 <= heading <= 360 else None
        self.heading_at = now
        if self.mode == "auto" and self.heading is None:
            self.stop("航向无效")

    def online(self, now):
        return now - self.beat_at < 2.3

    def angle(self, now):
        return self.heading if now - self.heading_at < .65 else None

    def check(self, now):
        if self.mode == "idle":
            return
        if now - self.phone_at >= .4:
            self.stop("手机通信超时")
        elif not self.online(now):
            self.stop("车辆心跳超时")
        elif self.mode == "auto":
            if now >= self.deadline:
                self.stop("定时结束")
            elif self.angle(now) is None:
                self.stop("航向失效")

    def receive(self, data, now):
        self.check(now)
        op = data["op"]
        if op == "stop":
            self.stop("已停车")
            return
        # 回传服务端采样时刻，阻止网络积压的控制帧恢复旧动作。
        stamp = number(data["stamp"], now - .35, now)
        if data["generation"] != self.generation:
            return
        self.phone_at = stamp
        if op == "ping":
            return
        if not self.online(now):
            self.stop("等待车辆心跳")
            return
        speed = number(data["speed"], .04, .18)
        if op == "manual" and self.mode in ("idle", "manual"):
            x, y, z = (number(data[k], -1, 1) for k in ("x", "y", "z"))
            scale = speed / max(1., math.hypot(x, y))
            self.motion = (x * scale, y * scale, z * .65)
            self.mode, self.reason = "manual", "手动控制"
        elif op == "auto" and self.mode == "idle":
            if self.angle(now) is None:
                self.stop("等待有效航向")
                return
            self.target = number(data["target"], 0, 359)
            self.deadline = now + number(data["seconds"], 1, 60)
            self.speed = speed
            self.mode, self.reason = "auto", "定向行走"
        else:
            raise ValueError("请先停车")

    def tick(self, now):
        self.check(now)
        if self.mode == "auto":
            delta = error_deg(self.target, self.heading)
            # 指南针顺时针为正，Twist.angular.z 逆时针为正。
            yaw = 0. if abs(delta) <= 3 else -math.copysign(
                min(.60, max(.16, .022 * abs(delta))), delta)
            ratio = min(1., max(0., (18 - abs(delta)) / 10))
            self.motion = (self.speed * ratio, 0., yaw)
            self.reason = "原地对准" if not ratio else "定向行走"
        return self.motion

    def state(self, now):
        return dict(mode=self.mode, reason=self.reason, stamp=now,
                    generation=self.generation, online=self.online(now),
                    heading=self.angle(now), motion=self.motion,
                    left=max(0, self.deadline - now) if self.mode == "auto" else 0)
