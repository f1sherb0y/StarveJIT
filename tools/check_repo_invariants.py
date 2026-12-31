#!/usr/bin/env python3
"""Static repository invariant checks for StarveJIT.

Enforces:
  1. Strict CRLF line endings, no UTF-8 BOM, and ASCII-only CMD launcher on all
     three Windows .bat scripts (install, uninstall, diagnose).
  2. ASCII-only, BOM-free tools/install.ps1 ("irm ... | iex" cannot parse a
     BOM), and a UTF-8 BOM on PowerShell files containing non-ASCII text
     (required by Windows PowerShell 5.1).
  3. Consistent release version across Workshop metadata, VM sources, Crash
     Reporter headers, diagnose.bat, CHANGELOG.md, and REQUIREMENTS.md.
  4. Dynamic version resolution (no hardcoded VERSION="vX.Y.Z") in
     tools/release/package_release.sh.
  5. Steam Workshop BBCode description rules on workshop/description_*.txt:
     no [code]/[/code] tags (Steam renders them as full-width block boxes)
     and UTF-8 size <= 8,000 bytes (Steam's k_EResultInvalidParam cap).
  6. Modularity budgets: every StarveJIT-owned source/script/test file is
     <= 3,000 lines (zero allowlist), and every non-allowlisted StarveJIT
     directory contains <= 18 direct tracked files.
"""

from collections import Counter
import os
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
UTF8_BOM = b"\xef\xbb\xbf"
WORKSHOP_DESC_MAX_BYTES = 8000
MODULARITY_MAX_FILE_LINES = 3000
MODULARITY_MAX_DIR_FILES = 18
MODULARITY_CODE_EXTS = {
    ".c",
    ".h",
    ".cpp",
    ".hpp",
    ".inc",
    ".py",
    ".lua",
    ".sh",
    ".ps1",
    ".bat",
}
MODULARITY_SKIP_DIRS = {
    ".git",
    "build",
    "bin",
    "lib",
    "obj",
    "dist",
    "pgo_out",
    "__pycache__",
}
MODULARITY_DIR_ALLOWLIST = {
    "dst/opt/linux",
    "tests/c_api/dst_linux",
    "tests/c_api/vm",
    "tests/conformance/rounds",
}
MODULARITY_UPSTREAM_DIRS = {
    "vm/src",
    "vm/src/jit",
    "vm/src/host",
    "vm/doc",
}


def check_bat_files(errors):
    bat_specs = [
        ("dst/scripts/starvejit-dst-win64-install.bat", None),
        ("dst/scripts/starvejit-dst-win64-uninstall.bat", None),
        ("dst/scripts/starvejit-dst-win64-diagnose.bat", b"#__STARVEJIT_PS__"),
    ]
    for rel, launcher_delim in bat_specs:
        path = ROOT / rel
        if not path.is_file():
            errors.append(f"Missing batch file: {rel}")
            continue
        raw = path.read_bytes()
        if raw.startswith(UTF8_BOM):
            errors.append(f"{rel}: must not have a UTF-8 BOM (breaks cmd.exe)")
        stripped = raw.replace(b"\r\n", b"")
        bare_lf = stripped.count(b"\n")
        bare_cr = stripped.count(b"\r")
        if bare_lf or bare_cr:
            errors.append(
                f"{rel}: must use strict CRLF line endings (bare_lf={bare_lf}, bare_cr={bare_cr})"
            )
        if launcher_delim is None:
            non_ascii = [(i + 1, ln) for i, ln in enumerate(raw.split(b"\r\n")) if any(b >= 128 for b in ln)]
            if non_ascii:
                first_ln = non_ascii[0][0]
                errors.append(f"{rel}: must be strictly ASCII-only (non-ASCII on line {first_ln})")
        else:
            idx = raw.find(launcher_delim)
            if idx < 0:
                errors.append(f"{rel}: missing PowerShell delimiter {launcher_delim.decode()}")
                continue
            launcher = raw[: idx + len(launcher_delim)]
            non_ascii = [
                i + 1 for i, ln in enumerate(launcher.split(b"\r\n")) if any(b >= 128 for b in ln)
            ]
            if non_ascii:
                errors.append(
                    f"{rel}: CMD launcher before {launcher_delim.decode()} must be ASCII-only "
                    f"(non-ASCII on line {non_ascii[0]})"
                )
            try:
                raw.decode("utf-8")
            except UnicodeDecodeError as exc:
                errors.append(f"{rel}: invalid UTF-8 payload: {exc}")


def check_ps1_encoding(errors):
    online, local = "tools/install.ps1", "tests/dst/test_win64_setup.ps1"
    for rel in (online, local):
        path = ROOT / rel
        if not path.is_file():
            errors.append(f"Missing PowerShell file: {rel}")
            continue
        raw = path.read_bytes()
        if rel == online:
            if not raw.isascii():
                errors.append(f"{rel}: must be ASCII-only without a BOM (irm | iex cannot parse a BOM)")
            continue
        if not raw.startswith(UTF8_BOM):
            errors.append(f"{rel}: must start with UTF-8 BOM for Windows PowerShell 5.1")
        try:
            raw.decode("utf-8-sig")
        except UnicodeDecodeError as exc:
            errors.append(f"{rel}: invalid UTF-8 encoding: {exc}")


def check_versions(errors):
    modinfo_path = ROOT / "workshop/modinfo.lua"
    modinfo_text = modinfo_path.read_text(encoding="utf-8")
    m = re.search(r'(?m)^version\s*=\s*"([^"]+)"', modinfo_text)
    if not m:
        errors.append("workshop/modinfo.lua: could not parse version = \"X.Y.Z\"")
        return None
    ver = m.group(1)
    if not re.fullmatch(r"\d+\.\d+\.\d+", ver):
        errors.append(f"workshop/modinfo.lua: unexpected version format {ver!r}")

    # All 4 localized banners in workshop/modinfo.lua must match `ver`.
    banners = re.findall(r"StarveJIT v(\d+\.\d+\.\d+)", modinfo_text)
    if len(banners) < 4 or any(b != ver for b in banners):
        errors.append(f"workshop/modinfo.lua: localized banners {banners} do not all match {ver}")

    checks = [
        ("vm/src/lib_jit.c", r'lua_pushliteral\(L,\s*"StarveJIT ([^"]+)"\)', True),
        ("vm/src/luajit.c", r'fputs\("StarveJIT (\d+\.\d+\.\d+) ', True),
        ("vm/src/host/buildvm.c", r'version == \\"StarveJIT ([^"\\]+)\\"', True),
        # jit/vmdef.lua is generated out-of-tree under build/vm/<target>/jit/vmdef.lua
        # (or vm/src/jit/vmdef.lua for standalone make -C vm/src): check any present copy.
        ("build/vm/linux/jit/vmdef.lua", r'version == "StarveJIT ([^"]+)"', False),
        ("build/vm/win64/jit/vmdef.lua", r'version == "StarveJIT ([^"]+)"', False),
        ("vm/src/jit/vmdef.lua", r'version == "StarveJIT ([^"]+)"', False),
        ("dst/telemetry/sj_reporter_linux.h", r'(?m)^#define\s+SJ_ENGINE_VERSION\s+"([^"]+)"', True),
        ("dst/telemetry/sj_reporter_win64.h", r'(?m)^#define\s+SJ_ENGINE_VERSION\s+"([^"]+)"', True),
        ("dst/plugins/01_fs_discovery.inc", r'(?m)^#define\s+SJ_ENGINE_VERSION\s+"([^"]+)"', True),
        ("dst/scripts/starvejit-dst-win64-diagnose.bat", r"sentry_client=starvejit-diagnose/(\d+\.\d+\.\d+)", True),
        ("dst/scripts/starvejit-dst-win64-diagnose.bat", r'"release":"starvejit@(\d+\.\d+\.\d+)"', True),
        ("dst/scripts/starvejit-dst-win64-diagnose.bat", r"(?m)^\$SJ_RELEASE\s*=\s*'(\d+\.\d+\.\d+)'", True),
        ("CHANGELOG.md", r"(?m)^## \[(\d+\.\d+\.\d+)\]", True),
        ("REQUIREMENTS.md", r"\*\*StarveJIT (\d+\.\d+\.\d+) for DST build", True),
        ("workshop/README.txt", r"(?m)^StarveJIT v(\d+\.\d+\.\d+)", True),
        ("workshop/modinfo_chs.lua", r"StarveJIT v(\d+\.\d+\.\d+)", True),
        ("workshop/modinfo_cht.lua", r"StarveJIT v(\d+\.\d+\.\d+)", True),
        ("workshop/description_en.txt", r"\[b\]v(\d+\.\d+\.\d+)\b", True),
        ("workshop/description_zh.txt", r"\[b\]v(\d+\.\d+\.\d+)\b", True),
        ("workshop/description_zht.txt", r"\[b\]v(\d+\.\d+\.\d+)\b", True),
        ("workshop/description_ko.txt", r"\[b\]v(\d+\.\d+\.\d+)\b", True),
    ]
    for rel, pattern, required in checks:
        path = ROOT / rel
        if not path.is_file():
            if required:
                errors.append(f"Missing versioned file: {rel}")
            continue
        txt = path.read_text(encoding="utf-8")
        hit = re.search(pattern, txt)
        if not hit:
            errors.append(f"{rel}: version pattern not found ({pattern})")
        elif hit.group(1) != ver:
            errors.append(f"{rel}: version {hit.group(1)!r} != workshop/modinfo.lua {ver!r}")

    # tools/release/package_release.sh must resolve VERSION dynamically from workshop/modinfo.lua
    pkg_rel = "tools/release/package_release.sh"
    pkg_txt = (ROOT / pkg_rel).read_text(encoding="utf-8")
    if re.search(r'(?m)^VERSION="v\d+\.\d+\.\d+"', pkg_txt):
        errors.append(f"{pkg_rel}: must not hardcode VERSION=\"vX.Y.Z\"")
    if "workshop/modinfo.lua" not in pkg_txt:
        errors.append(f"{pkg_rel}: must read default VERSION from workshop/modinfo.lua")

    return ver


def check_workshop_descriptions(errors):
    workshop_dir = ROOT / "workshop"
    desc_files = sorted(workshop_dir.glob("description_*.txt"))
    required = {
        workshop_dir / "description_zh.txt",
        workshop_dir / "description_en.txt",
        workshop_dir / "description_zht.txt",
        workshop_dir / "description_ko.txt",
    }
    for req in sorted(required):
        if not req.is_file():
            errors.append(f"Missing Workshop description file: {req.relative_to(ROOT)}")
    for path in desc_files:
        rel = path.relative_to(ROOT)
        raw = path.read_bytes()
        try:
            text = raw.decode("utf-8")
        except UnicodeDecodeError as exc:
            errors.append(f"{rel}: invalid UTF-8 encoding: {exc}")
            continue
        if len(raw) > WORKSHOP_DESC_MAX_BYTES:
            errors.append(
                f"{rel}: UTF-8 byte length {len(raw)} exceeds Steam Workshop "
                f"{WORKSHOP_DESC_MAX_BYTES}-byte limit"
            )
        hit = re.search(r"\[/?code\]", text, re.IGNORECASE)
        if hit:
            line_no = text[: hit.start()].count("\n") + 1
            errors.append(
                f"{rel}:{line_no}: forbidden {hit.group(0)} tag "
                "(Steam Workshop renders [code] as full-width block boxes; use plain text or [b]...[/b])"
            )


def _list_repo_files():
    try:
        res = subprocess.run(
            ["git", "ls-files", "-z"],
            cwd=ROOT,
            capture_output=True,
            check=True,
        )
        rels = [
            raw.decode("utf-8")
            for raw in res.stdout.split(b"\0")
            if raw
        ]
        return sorted(rel for rel in rels if (ROOT / rel).is_file())
    except (OSError, subprocess.CalledProcessError):
        rels = []
        for dirpath, dirnames, filenames in os.walk(ROOT):
            dirnames[:] = sorted(d for d in dirnames if d not in MODULARITY_SKIP_DIRS)
            base = Path(dirpath)
            for fn in sorted(filenames):
                p = base / fn
                if p.is_file():
                    rels.append(p.relative_to(ROOT).as_posix())
        return sorted(rels)


def _is_upstream_code_file(rel):
    if rel.startswith(("tests/upstream/", "vm/doc/")):
        return True
    if rel.startswith("vm/src/"):
        sub = rel[len("vm/src/") :]
        if sub.startswith(("cvm/", "mjit/", "profiler/", "luac51/")):
            return False
        name = Path(sub).name
        if name.startswith(("sj_", "lj_mjit")):
            return False
        return True
    return False


def _is_upstream_dir(dir_rel):
    if dir_rel == "tests/upstream" or dir_rel.startswith("tests/upstream/"):
        return True
    return dir_rel in MODULARITY_UPSTREAM_DIRS


def check_modularity_budgets(errors):
    rels = _list_repo_files()
    checked_files = 0
    max_lines = 0
    max_file = ""
    dir_counts = Counter()

    for rel in rels:
        p = ROOT / rel
        parent = Path(rel).parent.as_posix()
        dir_counts[parent] += 1

        if p.suffix.lower() not in MODULARITY_CODE_EXTS:
            continue
        if _is_upstream_code_file(rel):
            continue

        with p.open("rb") as fh:
            nlines = sum(1 for _ in fh)
        checked_files += 1
        if nlines > max_lines:
            max_lines = nlines
            max_file = rel
        if nlines > MODULARITY_MAX_FILE_LINES:
            errors.append(
                f"{rel}: {nlines} lines exceeds {MODULARITY_MAX_FILE_LINES}-line "
                f"modularity budget (split into focused slices/modules)"
            )

    for dir_rel, count in sorted(dir_counts.items()):
        if count <= MODULARITY_MAX_DIR_FILES:
            continue
        if _is_upstream_dir(dir_rel) or dir_rel in MODULARITY_DIR_ALLOWLIST:
            continue
        errors.append(
            f"{dir_rel}/: {count} direct tracked files exceeds "
            f"{MODULARITY_MAX_DIR_FILES}-file directory budget (group into subdirectories)"
        )

    return checked_files, max_lines, max_file


def check_active_dst_build(errors):
    sys.path.insert(0, str(ROOT))
    from tools.dst_build.codegen import check_active_build_drift
    from tools.dst_build.schema import load_active_build

    bundle = load_active_build(repo=ROOT)
    for msg in check_active_build_drift(bundle, repo=ROOT):
        errors.append(f"DST build {bundle.build_id} drift: {msg}")
    return bundle.build_id


KB_EXPECTED_SLICES = (
    "01_dst_lua51_and_mod_compat.md",
    "02_vm_jit_mjit_gc_seh.md",
    "03_dst_engine_physics_rm3.md",
    "04_client_render_pacing_ui.md",
    "05_builds_steam_reporter_release.md",
)
KB_PATH_RE = re.compile(r"`((?:tests|vm|dst|tools|workshop|docs)/[A-Za-z0-9_./-]+)`")


def check_knowledge_base(errors):
    kb_dir = ROOT / "docs/knowledge_base"
    readme = kb_dir / "README.md"
    if not readme.is_file():
        errors.append("Missing knowledge base index: docs/knowledge_base/README.md")
        return 0
    readme_txt = readme.read_text(encoding="utf-8")
    for name in KB_EXPECTED_SLICES:
        slice_path = kb_dir / name
        if not slice_path.is_file():
            errors.append(f"Missing knowledge base slice: docs/knowledge_base/{name}")
        elif name not in readme_txt:
            errors.append(f"docs/knowledge_base/README.md: missing link/reference to {name}")

    verified_paths = 0
    for md in sorted(kb_dir.glob("*.md")):
        rel_md = md.relative_to(ROOT).as_posix()
        txt = md.read_text(encoding="utf-8")
        test_refs = 0
        for m in KB_PATH_RE.finditer(txt):
            cited = m.group(1).rstrip("/")
            if any(tok in cited for tok in ("*", "<", "{", "..")):
                continue
            verified_paths += 1
            if cited.startswith("tests/"):
                test_refs += 1
            if not (ROOT / cited).exists():
                errors.append(f"{rel_md}: cited repository path does not exist: `{cited}`")
        if md.name in KB_EXPECTED_SLICES and test_refs == 0:
            errors.append(f"{rel_md}: must cite existing regression tests under `tests/...`")
    return verified_paths


def check_win64_gui_steam_guard(errors):
    guard_rel = "tests/dst_gameplay/win64_gui/steam_launch_guard.ps1"
    guard_path = ROOT / guard_rel
    if not guard_path.is_file():
        errors.append(f"Missing Win64 GUI Steam launch guard: {guard_rel}")
        return 0
    raw_guard = guard_path.read_bytes()
    if not raw_guard.isascii() or raw_guard.startswith(UTF8_BOM):
        errors.append(f"{guard_rel}: must be pure ASCII without BOM")

    checked = 0
    gameplay_dir = ROOT / "tests/dst_gameplay"
    for ps1 in sorted(gameplay_dir.rglob("*.ps1")):
        rel = ps1.relative_to(ROOT).as_posix()
        if rel == guard_rel:
            continue
        txt = ps1.read_text(encoding="utf-8", errors="replace")
        if "dontstarve_steam_x64" not in txt:
            continue
        checked += 1
        for tok in ("steam_launch_guard.ps1", "Initialize-SjWin64GuiLaunch", "Wait-SjWin64GuiClient"):
            if tok not in txt:
                errors.append(
                    f"{rel}: Win64 GUI client launcher must use `{tok}` from `{guard_rel}` "
                    "to prevent/auto-dismiss Steam 'Launch Game with custom arguments' modals"
                )
    if checked == 0:
        errors.append("check_win64_gui_steam_guard: expected >= 1 Win64 GUI .ps1 launcher under tests/dst_gameplay/")
    return checked


def main():
    errors = []
    check_bat_files(errors)
    check_ps1_encoding(errors)
    gui_guarded = check_win64_gui_steam_guard(errors)
    ver = check_versions(errors)
    check_workshop_descriptions(errors)
    dst_build = check_active_dst_build(errors)
    kb_paths = check_knowledge_base(errors)
    checked_files, max_lines, _ = check_modularity_budgets(errors)
    if errors:
        for err in errors:
            print(f"[FAIL] {err}", file=sys.stderr)
        sys.exit(1)
    print(
        f"[OK] All repo invariants passed "
        f"(version={ver}, dst_build={dst_build}, 3 .bat strict CRLF/ASCII-launcher, install.ps1 ASCII/no BOM, "
        f"dynamic package_release.sh, {gui_guarded} Win64 GUI scripts Steam-modal-guarded, "
        f"Workshop descriptions <= {WORKSHOP_DESC_MAX_BYTES}B & zero [code] tags, "
        f"knowledge_base={len(KB_EXPECTED_SLICES)} slices/{kb_paths} verified paths, "
        f"modularity: max {max_lines}/{MODULARITY_MAX_FILE_LINES}L across {checked_files} files & "
        f"dir <= {MODULARITY_MAX_DIR_FILES} files)"
    )


if __name__ == "__main__":
    main()
