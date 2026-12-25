import unittest

from control import Controller, ZERO, error_deg


class DriveTest(unittest.TestCase):
    def setUp(self):
        self.c = Controller()
        self.c.heartbeat(9, 0)
        self.c.compass(359, 0)

    def send(self, op, now=0, **params):
        data = dict(op=op, speed=.08, generation=self.c.generation, stamp=now,
                    target=1, seconds=1, x=1, y=0, z=0)
        self.c.receive({**data, **params}, now)

    def test_wrap_and_deadband(self):
        self.assertEqual(error_deg(359, 1), -2)
        self.assertEqual(error_deg(1, 359), 2)
        self.send("auto")
        self.assertEqual(self.c.tick(.05), (.08, 0, 0))

    def test_turn_and_correct(self):
        self.send("auto", target=90)
        self.assertEqual(self.c.tick(.05), (0, 0, -.6))
        self.c.compass(102, .2)
        x, _, yaw = self.c.tick(.21)
        self.assertTrue(0 < x < .08 and yaw > 0)

    def test_timer_includes_turning(self):
        self.send("auto", target=100)
        for n in range(1, 11):
            self.c.compass(359, n/10)
            self.send("ping", n/10)
        self.assertEqual(self.c.tick(1), ZERO)
        self.assertEqual(self.c.reason, "定时结束")

    def test_phone_timeout_and_queued_manual(self):
        self.send("manual")
        generation = self.c.generation
        self.assertEqual(self.c.tick(.401), ZERO)
        self.send("manual", .45, generation=generation)
        self.assertEqual(self.c.tick(.46), ZERO)

    def test_bad_heading_does_not_resume(self):
        self.send("auto")
        self.c.compass(float("nan"), .1)
        self.c.compass(1, .2)
        self.assertEqual(self.c.tick(.21), ZERO)

    def test_stale_compass(self):
        self.send("auto")
        for now in (.25, .5, .7):
            self.send("ping", now)
        self.assertEqual(self.c.reason, "航向失效")
        self.assertEqual(self.c.tick(.7), ZERO)

    def test_heartbeat(self):
        self.send("manual")
        for n in range(1, 13):
            self.send("ping", n/5)
        self.assertEqual(self.c.tick(2.4), ZERO)
        self.assertEqual(self.c.reason, "车辆心跳超时")

    def test_reboot(self):
        self.send("auto")
        self.c.heartbeat(0, .1)
        self.assertEqual(self.c.tick(.2), ZERO)
        self.assertIsNone(self.c.angle(.2))

    def test_manual_without_compass(self):
        self.c.compass(float("nan"), 0)
        self.send("manual", y=1)
        self.assertAlmostEqual(self.c.tick(.1)[0], .08/2**.5)
        self.send("stop", .1)
        self.assertEqual(self.c.tick(.11), ZERO)

    def test_reject_invalid_commands(self):
        for params in [dict(speed=float("nan")), dict(seconds=61),
                       dict(target=-1), dict(stamp=-1), dict(speed=True)]:
            with self.assertRaises(ValueError):
                self.send("auto", **params)
            self.assertEqual(self.c.mode, "idle")


if __name__ == "__main__":
    unittest.main()
