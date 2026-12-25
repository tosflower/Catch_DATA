"""Local loopback tests for single-phone and two-phone ownership."""
import unittest
from aiohttp.test_utils import AioHTTPTestCase
from jetson import Station
from jetson_io import Camera
from pilot import Pilot
from server import Car


class UnifiedTests(AioHTTPTestCase):
    async def get_application(self):
        self.station = Station(Car(True, controller=Pilot()), Camera("none"), None)
        return self.station.app()

    async def pair(self, role, token=None):
        ws = await self.client.ws_connect("/ws/"+role, origin=str(self.client.make_url("/")).rstrip("/"))
        await ws.send_str(token or self.station.tokens[role])
        return ws

    async def test_combined(self):
        one = await self.pair("combined")
        s = await one.receive_json()
        await one.send_json(dict(op="ping", stamp=s["stamp"], generation=s["generation"],
                                 sample=dict(pos=[114, 30], accuracy=2, heading=42, trueNorth=True,
                                             headingAge=0, fixAge=0)))
        data = await one.receive_json()
        self.assertEqual(data["heading"], 42)
        self.assertEqual(data["pos"], [114, 30])
        self.assertEqual(data["mode"], "idle")
        for role in ["sensor","command","combined"]:
            other = await self.pair(role)
            self.assertEqual((await other.receive()).data, 4002)
        await one.close()

    async def test_two_phones(self):
        for role in ["sensor","command"]:
            ws = await self.pair(role)
            self.assertEqual((await ws.receive_json())["role"], role)
        combined = await self.pair("combined")
        self.assertEqual((await combined.receive()).data, 4002)

    async def test_wrong_token(self):
        ws = await self.pair("combined", self.station.tokens["sensor"])
        self.assertEqual((await ws.receive()).data, 4001)
