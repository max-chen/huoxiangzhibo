#!/usr/bin/env python3
"""Offline integrity/allowlist checks for delivered firmware and source ZIPs."""
import hashlib
from pathlib import Path, PurePosixPath
import re
import stat
import zipfile
import flash

ROOT = Path(__file__).resolve().parent.parent
DIST = ROOT / "dist"
ALLOWED_FILES = {"CMakeLists.txt", "sdkconfig.defaults", "partitions.csv", "dependencies.lock",
                 ".gitignore", ".clang-format", "README.md", "THIRD_PARTY.md"}
ALLOWED_DIRS = {"core", "main", "tests", "tools", "docs", "third_party", "resources"}


def safe_zip(z):
    names = z.namelist()
    if len(set(names)) != len(names):
        raise ValueError("Duplicate ZIP entries")
    for info in z.infolist():
        p = PurePosixPath(info.filename)
        if p.is_absolute() or ".." in p.parts or "\\" in info.filename or stat.S_ISLNK(info.external_attr >> 16):
            raise ValueError("Unsafe ZIP entry")
    if z.testzip() is not None:
        raise ValueError("ZIP CRC mismatch")
    return set(names)


def main():
    bundle = DIST / flash.BOARD
    flash.verify(bundle)
    for archive in ["chengge-esp32s3-n16r8-development-firmware.zip", "chengge-esp32-live-source.zip"]:
        path = DIST / archive
        expected = (DIST / (archive + ".sha256")).read_text().split()[0]
        if hashlib.sha256(path.read_bytes()).hexdigest() != expected:
            raise ValueError("ZIP checksum mismatch")
    with zipfile.ZipFile(DIST / "chengge-esp32s3-n16r8-development-firmware.zip") as z:
        names = safe_zip(z)
        sums = z.read(flash.BOARD + "/SHA256SUMS").decode().splitlines()
        expected_names = {flash.BOARD + "/SHA256SUMS"}
        for row in sums:
            digest, name = row.split("  ", 1)
            key = flash.BOARD + "/" + name
            expected_names.add(key)
            data = z.read(key)
            if hashlib.sha256(data).hexdigest() != digest or data != (bundle / name).read_bytes():
                raise ValueError("Firmware bundle entry mismatch")
        if names != expected_names:
            raise ValueError("Firmware ZIP inventory mismatch")
    with zipfile.ZipFile(DIST / "chengge-esp32-live-source.zip") as z:
        names = safe_zip(z)
        for name in names:
            p = PurePosixPath(name)
            if len(p.parts) < 2 or p.parts[0] != ROOT.name:
                raise ValueError("Source root mismatch")
            rel = PurePosixPath(*p.parts[1:])
            if str(rel) not in ALLOWED_FILES and rel.parts[0] not in ALLOWED_DIRS:
                raise ValueError("Source outside allowlist")
            if any(v in rel.parts for v in [".local", ".private", "__pycache__", "build", "managed_components", ".git"]):
                raise ValueError("Private/cache data in source bundle")
            data = z.read(name)
            if data != (ROOT / str(rel)).read_bytes():
                raise ValueError("Source content mismatch")
            # A limited obvious-secret check, not a complete DLP or security audit.
            if re.search(rb"sk-[A-Za-z0-9_-]{20,}", data):
                raise ValueError("Possible API key in source; stopped without displaying it")
            if bytes.fromhex("e5b08fe79aae") in data:
                raise ValueError("Old Chinese branding in source")
        expected_source = {ROOT.name + "/" + name for name in ALLOWED_FILES}
        for directory in ALLOWED_DIRS:
            for p in (ROOT / directory).rglob("*"):
                if p.is_file() and not p.is_symlink() and "__pycache__" not in p.parts and p.suffix != ".pyc":
                    expected_source.add(ROOT.name + "/" + str(p.relative_to(ROOT)))
        if names != expected_source:
            raise ValueError("Source ZIP inventory mismatch")
    print("PASS: manifest, four images, ZIP CRC/SHA-256, all firmware checksums and exact source allowlist")
    print("PASS: no obvious API-key pattern in bundled source (not a complete secret audit)")
    print("OFFLINE ONLY: no serial, browser, live room or paid API accessed")


if __name__ == "__main__":
    main()
