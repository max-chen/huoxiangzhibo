"""Read-only conversations: no real LLM, no audio, no chat persistence."""
import asyncio
import json
import unittest
from types import SimpleNamespace
from unittest.mock import AsyncMock, MagicMock

from aiohttp import web
from aiohttp.test_utils import TestClient, TestServer

from core.danmaku.handler import DanmakuHandler
from core.danmaku.monitor import ConversationMonitor, dashboard_guard, dashboard_page
from core.danmaku.service import DanmakuService


class MonitorTests(unittest.TestCase):
    def test_counters_and_terminal_updates_are_idempotent(self):
        monitor = ConversationMonitor()
        first = monitor.add({'username': '观众', 'content': '你好'})
        monitor.update(first, 'generating', reply='你')
        monitor.update(first, 'playing', reply='你好', backend='afplay')
        monitor.update(first, 'completed')
        monitor.update(first, 'generating', reply='迟到文本')
        monitor.update(first, 'completed')
        second = monitor.add({'content': '新评论'})
        monitor.update(second, 'skipped')
        monitor.update(second, 'skipped')
        data = monitor.snapshot()
        self.assertEqual(data['counts'], {'received': 2, 'replies': 1, 'played': 1, 'skipped': 1})
        self.assertEqual(data['records'][0]['reply'], '你好')
        self.assertEqual(data['records'][0]['status'], 'completed')

    def test_bounds_keep_active_reply_during_skipped_flood(self):
        monitor = ConversationMonitor(3)
        active = monitor.add({'content': '正在回复'})
        monitor.update(active, 'generating')
        for i in range(30):
            monitor.update(monitor.add({'content': str(i)}), 'skipped')
        self.assertEqual(len(monitor.records), 3)
        self.assertIn(active, monitor.records)
        self.assertEqual(monitor.total_received, 31)
        self.assertEqual(monitor.total_skipped, 30)

    def test_snapshot_is_a_copy_and_excludes_raw_data(self):
        monitor = ConversationMonitor()
        event = monitor.add({'content': '<script>bad</script>', 'raw_data': {'token': 'SECRET'}})
        data = monitor.snapshot()
        data['records'][0]['content'] = 'changed'
        data['counts']['received'] = 99
        monitor.update(event, 'generating', api_key='SECRET')
        self.assertEqual(monitor.records[event]['content'], '<script>bad</script>')
        self.assertNotIn('SECRET', json.dumps(monitor.snapshot()))
        self.assertEqual(monitor.total_received, 1)

    def test_cancelled_reply_cannot_be_revived_by_worker(self):
        monitor = ConversationMonitor()
        event = monitor.add({'content': '你好'})
        monitor.update(event, 'cancelled')
        monitor.update(event, 'generating', reply='迟到的回复')
        self.assertEqual(monitor.records[event]['status'], 'cancelled')
        self.assertEqual(monitor.total_replies, 0)

    def test_text_lengths_and_minimum_capacity(self):
        monitor = ConversationMonitor(0)
        monitor.add({'username': '名'*300, 'content': '字'*3000})
        row = monitor.snapshot()['records'][0]
        self.assertEqual(len(row['username']), 200)
        self.assertEqual(len(row['content']), 3000)
        self.assertFalse(row['content_truncated'])
        self.assertEqual(monitor.max_records, 1)


class HandlerMonitorTests(unittest.IsolatedAsyncioTestCase):
    def setUp(self):
        self.monitor = ConversationMonitor()
        self.llm = MagicMock()
        self.llm.response.return_value = iter(['你好', '呀😀'])
        self.player = SimpleNamespace(speak=AsyncMock(), close=AsyncMock(), last_backend='afplay')
        self.handler = DanmakuHandler({'prompt': 'test'}, self.llm, None, MagicMock(), MagicMock(), self.player, self.monitor)

    async def process(self, content='你好'):
        await self.handler.add_danmaku({'username': '测试观众', 'content': content})
        item = self.handler.message_queue.get_nowait()
        await self.handler._process_danmaku(item)
        return self.monitor.records[item['_monitor_id']]

    async def test_busy_comment_still_visible_as_skipped(self):
        self.handler.is_speaking = True
        original = {'username': '观众', 'content': '忙时弹幕'}
        await self.handler.add_danmaku(original)
        self.assertNotIn('_monitor_id', original)
        self.assertEqual(self.monitor.snapshot()['records'][0]['status'], 'skipped')
        self.assertTrue(self.handler.message_queue.empty())

    async def test_latest_comment_marks_old_as_skipped(self):
        await self.handler.add_danmaku({'content': '旧'})
        await self.handler.add_danmaku({'content': '新'})
        self.assertEqual([r['status'] for r in self.monitor.snapshot()['records']], ['skipped', 'queued'])

    async def test_response_is_paired_and_completed_after_audio(self):
        observed = []
        async def speak(text, on_state):
            self.assertEqual(text, '你好呀')
            on_state('synthesizing', 'edge')
            observed.append(self.monitor.snapshot()['records'][0]['status'])
            on_state('playing', 'afplay')
            observed.append(self.monitor.snapshot()['records'][0]['status'])
        self.player.speak.side_effect = speak
        row = await self.process()
        self.assertEqual(observed, ['synthesizing', 'playing'])
        self.assertEqual((row['username'], row['content'], row['reply']), ('测试观众', '你好', '你好呀😀'))
        self.assertEqual(row['status'], 'completed')
        self.assertEqual(self.monitor.total_played, 1)

    async def test_emoji_comment_is_ignored(self):
        row = await self.process('😀')
        self.assertEqual(row['status'], 'ignored')
        self.llm.response.assert_not_called()

    async def test_empty_response_is_error(self):
        self.llm.response.return_value = iter([])
        row = await self.process()
        self.assertEqual(row['status'], 'error')
        self.player.speak.assert_not_awaited()

    async def test_provider_failure_does_not_leak_secret(self):
        self.llm.response.side_effect = RuntimeError('SECRET-TEST-KEY')
        row = await self.process()
        self.assertEqual(row['status'], 'error')
        self.assertNotIn('SECRET-TEST-KEY', json.dumps(self.monitor.snapshot()))

    async def test_player_failure_is_not_marked_played(self):
        self.player.speak.side_effect = RuntimeError('audio failed')
        row = await self.process()
        self.assertEqual(row['status'], 'error')
        self.assertEqual(self.monitor.total_played, 0)

    async def test_emoji_reply_shown_without_playback(self):
        self.llm.response.return_value = iter(['😀'])
        row = await self.process()
        self.assertEqual(row['status'], 'replied')
        self.assertEqual(row['reply'], '😀')
        self.player.speak.assert_not_awaited()

    async def test_cancel_during_audio_preserves_final_state(self):
        playing = asyncio.Event()
        async def speak(text, on_state):
            on_state('playing', 'afplay')
            playing.set()
            await asyncio.Future()
        self.player.speak.side_effect = speak
        task = asyncio.create_task(self.process())
        await asyncio.wait_for(playing.wait(), 2)
        task.cancel()
        with self.assertRaises(asyncio.CancelledError):
            await task
        row = self.monitor.snapshot()['records'][0]
        self.assertEqual(row['status'], 'cancelled')
        self.monitor.update(row['id'], 'generating', reply='late')
        self.assertEqual(self.monitor.total_played, 0)
        self.assertEqual(self.monitor.records[row['id']]['status'], 'cancelled')

    async def test_stop_marks_pending_cancelled(self):
        await self.handler.add_danmaku({'content': '待处理'})
        await self.handler.stop()
        self.assertEqual(self.monitor.snapshot()['records'][0]['status'], 'cancelled')


class DashboardHTTPTests(unittest.IsolatedAsyncioTestCase):
    async def asyncSetUp(self):
        self.service = DanmakuService({'api_key': 'SECRET-TEST-KEY', 'selected_module': {'LLM': 'DeepSeek'}})
        self.service.danmaku_collector = SimpleNamespace(websocket=SimpleNamespace(close_code=None), running=True)
        self.service.monitor.add({'content': '真实结构测试', 'raw_data': {'token': 'SECRET-TEST-KEY'}})
        app = web.Application(middlewares=[dashboard_guard])
        for path in ('/', '/dashboard', '/dashboard/'):
            app.router.add_get(path, dashboard_page)
        app.router.add_get('/api/conversations', self.service._conversation_snapshot)
        async def ota(request):
            return web.Response(text='ota unaffected')
        app.router.add_get('/xiaozhi/ota/', ota)
        self.client = TestClient(TestServer(app))
        await self.client.start_server()
        self.addAsyncCleanup(self.client.close)

    async def test_dashboard_routes_and_privacy_headers(self):
        for path in ('/', '/dashboard', '/dashboard/'):
            response = await self.client.get(path)
            self.assertEqual(response.status, 200)
            self.assertIn('火象 · 带货直播控制台', await response.text())
            self.assertEqual(response.headers['Cache-Control'], 'no-store')
            self.assertIn("frame-ancestors 'none'", response.headers['Content-Security-Policy'])

    async def test_snapshot_only_contains_public_runtime(self):
        response = await self.client.get('/api/conversations')
        self.assertEqual(response.status, 200)
        data = await response.json()
        self.assertTrue(data['runtime']['collector_connected'])
        self.assertNotIn('SECRET-TEST-KEY', json.dumps(data))
        self.assertNotIn('config', data)
        self.assertNotIn('raw_data', data['records'][0])

    async def test_untrusted_host_origin_and_cross_site_rejected(self):
        for headers in ({'Host': 'evil.example'}, {'Origin': 'https://evil.example'}, {'Sec-Fetch-Site': 'cross-site'}):
            response = await self.client.get('/api/conversations', headers=headers)
            self.assertEqual(response.status, 403)

    async def test_same_origin_allowed(self):
        response = await self.client.get('/api/conversations', headers={'Origin': str(self.client.make_url('/')).rstrip('/')})
        self.assertEqual(response.status, 200)

    async def test_ota_endpoint_unchanged_by_dashboard_guard(self):
        response = await self.client.get('/xiaozhi/ota/', headers={'Host': 'hardware.local', 'Origin': 'https://other.example'})
        self.assertEqual(response.status, 200)
        self.assertEqual(await response.text(), 'ota unaffected')

    async def test_actual_room_from_bridge_is_displayed(self):
        self.service.danmaku_handler = SimpleNamespace(add_danmaku=AsyncMock(), is_speaking=False)
        await self.service._on_danmaku_message({'content': '你好', 'raw_data': {'RoomId': '921169302662'}})
        response = await self.client.get('/api/conversations')
        self.assertEqual((await response.json())['runtime']['room_id'], '921169302662')

    async def test_closed_collector_is_not_shown_as_connected(self):
        self.service.danmaku_collector.websocket.close_code = 1000
        response = await self.client.get('/api/conversations')
        self.assertFalse((await response.json())['runtime']['collector_connected'])

    async def test_remote_peer_cannot_read_conversations(self):
        request = SimpleNamespace(path='/api/conversations', transport=MagicMock())
        request.transport.get_extra_info.return_value = ('192.168.1.50', 12345)
        downstream = AsyncMock()
        with self.assertRaises(web.HTTPForbidden):
            await dashboard_guard(request, downstream)
        downstream.assert_not_awaited()

    async def test_dashboard_has_safe_dom_and_no_external_assets(self):
        response = await self.client.get('/')
        html = await response.text()
        self.assertNotIn('innerHTML', html)
        self.assertNotIn('<script src=', html)
        self.assertIn('textContent=text', html)


if __name__ == '__main__':
    unittest.main()
