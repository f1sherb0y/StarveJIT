#!/usr/bin/env python3
"""Unit and integration tests for Track 3 auto-updater manifest, stage guards, and mod UI."""
from __future__ import annotations

import io
from itertools import combinations
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import unittest
import warnings
import zipfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))

from tools.release import updater_manifest as um


def _write(path: Path, data: bytes | str) -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data if isinstance(data, bytes) else data.encode("utf-8"))
    return path


def _gen_minisign_keypair(pub_path: Path, key_path: Path) -> None:
    pub_path.parent.mkdir(parents=True, exist_ok=True)
    key_path.parent.mkdir(parents=True, exist_ok=True)
    subprocess.run(
        [um.resolve_minisign_bin(), "-G", "-f", "-W", "-p", str(pub_path), "-s", str(key_path)],
        stdin=subprocess.DEVNULL,
        capture_output=True,
        check=True,
    )


def _compile_manifest_verifier(output: Path) -> None:
    updater = ROOT / "dst/updater"
    subprocess.run(
        ["cc", "-DSJ_TEST_FIXTURES", "-I", updater, updater / "sj_updater.c",
         updater / "sj_minisign.c", updater / "sj_archive_min.c", "-x", "c", "-", "-o", output],
        input="""\
#include "sj_updater.h"
#include <string.h>

int main(int argc, char **argv) {
    SjUpdaterManifest manifest;
    int revoked = 0;
    return argc != 3 || !sj_updater_verify_and_parse_manifest(
        (const uint8_t *)argv[1], strlen(argv[1]), argv[2], &revoked, &manifest);
}
""",
        text=True, check=True, timeout=30,
    )


def _populate_payloads(base: Path, version: str) -> tuple[Path, Path]:
    ws = base / "workshop" / f"v{version}" / "StarveJIT"
    rel = base / "release" / f"v{version}"
    rel.mkdir(parents=True, exist_ok=True)

    win_payloads = {
        "dbghelp.dll": b"MZ-win64-dbghelp-payload-" + version.encode(),
        "StarveJIT/StarveJITReporter.exe": b"MZ-win64-reporter-payload-" + version.encode(),
        "StarveJIT/dsn.txt": b"https://fixture@127.0.0.1/1\n",
        "StarveJIT/reporter.version": (version + "\n").encode(),
    }
    lin_payloads = {
        "libstarvejit.so": b"\x7fELF-linux-vm-so-" + version.encode(),
        "libstarvejit_dst.so": b"\x7fELF-linux-dst-so-" + version.encode(),
        "StarveJIT/starvejit-reporter": b"\x7fELF-linux-reporter-" + version.encode(),
        "StarveJIT/dsn.txt": b"https://fixture@127.0.0.1/1\n",
        "StarveJIT/reporter.version": (version + "\n").encode(),
    }

    for rel_path, content in win_payloads.items():
        _write(ws / "bin64" / rel_path, content)
    for rel_path, content in lin_payloads.items():
        _write(ws / "linux64" / rel_path, content)

    win_prefix = f"StarveJIT-v{version}-win64-dst"
    with zipfile.ZipFile(rel / f"{win_prefix}.zip", "w", compression=zipfile.ZIP_DEFLATED) as zf:
        for rel_path, content in sorted(win_payloads.items()):
            zf.writestr(f"{win_prefix}/{rel_path}", content)

    lin_prefix = f"StarveJIT-v{version}-linux-x64-dst-server"
    stage_lin = base / "_stage_lin" / lin_prefix
    for rel_path, content in lin_payloads.items():
        _write(stage_lin / rel_path, content)
    with tarfile.open(rel / f"{lin_prefix}.tar.gz", "w:gz") as tf:
        tf.add(stage_lin, arcname=lin_prefix)

    return ws, rel


class UpdaterManifestTests(unittest.TestCase):
    def test_repo_pubkeys_match_c_header(self) -> None:
        hdr = (ROOT / "dst/updater/sj_updater_keys.h").read_text(encoding="utf-8")
        m_pri = re.search(r'#define\s+SJ_UPDATER_PRIMARY_PUBKEY_B64[\s\\]+"([^"]+)"', hdr)
        m_spa = re.search(r'#define\s+SJ_UPDATER_SPARE_PUBKEY_B64[\s\\]+"([^"]+)"', hdr)
        self.assertIsNotNone(m_pri)
        self.assertIsNotNone(m_spa)
        pri_lines = (ROOT / "tools/release/updater_primary.pub").read_text(encoding="utf-8").splitlines()
        spa_lines = (ROOT / "tools/release/updater_spare.pub").read_text(encoding="utf-8").splitlines()
        self.assertEqual(pri_lines[1].strip(), m_pri.group(1))
        self.assertEqual(spa_lines[1].strip(), m_spa.group(1))

        for script_rel in (
            "tools/release/package_release.sh",
            "tools/release/package_workshop.sh",
            "tools/release/stage_reporter.sh",
        ):
            subprocess.run(["bash", "-n", str(ROOT / script_rel)], check=True)

    def test_generate_sign_verify_workshop_and_release_flow(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            ver = um.read_default_version()
            builds = um.read_default_supported_builds()
            ws, rel = _populate_payloads(base, ver)

            fake_home = base / "home"
            pri_pub = base / "keys/primary.pub"
            pri_key = fake_home / ".config/starvejit/keys/updater_primary.key"
            spa_pub = base / "keys/spare.pub"
            spa_key = base / "keys/spare.key"
            _gen_minisign_keypair(pri_pub, pri_key)
            _gen_minisign_keypair(spa_pub, spa_key)
            self.assertTrue(um.is_unencrypted_minisign_key(pri_key))

            # 1. Workshop-only staging before release archives exist.
            ws_manifest = ws / "manifest.json"
            env = {**os.environ, "HOME": str(fake_home)}
            cmd_ws = [
                sys.executable,
                str(ROOT / "tools/release/updater_manifest.py"),
                "generate",
                "--workshop-dir",
                str(ws),
                "--out",
                str(ws_manifest),
            ]
            subprocess.run(cmd_ws, env=env, check=True, capture_output=True, text=True)
            raw_ws_1 = ws_manifest.read_bytes()
            self.assertLessEqual(len(raw_ws_1), um.MAX_MANIFEST_BYTES)
            self.assertNotIn(b"\r", raw_ws_1)
            self.assertTrue((ws / "manifest.json.minisig").is_file())

            verifier = base / "verify-manifest"
            _compile_manifest_verifier(verifier)
            native_env = dict(env, SJ_TEST_PRIMARY_PUB=pri_pub.read_text().splitlines()[1],
                              SJ_TEST_SPARE_PUB=spa_pub.read_text().splitlines()[1])

            def check_native(directory: Path) -> None:
                result = subprocess.run(
                    [verifier, (directory / "manifest.json").read_bytes(),
                     (directory / "manifest.json.minisig").read_bytes()],
                    env=native_env, timeout=10,
                )
                self.assertEqual(result.returncode, 0, f"Native parser rejected {directory.name}")

            check_native(ws)

            # Determinism check
            ws_manifest_2 = base / "ws_copy_manifest.json"
            um.generate_manifest(
                out_path=ws_manifest_2,
                workshop_dir=ws,
                no_sign=True,
            )
            self.assertEqual(raw_ws_1, ws_manifest_2.read_bytes())

            parsed_ws = json.loads(raw_ws_1.decode("utf-8"))
            self.assertEqual(parsed_ws["schema"], 1)
            self.assertEqual(parsed_ws["game"], "dst")
            self.assertEqual(parsed_ws["version"], ver)
            self.assertEqual(parsed_ws["supported_builds"], builds)
            for platform in ("win64", "linux64"):
                self.assertEqual(set(parsed_ws[platform]), {"files"})
            self.assertEqual(list(parsed_ws["win64"]["files"]), sorted(um.WIN64_REQUIRED_FILES))
            self.assertEqual(list(parsed_ws["linux64"]["files"]), sorted(um.LINUX64_REQUIRED_FILES))

            signer = um.verify_manifest(
                ws_manifest,
                primary_pub=pri_pub,
                spare_pub=spa_pub,
            )
            self.assertEqual(signer, "primary")
            with self.assertRaisesRegex(um.ManifestError, "archive metadata"):
                um.verify_manifest(ws_manifest, pubkey=pri_pub, release_dir=rel)

            # 2. Full Release generation + signature verification + Workshop signature reuse
            rel_manifest = rel / "manifest.json"
            subprocess.run(
                [
                    sys.executable,
                    str(ROOT / "tools/release/updater_manifest.py"),
                    "generate",
                    "--release-dir",
                    str(rel),
                    "--out",
                    str(rel_manifest),
                ],
                env=env,
                check=True,
                capture_output=True,
                text=True,
            )
            check_native(rel)
            parsed_rel = json.loads(rel_manifest.read_text(encoding="utf-8"))
            self.assertGreater(parsed_rel["win64"]["archive_size"], 0)
            self.assertEqual(len(parsed_rel["win64"]["archive_sha512"]), 128)
            self.assertGreater(parsed_rel["linux64"]["archive_size"], 0)
            self.assertEqual(len(parsed_rel["linux64"]["archive_sha512"]), 128)
            self.assertEqual(parsed_rel["win64"]["files"], parsed_ws["win64"]["files"])
            self.assertEqual(parsed_rel["linux64"]["files"], parsed_ws["linux64"]["files"])

            self.assertEqual(
                um.verify_manifest(rel_manifest, primary_pub=pri_pub, spare_pub=spa_pub),
                "primary",
            )

            # Re-running Workshop generate with --optional-release-dir merges archive hashes
            # Explicit signing gives the same canonical manifest with a fresh signature.
            um.generate_manifest(
                out_path=ws_manifest,
                workshop_dir=ws,
                optional_release_dir=rel,
                sign_key=pri_key,
            )
            self.assertEqual(ws_manifest.read_bytes(), rel_manifest.read_bytes())
            self.assertEqual(
                um.verify_manifest(
                    ws_manifest,
                    primary_pub=pri_pub,
                    spare_pub=spa_pub,
                    workshop_dir=ws,
                    release_dir=rel,
                ),
                "primary",
            )

            # 3. --no-sign + explicit `sign` subcommand
            unsigned_manifest = base / "unsigned/manifest.json"
            _, sig_none = um.generate_manifest(
                out_path=unsigned_manifest,
                workshop_dir=ws,
                no_sign=True,
            )
            self.assertIsNone(sig_none)
            self.assertFalse(Path(str(unsigned_manifest) + ".minisig").exists())
            rc = um.main(
                [
                    "sign",
                    str(unsigned_manifest),
                    "--sign-key",
                    str(pri_key),
                    "--non-interactive",
                ]
            )
            self.assertEqual(rc, 0)
            self.assertEqual(
                um.verify_manifest(
                    unsigned_manifest,
                    primary_pub=pri_pub,
                    spare_pub=spa_pub,
                    workshop_dir=ws,
                ),
                "primary",
            )

    def test_verify_rejects_tampering_and_handles_spare_key_revocation(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            ver = "1.3.2"
            ws, rel = _populate_payloads(base, ver)
            pri_pub, pri_key = base / "pri.pub", base / "pri.key"
            spa_pub, spa_key = base / "spa.pub", base / "spa.key"
            wrong_pub, wrong_key = base / "wrong.pub", base / "wrong.key"
            _gen_minisign_keypair(pri_pub, pri_key)
            _gen_minisign_keypair(spa_pub, spa_key)
            _gen_minisign_keypair(wrong_pub, wrong_key)

            manifest_path = rel / "manifest.json"
            um.generate_manifest(
                out_path=manifest_path,
                version=ver,
                release_dir=rel,
                sign_key=pri_key,
            )

            # Even a valid minisign signature with the old timestamp suffix is unusable by DST.
            old_sig = base / "timestamped.minisig"
            subprocess.run(
                [um.resolve_minisign_bin(), "-S", "-m", manifest_path, "-s", pri_key,
                 "-x", old_sig, "-t", f"starvejit:dst:x64:{ver}\ttimestamp:1767274000"],
                stdin=subprocess.DEVNULL, capture_output=True, check=True, timeout=10,
            )
            with self.assertRaisesRegex(um.ManifestError, "trusted comment"):
                um.verify_manifest(manifest_path, sig_path=old_sig, pubkey=pri_pub)

            # Primary revocation must reject primary-signed manifest
            with self.assertRaisesRegex(um.ManifestError, "revoked"):
                um.verify_manifest(
                    manifest_path,
                    primary_pub=pri_pub,
                    spare_pub=spa_pub,
                    primary_revoked=True,
                )

            # Wrong public key must fail
            with self.assertRaises(um.ManifestError):
                um.verify_manifest(manifest_path, pubkey=wrong_pub)

            # Re-signing with cold-spare key succeeds even when primary_revoked=True
            um.sign_manifest_file(manifest_path, spa_key)
            self.assertEqual(
                um.verify_manifest(
                    manifest_path,
                    primary_pub=pri_pub,
                    spare_pub=spa_pub,
                    primary_revoked=True,
                ),
                "spare",
            )

            # 1-byte tamper in manifest.json must fail signature verification
            orig_bytes = manifest_path.read_bytes()
            manifest_path.write_bytes(orig_bytes.replace(b'"dst"', b'"DST"'))
            with self.assertRaises(um.ManifestError):
                um.verify_manifest(manifest_path, primary_pub=pri_pub, spare_pub=spa_pub)
            manifest_path.write_bytes(orig_bytes)

            # CRLF line endings must fail
            crlf_manifest = base / "crlf_manifest.json"
            crlf_manifest.write_bytes(orig_bytes.replace(b"\n", b"\r\n"))
            with self.assertRaisesRegex(um.ManifestError, "CR"):
                um.verify_manifest(crlf_manifest, unsigned=True, metadata_only=True)

            # > 8 KiB manifest must fail
            huge_manifest = base / "huge_manifest.json"
            huge_manifest.write_bytes(b" " * (um.MAX_MANIFEST_BYTES + 1))
            with self.assertRaisesRegex(um.ManifestError, "exceeds"):
                um.verify_manifest(huge_manifest, unsigned=True, metadata_only=True)

            # Tampered inner payload file on disk must fail SHA-512 check
            dll_path = ws / "bin64/dbghelp.dll"
            orig_dll = dll_path.read_bytes()
            dll_path.write_bytes(orig_dll + b"\x00")
            with self.assertRaisesRegex(um.ManifestError, "mismatch"):
                um.verify_manifest(
                    manifest_path,
                    primary_pub=pri_pub,
                    spare_pub=spa_pub,
                    workshop_dir=ws,
                )
            # Mismatched workshop vs release inner files must also fail generate
            with self.assertRaisesRegex(um.ManifestError, "mismatch"):
                um.generate_manifest(
                    out_path=base / "bad_merge.json",
                    version=ver,
                    workshop_dir=ws,
                    release_dir=rel,
                    no_sign=True,
                )
            dll_path.write_bytes(orig_dll)

            # Tampered release archive must fail archive SHA-512 check
            win_zip = rel / f"StarveJIT-v{ver}-win64-dst.zip"
            win_zip.write_bytes(win_zip.read_bytes() + b"extra")
            with self.assertRaisesRegex(um.ManifestError, "archive size/SHA-512 mismatch"):
                um.verify_manifest(manifest_path, primary_pub=pri_pub, spare_pub=spa_pub)

    def test_canonical_input_schema_and_version_boundaries(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            ws, rel = _populate_payloads(root, "1.2.3")
            out = root / "manifest.json"
            data, _ = um.generate_manifest(out_path=out, release_dir=rel, version="1.2.3", no_sign=True)
            original = out.read_bytes()
            key = root / "fixture.key"
            _gen_minisign_keypair(key.with_suffix(".pub"), key)
            for bad in (original.rstrip(), original + b"\n", original.replace(b"\n", b"\r\n"),
                        original.replace(b'"game":', b'"game":"dst","game":'),
                        original.replace(b'"game"', b'"gam\\u0065"'),
                        json.dumps(data).encode() + b"\n", b"\xef\xbb\xbf" + original,
                        original + b"\0", b"\xff", b"[" * 1500):
                with self.subTest(raw=bad[:30]):
                    out.write_bytes(bad)
                    with self.assertRaises(um.ManifestError):
                        um.verify_manifest(out, unsigned=True, metadata_only=True)
                    with self.assertRaises(um.ManifestError):
                        um.sign_manifest_file(out, key)
            for bad in ("1.2", "01.2.3", "1.2.3-dev", "1.2.3+build", "１.2.3", "1.٢.3",
                        "1.2.3\n", " 1.2.3", "1.2.1000000000", "1.2.-1", "1.2.3.4"):
                with self.subTest(version=bad):
                    with self.assertRaises(um.ManifestError):
                        um.generate_manifest(out_path=out, workshop_dir=ws, version=bad, no_sign=True)
            with self.assertRaises(um.ManifestError):
                um.generate_manifest(out_path=out, workshop_dir=ws, supported_builds="123", no_sign=True)
            for field, bad in (
                ("schema", True), ("schema", 1.0), ("schema", 2), ("game", "other"), ("unknown", 0),
                ("supported_builds", ["1", "1"]), ("supported_builds", ["１２"]), ("supported_builds", []),
                ("supported_builds", [770015]), ("version", "v1.2.3"), ("win64", None),
                ("linux64/archive", "../payload"), ("win64/archive_size", True),
                ("win64/archive_size", 0), ("win64/archive_size", um.MAX_ARCHIVE_BYTES + 1),
                ("win64/archive_sha512", ""), ("win64/archive_sha512", "a" * 127),
                ("linux64/archive_sha512", "A" * 128), ("win64/files/dbghelp.dll/size", True),
                ("win64/files/dbghelp.dll/sha512", "A" * 128), ("win64/files/extra", {}),
                ("linux64/files", {}), ("linux64/files/libstarvejit.so/size", um.MAX_ENTRY_BYTES + 1),
            ):
                with self.subTest(field=field, value=bad):
                    changed = json.loads(original)
                    obj = changed
                    *parents, leaf = field.split("/")
                    for name in parents:
                        obj = obj[name]
                    obj[leaf] = bad
                    out.write_bytes(um.serialize_manifest(changed))
                    with self.assertRaises(um.ManifestError):
                        um.verify_manifest(out, unsigned=True, metadata_only=True)

            # Removing the whole triplet from just one platform is also invalid.
            for count in (1, 2, 3):
                for missing in combinations(("archive", "archive_size", "archive_sha512"), count):
                    with self.subTest(missing=missing):
                        changed = json.loads(original)
                        for name in missing:
                            del changed["linux64"][name]
                        with self.assertRaises(um.ManifestError):
                            um.validate_manifest_dict(changed)

            # The old Workshop placeholders failed native parsing even when signed.
            for platform in ("win64", "linux64"):
                data[platform].update(archive_size=0, archive_sha512="")
            with self.assertRaises(um.ManifestError):
                um.validate_manifest_dict(data)

    def test_require_both_platforms_and_explicit_release(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            ws, rel = _populate_payloads(base, "2.0.1")
            out = base / "manifest.json"
            um.generate_manifest(version="2.0.1", release_dir=rel, out_path=out, no_sign=True)
            original = out.read_bytes()
            for inputs in (dict(win64_dir=ws / "bin64"), dict(linux64_dir=ws / "linux64"),
                           dict(release_dir=base / "absent", workshop_dir=ws)):
                with self.subTest(inputs=inputs):
                    with self.assertRaises(um.ManifestError):
                        um.generate_manifest(version="2.0.1", out_path=out, no_sign=True, **inputs)
                    with self.assertRaises(um.ManifestError):
                        um.verify_manifest(out, unsigned=True, **inputs)
            for missing in (next(rel.glob("*.zip")), next(rel.glob("*.tar.gz")),
                            ws / "bin64/dbghelp.dll", ws / "linux64/libstarvejit_dst.so"):
                with self.subTest(missing=missing.name):
                    saved = missing.read_bytes()
                    missing.unlink()
                    with self.assertRaises(um.ManifestError):
                        um.generate_manifest(version="2.0.1", out_path=out, no_sign=True,
                                             release_dir=rel, workshop_dir=ws)
                    with self.assertRaises(um.ManifestError):
                        um.verify_manifest(out, unsigned=True, release_dir=rel, workshop_dir=ws)
                    missing.write_bytes(saved)
            self.assertEqual(out.read_bytes(), original)

    def test_reject_unsafe_or_corrupt_release_archives(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            ws, rel = _populate_payloads(root, "1.2.3")
            win = next(rel.glob("*.zip"))
            lin = next(rel.glob("*.tar.gz"))
            out = root / "manifest.json"

            def reject():
                with self.assertRaises(um.ManifestError):
                    um.generate_manifest(version="1.2.3", out_path=out, release_dir=rel, no_sign=True)
                self.assertFalse(out.exists())

            # Start with complete archives. Unsafe *extra* members must also be rejected.
            for archive, prefix, folder, required in (
                (win, win.stem, ws / "bin64", um.WIN64_REQUIRED_FILES),
                (lin, lin.name[:-7], ws / "linux64", um.LINUX64_REQUIRED_FILES),
            ):
                good = archive.read_bytes()
                for extra in ("../escape", "sub/../../escape", "/root", "sub\\bad", "file:stream",
                              required[0], required[0].upper(), "symlink", "missing"):
                    with self.subTest(platform=prefix, extra=extra):
                        name = f"{prefix}/{extra}"
                        members = required[1:] if extra == "missing" else required
                        if archive == win:
                            with zipfile.ZipFile(win, "w") as zf:
                                for item in members:
                                    zf.write(folder / item, f"{prefix}/{item}")
                                if extra != "missing":
                                    info = zipfile.ZipInfo(name)
                                    if extra == "symlink":
                                        info.external_attr = 0o120777 << 16
                                    with warnings.catch_warnings():
                                        warnings.filterwarnings("ignore", "Duplicate name:", UserWarning)
                                        zf.writestr(info, b"target")
                        else:
                            with tarfile.open(lin, "w:gz") as tf:
                                for item in members:
                                    tf.add(folder / item, f"{prefix}/{item}")
                                if extra != "missing":
                                    info = tarfile.TarInfo(name)
                                    if extra == "symlink":
                                        info.type = tarfile.SYMTYPE
                                        info.linkname = "target"
                                    tf.addfile(info)
                        reject()
                corrupt = bytearray(good)
                if archive == lin:
                    corrupt[-8] ^= 1  # gzip trailer CRC, after the tar end markers
                else:
                    with zipfile.ZipFile(io.BytesIO(good)) as zf:
                        info = zf.infolist()[0]
                        corrupt[info.header_offset + 30 + len(info.filename) + info.compress_size // 2] ^= 32
                for kind, bad in (("CRC", corrupt), ("truncated", good[:-1]), ("partial", good[:len(good)//2])):
                    with self.subTest(platform=prefix, kind=kind):
                        archive.write_bytes(bad)
                        reject()
                archive.write_bytes(good)
            um.generate_manifest(version="1.2.3", out_path=out, release_dir=rel, no_sign=True)

    def test_failed_signing_keeps_previous_pair(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            ws, rel = _populate_payloads(root, "1.2.3")
            key = root / "test.key"
            _gen_minisign_keypair(key.with_suffix(".pub"), key)
            out = root / "manifest.json"
            _, sig = um.generate_manifest(out_path=out, workshop_dir=ws, version="1.2.3", sign_key=key)
            previous = out.read_bytes(), sig.read_bytes()
            with self.assertRaisesRegex(um.ManifestError, "minisign -S failed"):
                um.generate_manifest(out_path=out, release_dir=rel, version="1.2.3", sign_key=key,
                                     minisign_bin="/bin/false")
            with self.assertRaisesRegex(um.ManifestError, "minisign -S failed"):
                um.sign_manifest_file(out, key, minisign_bin="/bin/false")
            self.assertEqual((out.read_bytes(), sig.read_bytes()), previous)
            um.verify_manifest(out, pubkey=key.with_suffix(".pub"), workshop_dir=ws)

    def test_packaging_orders_use_identical_payloads_and_verified_signatures(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp) / "fixture checkout"
            release_tools = root / "tools/release"
            release_tools.mkdir(parents=True)
            for script in ("package_release.sh", "package_workshop.sh", "stage_reporter.sh", "updater_manifest.py"):
                shutil.copyfile(ROOT / "tools/release" / script, release_tools / script)
            # Keep the real packagers, manifest generator and minisign. Stand in for the
            # toolchain and compiled artifacts so no build, dist or reporter tree is used.
            _write(root / "workshop/modinfo.lua", 'version = "1.2.3"\n')
            _write(root / "dst/builds/active_build.json", '{"active_build":"770015","compatibility_builds":[]}')
            for relative in (
                "LICENSE", "workshop/modmain.lua", "workshop/modinfo_chs.lua", "workshop/modinfo_cht.lua",
                "workshop/README.txt", "tools/install.ps1", "tools/install.sh", "tools/sjprof.py",
                "tools/sjprof_lib/__init__.py", "tools/starvejit-prof", "bin/starvejit", "bin/starvejit.exe",
                "dst/scripts/starvejit-dst-win64-install", "dst/scripts/starvejit-dst-win64-uninstall",
                "dst/scripts/starvejit-dst-win64-install.bat", "dst/scripts/starvejit-dst-win64-uninstall.bat",
                "dst/scripts/starvejit-dst-win64-diagnose.bat", "dst/scripts/starvejit-dst-launch",
                "lib/win64/dbghelp.dll", "lib/libstarvejit.so", "lib/libstarvejit_dst.so",
            ):
                _write(root / relative, relative)
            for directory, exe in (("lib/win64/StarveJIT", "StarveJITReporter.exe"),
                                   ("lib/StarveJIT", "starvejit-reporter")):
                _write(root / directory / exe, "reporter stand-in")
                _write(root / directory / "reporter.version", "1.2.3\n")
                _write(root / directory / "dsn.txt", "https://fixture@127.0.0.1/1\n")
            _write(root / "tools/dst_build/cli.py", 'import sys\nsys.exit(sys.argv[1] != "check-runtime")\n')
            _write(root / "bin/llvm-strip", '#!/bin/sh\ncp -- "$4" "$3"\n').chmod(0o755)
            objdump = _write(root / "bin/objdump", '#!/bin/sh\necho "DLL Name: KERNEL32.dll"\n')
            objdump.chmod(0o755)
            home = root / "home"
            pub = release_tools / "updater_primary.pub"
            _gen_minisign_keypair(pub, home / ".config/starvejit/keys/updater_primary.key")
            env = dict(HOME=str(home), PATH=f"{root}/bin:{os.environ['PATH']}", WIN64_OBJDUMP=str(objdump),
                       TMPDIR=tmp, STARVEJIT_REPORTS="0", PYTHONDONTWRITEBYTECODE="1")

            def pack(kind, *, fails=False):
                if kind == "release":
                    cmd = [release_tools / "package_release.sh", "--out", rel, "--workshop-dir", ws]
                else:
                    cmd = [release_tools / "package_workshop.sh", "--out", ws, "--release-dir", rel]
                result = subprocess.run(["bash", *cmd], env=env, cwd=root, stdin=subprocess.DEVNULL,
                                        capture_output=True, text=True, timeout=30)
                self.assertEqual(result.returncode != 0, fails, result.stderr)

            results = []
            for first, second in (("workshop", "release"), ("release", "workshop")):
                with self.subTest(first=first):
                    rel = root / first / "release files"
                    ws = root / first / "Workshop files"
                    pack(first)
                    pack(second)
                    for name in ("manifest.json", "manifest.json.minisig"):
                        self.assertEqual((ws / name).read_bytes(), (rel / name).read_bytes())
                    for dest in (rel, ws):
                        um.verify_manifest(dest / "manifest.json", pubkey=pub, workshop_dir=ws, release_dir=rel)
                        subprocess.run(["sha256sum", "--check", "--strict", "--quiet", "SHA256SUMS.txt"],
                                       cwd=dest, env=env, timeout=10, check=True)
                    # Independent signatures may have different digests.
                    results.append(((ws / "manifest.json").read_bytes(),
                                    (ws / "SHA256SUMS.txt").read_text().splitlines()[:-1],
                                    (rel / "SHA256SUMS.txt").read_text().splitlines()[:-1]))
            self.assertEqual(results[0], results[1])

            # A checksum file is not proof that an output directory belongs to StarveJIT.
            old_ws, old_rel = ws, rel
            ws = rel = root / "unrelated"
            keep = _write(ws / "notes", "user data")
            _write(ws / "SHA256SUMS.txt", "another package")
            for kind in ("release", "workshop"):
                pack(kind, fails=True)
                self.assertEqual(keep.read_text(), "user data")
            ws, rel = old_ws, old_rel

            # Rebuilding a complete destination must also be supported.
            pack("release")
            pack("workshop")
            self.assertEqual((rel / "manifest.json.minisig").read_bytes(), (ws / "manifest.json.minisig").read_bytes())

            # A failed rebuild must not publish anything over the previous pair.
            _write(root / "lib/StarveJIT/starvejit-reporter", b"SJ_TEST_UPDATER")
            for kind in ("workshop", "release"):
                pack(kind, fails=True)
            for dest in (rel, ws):
                subprocess.run(["sha256sum", "--check", "--strict", "--quiet", "SHA256SUMS.txt"],
                               cwd=dest, env=env, timeout=10, check=True)

    def test_stage_reporter_blocks_test_fixture_markers(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            for marker in (
                b"SJ_TEST_SOCKET",
                b"SJ_TEST_REPORTS",
                b"SJ_TEST_UPDATER_BASE_URL",
                b"SJ_TEST_PRIMARY_PUB",
                "SJ_TEST_PROXY_DLL".encode("utf-16le"),
                "SJ_TEST_INJECTED_DLL".encode("utf-16le"),
            ):
                for platform, exe in (("win64", "StarveJITReporter.exe"), ("linux", "starvejit-reporter")):
                    src = base / f"src_{platform}"
                    out = base / f"out_{platform}"
                    _write(
                        src / "dsn.txt",
                        b"https://fixture@127.0.0.1/1\n",
                    )
                    _write(src / "reporter.version", b"1.3.2\n")
                    _write(src / exe, b"binary-header-" + marker + b"-trailer")
                    env = {
                        **os.environ,
                        "ROOT_DIR": str(ROOT),
                        "SJ_REPORTER_DIR": str(src),
                        "SJ_REPORTER_LINUX_DIR": str(src),
                    }
                    res = subprocess.run(
                        [
                            "bash",
                            "-c",
                            f'source "{ROOT / "tools/release/stage_reporter.sh"}" && '
                            f'stage_reporter "{out}" "1.3.2" "{platform}"',
                        ],
                        env=env,
                        capture_output=True,
                        text=True,
                        check=False,
                        timeout=10,
                    )
                    self.assertIn(f"Invalid {platform} reporter", res.stderr)
                    self.assertNotEqual(
                        res.returncode,
                        0,
                        f"stage_reporter failed to block {marker!r} on {platform}",
                    )

    def test_modmain_one_way_ready_version_badge(self) -> None:
        lua_driver = r"""
local entry = assert(arg[1])
local app_ver = assert(arg[2])
local lang = assert(arg[3])
local installed_ver = arg[4] ~= "" and arg[4] or nil
local expected_badge = assert(arg[5])
local has_native_getter = (arg[6] ~= nil and arg[6] ~= "-")
local current_native_ready = (has_native_getter and arg[6] ~= "") and arg[6] or nil
local deferred_ready = arg[7] and arg[7] ~= "" and arg[7] or nil

local opens, closes, invalid_io = 0, 0, false
local real_open = io.open
local safe_io = {
    open = function(path, mode)
        if path ~= "unsafedata/starvejit_updater_status.txt" or mode ~= "rb" then
            invalid_io = true
            error("unexpected file access")
        end
        local handle = real_open(path, mode)
        if not handle then return nil end
        opens = opens + 1
        return {
            read = function(_, count)
                if type(count) ~= "number" or count > 46 then
                    invalid_io = true
                    error("unbounded read")
                end
                return handle:read(count)
            end,
            close = function()
                closes = closes + 1
                handle:close()
            end,
        }
    end,
}

local noop = function() end
local label, text_colour, onmenu, popup, periodic_cb, periodic_cancelled
local GOLD_HI = { 0.96, 0.87, 0.53, 1 }
local GOLD_DIM = { 0.45, 0.45, 0.45, 1 }
local globals = setmetatable({
    APP_VERSION = app_ver,
    LOC = { GetLocaleCode = function() return lang end },
    RESOLUTION_X = 1920,
    RESOLUTION_Y = 1080,
    UICOLOURS = { GOLD_SELECTED = GOLD_HI, GOLD_UNIMPORTANT = GOLD_DIM },
    io = safe_io,
    TheFrontEnd = { PushScreen = function(_, dlg) popup = dlg end },
}, { __index = _G })

if installed_ver then
    globals.starvejit = {
        status = function() return true end,
        version = installed_ver,
        os = "Windows",
        arch = "x64",
    }
    if has_native_getter then
        globals.starvejit.updater_ready_version = function()
            return current_native_ready
        end
    end
end

local button = {
    SetText = function(_, txt) label = txt end,
    SetFont = noop, SetTextSize = noop,
    SetTextColour = function(_, c) text_colour = c end,
    SetTextFocusColour = noop, SetPosition = noop,
    text = { SetHAlign = noop, GetRegionSize = function() return 80, 20 end },
    SetOnClick = function(self, cb) self.click = cb end,
}
globals.require = function(mod)
    if mod == "widgets/textbutton" then return function() return button end end
    if mod == "screens/redux/popupdialog" then
        return function(title, body, buttons) return { title = title, body = body, buttons = buttons } end
    end
    error("unexpected module " .. tostring(mod))
end

local env = setmetatable({
    GLOBAL = globals,
    modinfo = { version = "1.3.2" },
    GetModConfigData = function(k) return k ~= "log_status" end,
    AddClassPostConstruct = function(_, fn) onmenu = fn end,
}, { __index = _G })

local function snapshot(t)
    local before = {}
    for k, v in pairs(t) do before[k] = v end
    return function()
        for k, v in pairs(t) do assert(before[k] == v, "leaked or changed global: " .. tostring(k)) end
        for k, v in pairs(before) do assert(t[k] == v, "removed global: " .. tostring(k)) end
    end
end
local check_lua, check_mod, check_game = snapshot(_G), snapshot(env), snapshot(globals)
setfenv(assert(loadfile(entry)), env)()
local screen = {
    fixed_root = { AddChild = function(_, b) return b end },
    OnBecomeActive = noop,
    inst = {
        DoPeriodicTask = function(_, period, fn)
            assert(period == 3.0)
            periodic_cb = fn
            return { Cancel = function() periodic_cancelled = true end }
        end,
    },
}
onmenu(screen)
if deferred_ready then
    assert(periodic_cb ~= nil, "expected 3s periodic poll while waiting for background update")
    current_native_ready = deferred_ready
    periodic_cb()
    assert(periodic_cancelled == true, "periodic poll must cancel itself once ready_version arrives")
end
assert(label == expected_badge, "got badge " .. tostring(label) .. ", expected " .. tostring(expected_badge))
button.click()
assert(popup and type(popup.title) == "string" and type(popup.body) == "string", "missing popup")
if has_native_getter then
    assert(not invalid_io and opens == 0 and closes == 0, "native C getter must bypass VFS io.open")
else
    assert(not invalid_io and opens > 0 and opens == closes, "unexpected status I/O")
end
local ready = expected_badge:match("^StarveJIT v([%d%.]+)")
if ready then
    assert(text_colour == GOLD_HI, "staged update badge must be highlighted in GOLD_SELECTED")
    assert(popup.title:find("v" .. ready, 1, true), "staged badge opened the wrong dialog")
    assert(popup.body:find("STARVEJIT_AUTO_UPDATE=0", 1, true))
    assert(popup.body:find("bin64/StarveJIT/updates.disabled", 1, true))
end
-- The documented console command is the only intentional game-global export.
assert(type(globals.StarveJITStatus) == "function")
globals.StarveJITStatus = nil
check_game()
check_mod()
check_lua()
"""
        with tempfile.TemporaryDirectory() as tmp:
            cwd = Path(tmp)
            driver = _write(cwd / "driver.lua", lua_driver)
            status_file = _write(cwd / "unsafedata/starvejit_updater_status.txt", "ready_version=2.0.0\n")
            modmain = str(ROOT / "workshop/modmain.lua")

            expected_locales = {
                "en": "StarveJIT v2.0.0 (Restart to activate)",
                "zh": "StarveJIT v2.0.0（重启生效）",
                "zht": "StarveJIT v2.0.0（重啟生效）",
                "ko": "StarveJIT v2.0.0 (재시작 시 적용)",
            }
            def check_badge(expected, *, lang="en", installed="", build="770015",
                            native="-", deferred=""):
                before = status_file.read_bytes()
                subprocess.run(
                    ["lua5.1", str(driver), modmain, build, lang, installed, expected, native, deferred],
                    cwd=cwd, check=True, timeout=5,
                )
                self.assertEqual(status_file.read_bytes(), before)

            for loc, badge in expected_locales.items():
                with self.subTest(locale=loc):
                    check_badge(badge, lang=loc)
                    check_badge(badge, lang=loc, build="999999")
                    check_badge(badge, lang=loc, installed="StarveJIT 1.2.10")
                    check_badge(badge, lang=loc, installed="StarveJIT 1.3.2")
                    # C-native getter bypasses VFS io.open completely (even if unsafedata disagrees)
                    check_badge(badge, lang=loc, installed="StarveJIT 1.3.2", native="2.0.0")
                    # Live 3s periodic refresh updates the badge when staging finishes mid-menu
                    check_badge(badge, lang=loc, installed="StarveJIT 1.3.2", native="", deferred="2.0.0")

            # Native getter overrides untrusted unsafedata file (which still says 2.0.0)
            check_badge("StarveJIT 1.3.2", installed="StarveJIT 1.3.2", native="")
            check_badge("StarveJIT 1.3.2", installed="StarveJIT 1.3.2", native="01.9.0")
            check_badge("StarveJIT 1.3.2", installed="StarveJIT 1.3.2", native="1.3.2")

            for version in ("1.2.10", "1.2.9"):
                status_file.write_text(f"ready_version={version}\n", encoding="utf-8")
                check_badge("StarveJIT 1.2.10 (Update)", installed="StarveJIT 1.2.10")
            maximum = "999999999.999999999.999999999"
            status_file.write_bytes(f"ready_version={maximum}\r\n".encode())
            check_badge(f"StarveJIT v{maximum} (Restart to activate)")
            record = b"ready_version=2.0.0"
            for bad in (
                b"", b"ready_version=", b"ready_version=01.9.0\n", b"ready_version=2.1\n",
                b"ready_version=2.x.3\n", b"ready_version=1234567890.2.3\n", b"ready_version=2.0.0-beta\n",
                b" " + record + b"\n", record, record + b"\r", record + b"\0\n", record + b"\x1aextra\n",
                record + b"\n" + record + b"\n", record + b"\r\nready_version=3.0.0\r\n",
                b"other=1\n" + record, record + b"\n\n", record + b"\n" + b"x" * (1 << 20),
            ):
                with self.subTest(status=bad[:50]):
                    status_file.write_bytes(bad)
                    check_badge("Install StarveJIT")


if __name__ == "__main__":
    unittest.main()
