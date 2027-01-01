"""Offline installer tests. Run with python3 tests/dst/test_linux_setup.py."""
import fcntl
import hashlib
import io
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
from unittest import mock
import zipfile

REPO = Path(__file__).resolve().parents[2]
INSTALL = REPO / "tools/install.sh"
CLIENT = "dontstarve_steam_x64.exe"
SERVER = "dontstarve_dedicated_server_nullrenderer_x64"
GAME = "Don't Starve Together"
WORKSHOP = "workshop/content/322330/3853257361"
OVERRIDE = '"dbghelp"="native,builtin"'
REG = ('WINE REGISTRY Version 2\n'
       r'[Software\\Wine\\AppDefaults\\dontstarve_steam_x64.exe\\DllOverrides] 123'
       '\n"dinput8"="builtin"\n"dbghelp"="builtin"\n')
PROXY = b"MZ [StarveJIT pid=... Lua 5.1 C API entrypoints redirected"


def write(path, data=b""):
    path.parent.mkdir(exist_ok=True, parents=True)
    path.write_bytes(data if isinstance(data, bytes) else data.encode())
    return path


def game(lib, name=GAME, exe=CLIENT):
    root = lib / "steamapps/common" / name
    write(root / "bin64" / exe)
    return root


def registry(lib):
    return write(lib / "steamapps/compatdata/322330/pfx/user.reg", REG)


def package(root):
    root.mkdir(parents=True, exist_ok=True)
    shutil.copy(INSTALL, root / "install_linux.sh")
    for cmd in ("install", "uninstall"):
        shutil.copy(REPO / "dst" / "scripts" / ("starvejit-dst-win64-" + cmd), root / (cmd + "_proton.sh"))
    write(root / "bin64/dbghelp.dll", PROXY)
    write(root / "linux64/starvejit-dst-launch", '#!/bin/sh\n# libstarvejit_dst.so\n')
    for so in ("libstarvejit.so", "libstarvejit_dst.so"):
        write(root / "linux64" / so, b"test library")
    for directory, exe in (("bin64", "StarveJITReporter.exe"), ("linux64", "starvejit-reporter")):
        for name in ("reporter.version", "dsn.txt", exe):
            write(root / directory / "StarveJIT" / name, b"fixture")
    return root


def installer_module():
    source = INSTALL.read_text(encoding="utf-8").split("<<'PY'\n", 1)[1].rsplit("\ntry:\n    main(", 1)[0]
    setup = {}
    exec(compile(source, str(INSTALL), "exec"), setup)
    return setup


class Launcher(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.tools = self.root / "Don't Starve: tools"
        self.tools.mkdir()
        self.launch = self.tools / "starvejit-dst-launch"
        shutil.copy(REPO / "dst/scripts/starvejit-dst-launch", self.launch)
        # A loadable, inert library makes loader diagnostics meaningful.
        self.lib = self.tools / "libstarvejit_dst.so"
        subprocess.run(["cc", "-shared", "-fPIC", "-x", "c", "-", "-o", self.lib],
                       input=b"int fixture;\n", check=True, timeout=15)
        self.server = write(self.root / "game bin" / SERVER, r'''#!/bin/bash
printf '%s\0' "${LD_PRELOAD-unset}" "${LD_PRELOAD_X-unset}" "$@" >"$LOG/server"
[[ ${LD_PRELOAD%%:*} -ef "$LIB" ]] && touch "$LOG/loaded"
exit 0
''')
        self.worker = write(self.tools / "StarveJIT/starvejit-reporter", r'''#!/bin/sh
printf '%s\0' "${LD_PRELOAD-unset}" "${LD_PRELOAD_X-unset}" "$@" >>"$LOG/apply"
exit "${WORKER_RC:-0}"
''')
        self.server.chmod(0o755)
        self.worker.chmod(0o755)
        self.env = dict(STARVEJIT_REPORTS="0", PYTHONDONTWRITEBYTECODE="1", TMPDIR=str(self.root),
                        PATH=os.defpath, LOG=str(self.root),
                        LIB=str(self.lib), LD_PRELOAD="libm.so.6", LD_PRELOAD_X="keep")
        self.args = ["-console", "-ugc_directory", "Don't Starve/UGC", "-cluster", "Cluster 1",
                     "-shard", "Caves", "-other", "two words", "", "*"]

    def run_launch(self, *argv):
        for name in ("server", "loaded", "apply"):
            (self.root / name).unlink(missing_ok=True)
        result = subprocess.run(["bash", self.launch, *argv], cwd=self.root, env=self.env,
                                check=True, text=True, capture_output=True, timeout=10)
        self.assertNotIn("cannot be preloaded", result.stderr)
        return result

    def logged(self, name):
        return (self.root / name).read_bytes().decode().split("\0")[:-1]

    def test_wrappers_target_resolution_and_apply_local(self):
        cpu = str(min(os.sched_getaffinity(0)))
        search = f"PATH={self.server.parent}:{self.env['PATH']}"
        for command in (
            [self.server],
            ["env", "-u", "UNUSED", f"DECOY={self.server}", search, SERVER],
            ["nice", "-n", "0", "--", self.server],
            ["taskset", "-c", cpu, self.server],
            ["stdbuf", "-oL", "-e", "0", self.server],
            ["env", search, "nice", "--adjustment=0", "taskset", "--cpu-list", cpu,
             "stdbuf", "--output=L", "--", SERVER],
        ):
            with self.subTest(command=command):
                self.run_launch(*command, *self.args)
                self.assertEqual(self.logged("apply"), [
                    "unset", "keep", "--apply-local", str(self.tools), "server", str(self.server),
                    "--ugc-dir", "Don't Starve/UGC", "--cluster", "Cluster 1", "--shard", "Caves"])
                preload, sentinel, *args = self.logged("server")
                self.assertTrue((self.root / "loaded").exists(), preload)
                # stdbuf may replace LD_PRELOAD. Retain the preload it passes to DST.
                self.assertIn("libstdbuf" if "stdbuf" in command else "libm.so.6", preload)
                self.assertEqual(sentinel, "keep")
                self.assertEqual(args, self.args)

        self.run_launch("env", "-i", "STARVEJIT_REPORTS=0", "PYTHONDONTWRITEBYTECODE=1",
                        f"TMPDIR={self.root}", f"LOG={self.root}", f"LIB={self.lib}", search, SERVER)
        self.assertEqual(self.logged("apply")[:3], ["unset", "unset", "--apply-local"])
        self.assertTrue((self.root / "loaded").exists())
        self.env.update(PATH=search[5:], WORKER_RC="1")
        result = self.run_launch(SERVER, "-cluster", "-flag-like", "-shard", "Master")
        self.assertIn("local update failed", result.stderr)
        self.assertEqual(self.logged("apply")[-4:], ["--cluster", "-flag-like", "--shard", "Master"])
        self.assertEqual(self.logged("server")[2:], ["-cluster", "-flag-like", "-shard", "Master"])

    def test_disabled_and_non_server_commands(self):
        for opt in ("0", "FaLsE", "OFF", "no"):
            self.run_launch("env", "STARVEJIT_AUTO_UPDATE=" + opt, self.server)
            self.assertFalse((self.root / "apply").exists())
            self.assertTrue((self.root / "loaded").exists())
        marker = write(self.worker.parent / "updates.disabled")
        self.run_launch(self.server)
        self.assertFalse((self.root / "apply").exists())
        self.assertTrue((self.root / "loaded").exists())
        marker.unlink()
        # The native updater uses lstat, so a dangling opt-out still counts.
        marker.symlink_to("missing")
        self.run_launch(self.server)
        self.assertFalse((self.root / "apply").exists())
        self.assertTrue((self.root / "loaded").exists())
        marker.unlink()
        self.run_launch(self.server, "-cluster")
        self.assertFalse((self.root / "apply").exists())
        self.assertEqual(self.logged("server")[2:], ["-cluster"])
        helper = self.root / "helper"
        shutil.copy(self.server, helper)
        for command in ([helper, self.server], ["env", "nice", helper, self.server],
                        ["env", "STARVEJIT_DST_DISABLE=1", self.server]):
            with self.subTest(command=command):
                self.run_launch(*command)
                self.assertFalse((self.root / "apply").exists())
                self.assertEqual(self.logged("server")[:2], ["libm.so.6", "keep"])

        self.worker.unlink()
        self.run_launch(self.server)
        self.assertTrue((self.root / "loaded").exists())
        self.lib.unlink()
        self.env["STARVEJIT_DST_DISABLE"] = "1"
        self.run_launch(self.server)
        self.assertEqual(self.logged("server")[:2], ["libm.so.6", "keep"])


class Setup(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.home = Path(tmp.name)
        self.steam = self.home / ".local/share/Steam"
        self.second = self.home / "SD 卡 [1] $USER!"
        self.pkg = package(self.home / "压缩包 [zip]")
        self.env = {"STARVEJIT_REPORTS": "0", "PYTHONDONTWRITEBYTECODE": "1", "TMPDIR": str(self.home),
                    "HOME": str(self.home), "PATH": os.environ["PATH"],
                    "XDG_DATA_DIRS": str(self.home / "xdg"), "LANG": "C.UTF-8"}

    def invoke(self, *args, script=INSTALL, fail=False, pipe=False):
        cmd = ["bash", "-s", "--"] if pipe else ["bash", str(script)]
        res = subprocess.run([*cmd, *args], env=self.env, cwd=self.home, text=True,
                             capture_output=True, input=INSTALL.read_text() if pipe else "",
                             timeout=12)
        self.assertEqual(res.returncode != 0, fail, res.stdout + res.stderr)
        return res.stdout + res.stderr

    def library(self):
        write(self.steam / "steamapps/libraryfolders.vdf",
              f'"libraryfolders" {{ "1" {{ "path" "{self.second}" }} }}')

    def test_moved_game_and_empty_old_prefix(self):
        self.library()
        old_reg = registry(self.steam)
        old_reg.unlink()
        dst = game(self.second)
        reg = registry(self.second)
        args = ["--proton", "--package", self.pkg]
        out = self.invoke(*args, "--dry-run", pipe=True)
        self.assertIn(str(reg), out)
        self.assertFalse((dst / "bin64/dbghelp.dll").exists())
        self.assertEqual(reg.read_text(), REG)
        self.invoke(*args, pipe=True)
        self.assertEqual((dst / "bin64/dbghelp.dll").read_bytes(), PROXY)
        self.assertFalse(old_reg.exists())
        self.assertEqual(reg.read_text().count(OVERRIDE), 2)
        self.invoke("--uninstall", "--proton", pipe=True)
        self.assertEqual(reg.read_text(), REG)

    def test_manifest_beats_stale_files_and_wrong_prefix(self):
        self.library()
        ghost = game(self.steam)
        old_reg = registry(self.steam)
        dst = game(self.second, "My DST")
        write(self.second / "steamapps/appmanifest_322330.acf",
              '"AppState" { "appid" "322330" "installdir" "My DST" }')
        reg = registry(self.second)
        self.invoke(script=self.pkg / "install_proton.sh")
        self.assertEqual(old_reg.read_text(), REG)
        self.assertFalse((ghost / "bin64/dbghelp.dll").exists())
        self.assertTrue((dst / "bin64/dbghelp.dll").is_file())
        self.assertIn(OVERRIDE, reg.read_text())
        self.invoke(script=self.pkg / "uninstall_proton.sh")
        self.assertEqual(reg.read_text(), REG)

    def test_root_variants(self):
        for rel in (".steam/root", ".steam/steam", ".steam/debian-installation",
                    ".var/app/com.valvesoftware.Steam/data/Steam",
                    ".var/app/com.valvesoftware.Steam/.local/share/Steam",
                    "snap/steam/common/.local/share/Steam", "custom/Steam"):
            with self.subTest(root=rel):
                root = self.home / rel
                self.env["XDG_DATA_HOME"] = str(self.home / "custom")
                dst = game(root)
                reg = registry(root)
                out = self.invoke("--dry-run", script=self.pkg / "install_proton.sh")
                self.assertIn(str(dst), out)
                self.assertIn(str(reg), out)
                (dst / "bin64" / CLIENT).unlink()
                reg.unlink()

    def test_desktop_and_legacy_vdf(self):
        custom = self.home / "custom Steam"
        write(custom / "config/libraryfolders.vdf", f'"1" "{self.second}"')
        dst = game(self.second)
        registry(self.second)
        write(self.home / "xdg/applications/steam.desktop",
              f'[Desktop Entry]\nName=Steam\nExec=env TEST=foo "{custom}/steam.sh" %U\n')
        write(self.home / ".local/share/applications/dst.desktop",
              f'[Desktop Entry]\nExec=steam steam://rungameid/322330 ; touch "{self.home}/bad"\n')
        self.assertIn(str(dst), self.invoke("--dry-run", script=self.pkg / "install_proton.sh"))
        self.assertFalse((self.home / "bad").exists())

    def test_custom_protocol_handler_and_symlinked_aliases(self):
        root = self.home / "My Games"
        dst = game(root)
        reg = registry(root)
        write(self.home / "xdg/applications/custom.desktop",
              f'[Desktop Entry]\nName=Games\nMimeType=x-scheme-handler/steam;\n'
              f'Path={root}\nExec=games %U\n')
        self.assertIn(str(dst), self.invoke("--proton", "--dry-run"))
        (self.home / ".steam").mkdir()
        for alias in ("root", "steam"):
            (self.home / ".steam" / alias).symlink_to(root)
        self.assertEqual(self.invoke("--proton", "--dry-run").count(f"Proton registry: {reg}\n"), 1)

    def test_ambiguous_and_manual_paths(self):
        self.library()
        a, b = game(self.steam), game(self.second)
        first, second = registry(self.steam), registry(self.second)
        install = self.pkg / "install_proton.sh"
        self.assertIn("--dst-dir", self.invoke(script=install, fail=True))
        self.invoke(b, self.home / "missing", script=install, fail=True)
        self.assertFalse((b / "bin64/dbghelp.dll").exists())
        self.invoke(b / "bin64", script=install)
        self.assertIn(OVERRIDE, second.read_text())
        self.assertEqual(first.read_text(), REG)
        self.assertFalse((a / "bin64/dbghelp.dll").exists())
        self.invoke(b, second.parent.parent, script=self.pkg / "uninstall_proton.sh")
        self.assertEqual(second.read_text(), REG)
        self.env.update(DST_DIR=str(b), COMPAT_DIR=str(first.parent))
        self.invoke(script=install)
        self.assertEqual(second.read_text(), REG)
        self.assertIn(OVERRIDE, first.read_text())

    def test_ambiguous_prefix_and_first_launch(self):
        self.library()
        reg1 = registry(self.steam)
        reg2 = registry(self.second)
        dst = game(self.home / "third")
        install = self.pkg / "install_proton.sh"
        self.assertIn("--compat-dir", self.invoke(dst, script=install, fail=True))
        reg1.unlink()
        self.invoke(dst, script=install)
        self.assertIn(OVERRIDE, reg2.read_text())
        self.invoke(dst, script=self.pkg / "uninstall_proton.sh")
        reg2.unlink()
        self.assertIn("WINEDLLOVERRIDES", self.invoke(dst, script=install))
        self.assertFalse(reg2.exists())

    def test_preserve_existing_dll_and_user_changes(self):
        dst = game(self.steam)
        dll = write(dst / "bin64/dbghelp.dll", b"third party")
        reg = registry(self.steam)
        install, remove = self.pkg / "install_proton.sh", self.pkg / "uninstall_proton.sh"
        self.invoke(script=install)
        once = reg.read_text()
        self.invoke(script=install)
        self.assertEqual(once, reg.read_text())
        self.invoke(script=remove)
        self.invoke(script=remove)
        self.assertEqual(dll.read_bytes(), b"third party")
        self.assertEqual(reg.read_text(), REG)
        reg.write_text(REG.replace('"dbghelp"="builtin"', '"dbghelp"="native"'))
        self.invoke(script=install)
        self.invoke(script=remove)
        self.assertIn('"dbghelp"="native"', reg.read_text())
        self.invoke(script=install)
        reg.write_text(reg.read_text().replace(OVERRIDE, '"dbghelp"="manual"'))
        self.invoke(script=remove)
        self.assertIn('"dbghelp"="manual"', reg.read_text())
        write(dll.with_name("dbghelp.dll.bak"), b"keep")
        self.invoke(script=install, fail=True)
        self.assertEqual(dll.read_bytes(), b"third party")

    def test_cross_library_prefix_and_replaced_dll(self):
        dst = game(self.steam)
        default, custom = registry(self.steam), registry(self.second)
        dll = dst / "bin64/dbghelp.dll"
        self.invoke(dst, custom.parent, script=self.pkg / "install_proton.sh")
        custom.write_text(custom.read_text().replace(OVERRIDE, '"dbghelp"="manual"'))
        self.invoke(script=self.pkg / "install_proton.sh")
        self.assertIn(OVERRIDE, custom.read_text())
        write(dll, b"new third-party DLL")
        self.invoke(script=self.pkg / "uninstall_proton.sh")
        self.assertEqual(default.read_text(), REG)
        self.assertIn('"dbghelp"="manual"', custom.read_text())
        self.assertEqual(dll.read_bytes(), b"new third-party DLL")
        self.assertFalse((dst / "bin64/StarveJIT").exists())

    def test_moved_library_and_explicit_prefix_change(self):
        dst = game(self.steam)
        local, custom = registry(self.steam), registry(self.second)
        install = self.pkg / "install_proton.sh"
        self.invoke(dst, custom.parent, script=install)
        self.invoke(dst, local.parent, script=self.pkg / "uninstall_proton.sh", fail=True)
        self.assertIn(OVERRIDE, custom.read_text())
        self.invoke(dst, local.parent, script=install)
        self.assertEqual(custom.read_text(), REG)
        self.assertIn(OVERRIDE, local.read_text())
        moved = self.home / "moved"
        self.steam.rename(moved)
        self.invoke(moved / dst.relative_to(self.steam), script=self.pkg / "uninstall_proton.sh")
        self.assertEqual((moved / local.relative_to(self.steam)).read_text(), REG)

    def test_missing_dll_and_modified_backup(self):
        dst = game(self.steam)
        reg = registry(self.steam)
        dll = write(dst / "bin64/dbghelp.dll", b"original")
        self.invoke(script=self.pkg / "install_proton.sh")
        backup = write(dll.with_name("dbghelp.dll.bak"), b"modified")
        self.invoke("--uninstall", "--proton", fail=True)
        self.assertEqual(dll.read_bytes(), PROXY)
        self.assertEqual(backup.read_bytes(), b"modified")
        backup.write_bytes(b"original")
        dll.unlink()
        self.invoke("--uninstall", "--proton")
        self.assertEqual(dll.read_bytes(), b"original")
        self.assertEqual(reg.read_text(), REG)

    def test_reinstall_with_existing_prefix(self):
        dst = game(self.steam)
        reg = registry(self.steam)
        self.invoke(script=self.pkg / "install_proton.sh")
        shutil.rmtree(dst)
        other = game(self.second)
        self.invoke(other, reg.parent, script=self.pkg / "install_proton.sh", fail=True)
        self.assertFalse((other / "bin64/dbghelp.dll").exists())
        game(self.steam)
        self.invoke(script=self.pkg / "install_proton.sh")
        self.invoke(script=self.pkg / "uninstall_proton.sh")
        self.assertEqual(reg.read_text(), REG)

    def test_upgrade_legacy_registry_backup(self):
        dst = game(self.steam)
        write(dst / "bin64/dbghelp.dll", PROXY + b" old")
        reg = registry(self.steam)
        backup = write(reg.with_name("user.reg.starvejit.bak"), REG)
        reg.write_text(REG.replace('"dbghelp"="builtin"', OVERRIDE))
        self.invoke(script=self.pkg / "install_proton.sh")
        self.invoke(script=self.pkg / "uninstall_proton.sh")
        self.assertEqual(reg.read_text(), REG)
        self.assertEqual(backup.read_text(), REG)

    def test_rollback_on_late_write_failure(self):
        dst = game(self.steam)
        reg = registry(self.steam)
        dll = write(dst / "bin64/dbghelp.dll", b"original")
        dll.chmod(0o640)
        game(self.steam, GAME + " Dedicated Server", SERVER)
        # The first target creates a regular file here. Trying to create
        # the server directory at that path must roll back both targets.
        self.env["STARVEJIT_SERVER_DIR"] = str(dst / "bin64/StarveJIT/StarveJITReporter.exe")
        out = self.invoke("--package", self.pkg, fail=True)
        self.assertIn(f"Write {reg}\n", out)
        self.assertEqual(reg.read_text(), REG)
        self.assertEqual(list(reg.parent.iterdir()), [reg])
        self.assertEqual(dll.read_bytes(), b"original")
        self.assertEqual(dll.stat().st_mode & 0o777, 0o640)
        self.assertEqual(sorted(p.name for p in dll.parent.iterdir()), ["dbghelp.dll", CLIENT])

    def test_one_liner_both_targets_and_server_uninstall_without_game(self):
        self.library()
        dst = game(self.second)
        registry(self.second)
        server = game(self.second, "Custom Server", SERVER)
        write(self.second / "steamapps/appmanifest_343050.acf", '"installdir" "Custom Server"')
        ws = package(self.second / "steamapps" / WORKSHOP)
        self.invoke(pipe=True)
        srv = self.home / ".local/share/StarveJIT"
        self.assertTrue((srv / "starvejit-dst-launch").is_file())
        self.assertTrue((dst / "bin64/dbghelp.dll").is_file())
        self.assertEqual((srv / "libstarvejit.so").read_bytes(),
                         (ws / "linux64/libstarvejit.so").read_bytes())
        keep = write(srv / "custom.cfg", "keep")
        (server / "bin64" / SERVER).unlink()
        self.invoke("--uninstall", "--server", pipe=True)
        self.assertFalse((srv / "starvejit-dst-launch").exists())
        self.assertEqual(keep.read_text(), "keep")
        self.assertTrue((dst / "bin64/dbghelp.dll").is_file())
        self.invoke("--uninstall", "--proton", pipe=True)
        self.assertFalse((dst / "bin64/dbghelp.dll").exists())

    def test_external_server_install(self):
        server = game(self.home, "SteamCMD", SERVER)
        dest = self.home / "runtime"
        self.env["STARVEJIT_SERVER_DIR"] = str(dest)
        self.invoke("--server-dir", server / "bin64" / SERVER, "--package", self.pkg)
        self.assertTrue(os.access(dest / "starvejit-dst-launch", os.X_OK))
        self.invoke("--server", "--uninstall")
        self.assertFalse(dest.exists())
        write(dest / "libstarvejit.so", b"unrelated")
        self.invoke("--server", "--uninstall", fail=True)
        self.assertEqual((dest / "libstarvejit.so").read_bytes(), b"unrelated")

    def test_incomplete_package_and_stale_workshop(self):
        dst = game(self.steam)
        reg = registry(self.steam)
        ws = package(self.steam / "steamapps" / WORKSHOP)
        for bad_rt in (b"libwinpthread-1.dll", b"libssp-0.dll", b"libgomp-1.dll"):
            write(ws / "bin64/dbghelp.dll", PROXY + b"\x00" + bad_rt + b"\x00")
            self.invoke("--package", ws, "--proton", fail=True)
        preview = self.invoke("--dry-run", "--proton")
        self.assertIn("GitHub", preview)
        self.assertIn(f"Write {dst}/bin64/dbghelp.dll", preview)
        (self.pkg / "bin64/StarveJIT/dsn.txt").unlink()
        self.invoke(script=self.pkg / "install_proton.sh", fail=True)
        shutil.rmtree(self.pkg / "bin64/StarveJIT")
        self.invoke(script=self.pkg / "install_proton.sh", fail=True)
        self.assertFalse((dst / "bin64/dbghelp.dll").exists())
        self.assertEqual(reg.read_text(), REG)

    def test_legacy_proton_uninstall_with_missing_or_replaced_dll(self):
        dst = game(self.steam)
        reg = registry(self.steam)
        # Simulate legacy v1.1.3 install (no proton-install.json): reporter dir +
        # user.reg override + user.reg.starvejit.bak, with dbghelp.dll deleted by AV.
        for name in ("StarveJITReporter.exe", "reporter.version", "dsn.txt"):
            write(dst / "bin64/StarveJIT" / name, b"fixture")
        write(reg.with_name("user.reg.starvejit.bak"), REG)
        reg.write_text(REG.replace('"dbghelp"="builtin"', OVERRIDE))
        self.invoke(script=self.pkg / "uninstall_proton.sh")
        self.assertFalse((dst / "bin64/StarveJIT").exists())
        self.assertEqual(reg.read_text(), REG)

        # Same legacy layout, but dbghelp.dll was replaced by a third-party DLL.
        for name in ("StarveJITReporter.exe", "reporter.version", "dsn.txt"):
            write(dst / "bin64/StarveJIT" / name, b"fixture")
        dll = write(dst / "bin64/dbghelp.dll", b"third party")
        reg.write_text(REG.replace('"dbghelp"="builtin"', OVERRIDE))
        self.invoke(script=self.pkg / "uninstall_proton.sh")
        self.assertEqual(dll.read_bytes(), b"third party")
        self.assertFalse((dst / "bin64/StarveJIT").exists())
        self.assertEqual(reg.read_text(), REG)

        # Modern install where both dbghelp.dll and StarveJIT/ were deleted,
        # leaving only user.reg override + user.reg.starvejit.json.
        dll.unlink()
        self.invoke(script=self.pkg / "install_proton.sh")
        dll.unlink()
        shutil.rmtree(dst / "bin64/StarveJIT")
        self.assertTrue(reg.with_name("user.reg.starvejit.json").is_file())
        self.invoke(script=self.pkg / "uninstall_proton.sh")
        self.assertEqual(reg.read_text(), REG)
        self.assertFalse(reg.with_name("user.reg.starvejit.json").exists())

    def test_repo_layout_bin_install_linux_server(self):
        repo = self.home / "repo"
        (repo / "bin").mkdir(parents=True)
        shutil.copy(INSTALL, repo / "bin/install_linux.sh")
        write(repo / "lib/libstarvejit.so", b"vm-so")
        write(repo / "lib/libstarvejit_dst.so", b"dst-so")
        write(repo / "bin/starvejit-dst-launch", "#!/bin/sh\n# libstarvejit_dst.so\n")
        server = game(self.home, "RepoServer", SERVER)
        dest = self.home / "srv_tools"
        self.env["STARVEJIT_SERVER_DIR"] = str(dest)
        self.invoke("--server", "--server-dir", server, script=repo / "bin/install_linux.sh")
        self.assertEqual((dest / "libstarvejit.so").read_bytes(), b"vm-so")
        self.assertEqual((dest / "libstarvejit_dst.so").read_bytes(), b"dst-so")
        self.assertTrue(os.access(dest / "starvejit-dst-launch", os.X_OK))
        self.invoke("--server", "--uninstall", script=repo / "bin/install_linux.sh")
        self.assertFalse(dest.exists())

        # Also test fallback to dst/scripts/starvejit-dst-launch when bin/ launcher is absent.
        (repo / "bin/starvejit-dst-launch").unlink()
        write(repo / "dst/scripts/starvejit-dst-launch", "#!/bin/sh\n# libstarvejit_dst.so\n")
        self.invoke("--server", "--server-dir", server, script=repo / "bin/install_linux.sh")
        self.assertTrue((dest / "starvejit-dst-launch").is_file())
        self.invoke("--server", "--uninstall", script=repo / "bin/install_linux.sh")
        self.assertFalse(dest.exists())

    def test_server_dir_inside_win64_package_does_not_target_proton(self):
        dst = game(self.steam)
        reg = registry(self.steam)
        server = game(self.steam, GAME + " Dedicated Server", SERVER)
        win64_pkg = self.home / "win64-dst"
        win64_pkg.mkdir()
        shutil.copy(INSTALL, win64_pkg / "install_linux.sh")
        write(win64_pkg / "dbghelp.dll", PROXY)
        for name in ("StarveJITReporter.exe", "reporter.version", "dsn.txt"):
            write(win64_pkg / "StarveJIT" / name, b"fixture")
        # Even with DST_DIR set in env, explicit --server-dir must target server and fail cleanly.
        self.env["DST_DIR"] = str(dst)
        out = self.invoke("--dry-run", "--server-dir", server,
                          script=win64_pkg / "install_linux.sh", fail=True)
        self.assertIn("libstarvejit.so", out)
        self.assertNotIn("Proton game:", out)
        self.assertFalse((dst / "bin64/dbghelp.dll").exists())
        self.assertEqual(reg.read_text(), REG)

        # Symmetric: --dst-dir inside a linux-server-only package must not target server.
        srv_pkg = self.home / "linux-server"
        srv_pkg.mkdir()
        shutil.copy(INSTALL, srv_pkg / "install_linux.sh")
        write(srv_pkg / "libstarvejit.so", b"vm")
        write(srv_pkg / "libstarvejit_dst.so", b"dst")
        write(srv_pkg / "starvejit-dst-launch", "#!/bin/sh\n# libstarvejit_dst.so\n")
        self.env.pop("DST_DIR", None)
        self.env["DST_SERVER_DIR"] = str(server)
        out = self.invoke("--dry-run", "--dst-dir", dst,
                          script=srv_pkg / "install_linux.sh", fail=True)
        self.assertIn("dbghelp.dll", out)
        self.assertNotIn("Linux server tools:", out)

    def test_user_reg_uninstall_removes_time_only_section(self):
        dst = game(self.steam)
        reg = registry(self.steam)
        self.invoke(script=self.pkg / "install_proton.sh")
        # Simulate Wine rewriting user.reg with a #time=... metadata line under the
        # server DllOverrides section created by StarveJIT.
        srv_sec = r"[Software\\Wine\\AppDefaults\\dontstarve_dedicated_server_nullrenderer_x64.exe\\DllOverrides]"
        content = reg.read_text()
        idx = content.index(srv_sec)
        nl = content.index("\n", idx) + 1
        reg.write_text(content[:nl] + "#time=1dc6a1234567890\n" + content[nl:])
        self.invoke(script=self.pkg / "uninstall_proton.sh")
        after = reg.read_text()
        self.assertNotIn("dontstarve_dedicated_server_nullrenderer_x64.exe", after)
        self.assertNotIn("#time=1dc6a1234567890", after)
        self.assertEqual(after, REG)

    def test_proton_uninstall_restores_prior_dll_and_preserves_user_files(self):
        self.library()
        dst = game(self.second)
        reg = registry(self.second)
        dll = dst / "bin64/dbghelp.dll"
        dll.write_bytes(b"previous-third-party-dll")
        keep = dst / "bin64/StarveJIT/user-notes.txt"
        self.invoke("--proton", "--non-interactive", "--package", self.pkg)
        keep.write_text("User data must survive uninstall")
        self.assertTrue(dll.with_suffix(".dll.bak").is_file())
        self.invoke("--proton", "--non-interactive", "--uninstall")
        self.assertEqual(dll.read_bytes(), b"previous-third-party-dll")
        self.assertFalse(dll.with_suffix(".dll.bak").exists())
        self.assertTrue(keep.is_file())
        self.assertEqual(keep.read_text(), "User data must survive uninstall")
        self.assertEqual(reg.read_text(), REG)

    def test_documentation_removal_and_windows_oneliner_contracts(self):
        banned_phrases = (
            "remove dbghelp.dll & StarveJIT/",
            "delete **`dbghelp.dll`** and **`StarveJIT\\`**",
            "delete [b]dbghelp.dll[/b] and [b]StarveJIT/[/b]",
            "删除 **`dbghelp.dll`** 与 **`StarveJIT\\`**",
            "删除 [b]dbghelp.dll[/b] 与 [b]StarveJIT/[/b]",
            "刪除 [b]dbghelp.dll[/b] 與 [b]StarveJIT/[/b]",
            "[b]StarveJIT/[/b] 폴더를 삭제",
        )
        doc_paths = [
            REPO / "README.md",
            REPO / "README.en.md",
            REPO / "workshop/modmain.lua",
            REPO / "workshop/README.txt",
            REPO / "workshop/description_en.txt",
            REPO / "workshop/description_zh.txt",
            REPO / "workshop/description_zht.txt",
            REPO / "workshop/description_ko.txt",
        ]
        for path in doc_paths:
            txt = path.read_text(encoding="utf-8")
            for phrase in banned_phrases:
                self.assertNotIn(phrase, txt, f"{path} still contains unsafe manual deletion phrase: {phrase!r}")

        for readme in (REPO / "README.md", REPO / "README.en.md"):
            txt = readme.read_text(encoding="utf-8")
            self.assertIn("-DstDir", txt, f"{readme} must document -DstDir single-target option for install.ps1")
            self.assertIn("30..1000", txt, f"{readme} must document explicit FPS range 30..1000")
            self.assertNotIn("75..1000", txt, f"{readme} still lists 75..1000 instead of 30..1000")

    def test_partial_reporter_without_version_marker_and_unrelated_guard(self):
        real_reporter = b"MZ" + (b"\x00" * 64) + b"StarveJIT reporter: ok\x00starvejit-reporter/1.3.1\x00"
        real_linux_rep = b"\x7fELF" + (b"\x00" * 64) + b"StarveJIT reporter: ok\x00starvejit-reporter/1.3.1\x00"
        fixture_dsn = b"https://fixture@127.0.0.1/1\n"

        # 1. Proton: partial bin64/StarveJIT/StarveJITReporter.exe without dbghelp.dll or reporter.version
        dst = game(self.steam)
        reg = registry(self.steam)
        write(dst / "bin64/StarveJIT/StarveJITReporter.exe", real_reporter)
        self.invoke(script=self.pkg / "install_proton.sh")
        self.assertEqual((dst / "bin64/dbghelp.dll").read_bytes(), PROXY)
        self.assertTrue((dst / "bin64/StarveJIT/reporter.version").is_file())

        # Partial uninstall when dbghelp.dll and reporter.version were deleted manually
        (dst / "bin64/dbghelp.dll").unlink()
        (dst / "bin64/StarveJIT/reporter.version").unlink()
        write(dst / "bin64/StarveJIT/StarveJITReporter.exe", real_reporter)
        write(dst / "bin64/StarveJIT/dsn.txt", fixture_dsn)
        self.invoke(script=self.pkg / "uninstall_proton.sh")
        self.assertFalse((dst / "bin64/StarveJIT").exists())
        self.assertEqual(reg.read_text(), REG)

        # Genuinely unrelated file inside bin64/StarveJIT without reporter.version is still protected
        bad_exe = write(dst / "bin64/StarveJIT/StarveJITReporter.exe", b"MZ third-party binary")
        out = self.invoke(script=self.pkg / "install_proton.sh", fail=True)
        self.assertIn("Keeping unrelated file", out)
        self.assertEqual(bad_exe.read_bytes(), b"MZ third-party binary")
        self.invoke(script=self.pkg / "uninstall_proton.sh")
        self.assertEqual(bad_exe.read_bytes(), b"MZ third-party binary")
        shutil.rmtree(dst / "bin64/StarveJIT")

        # 2. Linux server: partial StarveJIT/starvejit-reporter without reporter.version
        server = game(self.home, "PartialSrv", SERVER)
        dest = self.home / "partial_srv_tools"
        self.env["STARVEJIT_SERVER_DIR"] = str(dest)
        write(dest / "StarveJIT/starvejit-reporter", real_linux_rep)
        write(dest / "StarveJIT/dsn.txt", fixture_dsn)
        self.invoke("--server", "--server-dir", server, "--package", self.pkg)
        self.assertTrue((dest / "StarveJIT/reporter.version").is_file())

    def test_online_download_uses_release_links(self):
        setup = installer_module()
        name = "StarveJIT-v9.9.9-win64-dst.zip"
        archive = io.BytesIO()
        with zipfile.ZipFile(archive, "w") as z:
            z.writestr(f"{name[:-4]}/dbghelp.dll", PROXY)
        base = "https://github.com/f1sherb0y/StarveJIT/releases/latest/download/"
        digest = hashlib.sha256(archive.getvalue()).hexdigest()
        files = {base + name: archive.getvalue(),
                 base + "SHA256SUMS.txt": f"{'0' * 64}  other-{name}\n{digest}  {name}\n".encode()}

        def fetch(request, timeout):
            return io.BytesIO(files[request.full_url])  # KeyError on any other URL

        with mock.patch("urllib.request.urlopen", fetch):
            self.assertEqual(setup["download"](True, ["dbghelp.dll"]), {"dbghelp.dll": PROXY})
            files[base + name] += b"tampered"
            with self.assertRaisesRegex(ValueError, "SHA-256"):
                setup["download"](True, ["dbghelp.dll"])

    def test_exact_workshop_source_components(self):
        dst = game(self.steam)
        registry(self.steam)
        state = dst / "bin64/StarveJIT/updater.state"
        for leaf, source in (("3853257361", "workshop"), ("workshop-3853257361", "workshop"),
                             ("38532573610", "standalone"), ("some-3853257361", "standalone"),
                             ("workshop-3853257361-old", "standalone"), ("workshop", "standalone")):
            with self.subTest(leaf=leaf):
                self.invoke("--proton", "--package", package(self.home / leaf))
                self.assertEqual(state.read_text(), f"install_source={source}\n")

    def test_bad_state_and_busy_updater_preserve_install(self):
        dst = game(self.steam)
        reg = registry(self.steam)
        dll = write(dst / "bin64/dbghelp.dll", b"third party")
        sj = dll.parent / "StarveJIT"
        engine = write(sj / "engines/2.0.0/dbghelp.dll", b"active")
        marker = write(sj / "updates.disabled", b"keep")
        state = sj / "updater.state"
        args = ["--proton", "--package", self.pkg]
        for bad in (b"", b"\xff", b"primary_revoked=1\0", b"primary_revoked=1\ninvalid\n",
                    b"primary_revoked=1\nprimary_revoked=01", b"primary_revoked", b"primary_revoked=yes",
                    b"strikes_server=-1", b"pending_client_pid=4294967296", b"active_version=2.01.0"):
            with self.subTest(bad=bad):
                write(state, bad)
                self.invoke(*args, fail=True)
                self.assertEqual(state.read_bytes(), bad)
                self.assertEqual(dll.read_bytes(), b"third party")
                self.assertEqual(reg.read_text(), REG)
                self.assertFalse(dll.with_suffix(".dll.bak").exists())
                self.assertEqual(engine.read_bytes(), b"active")
        good = b"\xef\xbb\xbfprimary_revoked=1\r\n# persisted\r\n\tprimary_revoked=0\r\n"
        write(state, good)
        for name in (".update.lock", "updater.state.lock"):
            with write(sj / name).open("r+b") as lock:
                fcntl.flock(lock, fcntl.LOCK_EX)
                for action in (args, ["--proton", "--uninstall"]):
                    self.assertIn("busy", self.invoke(*action, fail=True))
                    self.assertEqual(state.read_bytes(), good)
                    self.assertEqual(engine.read_bytes(), b"active")
        self.invoke(*args)
        self.assertEqual(state.read_bytes(), b"primary_revoked=1\ninstall_source=standalone\n")
        self.assertEqual(marker.read_bytes(), b"keep")
        self.assertFalse(engine.exists())

    def test_late_pruning_error_restores_files_registry_and_engines(self):
        dst = game(self.steam)
        reg = registry(self.steam)
        write(dst / "bin64/dbghelp.dll", b"original")
        self.invoke("--proton", "--package", self.pkg)
        sj = dst / "bin64/StarveJIT"
        write(sj / "updater.state", b"primary_revoked=1\ninstall_source=workshop\n")
        for name in ("engines/2.0.0/file", "previous/1.0.0/file", "updater.state.lock",
                     ".update.lock", "updates.disabled", "updater_status.txt", "notes.txt"):
            write(sj / name, name)
        write(dst / "data/unsafedata/starvejit_updater_status.txt", "ready_version=2.0.0\n")
        write(self.pkg / "bin64/dbghelp.dll", PROXY + b"new")

        def snapshot():
            return {p: (p.stat().st_mode, p.read_bytes() if p.is_file() else None)
                    for tree in (dst, reg.parent) for p in tree.rglob("*")}

        before = snapshot()
        rename = Path.rename

        def fail_second_prune(path, target):
            if path == sj / "previous":
                self.assertFalse((sj / "engines").exists())
                raise OSError("cannot retire previous")
            return rename(path, target)

        with mock.patch.dict(os.environ, self.env, clear=True), mock.patch("sys.stdout", new=io.StringIO()), \
                mock.patch.object(Path, "rename", fail_second_prune):
            setup = installer_module()
            for action in ([], ["--uninstall"]):
                with self.subTest(action=action), self.assertRaisesRegex(OSError, "cannot retire previous"):
                    setup["main"](str(INSTALL), ["--proton", "--package", str(self.pkg), *action])
                self.assertEqual(snapshot(), before)

    def test_updater_state_source_revocation_pruning_and_uninstall_cleanup(self):
        self.library()
        dst = game(self.second)
        registry(self.second)
        server = game(self.second, "UpdaterSrv", SERVER)
        srv_dest = self.home / "updater_srv_runtime"
        self.env["STARVEJIT_SERVER_DIR"] = str(srv_dest)

        # 1. Standalone package install writes install_source=standalone
        self.invoke("--proton", "--package", self.pkg)
        p_sj = dst / "bin64/StarveJIT"
        self.assertEqual((p_sj / "updater.state").read_text(), "install_source=standalone\n")

        self.invoke("--server", "--server-dir", server, "--package", self.pkg)
        s_sj = srv_dest / "StarveJIT"
        self.assertEqual((s_sj / "updater.state").read_text(), "install_source=standalone\n")

        # 2. Seed primary_revoked=1 + stale strikes + stale runtime dirs, then install from Workshop
        ws = package(self.second / "steamapps" / WORKSHOP)
        for sj_dir in (p_sj, s_sj):
            write(
                sj_dir / "updater.state",
                "primary_revoked=1\ninstall_source=standalone\nstrikes_client=2\nrejected_client=1.3.0\n",
            )
            for rdir in ("engines/1.3.0", "previous/1.2.9", ".staging/tmp1", ".trash/old1"):
                write(sj_dir / rdir / "dummy.bin", b"stale")

        self.invoke("--proton", "--package", ws)
        self.assertEqual(
            (p_sj / "updater.state").read_text(),
            "primary_revoked=1\ninstall_source=workshop\n",
        )
        for rdir in ("engines", "previous", ".staging", ".trash"):
            self.assertFalse((p_sj / rdir).exists(), f"stale {rdir} not pruned on Proton install")

        self.invoke("--server", "--server-dir", server, "--package", ws)
        self.assertEqual(
            (s_sj / "updater.state").read_text(),
            "primary_revoked=1\ninstall_source=workshop\n",
        )
        for rdir in ("engines", "previous", ".staging", ".trash"):
            self.assertFalse((s_sj / rdir).exists(), f"stale {rdir} not pruned on Server install")

        # 3. Uninstall removes all updater runtime dirs & state files while preserving user files
        for sj_dir in (p_sj, s_sj):
            for rdir in ("engines/1.3.3", "previous/1.3.2", ".staging/job", ".trash/dead"):
                write(sj_dir / rdir / "payload.bin", b"runtime")
            for ufile in ("updater_status.txt", "updates.disabled", ".update.lock", "updater.state.lock"):
                write(sj_dir / ufile, b"state")

        user_keep = write(p_sj / "my_custom_note.txt", b"keep me")
        self.invoke("--proton", "--uninstall")
        for item in (
            "engines",
            "previous",
            ".staging",
            ".trash",
            "updater.state",
            "updater.state.lock",
            "updater_status.txt",
            "updates.disabled",
            ".update.lock",
        ):
            self.assertFalse((p_sj / item).exists(), f"{item} not removed on Proton uninstall")
        self.assertEqual(user_keep.read_bytes(), b"keep me")
        user_keep.unlink()
        p_sj.rmdir()

        self.invoke("--server", "--uninstall")
        self.assertFalse(srv_dest.exists())


if __name__ == "__main__":
    unittest.main()
