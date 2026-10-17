import os
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from configs.local_secrets import resolve_api_key


class LocalSecretsTests(unittest.TestCase):
    def test_environment_takes_priority(self):
        with patch.dict(os.environ, {"TEST_PROVIDER_KEY": " env-value "}):
            self.assertEqual(resolve_api_key({"api_key_env": "TEST_PROVIDER_KEY", "api_key_file": "missing"}, "/tmp"), "env-value")

    def test_relative_file_is_project_relative(self):
        with tempfile.TemporaryDirectory() as root:
            Path(root, "key").write_text(" file-value\n")
            with patch.dict(os.environ, {"TEST_PROVIDER_KEY": ""}):
                self.assertEqual(resolve_api_key({"api_key_env": "TEST_PROVIDER_KEY", "api_key_file": "key"}, root), "file-value")

    def test_legacy_inline_configuration(self):
        self.assertEqual(resolve_api_key({"api_key": "inline-value"}, "/tmp"), "inline-value")
        self.assertIsNone(resolve_api_key({}, "/tmp"))

    def test_missing_and_empty_files_fail_without_exposing_contents(self):
        with tempfile.TemporaryDirectory() as root:
            with self.assertRaisesRegex(ValueError, "无法读取"):
                resolve_api_key({"api_key_file": "missing"}, root)
            Path(root, "key").write_text(" \n")
            with self.assertRaisesRegex(ValueError, "为空"):
                resolve_api_key({"api_key_file": "key"}, root)


if __name__ == "__main__":
    unittest.main()
