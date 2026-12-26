#!/usr/bin/env python3
"""Unit tests for Linux x86-64 ELF glibc <= 2.29 & static-libstdc++ package gates."""
from __future__ import annotations

import os
from pathlib import Path
import platform
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))

from tests.dst.check_release_packages import check_linux_elf_abi
from tools.dst_build.pe_elf import ELF64Image


def _replace_cstr_in_dynstr(elf_bytes: bytes, old: bytes, new: bytes) -> bytes:
    """Replace an exact NUL-terminated string inside .dynstr without shifting section offsets."""
    if len(new) > len(old):
        raise ValueError(f"Replacement {new!r} longer than {old!r}")
    needle = b"\x00" + old + b"\x00"
    idx = elf_bytes.find(needle)
    if idx < 0:
        raise AssertionError(f"Could not find {old!r} in ELF .dynstr")
    padded = new + b"\x00" * (len(old) - len(new))
    repl = b"\x00" + padded + b"\x00"
    return elf_bytes[:idx] + repl + elf_bytes[idx + len(needle):]


@unittest.skipUnless(
    sys.platform.startswith("linux") and platform.machine() == "x86_64" and shutil.which("gcc"),
    "Requires Linux x86-64 gcc toolchain",
)
class TestCheckReleasePackagesElfGate(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls._tmpdir = tempfile.TemporaryDirectory(prefix="sj_elf_gate_test_")
        td = Path(cls._tmpdir.name)
        compat_src = ROOT / "vm/src/sj_glibc_compat.c"
        compat_o = td / "compat.o"
        subprocess.run(
            [
                "gcc",
                "-O2",
                "-fPIC",
                "-fno-lto",
                "-fno-stack-protector",
                "-ffunction-sections",
                "-fdata-sections",
                "-U_FORTIFY_SOURCE",
                "-DSJ_COMPAT_ALL_NOMATH=1",
                "-DSJ_PART_FMOD=1",
                "-c",
                str(compat_src),
                "-o",
                str(compat_o),
            ],
            check=True,
        )

        good_c = td / "good.c"
        good_c.write_text(
            "#define _GNU_SOURCE\n"
            "#include <dlfcn.h>\n"
            "#include <math.h>\n"
            "#include <pthread.h>\n"
            "#include <stdlib.h>\n"
            "#include <sys/stat.h>\n"
            "static void *thr(void *p) { return p; }\n"
            "double probe(const char *s, double x) {\n"
            "  struct stat st;\n"
            "  if (stat(s, &st) != 0) st.st_size = 0;\n"
            "  pthread_t t;\n"
            "  if (pthread_create(&t, NULL, thr, NULL) == 0) pthread_join(t, NULL);\n"
            "  void *h = dlopen(NULL, RTLD_LAZY);\n"
            "  if (h) dlclose(h);\n"
            "  return fmod(x, 2.0) + (double)strtoul(s, NULL, 10) + (double)st.st_size + exp(x);\n"
            "}\n",
            encoding="utf-8",
        )
        cls.good_so = td / "libgood.so"
        subprocess.run(
            [
                "gcc",
                "-O2",
                "-fPIC",
                "-shared",
                "-Wl,--gc-sections",
                str(good_c),
                str(compat_o),
                "-Wl,--wrap=stat,--wrap=dlopen,--wrap=dlclose,--wrap=pthread_create,--wrap=pthread_join",
                "-Wl,--wrap=fmod,--wrap=__isoc23_strtoul",
                "-lm",
                "-Wl,--no-as-needed",
                "-l:libdl.so.2",
                "-l:libpthread.so.0",
                "-Wl,--as-needed",
                "-ldl",
                "-lpthread",
                "-o",
                str(cls.good_so),
            ],
            check=True,
        )
        cls.td = td
        cls.compat_o = compat_o

    @classmethod
    def tearDownClass(cls) -> None:
        cls._tmpdir.cleanup()

    def _image_from_bytes(self, name: str, raw: bytes) -> ELF64Image:
        path = self.td / name
        path.write_bytes(raw)
        return ELF64Image(path)

    def test_valid_baseline_elf_passes(self) -> None:
        img = ELF64Image(self.good_so)
        max_ver = check_linux_elf_abi(img, "libgood.so")
        self.assertLessEqual(max_ver, (2, 29))

    def test_rejects_verneed_above_glibc_2_29(self) -> None:
        raw = self.good_so.read_bytes()
        for bad_ver in (b"GLIBC_2.30", b"GLIBC_2.32", b"GLIBC_2.33", b"GLIBC_2.34", b"GLIBC_2.38"):
            mutated = _replace_cstr_in_dynstr(raw, b"GLIBC_2.29", bad_ver)
            img = self._image_from_bytes(f"bad_{bad_ver.decode()}.so", mutated)
            with self.assertRaisesRegex(ValueError, r"exceeds GLIBC_2\.29"):
                check_linux_elf_abi(img, "mutated_verneed")

    def test_rejects_glibc_private_and_high_gcc(self) -> None:
        raw = self.good_so.read_bytes()
        mut_gcc = _replace_cstr_in_dynstr(raw, b"GLIBC_2.29", b"GCC_12.2.0")
        img_gcc = self._image_from_bytes("bad_gcc.so", mut_gcc)
        with self.assertRaisesRegex(ValueError, r"exceeds GCC_4\.3\.0"):
            check_linux_elf_abi(img_gcc, "mutated_gcc")

        priv_c = self.td / "priv.c"
        priv_c.write_text(
            "#include <string.h>\n"
            "extern int sj_priv_enable_secure;\n"
            "__asm__(\".symver sj_priv_enable_secure,__libc_enable_secure@GLIBC_PRIVATE\");\n"
            "int read_priv(const char *s) { return (int)strlen(s) + sj_priv_enable_secure; }\n",
            encoding="utf-8",
        )
        priv_so = self.td / "libpriv.so"
        subprocess.run(["gcc", "-O2", "-fPIC", "-shared", str(priv_c), "-o", str(priv_so)], check=True)
        with self.assertRaisesRegex(ValueError, r"GLIBC_PRIVATE"):
            check_linux_elf_abi(ELF64Image(priv_so), "libpriv.so")

    def test_rejects_c23_isoc23_symbol_even_if_old_version(self) -> None:
        # Mutate an existing >=15-char symbol name or compile a dummy reference.
        c_src = self.td / "c23_sym.c"
        c_src.write_text(
            "#include <string.h>\n"
            "extern long __isoc23_strtol(const char *, char **, int) __attribute__((weak));\n"
            "long call_c23(const char *s) { return (long)strlen(s) + (__isoc23_strtol ? __isoc23_strtol(s, 0, 10) : 0); }\n",
            encoding="utf-8",
        )
        bad_so = self.td / "libc23.so"
        subprocess.run(["gcc", "-O2", "-fPIC", "-shared", str(c_src), "-o", str(bad_so)], check=True)
        with self.assertRaisesRegex(ValueError, r"(__isoc23_strtol|exceeds GLIBC_2\.29)"):
            check_linux_elf_abi(ELF64Image(bad_so), "libc23.so")

    def test_rejects_dynamic_libstdcxx(self) -> None:
        if not shutil.which("g++"):
            self.skipTest("g++ not installed")
        cpp_src = self.td / "dyn_cxx.cpp"
        cpp_src.write_text(
            "#include <string>\n"
            "std::string make_str(const char *s) { return std::string(s) + \"!\"; }\n",
            encoding="utf-8",
        )
        bad_cxx = self.td / "libdyncxx.so"
        subprocess.run(["g++", "-O2", "-fPIC", "-shared", str(cpp_src), "-o", str(bad_cxx)], check=True)
        with self.assertRaisesRegex(ValueError, r"forbidden (dynamic C\+\+ runtime|C\+\+ ABI)"):
            check_linux_elf_abi(ELF64Image(bad_cxx), "libdyncxx.so")

    def test_rejects_missing_libdl_or_libpthread_dt_needed(self) -> None:
        raw = self.good_so.read_bytes()
        no_dl = _replace_cstr_in_dynstr(raw, b"libdl.so.2", b"libc.so.6")
        with self.assertRaisesRegex(ValueError, r"without DT_NEEDED libdl\.so\.2"):
            check_linux_elf_abi(self._image_from_bytes("nodl.so", no_dl), "nodl.so")

        no_pt = _replace_cstr_in_dynstr(raw, b"libpthread.so.0", b"libc.so.6")
        with self.assertRaisesRegex(ValueError, r"without DT_NEEDED libpthread\.so\.0"):
            check_linux_elf_abi(self._image_from_bytes("nopt.so", no_pt), "nopt.so")

    def test_rejects_leaked_wrap_export(self) -> None:
        leak_c = self.td / "leak.c"
        leak_c.write_text(
            "#include <string.h>\n"
            "int __wrap_stat(const char *s) { return (int)strlen(s); }\n",
            encoding="utf-8",
        )
        leak_so = self.td / "libleak.so"
        subprocess.run(["gcc", "-O2", "-fPIC", "-shared", str(leak_c), "-o", str(leak_so)], check=True)
        with self.assertRaisesRegex(ValueError, r"leaked into exported \.dynsym"):
            check_linux_elf_abi(ELF64Image(leak_so), "libleak.so")

    def test_built_workspace_linux_binaries_if_present(self) -> None:
        candidates = [
            ROOT / "bin/starvejit",
            ROOT / "lib/libstarvejit.so",
            ROOT / "lib/libstarvejit_dst.so",
            ROOT / "lib/StarveJIT/starvejit-reporter",
        ]
        checked = 0
        for path in candidates:
            if path.is_file():
                max_ver = check_linux_elf_abi(ELF64Image(path), path.name)
                self.assertLessEqual(max_ver, (2, 29))
                checked += 1
        if checked:
            self.assertGreaterEqual(checked, 1)


if __name__ == "__main__":
    unittest.main()
