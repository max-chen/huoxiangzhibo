#!/usr/bin/env python3
"""Synthetic protocol fixtures ONLY; not a live capture or real gift validation."""
import gzip
import pathlib
import struct
import sys
import zlib
out = pathlib.Path(sys.argv[1]); out.mkdir(parents=True, exist_ok=True)
def var(n):
    b = bytearray()
    while n >= 128:
        b.append((n & 127) | 128); n >>= 7
    b.append(n); return bytes(b)
def number(tag, n): return var(tag << 3) + var(n)
def field(tag, b):
    if isinstance(b, str): b = b.encode()
    return var((tag << 3) | 2) + var(len(b)) + b
common = number(2, 9007199254740993) + number(3, 123456) + number(4, 1791655200)
user = number(1, 18446744073709551615) + field(3, '测试观众🎁')
chat = field(1, common) + field(2, user) + field(3, '这个商品多少钱？')
member = field(1, common) + field(2, user) + number(10, 1)
gift = (field(1, common) + number(2, 99) + number(4, 1) + number(5, 3) +
        field(7, user) + field(8, number(1, 777)) + number(9, 0) + number(11, 555) +
        field(15, number(5, 99) + number(10, 1) + number(12, 10) + field(16, '合成礼物')))
def msg(method, payload, ident): return field(1, method) + field(2, payload) + number(3, ident)
response = (field(1, msg('WebcastChatMessage', chat, 11)) +
            field(1, msg('WebcastMemberMessage', member, 12)) +
            field(1, msg('WebcastGiftMessage', gift, 13)) +
            field(1, msg('UnknownMessage', b'', 14)) + field(5, b'ack\x00binary') + number(9, 1))
for name, data in [('response.pb', response), ('packet.pb', number(2, 987) + field(8, gzip.compress(response, mtime=0))),
                   ('valid.gz', gzip.compress(b'hello\x00world', mtime=0)), ('empty.gz', gzip.compress(b'', mtime=0)),
                   ('expansion.gz', gzip.compress(b'x' * (512 * 1024 + 1), mtime=0))]:
    (out / name).write_bytes(data)
# All optional gzip fields, including correct header CRC.
base = gzip.compress(b'optional header', mtime=0)
header = base[:3] + bytes([4 | 8 | 16 | 2]) + base[4:10] + b'\x03\x00abcname\x00comment\x00'
header += struct.pack('<H', zlib.crc32(header) & 65535)
(out / 'optional.gz').write_bytes(header + base[10:])
print('Generated 6 synthetic fixtures (no network).')
