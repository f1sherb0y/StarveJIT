"""Compare packaged Windows and Linux images with their symbolized build inputs."""
from __future__ import annotations

import argparse
from pathlib import Path
import sys
import tarfile
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))

from tools.dst_build.pe_elf import ELF64Image, PE64Image
from tools.release.publish_workshop import parse_modinfo_version, validate_content_dir
from tools.release.reporter_symbols import generate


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
    if before.is_pe:
        if (before.ep, before.data_dirs, before.iat_map()) != (after.ep, after.data_dirs, after.iat_map()):
            raise ValueError(f"{shipped}: Windows entry point, directories or imports changed")
    elif before.load_segments != after.load_segments or before.build_id != after.build_id:
        raise ValueError(f"{shipped}: ELF load segments or build ID changed")

    if source.suffix in (".dll", ".so"):
        with tempfile.TemporaryDirectory() as tmp:
            sym = Path(tmp) / "module.sym"
            generate(source, sym, image=shipped)
            code_id = f"{after.ts:08X}{after.img_sz:x}" if after.is_pe else after.build_id
            if sym.read_text().splitlines()[1] != f"INFO CODE_ID {code_id} {shipped.name}":
                raise ValueError(f"{shipped}: crash code ID mismatch")
    print(f"PASS {shipped.name}: {len(before.data)} -> {len(after.data)} bytes")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("release", type=Path)
    parser.add_argument("workshop", type=Path)
    parser.add_argument("--linux-dir", type=Path, default=ROOT / "lib")
    args = parser.parse_args()
    version = parse_modinfo_version(ROOT / "workshop/modinfo.lua")
    validate_content_dir(args.workshop, version)
    prefix = f"StarveJIT-v{version}"
    win, linux = f"{prefix}-win64-dst", f"{prefix}-linux-x64-dst-server"
    with zipfile.ZipFile(args.release / f"{win}.zip") as archive:
        for name in ("dbghelp.dll", "StarveJIT/StarveJITReporter.exe"):
            check_image(ROOT / "lib/win64" / name, args.workshop / "bin64" / name,
                        archive.read(f"{win}/{name}"))
    with tarfile.open(args.release / f"{linux}.tar.gz") as archive:
        for name in ("libstarvejit.so", "libstarvejit_dst.so", "StarveJIT/starvejit-reporter"):
            with archive.extractfile(f"{linux}/{name}") as member:
                check_image(args.linux_dir / name, args.workshop / "linux64" / name, member.read())


if __name__ == "__main__":
    main()
