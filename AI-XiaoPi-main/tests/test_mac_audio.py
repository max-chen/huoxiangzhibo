"""Local audio tests: fake TTS/processes only; no sound or paid API calls."""
import asyncio
from pathlib import Path
import tempfile
import unittest
from unittest.mock import AsyncMock, MagicMock, patch

from core.danmaku.local_audio import MacAudioPlayer
from core.danmaku.handler import DanmakuHandler
from core.danmaku.service import DanmakuService


class FakeProcess:
    def __init__(self, blocking=False, exit_code=0):
        self.returncode = None
        self.exit_code = exit_code
        self.started = asyncio.Event()
        self.finished = asyncio.Event()
        self.blocking = blocking
        self.terminated = False

    async def communicate(self):
        self.started.set()
        if self.blocking:
            await self.finished.wait()
        else:
            self.returncode = self.exit_code
        return b'', b''

    def terminate(self):
        self.terminated = True
        self.returncode = -15
        self.finished.set()

    def kill(self):
        self.terminate()

    async def wait(self):
        await self.finished.wait()
        return self.returncode


class MacAudioTests(unittest.IsolatedAsyncioTestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.tts = MagicMock(audio_file_type='mp3')
        async def synthesize(text, filename):
            Path(filename).write_bytes(b'fake-audio')
        self.tts.text_to_speak = AsyncMock(side_effect=synthesize)
        self.logger = MagicMock()
        with patch('core.danmaku.local_audio.sys.platform', 'darwin'), patch('core.danmaku.local_audio.Path.exists', return_value=True):
            self.player = MacAudioPlayer(self.tts, {}, self.logger, self.temp.name)

    def assert_clean(self):
        self.assertEqual(list(self.player.output_dir.iterdir()), [])

    async def test_afplay_and_cleanup(self):
        with patch('asyncio.create_subprocess_exec', new=AsyncMock(return_value=FakeProcess())) as spawn:
            await self.player.speak('你好')
        self.assertEqual(spawn.call_args.args[0], '/usr/bin/afplay')
        self.assertEqual(self.player.last_backend, 'afplay')
        self.assert_clean()

    async def test_tts_failure_falls_back_to_say(self):
        self.tts.text_to_speak.side_effect = RuntimeError('offline')
        with patch('asyncio.create_subprocess_exec', new=AsyncMock(return_value=FakeProcess())) as spawn:
            await self.player.speak('你好; $(not-a-command)')
        self.assertEqual(spawn.call_args.args, ('/usr/bin/say', '-v', 'Tingting', '--', '你好; $(not-a-command)'))
        self.assertEqual(self.player.last_backend, 'say')
        self.assert_clean()

    async def test_callback_tracks_synthesis_and_playback(self):
        states = []
        with patch('asyncio.create_subprocess_exec', new=AsyncMock(return_value=FakeProcess())):
            await self.player.speak('你好', on_state=lambda *args: states.append(args))
        self.assertEqual(states, [('synthesizing', 'edge'), ('playing', 'afplay')])
        self.assert_clean()

    async def test_callback_tracks_fallback_playback(self):
        states = []
        self.tts.text_to_speak.side_effect = RuntimeError('offline')
        with patch('asyncio.create_subprocess_exec', new=AsyncMock(return_value=FakeProcess())):
            await self.player.speak('你好', on_state=lambda *args: states.append(args))
        self.assertEqual(states, [('synthesizing', 'edge'), ('playing', 'say')])
        self.assert_clean()

    async def test_failure_without_fallback(self):
        self.player.fallback_to_say = False
        self.tts.text_to_speak.side_effect = RuntimeError('offline')
        with patch('asyncio.create_subprocess_exec', new=AsyncMock()) as spawn:
            with self.assertRaises(RuntimeError):
                await self.player.speak('你好')
        spawn.assert_not_awaited()
        self.assert_clean()

    async def test_empty_text_does_not_synthesize(self):
        await self.player.speak('  ')
        self.tts.text_to_speak.assert_not_awaited()
        self.assert_clean()

    async def test_empty_audio_falls_back(self):
        self.tts.text_to_speak.side_effect = None
        with patch('asyncio.create_subprocess_exec', new=AsyncMock(return_value=FakeProcess())):
            await self.player.speak('你好')
        self.assertEqual(self.player.last_backend, 'say')
        self.assert_clean()

    async def test_cancel_terminates_process_and_cleans_file(self):
        process = FakeProcess(blocking=True)
        with patch('asyncio.create_subprocess_exec', new=AsyncMock(return_value=process)) as spawn:
            task = asyncio.create_task(self.player.speak('你好'))
            await asyncio.wait_for(process.started.wait(), 1)
            task.cancel()
            with self.assertRaises(asyncio.CancelledError):
                await task
        self.assertTrue(process.terminated)
        self.assertEqual(spawn.await_count, 1)
        self.assert_clean()

    async def test_close_during_playback_does_not_start_fallback(self):
        process = FakeProcess(blocking=True)
        with patch('asyncio.create_subprocess_exec', new=AsyncMock(return_value=process)) as spawn:
            task = asyncio.create_task(self.player.speak('你好'))
            await asyncio.wait_for(process.started.wait(), 1)
            await self.player.close()
            with self.assertRaises(RuntimeError):
                await task
        self.assertTrue(process.terminated)
        self.assertEqual(spawn.await_count, 1)
        self.assert_clean()

    async def test_speech_is_serial(self):
        first = FakeProcess(blocking=True)
        with patch('asyncio.create_subprocess_exec', new=AsyncMock(side_effect=[first, FakeProcess()])) as spawn:
            task1 = asyncio.create_task(self.player.speak('第一句'))
            await asyncio.wait_for(first.started.wait(), 1)
            task2 = asyncio.create_task(self.player.speak('第二句'))
            await asyncio.sleep(0)
            self.assertEqual(spawn.await_count, 1)
            first.returncode = 0
            first.finished.set()
            await asyncio.gather(task1, task2)
        self.assertEqual(spawn.await_count, 2)
        self.assert_clean()

    async def test_synthesis_timeout_falls_back_and_cleans(self):
        async def never(*args):
            await asyncio.Future()
        self.tts.text_to_speak.side_effect = never
        self.player.tts_timeout = 0.01
        with patch('asyncio.create_subprocess_exec', new=AsyncMock(return_value=FakeProcess())):
            await self.player.speak('你好')
        self.assertEqual(self.player.last_backend, 'say')
        self.assert_clean()


class LocalHandlerTests(unittest.IsolatedAsyncioTestCase):
    def make_handler(self, strategy='skip'):
        self.llm = MagicMock()
        self.llm.response.return_value = iter(['你好', '呀😀'])
        self.tts = MagicMock(spec=['close'])
        self.player = MagicMock(speak=AsyncMock(), close=AsyncMock())
        return DanmakuHandler({'prompt': 'test', 'danmaku': {'flow_control_strategy': strategy, 'max_queue_size': 2}}, self.llm, self.tts, MagicMock(), MagicMock(), self.player)

    async def test_local_reply_does_not_touch_hardware(self):
        handler = self.make_handler()
        await handler._process_danmaku({'username': '测试', 'content': '你好'})
        self.player.speak.assert_awaited_once_with('你好呀')
        self.llm.response.assert_called_once()

    async def test_blank_and_emoji_are_not_sent_to_llm(self):
        handler = self.make_handler()
        for text in (' ', '😀'):
            await handler._process_danmaku({'content': text})
        self.llm.response.assert_not_called()
        self.player.speak.assert_not_awaited()

    async def test_empty_response_is_not_played(self):
        handler = self.make_handler()
        self.llm.response.return_value = iter([])
        await handler._process_danmaku({'content': '你好'})
        self.player.speak.assert_not_awaited()

    async def test_skip_busy_and_keep_latest_when_idle(self):
        handler = self.make_handler()
        handler.is_speaking = True
        await handler.add_danmaku({'content': '跳过'})
        self.assertTrue(handler.message_queue.empty())
        handler.is_speaking = False
        for text in ('旧', '新'):
            await handler.add_danmaku({'content': text})
        self.assertEqual(handler.message_queue.qsize(), 1)
        self.assertEqual(handler.message_queue.get_nowait()['content'], '新')

    async def test_queue_limit_keeps_bounded_latest(self):
        handler = self.make_handler('queue_limit')
        for text in ('一', '二', '三'):
            await handler.add_danmaku({'content': text})
        self.assertEqual(handler.message_queue.qsize(), 2)
        self.assertEqual(handler.message_queue.get_nowait()['content'], '二')

    async def test_initialize_selects_local_or_hardware(self):
        for enabled in (True, False):
            service = DanmakuService({'local_audio': {'enabled': enabled}, 'danmaku': {'use_mock': True}})
            service.logger = MagicMock()
            tts = MagicMock(open_audio_channels=AsyncMock())
            player = MagicMock()
            with patch('core.danmaku.service.initialize_modules', return_value={'llm': MagicMock(), 'tts': tts}), patch('core.danmaku.service.MacAudioPlayer', return_value=player):
                await service.initialize()
            if enabled:
                self.assertIs(service.danmaku_handler.local_player, player)
                tts.open_audio_channels.assert_not_awaited()
            else:
                self.assertIsNone(service.danmaku_handler.local_player)
                tts.open_audio_channels.assert_awaited_once()


if __name__ == '__main__':
    unittest.main()
