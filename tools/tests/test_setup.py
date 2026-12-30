"""Check the Arm setup preflight with local fixtures and no compiler or network."""
from io import BytesIO
import os
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

with patch.object(sys, "path", [str(Path(__file__).resolve().parents[1]), *sys.path]):
    import setup_arm as setup


class SetupTests(unittest.TestCase):
    def test_reject_unsupported_hosts_before_download(self):
        for version in (("glibc", "2.36"), ("musl", "1.2.5"), ("", "")):
            with self.subTest(version=version), patch.object(setup.platform, "libc_ver", return_value=version):
                with self.assertRaisesRegex(SystemExit, "glibc 2.38"):
                    setup.check_host()
        with patch.object(setup.platform, "libc_ver", return_value=("glibc", "2.38")), \
                patch.object(setup.ctypes, "CDLL", side_effect=OSError):
            with self.assertRaisesRegex(SystemExit, "libelf"):
                setup.check_host()

    def test_check_installed_uses_selected_tools_without_install_preflight(self):
        custom = {"FD_USE_ENV": "1", "PICO_SDK_PATH": "/sdk", "PICO_TOOLCHAIN_PATH": "/arm"}
        with patch.object(sys, "argv", ["setup_arm.py", "--check-installed"]), \
                patch.dict(os.environ, custom), patch.object(setup.platform, "system", return_value="Linux"), \
                patch.object(setup.platform, "machine", return_value="x86_64"), \
                patch.object(setup, "check_host") as preflight, patch.object(setup, "check_installed") as check:
            setup.main()
        preflight.assert_not_called()
        check.assert_called_once_with()

    def test_wrong_compiler_and_binutils(self):
        for versions, missing in ((["gcc 13.1.0"], "14.2.0"), (["gcc 14.2.0", "objdump 2.44"], "2.43")):
            with self.subTest(versions=versions), patch.object(setup.subprocess, "check_output", side_effect=versions):
                with self.assertRaisesRegex(SystemExit, missing):
                    setup.check_versions(Path("toolchain"), {})

    def test_incorrect_tinyusb_revision(self):
        with TemporaryDirectory(dir=Path(__file__).resolve().parent) as tmp:
            sdk = Path(tmp)
            (sdk / "pico_sdk_init.cmake").touch()
            (sdk / "lib/tinyusb/src").mkdir(parents=True)
            (sdk / "lib/tinyusb/src/tusb.c").touch()
            (sdk / ".flippydrive-arm").write_text(setup.SDK_COMMIT + "\nwrong\n")
            with patch.dict(os.environ, {"PICO_SDK_PATH": tmp, "PICO_TOOLCHAIN_PATH": tmp,
                                         "PICO_TINYUSB_PATH": ""}), patch.object(setup, "check_versions"):
                with self.assertRaisesRegex(SystemExit, "Wrong Pico SDK or TinyUSB"):
                    setup.check_installed()

    def test_corrupt_download_is_never_installed(self):
        with TemporaryDirectory(dir=Path(__file__).resolve().parent) as tmp:
            path = Path(tmp) / "sdk.deb"
            with patch.object(setup.urllib.request, "urlopen", return_value=BytesIO(b"truncated")), \
                    patch("builtins.print"), self.assertRaisesRegex(SystemExit, "SHA-256 mismatch"):
                setup.fetch(path, "https://example.invalid/sdk.deb", "0" * 64)
            self.assertEqual(list(path.parent.iterdir()), [])


if __name__ == "__main__":
    unittest.main()
