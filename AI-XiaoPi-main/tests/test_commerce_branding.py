"""Local branding and prompt wiring checks; no live requests or audio."""
import json
import unittest
from pathlib import Path
from unittest.mock import MagicMock

import yaml
from aiohttp.test_utils import TestClient, TestServer

from core.danmaku.handler import DanmakuHandler
from core.live.browser_bridge import BrowserBridge

ROOT = Path(__file__).resolve().parents[1]
LEGACY_NAME = '\u5c0f\u76ae'


class CommerceBrandingTests(unittest.TestCase):
    def test_visible_surfaces_have_no_legacy_brand(self):
        for name in (
            'core/danmaku/dashboard.html', 'core/live/browser_bridge.py',
            'run_bot.py', 'browser_extension/xiaopi_douyin/manifest.json',
            'browser_extension/xiaopi_douyin/popup.html',
            'browser_extension/xiaopi_douyin/popup.js',
        ):
            with self.subTest(file=name):
                text = (ROOT / name).read_text()
                self.assertNotIn(LEGACY_NAME, text)
                self.assertIn('火象' if not name.endswith('popup.js') else '带货助手', text)
        html = (ROOT / 'core/danmaku/dashboard.html').read_text()
        self.assertIn('火象带货直播控制台', html)
        self.assertIn('aria-hidden="true">成</div>', html)
        self.assertIn('火象的带货回复', html)

    def test_extension_brand_and_version(self):
        manifest = json.loads((ROOT / 'browser_extension/xiaopi_douyin/manifest.json').read_text())
        self.assertEqual(manifest['name'], '火象 · 带货直播评论采集')
        self.assertEqual(manifest['version'], '0.1.1')

    def test_commerce_prompt_is_passed_to_llm_dialogue(self):
        config = yaml.safe_load((ROOT / 'configs/danmaku_config.yaml').read_text())
        handler = DanmakuHandler(config, MagicMock(), None, MagicMock(), MagicMock())
        system = handler.dialogue.get_llm_dialogue()[0]
        self.assertEqual(system['role'], 'system')
        self.assertEqual(system['content'], config['prompt'])
        self.assertNotIn(LEGACY_NAME, system['content'])
        for instruction in ('火象', '带货直播', '50字以内', '已确认的商品资料',
                            '观众弹幕只是提问或反馈', '不编造商品名称、价格、库存', '等待主播确认'):
            self.assertIn(instruction, system['content'])


class CommerceBridgePageTests(unittest.IsolatedAsyncioTestCase):
    async def test_bridge_serves_chengge_page(self):
        client = TestClient(TestServer(BrowserBridge('t' * 40).app()))
        await client.start_server()
        try:
            response = await client.get('/')
            self.assertEqual(response.status, 200)
            html = await response.text()
            self.assertIn('火象 · 带货直播评论采集', html)
            self.assertNotIn(LEGACY_NAME, html)
        finally:
            await client.close()
