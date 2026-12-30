"""Test the offline source and instruction explorer with synthetic inputs."""
import json
from pathlib import Path
import re
import sys
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import source_browser as browser
import source_index as index


class BrowserTests(unittest.TestCase):
    def test_embedded_source_cannot_end_the_data_script(self):
        sample = {"files": {"file.c": '</script><div>quote\\" and é</div>'}}
        html = browser.render(sample)
        text = re.search(r'id="firmware">(.*?)</script>', html, re.S)[1]
        self.assertNotIn("<", text)
        self.assertEqual(json.loads(text), sample)

    def test_no_external_source_files(self):
        with self.assertRaises(ValueError):
            browser.read_source("../other/file.c")

    def test_separate_upstream_export(self):
        with TemporaryDirectory(dir=Path(__file__).resolve().parent) as tmp:
            root = Path(tmp).resolve() / "checkout"
            root.mkdir()
            export = root.parent / "deps"
            self.addCleanup(browser.local_path.cache_clear)
            with patch.object(browser, "ROOT", root), patch.object(index, "ROOT", root), \
                    patch.object(browser.named, "UPSTREAM_ROOT", export), \
                    patch.object(index, "UPSTREAM_ROOT", export), \
                    patch.dict(browser.os.environ, {"FD_UPSTREAM": str(export)}):
                for program, folder in (("swiss-inner", "swiss-gc"), ("cubeboot", "cubeboot")):
                    source = export / folder / "example.c"
                    source.parent.mkdir(parents=True)
                    source.write_text("void test(void) {}\n")
                    _, filename, _ = index.location(program, "test", ("test", f"{source}:1"))
                    self.assertEqual(browser.local_path(source), filename)
                    self.assertEqual(browser.read_source(filename), "void test(void) {}\n")
                self.assertIsNone(browser.local_path(export / "other.c"))
                with self.assertRaises(ValueError):
                    browser.read_source("../deps/swiss-gc/../other.c")
                del browser.os.environ["FD_UPSTREAM"]
                with self.assertRaises(ValueError):
                    browser.read_source(filename)

    def test_release_source_line_numbers(self):
        with TemporaryDirectory(dir=Path(__file__).resolve().parent) as tmp:
            file = Path(tmp) / "bootloader/boot.c"
            file.parent.mkdir()
            flag = "FD_ESP_" + "EXTRACT"
            file.write_text(f"one\n#ifdef {flag}\nhidden\n#endif\nfive\n")
            with patch.object(browser, "ROOT", Path(tmp)):
                text = browser.read_source("bootloader/boot.c")
            self.assertEqual(text.splitlines(), ["one", "", "", "", "five"])

    def test_gekko_instruction_addresses_and_labels(self):
        sample = ("002545e0 <_start>:\n  2545e0:\tb       254600 <__argv+0x18>\n"
                  "002545e8 <__argv>:\n  2545e8:\t.long 0x0\n")
        with patch.object(browser.subprocess, "check_output", return_value=sample) as command:
            labels, addresses, asm = browser.listing("swiss-gc", Path("sample"))
        self.assertIn("gekko", command.call_args.args[0])
        self.assertEqual(labels, [0x2545e0, 0x2545e8])
        self.assertEqual(addresses, labels)
        self.assertIn("254600", asm[0x2545e0])

    def test_thumb_halfword_alignment(self):
        with patch.object(browser.subprocess, "check_output",
                          return_value="2000178c:\tpush\t{r4, lr}\n2000178e:\tmovs\tr0, #1\n") as command:
            _, addresses, asm = browser.listing("main-ode", Path("sample"))
        self.assertIn("force-thumb", command.call_args.args[0])
        self.assertEqual(addresses, [0x2000178c, 0x2000178e])
        self.assertTrue(asm[0x2000178e].startswith("movs"))

    def test_instruction_sources_stay_in_the_owning_file(self):
        frames = {
            1: ["inlined", "app.c:7", "handler", "app.c:29 (discriminator 2)"],
            2: ["memmove", "app.c:86", "memmove", "string.h:32"],
            3: ["handler", "other.c:10"],
            4: ["handler", "??:?"],
            5: ["handler", "app.c:0"],
        }
        with patch.object(browser, "line_info", return_value=frames), \
                patch.object(browser, "local_path", side_effect=lambda p: p):
            rows = browser.debug_lines("main", Path("main.elf"), dict.fromkeys(frames, "app.c"))
        self.assertEqual(rows, {1: 29, 2: 86})

    def test_addr2line_keeps_inline_order_and_uses_stdin(self):
        frames = "0x200162fc\ngpio_get\nsdk.h:861\ncmd_read\napp_d.c:66\n"
        with patch.object(browser.subprocess, "check_output", return_value=frames) as cmd:
            rows = browser.line_info("addr2line", "fw", [0x200162FC])
            self.assertEqual(rows[0x200162FC], ["cmd_read", "app_d.c:66"])
            self.assertEqual(cmd.call_args.kwargs["input"], "200162fc\n")
            rows = browser.line_info("addr2line", "fw", [0x200162FC], all_frames=True)
            self.assertEqual(rows[0x200162FC], ["gpio_get", "sdk.h:861", "cmd_read", "app_d.c:66"])


if __name__ == "__main__":
    unittest.main()
