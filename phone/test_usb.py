"""No hardware access. Exercise USB framing, split reads and lost responses."""
import math
from types import SimpleNamespace
import unittest
from unittest.mock import patch
import zlib

from control import Controller, ZERO
from usb_link import UsbLink, CMD, CRC, STATUS, CAL_PKT, frame, import_frame


class UsbTests(unittest.TestCase):
    def test_command(self):
        pkt = frame(17, 1001, (.08, -.02, .65))
        self.assertEqual(len(pkt), 24)
        self.assertEqual(CMD.unpack(pkt[:-4]), (b'XTC1', 17, 1001, 80, -20, 650, 0))
        self.assertEqual(CRC.unpack(pkt[-4:])[0], zlib.crc32(pkt[:-4]))

    @patch("usb_link.serial.Serial")
    def test_frames(self, factory):
        link = UsbLink("TEST")
        car = SimpleNamespace(ctrl=Controller())
        body = STATUS.pack(b'XTS2', 99, 1300, 359., 1., 2., 3., 4., math.nan, math.nan, b'ok')
        pkt = body + CRC.pack(zlib.crc32(body))
        self.assertEqual(len(pkt), 68)
        link.port.read.side_effect = [b"noise"+body+b"xxxx"+pkt[:11], pkt[11:], b""]
        link.transmit((.1, 0, 0), 1)
        link.port.write.assert_called_with(frame(0, 0, ZERO))
        link.receive(car, 1.02)
        self.assertFalse(link.ready)
        link.receive(car, 1.05)
        self.assertEqual(car.wheels, [1, 2, 3, 4])
        self.assertEqual(car.ctrl.heading, 359.)
        self.assertEqual(link.compass, 'ok')
        self.assertIsNone(car.fix)
        link.command(2)
        link.transmit((.1, 0, 0), 1.05)
        link.port.write.assert_called_with(frame(99, 1300, (.1, 0, 0), 2))
        link.ready = True
        link.transmit((.1, 0, 0), 1.08)
        link.port.write.assert_called_with(frame(99, 1300, (.1, 0, 0), 0))
        cfg = {"valid": True, "bias": [1.5, -2.5, 3.5], "scale": [1.0, 1.05, 0.95], "declination": -4.5, "yaw": 90.0}
        cal_body = CAL_PKT.pack(b"XTC2", 99, 1300, *cfg["bias"], *cfg["scale"], cfg["declination"], cfg["yaw"], 1)
        cal_pkt = cal_body + CRC.pack(zlib.crc32(cal_body))
        link.port.read.side_effect = [cal_pkt, b""]
        link.receive(car, 1.09)
        self.assertEqual(link.calibration["valid"], True)
        self.assertEqual(link.calibration["bias"], cfg["bias"])
        link.ready = True
        link.import_calibration(cfg)
        link.transmit((0, 0, 0), 1.10)
        link.port.write.assert_called_with(import_frame(99, 1300, cfg))
        car.ctrl.mode = 'manual'
        link.receive(car, 1.35)
        self.assertFalse(car.ctrl.online(1.35))
        self.assertEqual(car.ctrl.mode, 'idle')
        link.transmit((.1, 0, 0), 1.35)
        link.port.write.assert_called_with(frame(0, 0, ZERO))


if __name__ == '__main__':
    unittest.main()
