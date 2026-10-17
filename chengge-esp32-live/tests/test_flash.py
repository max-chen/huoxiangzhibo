#!/usr/bin/env python3
"""Offline burn guard tests. Subprocess/serial access is mocked in every test."""
import contextlib
import hashlib
import importlib.util
import io
import json
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parent.parent
spec = importlib.util.spec_from_file_location("chengge_flash", ROOT / "tools/flash.py")
flash = importlib.util.module_from_spec(spec)
spec.loader.exec_module(flash)


class FlashTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(prefix="chengge-flash-tests-")
        cls.directory = Path(cls.tmp.name).resolve()
        cls.manifest = {
            "format_version": 1, "board": flash.BOARD, "target": "esp32s3",
            "flash_size_bytes": 16 * 1024 * 1024, "psram_size_bytes": 8 * 1024 * 1024,
            "psram_mode": "octal", "development_only": True,
            "production_ready": False, "native_signer": False, "hardware_verified": False,
            "real_gift_verified": False, "audio_ready": False, "files": {},
        }
        for name, (offset, limit) in flash.FILES.items():
            size = limit if name == "records-blank.bin" else 3072 if name == "partition-table.bin" else 128
            data = b"\xff" * size
            (cls.directory / name).write_bytes(data)
            cls.manifest["files"][name] = {
                "size_bytes": size, "offset": hex(offset), "sha256": hashlib.sha256(data).hexdigest()
            }

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def setUp(self):
        self.write_manifest(self.manifest)
        self.contexts = contextlib.ExitStack()
        self.addCleanup(self.contexts.close)
        self.stdout = io.StringIO()
        self.err = io.StringIO()
        self.contexts.enter_context(contextlib.redirect_stdout(self.stdout))
        self.contexts.enter_context(contextlib.redirect_stderr(self.err))
        self.run = self.contexts.enter_context(patch.object(flash.subprocess, "run"))
        self.run.return_value = subprocess.CompletedProcess([], 0, "Detected flash size: 16MB\n", "")

    def write_manifest(self, value):
        (self.directory / "manifest.json").write_text(json.dumps(value))

    def args(self, mode="initial", dry=True):
        args = ["--firmware", str(self.directory), "--board", flash.BOARD,
                "--port", "/dev/cu.usbmodem-TEST", "--mode", mode,
                "--confirm-initialize-records" if mode == "initial" else "--confirm-existing-chengge-layout"]
        return args + (["--dry-run"] if dry else [])

    def reject_cli(self, args):
        with self.assertRaises(SystemExit) as caught:
            flash.main(args)
        self.assertEqual(caught.exception.code, 2)
        self.run.assert_not_called()

    def test_initial_dry_run_never_accesses_serial(self):
        self.assertEqual(flash.main(self.args()), 0)
        self.run.assert_not_called()
        self.assertIn("records-blank.bin", self.stdout.getvalue())

    def test_upgrade_dry_run_writes_only_app(self):
        self.assertEqual(flash.main(self.args("upgrade")), 0)
        self.run.assert_not_called()
        plan = self.stdout.getvalue().split("计划：", 1)[1].splitlines()[0]
        self.assertIn("chengge_esp32_live.bin", plan)
        self.assertNotIn("records-blank.bin", plan)
        self.assertNotIn("partition-table.bin", plan)
        self.assertNotIn("bootloader.bin", plan)

    def test_initial_requires_explicit_data_overwrite_confirmation(self):
        self.reject_cli([a for a in self.args() if a != "--confirm-initialize-records"])

    def test_upgrade_requires_same_layout_confirmation(self):
        self.reject_cli([a for a in self.args("upgrade") if a != "--confirm-existing-chengge-layout"])

    def test_upgrade_forbids_record_initialization(self):
        self.reject_cli(self.args("upgrade") + ["--confirm-initialize-records"])

    def test_wrong_board(self):
        self.reject_cli(["esp32" if a == flash.BOARD else a for a in self.args()])

    def test_port_not_guessed(self):
        args = self.args(); pos = args.index("--port")
        self.reject_cli(args[:pos] + args[pos + 2:])

    def test_port_validation(self):
        for port in ["/dev/cu.Bluetooth-Incoming-Port", "/dev/cu.debug-console", "auto", "../usb", "/dev/cu.a/../other"]:
            with self.subTest(port=port):
                self.reject_cli([port if a == "/dev/cu.usbmodem-TEST" else a for a in self.args()])

    def test_baud_bounds(self):
        for baud in ["0", "2000001"]:
            self.reject_cli(self.args() + ["--baud", baud])

    def test_manifest_shape(self):
        for value in [[], None, {**self.manifest, "files": []}]:
            self.write_manifest(value)
            with self.assertRaises(ValueError): flash.main(self.args())
            self.run.assert_not_called()

    def test_manifest_hardware_and_readiness_flags(self):
        for key, value in [("board", "esp32"), ("psram_mode", "quad"), ("psram_size_bytes", 0),
                           ("flash_size_bytes", 8 * 1024 * 1024), ("production_ready", True),
                           ("native_signer", True), ("hardware_verified", True), ("development_only", False)]:
            self.write_manifest({**self.manifest, key: value})
            with self.subTest(key=key), self.assertRaises(ValueError): flash.main(self.args())
            self.run.assert_not_called()

    def test_experimental_native_signer_manifest(self):
        manifest = {**self.manifest, "native_signer": True,
                    "signature_profile": "native-experimental-frontier-v1",
                    "signature_platform_acceptance_on_board_verified": False}
        self.write_manifest(manifest)
        self.assertEqual(flash.main(self.args("upgrade")), 0)
        self.run.assert_not_called()
        for field, value in [("signature_profile", "production"),
                             ("signature_platform_acceptance_on_board_verified", True),
                             ("native_signer", 1)]:
            self.write_manifest({**manifest, field: value})
            with self.assertRaises(ValueError): flash.main(self.args())

    def test_manifest_extra_file_and_invalid_entry(self):
        for files in [{**self.manifest["files"], "extra.bin": {}},
                      {**self.manifest["files"], "bootloader.bin": None}]:
            self.write_manifest({**self.manifest, "files": files})
            with self.assertRaises(ValueError): flash.main(self.args())
            self.run.assert_not_called()

    def test_hash_or_offset_mismatch(self):
        for key, value in [("sha256", "0" * 64), ("offset", "0x1"), ("size_bytes", 127)]:
            files = {**self.manifest["files"], "bootloader.bin": {**self.manifest["files"]["bootloader.bin"], key: value}}
            self.write_manifest({**self.manifest, "files": files})
            with self.assertRaises(ValueError): flash.main(self.args())
            self.run.assert_not_called()

    def test_missing_and_symlink_image(self):
        path = self.directory / "bootloader.bin"
        data = path.read_bytes(); path.unlink()
        try:
            with self.assertRaises(ValueError): flash.main(self.args())
            path.symlink_to(self.directory / "partition-table.bin")
            with self.assertRaises(ValueError): flash.main(self.args())
            self.run.assert_not_called()
        finally:
            if path.is_symlink(): path.unlink()
            path.write_bytes(data)

    def test_oversized_app_even_with_correct_hash(self):
        path = self.directory / "chengge_esp32_live.bin"; old = path.read_bytes()
        data = b"\xff" * (0x300000 + 1)
        path.write_bytes(data)
        files = {**self.manifest["files"], path.name: {**self.manifest["files"][path.name],
                 "size_bytes": len(data), "sha256": hashlib.sha256(data).hexdigest()}}
        self.write_manifest({**self.manifest, "files": files})
        try:
            with self.assertRaises(ValueError): flash.main(self.args())
            self.run.assert_not_called()
        finally: path.write_bytes(old)

    def test_wrong_flash_capacity_no_write(self):
        self.run.return_value.stdout = "Detected flash size: 8MB\n"
        with self.assertRaises(ValueError): flash.main(self.args(dry=False))
        self.assertEqual(self.run.call_count, 1)
        self.assertIn("flash-id", self.run.call_args.args[0])

    def test_probe_failure_no_write(self):
        self.run.side_effect = subprocess.CalledProcessError(1, "mock-chip-probe")
        with self.assertRaises(subprocess.CalledProcessError): flash.main(self.args(dry=False))
        self.assertEqual(self.run.call_count, 1)

    def mock_device(self, same_layout):
        def run(command, **kwargs):
            if "read-flash" in command:
                expected = (self.directory / "partition-table.bin").read_bytes()
                Path(command[-1]).write_bytes(expected if same_layout else b"\x00" * len(expected))
            return subprocess.CompletedProcess(command, 0, "Detected flash size: 16MB\n", "")
        self.run.side_effect = run

    def test_upgrade_partition_mismatch_no_write(self):
        self.mock_device(False)
        with self.assertRaises(ValueError): flash.main(self.args("upgrade", dry=False))
        self.assertEqual(self.run.call_count, 2)
        self.assertFalse(any("write-flash" in call.args[0] for call in self.run.call_args_list))

    def test_upgrade_matching_partition_app_only(self):
        self.mock_device(True)
        self.assertEqual(flash.main(self.args("upgrade", dry=False)), 0)
        self.assertEqual(self.run.call_count, 3)
        write = self.run.call_args.args[0]
        self.assertIn("write-flash", write)
        self.assertNotIn("erase-all", write)
        self.assertNotIn(str(self.directory / "records-blank.bin"), write)
        self.assertEqual(write[-2], "0x20000")

    def test_initial_mock_device_writes_four_regions_not_nvs(self):
        self.assertEqual(flash.main(self.args(dry=False)), 0)
        self.assertEqual(self.run.call_count, 2)
        write = self.run.call_args.args[0]
        self.assertIn("write-flash", write)
        self.assertNotIn("erase-all", write)
        self.assertNotIn("0x9000", write)
        for name in flash.FILES: self.assertIn(str(self.directory / name), write)


if __name__ == "__main__":
    unittest.main(verbosity=2)
