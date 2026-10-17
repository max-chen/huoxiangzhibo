"""Loopback-only bridge for opt-in, browser-visible Douyin comments.

Speaks the existing DouyinProxyCollector JSON protocol. No mock source, scraping
of private APIs, credentials for Douyin, or persistent comment storage.
"""
import argparse
import asyncio
from collections import OrderedDict
import hmac
import json
from pathlib import Path
import re
import secrets
import time
from urllib.parse import urlparse

from aiohttp import web, WSMsgType

ROOT = Path(__file__).resolve().parents[2]
ROOM_URL = re.compile(r"https://live\.douyin\.com/(\d+)/?(?:[?#].*)?$")


def room_id(value):
    value = str(value or "").strip()
    if re.fullmatch(r"\d+", value):
        return value
    match = ROOM_URL.fullmatch(value)
    if match:
        return match.group(1)
    raise ValueError("请使用 https://live.douyin.com/数字 或网页版直播间号（分享短链请先打开）")


def load_token(path):
    path.parent.mkdir(parents=True, exist_ok=True)
    if not path.exists():
        try:
            with path.open('x') as file:
                path.chmod(0o600)
                file.write(secrets.token_urlsafe(32))
        except FileExistsError:
            pass
    path.chmod(0o600)
    token = path.read_text().strip()
    if len(token) < 32:
        raise ValueError("桥接令牌无效，请删除 .local/live_bridge_token 后重启")
    return token


class BrowserBridge:
    def __init__(self, token, room=None):
        self.token = token
        self.room = room
        self.clients = set()
        self.seen = OrderedDict()
        self.accepted = 0
        self.forwarded = 0
        self.last_message = None
        self.last_source = 0
        self.visible = False

    def status(self):
        return {
            'source': 'browser_visible_comments', 'room_id': self.room,
            'source_connected': self.last_source > 0 and time.monotonic() - self.last_source < 40,
            'page_visible': self.visible, 'bot_clients': len(self.clients),
            'accepted_comments': self.accepted, 'forwarded_comments': self.forwarded,
            'last_message_at': self.last_message,
        }

    @web.middleware
    async def guard(self, request, handler):
        # Defend against unrelated web pages and DNS rebinding to loopback.
        if request.host.split(':')[0] not in ('127.0.0.1', 'localhost'):
            raise web.HTTPForbidden(text='只允许本机访问')
        origin = request.headers.get('Origin')
        if origin and not (
            origin.startswith('chrome-extension://') or
            (urlparse(origin).hostname in ('127.0.0.1', 'localhost') and
             urlparse(origin).netloc == request.host)
        ):
            raise web.HTTPForbidden(text='不允许该网页访问本地桥接')
        if request.path in ('/ingest', '/source') and not hmac.compare_digest(
            request.headers.get('X-Xiaopi-Token', '').encode('utf-8'), self.token.encode('utf-8')
        ):
            raise web.HTTPUnauthorized(text='扩展配对令牌不正确')
        response = await handler(request)
        response.headers['Cache-Control'] = 'no-store'
        response.headers['X-Content-Type-Options'] = 'nosniff'
        return response

    async def source(self, request):
        try:
            body = await request.json()
            selected = room_id(body.get('room_url'))
        except (ValueError, AttributeError):
            raise web.HTTPBadRequest(text='直播间地址无效')
        if self.room and selected != self.room:
            raise web.HTTPConflict(text=f'桥接已锁定直播间 {self.room}，切换直播间请重启桥接')
        self.room = selected
        self.last_source = time.monotonic()
        self.visible = bool(body.get('visible', False))
        return web.json_response(self.status())

    async def ingest(self, request):
        try:
            body = await request.json()
            selected = room_id(body.get('room_url'))
            content, username, event_id = (body.get(key) for key in ('content', 'username', 'id'))
            if not all(isinstance(item, str) for item in (content, username, event_id)):
                raise ValueError()
            if not 0 < len(content.strip()) <= 2000 or len(username) > 200 or not 0 < len(event_id) <= 120:
                raise ValueError()
        except (ValueError, AttributeError):
            raise web.HTTPBadRequest(text='评论格式无效')
        if self.room and selected != self.room:
            raise web.HTTPConflict(text='直播间与桥接锁定的直播间不符')
        self.room = selected
        if event_id in self.seen:
            return web.json_response({'duplicate': True})
        self.seen[event_id] = None
        if len(self.seen) > 2000:
            self.seen.popitem(last=False)
        self.accepted += 1
        self.last_message = int(time.time())
        self.last_source = time.monotonic()
        payload = json.dumps({
            'Type': 1,
            'Data': json.dumps({
                'User': {'Nickname': username.strip() or '观众', 'Gender': 0},
                'Content': content.strip(), 'Owner': {},
                'RoomId': selected, 'Source': 'browser_visible_comments', 'Id': event_id,
            }, ensure_ascii=False),
        }, ensure_ascii=False)
        clients = tuple(self.clients)
        async def send(client):
            try:
                await asyncio.wait_for(client.send_str(payload), 2)
                return True
            except Exception:
                self.clients.discard(client)
                await client.close()
                return False
        results = await asyncio.gather(*(send(client) for client in clients))
        if any(results):
            self.forwarded += 1
        return web.json_response({'accepted': True, 'bot_clients': sum(results)})

    async def index(self, request):
        socket = web.WebSocketResponse(heartbeat=20, timeout=2, max_msg_size=4096)
        if socket.can_prepare(request).ok:
            await socket.prepare(request)
            self.clients.add(socket)
            try:
                async for msg in socket:
                    if msg.type == WSMsgType.ERROR:
                        break
            finally:
                self.clients.discard(socket)
            return socket
        html = '''<!doctype html><html lang="zh-CN"><meta charset="utf-8">
<title>火象 · 带货直播采集连接</title><style>
body{font:16px system-ui;max-width:850px;margin:60px auto;padding:0 24px;background:#f5f7fa;color:#182334}
section{background:white;padding:24px;border-radius:16px;margin:20px 0} code{overflow-wrap:anywhere}
pre{white-space:pre-wrap} .notice{color:#815d00} h1{font-size:28px}</style>
<h1>火象 · 带货直播评论采集</h1>
<p class="notice">桥接运行不代表已连接直播。尚未收到真实评论前，下方评论数应为 0。</p>
<section><h2>1. 安装本地 Chrome 扩展</h2>
<p>打开 chrome://extensions → 开启开发者模式 → 加载已解压的扩展，选择：</p><code>__DIR__</code>
<h2>2. 配对并选择直播间</h2><p>打开你的抖音直播间，点扩展图标，填写此本地令牌并启用采集：</p>
<code>__TOKEN__</code><p>令牌仅用于本地桥接，不是模型 API key；不要分享。</p>
<p>只能采集页面显示的新评论，启用前的历史评论不会推送。保持直播页可见；多标签切换到另一直播间前需重启桥接。</p></section>
<section><h2>连接状态</h2><pre id="status">加载中…</pre></section>
<section><h2>3. AI 回复</h2><p>在 configs/danmaku_config.yaml 填写模型 api_key 后运行 ./run_bot.sh。
弹幕数增长只表示评论已到桥接；AI 回复及语音播放还需模型服务和设备客户端。</p></section>
<script>async function refresh(){try{const x=await(await fetch('/health')).json();
const labels={room_id:'直播间',source_connected:'浏览器采集在线',page_visible:'页面可见',bot_clients:'带货助手/诊断客户端数',accepted_comments:'接收评论数',forwarded_comments:'转发到客户端的评论数',last_message_at:'最后评论时间'};
document.querySelector('#status').textContent=Object.entries(labels).map(([k,l])=>l+'：'+(x[k]===null?'尚无':String(x[k]))).join('\\n')}catch(e){document.querySelector('#status').textContent='桥接已离线'}}refresh();setInterval(refresh,2000)</script></html>'''
        html = html.replace('__DIR__', str(ROOT / 'browser_extension/xiaopi_douyin')).replace('__TOKEN__', self.token)
        return web.Response(text=html, content_type='text/html', headers={
            'Content-Security-Policy': "default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; connect-src 'self'; frame-ancestors 'none'",
        })

    async def close(self, app):
        await asyncio.gather(*(client.close() for client in tuple(self.clients)))

    def app(self):
        app = web.Application(middlewares=[self.guard], client_max_size=16 * 1024)
        app.router.add_get('/', self.index)
        app.router.add_get('/health', self.health)
        app.router.add_post('/source', self.source)
        app.router.add_post('/ingest', self.ingest)
        app.on_shutdown.append(self.close)
        return app

    async def health(self, request):
        return web.json_response(self.status())


def main():
    parser = argparse.ArgumentParser(description='Mac 浏览器评论 → 火象 WebSocket 桥接（仅本机）')
    parser.add_argument('--room', help='可选：锁定 https://live.douyin.com/数字 或直播间号')
    parser.add_argument('--port', type=int, default=8888)
    args = parser.parse_args()
    try:
        selected = room_id(args.room) if args.room else None
        token = load_token(ROOT / '.local/live_bridge_token')
    except ValueError as error:
        parser.error(str(error))
    print(f'浏览器评论桥接：http://127.0.0.1:{args.port}（安装/配对说明）', flush=True)
    print('尚未接入直播，等待扩展选择直播间并发送真实评论。', flush=True)
    web.run_app(BrowserBridge(token, selected).app(), host='127.0.0.1', port=args.port)


if __name__ == '__main__':
    main()
