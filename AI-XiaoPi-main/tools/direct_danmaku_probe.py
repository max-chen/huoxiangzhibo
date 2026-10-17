"""Receive-only diagnostic; never imports the live bot or browser bridge.

Uses an explicitly supplied, reviewed research signer in a restricted Node process.
The signer is NOT bundled, and this is NOT a production / ESP32 implementation.
Cookies and signatures are ephemeral. Optional private event storage retains
requested viewer identities; the public diagnostic summary never includes them.
"""
from __future__ import annotations

import argparse
import asyncio
from collections import Counter
from datetime import datetime
import hashlib
import json
from pathlib import Path
import re
import secrets
import shutil
import ssl
import subprocess
import time
import sys
from urllib.parse import urlencode
import zlib

import requests
from websockets.asyncio.client import connect
from websockets.exceptions import ConnectionClosed, InvalidStatus

# Allow running this standalone tool from any working directory.
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from core.live.douyin_events import decode_webcast_event
from core.danmaku.live_records import LiveRecordStore, normalize

MAX_WIRE = 2 * 1024 * 1024
MAX_EXPANDED = 8 * 1024 * 1024
UA = ('Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 '
      '(KHTML, like Gecko) Chrome/140.0.0.0 Safari/537.36')
SIGN_KEYS = ('live_id,aid,version_code,webcast_sdk_version,room_id,sub_room_id,'
             'sub_channel_id,did_rule,user_unique_id,device_platform,device_type,ac,identity').split(',')
SIGN_RUNNER = r'''
const fs=require('node:fs'),vm=require('node:vm');
const ctx=vm.createContext(Object.create(null));
vm.runInContext(fs.readFileSync(process.argv[1],'utf8'),ctx,{timeout:5000});
const value=vm.runInContext('get_sign('+JSON.stringify(process.argv[2])+')',ctx,{timeout:5000});
if(typeof value!=='string' || !value.length || value.length>1024) throw Error('invalid signature');
process.stdout.write(value);
'''


def varint(data: bytes, pos: int = 0):
    value = 0
    for i in range(10):
        if pos >= len(data):
            raise ValueError('truncated varint')
        byte = data[pos]
        pos += 1
        if i == 9 and byte > 1:
            raise ValueError('varint overflow')
        value |= (byte & 127) << (7 * i)
        if byte < 128:
            return value, pos
    raise ValueError('varint overflow')


def fields(data: bytes):
    """Parse bounded proto3 wire fields, skipping fixed32/fixed64 unknown fields."""
    if len(data) > MAX_EXPANDED:
        raise ValueError('protobuf size limit')
    result = {}
    pos = 0
    count = 0
    while pos < len(data):
        key, pos = varint(data, pos)
        number, wire = key >> 3, key & 7
        if not 0 < number < (1 << 29):
            raise ValueError('invalid field number')
        if wire == 0:
            value, pos = varint(data, pos)
        elif wire == 2:
            length, pos = varint(data, pos)
            end = pos + length
            if end > len(data):
                raise ValueError('truncated bytes')
            value, pos = data[pos:end], end
        elif wire in (1, 5):
            end = pos + (8 if wire == 1 else 4)
            if end > len(data):
                raise ValueError('truncated fixed field')
            value, pos = data[pos:end], end
        else:
            raise ValueError('unsupported wire type')
        result.setdefault(number, []).append((wire, value))
        count += 1
        if count > 100000:
            raise ValueError('field count limit')
    return result


def field(record, number, wire=2, default=b''):
    values = record.get(number)
    if not values:
        return default
    actual, value = values[-1]
    if actual != wire:
        raise ValueError('field wire mismatch')
    return value


def vi(value):
    if not 0 <= value < (1 << 64):
        raise ValueError('invalid uint64')
    result = bytearray()
    while value >= 128:
        result.append((value & 127) | 128)
        value >>= 7
    result.append(value)
    return bytes(result)


def blob(number, value):
    return vi((number << 3) | 2) + vi(len(value)) + value


def push_frame(kind: bytes, payload=b'', log_id=0):
    return (vi(2 << 3) + vi(log_id) if log_id else b'') + blob(7, kind) + blob(8, payload)


def expand(payload):
    if payload.startswith(b'\x1f\x8b'):
        decoder = zlib.decompressobj(16 + zlib.MAX_WBITS)
        data = decoder.decompress(payload, MAX_EXPANDED + 1)
        if len(data) > MAX_EXPANDED or decoder.unconsumed_tail:
            raise ValueError('decompression size limit')
        if not decoder.eof or decoder.unused_data:
            raise ValueError('truncated or concatenated gzip')
        return data
    if len(payload) > MAX_EXPANDED:
        raise ValueError('payload size limit')
    return payload


def sign(params, script):
    stub = hashlib.md5(','.join(f'{k}={params.get(k, "")}' for k in SIGN_KEYS).encode()).hexdigest()
    node = shutil.which('node')
    if not node:
        raise RuntimeError('Node not available')
    # No child processes, filesystem writes, workers or add-ons are permitted.
    # The supplied JS receives no host objects, environment, browser or network APIs.
    completed = subprocess.run(
        [node, '--permission', '--allow-fs-read=' + str(script), '-e', SIGN_RUNNER,
         str(script), stub], capture_output=True, timeout=15, check=False,
        env={'PATH': '/usr/bin:/bin'}, cwd=script.parent)
    if completed.returncode:
        raise RuntimeError('local signer failed')
    return completed.stdout.decode('ascii').strip()


def resolve(web_rid, report):
    session = requests.Session()
    session.trust_env = False  # No proxy, saved auth or .netrc session.
    session.headers['User-Agent'] = UA
    url = f'https://live.douyin.com/{web_rid}'
    with session.get(url, timeout=(10, 20), stream=True, allow_redirects=False) as response:
        report['http_status'] = response.status_code
        response.raise_for_status()
        if response.status_code != 200:
            raise RuntimeError('redirect or unexpected HTTP status')
        buf = bytearray()
        for chunk in response.iter_content(65536):
            buf.extend(chunk)
            if len(buf) > 4 * 1024 * 1024:
                raise ValueError('HTTP page size limit')
        text = buf.decode('utf-8')
    report['http_bytes'] = len(buf)
    report['visitor_cookie_present'] = any(c.name == 'ttwid' for c in session.cookies)
    # Match roomId paired with the requested web_rid, not recommendations.
    room_match = re.search(r'roomId\\?":\\?"(\d+)\\?",\\?"web_rid\\?":\\?"' + re.escape(web_rid) + r'\\?"', text)
    if room_match is None:
        raise RuntimeError('requested roomId mapping not found; no challenge bypass attempted')
    room_id = room_match.group(1)
    report['room_id'] = room_id
    state = re.search(r'roomStore\\?":\{\\?"roomInfo\\?":\{\\?"room\\?":\{\\?"id_str\\?":\\?"' + re.escape(room_id) + r'\\?",\\?"status\\?":(\d+)', text)
    report['room_page_status_field'] = int(state.group(1)) if state else None
    visitor = re.search(r'\\?"user_unique_id\\?":\\?"(\d+)', text)
    report['visitor_id_source'] = 'page' if visitor else 'ephemeral_random'
    visitor_id = visitor.group(1) if visitor else str(7300000000000000000 + secrets.randbelow(10**17))
    return session, room_id, visitor_id


async def receive(params, session, duration, report, event_store=None):
    url = 'wss://webcast100-ws-web-lq.douyin.com/webcast/im/push/v2/?' + urlencode(params)
    # ONLY freshly obtained anonymous cookies. No browser, bridge or project secrets.
    cookie = '; '.join(f'{c.name}={c.value}' for c in session.cookies if c.name == 'ttwid')
    ssl_context = ssl.create_default_context()
    counts = Counter()
    arrival_bins = Counter()
    error_counts = Counter()
    seen = set()
    total_unique_text_bytes = 0
    report.update(handshake_ok=False, binary_frames=0, ack_sent=0, heartbeat_sent=0,
                  chat_received=0, chat_unique=0, duplicate_chats=0, chat_without_id=0,
                  text_frames=0, decode_errors=0, samples=[], frame_types={},
                  disconnect=None, tls_verification=True, last_chat_at=None,
                  recent_samples=[], max_wire_bytes=0, max_expanded_bytes=0,
                  max_comment_characters=0)
    start = None
    try:
        async with connect(url, additional_headers={'Cookie': cookie},
                           user_agent_header=UA, origin='https://live.douyin.com',
                           ssl=ssl_context, open_timeout=15, close_timeout=3,
                           ping_interval=None, compression=None, max_size=MAX_WIRE,
                           max_queue=32) as ws:
            report['handshake_ok'] = True
            report['connected_at'] = datetime.now().astimezone().isoformat()
            start = time.monotonic()
            deadline = start + duration
            next_hb = start
            while time.monotonic() < deadline:
                now = time.monotonic()
                if now >= next_hb:
                    # Matches the inspected client: protobuf hb in WS ping, not chat.
                    await ws.ping(push_frame(b'hb'))
                    report['heartbeat_sent'] += 1
                    next_hb = now + 5
                try:
                    raw = await asyncio.wait_for(ws.recv(), timeout=min(next_hb - now, deadline - now))
                except asyncio.TimeoutError:
                    continue
                if isinstance(raw, str):
                    report['text_frames'] += 1
                    continue
                report['binary_frames'] += 1
                report['max_wire_bytes'] = max(report['max_wire_bytes'], len(raw))
                try:
                    outer = fields(raw)
                    frame_type = field(outer, 7).decode('utf-8')
                    report['frame_types'][frame_type] = report['frame_types'].get(frame_type, 0) + 1
                    payload = field(outer, 8)
                    if not payload:
                        continue
                    expanded = expand(payload)
                    report['max_expanded_bytes'] = max(report['max_expanded_bytes'], len(expanded))
                    response = fields(expanded)
                    if field(response, 9, wire=0, default=0):
                        await ws.send(push_frame(b'ack', field(response, 5),
                                                 field(outer, 2, wire=0, default=0)))
                        report['ack_sent'] += 1
                    for wire, payload in response.get(1, []):
                        try:
                            if wire != 2:
                                raise ValueError('invalid message wire')
                            message = fields(payload)
                            method = field(message, 1).decode('utf-8')
                            counts[method] += 1
                            if event_store is not None:
                                event = decode_webcast_event(method, field(message, 2), fields, field,
                                                             event_id=field(message, 3, wire=0, default=0),
                                                             room_id=params.get('room_id'))
                                if event is not None:
                                    event['session_id'] = report.get('connected_at', '')
                                    event_store.add(normalize(event))
                            if method != 'WebcastChatMessage':
                                continue
                            chat = fields(field(message, 2))
                            content_bytes = field(chat, 3)
                            content = content_bytes.decode('utf-8')  # strict, never truncated in parser
                            common = fields(field(chat, 1))
                            msg_id = field(message, 3, wire=0, default=0) or field(common, 2, wire=0, default=0)
                            report['chat_received'] += 1
                            if not msg_id:
                                report['chat_without_id'] += 1
                                continue
                            if msg_id in seen:
                                report['duplicate_chats'] += 1
                                continue
                            seen.add(msg_id)
                            total_unique_text_bytes += len(content_bytes)
                            elapsed = time.monotonic() - start
                            arrival_bins[str(int(elapsed // 15) * 15)] += 1
                            report['last_chat_at'] = datetime.now().astimezone().isoformat()
                            report['max_comment_characters'] = max(report['max_comment_characters'], len(content))
                            sample = {
                                'received_at': report['last_chat_at'],
                                'seconds_after_connect': round(elapsed, 3),
                                'created_epoch': field(common, 4, wire=0, default=0),
                                'content_preview': re.sub(r'\d{7,}', '[数字已隐去]', content[:120]),
                                'content_characters': len(content),
                                'preview_truncated': len(content) > 120}
                            if len(report['samples']) < 4:
                                report['samples'].append(sample)
                            report['recent_samples'].append(sample)
                            report['recent_samples'] = report['recent_samples'][-4:]
                        except (ValueError, UnicodeError) as err:
                            report['decode_errors'] += 1
                            error_counts[type(err).__name__ + ':' + str(err)] += 1
                    if len(seen) > 100000:
                        report['disconnect'] = {'reason': 'diagnostic_capacity_limit'}
                        break
                except (ValueError, UnicodeError, zlib.error) as err:
                    report['decode_errors'] += 1
                    error_counts[type(err).__name__ + ':' + str(err)] += 1
            else:
                report['disconnect'] = {'reason': 'planned_timeout'}
    except InvalidStatus as err:
        report['disconnect'] = {'reason': 'handshake_rejected', 'http_status': err.response.status_code}
    except ConnectionClosed as err:
        report['disconnect'] = {'reason': 'server_closed', 'code': err.rcvd.code if err.rcvd else None}
    except Exception as err:
        # Exception messages can contain signed URLs / headers; only expose class.
        report['disconnect'] = {'reason': 'network_error', 'exception_type': type(err).__name__}
    finally:
        report['elapsed_connected_seconds'] = round(time.monotonic() - start, 3) if start else 0
        report['chat_unique'] = len(seen)
        report['unique_chat_arrival_bins_15s'] = dict(arrival_bins)
        report['unique_text_bytes_decoded'] = total_unique_text_bytes
        report['method_counts'] = dict(counts)
        report['decode_error_types'] = dict(error_counts)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--web-rid', required=True)
    parser.add_argument('--sign-script', type=Path, required=True)
    parser.add_argument('--duration', type=int, default=120)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--events-db', type=Path, help='Opt-in private local DB containing viewer IDs/nicknames and events')
    args = parser.parse_args()
    if not args.web_rid.isdigit() or not 1 <= args.duration <= 600:
        parser.error('numeric room id and duration 1..600 required')
    script = args.sign_script.resolve(strict=True)
    result = {'started_at': datetime.now().astimezone().isoformat(), 'web_rid': args.web_rid,
              'mode': 'standalone_direct_https_wss', 'browser_dependency': False,
              'bridge_dependency': False, 'browser_cookies_used': False,
              'ai_or_tts_called': False, 'comments_posted': 0,
              'signer_sha256': hashlib.sha256(script.read_bytes()).hexdigest(),
              'requested_duration_seconds': args.duration, 'completeness_proven': False,
              'limitations': ['No authoritative full-comment baseline.',
                              'Not an ESP32 hardware test.',
                              'Research signer not cleared for commercial adoption.']}
    session = None
    event_store = LiveRecordStore(args.events_db) if args.events_db else None
    try:
        result['setup_stage'] = 'resolve_room'
        session, room_id, visitor_id = resolve(args.web_rid, result)
        params = dict(app_name='douyin_web', version_code='180800',
                      webcast_sdk_version='1.0.14-beta.0', update_version_code='1.0.14-beta.0',
                      compress='gzip', device_platform='web', cookie_enabled='true',
                      screen_width='1536', screen_height='864', browser_language='zh-CN',
                      browser_platform='Win32', browser_name='Mozilla', browser_version=UA[8:],
                      browser_online='true', tz_name='Asia/Shanghai', host='https://live.douyin.com',
                      aid='6383', live_id='1', did_rule='3', endpoint='live_pc', support_wrds='1',
                      user_unique_id=visitor_id, im_path='/webcast/im/fetch/', identity='audience',
                      need_persist_msg_count='15', insert_task_id='', live_reason='',
                      room_id=room_id, heartbeatDuration='0')
        # Initial connection: no copied stale cursor/internal_ext from another live session.
        result['setup_stage'] = 'local_signer'
        params['signature'] = sign(params, script)
        result['local_signature_generated'] = True
        print('Anonymous room resolved; local signature generated; beginning direct WSS test.', flush=True)
        result['setup_stage'] = 'direct_wss'
        asyncio.run(receive(params, session, args.duration, result, event_store))
    except Exception as err:
        result['setup_error_type'] = type(err).__name__
        result.setdefault('handshake_ok', False)
        result.setdefault('chat_unique', 0)
    finally:
        if session:
            session.close()
        if event_store:
            result['private_event_counts'] = event_store.summary()['event_counts']
            result['viewer_identity_storage'] = 'explicit_private_local_db'
            event_store.close()
        result['finished_at'] = datetime.now().astimezone().isoformat()
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.touch(mode=0o600, exist_ok=True)
        args.output.chmod(0o600)
        args.output.write_text(json.dumps(result, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
        print(json.dumps(result, ensure_ascii=False, indent=2))


if __name__ == '__main__':
    main()
