"""Offline SJCODE decoding tests. No game, FFI or executable capture required."""
import contextlib
import io
from pathlib import Path
import shutil
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import sjcode  # noqa: E402


class TestCodeLog(unittest.TestCase):
    def setUp(self):
        td = tempfile.TemporaryDirectory()
        self.addCleanup(td.cleanup)
        self.path = Path(td.name) / "capture.bin"
        self.magic = b"SJCODE\x01\0"
        self.name = b"scripts/demo.lua"
        self.code = bytes.fromhex("31c0c3")  # xor eax,eax, ret
        self.gets = sjcode.opcode_names().index("TGETS") | 0x02030100
        self.ret = sjcode.opcode_names().index("RETM")
        self.header = sjcode.HEADER.pack(42, 0x1000, 1, 0, 3, 3, len(self.name), 7)
        self.rows = b"".join(sjcode.ROW.pack(*x) for x in (
            (0, 0, 7), (0, self.gets, 8), (-1, self.ret, 9)))
        self.block = self.header + self.name + self.rows + self.code

    def test_blocks(self):
        trace = sjcode.HEADER.pack(43, 0x2000, 2, 1, 3, 0, len(self.name), 12)
        stub = sjcode.HEADER.pack(44, 0x3000, 3, 0, 3, 0, 0, 0)
        self.path.write_bytes(self.magic + self.block + trace + self.name + self.code + stub + self.code)
        method, t, s = sjcode.read(self.path)
        self.assertEqual([method.location, t.location, s.location],
                         ["scripts/demo.lua:7", "scripts/demo.lua:12", "TGETS"])
        self.assertEqual(len(list(method.spans())), 1)
        self.assertEqual(sjcode.bytecode(1, self.gets), "TGETS A=1 B=2 C=3")
        jmp = sjcode.opcode_names().index("JMP") | (32766 << 16)
        self.assertIn("->pc4", sjcode.bytecode(5, jmp))
        self.assertEqual(method.code, self.code)
        if shutil.which("objdump"):
            buf = io.StringIO()
            with contextlib.redirect_stdout(buf):
                sjcode.describe(method, True, [""] * 7 + ["local y = x.field"])
            for marker in ("TGETS A=1 B=2 C=3", "local y = x.field", "xor", "ret",
                           "no code", "pc2 RETM"):
                self.assertIn(marker, buf.getvalue())

    def test_partial_tail(self):
        for n in (1, len(self.header) + 1, len(self.block) - 1):
            self.path.write_bytes(self.magic + self.block + self.block[:n])
            with self.assertRaises(EOFError):
                list(sjcode.read(self.path))
            self.assertEqual(len(list(sjcode.read(self.path, live=True))), 1)

    def test_invalid(self):
        bad = sjcode.HEADER.pack(1, 0, 9, 0, 0xffffffff, 0, 0, 0)
        bad_row = sjcode.ROW.pack(999, 0, 7)
        for capture in (b"NOTACODE", self.magic + bad,
                        self.magic + self.header + self.name + bad_row + self.rows):
            self.path.write_bytes(capture)
            with self.assertRaises(ValueError):
                list(sjcode.read(self.path, live=True))


if __name__ == "__main__":
    unittest.main()
