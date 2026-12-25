"""无需相机或串口的登录回归测试。"""
import time
from unittest.mock import patch
import tempfile
import unittest
import httpx
from wechat_gateway import Path, configure, create_app


class LoginTest(unittest.IsolatedAsyncioTestCase):
    async def test_session(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder)/"device.json"
            configure(path, "test-only-password")

            def client():
                return httpx.AsyncClient(transport=httpx.ASGITransport(app=create_app(path)), base_url="http://local")

            async with client() as c:
                self.assertEqual((await c.post('/api/login', json={'password':'bad'})).status_code,401)
                async def login():
                    r = await c.post('/api/login',json={'password':'test-only-password'})
                    return {'Authorization':'Bearer '+r.json()['token']}
                auth = await login()
            async with client() as c:
                # 网关重启且经过一年后仍可登录，未授权请求继续拒绝。
                with patch('wechat_gateway.time.time',return_value=time.time()+365*86400):
                    self.assertEqual((await c.get('/api/dataset',headers=auth)).status_code,200)
                    self.assertEqual((await c.get('/api/dataset')).status_code,401)
                self.assertEqual((await c.post('/api/logout',headers=auth)).status_code,200)
                self.assertEqual((await c.get('/api/dataset',headers=auth)).status_code,401)
                auth = await login()
            configure(path,'new-password')
            async with client() as c:
                self.assertEqual((await c.get('/api/dataset',headers=auth)).status_code,401)


if __name__ == '__main__':
    unittest.main()
