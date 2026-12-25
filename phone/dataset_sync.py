"""USB3 采样与时间对齐，时间戳统一为 Unix 纳秒。"""
import math
import multiprocessing
import signal
import secrets
import struct
import threading
import time
import zlib
from collections import deque
from dataclasses import dataclass

import serial

from usb_link import device
from wheel_velocity import body_velocity

REQUEST = struct.Struct("<4sI")
REPLY = struct.Struct("<4sIqqI4fBBHI")
PAD = struct.Struct("<4sII7BxI")
CENTER = (127, 127, 127, 127, 8, 0, 0)


def pad_frame(seq, board_ms, report):
    payload = PAD.pack(b"XTP1", seq, board_ms & 0xffffffff, *report, 0)[:-4]
    return payload + struct.pack("<I", zlib.crc32(payload))


MAX_GAP_NS = 35_000_000


@dataclass(frozen=True)
class Sample:
    end_us: int
    period_us: int
    rpm: tuple
    angle: int
    record_presses: int = None
    flags: int = 0

    @property
    def middle_ns(self):
        # 轮速是两次读数之间的平均值，时间放在区间中点。
        return self.end_us * 1000 - self.period_us * 500


def decode(data, seq, allow_pad=False):
    if len(data) != REPLY.size:
        return None
    tag, number, reply, end, period, a, b, c, d, angle, diff, events, crc = REPLY.unpack(data)
    if (tag != b"XTV2" and not (allow_pad and tag == b"XTP2")) or number != seq or zlib.crc32(data[:-4]) != crc:
        return None
    if diff and not allow_pad:
        raise RuntimeError("当前为差速模式，请先用 Select 切回麦轮模式。")
    if not (0 <= reply-end <= 50000 and 5000 <= period <= 35000 and angle <= 180):
        return None
    if not all(map(math.isfinite, (a, b, c, d))):
        return None
    # 旧固件预留字为 0，不能把它误认作支持 A 键的初始计数。
    presses = events & 0x7fff if events & 0x8000 else None
    return reply, Sample(end, period, (a, b, c, d), angle, presses, diff)


def sample_velocity(sample, geometry):
    # 差速底盘旋转力臂仅使用轮距，忽略横移。
    diameter, wheelbase, track = geometry
    if not sample.flags & 1:
        return body_velocity(sample.rpm, *geometry)
    vx, _, yaw, _ = body_velocity(sample.rpm, *geometry)
    return vx, 0., yaw * (wheelbase + track) / track, abs(vx)


def align(samples, timestamp, offset, rtt, geometry):
    # 同一帧两侧用同一个时钟偏移，避免更新偏移时产生插值跳变。
    target = timestamp - offset
    for a, b in zip(samples, samples[1:]):
        if not a.middle_ns <= target <= b.middle_ns:
            continue
        gap = b.middle_ns - a.middle_ns
        if not 0 < gap <= MAX_GAP_NS:
            return None
        # 角度是离散控制目标，取帧时刻之前的最后一次输出，禁止使用未来指令。
        servo = next((s for s in reversed(samples) if s.end_us*1000 <= target), None)
        if servo is None or target - servo.end_us*1000 > MAX_GAP_NS:
            return None
        ratio = (target - a.middle_ns) / gap
        rpm = tuple(x + (y-x)*ratio for x, y in zip(a.rpm, b.rpm))
        if (a.flags ^ b.flags) & 1:
            return None
        motion = sample_velocity(Sample(0, 0, rpm, servo.angle, flags=a.flags), geometry)
        return (*motion, servo.angle, *rpm,
                a.middle_ns+offset, b.middle_ns+offset, servo.end_us*1000+offset,
                offset, rtt)
    return None


class SerialReader:
    """串口在独立进程运行，避免相机 SDK 阻塞 Python 时打断轮询。"""
    def __init__(self, port, done, output, remote=None):
        self.remote = remote
        self.name_on_host = port
        self.done = done
        self.output = output

    def run(self):
        signal.signal(signal.SIGINT, signal.SIG_IGN)
        try:
            with serial.Serial(port=None, baudrate=115200, timeout=.035,
                               write_timeout=.8, exclusive=True) as port:
                port.dtr = port.rts = False
                port.port = device(self.name_on_host)
                port.open()
                print(f"已打开 {port.port}，等待 ESP32 采集应答 XTV2", flush=True)
                port.reset_input_buffer()
                self.poll(port)
        except Exception as error:
            self.output.send(str(error))
        finally:
            self.output.close()

    def poll(self, port):
        seq = secrets.randbits(32)
        last = previous_offset = 0
        board_ms = seen = 0
        was_active = False
        attempts = timeouts = invalid = slow = 0
        deadline = time.monotonic() + 5
        while not self.done.is_set():
            if time.monotonic() >= deadline:
                raise RuntimeError(f"{port.port} 未收到连续 XTV2 数据。请求 {attempts} 次，"
                                   f"写超时 {timeouts} 次，无效或缺失 {invalid} 次，"
                                   f"往返超过 12 ms {slow} 次。")
            seq = (seq+1) & 0xffffffff
            attempts += 1
            start = time.monotonic_ns()
            try:
                request = REQUEST.pack(b"XTV1", seq)
                if self.remote is not None and start - seen < 80_000_000:
                    until, *report = self.remote[:]
                    active = start < until
                    # 只在有新鲜心跳时发送控制。退出时额外发送一次回中报告。
                    if active or was_active:
                        request = pad_frame(seq, board_ms, report if active else CENTER)
                    was_active = active
                port.write(request)
            except serial.SerialTimeoutException as exc:
                timeouts += 1
                # 请求只读，启动时可换序号重试。采集中断则停止，避免跨断点插值。
                if last or timeouts >= 3:
                    stage = "采集中" if last else "启动时"
                    raise RuntimeError(f"{port.port} {stage}第 {attempts} 次请求写超时，"
                                       f"累计 {timeouts} 次。请关闭占用串口的程序，重新连接 ESP32 USB3。") from exc
                print(f"{port.port} 写入等待超时，正在重试（{timeouts}/2）", flush=True)
                self.done.wait(.2)
                port.reset_input_buffer()
                continue
            # 排除刚连接时可能残留的 micro-ROS 探测数据。
            data = port.read(REPLY.size)
            stop = time.monotonic_ns()
            wall = time.time_ns()
            result = decode(data, seq, self.remote is not None)
            rtt = stop - start
            if not result:
                invalid += 1
                port.reset_input_buffer()
                continue
            if rtt > 12_000_000:
                slow += 1
                continue
            reply, sample = result
            board_ms, seen = reply // 1000, stop
            if not last:
                port.write_timeout = .2
            if sample.end_us < last:
                raise RuntimeError("板端时钟回退，ESP32 可能重启，已结束本次记录。")
            # 在最近三秒内选择往返耗时最低的一次，跟踪时钟漂移。
            offset = wall - rtt//2 - reply*1000
            if last and abs(offset-previous_offset) > 25_000_000:
                raise RuntimeError("主机或板端时钟发生跳变，请重新开始采集。")
            previous_offset = offset
            self.output.send((stop, rtt, offset, sample))
            if sample.end_us != last:
                last = sample.end_us
                deadline = time.monotonic() + 1
            self.done.wait(max(0, .010 - (time.monotonic_ns()-start)*1e-9))


class Telemetry:
    """主进程只接收带原始时间戳的样本，用锁协调主线程和图片写入线程。"""
    def __init__(self, port, allow_pad=False):
        # spawn 不继承已打开的相机句柄及 CUDA 上下文。
        ctx = multiprocessing.get_context("spawn")
        self.done = ctx.Event()
        self.lock = threading.Lock()
        self.samples = deque(maxlen=200)
        self.clocks = deque()
        self.input, self.output = ctx.Pipe(duplex=False)
        # 共享最新一条指令，不让延迟的控制包排队。
        self.remote = ctx.Array("q", [0, *CENTER]) if allow_pad else None
        reader = SerialReader(port, self.done, self.output, self.remote)
        self.worker = ctx.Process(target=reader.run, daemon=True)
        self.error = None

    def start(self):
        self.worker.start()
        self.output.close()

    def join(self, timeout=2):
        self.worker.join(timeout)
        if self.worker.is_alive():
            self.worker.terminate()
            self.worker.join()
        self.input.close()

    def check(self):
        with self.lock:
            while not self.error and self.input.poll():
                try:
                    msg = self.input.recv()
                except EOFError:
                    self.error = "串口采集进程意外退出"
                    break
                if isinstance(msg, str):
                    self.error = msg
                    break
                stop, rtt, offset, sample = msg
                self.clocks.append((stop, rtt, offset))
                while stop - self.clocks[0][0] > 3_000_000_000:
                    self.clocks.popleft()
                if not self.samples or sample.end_us != self.samples[-1].end_us:
                    self.samples.append(sample)
            if self.error:
                raise RuntimeError(f"车辆采集失败：{self.error}")

    def match(self, timestamp, geometry, timeout=.12):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            self.check()
            with self.lock:
                if len(self.samples) >= 3:
                    _, rtt, offset = min(self.clocks, key=lambda item: item[1])
                    if self.samples[-1].middle_ns + offset >= timestamp:
                        return align(list(self.samples), timestamp, offset, rtt, geometry)
            time.sleep(.002)
        return None
