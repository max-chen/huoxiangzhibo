"""
弹幕服务主模块
整合弹幕采集、消息处理和设备管理
"""

import asyncio
import websockets
from typing import Dict, Any
from urllib.parse import parse_qs, urlparse
from aiohttp import web

from configs.logger import setup_logging
from configs.settings import load_config
from core.utils.modules_initialize import initialize_modules
from core.live.douyin_collector import DouyinDanmakuCollector, MockDouyinDanmakuCollector
from core.live.douyin_proxy_collector import DouyinProxyCollector
from core.danmaku.handler import DanmakuHandler, DanmakuConnection
from core.danmaku.device_manager import DeviceManager
from core.danmaku.ota_handler import DanmakuOTAHandler
from core.danmaku.local_audio import MacAudioPlayer
from configs.config_loader import get_project_dir
from core.danmaku.monitor import ConversationMonitor, dashboard_guard, dashboard_page
from core.danmaku.products import ProductKnowledgeStore, MAX_FILE_BYTES
from core.danmaku.products_api import add_product_routes


TAG = __name__


class DanmakuService:
    """弹幕服务"""

    def __init__(self, config: Dict[str, Any]):
        """
        初始化弹幕服务

        Args:
            config: 配置字典
        """
        self.config = config
        self.logger = setup_logging()

        # 获取弹幕配置
        self.danmaku_config = config.get("danmaku", {})
        self.room_id = self.danmaku_config.get("room_id", "test_room")
        self.use_mock = self.danmaku_config.get("use_mock", True)  # 是否使用模拟数据
        self.use_proxy = self.danmaku_config.get("use_proxy", False)  # 是否使用 DouyinBarrageGrab 代理
        self.proxy_ws_url = self.danmaku_config.get("proxy_ws_url", "ws://127.0.0.1:8888")  # DouyinBarrageGrab 地址

        # WebSocket服务器配置
        self.ws_host = self.danmaku_config.get("ws_host", "0.0.0.0")
        self.ws_port = self.danmaku_config.get("ws_port", 8001)

        # HTTP服务器配置（用于OTA接口）
        self.http_host = self.danmaku_config.get("http_host", "0.0.0.0")
        self.http_port = self.danmaku_config.get("http_port", 8003)

        # 初始化组件
        self.device_manager = None
        self.danmaku_handler = None
        self.danmaku_collector = None
        self.llm = None
        self.tts = None
        self.ota_handler = None
        self.local_player = None
        recording = self.danmaku_config.get("recording", {})
        storage_path = (get_project_dir() + "/.local/live_records.sqlite3"
                        if recording.get("enabled", not self.use_mock) else None)
        self.monitor = ConversationMonitor(storage_path=storage_path,
                                           archive_limit=recording.get("max_records", 10000),
                                           retention_days=recording.get("retention_days", 7))
        self.observed_room_id = None
        self.product_store = ProductKnowledgeStore(get_project_dir() + "/.local/product_knowledge.json")

        # 服务器
        self.ws_server = None
        self.http_server = None
        self._tasks = []

    async def initialize(self):
        """初始化服务组件"""
        try:
            self.logger.info("初始化弹幕服务组件...")

            # 初始化LLM、TTS等模块
            modules = initialize_modules(
                self.logger,
                self.config,
                False,  # VAD
                False,  # ASR
                True,   # LLM
                True,   # TTS
                False,  # Memory
                False,  # Intent
            )

            self.llm = modules.get("llm")
            self.tts = modules.get("tts")

            if not self.llm:
                raise RuntimeError("LLM初始化失败")
            if not self.tts:
                raise RuntimeError("TTS初始化失败")

            # 初始化设备管理器
            self.device_manager = DeviceManager(logger=self.logger)

            local_config = self.config.get("local_audio", {})
            if local_config.get("enabled", False):
                self.local_player = MacAudioPlayer(
                    self.tts, local_config, self.logger, get_project_dir()
                )
                self.logger.info("已启用 Mac 默认音频输出（无需硬件设备）")

            # 初始化弹幕处理器
            self.danmaku_handler = DanmakuHandler(
                config=self.config,
                llm=self.llm,
                tts=self.tts,
                device_manager=self.device_manager,
                logger=self.logger,
                local_player=self.local_player,
                monitor=self.monitor,
                product_store=self.product_store
            )

            # Mac 直接播放完整回复，不启动面向硬件的 Opus/广播线程。
            if self.local_player is None:
                # 打开TTS音频通道（使用模拟连接）
                mock_connection = DanmakuConnection(self.device_manager, self.logger, self.config)
                mock_connection.set_tts(self.tts)  # 设置 TTS 实例

                # 调试：确认音频格式设置
                self.logger.debug(f"✅ DanmakuConnection 音频格式: {mock_connection.audio_format}")

                await self.tts.open_audio_channels(mock_connection)

            # 初始化弹幕采集器
            if self.use_mock:
                self.logger.debug("使用模拟弹幕采集器")
                self.danmaku_collector = MockDouyinDanmakuCollector(
                    room_id=self.room_id,
                    on_message_callback=self._on_danmaku_message,
                    logger=self.logger
                )
            elif self.use_proxy:
                self.logger.info("使用 DouyinBarrageGrab 代理采集器")
                self.logger.debug(f"代理地址: {self.proxy_ws_url}")
                self.danmaku_collector = DouyinProxyCollector(
                    on_message_callback=self._on_danmaku_message,
                    ws_url=self.proxy_ws_url,
                    logger=self.logger
                )
            else:
                self.logger.info("使用真实抖音弹幕采集器（需要自行实现协议）")
                self.danmaku_collector = DouyinDanmakuCollector(
                    room_id=self.room_id,
                    on_message_callback=self._on_danmaku_message,
                    logger=self.logger
                )

            # 初始化OTA处理器（用于ESP32硬件连接验证）
            self.ota_handler = DanmakuOTAHandler(config=self.config)

            self.logger.info("弹幕服务组件初始化完成")

        except Exception as e:
            import traceback
            self.logger.error(f"初始化弹幕服务失败: {e}")
            self.logger.error(f"详细错误信息:\n{traceback.format_exc()}")
            raise

    async def _on_danmaku_message(self, danmaku: dict):
        """
        弹幕消息回调

        Args:
            danmaku: 弹幕信息
        """
        # Browser bridge includes the actual room in each event; config may be empty.
        raw = danmaku.get("raw_data")
        observed_room = raw.get("RoomId") if isinstance(raw, dict) else None
        if observed_room is not None and str(observed_room).isdigit() and len(str(observed_room)) <= 30:
            self.observed_room_id = str(observed_room)
        event = dict(danmaku)
        if self.use_mock:
            event["source"] = "mock"
        event.setdefault("room_id", self.observed_room_id or self.room_id or "")
        record_id = self.monitor.add(event)
        if record_id is None:  # Transport replay; no second AI response.
            return
        if event.get("type", "danmaku") != "danmaku":
            return  # Entry/gift traffic must not flood the product-question speech queue.
        event["_monitor_id"] = record_id
        await self.danmaku_handler.add_danmaku(event)

    async def start(self):
        """启动弹幕服务"""
        try:
            self.logger.info("启动弹幕服务...")

            # 初始化组件
            await self.initialize()

            # 启动WebSocket服务器（用于设备连接）
            self._tasks.append(asyncio.create_task(self._start_websocket_server()))

            # 启动HTTP服务器（用于OTA接口）
            self._tasks.append(asyncio.create_task(self._start_http_server()))

            # 启动弹幕处理器
            self._tasks.append(asyncio.create_task(self.danmaku_handler.start()))

            # 启动弹幕采集器
            self._tasks.append(asyncio.create_task(self.danmaku_collector.start()))

            # 定期清理断开的设备
            self._tasks.append(asyncio.create_task(self._periodic_cleanup()))

            self.logger.info("弹幕服务启动成功")
            self.logger.info(f"WebSocket地址: ws://{self.ws_host}:{self.ws_port}/danmaku/")
            self.logger.info(f"HTTP OTA接口: http://{self.http_host}:{self.http_port}/xiaozhi/ota/")
            self.logger.debug(f"直播间ID: {self.room_id}")
            self.logger.debug(f"模拟模式: {self.use_mock}")
            self.logger.debug(f"代理模式: {self.use_proxy}")
            if self.use_proxy:
                self.logger.debug(f"DouyinBarrageGrab 地址: {self.proxy_ws_url}")

            # 保留后台任务引用，并将监听端口/采集任务的异常传给入口。
            await asyncio.gather(*self._tasks)

        except Exception as e:
            import traceback
            self.logger.error(f"启动弹幕服务失败: {e}")
            self.logger.error(f"详细错误信息:\n{traceback.format_exc()}")
            raise

    async def _start_websocket_server(self):
        """启动WebSocket服务器"""
        try:
            self.logger.debug(f"正在启动WebSocket服务器: {self.ws_host}:{self.ws_port}")

            # 创建WebSocket服务器（配置ping/pong心跳以保持连接）
            server = await websockets.serve(
                self._handle_device_connection,
                self.ws_host,
                self.ws_port,
                ping_interval=20,  # 每20秒发送ping
                ping_timeout=10,   # 等待pong响应10秒
                close_timeout=5    # 关闭连接时等待5秒
            )

            self.ws_server = server
            self.logger.info(f"✅ WebSocket服务器已启动: ws://{self.ws_host}:{self.ws_port}/danmaku/")

            # 保持服务器运行
            await asyncio.Future()

        except Exception as e:
            self.logger.error(f"❌ 启动WebSocket服务器失败: {e}", exc_info=True)
            raise

    async def _handle_device_connection(self, websocket):
        """
        处理设备WebSocket连接

        Args:
            websocket: WebSocket连接
        """
        device_id = None

        try:
            # 从请求头或URL参数获取device_id
            headers = dict(websocket.request.headers)
            device_id = headers.get("device-id")

            if not device_id:
                # 尝试从URL路径获取
                # websocket.request.path 包含完整路径，如 "/danmaku/?device-id=xxx"
                path = websocket.request.path
                parsed_url = urlparse(path)
                query_params = parse_qs(parsed_url.query)
                if "device-id" in query_params:
                    device_id = query_params["device-id"][0]

            if not device_id:
                self.logger.warning("设备连接缺少device-id")
                await websocket.send("缺少device-id参数")
                await websocket.close()
                return

            # 获取客户端IP
            client_ip = websocket.remote_address[0]

            # 添加到设备管理器
            await self.device_manager.add_device(device_id, websocket, client_ip)

            # 发送标准的 hello 响应消息（与硬件协议兼容）
            import json
            hello_response = {
                "type": "hello",
                "version": 1,
                "transport": "websocket",
                "session_id": device_id,  # 使用 device_id 作为 session_id
                "audio_params": {
                    "format": "opus",
                    "sample_rate": 16000,
                    "channels": 1,
                    "frame_duration": 60
                }
            }
            await websocket.send(json.dumps(hello_response, ensure_ascii=False))
            self.logger.info(f"✅ 已发送 hello 响应给设备: {device_id}")

            # 保持连接
            async for message in websocket:
                # 这里可以处理设备发来的消息（如果需要）
                self.logger.debug(f"收到设备消息: {device_id}: {message}")

        except websockets.exceptions.ConnectionClosed:
            self.logger.debug(f"设备断开连接: {device_id}")

        except Exception as e:
            self.logger.error(f"处理设备连接时出错: {e}")

        finally:
            # 移除设备
            if device_id:
                await self.device_manager.remove_device(device_id)

    async def _conversation_snapshot(self, request):
        data = self.monitor.snapshot()
        collector = self.danmaku_collector
        socket = getattr(collector, "websocket", None)
        connected = (socket is not None and getattr(socket, "close_code", None) is None
                     and bool(getattr(collector, "running", False)))
        data["runtime"] = {
            "room_id": self.observed_room_id or self.room_id or "待识别",
            "source": "mock" if self.use_mock else "live",
            "collector_connected": connected,
            "processing": bool(self.danmaku_handler and self.danmaku_handler.is_speaking),
            "local_audio": self.local_player is not None,
            "model": self.config.get("selected_module", {}).get("LLM", ""),
            "speech_rate": getattr(self.tts, "rate", "+0%"),
            "commerce_mode": bool(self.config.get("commerce", {}).get("enabled", False)),
            "products": self.product_store.snapshot(include_text=False),
            "event_capabilities": getattr(collector, "event_capabilities", ["danmaku"]),
            "collector_source": getattr(collector, "source_name", "unknown"),
        }
        return web.json_response(data)

    async def _export_live_events(self, request):
        return web.json_response({"scope": "retained_local_records", "completeness_proven": False,
                                  "records": self.monitor.store.rows(), **self.monitor.store.summary()},
                                 headers={"Content-Disposition": 'attachment; filename="chengge-live-events.json"'})

    async def _start_http_server(self):
        """启动HTTP服务器（用于OTA接口）"""
        try:
            self.logger.debug(f"正在启动HTTP服务器: {self.http_host}:{self.http_port}")

            # 创建HTTP应用
            app = web.Application(middlewares=[dashboard_guard], client_max_size=MAX_FILE_BYTES + 65536)
            app.router.add_get("/", dashboard_page)
            app.router.add_get("/dashboard", dashboard_page)
            app.router.add_get("/dashboard/", dashboard_page)
            app.router.add_get("/api/conversations", self._conversation_snapshot)
            app.router.add_get("/api/live-events/export", self._export_live_events)
            add_product_routes(app, self.product_store)

            # 添加OTA路由
            app.add_routes([
                web.get("/xiaozhi/ota/", self.ota_handler.handle_get),
                web.post("/xiaozhi/ota/", self.ota_handler.handle_post),
                web.options("/xiaozhi/ota/", self.ota_handler.handle_options),
            ])

            # 启动HTTP服务器
            runner = web.AppRunner(app)
            self.http_server = runner
            await runner.setup()
            site = web.TCPSite(runner, self.http_host, self.http_port)
            await site.start()

            self.logger.info(f"✅ HTTP服务器已启动: http://{self.http_host}:{self.http_port}/xiaozhi/ota/")

            self.logger.info(f"💬 实时弹幕与回复: http://127.0.0.1:{self.http_port}/")

            # 保持服务器运行
            await asyncio.Future()

        except Exception as e:
            self.logger.error(f"❌ 启动HTTP服务器失败: {e}", exc_info=True)
            raise

    async def _periodic_cleanup(self):
        """定期清理断开的设备"""
        while True:
            try:
                await asyncio.sleep(60)  # 每分钟清理一次
                await self.device_manager.cleanup_disconnected_devices()
            except Exception as e:
                self.logger.error(f"清理设备时出错: {e}")

    async def stop(self):
        """停止弹幕服务"""
        try:
            self.logger.info("停止弹幕服务...")

            # 停止弹幕采集器
            if self.danmaku_collector:
                await self.danmaku_collector.stop()

            # 停止并回收后台任务，避免丢失引用或留下监听端口。
            for task in self._tasks:
                task.cancel()
            await asyncio.gather(*self._tasks, return_exceptions=True)
            self._tasks.clear()
            if self.ws_server:
                self.ws_server.close()
                await self.ws_server.wait_closed()
                self.ws_server = None
            if self.http_server:
                await self.http_server.cleanup()
                self.http_server = None

            # 停止弹幕处理器
            if self.danmaku_handler:
                await self.danmaku_handler.stop()

            if self.local_player:
                await self.local_player.close()

            if self.llm and hasattr(self.llm, "client"):
                self.llm.client.close()

            self.logger.info("弹幕服务已停止")

        except Exception as e:
            self.logger.error(f"停止弹幕服务时出错: {e}")
