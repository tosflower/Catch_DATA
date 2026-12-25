"""与固件四轮运动模式、单位以及方向约定对照。"""
import math
import unittest

from wheel_velocity import body_velocity


class WheelVelocityTest(unittest.TestCase):
    def test_axes(self):
        v = math.pi * .08  # 60 RPM 即每秒一圈
        for rpm, expected in [
            ([0]*4, (0, 0, 0, 0)),
            ([-60]*4, (-v, 0, 0, v)),
            ([-60, 60, -60, 60], (0, v, 0, v)),
            ([60, -60, -60, 60], (0, 0, v/.22, 0)),
            ([0, 60, 0, 60], (v/2, v/2, 0, v/math.sqrt(2))),
        ]:
            for result, target in zip(body_velocity(rpm), expected):
                self.assertAlmostEqual(result, target)

    def test_invalid(self):
        with self.assertRaises(ValueError):
            body_velocity([math.nan]*4)
        with self.assertRaises(ValueError):
            body_velocity([0]*4, track=0)


if __name__ == "__main__":
    unittest.main()
