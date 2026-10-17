#!/bin/bash
# 火象直播项目首次推送 GitHub（Amani 于 2026-10-17 生成）
# 目标仓库: https://github.com/max-chen/huoxiangzhibo （私有、空仓库）
# 推送前双重安全检查: ① .local/.venv/key/token 不得出现在待提交名单; ② 暂存区全文不得包含本机 OpenRouter key（只比对、绝不打印）。
cd "$(dirname "$0")" || exit 1
mkdir -p AI-XiaoPi-main/.local
LOG="AI-XiaoPi-main/.local/push.log"
exec > >(tee -a "$LOG") 2>&1
echo "===== push $(date '+%F %T') ====="
fail() { echo "PUSH_FAIL: $1"; echo "===== push end (failed) ====="; exit 1; }

command -v git >/dev/null || fail "未找到 git 命令"

# git 身份未设置则 commit 会失败，先在这里拦下并说明
git config user.name >/dev/null || fail "git user.name 未设置：先运行 git config --global user.name \"你的名字\" 再重跑本脚本"
git config user.email >/dev/null || fail "git user.email 未设置：先运行 git config --global user.email \"你的邮箱\" 再重跑本脚本"

# 初始化与默认分支 main
[ -d .git ] || git init || fail "git init 失败"
git rev-parse -q --verify HEAD >/dev/null 2>&1 || git symbolic-ref HEAD refs/heads/main

# 远程
if git remote get-url origin >/dev/null 2>&1; then
  git remote set-url origin https://github.com/max-chen/huoxiangzhibo.git
else
  git remote add origin https://github.com/max-chen/huoxiangzhibo.git || fail "添加远程失败"
fi

git add -A || fail "git add 失败"

# 安全检查 1: 敏感路径不得入仓
if git ls-files | grep -E '(^|/)\.local/|(^|/)\.venv/|openrouter_api_key|live_bridge_token'; then
  fail "待提交名单中出现上面这些敏感文件，已中止（把对应路径补进 .gitignore 后重跑）"
fi

# 安全检查 2: 暂存区全文不得包含本机 key
KEY=""
if [ -s AI-XiaoPi-main/.local/openrouter_api_key ]; then
  KEY="$(tr -d '[:space:]' < AI-XiaoPi-main/.local/openrouter_api_key)"
fi
if [ -n "$KEY" ] && git grep --cached -q -F "$KEY" 2>/dev/null; then
  fail "暂存区中有文件包含你的 OpenRouter key，已中止推送"
fi
echo "SAFETY_OK"

# 大小检查: GitHub 单文件硬上限 100MB，超过 90MB 就先报出来
BIG="$(git ls-files -z | while IFS= read -r -d '' f; do
  if [ -f "$f" ]; then
    sz=$(stat -f%z "$f" 2>/dev/null || echo 0)
    if [ "$sz" -gt 90000000 ]; then echo "$f ($sz bytes)"; fi
  fi
done)"
if [ -n "$BIG" ]; then
  echo "以下文件超过 90MB:"
  echo "$BIG"
  fail "存在超大文件，已中止"
fi

echo "STAGED_FILES: $(git ls-files | wc -l | tr -d ' ')"

if git diff --cached --quiet; then
  echo "NOTHING_NEW: 没有新内容需要提交，直接尝试推送"
else
  git commit -m "火象直播助手首次提交：Mac 版（OpenRouter 免费模型·火象人设）+ ESP32 版源码" || fail "git commit 失败"
fi

git push -u origin main || fail "git push 失败（多半是 GitHub 登录凭据问题，看上面报错原文）"
echo "PUSH_OK"
echo "===== push end (ok) ====="
