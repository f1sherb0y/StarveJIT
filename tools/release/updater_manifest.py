#!/usr/bin/env python3
"""Generate, sign, and verify StarveJIT native auto-updater release manifests.

Produces deterministic canonical UTF-8 LF JSON (`manifest.json`, <= 8 KiB)
matching `SjUpdaterManifest` in `dst/updater/sj_updater.h`, and signs/verifies
`manifest.json.minisig` with `/usr/bin/minisign`.

Subcommands:
  generate  Build `manifest.json` from `--workshop-dir` and/or `--release-dir`
            (auto-signing when `--sign-key` is supplied or default unencrypted
            `~/.config/starvejit/keys/updater_primary.key` is present).
  sign      Sign an existing `manifest.json` (supports interactive passphrase
            keys as well as unencrypted `-W` keys).
  verify    Verify `manifest.json` + `manifest.json.minisig` against
            `tools/release/updater_primary.pub` (or `updater_spare.pub`) via
            minisign AND verify all listed archive/file sizes and SHA-512s.
"""
from __future__ import annotations

import argparse
import base64
import gzip
import hashlib
import io
import json
from pathlib import Path
import re
import shutil
import stat
import tempfile
import zlib
import subprocess
import sys
import tarfile
from typing import Dict, List, Optional, Sequence, Tuple
import zipfile

SCRIPT_DIR = Path(__file__).resolve().parent
ROOT_DIR = SCRIPT_DIR.parents[1]

MANIFEST_SCHEMA = 1
MANIFEST_GAME = "dst"
MAX_MANIFEST_BYTES = 8192
# Worker download and native archive-reader limits.
MAX_ARCHIVE_BYTES = 32 << 20
MAX_ENTRY_BYTES = 32 << 20
MAX_TOTAL_BYTES = 64 << 20
SJ_UPDATER_MAX_BUILDS = 16

WIN64_REQUIRED_FILES: Tuple[str, ...] = (
    "dbghelp.dll",
    "StarveJIT/StarveJITReporter.exe",
    "StarveJIT/dsn.txt",
    "StarveJIT/reporter.version",
)

LINUX64_REQUIRED_FILES: Tuple[str, ...] = (
    "libstarvejit.so",
    "libstarvejit_dst.so",
    "StarveJIT/starvejit-reporter",
    "StarveJIT/dsn.txt",
    "StarveJIT/reporter.version",
)

DEFAULT_PRIMARY_PUB = SCRIPT_DIR / "updater_primary.pub"
DEFAULT_SPARE_PUB = SCRIPT_DIR / "updater_spare.pub"

SHA512_HEX_RE = re.compile(r"^[0-9a-f]{128}$")
# sj_updater_verify_and_parse_manifest requires exactly this prefix and the version.
TRUSTED_COMMENT_PREFIX = "starvejit:dst:x64:"


class ManifestError(ValueError):
    """Raised on manifest generation, signing, or verification failure."""


def resolve_minisign_bin(explicit: Optional[str] = None) -> str:
    if explicit:
        return explicit
    if Path("/usr/bin/minisign").is_file():
        return "/usr/bin/minisign"
    found = shutil.which("minisign")
    if found:
        return found
    raise ManifestError("minisign binary not found (expected /usr/bin/minisign)")


def default_sign_key_path() -> Path:
    return Path.home() / ".config" / "starvejit" / "keys" / "updater_primary.key"


def is_valid_semver(ver: str) -> bool:
    if not isinstance(ver, str) or not ver or len(ver) >= 32:
        return False
    parts = ver.split(".")
    if len(parts) != 3:
        return False
    for part in parts:
        if not re.fullmatch(r"[0-9]{1,9}", part):
            return False
        if len(part) > 1 and part[0] == "0":
            return False
    return True


def normalize_version(ver: str) -> str:
    clean = ver.removeprefix("v") if isinstance(ver, str) else ver
    if not is_valid_semver(clean):
        raise ManifestError(f"Invalid X.Y.Z semantic version: {ver!r}")
    return clean


def read_default_version(modinfo_path: Optional[Path] = None) -> str:
    path = modinfo_path or (ROOT_DIR / "workshop" / "modinfo.lua")
    if not path.is_file():
        raise ManifestError(f"Missing modinfo.lua: {path}")
    text = path.read_text(encoding="utf-8")
    m = re.search(r'(?m)^version\s*=\s*"([^"]+)"', text)
    if not m:
        raise ManifestError(f"Could not parse version from {path}")
    return normalize_version(m.group(1))


def read_default_supported_builds(active_build_json: Optional[Path] = None) -> List[str]:
    path = active_build_json or (ROOT_DIR / "dst" / "builds" / "active_build.json")
    if not path.is_file():
        raise ManifestError(f"Missing active_build.json: {path}")
    cfg = json.loads(path.read_text(encoding="utf-8"))
    if not isinstance(cfg, dict) or not isinstance(cfg.get("compatibility_builds"), list):
        raise ManifestError(f"Invalid build configuration: {path}")
    builds = [cfg.get("active_build"), *cfg["compatibility_builds"]]
    validate_supported_builds(builds)
    return builds


def validate_supported_builds(builds: Sequence[str]) -> None:
    if not builds or len(builds) > SJ_UPDATER_MAX_BUILDS:
        raise ManifestError(
            f"supported_builds count {len(builds)} out of range 1..{SJ_UPDATER_MAX_BUILDS}"
        )
    for b in builds:
        if not isinstance(b, str) or not b or len(b) >= 16 or not b.isascii() or not b.isdigit():
            raise ManifestError(f"Invalid DST build ID in supported_builds: {b!r}")
    if len(set(builds)) != len(builds):
        raise ManifestError("Duplicate DST build ID")


def sha512_bytes(data: bytes) -> Tuple[int, str]:
    return len(data), hashlib.sha512(data).hexdigest().lower()


def sha512_file(path: Path) -> Tuple[int, str]:
    if not path.is_file():
        raise ManifestError(f"Missing file: {path}")
    h = hashlib.sha512()
    total = 0
    with path.open("rb") as fh:
        while True:
            chunk = fh.read(1 << 20)
            if not chunk:
                break
            total += len(chunk)
            h.update(chunk)
    return total, h.hexdigest().lower()


def collect_dir_files(base_dir: Path, required_rels: Sequence[str]) -> Dict[str, Dict[str, object]]:
    if not base_dir.is_dir():
        raise ManifestError(f"Directory not found: {base_dir}")
    out: Dict[str, Dict[str, object]] = {}
    for rel in required_rels:
        full = base_dir / rel
        if not full.is_file() or not full.resolve().is_relative_to(base_dir.resolve()):
            raise ManifestError(f"Missing required payload file: {full}")
        size, digest = sha512_file(full)
        if size <= 0:
            raise ManifestError(f"Required payload file is empty: {full}")
        out[rel] = {"size": size, "sha512": digest}
    return out


def _archive_entry(name: str, prefix: str, seen: set, size: int, total: int) -> int:
    parts = name.split("/")
    if (parts[0] != prefix or any(p in ("", ".", "..") or p.endswith((" ", ".")) for p in parts)
            or any(c in name for c in "\\:\0") or name.casefold() in seen):
        raise ManifestError(f"Unsafe or duplicate archive entry: {name!r}")
    seen.add(name.casefold())
    if not 0 <= size <= MAX_ENTRY_BYTES or total + size > MAX_TOTAL_BYTES:
        raise ManifestError(f"Archive exceeds native size limits at {name!r}")
    return total + size


def _check_archive(path: Path) -> None:
    if not path.is_file() or not 0 < path.stat().st_size <= MAX_ARCHIVE_BYTES:
        raise ManifestError(f"Missing, empty or oversized archive: {path}")


def collect_zip_files(
    zip_path: Path, prefix: str, required_rels: Sequence[str]
) -> Dict[str, Dict[str, object]]:
    _check_archive(zip_path)
    out = {}
    seen = set()
    total = 0
    try:
        with zipfile.ZipFile(zip_path) as zf:
            for item in zf.infolist():
                name = item.filename.removesuffix("/")
                total = _archive_entry(name, prefix, seen, item.file_size, total)
                kind = stat.S_IFMT(item.external_attr >> 16)
                if (item.orig_filename != item.filename or item.flag_bits & 1 or
                        item.compress_type not in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED) or
                        kind not in (0, stat.S_IFDIR if item.is_dir() else stat.S_IFREG)):
                    raise ManifestError(f"Unsupported ZIP entry: {name!r}")
                if item.is_dir():
                    continue
                data = zf.read(item)  # check CRCs even for installer and README
                rel = name[len(prefix) + 1:]
                if rel in required_rels:
                    size, digest = sha512_bytes(data)
                    if size <= 0 or size != item.file_size:
                        raise ManifestError(f"Invalid ZIP member: {name!r}")
                    out[rel] = {"size": size, "sha512": digest}
    except (zipfile.BadZipFile, OSError, EOFError, zlib.error, NotImplementedError) as exc:
        raise ManifestError(f"Corrupt ZIP archive {zip_path}: {exc}") from exc
    if set(required_rels) != out.keys():
        raise ManifestError(f"Archive {zip_path} missing required payloads")
    return out


def collect_targz_files(
    tar_path: Path, prefix: str, required_rels: Sequence[str]
) -> Dict[str, Dict[str, object]]:
    _check_archive(tar_path)
    out = {}
    seen = set()
    total = 0
    try:
        # Reading to gzip EOF checks the trailer, which tarfile alone may skip.
        max_tar = MAX_TOTAL_BYTES + (2 << 20)
        with gzip.open(tar_path, "rb") as gz:
            raw = gz.read(max_tar + 1)
        if len(raw) > max_tar or len(raw) % 512 or not raw.endswith(bytes(1024)):
            raise ManifestError(f"Invalid tar size or end blocks: {tar_path}")
        with tarfile.open(fileobj=io.BytesIO(raw), mode="r:") as tf:
            for item in tf:
                total = _archive_entry(item.name, prefix, seen, item.size, total)
                if item.isdir():
                    continue
                if not item.isfile() or item.issparse():
                    raise ManifestError(f"Unsupported tar entry: {item.name!r}")
                rel = item.name[len(prefix) + 1:]
                if rel in required_rels:
                    stream = tf.extractfile(item)
                    if stream is None or item.size == 0:
                        raise ManifestError(f"Invalid tar member: {item.name!r}")
                    with stream:
                        size, digest = sha512_bytes(stream.read())
                    out[rel] = {"size": size, "sha512": digest}
            if len(raw) - tf.offset < 1024 or any(raw[tf.offset:]):
                raise ManifestError(f"Invalid trailing tar data: {tar_path}")
    except (tarfile.TarError, OSError, EOFError, zlib.error) as exc:
        raise ManifestError(f"Corrupt tar.gz archive {tar_path}: {exc}") from exc
    if set(required_rels) != out.keys():
        raise ManifestError(f"Archive {tar_path} missing required payloads")
    return out


def _assert_files_equal(
    label: str,
    left: Dict[str, Dict[str, object]],
    right: Dict[str, Dict[str, object]],
) -> None:
    if left.keys() != right.keys():
        raise ManifestError(f"{label}: file list mismatch ({sorted(left)} vs {sorted(right)})")
    for rel, l_entry in left.items():
        r_entry = right[rel]
        if l_entry["size"] != r_entry["size"] or l_entry["sha512"] != r_entry["sha512"]:
            raise ManifestError(
                f"{label}: hash/size mismatch for {rel!r} "
                f"(workshop={l_entry['size']}/{str(l_entry['sha512'])[:16]}... vs "
                f"release={r_entry['size']}/{str(r_entry['sha512'])[:16]}...)"
            )


def serialize_manifest(manifest: Dict[str, object]) -> bytes:
    text = json.dumps(manifest, indent=2, ensure_ascii=True, sort_keys=True, allow_nan=False) + "\n"
    raw = text.encode("utf-8")
    if b"\r" in raw:
        raise ManifestError("Serialized manifest contains forbidden CR byte")
    if len(raw) > MAX_MANIFEST_BYTES:
        raise ManifestError(
            f"Serialized manifest size {len(raw)} exceeds {MAX_MANIFEST_BYTES}-byte limit"
        )
    return raw


def is_unencrypted_minisign_key(key_path: Path) -> bool:
    """Return True iff `key_path` is a minisign secret key with kdf_alg == 0x0000 (-W)."""
    try:
        lines = [ln.strip() for ln in key_path.read_text(encoding="utf-8").splitlines() if ln.strip()]
        if len(lines) < 2 or not lines[0].startswith("untrusted comment:"):
            return False
        raw = base64.b64decode(lines[1], validate=True)
        return len(raw) >= 6 and raw[:2] == b"Ed" and raw[2:4] == b"\x00\x00"
    except (OSError, ValueError):
        return False


def parse_pubkey_keyid_hex(pub_path: Path) -> Optional[str]:
    try:
        lines = [ln.strip() for ln in pub_path.read_text(encoding="utf-8").splitlines() if ln.strip()]
        b64 = lines[1] if len(lines) >= 2 and lines[0].startswith("untrusted comment:") else lines[0]
        raw = base64.b64decode(b64, validate=True)
        if len(raw) != 42 or raw[:2] != b"Ed":
            return None
        return raw[2:10].hex().upper()
    except (OSError, ValueError, IndexError):
        return None


def parse_minisig_info(sig_path: Path) -> Tuple[str, str]:
    """Return (keyid_hex_le, version) from a 4-line .minisig file."""
    if not sig_path.is_file():
        raise ManifestError(f"Missing signature file: {sig_path}")
    with sig_path.open("rb") as fh:
        raw = fh.read(4097)
    if len(raw) > 4096 or b"\0" in raw:
        raise ManifestError(f"Invalid minisign signature size or encoding: {sig_path}")
    try:
        raw_lines = raw.decode("utf-8").splitlines()
    except UnicodeDecodeError as exc:
        raise ManifestError(f"Invalid minisign signature encoding: {sig_path}") from exc
    if len(raw_lines) != 4:
        raise ManifestError(f"{sig_path}: expected 4 lines in minisig, got {len(raw_lines)}")
    if not raw_lines[0].startswith("untrusted comment:"):
        raise ManifestError(f"{sig_path}: missing untrusted comment header")
    try:
        sig_raw = base64.b64decode(raw_lines[1].strip(), validate=True)
        global_raw = base64.b64decode(raw_lines[3].strip(), validate=True)
    except ValueError as exc:
        raise ManifestError(f"{sig_path}: invalid base64 signature line: {exc}") from exc
    if len(sig_raw) != 74 or sig_raw[:2] not in (b"ED", b"Ed"):
        raise ManifestError(f"{sig_path}: invalid minisign payload signature header")
    if len(global_raw) != 64:
        raise ManifestError(f"{sig_path}: invalid minisign global signature length")
    prefix = f"trusted comment: {TRUSTED_COMMENT_PREFIX}"
    version = raw_lines[2][len(prefix):]
    if not raw_lines[2].startswith(prefix) or not is_valid_semver(version):
        raise ManifestError(f"{sig_path}: expected '{prefix}<version>'")
    return sig_raw[2:10].hex().upper(), version


def _read_manifest(manifest_path: Path) -> Dict[str, object]:
    if not manifest_path.is_file():
        raise ManifestError(f"Manifest not found: {manifest_path}")
    with manifest_path.open("rb") as fh:
        raw = fh.read(MAX_MANIFEST_BYTES + 1)
    if len(raw) > MAX_MANIFEST_BYTES:
        raise ManifestError(
            f"{manifest_path}: size {len(raw)} exceeds {MAX_MANIFEST_BYTES}-byte limit"
        )
    if b"\r" in raw:
        raise ManifestError(f"{manifest_path}: must use LF line endings without CR")
    try:
        text = raw.decode("utf-8")
        data = json.loads(text)
    except (ValueError, RecursionError) as exc:
        raise ManifestError(f"{manifest_path}: invalid UTF-8 JSON: {exc}") from exc

    manifest = validate_manifest_dict(data)
    # Re-encoding also rejects duplicate keys, escaped aliases and trailing junk.
    if serialize_manifest(manifest) != raw:
        raise ManifestError(f"{manifest_path}: expected canonical sorted JSON with a final LF")
    return manifest


def sign_manifest_file(
    manifest_path: Path,
    sign_key: Path,
    *,
    sig_path: Optional[Path] = None,
    version: Optional[str] = None,
    minisign_bin: Optional[str] = None,
    non_interactive: bool = False,
) -> Path:
    if not sign_key.is_file():
        raise ManifestError(f"Minisign secret key not found: {sign_key}")

    data = _read_manifest(manifest_path)
    ver = data["version"]
    if version is not None and normalize_version(version) != ver:
        raise ManifestError("Signing version does not match the manifest")

    unencrypted = is_unencrypted_minisign_key(sign_key)
    if non_interactive and not unencrypted:
        raise ManifestError(
            f"Secret key {sign_key} is passphrase-protected; run 'updater_manifest.py sign' interactively"
        )

    out_sig = sig_path or Path(str(manifest_path) + ".minisig")
    if out_sig.resolve() in (manifest_path.resolve(), sign_key.resolve()):
        raise ManifestError("Signature output must not overwrite an input")
    with tempfile.TemporaryDirectory(dir=out_sig.parent) as tmp:
        candidate = Path(tmp) / "manifest.json.minisig"
        trusted_comment = f"{TRUSTED_COMMENT_PREFIX}{ver}"
        cmd = [resolve_minisign_bin(minisign_bin), "-S", "-m", str(manifest_path),
               "-s", str(sign_key), "-x", str(candidate), "-t", trusted_comment]
        res = subprocess.run(cmd, stdin=subprocess.DEVNULL if unencrypted else None,
                             capture_output=unencrypted, timeout=30 if unencrypted else None)
        if res.returncode:
            raise ManifestError(f"minisign -S failed (rc={res.returncode})")
        keyid, signed_ver = parse_minisig_info(candidate)
        if signed_ver != ver:
            raise ManifestError("Unexpected minisign trusted comment")
        for pub in (DEFAULT_PRIMARY_PUB, DEFAULT_SPARE_PUB, sign_key.with_suffix(".pub")):
            if pub.is_file() and parse_pubkey_keyid_hex(pub) == keyid:
                _run_minisign_verify(manifest_path, candidate, pub, minisign_bin=minisign_bin)
                break
        candidate.replace(out_sig)
    return out_sig


def _run_minisign_verify(
    manifest_path: Path,
    sig_path: Path,
    pubkey_path: Path,
    *,
    minisign_bin: Optional[str] = None,
) -> None:
    cmd = [
        resolve_minisign_bin(minisign_bin),
        "-Vm",
        str(manifest_path),
        "-x",
        str(sig_path),
        "-p",
        str(pubkey_path),
    ]
    res = subprocess.run(
        cmd,
        stdin=subprocess.DEVNULL,
        capture_output=True,
        timeout=30,
        text=True,
        check=False,
    )
    if res.returncode != 0:
        detail = (res.stderr or res.stdout).strip()
        raise ManifestError(
            f"minisign signature verification failed against {pubkey_path.name}: {detail}"
        )


def validate_manifest_dict(data: object) -> Dict[str, object]:
    if not isinstance(data, dict):
        raise ManifestError("Manifest root must be a JSON object")
    if set(data) != {"schema", "game", "version", "supported_builds", "win64", "linux64"}:
        raise ManifestError("Unexpected or missing manifest fields")
    schema = data.get("schema")
    if type(schema) is not int or schema != MANIFEST_SCHEMA:
        raise ManifestError(f"Unsupported manifest schema: {schema!r} (expected {MANIFEST_SCHEMA})")
    if data.get("game") != MANIFEST_GAME:
        raise ManifestError(f"Unsupported manifest game: {data.get('game')!r} (expected 'dst')")
    ver = data.get("version")
    if not isinstance(ver, str) or not is_valid_semver(ver):
        raise ManifestError(f"Invalid manifest version: {ver!r}")
    builds = data.get("supported_builds")
    if not isinstance(builds, list):
        raise ManifestError("supported_builds must be a list")
    validate_supported_builds(builds)

    for plat_key, req_rels in (("win64", WIN64_REQUIRED_FILES), ("linux64", LINUX64_REQUIRED_FILES)):
        plat = data.get(plat_key)
        if not isinstance(plat, dict):
            raise ManifestError(f"Missing platform object: {plat_key}")
        if plat.keys() == {"archive", "archive_size", "archive_sha512", "files"}:
            suffix = "win64-dst.zip" if plat_key == "win64" else "linux-x64-dst-server.tar.gz"
            if plat["archive"] != f"StarveJIT-v{ver}-{suffix}":
                raise ManifestError(f"{plat_key}.archive is invalid for {ver}")
            arc_size = plat["archive_size"]
            arc_hash = plat["archive_sha512"]
            if type(arc_size) is not int or not 0 < arc_size <= MAX_ARCHIVE_BYTES:
                raise ManifestError(f"{plat_key}.archive_size is invalid: {arc_size!r}")
            if not isinstance(arc_hash, str) or not SHA512_HEX_RE.fullmatch(arc_hash):
                raise ManifestError(f"{plat_key}.archive_sha512 must be 128 lowercase hex chars")
        elif plat.keys() != {"files"}:
            raise ManifestError(f"Unexpected or missing {plat_key} fields")

        files = plat["files"]
        if not isinstance(files, dict) or files.keys() != set(req_rels):
            raise ManifestError(f"{plat_key}.files must contain exactly the runtime payloads")
        for rel, fobj in files.items():
            if not isinstance(fobj, dict) or set(fobj) != {"size", "sha512"}:
                raise ManifestError(f"Invalid {plat_key}.files[{rel!r}]")
            fsize = fobj.get("size")
            fhash = fobj.get("sha512")
            if type(fsize) is not int or not 0 < fsize <= MAX_ENTRY_BYTES:
                raise ManifestError(f"{plat_key}.files[{rel!r}].size invalid: {fsize!r}")
            if not isinstance(fhash, str) or not SHA512_HEX_RE.fullmatch(fhash):
                raise ManifestError(f"{plat_key}.files[{rel!r}].sha512 invalid: {fhash!r}")
        if sum(f["size"] for f in files.values()) > MAX_TOTAL_BYTES:
            raise ManifestError(f"{plat_key} exceeds native payload limits")
    if ("archive" in data["win64"]) != ("archive" in data["linux64"]):
        raise ManifestError("Release archive metadata is incomplete")
    return data


def generate_manifest(
    *,
    out_path: Path,
    version: Optional[str] = None,
    supported_builds: Optional[Sequence[str]] = None,
    workshop_dir: Optional[Path] = None,
    release_dir: Optional[Path] = None,
    optional_release_dir: Optional[Path] = None,
    win64_dir: Optional[Path] = None,
    linux64_dir: Optional[Path] = None,
    sign_key: Optional[Path] = None,
    no_sign: bool = False,
    minisign_bin: Optional[str] = None,
) -> Tuple[Dict[str, object], Optional[Path]]:
    if release_dir is not None and optional_release_dir is not None:
        raise ManifestError("Specify only one release directory")
    if no_sign and sign_key is not None:
        raise ManifestError("--sign-key conflicts with --no-sign")
    ver = normalize_version(version) if version is not None else read_default_version()
    if isinstance(supported_builds, str):
        raise ManifestError("Expected a list of supported builds")
    builds = list(supported_builds) if supported_builds is not None else read_default_supported_builds()
    validate_supported_builds(builds)

    win_prefix = f"StarveJIT-v{ver}-win64-dst"
    win_arc_name = f"{win_prefix}.zip"
    lin_prefix = f"StarveJIT-v{ver}-linux-x64-dst-server"
    lin_arc_name = f"{lin_prefix}.tar.gz"

    ws_win_files: Optional[Dict[str, Dict[str, object]]] = None
    ws_lin_files: Optional[Dict[str, Dict[str, object]]] = None

    if workshop_dir is not None:
        ws_win_files = collect_dir_files(workshop_dir / "bin64", WIN64_REQUIRED_FILES)
        ws_lin_files = collect_dir_files(workshop_dir / "linux64", LINUX64_REQUIRED_FILES)
    if win64_dir is not None:
        d_win = collect_dir_files(win64_dir, WIN64_REQUIRED_FILES)
        if ws_win_files is not None:
            _assert_files_equal("win64", ws_win_files, d_win)
        ws_win_files = d_win
    if linux64_dir is not None:
        d_lin = collect_dir_files(linux64_dir, LINUX64_REQUIRED_FILES)
        if ws_lin_files is not None:
            _assert_files_equal("linux64", ws_lin_files, d_lin)
        ws_lin_files = d_lin

    rel_win_files: Optional[Dict[str, Dict[str, object]]] = None
    rel_lin_files: Optional[Dict[str, Dict[str, object]]] = None
    used_release_dir: Optional[Path] = None

    eff_release = release_dir if release_dir is not None else optional_release_dir
    is_optional_rel = release_dir is None and optional_release_dir is not None

    if eff_release is not None and eff_release.is_dir():
        win_zip = eff_release / win_arc_name
        lin_tar = eff_release / lin_arc_name
        if win_zip.is_file() and lin_tar.is_file():
            cand_win = collect_zip_files(win_zip, win_prefix, WIN64_REQUIRED_FILES)
            cand_lin = collect_targz_files(lin_tar, lin_prefix, LINUX64_REQUIRED_FILES)
            try:
                if ws_win_files is not None:
                    _assert_files_equal("win64", ws_win_files, cand_win)
                if ws_lin_files is not None:
                    _assert_files_equal("linux64", ws_lin_files, cand_lin)
            except ManifestError as exc:
                if not is_optional_rel:
                    raise
                print(
                    f"[updater_manifest] Ignoring stale release archives in {eff_release}: {exc}",
                    file=sys.stderr,
                )
            else:
                rel_win_files = cand_win
                rel_lin_files = cand_lin
                used_release_dir = eff_release
        elif not is_optional_rel or win_zip.exists() or lin_tar.exists():
            raise ManifestError(
                f"Release directory {eff_release} missing {win_arc_name} and/or {lin_arc_name}"
            )
    elif release_dir is not None or (eff_release is not None and eff_release.exists()):
        raise ManifestError(f"Release directory not found: {release_dir}")

    final_win_files = ws_win_files or rel_win_files
    final_lin_files = ws_lin_files or rel_lin_files
    if final_win_files is None or final_lin_files is None:
        raise ManifestError(
            "Provide --workshop-dir, --release-dir (with built archives), or --win64-dir/--linux64-dir"
        )

    manifest: Dict[str, object] = {
        "schema": MANIFEST_SCHEMA,
        "game": MANIFEST_GAME,
        "version": ver,
        "supported_builds": builds,
        "win64": {"files": final_win_files},
        "linux64": {"files": final_lin_files},
    }
    if used_release_dir is not None:
        for platform, name in (("win64", win_arc_name), ("linux64", lin_arc_name)):
            size, digest = sha512_file(used_release_dir / name)
            manifest[platform].update(archive=name, archive_size=size, archive_sha512=digest)
    validate_manifest_dict(manifest)
    raw = serialize_manifest(manifest)

    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_sig = Path(str(out_path) + ".minisig")
    if sign_key is not None and sign_key.resolve() in (out_path.resolve(), out_sig.resolve()):
        raise ManifestError("Manifest outputs must not overwrite signing inputs")
    with tempfile.TemporaryDirectory(dir=out_path.parent) as tmp:
        staged = Path(tmp) / "manifest.json"
        staged.write_bytes(raw)
        signature = None
        if not no_sign:
            if used_release_dir and sign_key is None:
                previous = used_release_dir / "manifest.json"
                previous_sig = used_release_dir / "manifest.json.minisig"
                if (previous.is_file() and previous_sig.is_file()
                        and previous.stat().st_size == len(raw) and previous.read_bytes() == raw):
                    verify_manifest(previous, metadata_only=True, minisign_bin=minisign_bin)
                    signature = Path(tmp) / "manifest.json.minisig"
                    shutil.copyfile(previous_sig, signature)
            if signature is None:
                key = sign_key or default_sign_key_path()
                if sign_key is not None or (key.is_file() and is_unencrypted_minisign_key(key)):
                    signature = sign_manifest_file(staged, key,
                                                   minisign_bin=minisign_bin,
                                                   non_interactive=sign_key is None)
                else:
                    print(f"[updater_manifest] No automatic signing key. Sign {out_path} "
                          "before publishing.", file=sys.stderr)
        staged.replace(out_path)
        if signature is not None:
            signature.replace(out_sig)
            return manifest, out_sig
        out_sig.unlink(missing_ok=True)
    return manifest, None


def verify_manifest(
    manifest_path: Path,
    *,
    sig_path: Optional[Path] = None,
    pubkey: Optional[Path] = None,
    primary_pub: Path = DEFAULT_PRIMARY_PUB,
    spare_pub: Path = DEFAULT_SPARE_PUB,
    primary_revoked: bool = False,
    unsigned: bool = False,
    workshop_dir: Optional[Path] = None,
    release_dir: Optional[Path] = None,
    win64_dir: Optional[Path] = None,
    linux64_dir: Optional[Path] = None,
    metadata_only: bool = False,
    minisign_bin: Optional[str] = None,
) -> str:
    """Verify manifest schema, minisign signature, and payload/archive SHA-512s.

    Returns the signing key label ('explicit', 'primary', 'spare', or 'unsigned').
    """
    if primary_revoked and (pubkey is not None or unsigned):
        raise ManifestError("--primary-revoked requires verification against the spare key")
    if metadata_only and any((workshop_dir, release_dir, win64_dir, linux64_dir)):
        raise ManifestError("--metadata-only cannot verify payload directories")
    manifest = _read_manifest(manifest_path)
    ver = str(manifest["version"])

    signer_label = "unsigned"
    if not unsigned:
        eff_sig = sig_path or Path(str(manifest_path) + ".minisig")
        _, tc_ver = parse_minisig_info(eff_sig)
        if tc_ver != ver:
            raise ManifestError(
                f"{eff_sig}: trusted comment version {tc_ver!r} != manifest version {ver!r}"
            )

        if pubkey is not None:
            if not pubkey.is_file():
                raise ManifestError(f"Public key not found: {pubkey}")
            _run_minisign_verify(manifest_path, eff_sig, pubkey, minisign_bin=minisign_bin)
            signer_label = "explicit"
        else:
            # Mirror sj_minisign_verify_dual: check cold-spare key first, then primary
            # unless primary_revoked is set.
            verified = False
            if spare_pub.is_file():
                try:
                    _run_minisign_verify(manifest_path, eff_sig, spare_pub, minisign_bin=minisign_bin)
                    signer_label = "spare"
                    verified = True
                except ManifestError:
                    pass
            if not verified:
                if primary_revoked:
                    raise ManifestError(
                        "Primary signing key is revoked and signature did not match spare key"
                    )
                if not primary_pub.is_file():
                    raise ManifestError(f"Primary public key not found: {primary_pub}")
                _run_minisign_verify(manifest_path, eff_sig, primary_pub, minisign_bin=minisign_bin)
                signer_label = "primary"

    if metadata_only:
        return signer_label

    win_obj = manifest["win64"]
    lin_obj = manifest["linux64"]
    win_files = win_obj["files"]
    lin_files = lin_obj["files"]

    parent = manifest_path.parent
    auto_ws, auto_rel = workshop_dir, release_dir
    if not any((workshop_dir, release_dir, win64_dir, linux64_dir)):
        if (parent / "bin64").is_dir() and (parent / "linux64").is_dir():
            auto_ws = parent
        if "archive" in win_obj and (
            (parent / win_obj["archive"]).is_file() or (parent / lin_obj["archive"]).is_file()
        ):
            auto_rel = parent

    if auto_ws is None and auto_rel is None and (win64_dir is None or linux64_dir is None):
        raise ManifestError("Provide both platform directories, a Workshop or a complete release")

    if auto_ws is not None:
        disk_win = collect_dir_files(auto_ws / "bin64", list(win_files.keys()))
        disk_lin = collect_dir_files(auto_ws / "linux64", list(lin_files.keys()))
        _assert_files_equal("workshop/bin64", win_files, disk_win)
        _assert_files_equal("workshop/linux64", lin_files, disk_lin)

    if win64_dir is not None:
        disk_win = collect_dir_files(win64_dir, list(win_files.keys()))
        _assert_files_equal("win64_dir", win_files, disk_win)

    if linux64_dir is not None:
        disk_lin = collect_dir_files(linux64_dir, list(lin_files.keys()))
        _assert_files_equal("linux64_dir", lin_files, disk_lin)

    if auto_rel is not None:
        if "archive" not in win_obj:
            raise ManifestError("Workshop-only manifest has no release archive metadata")
        for plat_obj, is_zip in ((win_obj, True), (lin_obj, False)):
            arc_name = plat_obj["archive"]
            arc_size = plat_obj["archive_size"]
            arc_hash = plat_obj["archive_sha512"]
            arc_path = auto_rel / arc_name
            _check_archive(arc_path)
            got_size, got_hash = sha512_file(arc_path)
            if got_size != arc_size or got_hash != arc_hash:
                raise ManifestError(
                    f"{arc_path}: archive size/SHA-512 mismatch "
                    f"(expected {arc_size}/{arc_hash[:16]}..., got {got_size}/{got_hash[:16]}...)"
                )
            pfiles = plat_obj["files"]
            if is_zip:
                prefix = arc_name[: -len(".zip")] if arc_name.endswith(".zip") else arc_name
                inner = collect_zip_files(arc_path, prefix, list(pfiles.keys()))
            else:
                prefix = arc_name[: -len(".tar.gz")] if arc_name.endswith(".tar.gz") else arc_name
                inner = collect_targz_files(arc_path, prefix, list(pfiles.keys()))
            _assert_files_equal(f"release/{arc_name}", pfiles, inner)

    return signer_label


def build_arg_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)

    p_gen = sub.add_parser("generate", help="Generate deterministic manifest.json (and sign if key available)")
    p_gen.add_argument("--out", "-o", type=Path, required=True, help="Output manifest.json path")
    p_gen.add_argument("--version", help="Override X.Y.Z version (default: workshop/modinfo.lua)")
    p_gen.add_argument(
        "--builds",
        nargs="+",
        help="Override supported DST build IDs (default: dst/builds/active_build.json)",
    )
    p_gen.add_argument("--workshop-dir", type=Path, help="Staged Workshop StarveJIT directory")
    p_gen.add_argument("--release-dir", type=Path, help="Packaged GitHub Release directory")
    p_gen.add_argument(
        "--optional-release-dir",
        type=Path,
        help="Merge archive hashes from release dir only if present and binary-matching",
    )
    p_gen.add_argument("--win64-dir", type=Path, help="Explicit stripped Win64 directory")
    p_gen.add_argument("--linux64-dir", type=Path, help="Explicit stripped Linux64 directory")
    p_gen.add_argument("--sign-key", type=Path, help="Minisign secret key path")
    p_gen.add_argument("--no-sign", action="store_true", help="Do not sign manifest.json")
    p_gen.add_argument("--minisign-bin", help="Override minisign executable path")

    p_sign = sub.add_parser("sign", help="Sign an existing manifest.json with minisign")
    p_sign.add_argument("manifest", type=Path, help="Path to manifest.json")
    p_sign.add_argument(
        "--sign-key",
        "-s",
        type=Path,
        help="Minisign secret key (default: ~/.config/starvejit/keys/updater_primary.key)",
    )
    p_sign.add_argument("--sig-file", "-x", type=Path, help="Output .minisig path")
    p_sign.add_argument("--minisign-bin", help="Override minisign executable path")
    p_sign.add_argument(
        "--non-interactive",
        action="store_true",
        help="Fail instead of prompting if secret key has a passphrase",
    )

    p_ver = sub.add_parser("verify", help="Verify manifest.json signature and payload SHA-512 hashes")
    p_ver.add_argument("manifest", type=Path, help="Path to manifest.json")
    p_ver.add_argument("--sig-file", "-x", type=Path, help="Explicit .minisig path")
    p_ver.add_argument("--pubkey", "-p", type=Path, help="Explicit minisign .pub path")
    p_ver.add_argument(
        "--primary-pub",
        type=Path,
        default=DEFAULT_PRIMARY_PUB,
        help="Primary public key path",
    )
    p_ver.add_argument(
        "--spare-pub",
        type=Path,
        default=DEFAULT_SPARE_PUB,
        help="Cold-spare public key path",
    )
    p_ver.add_argument(
        "--primary-revoked",
        action="store_true",
        help="Reject primary key signatures (only accept cold-spare key)",
    )
    p_ver.add_argument("--unsigned", action="store_true", help="Skip minisign signature check")
    p_ver.add_argument("--workshop-dir", type=Path, help="Workshop directory to verify against")
    p_ver.add_argument("--release-dir", type=Path, help="Release directory to verify against")
    p_ver.add_argument("--win64-dir", type=Path, help="Explicit Win64 directory to verify against")
    p_ver.add_argument("--linux64-dir", type=Path, help="Explicit Linux64 directory to verify against")
    p_ver.add_argument(
        "--metadata-only",
        action="store_true",
        help="Verify JSON schema and minisign signature only without checking payload files",
    )
    p_ver.add_argument("--minisign-bin", help="Override minisign executable path")

    return parser


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = build_arg_parser()
    args = parser.parse_args(argv)
    try:
        if args.command == "generate":
            manifest, sig_out = generate_manifest(
                out_path=args.out,
                version=args.version,
                supported_builds=args.builds,
                workshop_dir=args.workshop_dir,
                release_dir=args.release_dir,
                optional_release_dir=args.optional_release_dir,
                win64_dir=args.win64_dir,
                linux64_dir=args.linux64_dir,
                sign_key=args.sign_key,
                no_sign=args.no_sign,
                minisign_bin=args.minisign_bin,
            )
            status = f"signed ({sig_out.name})" if sig_out else "unsigned"
            print(f"[updater_manifest] Generated {args.out} (v{manifest['version']}, {status})")
            return 0

        if args.command == "sign":
            key = args.sign_key or default_sign_key_path()
            sig_out = sign_manifest_file(
                args.manifest,
                key,
                sig_path=args.sig_file,
                minisign_bin=args.minisign_bin,
                non_interactive=args.non_interactive,
            )
            print(f"[updater_manifest] Signed {sig_out}")
            return 0

        if args.command == "verify":
            signer = verify_manifest(
                args.manifest,
                sig_path=args.sig_file,
                pubkey=args.pubkey,
                primary_pub=args.primary_pub,
                spare_pub=args.spare_pub,
                primary_revoked=args.primary_revoked,
                unsigned=args.unsigned,
                workshop_dir=args.workshop_dir,
                release_dir=args.release_dir,
                win64_dir=args.win64_dir,
                linux64_dir=args.linux64_dir,
                metadata_only=args.metadata_only,
                minisign_bin=args.minisign_bin,
            )
            print(f"[updater_manifest] Verified {args.manifest} (signer={signer})")
            return 0
    except (ManifestError, OSError, subprocess.TimeoutExpired) as exc:
        print(f"[updater_manifest] ERROR: {exc}", file=sys.stderr)
        return 1
    return 1


if __name__ == "__main__":
    sys.exit(main())
