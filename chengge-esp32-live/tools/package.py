#!/usr/bin/env python3
"""Package this standalone development project, never copy the old Mac project."""
import datetime
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import zipfile

ROOT = Path(__file__).resolve().parent.parent
BUILD = ROOT / "build"
DIST = ROOT / "dist"
BOARD = "esp32s3-n16r8"
OUT = DIST / BOARD
images = {"bootloader.bin": ("bootloader/bootloader.bin", 0x0),
          "partition-table.bin": ("partition_table/partition-table.bin", 0x8000),
          "chengge_esp32_live.bin": ("chengge_esp32_live.bin", 0x20000),
          "records-blank.bin": ("records.bin", 0x320000)}
# Check inputs before modifying output; packaging never calls a live API/serial port.
required = ["README.md", "THIRD_PARTY.md", "docs/烧录说明.md", "docs/测试与验收.md", "docs/实机测试.md", "docs/屏幕说明.md", "docs/音频说明.md", "docs/按键说明.md", "docs/Wi-Fi配置说明.md", "docs/采集链路核查.md", "docs/原生签名说明.md"]
for name in required:
    if not (ROOT / name).is_file():
        raise ValueError("Missing package document: " + name)
for source, _ in images.values():
    if not (BUILD / source).is_file():
        raise ValueError("Missing build image: " + source)
project = json.loads((BUILD / "project_description.json").read_text())
if project["target"] != "esp32s3":
    raise ValueError("Build target mismatch")
from check_inflater_link import verify_elf
verify_elf(BUILD / "chengge_esp32_live.elf")
idf_commit = subprocess.check_output(["git", "-C", project["idf_path"], "rev-parse", "HEAD"], text=True).strip()
OUT.mkdir(parents=True, exist_ok=True)
manifest = {"format_version": 1, "project": "火象 ESP32 直播助手", "board": BOARD,
            "target": "esp32s3", "flash_size_bytes": 16 * 1024 * 1024,
            "psram_size_bytes": 8 * 1024 * 1024, "psram_mode": "octal",
            "built_at": datetime.datetime.now(datetime.timezone(datetime.timedelta(hours=8))).isoformat(),
            "idf_revision": project["git_revision"], "idf_commit": idf_commit,
            "development_only": True, "production_ready": False, "native_signer": True,
            "signature_profile": "native-experimental-frontier-v1",
            "signature_reference_stub_vectors": 1024, "signature_reference_canonical_vectors": 64,
            "signature_platform_acceptance_on_board_verified": False,
            "hardware_verified": False, "real_gift_verified": False, "audio_ready": False,
            "display_profile": "xingzhi-1.54-st7789" if "#define CONFIG_CHENGGE_DISPLAY_XINGZHI_154 1" in (BUILD / "config/sdkconfig.h").read_text().splitlines() else "disabled",
            "display_visual_verified": False, "tts_implemented": True,
            "local_tts_implemented": True, "local_tts_default": True,
            "audio_transport_implemented": True, "audio_audible_verified": False, "files": {}}
for name, (source, offset) in images.items():
    path = BUILD / source
    shutil.copyfile(path, OUT / name)
    manifest["files"][name] = {"offset": hex(offset), "size_bytes": path.stat().st_size,
                               "sha256": hashlib.sha256(path.read_bytes()).hexdigest()}
# Refuse corrupt or mismatched images before producing a deliverable ZIP.
import flash
(OUT / "manifest.json").write_text(json.dumps(manifest, ensure_ascii=False, indent=2) + "\n")
flash.verify(OUT)
shutil.copyfile(ROOT / "tools/flash.py", OUT / "flash.py")
shutil.copyfile(ROOT / "docs/烧录说明.md", OUT / "README-FLASH.md")
shutil.copyfile(ROOT / "docs/实机测试.md", OUT / "HARDWARE-CHECK.md")
shutil.copyfile(ROOT / "docs/屏幕说明.md", OUT / "SCREEN-GUIDE.md")
shutil.copyfile(ROOT / "docs/音频说明.md", OUT / "AUDIO-GUIDE.md")
shutil.copyfile(ROOT / "docs/按键说明.md", OUT / "BUTTONS-GUIDE.md")
shutil.copyfile(ROOT / "docs/Wi-Fi配置说明.md", OUT / "WIFI-GUIDE.md")
shutil.copyfile(ROOT / "docs/采集链路核查.md", OUT / "COLLECTION-STATUS.md")
shutil.copyfile(ROOT / "docs/原生签名说明.md", OUT / "NATIVE-SIGNATURE.md")
shutil.copyfile(ROOT / "THIRD_PARTY.md", OUT / "THIRD_PARTY.md")
shutil.copytree(ROOT / "docs/licenses", OUT / "licenses", dirs_exist_ok=True)
shutil.copyfile(ROOT / "third_party/miniz/LICENSE", OUT / "licenses/MINIZ-MIT.txt")
shutil.copyfile(ROOT / "third_party/esp_tts/LICENSE", OUT / "licenses/ESP-TTS-LICENSE.txt")
shutil.copyfile(ROOT / "third_party/esp_tts/manifest.json", OUT / "ESP-TTS-MANIFEST.json")
shutil.copyfile(ROOT / "third_party/esp_tts/tts-voice.dat", OUT / "tts-voice.dat")
# Write a checksum list for all files except the list itself; SHA is integrity,
# not publisher authentication. Do not call this a cryptographic signature.
checksums = []
for path in sorted(OUT.rglob("*")):
    if path.is_file() and path.name != "SHA256SUMS":
        checksums.append(hashlib.sha256(path.read_bytes()).hexdigest() + "  " + str(path.relative_to(OUT)))
(OUT / "SHA256SUMS").write_text("\n".join(checksums) + "\n")
with zipfile.ZipFile(DIST / "chengge-esp32s3-n16r8-development-firmware.zip", "w", zipfile.ZIP_DEFLATED) as z:
    for path in sorted(OUT.rglob("*")):
        if path.is_file(): z.write(path, str(Path(BOARD) / path.relative_to(OUT)))
# Source bundle allowlist: no .local, secrets, sdkconfig, logs, databases,
# managed dependencies, build cache, existing Mac code or binary output.
files = ["CMakeLists.txt", "sdkconfig.defaults", "partitions.csv", "dependencies.lock",
         ".gitignore", ".clang-format", "README.md", "THIRD_PARTY.md"]
dirs = ["core", "main", "tests", "tools", "docs", "third_party", "resources"]
with zipfile.ZipFile(DIST / "chengge-esp32-live-source.zip", "w", zipfile.ZIP_DEFLATED) as z:
    for name in files: z.write(ROOT / name, str(Path(ROOT.name) / name))
    for name in dirs:
        for path in sorted((ROOT / name).rglob("*")):
            if path.is_file() and not path.is_symlink() and "__pycache__" not in path.parts and path.suffix != ".pyc":
                z.write(path, str(Path(ROOT.name) / path.relative_to(ROOT)))
for name in ["chengge-esp32s3-n16r8-development-firmware.zip", "chengge-esp32-live-source.zip"]:
    path = DIST / name
    (DIST / (name + ".sha256")).write_text(hashlib.sha256(path.read_bytes()).hexdigest() + "  " + name + "\n")
    print(str(path) + " (" + str(path.stat().st_size) + " bytes)")
