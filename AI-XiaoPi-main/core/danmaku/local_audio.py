"""Serial local speech playback using the macOS system audio output."""

import asyncio
import os
import sys
import tempfile
from pathlib import Path


class MacAudioPlayer:
    def __init__(self, tts, config, logger, project_dir):
        if sys.platform != "darwin" or not Path("/usr/bin/afplay").exists():
            raise RuntimeError("Mac 本地播放仅支持 macOS；其他平台请关闭 local_audio.enabled")
        self.tts = tts
        self.logger = logger
        self.tts_timeout = float(config.get("tts_timeout", 20))
        self.playback_timeout = float(config.get("playback_timeout", 120))
        self.fallback_to_say = config.get("fallback_to_say", True)
        self.fallback_voice = config.get("fallback_voice", "Tingting")
        self.fallback_rate = config.get("fallback_rate")
        if self.fallback_rate is not None and (
            type(self.fallback_rate) is not int or not 120 <= self.fallback_rate <= 360
        ):
            raise ValueError("local_audio.fallback_rate 必须是 120 到 360 的整数")
        self.output_dir = Path(project_dir) / "tmp" / "mac_audio"
        self.output_dir.mkdir(parents=True, exist_ok=True)
        self._lock = asyncio.Lock()
        self._process = None
        self._closed = False
        self.last_backend = None

    async def _terminate(self, process):
        if process.returncode is None:
            try:
                process.terminate()
            except ProcessLookupError:
                pass
            try:
                await asyncio.wait_for(process.wait(), timeout=3)
            except asyncio.TimeoutError:
                try:
                    process.kill()
                except ProcessLookupError:
                    pass
                await process.wait()

    async def _run(self, *args):
        if self._closed:
            raise RuntimeError("Mac 播放器已关闭")
        process = await asyncio.create_subprocess_exec(
            *args, stdout=asyncio.subprocess.DEVNULL, stderr=asyncio.subprocess.PIPE
        )
        self._process = process
        try:
            await asyncio.wait_for(process.communicate(), timeout=self.playback_timeout)
            if process.returncode != 0:
                raise RuntimeError(f"Mac 播放器退出码 {process.returncode}")
        finally:
            await self._terminate(process)
            if self._process is process:
                self._process = None

    async def speak(self, text, on_state=None):
        """Return only after playback finishes; cancellation also stops the sound."""
        if not text.strip():
            return
        async with self._lock:
            if self._closed:
                raise RuntimeError("Mac 播放器已关闭")
            fd, name = tempfile.mkstemp(
                prefix="reply-", suffix=f".{self.tts.audio_file_type}", dir=self.output_dir
            )
            os.close(fd)
            path = Path(name)
            try:
                try:
                    if on_state:
                        on_state("synthesizing", "edge")
                    await asyncio.wait_for(
                        self.tts.text_to_speak(text, str(path)), timeout=self.tts_timeout
                    )
                    if path.stat().st_size == 0:
                        raise RuntimeError("语音合成返回空文件")
                    if on_state:
                        on_state("playing", "afplay")
                    self.logger.info("🔊 Mac 开始播放 AI 回复")
                    await self._run("/usr/bin/afplay", str(path))
                    self.last_backend = "afplay"
                except Exception as error:
                    if self._closed or not self.fallback_to_say:
                        raise
                    self.logger.warning(
                        f"在线语音/播放失败（{type(error).__name__}），改用 Mac 本地中文语音"
                    )
                    if on_state:
                        on_state("playing", "say")
                    # Arguments are passed directly, never interpreted by a shell.
                    args = ["/usr/bin/say", "-v", self.fallback_voice]
                    if self.fallback_rate is not None:
                        args.extend(["-r", str(self.fallback_rate)])
                    await self._run(*args, "--", text)
                    self.last_backend = "say"
                self.logger.info(f"✅ Mac 语音播放完成（{self.last_backend}）")
            finally:
                path.unlink(missing_ok=True)

    async def close(self):
        self._closed = True
        if self._process:
            await self._terminate(self._process)
