import math
import unittest
from control import ZERO
from coordinates import gcj, wgs
from pilot import Pilot, Path, xy, distance
from jetson import Station
from server import Car
from jetson_io import Camera

ORIGIN=(116.397428,39.90923)
END=(ORIGIN[0],ORIGIN[1]+.001)


class PilotTests(unittest.TestCase):
    def setUp(self):
        self.c = Pilot()
        self.c.heartbeat(10,0)
        self.sample(0)
        self.c.set_plan([ORIGIN, END],"test",.01)
        self.sample(.1)

    def sample(self,t,**updates):
        d=dict(stamp=t, heading=0, trueNorth=True, headingAge=.02, pos=ORIGIN, fixAge=.1, accuracy=2)
        if self.c.ahead:
            x,y=xy(updates.get("pos",ORIGIN),self.c.ahead)
            d.update(rev=self.c.rev,bearing=math.degrees(math.atan2(x,y))%360,range=math.hypot(x,y))
        self.c.sensor({**d,**updates}, t)

    def send(self,op="follow",t=.11,**updates):
        d=dict(op=op,stamp=t,rev=self.c.rev,generation=self.c.generation,speed=.08,seconds=20)
        self.c.receive({**d,**updates},t)

    def test_no_automatic_start(self):
        self.assertEqual(self.c.tick(.1),ZERO)
        self.assertEqual(self.c.mode,"idle")
        with self.assertRaises(ValueError):
            self.send(rev=0)

    def test_phone_only(self):
        self.send()
        self.c.compass(float("nan"),.12)
        self.assertEqual(self.c.tick(.12),(.08,0,0))
        self.sample(.2,heading=90)
        self.assertEqual(self.c.tick(.2),(0,0,.4))
        self.sample(.3,heading=270)
        self.assertEqual(self.c.tick(.3),(0,0,-.4))

    def test_lost_controller_no_restart(self):
        self.send()
        self.sample(.55)
        self.assertEqual(self.c.tick(.56),ZERO)
        self.send("ping",.6)
        self.assertEqual(self.c.mode,"idle")

    def test_lost_sensor(self):
        self.send()
        for t in [.3,.5,.7,.81]:
            self.send("ping",t)
        self.assertEqual(self.c.tick(.81),ZERO)
        self.assertIsNone(self.c.plan)

    def test_navigation_faults(self):
        for values in (dict(headingAge=.8),dict(accuracy=15),dict(fixAge=4),
                       dict(trueNorth=False),dict(pos=(116.405,39.91)),dict(bearing=185)):
            with self.subTest(values=values):
                self.setUp()
                self.send()
                self.sample(.25,**values)
                self.assertEqual(self.c.tick(.26),ZERO)
                self.assertIsNone(self.c.plan)

    def test_arrival(self):
        self.c.set_plan([ORIGIN,(ORIGIN[0],ORIGIN[1]+.0001)],"short",.11)
        self.sample(.15)
        self.send(t=.18)
        self.sample(.2,pos=(ORIGIN[0],ORIGIN[1]+.00009))
        self.assertEqual(self.c.tick(.21),ZERO)
        self.assertIn("终点",self.c.reason)

    def test_start_requires_both_roles(self):
        self.c.set_plan([ORIGIN,END],"new",.11)
        with self.assertRaises(ValueError):
            self.send(t=.12)
        station=Station(Car(True,controller=self.c),Camera("none"),None)
        with self.assertRaises(ValueError):
            station.dispatch("sensor",{"op":"follow"},.13)
        with self.assertRaises(ValueError):
            station.dispatch("command",{"op":"sample"},.14)

    def test_coordinates_and_turn(self):
        self.assertLess(distance(wgs(gcj(ORIGIN)),ORIGIN),.01)
        self.assertGreater(distance(gcj(ORIGIN),ORIGIN),100)
        corner=(ORIGIN[0],ORIGIN[1]+.00005)
        path=Path([ORIGIN,corner,(corner[0]+.0002,corner[1])])
        ahead,dev,remaining=path.project(ORIGIN,9)
        self.assertGreater(ahead[0],corner[0])
        self.assertAlmostEqual(dev,0)
        self.assertGreater(remaining,15)

    def test_no_turn_feedback(self):
        self.send()
        for n in range(2,36):
            t=n/10
            self.c.heartbeat(n+10,t)
            self.sample(t,heading=90)
            self.send("ping",t)
            self.c.tick(t)
        self.assertEqual(self.c.mode,"idle")
        self.assertIn("转向",self.c.reason)


if __name__=="__main__":
    unittest.main()
