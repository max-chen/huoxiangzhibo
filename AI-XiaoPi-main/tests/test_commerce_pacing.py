"""Commerce pacing tests: no paid API, network, or real speaker playback."""
import asyncio
from pathlib import Path
import tempfile
import time
import unittest
from unittest.mock import AsyncMock, MagicMock, patch

import yaml

from core.providers.tts.edge import TTSProvider
from core.danmaku.handler import DanmakuHandler
from core.danmaku.local_audio import MacAudioPlayer
from core.danmaku.monitor import ConversationMonitor

ROOT = Path(__file__).resolve().parents[1]


class EdgeRateTests(unittest.IsolatedAsyncioTestCase):
    async def test_rate_reaches_synthesizer_for_bytes_and_file(self):
        async def stream():
            yield {'type': 'WordBoundary', 'text': 'test'}
            yield {'type': 'audio', 'data': b'audio'}
        with tempfile.TemporaryDirectory() as tmp:
            provider = TTSProvider({'voice': 'zh-CN-XiaoxiaoNeural', 'rate': '+30%'}, True)
            with patch('core.providers.tts.edge.edge_tts.Communicate') as factory:
                factory.return_value.stream.side_effect = stream
                self.assertEqual(await provider.text_to_speak('火象', None), b'audio')
                filename = str(Path(tmp) / 'audio.mp3')
                await provider.text_to_speak('火象', filename)
                self.assertEqual(Path(filename).read_bytes(), b'audio')
                self.assertEqual(factory.call_count, 2)
                factory.assert_called_with('火象', voice='zh-CN-XiaoxiaoNeural', rate='+30%')

    def test_default_rate_and_invalid_config(self):
        self.assertEqual(TTSProvider({'voice': 'zh-CN-XiaoxiaoNeural'}, True).rate, '+0%')
        for rate in (None, 30, '30%', '+30%\n', '+101%', '-51%'):
            with self.subTest(rate=rate), self.assertRaises(ValueError):
                TTSProvider({'rate': rate}, True)


class MacFallbackRateTests(unittest.IsolatedAsyncioTestCase):
    async def test_configured_fallback_rate_and_option_terminator(self):
        with tempfile.TemporaryDirectory() as tmp:
            tts = MagicMock(audio_file_type='mp3', text_to_speak=AsyncMock(side_effect=RuntimeError('offline')))
            with patch('core.danmaku.local_audio.sys.platform', 'darwin'), patch('core.danmaku.local_audio.Path.exists', return_value=True):
                player = MacAudioPlayer(tts, {'fallback_rate': 240}, MagicMock(), tmp)
            player._run = AsyncMock()
            await player.speak('-r 1 不作为选项执行')
            player._run.assert_awaited_once_with('/usr/bin/say', '-v', 'Tingting', '-r', '240', '--', '-r 1 不作为选项执行')
            self.assertEqual(list(player.output_dir.iterdir()), [])

    def test_invalid_fallback_rates(self):
        with tempfile.TemporaryDirectory() as tmp:
            for rate in ('240', 240.5, True, 0, 361):
                with self.subTest(rate=rate), patch('core.danmaku.local_audio.sys.platform', 'darwin'), patch('core.danmaku.local_audio.Path.exists', return_value=True), self.assertRaises(ValueError):
                    MacAudioPlayer(MagicMock(), {'fallback_rate': rate}, MagicMock(), tmp)


class CommerceFlowTests(unittest.IsolatedAsyncioTestCase):
    def setUp(self):
        self.monitor = ConversationMonitor()
        self.player = MagicMock(speak=AsyncMock(), close=AsyncMock(), last_backend='afplay')
        self.llm = MagicMock()
        self.llm.response.side_effect = lambda *args: iter(['收到，咱们继续！'])
        self.handler = DanmakuHandler(
            {'prompt': 'test', 'commerce': {'enabled': True, 'history_turns': 2}},
            self.llm, None, MagicMock(), MagicMock(), self.player, self.monitor,
        )

    async def add(self, text, username='甲'):
        await self.handler.add_danmaku({'content': text, 'username': username})
        return self.monitor.snapshot()['records'][-1]

    def test_question_categories(self):
        for text in ('多少钱', '怎么下单', '多大尺码', '包邮吗', '能退货吗', '什么材质', '1号和2号的区别'):
            self.assertTrue(self.handler._is_commerce_question(text), text)
        for text in ('火象加油', '晚上好', '哈哈', '点点关注'):
            self.assertFalse(self.handler._is_commerce_question(text), text)

    async def test_busy_buying_question_waits_but_chat_is_skipped(self):
        self.handler.is_speaking = True
        self.assertEqual((await self.add('你好'))['status'], 'skipped')
        self.assertEqual((await self.add('多少钱'))['status'], 'queued')
        self.assertEqual((await self.add('加油'))['reason'], '优先等待商品问题')
        self.assertEqual(self.handler.message_queue.qsize(), 1)
        self.assertEqual(self.handler.message_queue.get_nowait()['content'], '多少钱')

    async def test_buying_candidate_is_bounded_and_not_overwritten_by_idle_chat(self):
        await self.add('价格多少')
        await self.add('能退货吗')
        row = await self.add('晚上好')
        self.assertEqual(row['reason'], '优先等待商品问题')
        self.assertEqual(self.handler.message_queue.qsize(), 1)
        self.assertEqual(self.handler.message_queue.get_nowait()['content'], '能退货吗')
        self.assertEqual(self.monitor.snapshot()['records'][0]['status'], 'skipped')

    async def test_dedup_normalizes_punctuation_and_emojis(self):
        self.handler._recent_comments[self.handler._comment_key({'content': '加油！'})] = time.monotonic()
        self.assertEqual((await self.add(' 加油😀！', '乙'))['status'], 'skipped')
        self.handler._recent_comments[self.handler._comment_key({'username': '甲', 'content': '价格多少'})] = time.monotonic()
        self.assertEqual((await self.add('价格多少', '甲'))['status'], 'skipped')
        self.assertEqual((await self.add('价格多少', '乙'))['status'], 'queued')

    async def test_expired_cooldown_can_answer_again(self):
        key = self.handler._comment_key({'content': '加油'})
        self.handler._recent_comments[key] = time.monotonic() - 31
        self.assertEqual((await self.add('加油'))['status'], 'queued')

    async def test_dropped_question_does_not_poison_cooldown(self):
        await self.add('多少钱')
        await self.add('什么材质')
        self.assertFalse(self.handler._is_recent(self.handler._comment_key({'username': '甲', 'content': '多少钱'})))

    async def test_blank_emoji_never_replace_buying_candidate(self):
        await self.add('多少钱')
        for text in (' ', '😀'):
            self.assertEqual((await self.add(text))['status'], 'ignored')
        self.assertEqual(self.handler.message_queue.get_nowait()['content'], '多少钱')

    async def test_expired_wait_is_visible_and_never_generates(self):
        await self.add('多少钱')
        item = self.handler.message_queue.get_nowait()
        item['_queued_at'] -= 16
        self.handler.message_queue.put_nowait(item)
        task = asyncio.create_task(self.handler.start())
        try:
            for _ in range(40):
                if self.monitor.records[item['_monitor_id']]['status'] == 'skipped':
                    break
                await asyncio.sleep(.01)
            self.assertIn('等待过久', self.monitor.records[item['_monitor_id']]['reason'])
            self.llm.response.assert_not_called()
            self.assertFalse(self.handler._queued_priority)
        finally:
            await self.handler.stop()
            task.cancel()
            with self.assertRaises(asyncio.CancelledError):
                await task

    async def test_serial_playback_buying_question_is_next(self):
        entered, release = asyncio.Event(), asyncio.Event()
        async def speak(text, on_state):
            entered.set()
            await release.wait()
        self.player.speak.side_effect = speak
        await self.add('你好')
        task = asyncio.create_task(self.handler.start())
        try:
            await asyncio.wait_for(entered.wait(), 1)
            await self.add('多少钱')
            await self.add('加油')
            self.assertEqual(self.llm.response.call_count, 1)
            release.set()
            for _ in range(60):
                if self.monitor.total_played == 2:
                    break
                await asyncio.sleep(.01)
            self.assertEqual(self.monitor.total_played, 2)
            self.assertEqual(self.player.speak.await_count, 2)
            self.assertEqual(self.llm.response.call_args.args[1][-1]['content'], '甲说: 多少钱')
        finally:
            await self.handler.stop()
            task.cancel()
            with self.assertRaises(asyncio.CancelledError):
                await task

    async def test_history_is_bounded_and_system_prompt_retained(self):
        for i in range(20):
            await self.handler._process_danmaku({'username': f'观众{i}', 'content': f'问题{i}'})
        dialogue = self.llm.response.call_args.args[1]
        self.assertEqual(dialogue[0], {'role': 'system', 'content': 'test'})
        self.assertLessEqual(len(dialogue), 6)
        self.assertLessEqual(len(self.handler.dialogue.dialogue), 7)

    async def test_stop_cancels_waiting_question(self):
        self.handler.is_speaking = True
        await self.add('多少钱')
        await self.handler.stop()
        self.assertEqual(self.monitor.snapshot()['records'][0]['status'], 'cancelled')
        self.assertTrue(self.handler.message_queue.empty())
        self.assertFalse(self.handler._queued_priority)


class LiveProfileTests(unittest.TestCase):
    def test_commerce_defaults(self):
        config = yaml.safe_load((ROOT / 'configs/danmaku_config.yaml').read_text())
        self.assertEqual(config['TTS']['EdgeTTS']['rate'], '+30%')
        self.assertEqual(config['local_audio']['fallback_rate'], 240)
        self.assertTrue(config['commerce']['enabled'])
        self.assertIn('不硬转商品', config['prompt'])
        self.assertIn('等待主播确认', config['prompt'])
        self.assertIn('不自行补全为商品问题', config['prompt'])
        self.assertIn('未接入订单查询能力', config['prompt'])
        self.assertIn('speechProfile', (ROOT / 'core/danmaku/dashboard.html').read_text())


if __name__ == '__main__':
    unittest.main()
