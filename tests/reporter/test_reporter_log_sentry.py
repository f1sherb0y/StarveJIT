"""Regression tests for StarveJIT Crash Reporter v2 log.cpp state machine
covering all 6 Sentry triage root-cause categories (Shards 05-10).

All tests run strictly against a disposable 127.0.0.1 loopback HTTP sink
with STARVEJIT_REPORTS=0 (never touching live Sentry).
"""
import http.server
import json
import os
from pathlib import Path
import subprocess
import tempfile
import threading
import time
import unittest

ROOT = Path(__file__).resolve().parents[2]
ACTIVE_BUILD = json.loads(
    (ROOT / "dst/builds/active_build.json").read_text(encoding="utf-8")
)["active_build"]
WINE = os.environ.get("SJ_REPORTER_WINE") == "1"
WINDOWS = WINE or os.name == "nt"
BASE = ROOT / "build/reporter-tests"
BIN = Path(
    os.environ.get(
        "SJ_REPORTER_TEST_BIN",
        BASE / "RelWithDebInfo" if os.name == "nt" else BASE,
    )
).resolve()
MONITOR = BIN / ("StarveJITReporter.exe" if WINDOWS else "starvejit-reporter")
FIXTURE = BIN / ("SJReportFixture.exe" if WINDOWS else "sj_report_fixture")
PREFIX = [os.environ.get("STARVEJIT_WINE", "wine")] if WINE else []
ROLE = "client" if WINDOWS else "server"

START = f"""[00:00:00]: Version: {ACTIVE_BUILD}
[00:00:00]: Steam AppBuildID: 27075228
[00:00:01]: [StarveJIT] Active: StarveJIT 1.3.3 (Linux/x64, JIT=ON, DST build={ACTIVE_BUILD}, companion=1.3.3)
[00:00:02]: Reset() returning
"""


def unpack(envelope):
    head, _, rest = envelope.partition(b"\n")
    eid = json.loads(head)["event_id"]
    parts = []
    while rest:
        header, _, rest = rest.partition(b"\n")
        meta = json.loads(header)
        n = meta["length"]
        assert len(rest) >= n and rest[n : n + 1] == b"\n"
        parts.append((meta, rest[:n]))
        rest = rest[n + 1 :]
    assert parts[0][0]["type"] == "event"
    event = json.loads(parts[0][1])
    assert event["event_id"] == eid
    attachments = {}
    for meta, buf in parts[1:]:
        attachments[meta["filename"]] = buf
    return event, attachments


class Sink(http.server.BaseHTTPRequestHandler):
    def do_POST(self):
        data = self.rfile.read(int(self.headers["content-length"]))
        self.server.received.append((self.path, self.headers, data))
        self.send_response(200)
        self.send_header("Content-Length", "0")
        self.end_headers()

    def log_message(self, *args):
        pass


def native(path):
    return "Z:" + str(path).replace("/", "\\") if WINE else str(path)


def wine_headless_env(env):
    env["WINEDEBUG"] = "-all"
    env["DISPLAY"] = ""
    env["WAYLAND_DISPLAY"] = ""
    env.pop("WAYLAND_SOCKET", None)
    env["WINEDLLOVERRIDES"] = "mscoree=;mshtml="
    return env


class LogSentryBase(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not FIXTURE.exists() or not MONITOR.exists():
            raise RuntimeError(
                f"Build fixtures with -DSJ_REPORTER_TESTS=ON in {BIN}"
            )
        if (BIN / "dsn.txt").exists():
            raise RuntimeError(
                "Use an isolated test build directory without a staged DSN"
            )
        cls.http = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Sink)
        cls.http.received = []
        threading.Thread(target=cls.http.serve_forever, daemon=True).start()

    @classmethod
    def tearDownClass(cls):
        cls.http.shutdown()
        cls.http.server_close()

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.cwd = Path(tmp.name)
        self.dsn = f"http://abc@127.0.0.1:{self.http.server_port}/1"
        self.env = dict(
            os.environ,
            LOCALAPPDATA=native(self.cwd),
            SJ_TEST_LOCALAPPDATA=native(self.cwd),
            HOME=str(self.cwd),
            XDG_CONFIG_HOME=str(self.cwd),
            XDG_CACHE_HOME=str(self.cwd),
            SENTRY_DSN=self.dsn,
            SENTRY_ENVIRONMENT="development",
            STARVEJIT_REPORTS="0",
            SJ_TEST_REPORTS="default",
            WINEDEBUG="-all",
        )
        self.env.pop("SJ_TEST_SOCKET", None)
        if WINE:
            if not self.env.get("WINEPREFIX"):
                raise RuntimeError("Set an isolated WINEPREFIX for Wine tests")
            self.env["HOME"] = os.environ["HOME"]
            wine_headless_env(self.env)

    def run_log(self, body="", mode="clean", role=ROLE, later=None, prefix=START, exit_code=None):
        self.http.received.clear()
        env = self.env.copy()
        if exit_code is not None:
            env["SJ_TEST_EXIT_CODE"] = str(exit_code)
        if WINE:
            wine_headless_env(env)
        log = self.cwd / f"{role}_log.txt"
        page = self.cwd / "telemetry.bin"
        with tempfile.TemporaryFile() as output, subprocess.Popen(
            [*PREFIX, FIXTURE, mode, role],
            cwd=self.cwd,
            env=env,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=output,
        ) as child:
            try:
                pid = int(child.stdout.readline().strip())
                log.write_text(prefix + body, encoding="utf8")
                cmd = [
                    *PREFIX,
                    MONITOR,
                    "--watch",
                    str(pid),
                    native(log),
                    role,
                    "on",
                    native(page),
                ]
                watcher = subprocess.Popen(
                    cmd, cwd=self.cwd, env=env, stdout=output, stderr=output
                )
                try:
                    time.sleep(0.45 if WINDOWS else 0.16)
                    if later is not None:
                        time.sleep(1.05)
                        with log.open("a", encoding="utf8") as handle:
                            handle.write(later)
                        time.sleep(0.16)
                    child.stdin.write(b"x")
                    child.stdin.close()
                    child.wait(timeout=20)
                    watcher.wait(timeout=20)
                    output.seek(0)
                    self.assertEqual(
                        watcher.returncode, 0, output.read()[:500]
                    )
                finally:
                    if watcher.poll() is None:
                        watcher.kill()
                    watcher.wait()
            finally:
                if child.poll() is None:
                    child.kill()
        return [unpack(data) for _, _, data in self.http.received]

    def single_lua(self, body, **kwargs):
        events = self.run_log(body=body, **kwargs)
        self.assertEqual(
            len(events),
            1,
            [
                (
                    e["tags"]["fault"],
                    e.get("exception", {}).get("values", [{}])[0].get("value"),
                )
                for e, _ in events
            ],
        )
        ev, files = events[0]
        self.assertEqual(ev["tags"]["fault"], "LuaError")
        return ev, files

    def assert_no_hash_or_at_filenames(self, event):
        frames = event["exception"]["values"][0]["stacktrace"]["frames"]
        for f in frames:
            fn = f["filename"]
            self.assertFalse(
                fn.startswith("@") or fn.startswith("#"),
                f"Leaked @/# prefix in frame filename: {fn!r}",
            )


class TestCategory1NestedHashStackTrace(LogSentryBase):
    def test_nested_hash_spawnprefab_merges_outer_traceback_and_strips_at(self):
        # STARVEJIT-1DX / MJ / RN / 1C0 / 1MS / F6 / EY (c=64):
        # Nested C-boundary SpawnPrefab logs #-prefixed inner header + #LUA ERROR +
        # @-prefixed frames followed immediately by an outer unstamped LUA ERROR.
        body = (
            "[00:01:24]: #[string \"scripts/components/stackable_replica.lua\"]:99: "
            "attempt to perform arithmetic on a nil value\n"
            "#LUA ERROR stack traceback:\n"
            "@scripts/components/stackable_replica.lua:99 in (method) SetMaxSize (Lua) <98-100>\n"
            "   maxsize = 200\n"
            "@scripts/components/stackable.lua:20 in () ? (Lua) <11-21>\n"
            "@=[C]:-1 in (method) SpawnPrefab (C) <-1--1>\n"
            "@scripts/mainfunctions.lua:436 in () ? (Lua) <429-437>\n"
            "@=(tail call):-1 in ()  (tail) <-1--1>\n"
            "LUA ERROR stack traceback:\n"
            "=[C]:-1 in () ? (C) <-1--1>\n"
            "=[C]:-1 in (method) SpawnPrefab (C) <-1--1>\n"
            "scripts/mainfunctions.lua:436 in () ? (Lua) <429-437>\n"
            "=(tail call):-1 in ()  (tail) <-1--1>\n"
            "scripts/mainfunctions.lua:466 in (global) SpawnSaveRecord (Lua) <464-510>\n"
            "../mods/workshop-2657513551/modmain/save.lua:420 in (method) SetPersistData (Lua) <415-421>\n"
            "scripts/update.lua:178 in () ? (Lua) <169-220>\n"
            "[00:01:24]: #[string \"scripts/components/stackable_replica.lua\"]:99: "
            "attempt to perform arithmetic on a nil value\n"
            "#LUA ERROR stack traceback:\n"
            "@scripts/components/stackable_replica.lua:99 in (method) SetMaxSize (Lua) <98-100>\n"
            "@=[C]:-1 in (method) SpawnPrefab (C) <-1--1>\n"
            "LUA ERROR stack traceback:\n"
            "    =[C]:-1 in () ? (C) <-1--1>\n"
            "    =[C]:-1 in (method) SpawnPrefab (C) <-1--1>\n"
            "    scripts/mainfunctions.lua:436 in () ? (Lua) <429-437>\n"
            "    scripts/mainfunctions.lua:466 in (global) SpawnSaveRecord (Lua) <464-510>\n"
            "    ../mods/workshop-2657513551/modmain/save.lua:420 in (method) SetPersistData (Lua) <415-421>\n"
            "    scripts/update.lua:178 in () ? (Lua) <169-220>\n"
        )
        ev, _ = self.single_lua(body)
        self.assert_no_hash_or_at_filenames(ev)
        ex = ev["exception"]["values"][0]
        self.assertEqual(ex["value"], "attempt to perform arithmetic on a nil value")
        self.assertEqual(ev["extra"]["traceback_count"], 2)
        self.assertEqual(
            ev["fingerprint"],
            [
                "LuaError",
                "attempt to perform arithmetic on a nil value @ "
                "scripts/components/stackable_replica.lua:99 via "
                "../mods/workshop-2657513551/modmain/save.lua:420",
            ],
        )
        frames = ex["stacktrace"]["frames"]
        self.assertEqual(frames[-1]["filename"], "scripts/components/stackable_replica.lua")
        self.assertEqual(frames[-1]["vars"], {"maxsize": "200"})
        self.assertIn("../mods/workshop-2657513551/modmain/save.lua", [f["filename"] for f in frames])

    def test_doluafile_error_displaybadmods_unwrap_and_errormsg_panic(self):
        # STARVEJIT-P7 / HS: "DoLuaFile Error: #[string ...]" + "#        scripts/..."
        # frames + DisplayBadMods "errormsg = ...\nLUA ERROR stack traceback:\n        ..."
        body = (
            '[00:02:17]: DoLuaFile Error: #[string "scripts/mods.lua"]:595: '
            '[string "scripts/map/level.lua"]:206: attempt to index a nil value\n'
            "#LUA ERROR stack traceback:\n"
            "#        scripts/map/level.lua(206,1) in function 'ChooseSetPieces'\n"
            "#        ../mods/workshop-3151929150/modworldgenmain.lua(3043,1) in function 'GenerateNew'\n"
            "#        scripts/worldgen_main.lua(147,1) in main chunk\n"
            "#LUA ERROR stack traceback:\n"
            "@=[C]:-1 in (global) error (C) <-1--1>\n"
            "@scripts/mods.lua:595 in (method) DisplayBadMods (Lua) <590-636>\n"
            '   errormsg = [string "scripts/map/level.lua"]:206: attempt to index a nil value\n'
            "LUA ERROR stack traceback:\n"
            "        scripts/map/level.lua(206,1) in function 'ChooseSetPieces'\n"
            "        ../mods/workshop-3151929150/modworldgenmain.lua(3043,1) in function 'GenerateNew'\n"
            "@scripts/mods.lua:160 in (local) modfn (Lua) <154-165>\n"
            "@scripts/map/level.lua:103 in (method) ChooseTasks (Lua) <89-150>\n"
            '[00:02:17]: [string "scripts/map/level.lua"]:206: attempt to index a nil value\n'
            "LUA ERROR stack traceback:\n"
            "        scripts/map/level.lua(206,1) in function 'ChooseSetPieces'\n"
            "        ../mods/workshop-3151929150/modworldgenmain.lua(3043,1) in function 'GenerateNew'\n"
            "        scripts/worldgen_main.lua(147,1) in main chunk\n"
        )
        ev, _ = self.single_lua(body)
        self.assert_no_hash_or_at_filenames(ev)
        ex = ev["exception"]["values"][0]
        self.assertEqual(ex["value"], "attempt to index a nil value")
        self.assertEqual(ev["extra"]["traceback_count"], 2)
        self.assertIn(
            "../mods/workshop-3151929150/modworldgenmain.lua",
            [f["filename"] for f in ex["stacktrace"]["frames"]],
        )

    def test_dostacktrace_incaseofpanic_and_localized_crash_prefix(self):
        # STARVEJIT-Y5 / Z4 / Y4 / 11M / 129 / ZB:
        # Localized "崩溃信息：" before #[string "..."] and [string "..."],
        # inCaseOfPanic inside #-/@ DoStackTrace, double outer LUA ERROR banner,
        # and orphan C-only GetPersistentString tail.
        body = (
            "[00:44:24]: [DST] 神话书说模组崩溃！\n"
            '崩溃信息：#[string "../mods/workshop-3319931009/scripts/prefabs..."]:461: '
            "attempt to call method 'SetDamage' (a nil value)\n"
            "#LUA ERROR stack traceback:\n"
            "@scripts/stacktrace.lua:125 in (method) SetDamage (Lua) <122-127>\n"
            '   err = [string "../mods/workshop-3319931009/scripts/prefabs..."]:461: '
            "attempt to call method 'SetDamage' (a nil value)\n"
            '   inCaseOfPanic = [string "../mods/workshop-3319931009/scripts/prefabs..."]:461: '
            "attempt to call method 'SetDamage' (a nil value)\n"
            "LUA ERROR stack traceback:\n"
            "\tscripts/stacktrace.lua:124 in (method) SetDamage (Lua) <122-127>\n"
            "\t../mods/workshop-3319931009/scripts/prefabs/lol_wp_s10_guinsoo.lua:461 in (field) fn (Lua)\n"
            "@../mods/workshop-3319931009/scripts/prefabs/lol_wp_s10_guinsoo.lua:461 in (field) fn (Lua) <360-508>\n"
            "   inst = 120642 -  (valid:true)\n"
            "@scripts/mainfunctions.lua:388 in () ? (Lua) <373-423>\n"
            "@=[C]:-1 in (method) SpawnPrefab (C) <-1--1>\n"
            "@p3887497750:6174 in (upvalue) original_spawn (Lua) <6173-6186>\n"
            "@=(tail call):-1 in ()  (tail) <-1--1>\n"
            "LUA ERROR stack traceback:\n"
            "    scripts/stacktrace.lua:125 in () ? (Lua) <122-127>\n"
            "LUA ERROR stack traceback:\n"
            "    scripts/stacktrace.lua:125 in (method) SetDamage (Lua) <122-127>\n"
            "    =[C]:-1 in (method) SpawnPrefab (C) <-1--1>\n"
            "    p3887497750:6174 in (upvalue) original_spawn (Lua) <6173-6186>\n"
            "[00:44:25]: Sim unpaused\n"
        )
        ev, _ = self.single_lua(body)
        self.assert_no_hash_or_at_filenames(ev)
        ex = ev["exception"]["values"][0]
        self.assertEqual(ex["value"], "attempt to call method 'SetDamage' (a nil value)")
        linenos = [(f["filename"], f.get("lineno")) for f in ex["stacktrace"]["frames"]]
        self.assertNotIn(("scripts/stacktrace.lua", 124), linenos)
        self.assertIn(("p3887497750", 6174), linenos)

        # STARVEJIT-129: orphan truncated @=[C]:-1 GetPersistentString + LUA ERROR\n=[C] -> 0 events
        orphan_c = (
            '@=[C]:-1 in (method) GetPersistentString (C) <-1--1>\n'
            "LUA ERROR stack traceback:\n"
            "=[C]\n"
            "[00:00:46]: Reset() returning\n"
        )
        self.assertEqual(self.run_log(orphan_c), [])

    def test_caught_pcall_spawnprefab_probe_suppressed(self):
        # STARVEJIT-1Q7 / 1QB / 187 / 188 / 189 / QB:
        # Non-fatal pcall(SpawnPrefab, ...) probe logs #-inner + outer stack with [C] pcall.
        caught_probe = (
            '[02:50:40]: #[string "scripts/prefabs/blueprint.lua"]:187: '
            "attempt to index field 'builder' (a nil value)\n"
            "#LUA ERROR stack traceback:\n"
            "@scripts/prefabs/blueprint.lua:187 in (field) fn (Lua) <171-203>\n"
            "@scripts/mainfunctions.lua:388 in () ? (Lua) <373-423>\n"
            "@=[C]:-1 in (method) SpawnPrefab (C) <-1--1>\n"
            "@scripts/mainfunctions.lua:436 in () ? (Lua) <429-437>\n"
            "@=(tail call):-1 in ()  (tail) <-1--1>\n"
            "@=[C]:-1 in (field) pcall (C) <-1--1>\n"
            "@../mods/workshop-3631790528/range_indicator.lua:514 in (upvalue) DamageRange (Lua) <509-526>\n"
            "@scripts/update.lua:240 in () ? (Lua) <224-298>\n"
            "LUA ERROR stack traceback:\n"
            "    =[C]:-1 in () ? (C) <-1--1>\n"
            "    =[C]:-1 in (method) SpawnPrefab (C) <-1--1>\n"
            "    scripts/mainfunctions.lua:436 in () ? (Lua) <429-437>\n"
            "    =(tail call):-1 in ()  (tail) <-1--1>\n"
            "    =[C]:-1 in (field) pcall (C) <-1--1>\n"
            "    ../mods/workshop-3631790528/range_indicator.lua:514 in (upvalue) DamageRange (Lua) <509-526>\n"
            "    scripts/update.lua:240 in () ? (Lua) <224-298>\n"
            "[02:50:41]: Sim unpaused\n"
        )
        self.assertEqual(self.run_log(caught_probe), [])
        probe = caught_probe.split("[02:50:41]")[0]
        self.assertEqual(self.run_log(probe + "[02:50:45]: [Join Announcement] Player joined\n"), [])
        for protected in ("pcall", "xpcall"):
            trace = probe.replace("pcall", protected)
            if protected == "xpcall":
                self.assertEqual(self.run_log(trace + "[02:50:41]: Sim unpaused\n"), [])
            for end in ("", "[02:50:40]: DisplayError()\n", "[02:50:41]: Shutting down\n",
                        "[02:50:41]: [CRSM] OnDisplayError\n", "[02:50:42]: Writing minidump\n"):
                with self.subTest(protected=protected, end=end):
                    event, _ = self.single_lua(trace + end, role="server", mode="exit_one", exit_code=6)
                    self.assertIn("builder", event["exception"]["values"][0]["value"])
            # The protected call surrounds a mod dispatcher, not SpawnPrefab itself.
            wrapped = trace.replace(
                "=[C]:-1 in (field) " + protected,
                "../mods/workshop-101/modmain.lua:87 in (field) RPC (Lua) <40-90>\n"
                "    =[C]:-1 in (field) " + protected,
            )
            self.single_lua(wrapped + "[02:50:41]: Sim unpaused\n")

    def test_recursive_spawnprefab_retains_inner_and_outer_locals(self):
        inner = (
            '[00:01:24]: #[string "scripts/prefabs/item.lua"]:7: recursive spawn failed\n'
            "#LUA ERROR stack traceback:\n"
            "@scripts/prefabs/item.lua:7 in function 'new'\n"
            "@=[C]:-1 in (method) SpawnPrefab (C) <-1--1>\n"
            "@scripts/mainfunctions.lua:436 in function 'SpawnPrefab'\n"
            "   prefab = inner\n"
            "@scripts/prefabs/recipe.lua:23 in function 'create'\n"
            "   count = 2\n"
            "@=[C]:-1 in (method) SpawnPrefab (C) <-1--1>\n"
            "@scripts/mainfunctions.lua:436 in function 'SpawnPrefab'\n"
        )
        outer = (
            "LUA ERROR stack traceback:\n"
            "    =[C]:-1 in () ? (C) <-1--1>\n"
            "    =[C]:-1 in (method) SpawnPrefab (C) <-1--1>\n"
            "    scripts/mainfunctions.lua:436 in function 'SpawnPrefab'\n"
            "       prefab = outer\n"
            "    ../mods/workshop-101/modmain.lua:87 in function 'RPC'\n"
            "    scripts/networking.lua:91 in function 'dispatch'\n"
            "    scripts/update.lua:99 in function 'tick'\n"
            "    scripts/update.lua:110 in function 'update'\n"
        )
        event, _ = self.single_lua(inner + outer)
        frames = event["exception"]["values"][0]["stacktrace"]["frames"]
        self.assertEqual([(f["filename"], f.get("lineno"), f.get("vars")) for f in frames], [
            ("scripts/update.lua", 110, None), ("scripts/update.lua", 99, None),
            ("scripts/networking.lua", 91, None), ("../mods/workshop-101/modmain.lua", 87, None),
            ("scripts/mainfunctions.lua", 436, {"prefab": "outer"}), ("[C]", None, None),
            ("scripts/prefabs/recipe.lua", 23, {"count": "2"}),
            ("scripts/mainfunctions.lua", 436, {"prefab": "inner"}), ("[C]", None, None),
            ("scripts/prefabs/item.lua", 7, None),
        ])

    def test_deep_displaybadmods_rethrow(self):
        body = ('[00:02:00]: ' + '[string "scripts/mods.lua"]:595: ' * 3500 +
                '[string "../mods/workshop-101/modmain.lua"]:7: innermost error\n')
        event, _ = self.single_lua(body)
        value = event["exception"]["values"][0]
        self.assertEqual(value["value"], "innermost error")
        self.assertEqual(value["stacktrace"]["frames"][-1]["filename"], "../mods/workshop-101/modmain.lua")


class TestCategory2CrsmAndWrapperSuppression(LogSentryBase):
    def test_crsm_delimited_block_stays_active_across_locationless_and_2048b_splits(self):
        # STARVEJIT-1BW / 1A3 / 125 / 1CE / 18J / 14Z / R0:
        # CRSM ----------Lua Error Start---------- .. ----------Lua Error End----------
        # containing locationless stamped lines, 2048B-split stamped local dumps,
        # and a 1-second timestamp tick must never prematurely exit and leak trailing tracebacks.
        body = (
            "[01:01:50]: attempt to call a nil value\n"
            "LUA ERROR stack traceback:\n"
            "    scripts/stategraphs/SGmerm.lua:789 in (field) onenter (Lua) <781-794>\n"
            "    scripts/stategraph.lua:591 in (method) GoToState (Lua) <529-600>\n"
            "[01:01:50]: ----------Lua Error Start----------\t\n"
            "[01:01:50]: attempt to call a nil value\t\n"
            "[01:01:50]: #attempt to call a nil value\n"
            "#LUA ERROR stack traceback:\n"
            "@scripts/stategraphs/SGmerm.lua:789 in (field) onenter (Lua) <781-794>\n"
            '   s = [{"GUID":100113,"special_data":{"inspectable":{"priority":0}}}\n'
            '[01:01:51]:    continuation_2048b_split = {"upgradeable":"1/3"}\n'
            "[01:01:51]: Player maxhunger out of range: -800\t\n"
            "[01:01:51]: LUA ERROR stack traceback:\n"
            "    scripts/stategraphs/SGmerm.lua:789 in (field) onenter (Lua) <781-794>\n"
            "    scripts/stategraph.lua:591 in (method) GoToState (Lua) <529-600>\n"
            "[01:01:51]: ----------Lua Error End----------\t\n"
        )
        ev, _ = self.single_lua(body)
        self.assertEqual(ev["exception"]["values"][0]["value"], "attempt to call a nil value")
        self.assertNotIn("traceback_count", ev["extra"])

    def test_crsm_nested_markers_and_truncated_lifecycle_resets(self):
        start = (
            "[01:01:50]: ----------Lua Error Start----------\n"
            "[01:01:50]: TRACEBACK\tfalse\n"
            "[01:01:50]: [CRSM] OnDisplayError\n"
            '[01:01:50]: ERROR\t[string "scripts/noise.lua"]:9: duplicate dump\n'
            "LUA ERROR stack traceback:\n"
            "    scripts/noise.lua:9 in function 'dump'\n"
            "[01:01:51]: TRACEBACK\tfalse\n"
        )
        real = (
            '[01:01:51]: [string "scripts/real.lua"]:17: genuine error\n'
            "LUA ERROR stack traceback:\n"
            "    scripts/real.lua:17 in function 'play'\n"
        )
        for end in ("----------Lua Error End----------", "\tLoad FE\t", "Reset() returning", "Shutting down"):
            with self.subTest(end=end):
                event, _ = self.single_lua(start + f"[01:01:51]: {end}\n" + real)
                self.assertEqual(event["exception"]["values"][0]["value"], "genuine error")

    def test_crsm_ondisplayerror_bare_error_and_any_traceback_tab(self):
        # STARVEJIT-X6 / XB / X8: bare "[ts]: ERROR\t" and "TRACEBACK\tfalse" after
        # "[CRSM] OnDisplayError" must emit 0 bogus "ERROR" / "TRACEBACK\tfalse" issues.
        bogus_crsm = (
            "[00:02:19]: [CRSM] OnDisplayError\t\n"
            "[00:02:19]: ERROR\t\n"
            "LUA ERROR stack traceback:\n"
            "        ../mods/workshop-3835974651/scripts/myhc_snapshot.lua(1252,1) in function 'hide'\n"
            "        ../mods/workshop-3835974651/scripts/myhc_controller.lua(622,1)\n"
            "[00:02:19]: TRACEBACK\tfalse\n"
            "LUA ERROR stack traceback:\n"
            "\t../mods/workshop-3377689002/src/cr/wrapped.lua:75 in () ? (Lua) <61-89>\n"
            "\t=[C]:-1 in (global) error (C) <-1--1>\n"
        )
        self.assertEqual(self.run_log(bogus_crsm), [])

        # STARVEJIT-VF / VG: "TRACEBACK\t[string ...]" (without #) must also enter
        # in_crsm_summary and never emit a "TRACEBACK\t[string ...]" duplicate.
        vf_body = (
            '[02:40:09]: [string "../mods/workshop-3255665500/modmain.lua"]:2176: '
            "attempt to index field 'container' (a nil value)\n"
            "LUA ERROR stack traceback:\n"
            "        ../mods/workshop-3255665500/modmain.lua(2176,1) in function 'collector'\n"
            "        scripts/componentactions.lua(3266,1) in function 'CollectActions'\n"
            "[02:40:09]: [CRSM] OnDisplayError\t\n"
            '[02:40:09]: ERROR\t[string "../mods/workshop-3255665500/modmain.lua"]:2176: '
            "attempt to index field 'container' (a nil value)\n"
            "LUA ERROR stack traceback:\n"
            "        ../mods/workshop-3255665500/modmain.lua(2176,1) in function 'collector'\n"
            "        scripts/componentactions.lua(3266,1) in function 'CollectActions'\n"
            '[02:40:09]: TRACEBACK\t[string "../mods/workshop-3255665500/modmain.lua"]:2176: '
            "attempt to index field 'container' (a nil value)\n"
            "LUA ERROR stack traceback:\n"
            "        ../mods/workshop-3255665500/modmain.lua(2176,1) in function 'collector'\n"
            "LUA ERROR stack traceback:\n"
            "\t../mods/workshop-3377689002/src/cr/wrapped.lua:75 in () ? (Lua) <61-89>\n"
        )
        ev, _ = self.single_lua(vf_body)
        self.assertEqual(
            ev["exception"]["values"][0]["value"],
            "attempt to index field 'container' (a nil value)",
        )
        self.assertEqual(ev["extra"]["traceback_count"], 2)


class TestCategory3LocationlessHeadlinesAndLoadPrefabFile(LogSentryBase):
    def test_unstamped_plaintext_headlines_after_klei_banners(self):
        # STARVEJIT-10W / 1CZ / 1CY / 10F / JW / 17F / 1KQ / QE:
        # Stamped Klei error banners ("MOD ERROR:", "error calling ...") followed by
        # unstamped plain-text assert headlines must retain the headline instead of
        # emitting headless "Lua runtime error".
        body = (
            "[00:00:05]: MOD ERROR: workshop-3802549599 (登仙): Mod: workshop-3802549599  Error loading mod!\n"
            "Tile XD_ZONGMEN_BRICK is already defined\n"
            "LUA ERROR stack traceback:\n"
            "        =[C] in function 'assert'\n"
            "        scripts/tilemanager.lua(137,1) in function 'GetTileID'\n"
            "        ../mods/workshop-3802549599/scripts/main/xd_zongmen.lua(15,1) in function 'result'\n"
            "[00:00:05]: Tile XD_ZONGMEN_BRICK is already defined\n"
            "LUA ERROR stack traceback:\n"
            "        =[C] in function 'assert'\n"
            "        scripts/tilemanager.lua(137,1) in function 'GetTileID'\n"
            "        ../mods/workshop-3802549599/scripts/main/xd_zongmen.lua(15,1) in function 'result'\n"
            "[00:00:06]: error calling LoadPrefabFile in mod workshop-949808360 (卡尼猫): \n"
            "Could not find an asset matching anim/houndwhistle_water.zip in any of the search paths.\n"
            "LUA ERROR stack traceback:\n"
            "        =[C] in function 'assert'\n"
            "        scripts/util.lua(643,1) in function 'resolvefilepath'\n"
            "        ../mods/workshop-949808360/modmain.lua(10,1) in main chunk\n"
            "[00:00:07]: MOD ERROR: benign_mod: non-traceback warning banner\n"
            "Unstamped warning note without any traceback\n"
            "[00:00:08]: Sim unpaused\n"
        )
        events = self.run_log(body)
        self.assertEqual(len(events), 2)
        self.assertEqual(
            events[0][0]["exception"]["values"][0]["value"],
            "Tile XD_ZONGMEN_BRICK is already defined",
        )
        self.assertEqual(events[0][0]["extra"]["traceback_count"], 2)
        self.assertEqual(
            events[1][0]["exception"]["values"][0]["value"],
            "Could not find an asset matching anim/houndwhistle_water.zip in any of the search paths.",
        )

    def test_multiline_error_loading_file_and_locationless_vm_headers(self):
        # STARVEJIT-XD / SZ: "Error loading file <path>\n\n\tno file ...\nLUA ERROR..."
        # plus standard locationless Lua 5.1 / strict.lua runtime headers.
        xd_body = (
            "[00:00:32]: error calling LoadPrefabFile in mod GoldenCatSuite: \n"
            "Error loading file prefabs/lymq_items\n"
            "\n"
            "\tno file '../mods/GoldenCatSuite/scripts/prefabs/lymq_items.lua' (checked with custom loader)\n"
            "\tno file 'scripts/prefabs/lymq_items.lua' (checked with custom loader)\n"
            "LUA ERROR stack traceback:\n"
            "        =[C] in function 'assert'\n"
            "        scripts/mainfunctions.lua(186,1)\n"
            "        ../mods/GoldenCatSuite/modmain.lua(12,1) in main chunk\n"
        )
        ev_xd, _ = self.single_lua(xd_body)
        self.assertEqual(
            ev_xd["exception"]["values"][0]["value"],
            "Error loading file prefabs/lymq_items",
        )

        for idx, headline in enumerate(
            [
                "attempt to perform arithmetic on a nil value",
                "table index is nil",
                "variable 'foo_bar' is not declared",
                "assign to undeclared variable 'baz_qux'",
                "assertion failed!",
            ],
            start=1,
        ):
            with self.subTest(headline=headline):
                body = (
                    f"[00:01:0{idx}]: {headline}\n"
                    "LUA ERROR stack traceback:\n"
                    f"../mods/workshop-999/test.lua:{idx * 10} in (local) fn (Lua) <1-90>\n"
                )
                ev, _ = self.single_lua(body)
                self.assertEqual(ev["exception"]["values"][0]["value"], headline)

        # Standalone locationless prints WITHOUT a traceback must NOT emit false positives.
        no_tb = (
            "[00:02:00]: Error loading file prefabs/optional_probe\n"
            "\tno file 'scripts/prefabs/optional_probe.lua'\n"
            "[00:02:01]: attempt to reconnect to lobby\n"
            "[00:02:02]: assertion failed!\n"
            "[00:02:03]: Sim unpaused\n"
        )
        self.assertEqual(self.run_log(no_tb), [])


class TestCategory4AnchoredLocationAndEncryptedChunks(LogSentryBase):
    def test_reject_json_and_tagged_mod_diagnostic_lua_colon_false_positives(self):
        # STARVEJIT-1MG & STARVEJIT-KB (c=20): bogus ".lua:" inside JSON dumps,
        # Chinese-colon mod diagnostic prints, or >260B prefixes must emit 0 events.
        long_prefix = "a" * 265 + ".lua:10: bogus overlong path"
        noise = (
            '[00:10:01]: #Failed to scan constant at starting position 155 from string '
            '[{"index":1,"desc":"原版源码 componentactions.lua:3220: attempt to index a nil value"}]\n'
            "[00:10:02]: [Info Card][错误] 探针 misc 出错：scripts/probe/misc.lua:42: "
            "attempt to compare number with boolean\n"
            '[00:10:03]: {"file":"scripts/probe/misc.lua:42: json payload"}\n'
            f"[00:10:04]: {long_prefix}\n"
            "[00:10:05]: Sim unpaused\n"
        )
        self.assertEqual(self.run_log(noise), [])

    def test_encrypted_extensionless_chunknames_and_in_function_guard(self):
        # STARVEJIT-JF / 11M: extensionless encrypted chunknames p2716271252:4502: msg
        # and p2716271252(4502,1) in function 'IsModEnabled' + anonymous p2494303806(195,1).
        jf_body = (
            "[00:00:05]: p2716271252:4502: attempt to index local 'k' (a number value)\n"
            "LUA ERROR stack traceback:\n"
            "        p2716271252(4502,1) in function 'IsModEnabled'\n"
            "        p3090629428(10,1) in function 'result'\n"
            "        p2494303806(195,1)\n"
            "        scripts/mods.lua(313,1) in function 'modimport'\n"
            "        modmain.lua(1,1) in main chunk\n"
        )
        ev, _ = self.single_lua(jf_body)
        ex = ev["exception"]["values"][0]
        self.assertEqual(ex["value"], "attempt to index local 'k' (a number value)")
        self.assertNotIn("in function", ex["value"])
        frames = ex["stacktrace"]["frames"]
        self.assertEqual(
            [(f["filename"], f.get("lineno"), f.get("function", "")) for f in frames],
            [
                ("modmain.lua", 1, "main chunk"),
                ("scripts/mods.lua", 313, "modimport"),
                ("p2494303806", 195, ""),
                ("p3090629428", 10, "result"),
                ("p2716271252", 4502, "IsModEnabled"),
            ],
        )
        self.assertEqual(
            ev["fingerprint"],
            ["LuaError", "attempt to index local 'k' (a number value) @ p2716271252:4502"],
        )


class TestCategory5ConsoleNoiseAndDiagnosticTracebacks(LogSentryBase):
    def test_remote_command_input_and_c_shutdown_teardown(self):
        # STARVEJIT-1QA: dedicated server stdin "RemoteCommandInput:" suppresses
        # same-second header-only pcall error, while preserving real tracebacks.
        stdin_noise = (
            '[00:01:16]: RemoteCommandInput: "killtest(\\"beequeen\\")"\n'
            '[00:01:16]: [string "scripts/components/mutatedbuzzardmanager.lu..."]:250: '
            "attempt to index field 'Transform' (a nil value)\n"
            "[00:01:18]: Sim unpaused\n"
        )
        self.assertEqual(self.run_log(stdin_noise), [])

        # STARVEJIT-1H6: RemoteCommandInput: "c_shutdown()" and "[Shard] Stopping shard mode"
        # mark shutting_down = true so non-zero shutdown exit emits 0 UnexpectedExit events.
        shutdown_stdin = '[00:10:00]: RemoteCommandInput: "c_shutdown()"\n'
        self.assertEqual(self.run_log(shutdown_stdin, mode="exit_one", role="server"), [])

        shard_stop = "[00:10:00]: [Shard] Stopping shard mode\n"
        self.assertEqual(self.run_log(shard_stop, mode="exit_one", role="server"), [])

    def test_multiline_path_literal_console_snippets_and_consolecommands_lua(self):
        # STARVEJIT-S8 / S4 / S3 / 1JX / 1K7 / 1K4 / 1MT / 1K3 / 1KF / JE / H9:
        console_noise = (
            '[00:03:01]: [string "file = io.open(\\"unsafedata/test.txt\\", \\"w\\")"]:1: invalid filepath\n'
            '[00:03:02]: [string "file = io.open(\\"../unsafedata/test.txt\\", \\"w..."]:1: invalid filepath\n'
            '[00:03:03]: [string "local S=require(\\"giantfarm/game_scanner\\") l..."]:1: '
            "variable 'GLOBAL' is not declared\n"
            '[00:03:04]: [string "ssqdofile(\\"C:/ProgramFilesMy/project/dst-m\\x0f..."]:1: '
            "variable 'ssqdofile' is not declared\n"
            '[00:03:05]: [string "cannot OLDFILEACCESSMETHOD @C:/ProgramFilesMy/project/dst-mods/..."]:28: '
            "function arguments expected near 'and'\n"
            '[00:03:06]: [string "a=0 while ( a < 16 ) ..."]:4: attempt to index a nil value\n'
            '[00:03:07]: [string "local need_lock_skin = {..."]:15: attempt to index local \'idx\' (a function value)\n'
            '[00:03:08]: [string "scripts/consolecommands.lua"]:188: '
            "bad argument #2 to 'Teleport' (number expected, got nil)\n"
            "[00:03:09]: Sim unpaused\n"
        )
        self.assertEqual(self.run_log(console_noise), [])

        # Real 1-frame load-time .lua syntax error MUST still report!
        real_syntax = (
            '[00:04:00]: [string "../mods/workshop-777/scripts/very_long_module_..."]:28: '
            "unexpected symbol near 'end'\n"
        )
        ev, _ = self.single_lua(real_syntax)
        self.assertEqual(ev["exception"]["values"][0]["value"], "unexpected symbol near 'end'")

    def test_diagnostic_debugstack_and_prev_stamped_body_guards(self):
        # STARVEJIT-WW / WQ / RW / XA / X5 / X9 / XC / WC / WD / WT / 103 / 156 / 157 / 158 / 1CS:
        diag_prints = (
            "[00:02:01]: [EQUIP] 调用栈：\t\n"
            "[00:02:01]: LUA ERROR stack traceback:\n"
            "        =[C] in function 'pcall'\n"
            "        ../mods/lagprobe/modmain.lua(131,1) in function 'GetTraceback'\n"
            "        scripts/update.lua(178,1)\n"
            "[00:02:09]: [大罗洞观手柄适配] 读取调用栈:\n"
            "\n"
            "LUA ERROR stack traceback:\n"
            "        ../mods/controller_ux_combined/xydztzdg_support.lua(338,1) in function 'GetHUDEntityUnderMouse'\n"
            "        scripts/update.lua(178,1)\n"
            "[00:02:10]: [2HM-SCROLLDBG] REFRESH enter cur=1\n"
            "[00:02:10]: \n"
            "LUA ERROR stack traceback:\n"
            "        scripts/widgets/redux/craftingmenu_hud.lua(374,1) in function 'OnUpdate'\n"
            "        scripts/update.lua(95,1) in function 'previous'\n"
            "[00:02:11]: [CookDiary-Fix] 自动烹饪线程异常已拦截：attempt to yield across C-call boundary\n"
            "\n"
            "LUA ERROR stack traceback:\n"
            "        =[C] in function 'yield'\n"
            "        scripts/scheduler.lua(360,1) in function 'Sleep'\n"
            "        =[C] in function 'xpcall'\n"
            "[00:02:12]: [ZLDZ_XB_PROBE] ERROR herds [string \"../mods/zldz/modmain.lua\"]:199: bad argument\n"
            "LUA ERROR stack traceback:\n"
            "        ../mods/zldz/modmain.lua(210,1) in function 'probe'\n"
            "        scripts/update.lua(240,1)\n"
            "[00:03:03]: traceback\n"
            "LUA ERROR stack traceback:\n"
            "        ../mods/workshop-3096210166/modmain.lua(40,1) in function 'DoRestart'\n"
            "        scripts/input.lua(752,1)\n"
            "[05:49:17]: Error Looking for default texture in from atlas 'images/inventoryimages4.xml'.\n"
            "[05:49:17]: LUA ERROR stack traceback:\n"
            '        local p=SpawnPrefab("maze_pig_ruins_entrance5") if p then p:Remove() end(1,1) in function \'fn\'\n'
            "        scripts/entityscript.lua(1325,1) in function 'PushEvent_Internal'\n"
            "        scripts/update.lua(240,1)\n"
        )
        self.assertEqual(self.run_log(diag_prints), [])

        # STARVEJIT-1QQ: tab-delimited "[ICDIAG] ..." telemetry print immediately before
        # a real crash traceback must NEVER be promoted into the error title.
        icdiag_crash = (
            "[00:02:20]: [ICDIAG] DeactivateChip\twx78module_dh_large_ic_y\t9\tmaxhealth2\thp=75\n"
            "[00:02:20]: LUA ERROR stack traceback:\n"
            "        ../mods/workshop-3545191688/scripts/dh_ic_chip_hover.lua(110,1) in function 'PopModule'\n"
            "        scripts/gamelogic.lua(1288,1) in main chunk\n"
            "        scripts/mainfunctions.lua(1448,1)\n"
        )
        ev_qq, _ = self.single_lua(icdiag_crash)
        self.assertEqual(ev_qq["exception"]["values"][0]["value"], "Lua runtime error")
        self.assertNotIn("ICDIAG", ev_qq["exception"]["values"][0]["value"])


class TestCategory6PrefixDedupAndHeadlessMerge(LogSentryBase):
    def test_truncated_pass1_merges_with_full_pass2_preserving_vars_and_mod_caller(self):
        # STARVEJIT-14E / 1D2 / 1BY / 18Y: Pass 1 truncates at 5 vanilla frames
        # (with rich local variables) before reaching the mod caller; Pass 2 logs
        # all 8 frames without local variables -> 1 single merged LuaError!
        body = (
            '[00:02:37]: [string "scripts/entityscript.lua"]:819: '
            "attempt to call method 'IsAcidSizzling' (a nil value)\n"
            "LUA ERROR stack traceback:\n"
            "scripts/entityscript.lua:819 in (method) IsAcidSizzling (Lua) <812-828>\n"
            "   prefab = abigail_flower\n"
            "scripts/widgets/itemtile.lua:839 in (method) HandleAcidSizzlingFX (Lua) <837-859>\n"
            "scripts/widgets/itemtile.lua:172 in (field) _ctor (Lua) <77-379>\n"
            "scripts/class.lua:191 in (upvalue) ItemTile (Lua) <181-194>\n"
            "scripts/widgets/inventorybar.lua:281 in (upvalue) RebuildLayout (Lua) <241-405>\n"
            "      truncated_2048b_local\n"
            '[00:02:37]: [string "scripts/entityscript.lua"]:819: '
            "attempt to call method 'IsAcidSizzling' (a nil value)\n"
            "LUA ERROR stack traceback:\n"
            "    scripts/entityscript.lua:819 in (method) IsAcidSizzling (Lua) <812-828>\n"
            "    scripts/widgets/itemtile.lua:839 in (method) HandleAcidSizzlingFX (Lua) <837-859>\n"
            "    scripts/widgets/itemtile.lua:172 in (field) _ctor (Lua) <77-379>\n"
            "    scripts/class.lua:191 in (upvalue) ItemTile (Lua) <181-194>\n"
            "    scripts/widgets/inventorybar.lua:281 in (upvalue) RebuildLayout (Lua) <241-405>\n"
            "    ../mods/workshop-2823530744/modmain.lua:712 in (method) Rebuild (Lua) <710-715>\n"
            "    scripts/frontend.lua:895 in (method) Update (Lua) <716-918>\n"
            "    scripts/update.lua:95 in () ? (Lua) <33-138>\n"
        )
        ev, _ = self.single_lua(body)
        ex = ev["exception"]["values"][0]
        self.assertEqual(ex["value"], "attempt to call method 'IsAcidSizzling' (a nil value)")
        self.assertEqual(ev["extra"]["traceback_count"], 2)
        self.assertEqual(
            ev["fingerprint"],
            [
                "LuaError",
                "attempt to call method 'IsAcidSizzling' (a nil value) @ "
                "scripts/entityscript.lua:819 via ../mods/workshop-2823530744/modmain.lua:712",
            ],
        )
        frames = ex["stacktrace"]["frames"]
        self.assertEqual(len(frames), 8)
        self.assertEqual(frames[-1]["vars"], {"prefab": "abigail_flower"})
        self.assertIn("../mods/workshop-2823530744/modmain.lua", [f["filename"] for f in frames])

    def test_pass_order_keeps_recursive_locals_and_separate_callers(self):
        titled = (
            '[00:03:00]: [string "scripts/item.lua"]:7: bad chain\n'
            "LUA ERROR stack traceback:\n"
            "    scripts/item.lua:7 in function 'create'\n"
            "    scripts/mainfunctions.lua:436 in function 'SpawnPrefab'\n"
            "    scripts/item.lua:7 in function 'create'\n"
            "       prefab = parent\n"
            "    scripts/mainfunctions.lua:436 in function 'SpawnPrefab'\n"
        )
        caller = "    ../mods/workshop-101/modmain.lua:51 in (field) onspawn (Lua) <50-60>\n"
        full = titled.replace("       prefab = parent\n", "") + caller
        headless = "[00:03:00]: LUA ERROR stack traceback:\n" + full.split("traceback:\n", 1)[1]
        other = full.replace("workshop-101", "workshop-202")
        for second in (full, headless):
            for reverse in (False, True):
                with self.subTest(headless=second == headless, reverse=reverse):
                    pair = second + titled if reverse else titled + second
                    events = self.run_log(pair + other)
                    self.assertEqual(len(events), 2)
                    event = events[0][0]
                    self.assertEqual(event["extra"]["traceback_count"], 2)
                    self.assertIn("via ../mods/workshop-101/", event["fingerprint"][1])
                    self.assertIn("via ../mods/workshop-202/", events[1][0]["fingerprint"][1])
                    value = event["exception"]["values"][0]
                    self.assertEqual(value["value"], "bad chain")
                    frames = value["stacktrace"]["frames"]
                    self.assertEqual([(f["lineno"], f.get("vars")) for f in frames],
                                     [(51, None), (436, None), (7, {"prefab": "parent"}),
                                      (436, None), (7, None)])

    def test_headless_duplicate_merges_in_batch_and_across_polls(self):
        # STARVEJIT-T4 / Q7 / R0 / NV / KE / 1KQ:
        # 1) Same-batch headless "Lua runtime error" (with stacktrace.lua frames) merges
        #    into the titled fault at the same crash site.
        titled = (
            '[00:05:00]: [string "scripts/prefabs/player_classified.lua"]:12: '
            "Player maxhunger out of range: -800\n"
            "LUA ERROR stack traceback:\n"
            "    =[C]:-1 in (global) assert (C) <-1--1>\n"
            "    scripts/prefabs/player_classified.lua:12 in (method) SetValue (Lua) <11-14>\n"
            "    ../mods/workshop-3319931009/scripts/warmog.lua:44 in (method) DeltaMaxHunger (Lua) <41-48>\n"
        )
        headless_full = (
            "[00:05:01]: LUA ERROR stack traceback:\n"
            "    =[C]:-1 in (global) assert (C) <-1--1>\n"
            "    scripts/prefabs/player_classified.lua:12 in (method) SetValue (Lua) <11-14>\n"
            "    ../mods/workshop-3319931009/scripts/warmog.lua:44 in (method) DeltaMaxHunger (Lua) <41-48>\n"
            "    scripts/update.lua:288 in () ? (Lua) <224-298>\n"
        )
        headless_trunc_later = (
            "[00:05:03]: LUA ERROR stack traceback:\n"
            "    =[C]:-1 in (global) assert (C) <-1--1>\n"
            "    scripts/prefabs/player_classified.lua:12 in (method) SetValue (Lua) <11-14>\n"
        )
        # 2) Delayed headless truncated re-dump arriving in a later poll after the titled
        #    fault was already flushed is suppressed via sent_lua_keys matching.
        ev, _ = self.single_lua(titled + headless_full, later=headless_trunc_later)
        ex = ev["exception"]["values"][0]
        self.assertEqual(ex["value"], "Player maxhunger out of range: -800")
        self.assertEqual(ev["extra"]["traceback_count"], 2)
        self.assertIn(
            "scripts/update.lua",
            [f["filename"] for f in ex["stacktrace"]["frames"]],
        )


if __name__ == "__main__":
    unittest.main()
