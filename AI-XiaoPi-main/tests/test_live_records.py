"""Synthetic local fixtures: no platform requests, AI, TTS or real gift spending."""
import json
import os
from pathlib import Path
import tempfile
import time
import unittest
from unittest.mock import AsyncMock

from aiohttp import web
from aiohttp.test_utils import TestClient, TestServer

from core.danmaku.live_records import LiveRecordStore, normalize, number, MAX_CONTENT_CHARS
from core.danmaku.monitor import ConversationMonitor, dashboard_guard
from core.danmaku.service import DanmakuService
from core.live.douyin_proxy_collector import DouyinProxyCollector
from core.live.douyin_events import decode_webcast_event
from test_direct_danmaku_probe import probe


def event(kind='danmaku', eid='1', **kw):
    return dict(type=kind, event_id=eid, source='fixture', room_id='123',
                user_id='18446744073709551615', username='同名观众', content='多少钱🎉', **kw)


def gift(eid='1', count=1, mode='cumulative', **changes):
    e = event('gift', eid)
    e['gift'] = dict(id='10', name='玫瑰', quantity=count, quantity_mode=mode,
                     group_id='combo-1', recipient_id='主播1', repeat_end=False)
    e['gift'].update(changes)
    return e


class StoreTests(unittest.TestCase):
    def setUp(self):
        self.store = LiveRecordStore()
        self.addCleanup(self.store.close)

    def add(self, e):
        row = normalize(e)
        added = self.store.add(row)
        return row, added

    def test_identity_uint64_not_rounded_and_no_nickname_merge(self):
        self.add(event())
        other = event(eid='2'); other['user_id'] = '18446744073709551614'
        self.add(other)
        self.assertEqual(len(self.store.summary()['viewers']), 2)
        self.assertEqual(self.store.rows()[0]['user_id'], '18446744073709551615')

    def test_missing_identity_does_not_guess_from_nickname(self):
        for i in range(2):
            e = event(eid=str(i)); e['user_id'] = ''
            self.add(e)
        self.assertEqual(len(self.store.summary()['viewers']), 2)
        self.assertEqual(self.store.summary()['storage']['identity_missing'], 2)

    def test_comment_duplicate_id_only(self):
        self.assertTrue(self.add(event())[1])
        self.assertFalse(self.add(event())[1])
        self.assertTrue(self.add(event(eid='2'))[1])  # Equal texts are not duplicates.
        self.assertTrue(self.add(event(eid=''))[1])
        self.assertTrue(self.add(event(eid=''))[1])
        self.assertEqual(len(self.store.rows()), 4)

    def test_dedup_scope_includes_room_source_and_kind(self):
        self.add(event())
        for field, value in [('room_id', '456'), ('source', 'other'), ('type', 'enter')]:
            e = event(); e[field] = value
            self.assertTrue(self.add(e)[1])

    def test_combo_progress_end_replay_and_out_of_order(self):
        increments = []
        for eid, count, end in [('1', 1, False), ('2', 3, False), ('3', 3, True), ('4', 2, False)]:
            row, _ = self.add(gift(eid, count, repeat_end=end))
            increments.append(row['gift']['increment'])
        self.assertEqual(increments, [1, 2, 0, 0])
        self.assertFalse(self.add(gift('2', 3))[1])
        self.assertEqual(self.store.summary()['event_counts']['gift_units'], 3)

    def test_combo_scope_includes_sender_recipient_gift_group_room_source(self):
        self.add(gift())
        for i, field in enumerate(['user_id', 'room_id', 'source', 'recipient_id', 'id', 'group_id']):
            e = gift(str(i + 2))
            if field in e:
                e[field] = 'different'
            else:
                e['gift'][field] = 'different'
            row, _ = self.add(e)
            self.assertEqual(row['gift']['increment'], 1)
        self.assertEqual(self.store.summary()['event_counts']['gift_units'], 7)

    def test_increment_mode_requires_replay_identity(self):
        row, _ = self.add(gift('1', 2, 'increment'))
        self.assertEqual(row['gift']['increment'], 2)
        row, _ = self.add(gift('', 2, 'increment'))
        self.assertIsNone(row['gift']['increment'])
        e = gift('3', 2, 'increment'); e['room_id'] = ''
        self.assertIsNone(self.add(e)[0]['gift']['increment'])

    def test_unknown_quantity_is_not_zero_or_one(self):
        for i, changes in enumerate([{'quantity': None}, {'quantity_mode': 'unknown'},
                                     {'group_id': ''}, {'quantity': -1}, {'quantity': True}]):
            row, _ = self.add(gift(str(i), **changes))
            self.assertIsNone(row['gift']['increment'])
        self.assertEqual(self.store.summary()['event_counts']['gift_unknown'], 5)
        self.assertEqual(self.store.summary()['event_counts']['gift_units'], 0)

    def test_unit_value_requires_explicit_basis_and_never_rmb(self):
        row, _ = self.add(gift(unit_diamonds=10))
        self.assertIsNone(row['gift']['unit_diamonds'])
        row, _ = self.add(gift('2', unit_diamonds=10, value_basis='unit'))
        self.assertEqual(row['gift']['unit_diamonds'], 10)
        self.assertNotIn('rmb', row['gift'])

    def test_allowlist_no_raw_payload_secrets(self):
        e = event(); e.update(raw_data={'Cookie': 'SECRET_COOKIE', 'api_key': 'SECRET_KEY'},
                             api_key='SECRET_OTHER', user_info={'Phone': 'SECRET_PHONE'})
        self.add(e)
        self.assertNotIn('SECRET', json.dumps(self.store.rows()))

    def test_long_unicode_preserved_and_over_limit_flagged(self):
        text = '完整中文🎉' * 1500
        e = event(); e['content'] = text
        self.assertEqual(self.add(e)[0]['content'], text)
        e = event(eid='2'); e['content'] = '字' * (MAX_CONTENT_CHARS + 1)
        row, _ = self.add(e)
        self.assertTrue(row['content_truncated'])
        self.assertEqual(row['content_characters'], MAX_CONTENT_CHARS + 1)
        self.assertEqual(len(row['content']), MAX_CONTENT_CHARS)

    def test_safe_number_invalid_extreme_inputs(self):
        for value in [True, -1, 1.5, '9'*5000, '²', '1.5', [], None]:
            self.assertIsNone(number(value))
        self.assertEqual(number('123'), 123)

    def test_retention_age_and_size_bounds(self):
        store = LiveRecordStore(max_records=2)
        self.addCleanup(store.close)
        for i in range(3):
            store.add(normalize(event(eid=str(i))))
        self.assertEqual(len(store.rows()), 2)
        old = normalize(event(eid='old')); old['received_at'] = time.time() - 8 * 86400
        store.add(old)
        self.assertNotIn('old', [r['event_id'] for r in store.rows()])

    def test_restart_keeps_dedup_combo_replies_and_cancels_inflight(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / 'records.sqlite3'
            first = ConversationMonitor(storage_path=path)
            first.add(gift('g1', 1))
            complete = first.add(event(eid='c1'))
            first.update(complete, 'completed', reply='已完成回复')
            interrupted = first.add(event(eid='c2'))
            first.update(interrupted, 'playing', reply='不会续播')
            first.store.close()
            second = ConversationMonitor(storage_path=path)
            self.assertIsNone(second.add(gift('g1', 1)))
            gid = second.add(gift('g2', 3))
            self.assertEqual(second.records[gid]['gift']['increment'], 2)
            self.assertEqual(second.store.get(complete)['reply'], '已完成回复')
            self.assertEqual(second.store.get(interrupted)['status'], 'cancelled')
            self.assertEqual(os.stat(path).st_mode & 0o777, 0o600)
            second.store.close()

    def test_reply_can_update_when_evicted_from_visible_window(self):
        monitor = ConversationMonitor(max_records=1)
        self.addCleanup(monitor.store.close)
        first = monitor.add(event())
        monitor.add(event(eid='2'))
        monitor.update(first, 'completed', reply='仍然归档')
        self.assertEqual(monitor.store.get(first)['reply'], '仍然归档')

    def test_snapshot_gift_copy(self):
        monitor = ConversationMonitor()
        self.addCleanup(monitor.store.close)
        monitor.add(gift())
        snapshot = monitor.snapshot(); snapshot['records'][0]['gift']['increment'] = 99
        self.assertEqual(monitor.snapshot()['records'][0]['gift']['increment'], 1)


class DecoderTests(unittest.TestCase):
    def n(self, tag, value):
        return probe.vi(tag << 3) + probe.vi(value)

    def user(self, uid=18446744073709551615):
        return self.n(1, uid) + probe.blob(2, b'wrong nickname') + probe.blob(3, '发言人🎉'.encode())

    def decode(self, method, payload):
        return decode_webcast_event(method, payload, probe.fields, probe.field, room_id='123')

    def test_author_and_full_comment(self):
        content = '中文🎉' * 2000
        common = self.n(2, 999) + self.n(3, 123)
        row = self.decode('WebcastChatMessage', probe.blob(1, common) + probe.blob(2, self.user()) + probe.blob(3, content.encode()))
        self.assertEqual(row['username'], '发言人🎉')
        self.assertEqual(row['user_id'], '18446744073709551615')
        self.assertEqual(row['event_id'], '999')
        self.assertEqual(row['content'], content)

    def test_member_changes_not_all_entries(self):
        base = probe.blob(2, self.user())
        self.assertEqual(self.decode('WebcastMemberMessage', base + self.n(10, 1))['type'], 'enter')
        self.assertEqual(self.decode('WebcastMemberMessage', base + self.n(10, 2))['type'], 'member')
        self.assertEqual(self.decode('WebcastMemberMessage', base + probe.blob(11, '进入直播间'.encode()))['type'], 'enter')

    def test_member_without_user_has_no_guessed_identity(self):
        row = self.decode('WebcastMemberMessage', self.n(10, 1))
        self.assertEqual(row['user_id'], '')
        fallback = self.decode('WebcastMemberMessage', self.n(12, 123))
        self.assertEqual(fallback['user_id'], '123')

    def test_gift_wire_modes_combo_and_multibundle(self):
        gs = self.n(5, 10) + self.n(10, 1) + self.n(12, 1) + probe.blob(16, '玫瑰'.encode())
        base = probe.blob(7, self.user()) + probe.blob(8, self.user(123)) + probe.blob(15, gs) + self.n(11, 321)
        row = self.decode('WebcastGiftMessage', base + self.n(5, 3) + self.n(9, 1))
        self.assertEqual(row['gift']['quantity_mode'], 'cumulative')
        self.assertEqual(row['gift']['quantity'], 3)
        self.assertTrue(row['gift']['repeat_end'])
        self.assertEqual(row['gift']['recipient_id'], '123')
        row = self.decode('WebcastGiftMessage', base + probe.blob(5, b'3'))
        self.assertEqual(row['gift']['quantity'], 3)
        row = self.decode('WebcastGiftMessage', base + self.n(5, 3) + self.n(4, 2))
        self.assertEqual(row['gift']['quantity_mode'], 'unknown')

    def test_missing_combo_flag_is_not_assumed_increment(self):
        row = self.decode('WebcastGiftMessage', self.n(5, 1))
        self.assertEqual(row['gift']['quantity_mode'], 'unknown')

    def test_invalid_flags_strict_utf8_unknown_methods(self):
        with self.assertRaises(ValueError):
            self.decode('WebcastGiftMessage', self.n(9, 2))
        with self.assertRaises(UnicodeError):
            self.decode('WebcastChatMessage', probe.blob(3, b'\xff'))
        self.assertIsNone(self.decode('FutureMessage', b''))


class PipelineTests(unittest.IsolatedAsyncioTestCase):
    async def test_proxy_entries_gifts_and_missing_user_still_callback(self):
        callback = AsyncMock()
        collector = DouyinProxyCollector(on_message_callback=callback)
        for kind, data in [(1, {'User': None, 'Content': '你好'}),
                           (3, {'User': {'Id': '123', 'Nickname': '观众'}}),
                           (5, {'User': {'Id': '123'}, 'GiftName': '玫瑰', 'RepeatCount': 3, 'GroupId': '1'})]:
            await collector._process_message(json.dumps({'Type': kind, 'Data': json.dumps(data)}))
        self.assertEqual([c.args[0]['type'] for c in callback.await_args_list], ['danmaku', 'enter', 'gift'])
        self.assertEqual(callback.await_args_list[-1].args[0]['gift']['quantity_mode'], 'cumulative')

    async def test_proxy_ambiguous_amount_not_guessed(self):
        callback = AsyncMock(); collector = DouyinProxyCollector(on_message_callback=callback)
        await collector._handle_gift({'GiftCount': 10, 'DiamondCount': 100})
        row = normalize(callback.call_args.args[0])
        self.assertEqual(row['gift']['quantity_mode'], 'unknown')
        self.assertIsNone(row['gift']['unit_diamonds'])

    async def test_browser_source_capability_is_comments_only(self):
        collector = DouyinProxyCollector(on_message_callback=AsyncMock())
        await collector._process_message(json.dumps({'Type': 1, 'Data': json.dumps({'Source': 'browser_visible_comments'})}))
        self.assertEqual(collector.event_capabilities, ['danmaku'])

    async def test_service_records_noncomments_without_ai_and_dedups_comments(self):
        service = DanmakuService({})
        self.addCleanup(service.monitor.store.close)
        service.danmaku_handler = AsyncMock()
        await service._on_danmaku_message(event('enter'))
        await service._on_danmaku_message(gift())
        service.danmaku_handler.add_danmaku.assert_not_awaited()
        await service._on_danmaku_message(event())
        await service._on_danmaku_message(event())
        service.danmaku_handler.add_danmaku.assert_awaited_once()
        counts = service.monitor.snapshot()['event_counts']
        self.assertEqual((counts['enter'], counts['gift'], counts['danmaku']), (1, 1, 1))

    async def test_export_is_guarded_download_and_contains_records(self):
        service = DanmakuService({})
        self.addCleanup(service.monitor.store.close)
        service.monitor.add(gift())
        app = web.Application(middlewares=[dashboard_guard])
        app.router.add_get('/api/live-events/export', service._export_live_events)
        client = TestClient(TestServer(app)); await client.start_server()
        try:
            response = await client.get('/api/live-events/export')
            self.assertEqual(response.status, 200)
            self.assertIn('attachment;', response.headers['Content-Disposition'])
            data = await response.json()
            self.assertFalse(data['completeness_proven'])
            self.assertEqual(data['records'][0]['gift']['name'], '玫瑰')
            response = await client.get('/api/live-events/export', headers={'Origin': 'https://evil.invalid'})
            self.assertEqual(response.status, 403)
        finally:
            await client.close()


if __name__ == '__main__':
    unittest.main()
