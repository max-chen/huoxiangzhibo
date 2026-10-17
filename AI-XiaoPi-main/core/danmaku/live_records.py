"""Allowlisted live records and local, bounded SQLite retention.

Never store raw payloads, cookies or API credentials. IDs remain strings.
Nicknames are display labels, not a reliable identity key.
"""
import hashlib
import json
import os
from pathlib import Path
import sqlite3
import time
import uuid

MAX_CONTENT_CHARS = 65536

KINDS = {'danmaku', 'enter', 'gift', 'like', 'follow', 'share', 'member'}


def text(value, limit=200):
    return str(value or '')[:limit] if isinstance(value, (str, int)) and not isinstance(value, bool) else ''


def number(value):
    if isinstance(value, bool):
        return None
    if isinstance(value, int) or (isinstance(value, str) and len(value) <= 13
                                  and value.isascii() and value.isdigit()):
        result = int(value)
        return result if 0 <= result <= 10**12 else None
    return None


def normalize(event):
    kind = event.get('type', 'danmaku')
    if not isinstance(kind, str) or kind not in KINDS:
        raise ValueError('unsupported live event type')
    raw = event.get('raw_data') if isinstance(event.get('raw_data'), dict) else {}
    user = event.get('user_info') if isinstance(event.get('user_info'), dict) else {}
    now = time.time()
    row = {
        'id': uuid.uuid4().hex, 'type': kind, 'received_at': now, 'updated_at': now,
        'source': text(event.get('source') or raw.get('Source') or 'unknown', 80),
        'session_id': text(event.get('session_id'), 120),
        'room_id': text(event.get('room_id') or raw.get('RoomId'), 40),
        'event_id': text(event.get('event_id') or raw.get('MsgId') or raw.get('Id'), 160),
        'user_id': text(event.get('user_id') or user.get('Id') or user.get('UserId'), 100),
        'username': text(event.get('username') or user.get('Nickname') or '观众'),
        'content': text(event.get('content'), MAX_CONTENT_CHARS),
        'content_truncated': isinstance(event.get('content'), str) and len(event['content']) > MAX_CONTENT_CHARS,
        'content_characters': len(event['content']) if isinstance(event.get('content'), str) else 0,
        'created_at': number(event.get('created_at')),
        'reply': '', 'status': 'received' if kind == 'danmaku' else 'recorded',
        'reason': '' if kind == 'danmaku' else '仅记录，不占用商品问答播报', 'backend': '',
    }
    if kind in ('enter', 'member'):
        row['member_action'] = number(event.get('member_action'))
        row['member_description'] = text(event.get('member_description'), 2000)
    if kind == 'enter':
        row['content'] = row['content'] or '进入直播间'
    elif kind == 'member':
        row['content'] = row['content'] or '成员变动（无法确认是否进场）'
    elif kind == 'gift':
        gift = event.get('gift') if isinstance(event.get('gift'), dict) else {}
        mode = gift.get('quantity_mode')
        row['gift'] = {
            'id': text(gift.get('id'), 100), 'name': text(gift.get('name') or '未知礼物'),
            'quantity': number(gift.get('quantity')),
            'quantity_mode': mode if mode in ('increment', 'cumulative') else 'unknown',
            'group_id': text(gift.get('group_id'), 120),
            'recipient_id': text(gift.get('recipient_id'), 100),
            'repeat_end': gift.get('repeat_end') if isinstance(gift.get('repeat_end'), bool) else None,
            # Keep a supplied unit price only when the source explicitly defines its basis.
            'unit_diamonds': number(gift.get('unit_diamonds')) if gift.get('value_basis') == 'unit' else None,
            'increment': None, 'count_status': '待核实',
        }
        row['content'] = '送出 ' + row['gift']['name']
    return row


def event_key(row):
    if not row['event_id']:
        return None
    return json.dumps([row['source'], row['room_id'], row['type'], row['event_id']], ensure_ascii=False)


def combo_key(row):
    g = row['gift']
    if not all((row['source'] != 'unknown', row['room_id'], row['user_id'], g['id'], g['group_id'])):
        return None
    return json.dumps([row['source'], row['room_id'], row['user_id'], g['recipient_id'],
                       g['id'], g['group_id']], ensure_ascii=False)


class LiveRecordStore:
    def __init__(self, path=None, max_records=10000, retention_days=7):
        self.path = Path(path) if path else None
        self.max_records = max(1, int(max_records))
        self.retention_days = max(1, int(retention_days))
        if self.path:
            self.path.parent.mkdir(parents=True, exist_ok=True)
            fd = os.open(self.path, os.O_CREAT | os.O_RDWR, 0o600)
            os.close(fd)
            self.path.chmod(0o600)
        self.db = sqlite3.connect(str(self.path) if self.path else ':memory:')
        self.db.execute('PRAGMA secure_delete=ON')
        self.db.execute('PRAGMA journal_size_limit=1048576')
        self.db.executescript('''
            CREATE TABLE IF NOT EXISTS events (
                id TEXT PRIMARY KEY, event_key TEXT UNIQUE, received REAL NOT NULL, record TEXT NOT NULL);
            CREATE INDEX IF NOT EXISTS received_idx ON events(received);
            CREATE TABLE IF NOT EXISTS combos (key TEXT PRIMARY KEY, high_water INTEGER, updated REAL);
        ''')
        self.prune()

    def prune(self):
        cutoff = time.time() - self.retention_days * 86400
        with self.db:
            self.db.execute('DELETE FROM events WHERE received < ?', (cutoff,))
            self.db.execute('DELETE FROM events WHERE id IN (SELECT id FROM events ORDER BY received DESC LIMIT -1 OFFSET ?)', (self.max_records,))
            self.db.execute('DELETE FROM combos WHERE updated < ?', (cutoff,))
            self.db.execute('DELETE FROM combos WHERE key IN (SELECT key FROM combos ORDER BY updated DESC LIMIT -1 OFFSET ?)', (self.max_records,))

    def add(self, row):
        key = event_key(row)
        with self.db:
            if key and self.db.execute('SELECT 1 FROM events WHERE event_key=?', (key,)).fetchone():
                return False
            if row['type'] == 'gift':
                g = row['gift']
                amount = g['quantity']
                combo = combo_key(row)
                if amount is not None and g['quantity_mode'] == 'increment' and row['event_id'] and row['room_id'] and row['source'] != 'unknown':
                    g['increment'], g['count_status'] = amount, '已确认新增'
                elif amount is not None and g['quantity_mode'] == 'cumulative' and combo:
                    old = self.db.execute('SELECT high_water FROM combos WHERE key=?', (combo,)).fetchone()
                    high = old[0] if old else 0
                    g['increment'] = max(0, amount - high)
                    g['count_status'] = '连击新增' if g['increment'] else '连击结束 / 重复进度'
                    self.db.execute('INSERT OR REPLACE INTO combos VALUES (?,?,?)',
                                    (combo, max(high, amount), row['received_at']))
                else:
                    g['count_status'] = '待核实（缺少数量、来源、直播间、连击标识或事件编号）'
            self.db.execute('INSERT INTO events VALUES (?,?,?,?)',
                            (row['id'], key, row['received_at'], json.dumps(row, ensure_ascii=False)))
        self.prune()
        return True

    def update(self, row):
        with self.db:
            self.db.execute('UPDATE events SET record=? WHERE id=?', (json.dumps(row, ensure_ascii=False), row['id']))

    def get(self, record_id):
        result = self.db.execute('SELECT record FROM events WHERE id=?', (record_id,)).fetchone()
        return json.loads(result[0]) if result else None

    def rows(self, limit=None):
        self.prune()
        amount = min(int(limit or self.max_records), self.max_records)
        return [json.loads(item[0]) for item in reversed(self.db.execute(
            'SELECT record FROM events ORDER BY received DESC LIMIT ?', (amount,)).fetchall())]

    def recover(self):
        # Old in-flight replies cannot be resumed safely after restart.
        for row in self.rows():
            if row['status'] not in {'recorded', 'completed', 'replied', 'skipped', 'ignored', 'error', 'cancelled'}:
                row.update(status='cancelled', reason='服务重启，未续播旧回复', updated_at=time.time())
                self.update(row)

    def summary(self):
        rows = self.rows()
        counts = {key: 0 for key in ('danmaku', 'enter', 'gift', 'gift_units', 'gift_unknown', 'member')}
        viewers = {}
        for row in rows:
            kind = row['type']
            if kind in counts:
                counts[kind] += 1
            if kind == 'gift':
                increment = row['gift']['increment']
                counts['gift_units'] += increment or 0
                counts['gift_unknown'] += increment is None
            # Never merge different anonymous viewers merely because their nickname matches.
            key = (row['source'], row['room_id'], row['user_id'] or row['id'])
            viewer = viewers.setdefault(key, {
                'id': hashlib.sha256(json.dumps(key).encode()).hexdigest(),
                'user_id': row['user_id'], 'username': row['username'], 'room_id': row['room_id'],
                'source': row['source'], 'first_seen': row['received_at'], 'last_seen': row['received_at'],
                'comments': 0, 'entries': 0, 'gift_units': 0, 'gift_unknown': 0,
            })
            viewer.update(username=row['username'], last_seen=row['received_at'])
            viewer['comments'] += kind == 'danmaku'
            viewer['entries'] += kind == 'enter'
            if kind == 'gift':
                viewer['gift_units'] += row['gift']['increment'] or 0
                viewer['gift_unknown'] += row['gift']['increment'] is None
        return {'event_counts': counts, 'viewers': sorted(viewers.values(), key=lambda v: v['last_seen'], reverse=True)[:300],
                'storage': {'persistent': self.path is not None, 'records': len(rows),
                            'max_records': self.max_records, 'retention_days': self.retention_days,
                            'identity_missing': sum(not r['user_id'] for r in rows),
                            'truncated_contents': sum(r.get('content_truncated', False) for r in rows),
                            'dedup_scope': 'retained_event_ids_and_combo_high_water',
                            'viewers_shown': min(len(viewers), 300), 'viewer_groups': len(viewers)}}

    def close(self):
        self.db.close()
