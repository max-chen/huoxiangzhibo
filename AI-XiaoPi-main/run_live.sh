#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
if [ ! -x .venv/bin/python ]; then
  echo "请先安装项目依赖（.venv/bin/python 不存在）" >&2
  exit 1
fi
exec .venv/bin/python -m core.live.browser_bridge "$@"
