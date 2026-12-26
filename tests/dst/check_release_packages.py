"""Compare packaged Windows and Linux images with their symbolized build inputs and enforce ELF glibc <= 2.29 ABI."""
from __future__ import annotations

import argparse
from pathlib import Path
import sys
import tarfile
import tempfile
from typing import Tuple
import zipfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))

from tools.dst_build.pe_elf import ELF64Image, PE64Image
from tools.release.publish_workshop import parse_modinfo_version, validate_content_dir
from tools.release.reporter_symbols import generate

MAX_LINUX_GLIBC_VERSION: Tuple[int, ...] = (2, 29)
MAX_LINUX_GCC_VERSION: Tuple[int, ...] = (4, 3, 0)

ALLOWED_LINUX_NEEDED = frozenset({
    "libc.so.6",
    "libm.so.6",
    "libdl.so.2",
    "libpthread.so.0",
    "libgcc_s.so.1",
    "ld-linux-x86-64.so.2",
    "libstarvejit.so",
})

DL_REQUIRED_SYMS = frozenset({
    "dlopen",
    "dlsym",
    "dlclose",
    "dlerror",
    "dladdr",
    "dlvsym",
    "dladdr1",
    "dlinfo",
    "dlmopen",
})

LIBPTHREAD_REQUIRED_SYMS = frozenset({
    "pthread_create",
    "pthread_join",
    "pthread_detach",
    "pthread_once",
    "pthread_getname_np",
    "pthread_setname_np",
    "pthread_key_create",
    "pthread_key_delete",
    "pthread_getspecific",
    "pthread_setspecific",
    "pthread_mutex_trylock",
    "pthread_mutex_timedlock",
    "pthread_mutexattr_init",
    "pthread_mutexattr_destroy",
    "pthread_mutexattr_settype",
    "pthread_sigmask",
    "pthread_kill",
    "sem_init",
    "sem_destroy",
    "sem_wait",
    "sem_trywait",
    "sem_timedwait",
    "sem_post",
})


def _parse_version_tuple(ver_name: str, prefix: str, label: str) -> Tuple[int, ...]:
    tail = ver_name[len(prefix):]
    if not tail or not all(part.isdigit() for part in tail.split(".")):
        raise ValueError(f"{label}: malformed symbol version {ver_name!r}")
    return tuple(int(part) for part in tail.split("."))


def _fmt_ver(prefix: str, ver: Tuple[int, ...]) -> str:
    return f"{prefix}{'.'.join(str(x) for x in ver)}"


def check_linux_elf_abi(
    image: ELF64Image,
    label: str = "",
    *,
    max_glibc: Tuple[int, ...] = MAX_LINUX_GLIBC_VERSION,
    max_gcc: Tuple[int, ...] = MAX_LINUX_GCC_VERSION,
) -> Tuple[int, ...]:
    """Enforce Linux x86-64 glibc <= 2.29, no dynamic libstdc++, and pre-2.34 libdl/libpthread DT_NEEDED."""
    tag = label or str(image.path)
    needed = image.needed_libs()
    if "libc.so.6" not in needed:
        raise ValueError(f"{tag}: missing DT_NEEDED libc.so.6 (needed={needed})")
    for soname in needed:
        if soname.startswith("libstdc++"):
            raise ValueError(f"{tag}: forbidden dynamic C++ runtime dependency DT_NEEDED {soname!r}")
        if soname not in ALLOWED_LINUX_NEEDED:
            raise ValueError(f"{tag}: unexpected DT_NEEDED library {soname!r}")

    verneeds = image.verneed_entries()
    if not verneeds:
        raise ValueError(f"{tag}: missing .gnu.version_r VERNEED entries")

    highest_glibc: Tuple[int, ...] = (0, 0)
    for vn_file, ver_name, _, _ in verneeds:
        if ver_name.startswith(("GLIBCXX_", "CXXABI_")):
            raise ValueError(f"{tag}: forbidden C++ ABI version requirement {ver_name} (from {vn_file})")
        if ver_name == "GLIBC_PRIVATE":
            raise ValueError(f"{tag}: forbidden GLIBC_PRIVATE requirement (from {vn_file})")
        if ver_name.startswith("GLIBC_"):
            ver = _parse_version_tuple(ver_name, "GLIBC_", tag)
            if ver > max_glibc:
                raise ValueError(
                    f"{tag}: VERNEED {ver_name} (from {vn_file}) exceeds {_fmt_ver('GLIBC_', max_glibc)}"
                )
            if ver > highest_glibc:
                highest_glibc = ver
        elif ver_name.startswith("GCC_"):
            ver = _parse_version_tuple(ver_name, "GCC_", tag)
            if ver > max_gcc:
                raise ValueError(
                    f"{tag}: VERNEED {ver_name} (from {vn_file}) exceeds {_fmt_ver('GCC_', max_gcc)}"
                )
        else:
            raise ValueError(f"{tag}: unexpected VERNEED version {ver_name!r} (from {vn_file})")

    dynsyms = image.dynsym_versions()
    if not dynsyms:
        raise ValueError(f"{tag}: empty .dynsym table")

    needed_set = set(needed)
    missing_dl_syms = []
    missing_pthread_syms = []
    for sym_name, ver_name, ver_file, is_undef, _, _ in dynsyms:
        if sym_name.startswith("__isoc23_"):
            raise ValueError(f"{tag}: forbidden C23 symbol {sym_name} ({ver_name or 'unversioned'})")
        if not is_undef and (sym_name.startswith("__wrap_") or sym_name == "__libc_single_threaded"):
            raise ValueError(f"{tag}: compat symbol {sym_name!r} leaked into exported .dynsym")
        if ver_name:
            if ver_name.startswith(("GLIBCXX_", "CXXABI_")):
                raise ValueError(f"{tag}: symbol {sym_name}@{ver_name} requires dynamic C++ runtime")
            if ver_name == "GLIBC_PRIVATE":
                raise ValueError(f"{tag}: symbol {sym_name}@GLIBC_PRIVATE is forbidden")
            if ver_name.startswith("GLIBC_"):
                ver = _parse_version_tuple(ver_name, "GLIBC_", tag)
                if ver > max_glibc:
                    src = f" ({ver_file})" if ver_file else ""
                    raise ValueError(
                        f"{tag}: symbol {sym_name}@{ver_name}{src} exceeds {_fmt_ver('GLIBC_', max_glibc)}"
                    )
                if ver > highest_glibc:
                    highest_glibc = ver
            elif ver_name.startswith("GCC_"):
                ver = _parse_version_tuple(ver_name, "GCC_", tag)
                if ver > max_gcc:
                    raise ValueError(
                        f"{tag}: symbol {sym_name}@{ver_name} exceeds {_fmt_ver('GCC_', max_gcc)}"
                    )
            else:
                raise ValueError(f"{tag}: symbol {sym_name} has unexpected version {ver_name!r}")
        if is_undef:
            if sym_name in DL_REQUIRED_SYMS and "libdl.so.2" not in needed_set:
                missing_dl_syms.append(sym_name)
            if sym_name in LIBPTHREAD_REQUIRED_SYMS and "libpthread.so.0" not in needed_set:
                missing_pthread_syms.append(sym_name)

    if missing_dl_syms:
        raise ValueError(
            f"{tag}: imports {sorted(set(missing_dl_syms))} without DT_NEEDED libdl.so.2 (breaks glibc <= 2.33)"
        )
    if missing_pthread_syms:
        raise ValueError(
            f"{tag}: imports {sorted(set(missing_pthread_syms))} without DT_NEEDED libpthread.so.0 (breaks glibc <= 2.33)"
        )
    return highest_glibc


def runtime_sections(image):
    # ELF metadata has no load address. MinGW's long DWARF section names use
    # COFF string offsets. CodeView's raw file pointer moves when headers shrink.
    return {
        name: (address, size, image.data[offset:offset + min(size, raw)])
        for name, (address, size, offset, raw) in image.sec_map.items()
        if address and not name.startswith("/") and name != ".buildid"
    }


def check_image(source: Path, shipped: Path, archived: bytes) -> None:
    reader = PE64Image if source.suffix in (".exe", ".dll") else ELF64Image
    before, after = reader(source), reader(shipped)
    if after.data != archived or len(after.data) >= len(before.data):
        raise ValueError(f"{shipped}: packages differ or no size reduction")
    if runtime_sections(before) != runtime_sections(after):
        raise ValueError(f"{shipped}: runtime section layout or contents changed")
    abi_note = ""
    if before.is_pe:
        if (before.ep, before.data_dirs, before.iat_map()) != (after.ep, after.data_dirs, after.iat_map()):
            raise ValueError(f"{shipped}: Windows entry point, directories or imports changed")
    else:
        if before.load_segments != after.load_segments or before.build_id != after.build_id:
            raise ValueError(f"{shipped}: ELF load segments or build ID changed")
        check_linux_elf_abi(before, f"source:{source.name}")
        max_ver = check_linux_elf_abi(after, f"shipped:{shipped}")
        abi_note = f" (max {_fmt_ver('GLIBC_', max_ver)})"

    if source.suffix in (".dll", ".so"):
        with tempfile.TemporaryDirectory() as tmp:
            sym = Path(tmp) / "module.sym"
            generate(source, sym, image=shipped)
            code_id = f"{after.ts:08X}{after.img_sz:x}" if after.is_pe else after.build_id
            if sym.read_text().splitlines()[1] != f"INFO CODE_ID {code_id} {shipped.name}":
                raise ValueError(f"{shipped}: crash code ID mismatch")
    print(f"PASS {shipped.name}: {len(before.data)} -> {len(after.data)} bytes{abi_note}")


def check_tools_archive(tools_tar: Path, tools_prefix: str, source_bin: Path, shipped_vm_so: Path) -> None:
    if not source_bin.is_file():
        raise ValueError(f"{source_bin}: missing built standalone Linux CLI binary")
    src_cli = ELF64Image(source_bin)
    check_linux_elf_abi(src_cli, f"source:{source_bin.name}")

    with tarfile.open(tools_tar) as archive, tempfile.TemporaryDirectory() as tmp:
        cli_bytes = archive.extractfile(f"{tools_prefix}/bin/starvejit").read()
        so_bytes = archive.extractfile(f"{tools_prefix}/lib/libstarvejit.so").read()

        if cli_bytes != src_cli.data:
            raise ValueError(f"{tools_tar}: {tools_prefix}/bin/starvejit differs from {source_bin}")
        if so_bytes != shipped_vm_so.read_bytes():
            raise ValueError(f"{tools_tar}: {tools_prefix}/lib/libstarvejit.so differs from {shipped_vm_so}")

        cli_tmp = Path(tmp) / "starvejit"
        so_tmp = Path(tmp) / "libstarvejit.so"
        cli_tmp.write_bytes(cli_bytes)
        so_tmp.write_bytes(so_bytes)
        cli_max = check_linux_elf_abi(ELF64Image(cli_tmp), f"{tools_tar.name}:bin/starvejit")
        so_max = check_linux_elf_abi(ELF64Image(so_tmp), f"{tools_tar.name}:lib/libstarvejit.so")
        print(
            f"PASS {tools_prefix}: bin/starvejit ({len(cli_bytes)} bytes, max {_fmt_ver('GLIBC_', cli_max)}), "
            f"lib/libstarvejit.so ({len(so_bytes)} bytes, max {_fmt_ver('GLIBC_', so_max)})"
        )


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("release", type=Path)
    parser.add_argument("workshop", type=Path)
    parser.add_argument("--linux-dir", type=Path, default=ROOT / "lib")
    args = parser.parse_args()
    version = parse_modinfo_version(ROOT / "workshop/modinfo.lua")
    validate_content_dir(args.workshop, version)
    prefix = f"StarveJIT-v{version}"
    win, linux, tools = f"{prefix}-win64-dst", f"{prefix}-linux-x64-dst-server", f"{prefix}-linux-x64-tools"
    with zipfile.ZipFile(args.release / f"{win}.zip") as archive:
        for name in ("dbghelp.dll", "StarveJIT/StarveJITReporter.exe"):
            check_image(ROOT / "lib/win64" / name, args.workshop / "bin64" / name,
                        archive.read(f"{win}/{name}"))
    with tarfile.open(args.release / f"{linux}.tar.gz") as archive:
        for name in ("libstarvejit.so", "libstarvejit_dst.so", "StarveJIT/starvejit-reporter"):
            with archive.extractfile(f"{linux}/{name}") as member:
                check_image(args.linux_dir / name, args.workshop / "linux64" / name, member.read())
    source_bin = args.linux_dir / "starvejit"
    if not source_bin.is_file():
        source_bin = ROOT / "bin/starvejit"
    check_tools_archive(
        args.release / f"{tools}.tar.gz",
        tools,
        source_bin,
        args.workshop / "linux64/libstarvejit.so",
    )


if __name__ == "__main__":
    main()
