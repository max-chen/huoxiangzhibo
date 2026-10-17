"""Lifecycle tests: fake providers/collectors, no network or paid API calls."""
import asyncio
import unittest
from unittest.mock import AsyncMock, MagicMock

from core.danmaku.service import DanmakuService


class DanmakuLifecycleTests(unittest.IsolatedAsyncioTestCase):
    def make_service(self):
        service = DanmakuService({})
        service.logger = MagicMock()
        service.initialize = AsyncMock()
        service.danmaku_handler = MagicMock(start=AsyncMock(), stop=AsyncMock())
        service.danmaku_collector = MagicMock(start=AsyncMock(), stop=AsyncMock())
        return service

    async def test_background_tasks_are_retained_and_stopped(self):
        service = self.make_service()
        async def waiting():
            await asyncio.Future()
        service._start_websocket_server = waiting
        service._start_http_server = waiting
        service._periodic_cleanup = waiting
        task = asyncio.create_task(service.start())
        await asyncio.sleep(0)
        self.assertEqual(len(service._tasks), 5)
        await service.stop()
        await asyncio.gather(task, return_exceptions=True)
        self.assertFalse(service._tasks)
        service.danmaku_handler.stop.assert_awaited_once()

    async def test_background_failure_is_propagated(self):
        service = self.make_service()
        async def fail():
            raise RuntimeError("test port bind failure")
        async def waiting():
            await asyncio.Future()
        service._start_websocket_server = fail
        service._start_http_server = waiting
        service._periodic_cleanup = waiting
        with self.assertRaisesRegex(RuntimeError, "test port bind failure"):
            await service.start()
        await service.stop()
        self.assertFalse(service._tasks)


if __name__ == "__main__":
    unittest.main()
