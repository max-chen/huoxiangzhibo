#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
if [ ! -x .venv/bin/python ]; then
  echo "缺少虚拟环境，请先执行: uv venv --python 3.11 .venv"
  echo "然后执行: uv pip install --python .venv/bin/python -r requirements.txt"
  exit 1
fi
# macOS 上让音频编码库能够找到 Homebrew 安装的 libopus。
if [ "$(uname -s)" = "Darwin" ]; then
  export DYLD_LIBRARY_PATH="/opt/homebrew/lib:/usr/local/lib${DYLD_LIBRARY_PATH:+:$DYLD_LIBRARY_PATH}"
fi
exec .venv/bin/python run_bot.py
