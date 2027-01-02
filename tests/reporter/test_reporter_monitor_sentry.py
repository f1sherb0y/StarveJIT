"""Loopback regression tests for Track 6 Sentry Crash Reporter monitor fixes:
- STARVEJIT-66 / K5 / T1 / 1BS: external Windows force-kill suppression
  (0xffffffff, 0x40010004, 0x40010005, 0x40010008, 0xc000013a)
- STARVEJIT-2R / 1PP / S2 / QQ: server pending LuaError priority over
  post-LuaError dump-less non-StarveJIT teardown faults
- STARVEJIT-DV / TC / K6 / RK / 13P / FX / E8 / 1B2 / V7 / 12D:
  0x80000003 STATUS_BREAKPOINT, 0xc0000417 STATUS_INVALID_CRUNTIME_PARAMETER,
  and 0xe04f4f4d / low-GC 0xe24c4a04 host-OOM suppression
- STARVEJIT-1H6 / 1HN: Linux SIGHUP (0x81) clean termination suppression
- STARVEJIT-3H / XM: Win64 coarse-FS server_log.txt mtime tolerance, parent
  DoNotStarveTogether/ dedicated-server dump discovery, and CrashReporter -d
  base64 dump path decoding on truncated non-ASCII Windows user paths

All tests run strictly against an isolated 127.0.0.1 loopback HTTP sink with
STARVEJIT_REPORTS=0.
"""
import base64
import ctypes
import http.server
import os
from pathlib import Path
import signal
import struct
import subprocess
import sys
import tempfile
import threading
import time
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_reporter as tr  # noqa: E402


SJ_TELEMETRY_MAGIC = 0x544A5353
SJ_TELEMETRY_VERSION = 3
SJ_TELEMETRY_MAX_RANGES = 64
SJ_TELEMETRY_MAX_BT = 32
SJ_TELEMETRY_NUM_REGS = 14
SJ_TELEMETRY_MAX_MCODE = 32
SJ_TELEMETRY_MAX_CRASH_IMGS = 3
SJ_RANGE_TRACE_MCODE = 1


class SJTelemetryRange(ctypes.Structure):
    _fields_ = [
        ("base", ctypes.c_uint64),
        ("size", ctypes.c_uint64),
        ("kind", ctypes.c_uint32),
        ("pad", ctypes.c_uint32),
    ]


class SJTelemetryImage(ctypes.Structure):
    _fields_ = [
        ("image_addr", ctypes.c_uint64),
        ("image_size", ctypes.c_uint32),
        ("timestamp", ctypes.c_uint32),
        ("cv_age", ctypes.c_uint32),
        ("has_cv", ctypes.c_uint32),
        ("cv_guid", ctypes.c_uint8 * 16),
        ("code_file", ctypes.c_char * 64),
        ("debug_file", ctypes.c_char * 64),
    ]


class SJSharedTelemetry(ctypes.Structure):
    _fields_ = [
        ("magic", ctypes.c_uint32),
        ("version", ctypes.c_uint32),
        ("pid", ctypes.c_uint32),
        ("is_client", ctypes.c_uint32),
        ("jit_requested", ctypes.c_uint32),
        ("own_alloc", ctypes.c_uint32),
        ("auto_gc", ctypes.c_uint32),
        ("mjit_enabled", ctypes.c_uint32),
        ("exe_base", ctypes.c_uint64),
        ("self_base", ctypes.c_uint64),
        ("tick_count", ctypes.c_uint64),
        ("lua_states_created", ctypes.c_uint64),
        ("gc_total_bytes", ctypes.c_uint64),
        ("mcode_total_bytes", ctypes.c_uint64),
        ("mcode_free_bytes", ctypes.c_uint64),
        ("traces_compiled", ctypes.c_uint64),
        ("traces_aborted", ctypes.c_uint64),
        ("traces_flushed", ctypes.c_uint64),
        ("live_traces", ctypes.c_uint32),
        ("jit_flags", ctypes.c_uint32),
        ("mjit_active", ctypes.c_uint32),
        ("last_trace_no", ctypes.c_uint32),
        ("last_abort_code", ctypes.c_uint32),
        ("writer_busy", ctypes.c_uint32),
        ("mjit_compiled_funcs", ctypes.c_uint64),
        ("mjit_failed_funcs", ctypes.c_uint64),
        ("mjit_mcode_bytes", ctypes.c_uint64),
        ("mjit_arenas", ctypes.c_uint64),
        ("engine_version", ctypes.c_char * 32),
        ("dst_build", ctypes.c_char * 32),
        ("active_patches", ctypes.c_char * 256),
        ("last_trace_loc", ctypes.c_char * 128),
        ("starvejit_log_path", ctypes.c_char * 512),
        ("panic_msg", ctypes.c_char * 256),
        ("num_ranges", ctypes.c_uint32),
        ("seq", ctypes.c_uint32),
        ("ranges", SJTelemetryRange * SJ_TELEMETRY_MAX_RANGES),
        ("crash_recorded", ctypes.c_uint32),
        ("crash_signal", ctypes.c_uint32),
        ("crash_si_code", ctypes.c_int32),
        ("crash_bt_len", ctypes.c_uint32),
        ("crash_fault_addr", ctypes.c_uint64),
        ("crash_rip", ctypes.c_uint64),
        ("crash_rsp", ctypes.c_uint64),
        ("crash_rbp", ctypes.c_uint64),
        ("crash_bt", ctypes.c_uint64 * SJ_TELEMETRY_MAX_BT),
        ("exit_status", ctypes.c_uint32),
        ("exit_recorded", ctypes.c_uint32),
        ("crash_has_regs", ctypes.c_uint32),
        ("crash_mcode_len", ctypes.c_uint32),
        ("crash_mcode_off", ctypes.c_int32),
        ("crash_trace_no", ctypes.c_uint32),
        ("crash_tid", ctypes.c_uint32),
        ("pad2", ctypes.c_uint32),
        ("crash_ep", ctypes.c_uint64),
        ("crash_regs", ctypes.c_uint64 * SJ_TELEMETRY_NUM_REGS),
        ("crash_mcode", ctypes.c_uint8 * SJ_TELEMETRY_MAX_MCODE),
        ("crash_trace_loc", ctypes.c_char * 128),
        ("crash_img_count", ctypes.c_uint32),
        ("pad3", ctypes.c_uint32),
        ("crash_imgs", SJTelemetryImage * SJ_TELEMETRY_MAX_CRASH_IMGS),
    ]


assert ctypes.sizeof(SJSharedTelemetry) <= 4096


def patch_minidump_for_process(template_bytes, pid, exc_code=None, exc_addr=None):
    """Patch MiscInfoStream.ProcessId (and optional ExceptionRecord fields) in a valid MDMP."""
    buf = bytearray(template_bytes)
    sig, _ver, nstreams, dir_rva = struct.unpack_from("<4sIII", buf, 0)
    assert sig == b"MDMP"
    found_misc = False
    found_exc = False
    for i in range(nstreams):
        stype, dsize, rva = struct.unpack_from("<III", buf, dir_rva + i * 12)
        if stype == 15 and dsize >= 12:  # MiscInfoStream
            struct.pack_into("<I", buf, rva + 8, pid)
            found_misc = True
        elif stype == 6 and dsize >= 32:  # ExceptionStream
            if exc_code is not None:
                struct.pack_into("<I", buf, rva + 8, exc_code)
            if exc_addr is not None:
                struct.pack_into("<Q", buf, rva + 24, exc_addr)
            found_exc = True
    assert found_misc and found_exc
    return bytes(buf)


class TestReporterMonitorSentryFixes(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not tr.FIXTURE.exists() or not tr.MONITOR.exists():
            raise RuntimeError(f"Build fixtures with -DSJ_REPORTER_TESTS=ON in {tr.BIN}")
        if (tr.BIN / "dsn.txt").exists():
            raise RuntimeError("Use an isolated test build directory without a staged DSN")
        cls.http = http.server.ThreadingHTTPServer(("127.0.0.1", 0), tr.Sink)
        cls.http.received = []
        threading.Thread(target=cls.http.serve_forever, daemon=True).start()
        cls.template_mdmp = None

    @classmethod
    def tearDownClass(cls):
        cls.http.shutdown()
        cls.http.server_close()

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.cwd = Path(tmp.name)
        self.http.code = 200
        self.http.delay = 0
        self.dsn = f"http://abc@127.0.0.1:{self.http.server_port}/1"
        self.env = dict(
            os.environ,
            LOCALAPPDATA=tr.native(self.cwd),
            SJ_TEST_LOCALAPPDATA=tr.native(self.cwd),
            HOME=str(self.cwd),
            XDG_CONFIG_HOME=str(self.cwd),
            XDG_CACHE_HOME=str(self.cwd),
            SENTRY_DSN=self.dsn,
            SENTRY_ENVIRONMENT="development",
            WINEDEBUG="-all",
            STARVEJIT_REPORTS="0",
            SJ_TEST_REPORTS="default",
        )
        self.env.pop("SJ_TEST_SOCKET", None)
        self.env.pop("SJ_TEST_EXIT_CODE", None)
        if tr.WINE:
            if not self.env.get("WINEPREFIX"):
                raise RuntimeError("Set an isolated WINEPREFIX for Wine tests")
            self.env["HOME"] = os.environ["HOME"]
            tr.wine_headless_env(self.env)

    def mutate_page(self, page_path, fn):
        raw = bytearray(page_path.read_bytes())
        self.assertEqual(len(raw), 4096)
        telem = SJSharedTelemetry.from_buffer(raw)
        self.assertEqual(telem.magic, SJ_TELEMETRY_MAGIC)
        self.assertEqual(telem.version, SJ_TELEMETRY_VERSION)
        telem.seq = (telem.seq + 2) & ~1
        fn(telem)
        telem.seq = (telem.seq + 2) & ~1
        with page_path.open("r+b") as handle:
            handle.seek(0)
            handle.write(raw)
            handle.flush()

    def get_template_mdmp(self):
        if self.__class__.template_mdmp is None:
            events = self.run_monitor("av", role="client")
            self.assertEqual(len(events), 1)
            self.__class__.template_mdmp = events[0][1]["dst.dmp"]
        return self.__class__.template_mdmp

    def run_monitor(
        self,
        mode="clean",
        body="",
        role=tr.ROLE,
        prefix=tr.START,
        exit_code=None,
        work_dir=None,
        later=None,
        before_exit=None,
        log_mtime_delta=None,
        kill_sig=None,
    ):
        work = Path(work_dir) if work_dir is not None else self.cwd
        work.mkdir(parents=True, exist_ok=True)
        self.http.received.clear()
        env = self.env.copy()
        if exit_code is not None:
            env["SJ_TEST_EXIT_CODE"] = exit_code
        if tr.WINE:
            tr.wine_headless_env(env)
        log = work / f"{role}_log.txt"
        page = work / "telemetry.bin"
        with tempfile.TemporaryFile() as output, subprocess.Popen(
            [*tr.PREFIX, tr.FIXTURE, mode, role],
            cwd=work,
            env=env,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=output,
        ) as child:
            try:
                pid = int(child.stdout.readline().strip())
                log.write_text(prefix + body, encoding="utf8")
                if log_mtime_delta is not None:
                    ts = time.time() + log_mtime_delta
                    os.utime(log, (ts, ts))
                (work / "injector.log").write_text(
                    f"[StarveJIT pid={pid}] native bridge ready\n",
                    encoding="utf8",
                )
                cmd = [
                    *tr.PREFIX,
                    tr.MONITOR,
                    "--watch",
                    str(pid),
                    tr.native(log),
                    role,
                    "on",
                    tr.native(page),
                ]
                watcher = subprocess.Popen(cmd, cwd=work, env=env, stdout=output, stderr=output)
                try:
                    time.sleep(0.45 if tr.WINDOWS else 0.16)
                    if later is not None:
                        time.sleep(1.05)
                        if later:
                            with log.open("a", encoding="utf8") as handle:
                                handle.write(later)
                    if before_exit is not None:
                        before_exit(pid, work, log, page)
                    if kill_sig is not None:
                        os.kill(pid, kill_sig)
                        watcher.wait(timeout=20)
                    else:
                        child.stdin.write(b"x")
                        child.stdin.close()
                        child.wait(timeout=20)
                        watcher.wait(timeout=20)
                    output.seek(0)
                    self.assertEqual(watcher.returncode, 0, output.read()[:500])
                finally:
                    if watcher.poll() is None:
                        watcher.kill()
                    watcher.wait()
            finally:
                if child.poll() is None:
                    child.kill()
                child.wait()
        return [tr.unpack(data) for _, _, data in self.http.received]

    def test_crash_reporter_requires_canonical_utf8_dump_hint(self):
        def launch(token):
            return f"[00:00:21]: CrashReporter launched: CrashReporter.exe -d {token} -l log\n"

        def encode(raw):
            return base64.b64encode(raw).decode("ascii")

        invalid = [
            "eC5kbXB=", "YWJjLmRtcB==",  # x.dmp and abc.dmp with nonzero pad bits
            "eC5kbXA", "!C5kbXA=", "e=5kbXA=", "eC5kbXA=eC5kbXA=",
            encode(b"x" * 6144 + b".dmp"), encode(b"bad\x00name.dmp"), encode(b"report.txt"),
            encode(b"\xff.dmp"), encode(b"\xc0\xaf.dmp"), encode(b"\xed\xa0\x80.dmp"),
            encode(b"\xf4\x90\x80\x80.dmp"), encode(b"\xe2\x82.dmp"),
        ]
        self.assertEqual(self.run_monitor(body="".join(map(launch, invalid))), [])
        for name in ("x.dmp", "abc.DMP", "故障🐾.dmp"):
            with self.subTest(name=name):
                events = self.run_monitor(body=launch(encode(name.encode())))
                self.assertEqual([e["tags"]["fault"] for e, _ in events], ["NativeCrash"])

    @unittest.skipUnless(tr.WINDOWS, "Windows VEH exit matching")
    def test_handled_breakpoint_requires_matching_exit(self):
        def breakpoint(_pid, _work, _log, page):
            def record(t):
                t.crash_signal = 0x80000003
                t.crash_rip = t.crash_bt[0] = 0x11000042
                t.crash_bt_len = t.crash_recorded = 1
            self.mutate_page(page, record)

        for code, body, expected in (
            (None, "", []), ("0xffffffff", "", []),
            ("6", "", ["UnexpectedExit"]), ("6", tr.LUA, ["LuaError"]),
            ("0x80000003", "", ["NativeCrash"]), ("0xc0000005", "", ["NativeCrash"]),
        ):
            with self.subTest(code=code, lua=bool(body)):
                events = self.run_monitor("exit_one" if code else "clean", role="server",
                                          exit_code=code, body=body, before_exit=breakpoint)
                self.assertEqual([e["tags"]["fault"] for e, _ in events], expected)
                if expected == ["NativeCrash"]:
                    event = events[0][0]
                    if code == "0x80000003":
                        self.assertEqual(event["tags"]["crash.region"], "jit_trace_mcode")
                    else:
                        self.assertEqual(event["fingerprint"], ["NativeCrash", "server:STATUS_ACCESS_VIOLATION"])

    def test_external_force_kill_suppression_and_real_fault_preservation(self):
        # 1. Clean external force-kill codes (in-game & startup) -> 0 events.
        for code in ("0xffffffff", "0x40010004", "0x40010005", "0x40010008", "0xc000013a"):
            with self.subTest(code=code):
                self.assertEqual(self.run_monitor("exit_one", exit_code=code), [])
                self.assertEqual(self.run_monitor("exit_one", prefix="", exit_code=code), [])

        # Contrast: non-external exit code (e.g. 0x00000003) still reports UnexpectedExit.
        ev_real = self.run_monitor("exit_one", exit_code="0x00000003")
        self.assertEqual([e["tags"]["fault"] for e, _ in ev_real], ["UnexpectedExit"])
        self.assertIn("exit-00000003", ev_real[0][0]["fingerprint"][1])

        # 2. 0xffffffff / 0x40010004 WITH pending LuaError -> emits LuaError (0 UnexpectedExit).
        for code in ("0xffffffff", "0x40010004"):
            ev_lua = self.run_monitor("exit_one", body=tr.LUA, exit_code=code)
            self.assertEqual([e["tags"]["fault"] for e, _ in ev_lua], ["LuaError"])

        # 3. 0xffffffff / 0x40010004 WITH assertion -> emits DSTAssertion.
        ev_assert = self.run_monitor("exit_one", body=tr.ASSERT, exit_code="0xffffffff")
        self.assertEqual([e["tags"]["fault"] for e, _ in ev_assert], ["DSTAssertion"])
        self.assertEqual(ev_assert[0][0]["exception"]["values"][0]["value"], tr.EXPR)

        # 4. 0xffffffff WITH recorded native crash or attached minidump -> emits NativeCrash.
        if tr.WINDOWS:
            tmpl = self.get_template_mdmp()

            def attach_dmp(pid, work, _log, _page):
                (work / "donotstarvetogether_client.dmp").write_bytes(
                    patch_minidump_for_process(tmpl, pid, exc_code=0xC0000005)
                )

            ev_dmp = self.run_monitor("exit_one", role="client", exit_code="0xffffffff", before_exit=attach_dmp)
            self.assertEqual([e["tags"]["fault"] for e, _ in ev_dmp], ["NativeCrash"])
            self.assertEqual(ev_dmp[0][0]["tags"]["minidump"], "attached")
            self.assertIn("dst.dmp", ev_dmp[0][1])
        else:
            def record_sigsegv(_pid, _work, _log, page):
                def _set(t):
                    t.crash_signal = signal.SIGSEGV
                    t.crash_rip = 0x11000042
                    t.crash_bt[0] = 0x11000042
                    t.crash_bt_len = 1
                    t.crash_recorded = 1
                self.mutate_page(page, _set)

            ev_crash = self.run_monitor("exit_one", exit_code="0xffffffff", before_exit=record_sigsegv)
            self.assertEqual([e["tags"]["fault"] for e, _ in ev_crash], ["NativeCrash"])

    def test_pending_server_lua_error_priority_and_teardown_suppression(self):
        # Case A (STARVEJIT-2R): Server fatal LuaError followed immediately by
        # unattributed no-dump 0xc0000005 teardown fault -> ONLY LuaError.
        ev_2r = self.run_monitor("exit_one", body=tr.LUA, role="server", exit_code="0xc0000005")
        self.assertEqual([e["tags"]["fault"] for e, _ in ev_2r], ["LuaError"])
        self.assertEqual(ev_2r[0][0]["tags"]["minidump"], "none")
        self.assertEqual(ev_2r[0][0]["exception"]["values"][0]["value"], tr.MSG)

        # Case B (STARVEJIT-1PP / S2 / QQ): Server fatal LuaError followed by
        # external_module teardown fault (e.g. crashhandler64.dll+0x4911 exec AV)
        # both immediately (< grace) and right after flush_lua (> grace) -> ONLY LuaError.
        def record_external_teardown_fault(_pid, _work, _log, page):
            def _set(t):
                t.crash_signal = 0xC0000005 if tr.WINDOWS else signal.SIGSEGV
                t.crash_si_code = 8
                t.crash_rip = 0x7FFA8D2D4911
                t.crash_fault_addr = 0x7FFA8D2D4911
                t.crash_bt[0] = 0x7FFA8D2D4911
                t.crash_bt_len = 1
                t.crash_img_count = 1
                t.crash_imgs[0].image_addr = 0x7FFA8D2D0000
                t.crash_imgs[0].image_size = 0x58000
                t.crash_imgs[0].timestamp = 0x67001234
                t.crash_imgs[0].code_file = b"crashhandler64.dll"
                t.crash_recorded = 1
            self.mutate_page(page, _set)

        ev_1pp_imm = self.run_monitor(
            "exit_one",
            body=tr.LUA,
            role="server",
            exit_code="0xc0000005",
            before_exit=record_external_teardown_fault,
        )
        self.assertEqual([e["tags"]["fault"] for e, _ in ev_1pp_imm], ["LuaError"])

        ev_1pp_after_flush = self.run_monitor(
            "exit_one",
            body=tr.LUA,
            later="",
            role="server",
            exit_code="0xc0000005",
            before_exit=record_external_teardown_fault,
        )
        self.assertEqual([e["tags"]["fault"] for e, _ in ev_1pp_after_flush], ["LuaError"])

        # Case C (Negative guard): Server LuaError followed by a REAL StarveJIT/JIT
        # crash (jit_trace_mcode or starvejit module) MUST emit BOTH LuaError AND NativeCrash!
        def record_starvejit_jit_fault(_pid, _work, _log, page):
            def _set(t):
                t.crash_signal = 0xC0000005 if tr.WINDOWS else signal.SIGSEGV
                # fixture.cpp registers 0x11000000..0x11001000 as SJ_RANGE_TRACE_MCODE (kind 1)
                t.crash_rip = 0x11000042
                t.crash_bt[0] = 0x11000042
                t.crash_bt_len = 1
                t.crash_recorded = 1
            self.mutate_page(page, _set)

        ev_sj = self.run_monitor(
            "exit_one",
            body=tr.LUA,
            role="server",
            exit_code="0xc0000005",
            before_exit=record_starvejit_jit_fault,
        )
        self.assertEqual([e["tags"]["fault"] for e, _ in ev_sj], ["LuaError", "NativeCrash"])
        self.assertEqual(ev_sj[1][0]["tags"]["crash.region"], "jit_trace_mcode")

        # Case D (Negative guard): Client LuaError + dump-less 0xc0000005, or Server
        # LuaError + attached minidump -> emits BOTH LuaError AND NativeCrash!
        if tr.WINDOWS:
            ev_cli = self.run_monitor("exit_one", body=tr.LUA, role="client", exit_code="0xc0000005")
            self.assertEqual([e["tags"]["fault"] for e, _ in ev_cli], ["LuaError", "NativeCrash"])

            tmpl = self.get_template_mdmp()
            shard_dir = self.cwd / "Master"

            def attach_srv_dmp(pid, work, _log, _page):
                (work / "donotstarvetogether_master.dmp").write_bytes(
                    patch_minidump_for_process(tmpl, pid, exc_code=0xC0000005)
                )

            ev_srv_dmp = self.run_monitor(
                "exit_one",
                body=tr.LUA,
                role="server",
                work_dir=shard_dir,
                exit_code="0xc0000005",
                before_exit=attach_srv_dmp,
            )
            self.assertEqual([e["tags"]["fault"] for e, _ in ev_srv_dmp], ["LuaError", "NativeCrash"])
            self.assertNotIn("dst.dmp", ev_srv_dmp[0][1])
            self.assertIn("exception", ev_srv_dmp[0][0])
            self.assertIn("dst.dmp", ev_srv_dmp[1][1])
            self.assertEqual(ev_srv_dmp[1][0]["tags"]["minidump"], "attached")

    def test_mjit_and_caller_survive_host_suppression(self):
        for pc, caller, body, code, expected in (
            (0x12000042, 0, "", "0xe24c4a04", ["NativeCrash"]),
            (0x7FFA8D2D4911, 0x12000042, tr.LUA, "0xc0000005", ["LuaError", "NativeCrash"]),
            (0x7FFA8D2D4911, 0x11000042, "", "0xe04f4f4d", ["NativeCrash"]),
        ):
            with self.subTest(code=code):
                def record(_pid, _work, _log, page):
                    def fault(t):
                        t.crash_signal = int(code, 16) if tr.WINDOWS else signal.SIGSEGV
                        t.crash_rip = t.crash_bt[0] = pc
                        t.crash_bt[1] = caller
                        t.crash_bt_len = 2 if caller else 1
                        t.crash_recorded = 1
                    self.mutate_page(page, fault)

                events = self.run_monitor("exit_one", body=body, role="server",
                                          exit_code=code, before_exit=record)
                self.assertEqual([e["tags"]["fault"] for e, _ in events], expected)
                if not caller:
                    self.assertEqual(events[-1][0]["tags"]["crash.region"], "jit_mjit")

    @unittest.skipUnless(tr.WINDOWS, "Windows minidump and VEH comparison")
    def test_minidump_does_not_displace_matched_veh_evidence(self):
        template = self.get_template_mdmp()
        host = 0x7FFA8D2D4911
        module = 0x7FFA82000000
        for pc, caller, incomplete in (
            (0x11000042, 0, False), (host, 0x12000042, False),
            (host, module + 0x100, False), (host, module + 0x100, True),
            (0x12000042, 0, True), (host, 0x11000042, True),
        ):
            # The VEH observes an AV. An attached Klei OOM dump records
            # a different exception, while a truncated dump has a different PC.
            dump_code = 0xC0000005 if incomplete else 0xE04F4F4D
            with self.subTest(pc=pc, caller=caller, incomplete=incomplete):
                def record(pid, work, _log, page):
                    def fault(t):
                        t.crash_signal = 0xC0000005
                        t.crash_rip = t.crash_bt[0] = pc
                        t.crash_bt[1] = caller
                        t.crash_bt_len = 2 if caller else 1
                        t.self_base = t.crash_imgs[0].image_addr = module
                        t.crash_imgs[0].image_size = 0x40000
                        t.crash_imgs[0].code_file = b"dbghelp.dll"
                        t.crash_img_count = t.crash_recorded = 1
                    self.mutate_page(page, fault)
                    dump = bytearray(patch_minidump_for_process(template, pid, exc_code=dump_code,
                                                                exc_addr=host + 0x400))
                    if incomplete:
                        # Missing thread list leaves only the secondary exception PC.
                        count, directory = struct.unpack_from("<II", dump, 8)
                        for i in range(count):
                            offset = directory + i * 12
                            if struct.unpack_from("<I", dump, offset)[0] == 3:
                                struct.pack_into("<I", dump, offset, 0)
                    (work / "donotstarvetogether_master.dmp").write_bytes(dump)

                events = self.run_monitor("exit_one", role="server", exit_code="0xc0000005",
                                          body=tr.LUA if incomplete else "", before_exit=record)
                self.assertEqual([e["tags"]["fault"] for e, _ in events],
                                 ["LuaError", "NativeCrash"] if incomplete else ["NativeCrash"])
                self.assertEqual(events[-1][0]["tags"]["minidump"],
                                 "incomplete" if incomplete else "attached")

    def test_status_breakpoint_invalid_crt_param_and_klei_oom_handling(self):
        # 1. 0x80000003 (STATUS_BREAKPOINT, STARVEJIT-DV): log-less exit must
        #    classify as NativeCrash with symbolic STATUS_BREAKPOINT fingerprint
        #    (not blind UnexpectedExit), while assertion log still emits DSTAssertion.
        ev_bp = self.run_monitor("exit_one", exit_code="0x80000003")
        self.assertEqual([e["tags"]["fault"] for e, _ in ev_bp], ["NativeCrash"])
        self.assertEqual(ev_bp[0][0]["fingerprint"], ["NativeCrash", f"{tr.ROLE}:STATUS_BREAKPOINT"])
        self.assertNotIn("0x", ev_bp[0][0]["fingerprint"][1])
        if tr.WINDOWS:
            self.assertIn("debug_meta", ev_bp[0][0])
            self.assertTrue(ev_bp[0][0]["debug_meta"]["images"])

        # 0x80000003 with recorded telemetry RIP/backtrace preserves frames + debug_meta.images!
        def record_bp_bt(_pid, _work, _log, page):
            def _set(t):
                t.crash_signal = 0x80000003 if tr.WINDOWS else signal.SIGTRAP
                t.crash_rip = t.exe_base + 0x1040 if t.exe_base else 0x11000042
                t.crash_bt[0] = t.crash_rip
                t.crash_bt_len = 1
                t.crash_recorded = 1
            self.mutate_page(page, _set)

        ev_bp_bt = self.run_monitor("exit_one", exit_code="0x80000003", before_exit=record_bp_bt)
        self.assertEqual([e["tags"]["fault"] for e, _ in ev_bp_bt], ["NativeCrash"])
        self.assertTrue(ev_bp_bt[0][0]["exception"]["values"][0]["stacktrace"]["frames"])
        self.assertIn("debug_meta", ev_bp_bt[0][0])

        ev_bp_assert = self.run_monitor("exit_one", body=tr.ASSERT, exit_code="0x80000003")
        self.assertEqual([e["tags"]["fault"] for e, _ in ev_bp_assert], ["DSTAssertion"])

        # 2. 0xc0000417 (STATUS_INVALID_CRUNTIME_PARAMETER, STARVEJIT-TC / K6):
        ev_crt = self.run_monitor("exit_one", exit_code="0xc0000417")
        self.assertEqual([e["tags"]["fault"] for e, _ in ev_crt], ["NativeCrash"])
        self.assertEqual(
            ev_crt[0][0]["fingerprint"],
            ["NativeCrash", f"{tr.ROLE}:STATUS_INVALID_CRUNTIME_PARAMETER"],
        )
        self.assertNotIn("0x", ev_crt[0][0]["fingerprint"][1])

        # 3. 0xe04f4f4d (Klei explicit OOM, STARVEJIT-RK / 13P / FX / E8 / 1B2 / V7):
        #    Pure non-StarveJIT host OOM is suppressed (0 events), whereas a crash in
        #    a StarveJIT region still reports NativeCrash!
        oom_log = "[00:05:00]: Out of memory. Bytes requested: 30824704\n"
        self.assertEqual(self.run_monitor("exit_one", body=oom_log, exit_code="0xe04f4f4d"), [])

        if tr.WINDOWS:
            tmpl = self.get_template_mdmp()

            def attach_oom_dmp(pid, work, _log, _page):
                # ExceptionCode = 0xe04f4f4d inside non-StarveJIT module -> suppressed!
                (work / "donotstarvetogether_client.dmp").write_bytes(
                    patch_minidump_for_process(tmpl, pid, exc_code=0xE04F4F4D)
                )

            self.assertEqual(
                self.run_monitor("exit_one", body=oom_log, role="client", exit_code="0xe04f4f4d", before_exit=attach_oom_dmp),
                [],
            )

        def record_starvejit_oom(_pid, _work, _log, page):
            def _set(t):
                t.crash_signal = 0xE04F4F4D
                t.crash_rip = 0x11000042  # SJ_RANGE_TRACE_MCODE
                t.crash_bt[0] = 0x11000042
                t.crash_bt_len = 1
                t.crash_recorded = 1
            self.mutate_page(page, _set)

        ev_sj_oom = self.run_monitor("exit_one", exit_code="0xe04f4f4d", before_exit=record_starvejit_oom)
        self.assertEqual([e["tags"]["fault"] for e, _ in ev_sj_oom], ["NativeCrash"])
        self.assertEqual(ev_sj_oom[0][0]["tags"]["crash.region"], "jit_trace_mcode")

        # 4. 0xe24c4a04 (LUA_ERRMEM, STARVEJIT-12D):
        #    Low Lua GC (< 1024 MiB, fixture default is 123 MiB) -> host OS commit-limit
        #    exhaustion -> suppressed (0 events); high Lua GC (>= 1024 MiB) without host
        #    malloc failure in log -> reported as NativeCrash with LUA_ERRMEM token!
        self.assertEqual(
            self.run_monitor(
                "exit_one",
                body="[00:10:00]: SaveDataBuffer::InitSaveString - malloc of 4194304 bytes failed; save abandoned\n",
                exit_code="0xe24c4a04",
            ),
            [],
        )

        def set_high_lua_gc(_pid, _work, _log, page):
            def _set(t):
                t.gc_total_bytes = 2048 * 1024 * 1024
            self.mutate_page(page, _set)

        ev_high_gc = self.run_monitor("exit_one", exit_code="0xe24c4a04", before_exit=set_high_lua_gc)
        self.assertEqual([e["tags"]["fault"] for e, _ in ev_high_gc], ["NativeCrash"])
        self.assertEqual(ev_high_gc[0][0]["fingerprint"], ["NativeCrash", f"{tr.ROLE}:LUA_ERRMEM"])

    @unittest.skipIf(tr.WINDOWS, "Linux SIGHUP termination")
    def test_linux_sighup_suppression(self):
        # STARVEJIT-1H6 / 1HN: SIGHUP (1 -> 0x81) at startup or after c_shutdown()
        # must emit 0 UnexpectedExit events, while pending LuaError still flushes.
        self.assertEqual(self.run_monitor("hang", prefix="", role="server", kill_sig=signal.SIGHUP), [])
        shutdown_log = (
            "[00:30:00]: RemoteCommandInput: \"c_shutdown()\"\n"
            "[00:30:01]: [Shard] Stopping shard mode\n"
            "[00:30:01]: Collecting garbage...\n"
        )
        self.assertEqual(self.run_monitor("hang", body=shutdown_log, role="server", kill_sig=signal.SIGHUP), [])
        ev_lua = self.run_monitor("hang", body=tr.LUA, role="server", kill_sig=signal.SIGHUP)
        self.assertEqual([e["tags"]["fault"] for e, _ in ev_lua], ["LuaError"])

    @unittest.skipUnless(tr.WINDOWS, "Windows minidump directory bounds")
    def test_dump_search_stops_at_nearest_storage_root(self):
        template = self.get_template_mdmp()
        for relative, above in (
            ("custom/logs", 2),
            ("Klei/Custom/Master", 2),
            ("DoNotStarveTogether/Klei/Custom/Cluster_1/Master", 4),
        ):
            work = self.cwd / relative
            parent = work.parents[above - 1]
            for hinted in (True, False):
                with self.subTest(relative=relative, hinted=hinted):
                    path = parent / ("hint.dmp" if hinted else "donotstarvetogether_master.dmp")
                    token = base64.b64encode(tr.native(path).encode()).decode()
                    line = f"[00:00:21]: CrashReporter launched: CrashReporter.exe -d {token}\n"
                    def write_dump(pid, _work, _log, _page):
                        path.write_bytes(patch_minidump_for_process(template, pid, exc_code=0xC0000005))
                    events = self.run_monitor("exit_one", body=line if hinted else "", role="server",
                                              work_dir=work, exit_code="0xc0000005", before_exit=write_dump)
                    self.assertEqual([e["tags"]["fault"] for e, _ in events], ["NativeCrash"])
                    self.assertNotIn("dst.dmp", events[0][1])

    @unittest.skipUnless(tr.WINDOWS, "Win64 coarse mtime and dedicated-server dump discovery")
    def test_win64_coarse_mtime_and_parent_or_base64_dump_discovery(self):
        # 1. STARVEJIT-3H: Coarse-FS server_log.txt mtime rounded 4.0s below process
        #    start time MUST still be attached so LuaError is reported and exit(6) is deduped!
        ev_coarse = self.run_monitor(
            "exit_one",
            body=tr.LUA,
            role="server",
            work_dir=self.cwd / "CoarseCluster" / "Caves",
            exit_code="6",
            log_mtime_delta=-4.0,
        )
        self.assertEqual([e["tags"]["fault"] for e, _ in ev_coarse], ["LuaError"])
        self.assertEqual(ev_coarse[0][0]["tags"]["log_attached"], "true")

        # Genuinely stale log from 30s before process creation MUST still be rejected.
        ev_stale = self.run_monitor(
            "exit_one",
            body=tr.LUA,
            role="server",
            work_dir=self.cwd / "StaleCluster" / "Caves",
            exit_code="0x0000002a",
            log_mtime_delta=-30.0,
        )
        self.assertEqual([e["tags"]["fault"] for e, _ in ev_stale], ["UnexpectedExit"])
        self.assertEqual(ev_stale[0][0]["tags"]["log_attached"], "false")

        # 2. STARVEJIT-XM: Non-ASCII Windows user path ("小鸣儿") where Klei truncates
        #    the ".dmp written" line at "C:\Users\" and writes a dump with a non-default Unicode name
        #    into the parent DoNotStarveTogether/ root (3 levels above <userid>\Cluster_33\Master\),
        #    passing the full UTF-8 mixed-slash path via base64 "-d" in "CrashReporter launched:".
        tmpl = self.get_template_mdmp()
        klei_root = self.cwd / "Users" / "小鸣儿" / "Documents" / "Klei" / "DoNotStarveTogether"
        xm_shard = klei_root / "1712800576" / "Cluster_33" / "Master"
        xm_shard.mkdir(parents=True, exist_ok=True)
        xm_dmp = klei_root / "主世界 崩溃.DMP"
        win_klei_mixed = tr.native(klei_root).replace("\\Documents\\Klei\\DoNotStarveTogether", "/Documents/Klei//DoNotStarveTogether")
        win_dmp_mixed = win_klei_mixed + "/" + xm_dmp.name
        b64_d = base64.b64encode(win_dmp_mixed.encode("utf-8")).decode("ascii")
        b64_l = base64.b64encode((tr.native(xm_shard) + "/server_log.cr.txt").encode("utf-8")).decode("ascii")
        xm_body = (
            "[00:00:21]: C:\\Users\\\n"
            f'[00:00:21]: CrashReporter launched: E:\\DST\\bin64\\CrashReporter.exe "CrashReporter.exe" '
            f"-r {tr.ACTIVE_BUILD} -b UFJPRFVDVElPTg== -h cmVsZWFzZQ== -d {b64_d} -l {b64_l} -p V0lOMzI=\n"
        )
        expected_xm_bytes = []

        def write_xm_dump(pid, _work, _log, _page):
            patched = patch_minidump_for_process(tmpl, pid, exc_code=0xC0000005)
            xm_dmp.write_bytes(patched)
            expected_xm_bytes.append(patched)

        ev_xm = self.run_monitor(
            "exit_one",
            body=xm_body,
            role="server",
            work_dir=xm_shard,
            exit_code="0xc0000005",
            before_exit=write_xm_dump,
        )
        self.assertEqual([e["tags"]["fault"] for e, _ in ev_xm], ["NativeCrash"])
        self.assertEqual(ev_xm[0][0]["tags"]["minidump"], "attached")
        self.assertEqual(ev_xm[0][0]["tags"]["shard"], "Master")
        self.assertEqual(ev_xm[0][1]["dst.dmp"], expected_xm_bytes[0])

        # 3. Standard 2-level <DoNotStarveTogether>\Cluster_1\Caves\server_log.txt
        #    discovering <DoNotStarveTogether>\donotstarvetogether_caves.dmp via fallback:
        std_root = self.cwd / "DoNotStarveTogether"
        std_caves = std_root / "Cluster_1" / "Caves"
        std_caves.mkdir(parents=True, exist_ok=True)
        std_dmp = std_root / "donotstarvetogether_caves.dmp"
        expected_std_bytes = []

        def write_std_dump(pid, _work, _log, _page):
            patched = patch_minidump_for_process(tmpl, pid, exc_code=0xC0000005)
            std_dmp.write_bytes(patched)
            expected_std_bytes.append(patched)

        ev_std = self.run_monitor(
            "exit_one",
            body="",
            role="server",
            work_dir=std_caves,
            exit_code="0xc0000005",
            before_exit=write_std_dump,
        )
        self.assertEqual([e["tags"]["fault"] for e, _ in ev_std], ["NativeCrash"])
        self.assertEqual(ev_std[0][0]["tags"]["minidump"], "attached")
        self.assertEqual(ev_std[0][0]["tags"]["shard"], "Caves")
        self.assertEqual(ev_std[0][1]["dst.dmp"], expected_std_bytes[0])

        # 4. Security check: base64 -d pointing outside allowed Klei directories
        #    (e.g. Desktop\evil.dmp) MUST be rejected!
        outside_dir = self.cwd / "Users" / "小鸣儿" / "Desktop"
        outside_dir.mkdir(parents=True, exist_ok=True)
        evil_dmp = outside_dir / "evil.dmp"
        b64_evil = base64.b64encode(tr.native(evil_dmp).encode("utf-8")).decode("ascii")
        sec_shard = self.cwd / "Users" / "小鸣儿" / "Documents" / "Klei" / "DoNotStarveTogether_Sec" / "Cluster_1" / "Master"
        sec_shard.mkdir(parents=True, exist_ok=True)

        def write_evil_dump(pid, _work, _log, _page):
            evil_dmp.write_bytes(patch_minidump_for_process(tmpl, pid, exc_code=0xC0000005))

        ev_sec = self.run_monitor(
            "exit_one",
            body=f'[00:00:21]: CrashReporter launched: CrashReporter.exe "CrashReporter.exe" -d {b64_evil}\n',
            role="server",
            work_dir=sec_shard,
            exit_code="0xc0000005",
            before_exit=write_evil_dump,
        )
        self.assertEqual([e["tags"]["fault"] for e, _ in ev_sec], ["NativeCrash"])
        self.assertNotIn("dst.dmp", ev_sec[0][1])


if __name__ == "__main__":
    unittest.main(verbosity=2)
