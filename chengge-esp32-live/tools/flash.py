#!/usr/bin/env python3
"""Explicit-port, board-specific flasher. Never erase-all; never auto-select a port."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile

BOARD = "esp32s3-n16r8"
RECORDS_SIZE = 0xCE0000
FILES = {"bootloader.bin": (0x0, 0x8000), "partition-table.bin": (0x8000, 0x1000),
         "chengge_esp32_live.bin": (0x20000, 0x300000), "records-blank.bin": (0x320000, RECORDS_SIZE)}

def verify(directory):
    m = json.loads((directory / "manifest.json").read_text(encoding="utf-8"))
    if (not isinstance(m, dict) or m.get("format_version") != 1 or m.get("board") != BOARD or m.get("target") != "esp32s3"
            or m.get("flash_size_bytes") != 16 * 1024 * 1024
            or m.get("psram_size_bytes") != 8 * 1024 * 1024 or m.get("psram_mode") != "octal"
            or m.get("development_only") is not True
            or any(m.get(flag) is not False for flag in
                   ("production_ready", "hardware_verified", "real_gift_verified", "audio_ready"))
            or type(m.get("native_signer")) is not bool
            or (m.get("native_signer") is True and
                (m.get("signature_profile") != "native-experimental-frontier-v1" or
                 m.get("signature_platform_acceptance_on_board_verified") is not False))):
        raise ValueError("固件类型不匹配；只允许此开发版 ESP32-S3 N16R8 包。")
    if not isinstance(m.get("files"), dict) or set(m["files"]) != set(FILES):
        raise ValueError("固件文件清单不匹配。")
    for name, (offset, limit) in FILES.items():
        item = m["files"][name]
        if not isinstance(item, dict):
            raise ValueError("固件清单条目不正确：" + name)
        path = directory / name
        if not path.is_file() or path.is_symlink():
            raise ValueError("固件文件不存在或是符号链接：" + name)
        size = path.stat().st_size
        if size <= 0 or size > limit or size != item.get("size_bytes") or item.get("offset") != hex(offset):
            raise ValueError("固件大小或地址不正确：" + name)
        if name == "partition-table.bin" and size != 3072:
            raise ValueError("分区表镜像大小不匹配。")
        if name == "records-blank.bin" and size != RECORDS_SIZE:
            raise ValueError("空白 SPIFFS 镜像大小不匹配。")
        if hashlib.sha256(path.read_bytes()).hexdigest() != item.get("sha256"):
            raise ValueError("SHA-256 校验失败：" + name)
    return m

def main(argv=None):
    adjacent = Path(__file__).resolve().parent
    default_dir = adjacent if (adjacent / "manifest.json").exists() else adjacent.parent / "dist" / BOARD
    parser = argparse.ArgumentParser(description="火象 ESP32 开发版烧录：必须确认型号和端口；不会擦除整片。")
    parser.add_argument("--firmware", type=Path, default=default_dir)
    parser.add_argument("--board", choices=[BOARD], required=True, help="仅支持S3、16MB Flash、8MB八线PSRAM；非通用ESP32")
    parser.add_argument("--port", required=True, help="明确指定设备，例如 /dev/cu.usbmodem123；不自动猜测")
    parser.add_argument("--mode", choices=["initial", "upgrade"], required=True)
    parser.add_argument("--confirm-initialize-records", action="store_true", help="首次烧录将覆盖记录分区")
    parser.add_argument("--confirm-existing-chengge-layout", action="store_true", help="升级仅用于已经烧过本项目的同分区设备")
    parser.add_argument("--baud", type=int, default=460800)
    parser.add_argument("--dry-run", action="store_true", help="仅校验包/打印计划；不访问串口")
    args = parser.parse_args(argv)
    if not re.fullmatch(r"(?:/dev/(?:cu|tty)[A-Za-z0-9._-]+|COM[1-9][0-9]*)", args.port):
        parser.error("端口格式不正确。")
    if "Bluetooth" in args.port or "debug-console" in args.port:
        parser.error("不能选择蓝牙或系统调试串口。")
    if args.baud < 9600 or args.baud > 2000000:
        parser.error("波特率范围应为9600至2000000。")
    if args.mode == "initial" and not args.confirm_initialize_records:
        parser.error("首次烧录会覆盖记录分区；备份后必须明确添加 --confirm-initialize-records。")
    if args.mode == "upgrade" and (not args.confirm_existing_chengge_layout or args.confirm_initialize_records):
        parser.error("升级必须确认现有火象分区，且不得指定初始化记录分区。")
    directory = args.firmware.resolve()
    verify(directory)
    names = list(FILES) if args.mode == "initial" else ["chengge_esp32_live.bin"]
    base = [sys.executable, "-m", "esptool", "--chip", "esp32s3", "--port", args.port, "--baud", str(args.baud)]
    write = base + ["--before", "default-reset", "--after", "hard-reset", "write-flash",
                    "--flash-mode", "dio", "--flash-size", "16MB", "--flash-freq", "80m"]
    for name in names:
        write += [hex(FILES[name][0]), str(directory / name)]
    print("警告：开发版；原生实验签名已接入，板上真实采集/礼物/扬声器未验收。", flush=True)
    print("SHA-256校验通过；目标：ESP32-S3 N16R8。型号参数并不代替实机PSRAM验证。", flush=True)
    print("首次烧录覆盖记录分区！保留NVS，但不同旧工程的NVS布局可能不兼容。" if args.mode == "initial"
          else "升级仅写应用；校验现有分区表后保留NVS和记录。", flush=True)
    print("计划：" + " ".join(write), flush=True)
    if args.dry_run:
        print("DRY RUN：未打开串口、未验证硬件、未烧录。")
        return 0
    # Chip and flash capacity are probed before any writes. PSRAM requires the
    # physical module markings plus firmware boot check; flash-id cannot prove it.
    result = subprocess.run(base + ["--before", "default-reset", "--after", "no-reset", "flash-id"],
                            text=True, capture_output=True, check=True, timeout=90)
    print(result.stdout, end="")
    if not re.search(r"Detected flash size:\s*16MB\b", result.stdout):
        raise ValueError("未检测到16MB Flash，停止烧录。")
    if args.mode == "upgrade":
        expected = (directory / "partition-table.bin").read_bytes()
        with tempfile.TemporaryDirectory(prefix="chengge-partition-check-") as tmp:
            existing = Path(tmp) / "partition.bin"
            subprocess.run(base + ["--before", "no-reset", "--after", "no-reset", "read-flash",
                                   "0x8000", str(len(expected)), str(existing)], check=True, timeout=90)
            if existing.read_bytes() != expected:
                raise ValueError("分区表不同，停止升级。不要擦除数据；先备份、确认原固件。")
    # No erase-all operation. esptool automatically verifies written image hashes.
    subprocess.run(write, check=True, timeout=900)
    print("写入命令成功。仍需检查串口启动日志/热点；不代表真实直播采集通过。")
    return 0

if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, ValueError, subprocess.SubprocessError) as exc:
        print("停止：" + str(exc), file=sys.stderr)
        sys.exit(1)
