"""Offline protocol checks only; fixtures never count as received real comments."""
import asyncio
import gzip
import importlib.util
from pathlib import Path
import unittest
from unittest.mock import patch

spec = importlib.util.spec_from_file_location('direct_probe', Path(__file__).resolve().parents[1] / 'tools/direct_danmaku_probe.py')
probe = importlib.util.module_from_spec(spec)
spec.loader.exec_module(probe)


class ProtocolTests(unittest.TestCase):
    def test_varint_uint64(self):
        for value in (0, 127, 128, 7695088866113440531, (1 << 64) - 1):
            self.assertEqual(probe.varint(probe.vi(value)), (value, len(probe.vi(value))))

    def test_varint_rejects_truncation_overflow(self):
        for data in (b'\x80', b'\xff' * 10, b'\xff' * 9 + b'\x02'):
            with self.assertRaises(ValueError):
                probe.varint(data)

    def test_field_rejects_bad_input(self):
        for data in (b'\x00', b'\x0a\x05hi', b'\x09x', b'\x0dx', b'\x0b'):
            with self.assertRaises(ValueError):
                probe.fields(data)

    def test_unknown_fields_and_repeated(self):
        data = probe.blob(3, b'one') + probe.blob(3, b'two')
        data += probe.vi(100 << 3 | 1) + b'12345678'
        data += probe.vi(101 << 3 | 5) + b'1234'
        record = probe.fields(data)
        self.assertEqual(probe.field(record, 3), b'two')
        self.assertEqual(len(record[3]), 2)
        with self.assertRaises(ValueError):
            probe.field(record, 100)

    def test_ack_has_exact_log_id_and_ext(self):
        record = probe.fields(probe.push_frame(b'ack', b'test-ext', 7695088866113440531))
        self.assertEqual(probe.field(record, 2, 0), 7695088866113440531)
        self.assertEqual(probe.field(record, 7), b'ack')
        self.assertEqual(probe.field(record, 8), b'test-ext')

    def test_chinese_emoji_not_truncated(self):
        # Synthetic offline fixture, not a live sample.
        content = '中文完整内容🎉' * 1000
        chat = probe.blob(3, content.encode())
        message = probe.blob(1, b'WebcastChatMessage') + probe.blob(2, chat)
        response = probe.blob(1, message)
        push = probe.push_frame(b'msg', gzip.compress(response))
        parsed_response = probe.fields(probe.expand(probe.field(probe.fields(push), 8)))
        parsed_message = probe.fields(parsed_response[1][0][1])
        parsed_chat = probe.fields(probe.field(parsed_message, 2))
        self.assertEqual(probe.field(parsed_chat, 3).decode(), content)

    def test_gzip_limit_and_damage(self):
        with patch.object(probe, 'MAX_EXPANDED', 100):
            self.assertEqual(probe.expand(gzip.compress(b'x' * 100)), b'x' * 100)
            with self.assertRaises(ValueError):
                probe.expand(gzip.compress(b'x' * 101))
        for data in (gzip.compress(b'hello')[:-1], gzip.compress(b'hi') + gzip.compress(b'again')):
            with self.assertRaises(ValueError):
                probe.expand(data)

    def test_room_mapping_parse(self):
        text = ('roomStore\\":{\\"roomInfo\\":{\\"room\\":{'
                '\\"id_str\\":\\"123\\",\\"status\\":2,'
                '\\"roomId\\":\\"123\\",\\"web_rid\\":\\"914173373284\\"}')
        class Response:
            status_code = 200
            def raise_for_status(self):
                pass
            def iter_content(self, _):
                return [text.encode()]
            def __enter__(self):
                return self
            def __exit__(self, *args):
                pass
        class Session:
            headers = {}
            cookies = []
            def get(self, *args, **kwargs):
                return Response()
        report = {}
        with patch.object(probe.requests, 'Session', Session):
            _, room_id, _ = probe.resolve('914173373284', report)
        self.assertEqual(room_id, '123')
        self.assertEqual(report['room_page_status_field'], 2)


class ReceiveTests(unittest.IsolatedAsyncioTestCase):
    async def test_receive_ack_dedup_and_continuation_after_bad_message(self):
        # Mocked transport: validates accounting only, not platform connectivity.
        common = probe.vi(2 << 3) + probe.vi(123)
        chat = probe.blob(1, common) + probe.blob(3, '离线测试🎉'.encode())
        message = probe.blob(1, b'WebcastChatMessage') + probe.blob(2, chat)
        malformed = probe.blob(1, b'WebcastChatMessage') + probe.blob(2, b'\x00')
        unknown = probe.blob(1, b'UnknownFutureMessage') + probe.blob(2, b'')
        response = (probe.blob(1, message) + probe.blob(1, malformed) +
                    probe.blob(1, unknown) + probe.blob(1, message) +
                    probe.blob(5, b'ack-ext') + probe.vi(9 << 3) + probe.vi(1))
        raw = probe.push_frame(b'msg', gzip.compress(response), 456)
        class WS:
            sent = []
            received = 0
            async def __aenter__(self):
                return self
            async def __aexit__(self, *args):
                pass
            async def ping(self, data):
                return None
            async def send(self, data):
                self.sent.append(data)
            async def recv(self):
                if self.received == 0:
                    self.received += 1
                    return raw
                await asyncio.sleep(5)
        class Session:
            cookies = []
        ws = WS()
        report = {}
        with patch.object(probe, 'connect', return_value=ws):
            await probe.receive({}, Session(), 0.02, report)
        self.assertTrue(report['handshake_ok'])
        self.assertEqual(report['chat_received'], 2)
        self.assertEqual(report['chat_unique'], 1)
        self.assertEqual(report['duplicate_chats'], 1)
        self.assertEqual(report['decode_errors'], 1)
        self.assertEqual(report['method_counts']['UnknownFutureMessage'], 1)
        self.assertEqual(report['ack_sent'], 1)
        ack = probe.fields(ws.sent[0])
        self.assertEqual(probe.field(ack, 2, 0), 456)
        self.assertEqual(probe.field(ack, 8), b'ack-ext')
        self.assertEqual(report['disconnect']['reason'], 'planned_timeout')


if __name__ == '__main__':
    unittest.main()
