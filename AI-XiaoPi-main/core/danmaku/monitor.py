"""Bounded conversations, durable interaction records and a loopback-only dashboard."""
from collections import OrderedDict
from pathlib import Path
import time
from urllib.parse import urlparse
from core.danmaku.live_records import LiveRecordStore, normalize

from aiohttp import web

TERMINAL_STATES = {'completed', 'replied', 'skipped', 'ignored', 'error', 'cancelled', 'recorded'}


class ConversationMonitor:
    def __init__(self, max_records=300, storage_path=None, archive_limit=10000, retention_days=7):
        self.max_records = max(1, max_records)
        self.store = LiveRecordStore(storage_path, archive_limit, retention_days)
        self.store.recover()
        self.records = OrderedDict((row["id"], row) for row in self.store.rows(self.max_records))
        self.duplicates = 0
        self.started_at = time.time()
        self.total_received = 0
        self.total_replies = 0
        self.total_skipped = 0
        self.total_played = 0

    def add(self, danmaku):
        row = normalize(danmaku)
        if not self.store.add(row):
            self.duplicates += 1
            return None
        event_id = row['id']
        self.records[event_id] = row
        if row['type'] == 'danmaku':
            self.total_received += 1
        if len(self.records) > self.max_records:
            # Keep the active reply, even during a flood of skipped comments.
            removable = next((key for key, row in self.records.items()
                              if row['status'] in TERMINAL_STATES), None)
            self.records.pop(removable or next(iter(self.records)))
        return event_id

    def update(self, event_id, status, **changes):
        row = self.records.get(event_id) or self.store.get(event_id)
        if row is None or row['status'] in TERMINAL_STATES:
            return
        reply = changes.get('reply', row['reply'])
        if reply and not row['reply']:
            self.total_replies += 1
        if status == 'skipped':
            self.total_skipped += 1
        if status == 'completed':
            self.total_played += 1
        row.update({key: value for key, value in changes.items()
                    if key in ('reply', 'reason', 'backend')})
        row['status'] = status
        row['updated_at'] = time.time()
        self.store.update(row)

    def snapshot(self):
        return {
            'started_at': self.started_at,
            'limit': self.max_records,
            'counts': {'received': self.total_received, 'replies': self.total_replies,
                       'skipped': self.total_skipped, 'played': self.total_played},
            'records': [dict(row, **({'gift': dict(row['gift'])} if 'gift' in row else {})) for row in self.records.values()],
            'duplicates': self.duplicates,
            **self.store.summary(),
        }


@web.middleware
async def dashboard_guard(request, handler):
    # Leave existing hardware OTA endpoints untouched.
    if request.path in ('/', '/dashboard', '/dashboard/', '/api/conversations',
                        '/api/products', '/api/products/import', '/api/live-events/export'):
        peer = request.transport.get_extra_info('peername') if request.transport else None
        if not peer or peer[0] not in ('127.0.0.1', '::1'):
            raise web.HTTPForbidden(text='对话控制台仅允许本机访问')
        if request.host.split(':')[0] not in ('localhost', '127.0.0.1'):
            raise web.HTTPForbidden(text='对话控制台仅允许本机访问')
        origin = request.headers.get('Origin')
        if origin and (urlparse(origin).scheme not in ('http', 'https') or
                       urlparse(origin).netloc != request.host):
            raise web.HTTPForbidden(text='不允许跨站访问控制台')
        if request.headers.get('Sec-Fetch-Site') == 'cross-site':
            raise web.HTTPForbidden(text='不允许跨站访问控制台')
        response = await handler(request)
        response.headers.update({
            'Cache-Control': 'no-store', 'X-Content-Type-Options': 'nosniff',
            'Content-Security-Policy': "default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; connect-src 'self'; frame-ancestors 'none'; base-uri 'none'",
        })
        return response
    return await handler(request)


async def dashboard_page(request):
    return web.Response(text=Path(__file__).with_name('dashboard.html').read_text(),
                        content_type='text/html')
