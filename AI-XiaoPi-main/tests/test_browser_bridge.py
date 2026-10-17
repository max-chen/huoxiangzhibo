"""Local protocol tests only. These never connect to or claim to verify a live room."""
import asyncio
import json
import logging
from pathlib import Path
import tempfile
import unittest

from aiohttp import ClientSession
from aiohttp.test_utils import TestServer

from core.live.browser_bridge import BrowserBridge, load_token, room_id
from core.live.douyin_proxy_collector import DouyinProxyCollector


class ValidationTests(unittest.TestCase):
    def test_room_input(self):
        self.assertEqual(room_id('123'), '123')
        self.assertEqual(room_id('https://live.douyin.com/123?x=1'), '123')
        for value in (None, '', 'https://evil.test/123', 'https://live.douyin.com.evil/123', 'https://v.douyin.com/a/'):
            with self.assertRaises(ValueError):
                room_id(value)

    def test_private_persistent_token(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'token'
            token = load_token(path)
            self.assertGreaterEqual(len(token), 32)
            self.assertEqual(token, load_token(path))
            self.assertEqual(path.stat().st_mode & 0o777, 0o600)


class BridgeTests(unittest.IsolatedAsyncioTestCase):
    async def asyncSetUp(self):
        self.bridge = BrowserBridge('t' * 40, room='123')
        self.server = TestServer(self.bridge.app())
        await self.server.start_server()
        self.session = ClientSession()
        self.headers = {'X-Xiaopi-Token': 't' * 40}
        self.message = {'room_url': 'https://live.douyin.com/123', 'content': 'TEST ONLY，不是直播验证', 'username': '测试观众', 'id': 'isolated-test-1'}

    async def asyncTearDown(self):
        await self.session.close()
        await self.server.close()

    async def post(self, path, body, headers=None):
        return await self.session.post(self.server.make_url(path), json=body, headers=self.headers if headers is None else headers)

    async def test_empty_status_not_connected(self):
        response = await self.session.get(self.server.make_url('/health'))
        status = await response.json()
        self.assertFalse(status['source_connected'])
        self.assertEqual(status['accepted_comments'], 0)
        self.assertEqual(status['bot_clients'], 0)
        self.assertNotIn('token', status)

    async def test_unauthorized_and_cross_origin_rejected(self):
        for headers in ({}, {'X-Xiaopi-Token': 'wrong'}, {**self.headers, 'Origin': 'https://live.douyin.com'}):
            response = await self.post('/ingest', self.message, headers)
            self.assertIn(response.status, (401, 403))
        response = await self.session.get(self.server.make_url('/health'), headers={'Host': 'evil.test'})
        self.assertEqual(response.status, 403)
        self.assertEqual(self.bridge.accepted, 0)

    async def test_bad_payloads_and_wrong_room_rejected(self):
        for body in ([], {'content': ''}, {**self.message, 'content': ''}, {**self.message, 'id': 8}, {**self.message, 'content': 'a' * 2001}):
            self.assertEqual((await self.post('/ingest', body)).status, 400)
        self.assertEqual((await self.post('/ingest', {**self.message, 'room_url': 'https://live.douyin.com/456'})).status, 409)
        self.assertEqual(self.bridge.accepted, 0)

    async def test_source_heartbeat_does_not_count_as_comment(self):
        response = await self.post('/source', {'room_url': self.message['room_url'], 'visible': True})
        status = await response.json()
        self.assertTrue(status['source_connected'])
        self.assertTrue(status['page_visible'])
        self.assertEqual(status['accepted_comments'], 0)
        self.assertEqual((await self.post('/source', {'room_url': 'https://live.douyin.com/456'})).status, 409)

    async def test_websocket_protocol_existing_collector(self):
        ws = await self.session.ws_connect(self.server.make_url('/'))
        self.assertEqual(len(self.bridge.clients), 1)
        response = await self.post('/ingest', self.message)
        self.assertEqual(response.status, 200)
        raw = await ws.receive_str(timeout=2)
        envelope = json.loads(raw)
        self.assertEqual(envelope['Type'], 1)
        self.assertIsInstance(envelope['Data'], str)
        received = []
        async def collect(message):
            received.append(message)
        collector = DouyinProxyCollector(collect, logger=logging.getLogger('test'))
        await collector._process_message(raw)
        self.assertEqual(received[0]['username'], self.message['username'])
        self.assertEqual(received[0]['content'], self.message['content'])
        self.assertEqual(collector.stats['danmaku_count'], 1)
        self.assertEqual(self.bridge.accepted, 1)
        self.assertEqual(self.bridge.forwarded, 1)
        response = await self.post('/ingest', self.message)
        self.assertEqual(await response.json(), {'duplicate': True})
        self.assertEqual(self.bridge.accepted, 1)
        await ws.close()
        await asyncio.sleep(.01)
        self.assertEqual(len(self.bridge.clients), 0)

    async def test_no_history_replay(self):
        self.assertEqual((await self.post('/ingest', self.message)).status, 200)
        self.assertEqual(self.bridge.forwarded, 0)
        ws = await self.session.ws_connect(self.server.make_url('/'))
        with self.assertRaises(asyncio.TimeoutError):
            await ws.receive_str(timeout=.05)
        await ws.close()

    async def test_dashboard_has_local_pairing_only(self):
        response = await self.session.get(self.server.make_url('/'))
        self.assertEqual(response.status, 200)
        self.assertIn('t' * 40, await response.text())
        self.assertEqual(response.headers['Cache-Control'], 'no-store')
        self.assertIn("frame-ancestors 'none'", response.headers['Content-Security-Policy'])
        response = await self.session.get(self.server.make_url('/'), headers={'Origin': 'https://evil.test'})
        self.assertEqual(response.status, 403)


if __name__ == '__main__':
    unittest.main()
