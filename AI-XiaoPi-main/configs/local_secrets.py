"""Load provider secrets without putting them in shared YAML configuration."""

import os
from pathlib import Path


def resolve_api_key(config, project_dir):
    """Prefer an environment variable, then a local file, then legacy inline keys."""
    env_name = config.get("api_key_env")
    if env_name:
        value = os.environ.get(env_name, "").strip()
        if value:
            return value

    file_name = config.get("api_key_file")
    if file_name:
        path = Path(file_name).expanduser()
        if not path.is_absolute():
            path = Path(project_dir) / path
        try:
            value = path.read_text(encoding="utf-8").strip()
        except OSError:
            # Do not include the contents of the key or OS exception in logs.
            raise ValueError("无法读取本机 API 密钥文件，请检查 api_key_file 配置") from None
        if not value:
            raise ValueError("本机 API 密钥文件为空")
        return value

    return config.get("api_key")
