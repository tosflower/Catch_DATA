"""模拟相机更新和手机慢消费，验证二进制预览只发送最新帧。"""
import asyncio
import unittest
import cv2
import numpy as np
from wechat_gateway import Dataset, preview_stream, HTTPException


class Phone:
    headers = {"authorization": "Bearer sample"}

    def __init__(self, dataset):
        self.dataset = dataset
        self.received = []

    async def accept(self):
        pass

    async def close(self, code=1000):
        self.code = code

    async def receive_text(self):
        if len(self.received) == 2:
            return 'done'
        for i in (15, 50, 90):
            value = i + len(self.received)*50
            self.dataset.latest_pair = [np.full((72,128,3),v,np.uint8) for v in (value,200)]
            self.dataset.state['frame_ms'] = value
        return 'next'

    async def send_bytes(self, data):
        self.received.append(cv2.imdecode(np.frombuffer(data,np.uint8),1))


async def authorize(header):
    if header != 'Bearer sample':
        raise HTTPException(401)


class StreamTest(unittest.TestCase):
    def test_stream(self):
        async def run():
            for view, shape in [('left',(540,960)),('stereo',(270,960))]:
                dataset = Dataset(None)
                phone = Phone(dataset)
                await preview_stream(phone,dataset,authorize,view)
                self.assertEqual([int(im[0,0,0]) for im in phone.received],[90,140])
                self.assertEqual(phone.received[0].shape[:2],shape)
                self.assertIsNone(dataset.status('meta')['preview'])
                phone.headers = {}
                await preview_stream(phone,dataset,authorize,view)
                self.assertEqual(phone.code,1008)
        # 受限测试环境中定期唤醒事件循环以收取线程池结果。
        async def main():
            task = asyncio.create_task(run())
            while not task.done():
                await asyncio.sleep(.01)
            await task
        loop = asyncio.new_event_loop()
        try:
            loop.run_until_complete(main())
        finally:
            loop.close()


if __name__ == '__main__':
    unittest.main()
