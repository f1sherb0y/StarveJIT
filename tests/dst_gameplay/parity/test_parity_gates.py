"""Focused negative tests for parity runtime/log/shutdown gates and differential comparison (including python -O)."""

from __future__ import annotations

from contextlib import redirect_stdout
import copy
from io import StringIO
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
if str(HERE) not in sys.path:
    sys.path.insert(0, str(HERE))

import compare as parity_compare  # noqa: E402
from run_768513_probes import (  # noqa: E402
    EXPECTED_CASES_COUNT,
    EXPECTED_CONTRACT_COUNT,
    parse_probe_lines,
    verify_linux_luna,
)
from staging import (  # noqa: E402
    resolve_and_verify_dst_root,
    stage_dedicated_server,
    DEDICATED_EXE,
    verify_clean_shutdown,
    verify_linux_injection_banner,
    verify_runtime_identity,
    verify_runtime_mode,
    verify_win64_injection_log,
)


def _sample_record(mode: str = "stock") -> dict:
    return {
        "build": "768513",
        "os": "linux",
        "mode": mode,
        "exe_sha256": "54605000b7be85a92d1dea73e027233f44d16c897ab687c3a17927e2d2a685b3",
        "scripts_sha256": "8148f737cd9d55018de3008fba8fd1c27fd0337e8c152a7c945472e318805590",
        "suite_sha256": "abc123",
        "stale_refs": ["Stale Component Reference: entity [GUID]"],
        "dup_nv": [],
        "anim_miss": [],
        "hex_grid": ["[HXGRID] 1 0 0 0 0"],
        "rows": {
            "cell/move4_1_away": '1|"2,3,4"',
            "petsave/boat8_4": '4|"critter_puppy"|1.064|0|1.143',
            "numeric/parse17": "6|4294967295|nil|true|4294967295|true|-1",
            "format/value5_fmt1": '1|"3"',
            "info/global_type": "6|\"C\"|true|0|-1|-1|0",
        },
    }


class ParityGateNegativeTests(unittest.TestCase):
    def test_version_selects_only_released_profiles_and_still_requires_matching_files(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            game = Path(tmp)
            (game / "bin64").mkdir()
            (game / "data/databundles").mkdir(parents=True)
            (game / "bin64" / DEDICATED_EXE).write_bytes(b"wrong executable")
            (game / "data/databundles/scripts.zip").write_bytes(b"wrong scripts")
            for build in ("765779", "768513", "768736"):
                (game / "version.txt").write_text(build + "\n", encoding="utf-8")
                with self.subTest(build=build), self.assertRaisesRegex(RuntimeError, "SHA-256 mismatch"):
                    resolve_and_verify_dst_root(game / "bin64")
            (game / "version.txt").write_text("999999", encoding="utf-8")
            with self.assertRaisesRegex(RuntimeError, "Unsupported DST build"):
                resolve_and_verify_dst_root(game)

    def test_staged_data_resolves_mods_inside_the_test_installation(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            game, stage = Path(tmp) / "game", Path(tmp) / "test"
            for directory in ("bin64", "linux64", "data/databundles", "mods"):
                (game / directory).mkdir(parents=True)
            (game / "bin64" / DEDICATED_EXE).touch()
            (game / "version.txt").write_bytes(b"768736")
            (game / "data/databundles/scripts.zip").write_bytes(b"scripts")
            (game / "data/scripts_readme.txt").write_bytes(b"readme")
            (game / "mods/modsettings.lua").write_bytes(b"-- installed settings")
            stage_dedicated_server(game, stage, stock=True)
            (stage / "mods/modsettings.lua").write_bytes(b"-- test settings")
            # The server changes directory to data, then reads ../mods.
            self.assertEqual((stage / "data/../mods/modsettings.lua").read_bytes(), b"-- test settings")
            self.assertEqual((stage / "data/databundles/scripts.zip").read_bytes(), b"scripts")
            self.assertEqual((stage / "data/scripts_readme.txt").read_bytes(), b"readme")

    def test_runtime_identity_and_mode_reject_fallback_and_wrong_jit_tier(self) -> None:
        verify_runtime_identity("nil", stock=True)
        verify_runtime_identity("table", stock=False)
        with self.assertRaises(RuntimeError):
            verify_runtime_identity("nil", stock=False)  # vanilla fallback caught
        with self.assertRaises(RuntimeError):
            verify_runtime_identity("table", stock=True)  # unintended injection caught
        verify_runtime_mode("jit", "jit")
        with self.assertRaises(RuntimeError):
            verify_runtime_mode("interpreter", "jit")

    def test_linux_and_win64_injection_logs_reject_missing_skip_partial_or_wrong_jit(self) -> None:
        good_lin = "[StarveJIT] Injected into DST Dedicated Server (build 768513, Lua 5.1 ABI, JIT=ON, DirectBridge=271)"
        verify_linux_injection_banner(good_lin, "768513", jit=True)
        with self.assertRaises(RuntimeError):
            verify_linux_injection_banner(good_lin, "768513", jit=False)
        with self.assertRaises(RuntimeError):
            verify_linux_injection_banner(good_lin, "765779", jit=True)

        startup = (
            "[StarveJIT] Injected into DST Dedicated Server (build 768513, JIT=ON)\n"
            "[StarveJIT] Win64 Engine: LunaThunk=33/33, registered 252/252 DirectBridge leaves\n"
        )
        good_win = startup + "[StarveJIT pid=123] Steam game server at exit: closed remaining connection\n"
        verify_win64_injection_log(good_win, "768513", jit=True, require_full_engine=True)
        verify_win64_injection_log(good_win.replace("closed remaining connection", "already closed"), "768513", jit=True)
        for bad_win in (
            "",
            "   \n",
            good_win.replace("JIT=ON", "JIT=OFF"),
            good_win.replace("LunaThunk=33/33", "LunaThunk=32/33"),
            good_win.replace("registered 252/", "registered 250/"),
            good_win + "[StarveJIT] SKIP hook lua_error\n",
            good_win + "[StarveJIT] prologue check failed\n",
            startup,
            good_win + "[StarveJIT pid=123] Steam game server at exit: already closed\n",
        ):
            with self.assertRaises(RuntimeError):
                verify_win64_injection_log(bad_win, "768513", jit=True, require_full_engine=True)

    def test_linux_luna_control_requires_the_actual_engine_summary(self) -> None:
        on = "[StarveJIT] Engine opts (Linux Server 768513): mat4 luna-thunk-v2"
        off = on.replace(" luna-thunk-v2", "")
        verify_linux_luna(on, "768513", True)
        verify_linux_luna(off, "768513", False)
        for bad, want in (("", False), (on, False), (off, True), (on + "\n" + on, True),
                          (off.replace("768513", "765779"), False)):
            with self.subTest(log=bad), self.assertRaises(RuntimeError):
                verify_linux_luna(bad, "768513", want)

    def test_shutdown_requires_final_marker_and_clean_process_exit(self) -> None:
        log = "[00:00:12]: ALL_DONE\n[00:00:12]: Shutting down\r\n"
        verify_clean_shutdown(0, log)
        for rc in (-11, 139, 0xC0000409):
            with self.subTest(returncode=rc), self.assertRaises(RuntimeError):
                verify_clean_shutdown(rc, log)
        for line in ("ALL_DONE", "[Special Event] Shutting down hallowed_nights"):
            with self.subTest(line=line), self.assertRaises(RuntimeError):
                verify_clean_shutdown(0, f"[00:00:12]: {line}\n")

    def test_compare_catches_order_float_hex_diagnostic_and_unexpected_failures(self) -> None:
        stock = _sample_record("stock")
        good_jit = _sample_record("jit")
        self.assertEqual(list(parity_compare.compare(stock, good_jit)), [])

        # Swap-with-last order regression (4,2,3 instead of 2,3,4)
        bad_order = copy.deepcopy(good_jit)
        bad_order["rows"]["cell/move4_1_away"] = '1|"4,2,3"'
        self.assertEqual(len(list(parity_compare.compare(stock, bad_order))), 1)

        # Missing observation key
        missing_key = copy.deepcopy(good_jit)
        del missing_key["rows"]["petsave/boat8_4"]
        self.assertEqual(len(list(parity_compare.compare(stock, missing_key))), 1)

        # Stale-reference diagnostic count/content mismatch
        bad_diag = copy.deepcopy(good_jit)
        bad_diag["stale_refs"].append("Stale Component Reference: entity [GUID]")
        deltas = list(parity_compare.compare(stock, bad_diag))
        self.assertEqual([d[0] for d in deltas], ["diagnostic/stale_refs"])

        # Hex grid mismatch
        bad_hex = copy.deepcopy(good_jit)
        bad_hex["hex_grid"] = ["[HXGRID] 1 1 0 0 0"]
        deltas = list(parity_compare.compare(stock, bad_hex))
        self.assertEqual([d[0] for d in deltas], ["diagnostic/hex_grid"])

        # Cross-OS / hash mismatch rejected
        wrong_os = copy.deepcopy(good_jit)
        wrong_os["os"] = "windows"
        with self.assertRaises(ValueError):
            list(parity_compare.compare(stock, wrong_os))

        # UNEXPECTED error row & non-stock first argument rejected by CLI
        with tempfile.TemporaryDirectory() as tmp:
            td = Path(tmp)
            s_path = td / "stock.json"
            j_path = td / "jit.json"
            u_path = td / "unexpected.json"
            s_path.write_text(json.dumps(stock), encoding="utf-8")
            j_path.write_text(json.dumps(bad_order), encoding="utf-8")
            unexp = copy.deepcopy(good_jit)
            unexp["rows"]["error/spatial"] = "UNEXPECTED boom"
            u_path.write_text(json.dumps(unexp), encoding="utf-8")

            self.assertEqual(parity_compare.main([str(s_path), str(j_path)]), 1)
            with self.assertRaises(ValueError):
                parity_compare.load(u_path)
            with self.assertRaises(SystemExit):
                parity_compare.main([str(j_path), str(s_path)])

    def test_baseline_classifies_fixes_remaining_failures_and_new_differences(self) -> None:
        stock = _sample_record()
        before = _sample_record("jit")
        after = _sample_record("jit")
        before["rows"]["cell/move4_1_away"] = '1|"4,2,3"'
        before["stale_refs"] = after["stale_refs"] = []
        after["rows"]["format/value5_fmt1"] = '1|"2"'
        with tempfile.TemporaryDirectory() as tmp:
            paths = [Path(tmp) / name for name in ("stock.json", "before.json", "after.json")]
            for path, record in zip(paths, (stock, before, after)):
                path.write_text(json.dumps(record), encoding="utf-8")
            args = [str(paths[0]), str(paths[2]), "--baseline", str(paths[1])]
            with redirect_stdout(StringIO()) as output:
                self.assertEqual(parity_compare.main(args), 1)
            self.assertEqual(json.loads(output.getvalue().splitlines()[-1]), {
                "restored": ["cell/move4_1_away"],
                "still_different": ["diagnostic/stale_refs"],
                "new": ["format/value5_fmt1"],
            })
            paths[2].write_text(json.dumps(_sample_record("jit")), encoding="utf-8")
            with redirect_stdout(StringIO()):
                self.assertEqual(parity_compare.main(args), 0)
            paths[2].write_text(json.dumps(_sample_record("interpreter")), encoding="utf-8")
            with self.assertRaises(SystemExit):
                parity_compare.main(args)

    def test_independent_probe_count_gate_rejects_missing_contract_or_cases_line(self) -> None:
        self.assertEqual(EXPECTED_CASES_COUNT, 3164)
        self.assertEqual(EXPECTED_CONTRACT_COUNT, 15)

        cases_block = ["MODE=jit"] + [
            f"grp/item_{i}={i}" for i in range(1, EXPECTED_CASES_COUNT + 1)
        ] + [f"AUDIT_COUNT={EXPECTED_CASES_COUNT}", "ALL_DONE"]
        contract_block = [
            f"probe_{i}=ok_{i}" for i in range(1, EXPECTED_CONTRACT_COUNT + 1)
        ] + ["ALL_DONE"]

        rows_only = parse_probe_lines(
            cases_block, expected_mode="jit", include_contract_probes=False
        )
        self.assertEqual(len(rows_only), EXPECTED_CASES_COUNT)

        rows_full = parse_probe_lines(
            cases_block + contract_block,
            expected_mode="jit",
            include_contract_probes=True,
        )
        self.assertEqual(len(rows_full), EXPECTED_CASES_COUNT + EXPECTED_CONTRACT_COUNT)

        # Dropping one contract probe line MUST fail even though ALL_DONE is present!
        missing_one_contract = cases_block + contract_block[:5] + contract_block[6:]
        with self.assertRaises(RuntimeError):
            parse_probe_lines(
                missing_one_contract,
                expected_mode="jit",
                include_contract_probes=True,
            )

        # Extra contract probe line MUST also fail!
        extra_one_contract = (
            cases_block + ["probe_extra=1"] + contract_block
        )
        with self.assertRaises(RuntimeError):
            parse_probe_lines(
                extra_one_contract,
                expected_mode="jit",
                include_contract_probes=True,
            )

        # Dropping one cases.lua line (even if AUDIT_COUNT were adjusted) MUST fail!
        forged_short_cases = (
            ["MODE=jit"]
            + [f"grp/item_{i}={i}" for i in range(1, EXPECTED_CASES_COUNT)]
            + [f"AUDIT_COUNT={EXPECTED_CASES_COUNT - 1}", "ALL_DONE"]
        )
        with self.assertRaises(RuntimeError):
            parse_probe_lines(
                forged_short_cases + contract_block,
                expected_mode="jit",
                include_contract_probes=True,
            )

        # Missing ALL_DONE terminator MUST fail!
        with self.assertRaises(RuntimeError):
            parse_probe_lines(
                cases_block + contract_block[:-1],
                expected_mode="jit",
                include_contract_probes=True,
            )

    def test_all_gates_stay_enforced_under_python_optimize_flag(self) -> None:
        if getattr(sys.flags, "optimize", 0) >= 1:
            return  # Already running inside the -O child check.
        proc = subprocess.run(
            [sys.executable, "-O", str(Path(__file__).resolve())],
            capture_output=True,
            text=True,
        )
        self.assertEqual(proc.returncode, 0, f"python -O failed:\n{proc.stdout}\n{proc.stderr}")


if __name__ == "__main__":
    unittest.main()
