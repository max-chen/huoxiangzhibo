#!/bin/bash
# 火象直播助手 · Mac 版一键部署脚本（Amani 于 2026-10-17 生成）
# 作用：检查 key -> 建虚拟环境 -> 装依赖 -> 验证 key 与免费模型 -> 后台启动桥接(8888)与主程序(8003)
# 全部输出同步写入 .local/deploy.log，跑完把结果告诉 Amani 即可，由 Amani 回读日志核对。
cd "$(dirname "$0")" || exit 1
mkdir -p .local
LOG=".local/deploy.log"
exec > >(tee -a "$LOG") 2>&1
echo "===== deploy $(date '+%F %T') ====="

fail() { echo "DEPLOY_FAIL: $1"; echo "===== deploy end (failed) ====="; exit 1; }

# 1) OpenRouter key 检查（只查存在，不打印内容）
if [ -s .local/openrouter_api_key ]; then
  echo "KEY_OK"
else
  fail "缺少 .local/openrouter_api_key，请先把 OpenRouter key 放进该文件（一行，只放 key 本身）"
fi
KEY="$(tr -d '[:space:]' < .local/openrouter_api_key)"

# 2) 虚拟环境与依赖
if [ ! -x .venv/bin/python ]; then
  echo "--- create venv ---"
  uv venv --python 3.11 .venv || fail "uv venv 失败"
fi
echo "--- install requirements ---"
uv pip install --python .venv/bin/python -r requirements.txt || fail "依赖安装失败"
echo "DEPS_OK"

# 3) 验证 key（不花 token）
echo "--- auth/key ---"
curl -s --max-time 20 https://openrouter.ai/api/v1/auth/key -H "Authorization: Bearer $KEY" | head -c 500
echo

# 4) 验证所选免费模型能回复（免费模型，不产生费用）
echo "--- model smoke test ---"
curl -s --max-time 90 https://openrouter.ai/api/v1/chat/completions \
  -H "Authorization: Bearer $KEY" -H 'Content-Type: application/json' \
  -d '{"model":"nvidia/nemotron-3-super-120b-a12b:free","messages":[{"role":"user","content":"用一句中文回复:火象就位"}],"max_tokens":512}' \
  > .local/model_smoke.json || fail "模型请求网络失败"
.venv/bin/python - <<'PYEOF'
import json, sys
try:
    d = json.load(open('.local/model_smoke.json'))
    msg = d['choices'][0]['message']
    content = (msg.get('content') or '').strip()
    print('MODEL_REPLY:', content[:120] if content else '(content 为空)')
    if not content:
        sys.exit(1)
except SystemExit:
    raise
except Exception as e:
    print('MODEL_CHECK_ERROR:', e)
    try:
        print(open('.local/model_smoke.json').read()[:500])
    except Exception:
        pass
    sys.exit(1)
PYEOF
[ $? -eq 0 ] || fail "模型未返回有效回复（看上面原始返回）"
echo "MODEL_OK"

# libopus 状态（仅影响 ESP32 硬件 Opus 音频；缺失不阻断 Mac 本地模式，代码已做可插拔降级）
if [ -f /opt/homebrew/lib/libopus.dylib ] || [ -f /usr/local/lib/libopus.dylib ]; then
  echo "OPUS_OK（ESP32 硬件 Opus 音频可用）"
else
  echo "OPUS_MISSING（未装 libopus：当前仅 Mac 本地模式；日后接 ESP32 硬件音频时 brew install opus 即可自动启用，无需再改代码）"
fi

# 5) 启动浏览器桥接（8888），已在运行则跳过
if curl -s --max-time 3 http://127.0.0.1:8888/health >/dev/null 2>&1; then
  echo "BRIDGE_ALREADY_RUNNING"
else
  echo "--- start bridge ---"
  nohup ./run_live.sh > .local/bridge.log 2>&1 &
  for i in $(seq 1 15); do
    sleep 2
    if curl -s --max-time 3 http://127.0.0.1:8888/health >/dev/null 2>&1; then break; fi
  done
fi
curl -s --max-time 3 http://127.0.0.1:8888/health >/dev/null 2>&1 && echo "BRIDGE_OK" || { tail -20 .local/bridge.log; fail "桥接未起来，看 .local/bridge.log"; }

# 6) 启动主程序（8003），已在运行则跳过
CODE="$(curl -s -o /dev/null -w '%{http_code}' --max-time 3 http://127.0.0.1:8003/ 2>/dev/null)"
if [ "$CODE" = "200" ]; then
  echo "BOT_ALREADY_RUNNING"
else
  echo "--- start bot ---"
  nohup ./run_bot.sh > .local/bot.log 2>&1 &
  BOT_PID=$!
  for i in $(seq 1 30); do
    sleep 2
    if ! kill -0 $BOT_PID 2>/dev/null; then echo "bot 进程已提前退出，停止等待"; break; fi
    CODE="$(curl -s -o /dev/null -w '%{http_code}' --max-time 3 http://127.0.0.1:8003/ 2>/dev/null)"
    if [ "$CODE" = "200" ]; then break; fi
  done
fi
[ "$CODE" = "200" ] && echo "BOT_OK" || { tail -40 .local/bot.log; fail "主程序未起来，看 .local/bot.log"; }

echo "===== deploy end (ok) ====="
