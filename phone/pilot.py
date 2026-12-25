"""两部手机共用的 Jetson 导航控制器。坐标为 (经度, 纬度)，WGS-84。"""
import math
from control import Controller, number, error_deg

M = math.pi * 6371008.8 / 180


def point(p):
    if not isinstance(p, (list, tuple)) or len(p) != 2:
        raise ValueError("坐标格式错误")
    return number(p[0], -180, 180), number(p[1], -85, 85)


def xy(origin, p):
    return ((p[0]-origin[0]+540) % 360-180)*M*math.cos(math.radians(origin[1])), (p[1]-origin[1])*M


def distance(a, b):
    return math.hypot(*xy(a, b))


class Path:
    """按当前位置投影到路线，再按弧长选前视点，限制交叉路口跳段。"""
    def __init__(self, points):
        if not 2 <= len(points) <= 5000:
            raise ValueError("路线点数无效")
        self.points = [point(points[0])]
        self.lengths = [0.]
        for raw in points[1:]:
            p = point(raw)
            length = distance(self.points[-1], p)
            if length > 0.1:
                self.points.append(p)
                self.lengths.append(self.lengths[-1]+length)
        if len(self.points) < 2 or self.lengths[-1] > 5000:
            raise ValueError("路线过短或超过 5 km")
        self.progress = 0.

    def project(self, pos, lookahead):
        best = None
        for i, a in enumerate(self.points[:-1]):
            if self.lengths[i] > self.progress+20:
                break
            if self.lengths[i+1] < self.progress-10:
                continue
            x, y = xy(a, pos)
            u, v = xy(a, self.points[i+1])
            f = max(0., min(1., (x*u+y*v)/(u*u+v*v)))
            s = self.lengths[i] + f*(self.lengths[i+1]-self.lengths[i])
            if s > self.progress+20:
                continue
            candidate = (math.hypot(x-f*u, y-f*v), s)
            if best is None or candidate < best:
                best = candidate
        if best is None:
            raise ValueError("定位跳变，请重新规划")
        deviation, s = best
        if deviation > 8:
            raise ValueError("偏离路线超过 8 米")
        self.progress = max(self.progress, s)
        target = min(self.lengths[-1], self.progress+lookahead)
        i = next(k for k in range(1,len(self.points)) if self.lengths[k]>=target)
        f = (target-self.lengths[i-1])/(self.lengths[i]-self.lengths[i-1])
        a, b = self.points[i-1:i+1]
        ahead = tuple(a[j]+f*(b[j]-a[j]) for j in range(2))
        return ahead, deviation, self.lengths[-1]-self.progress


class Pilot(Controller):
    def __init__(self):
        super().__init__()
        self.heading = 0.  # board samples are never used in this mode
        self.mobile = self.pos = self.accuracy = None
        self.sample_at = self.fix_at = self.sensor_at = -math.inf
        self.plan = self.ahead = self.remaining = self.deviation = None
        self.rev = 0
        self.battery = None
        self.leg = None
        self.source = ""

    def compass(self, heading, now):
        # Car also receives the board compass over USB or ROS. Keep it isolated.
        pass

    def angle(self, now):
        return self.mobile if now-self.sample_at < .65 else None

    def fault(self, now):
        if now-self.sensor_at >= .65:
            return "传感器端离线"
        if self.angle(now) is None:
            return "手机航向无效或过期"
        if self.pos is None or now-self.fix_at >= 3:
            return "手机定位无效或过期"
        if self.accuracy is None or self.accuracy > 8:
            return "定位误差超过 8 米"
        return ""

    def invalidate(self, reason):
        self.stop(reason)
        self.plan = self.ahead = self.remaining = self.deviation = None
        self.leg = None
        self.rev += 1

    def sensor(self, data, now):
        self.check(now)
        stamp = number(data["stamp"], now-.45, now)
        if stamp <= self.sensor_at:
            raise ValueError("传感器数据乱序")
        self.sensor_at = stamp
        self.battery = data.get("battery")
        if self.battery is not None:
            self.battery = number(self.battery, 0, 100)
        self.mobile = self.pos = self.accuracy = None
        if data.get("heading") is not None and data.get("trueNorth") is True:
            self.mobile = number(data["heading"], 0, 360) % 360
            self.sample_at = stamp-number(data["headingAge"], 0, 1e9)
        if data.get("pos") is not None:
            self.pos = point(data["pos"])
            self.fix_at = stamp-number(data["fixAge"], 0, 1e9)
            self.accuracy = number(data["accuracy"], .01, 1e6)
        problem = self.fault(now)
        if problem:
            self.leg = None
            if self.mode == "route":
                self.invalidate(problem)
            return
        if self.plan:
            self.leg = None
            if data.get("rev") == self.rev and data.get("bearing") is not None:
                bearing = number(data["bearing"], 0, 360)
                length = number(data["range"], 0, 10000)
                x,y = xy(self.pos, self.ahead)
                if abs(error_deg(bearing,math.degrees(math.atan2(x,y)))) <= 3 and abs(math.hypot(x,y)-length)<1:
                    self.leg = length
            if self.mode=="route" and self.leg is None:
                self.invalidate("手机导航方向未通过校验")
                return
            self.refresh()

    def refresh(self):
        try:
            self.ahead, self.deviation, self.remaining = self.plan.project(
                self.pos, max(6., self.accuracy*1.5))
        except ValueError as exc:
            self.invalidate(str(exc))
            return
        if distance(self.pos, self.plan.points[-1]) <= max(3., self.accuracy) and self.remaining <= 10:
            self.invalidate("已进入终点范围")
            return
        east, north = xy(self.pos, self.ahead)
        self.target = math.degrees(math.atan2(east, north)) % 360

    def set_plan(self, points, source, now):
        if self.mode != "idle" or self.fault(now):
            raise ValueError("请停车并等待手机定位与航向")
        plan = Path(points)
        if distance(self.pos, plan.points[0]) > 8:
            raise ValueError("起点偏移过大")
        self.plan, self.source = plan, source
        self.leg = None
        self.rev += 1
        self.reason = "路线待确认"
        self.refresh()

    def check(self, now):
        super().check(now)
        if self.mode == "route":
            problem = self.fault(now)
            if problem:
                self.invalidate(problem)
            elif now >= self.deadline:
                self.stop("导航计时结束")
            elif abs(error_deg(self.mobile, self.turn_base)) >= 3:
                self.turn_base, self.turn_at = self.mobile, now
            elif abs(self.motion[2]) >= .15 and now-self.turn_at > 3:
                self.stop("转向未得到航向反馈")
            elif abs(self.motion[2]) < .15:
                self.turn_at = now

    def receive(self, data, now):
        if data["op"] != "follow":
            if data["op"] not in ("ping", "stop", "manual"):
                raise ValueError("不支持的指令")
            return super().receive(data, now)
        self.check(now)
        stamp = number(data["stamp"], now-.35, now)
        if (self.mode != "idle" or not self.online(now) or self.fault(now)
                or not self.plan or self.leg is None or self.rev != data["rev"] or self.generation != data["generation"]):
            raise ValueError("路线或传感器状态已变化")
        self.speed = number(data["speed"], .04, .15)
        self.deadline = now+number(data["seconds"], 1, 600)
        self.phone_at = stamp
        self.turn_base, self.turn_at = self.mobile, now
        self.mode, self.reason = "route", "导航中"

    def tick(self, now):
        self.check(now)
        if self.mode == "route":
            delta = error_deg(self.target, self.mobile)
            yaw = 0. if abs(delta)<=4 else -math.copysign(min(.4, max(.14, abs(delta)*.014)), delta)
            x = self.speed*max(0., min(1., (22-abs(delta))/14))
            self.motion = (x, 0., yaw)
            self.reason = "沿路线行走" if x else "对准路线"
        return self.motion

    def state(self, now):
        state = super().state(now)
        state.update(sensor=now-self.sensor_at < .65, issue=self.fault(now),
                     pos=self.pos if now-self.fix_at < 3 else None, accuracy=self.accuracy,
                     battery=self.battery, rev=self.rev, dest=self.plan.points[-1] if self.plan else None,
                     ahead=self.ahead, target=self.target if self.plan else None,
                     remaining=self.remaining, deviation=self.deviation, source=self.source, leg=self.leg,
                     left=max(0,self.deadline-now) if self.mode=="route" else 0)
        return state
