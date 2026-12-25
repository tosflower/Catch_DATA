"""Direct native USB transport shared by the Windows launcher and local tests."""
import math
import struct
import zlib

import serial
from serial.tools import list_ports

CMD = struct.Struct("<4sIIhhhH")
STATUS = struct.Struct("<4sII5fdd16s")
CAL_PKT = struct.Struct("<4sII8fB3x")
CRC = struct.Struct("<I")


def device(name):
    if name != "auto":
        return name
    ports = [p.device for p in list_ports.comports() if (p.vid, p.pid) == (0x303a, 0x1001)]
    if len(ports) != 1:
        raise RuntimeError(f"找到 {len(ports)} 个 ESP 原生 USB 设备 {ports}，请检查 USB3 或指定 COM 口")
    return ports[0]


def frame(session, stamp, velocity, action=0):
    values = [round(x*1000) for x in velocity]
    body = CMD.pack(b"XTC1", session, stamp, *values, action)
    return body + CRC.pack(zlib.crc32(body))


def import_frame(session, stamp, cfg):
    bias = [float(x) for x in cfg["bias"]]
    scale = [float(x) for x in cfg["scale"]]
    if len(bias) != 3 or len(scale) != 3:
        raise ValueError("bias/scale must have 3 elements")
    decl = float(cfg.get("declination", 0.0))
    yaw = float(cfg.get("yaw", 0.0))
    valid = 1 if cfg.get("valid", True) else 0
    body = CAL_PKT.pack(b"XTI1", session, stamp, *bias, *scale, decl, yaw, valid)
    return body + CRC.pack(zlib.crc32(body))


class UsbLink:
    def __init__(self, name):
        self.port = serial.Serial(port=None, baudrate=115200, timeout=0, write_timeout=.05)
        self.port.dtr = self.port.rts = False
        self.port.port = device(name)
        self.port.open()
        self.port.reset_input_buffer()
        self.buffer = bytearray()
        self.session = self.stamp = 0
        self.sent = -math.inf
        self.ready = False
        self.count = 0
        self.compass = ""
        self.pending_action = 0
        self.pending_import = None
        self.calibration = None
        print(f"已打开 {self.port.port}，等待星途 USB 固件响应", flush=True)

    def receive(self, car, now):
        c = car.ctrl
        if self.session and now-self.sent >= .22:
            self.session = self.stamp = 0
            self.ready = False
            c.stop("USB 应答超时")
            c.heading = None
            c.beat_at = -math.inf
            self.port.reset_input_buffer()
            self.buffer.clear()
        self.buffer.extend(self.port.read(4096))
        status_size = STATUS.size + CRC.size
        cal_size = CAL_PKT.size + CRC.size
        while len(self.buffer) >= min(status_size, cal_size):
            i_st = self.buffer.find(b"XTS2")
            i_cal = self.buffer.find(b"XTC2")
            candidates = [(i, kind) for i, kind in ((i_st, "status"), (i_cal, "cal")) if i >= 0]
            if not candidates:
                del self.buffer[:-3]
                return
            offset, kind = min(candidates)
            del self.buffer[:offset]
            body_size = STATUS.size if kind == "status" else CAL_PKT.size
            size = body_size + CRC.size
            if len(self.buffer) < size:
                return
            body = self.buffer[:body_size]
            if zlib.crc32(body) != CRC.unpack_from(self.buffer, body_size)[0]:
                del self.buffer[0]
                continue
            del self.buffer[:size]
            if kind == "cal":
                _, session, _, *vals = CAL_PKT.unpack(body)
                if session and (not self.session or session == self.session):
                    valid = bool(vals.pop())
                    self.calibration = {
                        "valid": valid,
                        "bias": [round(v, 4) for v in vals[:3]],
                        "scale": [round(v, 4) for v in vals[3:6]],
                        "declination": round(vals[6], 4),
                        "yaw": round(vals[7], 4),
                    }
                continue
            _, session, stamp, heading, *values = STATUS.unpack(body)
            status = values.pop().split(b"\0", 1)[0].decode("ascii", "replace")
            if not session or (self.session and session != self.session):
                continue
            if self.session == session and self.stamp == stamp:
                continue
            if not self.session:
                c.stop("USB 已连接")
                print("已收到小车状态", flush=True)
            self.session, self.stamp = session, stamp
            self.compass = status
            self.ready = True
            self.count += 1
            c.heartbeat(self.count, now)
            c.compass(heading, now)
            car.wheels = values[:4] if all(map(math.isfinite, values[:4])) else None
            car.fix = values[4:] if all(map(math.isfinite, values[4:])) else None
            car.wheels_at = car.fix_at = now

    def command(self, action):
        self.pending_action = action

    def import_calibration(self, cfg):
        import_frame(0, 0, cfg)  # validate eagerly
        self.pending_import = cfg

    def transmit(self, velocity, now):
        action = 0
        if not self.session:
            if now-self.sent < .16:
                return
            velocity = (0, 0, 0)
        elif not self.ready:
            return
        elif self.pending_import is not None:
            cfg, self.pending_import = self.pending_import, None
            self.port.write(import_frame(self.session, self.stamp, cfg))
            self.sent = now
            self.ready = False
            return
        else:
            action, self.pending_action = self.pending_action, 0
        self.port.write(frame(self.session, self.stamp, velocity, action))
        self.sent = now
        self.ready = False

    def close(self):
        try:
            if self.session:
                self.port.write(frame(0, 0, (0, 0, 0)))
        except serial.SerialException:
            pass
        finally:
            self.port.close()
