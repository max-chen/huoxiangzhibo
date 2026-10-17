"""Small allowlisted Webcast event decoder, independent of signing/transport.

Schemas were inspected for the global User (nickname field 3), not a similarly
named nested User. Caller supplies the bounded protobuf wire codec.
"""


def decode_webcast_event(method, payload, parse, read, event_id=None, room_id=None):
    kinds = {'WebcastChatMessage': 'danmaku', 'WebcastMemberMessage': 'member',
             'WebcastGiftMessage': 'gift'}
    if method not in kinds:
        return None
    record = parse(payload)
    common = parse(read(record, 1))
    kind = kinds[method]
    user = parse(read(record, 7 if kind == 'gift' else 2))

    def scalar(fields, tag):
        if tag not in fields:
            return None
        wire, value = fields[tag][-1]
        if wire == 0:
            return value
        if wire == 2:
            value = value.decode('ascii')
            if value.isdigit() and len(value) <= 20:
                return int(value)
        raise ValueError('invalid event numeric field')

    def identity(fields):
        value = scalar(fields, 1)
        return str(value) if value else ''

    def string(fields, tag):
        return read(fields, tag).decode('utf-8')

    def flag(fields, tag):
        value = scalar(fields, tag)
        if value is None:
            return None
        if value not in (0, 1):
            raise ValueError('invalid event flag')
        return bool(value)

    event = {'type': kind, 'source': 'direct_webcast_research',
             'event_id': str(event_id or scalar(common, 2) or ''),
             'room_id': str(scalar(common, 3) or room_id or ''),
             'created_at': scalar(common, 4), 'user_id': identity(user),
             'username': string(user, 3) or '观众', 'content': ''}
    if kind == 'danmaku':
        event['content'] = string(record, 3)  # Full strict UTF-8, no decoder truncation.
    elif kind == 'member':
        action = scalar(record, 10)
        description = string(record, 11)
        event['member_action'] = action
        event['member_description'] = description
        # Preserve uncertain member changes; never equate every membership change to an entry.
        if action == 1 or any(word in description for word in ('进入直播间', '来了', 'entered')):
            event['type'] = 'enter'
            event['content'] = description or '进入直播间'
        else:
            event['content'] = description or '成员变动（无法确认是否进场）'
        if not event['user_id']:
            fallback = scalar(record, 12)
            event['user_id'] = str(fallback) if fallback else ''
    else:
        gift = parse(read(record, 15))
        repeat_count = scalar(record, 5)
        group_count = scalar(record, 4)
        is_combo = flag(gift, 10)
        group_id = scalar(record, 11)
        gift_id = scalar(record, 2) or scalar(gift, 5)
        mode = 'unknown'
        # Multi-unit bundle semantics are intentionally not invented.
        if repeat_count is not None and group_count in (None, 0, 1):
            if is_combo is True and group_id:
                mode = 'cumulative'
            elif is_combo is False:
                mode = 'increment'
        event['gift'] = {'id': str(gift_id or ''), 'name': string(gift, 16) or '未知礼物',
                         'quantity': repeat_count, 'quantity_mode': mode,
                         'group_id': str(group_id or ''), 'repeat_end': flag(record, 9),
                         'recipient_id': identity(parse(read(record, 8))),
                         'unit_diamonds': scalar(gift, 12), 'value_basis': 'unit',
                         'is_combo': is_combo, 'group_count': group_count,
                         'combo_count': scalar(record, 6)}
    return event
