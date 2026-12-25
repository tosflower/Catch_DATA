"""通过模拟 WebSocket 验证登录、回中、转发、退出和 USB 帧布局。"""
import asyncio
import struct
import tempfile
import threading
import unittest
import zlib
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch
from wechat_gateway import configure, create_app, Login, Dataset, WebSocketDisconnect
from dataset_sync import CENTER, Sample, pad_frame, decode, REPLY


class PadTest(unittest.IsolatedAsyncioTestCase):
    async def test_remote(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder)/'conf'
            configure(path,'test-password')
            dataset = Dataset(None,allow_pad=True)
            sample=Sample(0,20000,(0,)*4,90)
            t=SimpleNamespace(lock=threading.Lock(),samples=[sample],remote=[0,*CENTER])
            dataset.telemetry=t
            dataset.state['phase']='preview'
            with patch('wechat_gateway.Dataset',return_value=dataset):
                routes={r.path:r.endpoint for r in create_app(path).routes}
            result=await routes['/api/login'](Login(password='test-password'))
            calls=[]
            class Client:
                headers={'authorization':'Bearer '+result['token']}
                async def accept(self): pass
                async def send_json(self,msg):
                    calls.append(tuple(t.remote[1:]))
                async def receive_json(self):
                    if len(calls)>2:
                        raise WebSocketDisconnect()
                    t.samples[0]=Sample(0,20000,(0,)*4,90,flags=2)
                    return [127,0,127,513]
            await routes['/api/pad'](Client())
            self.assertEqual(calls,[CENTER,CENTER,(127,0,127,127,8,1,2)])
            self.assertEqual(t.remote,[0,*CENTER])
            # 一次延迟超过控制有效期，丢弃迟到的油门，保持连接并要求回中。
            calls.clear()
            replies=[]
            class SlowPhone(Client):
                async def send_json(self,msg):
                    replies.append(msg)
                    await super().send_json(msg)
                async def receive_json(self):
                    if len(calls)==2:
                        await asyncio.sleep(.19)
                    if len(calls)>4:
                        raise WebSocketDisconnect()
                    return [127,0,127,513]
            await routes['/api/pad'](SlowPhone())
            self.assertEqual(len(calls),5)
            self.assertEqual(calls[2],CENTER)
            self.assertTrue(replies[2]['reset'])
            self.assertEqual(calls[3],CENTER)
            self.assertEqual(t.remote,[0,*CENTER])
            # 持续超时应断开，并确保上一次运动不会续期。
            class SilentPhone(Client):
                async def receive_json(self):
                    await asyncio.sleep(1)
                async def close(self,code):
                    self.code=code
            silent=SilentPhone()
            await routes['/api/pad'](silent)
            self.assertEqual(silent.code,4003)
            self.assertEqual(t.remote,[0,*CENTER])
            data=pad_frame(5,8,(127,0,127,127,8,1,2))
            self.assertEqual(len(data),24)
            self.assertEqual(data[12:19],bytes((127,0,127,127,8,1,2)))
            self.assertEqual(struct.unpack('<I',data[-4:])[0],zlib.crc32(data[:-4]))
            reply=REPLY.pack(b'XTP2',5,22000,20000,20000,0,0,0,0,90,18,0x8000,0)[:-4]
            reply+=struct.pack('<I',zlib.crc32(reply))
            self.assertEqual(decode(reply,5,True)[1].flags,18)


if __name__=='__main__':
    unittest.main()
