#!/usr/bin/env python3
# 全项目品牌改名：成哥 -> 火象（Amani 于 2026-10-17 生成）
# 规则：只处理文本文件；跳过 .venv/.local/models 等目录、二进制、校验文件与既有备份；
# 每个被改文件先留一份 .bak-20261017-rename 备份；结果写入 AI-XiaoPi-main/.local/rename_report.txt
import os
import shutil
import datetime

ROOT = os.path.dirname(os.path.abspath(__file__))
OLD = "成哥"
NEW = "火象"
TEXT_EXTS = {".py", ".md", ".yaml", ".yml", ".txt", ".html", ".htm", ".js", ".ts",
             ".json", ".sh", ".c", ".cc", ".cpp", ".h", ".hpp", ".csv", ".toml",
             ".ini", ".cfg", ".xml", ".css", ".vue", ".defaults"}
SKIP_DIRS = {".venv", ".local", ".git", "node_modules", "models", "__pycache__", "dist", "build", "tmp"}
SKIP_FILES = {"MANIFEST.json", "SHA256SUMS"}
BAK_SUFFIX = ".bak-20261017-rename"
SELF = os.path.basename(__file__)

changed = []
skipped_decode = []
total = 0
for dirpath, dirnames, filenames in os.walk(ROOT):
    dirnames[:] = [d for d in dirnames if d not in SKIP_DIRS]
    for fn in filenames:
        if fn in SKIP_FILES or fn == SELF or ".bak-" in fn:
            continue
        if os.path.splitext(fn)[1].lower() not in TEXT_EXTS:
            continue
        p = os.path.join(dirpath, fn)
        try:
            with open(p, "r", encoding="utf-8") as f:
                content = f.read()
        except (UnicodeDecodeError, OSError):
            skipped_decode.append(os.path.relpath(p, ROOT))
            continue
        n = content.count(OLD)
        if n == 0:
            continue
        shutil.copy2(p, p + BAK_SUFFIX)
        with open(p, "w", encoding="utf-8") as f:
            f.write(content.replace(OLD, NEW))
        changed.append((os.path.relpath(p, ROOT), n))
        total += n

report = os.path.join(ROOT, "AI-XiaoPi-main", ".local", "rename_report.txt")
os.makedirs(os.path.dirname(report), exist_ok=True)
with open(report, "w", encoding="utf-8") as f:
    f.write("rename: " + OLD + " -> " + NEW + " @ " + datetime.datetime.now().strftime("%F %T") + "\n")
    for rel, n in changed:
        f.write("%4d  %s\n" % (n, rel))
    f.write("TOTAL files=%d replacements=%d\n" % (len(changed), total))
    if skipped_decode:
        f.write("SKIPPED (not utf-8 text):\n")
        for rel in skipped_decode:
            f.write("  " + rel + "\n")
for rel, n in changed:
    print("%4d  %s" % (n, rel))
print("TOTAL files=%d replacements=%d" % (len(changed), total))
print("report:", report)
