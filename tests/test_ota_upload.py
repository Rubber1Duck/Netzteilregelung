import importlib.util
import logging
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch


SCRIPT = Path(__file__).resolve().parent.parent / "tools" / "ota_upload.py"
spec = importlib.util.spec_from_file_location("ota_upload", SCRIPT)
ota_upload = importlib.util.module_from_spec(spec)
spec.loader.exec_module(ota_upload)


class OtaUploadTests(unittest.TestCase):
    def test_password_literal_and_invalid_values(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "secrets.h"
            path.write_text('const char *ota_password = "a\\\\b\\"c";\n', encoding="utf-8")
            self.assertEqual(ota_upload.read_ota_password(path), 'a\\b"c')
            path.write_text('#define ota_password "macro-password"\n', encoding="utf-8")
            self.assertEqual(ota_upload.read_ota_password(path), "macro-password")
            for source in ('const char *ota_password = "";', 'const char *ota_password = "a\\nb";', ''):
                path.write_text(source, encoding="utf-8")
                with self.subTest(source=source), self.assertRaises(ValueError):
                    ota_upload.read_ota_password(path)

    def test_password_passed_to_uploader_without_debug_logging(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)
            secrets = path / "secrets.h"
            secrets.write_text('const char *ota_password = "dummy";', encoding="utf-8")
            uploader = path / "espota.py"
            uploader.write_text(
                "import logging\n"
                "def main(args):\n"
                "    assert args == ['--debug', '-i', 'device.local', '--auth', 'dummy']\n"
                "    assert logging.root.manager.disable >= logging.DEBUG\n"
                "    return 17\n",
                encoding="utf-8",
            )
            previous = logging.root.manager.disable
            try:
                self.assertEqual(
                    ota_upload.run_upload(uploader, ["--debug", "-i", "device.local"], secrets),
                    17,
                )
            finally:
                logging.disable(previous)

    def test_rejects_duplicate_authentication_flag(self):
        with patch.object(ota_upload, "read_ota_password") as read_password:
            with self.assertRaises(ValueError):
                ota_upload.run_upload("unused", ["--auth=wrong"], Path("unused"))
            read_password.assert_not_called()


if __name__ == "__main__":
    unittest.main()
