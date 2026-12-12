#!/usr/bin/env python3
"""End-to-end automated tests for StarveJIT SJProf CLI (tools/sjprof.py)."""
from __future__ import annotations

import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
import xml.etree.ElementTree as ET
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SJ_BIN = ROOT / "bin" / "starvejit"
SJPROF_BIN = ROOT / "bin" / "starvejit-prof"

sys.path.insert(0, str(ROOT / "tools"))
import sjprof  # noqa: E402


def run_cmd(cmd: list[str], timeout: int = 30) -> str:
    res = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout)
    if res.returncode != 0:
        raise RuntimeError(f"{cmd} failed ({res.returncode}):\nSTDOUT:\n{res.stdout}\nSTDERR:\n{res.stderr}")
    return res.stdout


def test_cli_end_to_end():
    tmp_root = Path(os.environ.get("TMPDIR") or tempfile.gettempdir())
    tmp_root.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="sjprof_cli_test_", dir=tmp_root) as td:
        td_p = Path(td)
        script = td_p / "workload.lua"
        script.write_text(
            "local p = starvejit.profiler\n"
            "local function work(n)\n"
            "  local s = 0\n"
            "  for i = 1, n do s = s + i * 0.25 end\n"
            "  return s\n"
            "end\n"
            "local function nyi_abort()\n"
            "  local n = 0\n"
            "  for i = 1, 200 do\n"
            "    local t = {}\n"
            "    local ok = pcall(function() t[0/0] = 1 end)\n"
            "    if not ok then n = n + 1 end\n"
            "  end\n"
            "  return n\n"
            "end\n"
            "for f = 1, 6 do\n"
            "  p.push('Tick')\n"
            "  p.push('MathLoop'); assert(work(400000) > 0); p.pop()\n"
            "  if f == 2 then p.push('AbortBurst'); assert(nyi_abort() > 0); p.pop() end\n"
            "  p.mark('tick_done', 'f=' .. f)\n"
            "  p.counter('entities', f * 100)\n"
            "  p.pop()\n"
            "  p.frame()\n"
            "end\n",
            encoding="utf-8",
        )

        # 1. `starvejit-prof run` with all outputs
        out_run = td_p / "out_run"
        rep = run_cmd([
            str(SJPROF_BIN), "run", str(script),
            "--out", str(out_run), "--sample-us", "500",
            "--perfetto", "--speedscope", "--html",
        ])
        assert "STARVEJIT ADVANCED PROFILER REPORT" in rep
        assert "MathLoop" in rep
        assert "Top JIT Trace Aborts" in rep

        cap_file = out_run / "capture.sjprof"
        pf_file = out_run / "trace.json"
        ss_file = out_run / "flame.speedscope.json"
        ht_file = out_run / "report.html"
        assert cap_file.is_file() and pf_file.is_file() and ss_file.is_file() and ht_file.is_file()

        # 2. Parse & verify binary parser
        p1 = sjprof.parse_sjprof(cap_file)
        assert len(p1.frames) == 6
        assert p1.summary["jit_aborts"] >= 1
        assert p1.summary["jit_compiles"] >= 1
        assert len(p1.samples) >= 1

        # 3. Validate Perfetto JSON schema & fields
        pf_doc = json.loads(pf_file.read_text(encoding="utf-8"))
        assert "traceEvents" in pf_doc and len(pf_doc["traceEvents"]) > 10
        x_evs = [e for e in pf_doc["traceEvents"] if e.get("ph") == "X"]
        c_evs = [e for e in pf_doc["traceEvents"] if e.get("ph") == "C"]
        assert any(e["name"] == "MathLoop" and "tdur" in e for e in x_evs)
        assert any(e["name"] == "Frame MSPT" for e in c_evs)
        assert any(e["name"] == "entities" for e in c_evs)

        # 4. Validate Speedscope JSON schema & O/C stack balance
        ss_doc = json.loads(ss_file.read_text(encoding="utf-8"))
        assert ss_doc["$schema"] == "https://www.speedscope.app/file-format-schema.json"
        assert len(ss_doc["profiles"]) == 2
        ev_prof = next(pr for pr in ss_doc["profiles"] if pr["type"] == "evented")
        depth = 0
        last_at = -1.0
        for ev in ev_prof["events"]:
            assert ev["at"] >= last_at - 1e-6, f"Speedscope non-monotonic at={ev['at']} < {last_at}"
            last_at = ev["at"]
            depth += 1 if ev["type"] == "O" else -1
            assert depth >= 0, "Speedscope evented stack underflow"
        assert depth == 0, f"Speedscope evented stack unbalanced: depth={depth}"

        # 5. Validate HTML5 self-contained output (zero external CDN URLs)
        html_txt = ht_file.read_text(encoding="utf-8")
        assert "StarveJIT Advanced Profiler" in html_txt
        assert "http://" not in html_txt and "https://" not in html_txt, "HTML must be 100% offline/zero-CDN"
        assert "MathLoop" in html_txt

        # 6. Multi-process synchronized merge (2 captures -> merged Perfetto + merged HTML!)
        out_run2 = td_p / "out_run2"
        time.sleep(0.05)
        run_cmd([str(SJPROF_BIN), "run", str(script), "--out", str(out_run2), "--sample-us", "500"])
        cap_file2 = out_run2 / "capture.sjprof"
        merged_pf = td_p / "merged.trace.json"
        merged_ht = td_p / "merged.html"
        run_cmd([str(SJPROF_BIN), "perfetto", str(cap_file), str(cap_file2), "-o", str(merged_pf)])
        run_cmd([str(SJPROF_BIN), "html", str(cap_file), str(cap_file2), "-o", str(merged_ht)])
        m_doc = json.loads(merged_pf.read_text(encoding="utf-8"))
        pids = {e["pid"] for e in m_doc["traceEvents"] if "pid" in e}
        assert pids == {1, 2}, f"expected merged pids {{1, 2}}, got {pids}"
        p2_ts = [e["ts"] for e in m_doc["traceEvents"] if e.get("pid") == 2 and e.get("ph") == "X"]
        assert min(p2_ts) >= 40_000.0, f"expected pid=2 aligned ~50ms after pid=1, got min ts={min(p2_ts)}us"

        # 7. Error handling on invalid magic
        bad_file = td_p / "bad.sjprof"
        bad_file.write_bytes(b"NOTVALID12345678")
        try:
            sjprof.parse_sjprof(bad_file)
            raise AssertionError("expected ValueError on bad magic")
        except ValueError:
            pass

        # Frames-only must still observe engine Update pairs, with no zone events.
        frames_only = td_p / "frames_only.sjprof"
        run_cmd([str(SJ_BIN), "-e",
                 "local p=starvejit.profiler; assert(p.start{frames=true,zones=false,"
                 "vm=false,sample_us=0,alloc_bytes=0}); "
                 "for i=1,3 do p.push('Update'); p.push('nested'); p.pop(); p.pop() end; "
                 f"assert(p.stop({sjprof._lua_quote(str(frames_only))}))"])
        data = sjprof.parse_sjprof(frames_only)
        assert len(data.frames) == 3
        assert not any(e.kind == 1 for th in data.threads for e in th.events)
        for i, frame in enumerate(data.frames):
            frame.wall_ns = 29_999_999 + i
            frame.ts_ns = (i + 1) * 30_000_000
        metrics = sjprof.analyze_frames(data)
        assert metrics["over_30ms"] == 2 and metrics["over_33ms"] == 0
        assert metrics["cadence"]["dt_over_30ms"] == 2

        # 8. Regression: live dump duration > 0, NaN/Inf counters & invalid UTF-8 in JSON,
        #    explicit `--html <path>`, arg[0] preservation, and XSS-safe HTML escaping!
        edge_script = td_p / "edge_check.lua"
        live_bin = td_p / "live_edge.sjprof"
        direct_json = td_p / "direct_edge.json"
        edge_script.write_text(
            f"assert(arg[0] == {sjprof._lua_quote(str(edge_script.resolve()))}, 'arg[0] mismatch: ' .. tostring(arg[0]))\n"
            f"local p = starvejit.profiler\n"
            f"p.push('BadUTF8_\\255\\254_<img src=x onerror=alert(1)>')\n"
            f"local s = 0; for i = 1, 200000 do s = s + i * 0.5 end; assert(s > 0)\n"
            f"p.pop()\n"
            f"p.counter('nan_c', 0/0)\n"
            f"p.counter('inf_c', math.huge)\n"
            f"p.frame()\n"
            f"assert(p.dump({sjprof._lua_quote(str(live_bin))}))\n"
            f"assert(p.dump({sjprof._lua_quote(str(direct_json))}))\n",
            encoding="utf-8",
        )
        custom_html = td_p / "explicit_report.html"
        run_cmd([str(SJPROF_BIN), "run", str(edge_script), "--out", str(td_p / "edge_out"), "--html", str(custom_html)])
        assert custom_html.is_file(), "explicit --html <path> not created"
        live_pd = sjprof.parse_sjprof(live_bin)
        assert live_pd.duration_wall_ns > 0, "live dump had 0 duration_wall_ns"
        # Strict RFC 8259 UTF-8 JSON validation (forbids NaN/Infinity & invalid UTF-8)
        def _reject_const(c):
            raise ValueError(f"illegal JSON constant: {c}")
        json.loads(direct_json.read_text(encoding="utf-8"), parse_constant=_reject_const)
        edge_pf = td_p / "edge_pf.json"
        sjprof.export_perfetto([live_pd], edge_pf)
        json.loads(edge_pf.read_text(encoding="utf-8"), parse_constant=_reject_const)
        edge_html_txt = custom_html.read_text(encoding="utf-8")
        assert "esc(z.name)" in edge_html_txt, "HTML spike inside_zones must escape zone names"
        assert edge_html_txt.count('window.addEventListener("resize"') == 1, (
            "HTML must register exactly one window resize listener (no listener leak on process switch)"
        )

        # 9. Unit tests for DST Per-Mod / Per-Subsystem Lua Attribution (Feature 3)
        bucket_cases = [
            ("mods/workshop-123456/scripts/components/foo.lua:42 (OnUpdate)", ("mod:workshop-123456", "mod")),
            ("[JIT #17] mods\\workshop-999\\modmain.lua:10", ("mod:workshop-999", "mod")),
            ("mods/ActionQueueNeo/scripts/foo.lua:5", ("mod:ActionQueueNeo", "mod")),
            ("scripts/components/locomotor.lua:512 (OnUpdate)", ("component:locomotor", "component")),
            ("[JIT #4] scripts/prefabs/firesuppressor.lua:88", ("prefab:firesuppressor", "prefab")),
            ("scripts/widgets/inventorybar.lua:200 (OnUpdate)", ("widget:inventorybar", "widget")),
            ("scripts/screens/playerhud.lua:300", ("screen:playerhud", "screen")),
            ("scripts/stategraphs/SGwilson.lua:100", ("stategraph:SGwilson", "stategraph")),
            ("scripts/brains/pigbrain.lua:55", ("brain:pigbrain", "brain")),
            ("scripts/update.lua:45 (Update)", ("core:update.lua", "core")),
            ("[C] Move (exe+0x1234)", ("[C / Engine]", "c")),
            ("[builtin:pairs]", ("[Lua Builtin]", "builtin")),
            ("[JIT #88]", ("[JIT (unknown)]", "jit")),
        ]
        for raw_nm, expected in bucket_cases:
            got = sjprof.classify_lua_bucket(raw_nm)
            assert got == expected, f"classify_lua_bucket({raw_nm!r}) = {got!r}, expected {expected!r}"

        # 10. End-to-end: Inter-Frame Gap Stall Detector (Feature 1), Per-Spike Lua Correlation (Feature 2),
        #     Per-Mod/Subsystem Attribution (Feature 3), and JIT:compile strict nesting (Bug 4)!
        diag_script = td_p / "diag_features.lua"
        diag_bin = td_p / "diag_features.sjprof"
        diag_script.write_text(
            "local p = starvejit.profiler\n"
            "local mod_fn = assert(loadstring([[\n"
            "  local s = 0\n"
            "  for i = 1, 900000 do s = s + (i % 7) * 0.25 end\n"
            "  return s\n"
            "]], '@mods/workshop-3851578386/scripts/components/lagmod.lua'))\n"
            "local comp_fn = assert(loadstring([[\n"
            "  local s = 0\n"
            "  for i = 1, 900000 do s = s + (i % 5) * 0.5 end\n"
            "  return s\n"
            "]], '@scripts/components/locomotor.lua'))\n"
            "local function busy_ms(ms)\n"
            "  local t0 = p.clock_ns()\n"
            "  local a = 0\n"
            "  while p.clock_ns() - t0 < ms * 1000000 do\n"
            "    for i = 1, 10000 do a = a + i * 0.125 end\n"
            "  end\n"
            "  return a\n"
            "end\n"
            "p.start({ sample_us = 250, mode = 'z', frame_zone = 'Update', label = 'diag' })\n"
            "-- Frame 1: normal Update + inner zones during JIT recording (tests Bug 4 zero-overlap)\n"
            "p.push('Update')\n"
            "for i = 1, 120 do\n"
            "  p.push('RecInner'); local x = i * 2; assert(x >= 2); p.pop()\n"
            "end\n"
            "assert(comp_fn() > 0)\n"
            "p.pop()\n"
            "-- Inter-frame gap > 45ms OUTSIDE Update with an instrumented Render zone!\n"
            "p.push('RenderSwapStall')\n"
            "assert(busy_ms(48) > 0)\n"
            "p.pop()\n"
            "-- Frame 2: heavy spike inside Update calling mod_fn (tests Features 2 & 3)\n"
            "p.push('Update')\n"
            "p.push('Simulation::luaUpdate')\n"
            "for k = 1, 6 do assert(mod_fn() > 0) end\n"
            "p.pop()\n"
            "p.pop()\n"
            "-- Frame 3: short Update\n"
            "p.push('Update')\n"
            "assert(comp_fn() > 0)\n"
            "p.pop()\n"
            "local res, err = p.stop(" + sjprof._lua_quote(str(diag_bin)) + ")\n"
            "assert(res, tostring(err))\n",
            encoding="utf-8",
        )
        run_cmd([str(SJ_BIN), str(diag_script)])
        diag_pd = sjprof.parse_sjprof(diag_bin)
        assert len(diag_pd.frames) == 3, f"expected 3 Update frames, got {len(diag_pd.frames)}"

        # Bug 4: verify JIT:compile / JIT:compile_side NEVER partially overlaps any other main-thread zone!
        main_th = next(th for th in diag_pd.threads if th.is_main)
        z_evs = [e for e in main_th.events if e.kind == 1 and e.dur_ns > 0]
        jit_evs = [e for e in z_evs if diag_pd.s(e.name_id) in ("JIT:compile", "JIT:compile_side")]
        assert len(jit_evs) >= 1, "expected at least 1 JIT:compile zone event"
        for je in jit_evs:
            js, jend = je.ts_ns, je.ts_ns + je.dur_ns
            for oe in z_evs:
                if oe is je:
                    continue
                os_, oend = oe.ts_ns, oe.ts_ns + oe.dur_ns
                # Disjoint OR strictly nested (one contains the other)
                disjoint = (jend <= os_) or (oend <= js)
                j_in_o = (os_ <= js) and (jend <= oend)
                o_in_j = (js <= os_) and (oend <= jend)
                assert disjoint or j_in_o or o_in_j, (
                    f"Partial overlap between {diag_pd.s(je.name_id)} [{js},{jend}] and "
                    f"{diag_pd.s(oe.name_id)} [{os_},{oend}]"
                )

        # Feature 1: Inter-Frame Cadence & Gap Stall Detector
        dfr = sjprof.analyze_frames(diag_pd, top_spikes=8)
        assert dfr["cadence"]["intervals"] == 2
        assert dfr["cadence"]["gap_over_33ms"] >= 1, f"expected >=1 gap >33.3ms, got {dfr['cadence']}"
        assert dfr["cadence"]["gap_max_ms"] >= 40.0, f"expected gap_max_ms >= 40ms, got {dfr['cadence']['gap_max_ms']}"
        assert len(dfr["gap_stalls"]) >= 1
        top_gap = dfr["gap_stalls"][0]
        assert any(z["name"] == "RenderSwapStall" for z in top_gap["zones"]), (
            f"expected RenderSwapStall correlated in inter-frame gap, got {top_gap['zones']}"
        )

        # Feature 2: Per-Spike Lua Call-Stack Correlation
        assert dfr["spikes"][0]["sample_weight"] >= 1 and len(dfr["spikes"][0]["top_lua"]) >= 1, (
            f"expected correlated Lua samples on worst spike frame, got {dfr['spikes'][0]}"
        )

        # Feature 3: Per-Mod / Per-Subsystem Attribution
        dsa = sjprof.analyze_samples(diag_pd)
        mod_buckets = {m["bucket"]: m for m in dsa["by_module"]}
        assert "mod:workshop-3851578386" in mod_buckets, f"missing workshop mod bucket in {list(mod_buckets)}"
        assert "component:locomotor" in mod_buckets, f"missing component:locomotor bucket in {list(mod_buckets)}"

        diag_rep = sjprof.format_report(diag_pd)
        assert "Cadence (dt):" in diag_rep
        assert "Worst Inter-Frame Gap Stalls" in diag_rep
        assert "[Main]RenderSwapStall" in diag_rep
        assert "lua   :" in diag_rep
        assert "Per-Mod / Per-Subsystem Lua Attribution" in diag_rep
        assert "mod:workshop-3851578386" in diag_rep

        diag_html = td_p / "diag_report.html"
        sjprof.export_html([diag_pd], diag_html)
        diag_html_txt = diag_html.read_text(encoding="utf-8")
        assert "mod:workshop-3851578386" in diag_html_txt
        assert "RenderSwapStall" in diag_html_txt
        assert "tbl-gaps" in diag_html_txt and "tbl-modules" in diag_html_txt

        # 11. Bug 3: SJ_PROF_FLAG_COARSE_CPU binary flag -> clean n/a CPU rendering (no bogus 175%, tdur, or * stall!)
        coarse_bin = td_p / "coarse_cpu.sjprof"
        raw_bytes = bytearray(diag_bin.read_bytes())
        # Header layout: 8B magic ("SJPROF01"), 4B version (1), 4B flags (offset 12..16)
        raw_bytes[12:16] = (sjprof.SJ_PROF_FLAG_COARSE_CPU).to_bytes(4, "little")
        coarse_bin.write_bytes(bytes(raw_bytes))
        coarse_pd = sjprof.parse_sjprof(coarse_bin)
        assert coarse_pd.coarse_cpu is True
        coarse_fr = sjprof.analyze_frames(coarse_pd)
        for sp in coarse_fr["spikes"]:
            if sp["wall_ms"] < 50.0:
                assert sp["cpu_ms"] is None and sp["wait_ms"] is None, f"coarse <50ms spike must have None cpu/wait: {sp}"
        coarse_rep = sjprof.format_report(coarse_pd, sort_by="cpu")
        assert "coarse 10ms OS" in coarse_rep
        assert "Per-zone CPU omitted" in coarse_rep
        assert "cpu unavailable on coarse clock" in coarse_rep
        # Ensure zero '*' CPU/W stall flags in the Zones table
        zones_sec = coarse_rep.split("-- 3. Native C++ & Lua Zones")[1].split("-- 4. Hot Lua")[0]
        assert "%*" not in zones_sec, f"coarse_cpu report must not emit bogus CPU/W* warnings:\n{zones_sec}"
        assert "     n/a" in zones_sec
        coarse_pf = td_p / "coarse_pf.json"
        sjprof.export_perfetto([coarse_pd], coarse_pf)
        coarse_pf_doc = json.loads(coarse_pf.read_text(encoding="utf-8"))
        for ev in coarse_pf_doc["traceEvents"]:
            if ev.get("ph") == "X" and not str(ev.get("cat", "")).startswith("lua_sample"):
                assert "tdur" not in ev, f"coarse_cpu Perfetto must not emit per-zone tdur: {ev}"
                assert "wait_ms" not in ev.get("args", {}), f"coarse_cpu Perfetto must not emit wait_ms: {ev}"
            if ev.get("ph") == "C" and ev.get("name") == "Frame MSPT":
                assert "cpu_ms" not in ev.get("args", {}), f"coarse_cpu Frame MSPT must omit cpu_ms: {ev}"
        coarse_html = td_p / "coarse_report.html"
        sjprof.export_html([coarse_pd], coarse_html)
        assert '"coarse_cpu":true' in coarse_html.read_text(encoding="utf-8")

        # 12. Regression: __gc finalizer zones inside GC:major_step have ZERO same-depth clashes
        #     and ZERO parent self-time double-subtraction!
        gcfin_script = td_p / "gcfin_nest.lua"
        gcfin_bin = td_p / "gcfin_nest.sjprof"
        gcfin_script.write_text(
            "local p = starvejit.profiler\n"
            "p.start({ sample_us = 0, zones = true, vm = true, label = 'gcfin' })\n"
            "p.push('OuterGCWrap')\n"
            "for i = 1, 150 do\n"
            "  local u = newproxy(true)\n"
            "  getmetatable(u).__gc = function()\n"
            "    p.push('FinInner')\n"
            "    local a = 0; for j = 1, 400 do a = a + j end\n"
            "    assert(a > 0)\n"
            "    p.pop()\n"
            "  end\n"
            "end\n"
            "local t0 = p.clock_ns()\n"
            "while p.clock_ns() - t0 < 2000000 do end\n"
            "collectgarbage('step', 100)\n"
            "collectgarbage('collect')\n"
            "p.pop()\n"
            "assert(p.stop(" + sjprof._lua_quote(str(gcfin_bin)) + "))\n",
            encoding="utf-8",
        )
        run_cmd([str(SJ_BIN), str(gcfin_script)])
        gf_pd = sjprof.parse_sjprof(gcfin_bin)
        gf_mth = next(th for th in gf_pd.threads if th.is_main)
        gf_evs = [e for e in gf_mth.events if e.kind == 1 and e.dur_ns > 0]
        for i, a in enumerate(gf_evs):
            a0, a1 = a.ts_ns, a.ts_ns + a.dur_ns
            for b in gf_evs[i + 1:]:
                b0, b1 = b.ts_ns, b.ts_ns + b.dur_ns
                disjoint = (a1 <= b0) or (b1 <= a0)
                if not disjoint:
                    assert a.depth != b.depth, (
                        f"Same-depth overlap between {gf_pd.s(a.name_id)}@{a.depth} and {gf_pd.s(b.name_id)}@{b.depth}"
                    )
                    assert (b0 <= a0 and a1 <= b1) or (a0 <= b0 and b1 <= a1), (
                        f"Partial overlap between {gf_pd.s(a.name_id)} and {gf_pd.s(b.name_id)}"
                    )
        gf_zmap = {gf_pd.s(z.name_id): z for z in gf_mth.zstats}
        assert "FinInner" in gf_zmap and "OuterGCWrap" in gf_zmap
        assert gf_zmap["OuterGCWrap"].self_wall_ns >= 1_500_000, (
            f"OuterGCWrap self_wall_ns double-subtracted: {gf_zmap['OuterGCWrap']}"
        )

        # 13. Regression: analyze_samples by_module picks innermost (hottest) frame for inclusive top_func
        synth_pd = sjprof.ProfileData(
            path="synth", version=1, flags=0, start_realtime_ns=0, duration_wall_ns=10_000_000,
            duration_cpu_ns=10_000_000, exe_base=0, pid=1, sample_interval_us=1000, sample_mode="z",
            is_windows=False, jit_enabled=True, proc_name="synth", label="synth", summary={},
            strings=[
                "",
                "scripts/update.lua:30",
                "mods/workshop-777/modmain.lua:10 (entry)",
                "mods/workshop-777/scripts/components/hot.lua:99 (HotLoop)",
                "[C] Move (exe+0x100)",
            ],
            threads=[], frames=[], traces={}, aborts=[], texits=[],
            samples=[sjprof.Sample(ts_ns=1000, weight=5, traceno=0, cpp_zone_id=0, vmstate="C", frames=[1, 2, 3, 4])],
            async_zones=[],
        )
        synth_sa = sjprof.analyze_samples(synth_pd)
        synth_mods = {m["bucket"]: m for m in synth_sa["by_module"]}
        assert synth_mods["mod:workshop-777"]["top_func"] == "mods/workshop-777/scripts/components/hot.lua:99 (HotLoop)", (
            f"expected innermost mod function, got {synth_mods['mod:workshop-777']}"
        )

        # 14. Full v2 Instrumentation + Flamegraph SVG + Tracy Export + v1 Backward Compatibility
        v2_script = td_p / "v2_full_telemetry.lua"
        v2_bin = td_p / "v2_full.sjprof"
        v2_script.write_text(
            "local p = starvejit.profiler\n"
            "collectgarbage('collect')\n"
            "local old_tbl = {}\n"
            "for i = 1, 400 do old_tbl[i] = { id = i } end\n"
            "collectgarbage('collect')\n"
            "p.start({ sample_us = 300, alloc_bytes = 4096, mode = 'z', frame_zone = 'Update', label = 'v2full' })\n"
            "local poly_fns = {\n"
            "  function(x) return x + 1 end, function(x) return x + 2 end,\n"
            "  function(x) return x + 3 end, function(x) return x + 4 end,\n"
            "  math.abs, function(x) return x + 5 end, math.floor, function(x) return x + 6 end,\n"
            "}\n"
            "local nring, kept = {}, {}\n"
            "for f = 1, 3 do\n"
            "  p.push('Update')\n"
            "  p.push('AllocAndGC')\n"
            "  for i = 1, 15000 do\n"
            "    local t = { k = i, s = 'str_' .. (i % 400) }\n"
            "    nring[(i % 32) + 1] = t\n"
            "    if i % 60 == 0 then old_tbl[(i % 400) + 1].c = t; kept[#kept + 1] = t end\n"
            "  end\n"
            "  p.pop()\n"
            "  p.push('PolyPIC')\n"
            "  local pa = 0\n"
            "  for r = 1, 80 do\n"
            "    for i = 1, #poly_fns do pa = pa + poly_fns[i]((i == 5) and -r or r) end\n"
            "  end\n"
            "  assert(pa > 0)\n"
            "  p.pop()\n"
            "  p.push('SideAbort')\n"
            "  local sn = 0\n"
            "  for i = 1, 600 do\n"
            "    if i % 5 == 0 then local t = {}; pcall(function() t[0/0] = 1 end); sn = sn + 1 else sn = sn + 2 end\n"
            "  end\n"
            "  assert(sn > 0)\n"
            "  p.pop()\n"
            "  p.push('Ctrl\\001\\007CharZone'); p.mark('FrameNote', 'hit scripts/widgets/uiframe.lua:10'); p.pop()\n"
            "  p.pop()\n"
            "end\n"
            "starvejit.opt.start('maxtrace=80', 'sizemcode=64', 'maxmcode=192')\n"
            "local evk = {}\n"
            "for k = 1, 140 do\n"
            "  local fn = assert(loadstring('local s=0; for i=1,100 do s=s+(i+'..k..')%7 end; return s'))\n"
            "  evk[k] = fn; assert(fn() >= 0)\n"
            "end\n"
            "starvejit.opt.start('maxtrace=1000', 'sizemcode=64', 'maxmcode=2048')\n"
            "starvejit.flush()\n"
            "assert(p.stop(" + sjprof._lua_quote(str(v2_bin)) + "))\n",
            encoding="utf-8",
        )
        run_cmd([str(SJ_BIN), str(v2_script)])
        v2_pd = sjprof.parse_sjprof(v2_bin)
        assert v2_pd.version == 2
        assert len(v2_pd.rec_spans) >= 2, f"expected rec_spans >= 2, got {len(v2_pd.rec_spans)}"
        assert len(v2_pd.alloc_samples) >= 10, f"expected alloc_samples >= 10, got {len(v2_pd.alloc_samples)}"
        assert len(v2_pd.evict_diags) >= 1, f"expected evict_diags >= 1, got {len(v2_pd.evict_diags)}"
        assert len(v2_pd.flush_diags) >= 1 and v2_pd.flush_diags[-1].reason == sjprof.FLUSH_REASON_NAMES.index("user")
        assert v2_pd.summary["gc_minor_nursery_scanned"] > 0
        assert v2_pd.summary["gc_minor_remset_scanned"] > 0
        assert v2_pd.summary["gc_minor_promoted_bytes"] > 0
        assert v2_pd.summary["gc_minor_freed_bytes"] > 0
        assert v2_pd.summary["jit_rec_abort_count"] >= 1
        assert v2_pd.summary["jit_pic_armed"] >= 1 and v2_pd.summary["jit_pic_promoted"] >= 1
        assert any(te.last_abort_reason_id != 0 for te in v2_pd.texits), "expected linked last_abort on texits"

        v2_rep = run_cmd([str(SJPROF_BIN), "report", str(v2_bin)])
        for needle in (
            "Recording: OK",
            "SJPIC Health:",
            "MCode & Eviction:",
            "Slab Blockers",
            "Minor Internals:",
            "Sampled Lua Allocation Profiler",
            "By Object Type:",
            "Top Allocation Sites",
        ):
            assert needle in v2_rep, f"v2 report missing {needle!r}:\n{v2_rep}"

        # Perfetto v2: independent JIT:record virtual track (tid 0x70000002) + Lua Alloc (KB) counter
        v2_pf = td_p / "v2.trace.json"
        run_cmd([str(SJPROF_BIN), "perfetto", str(v2_bin), "-o", str(v2_pf)])
        v2_pf_doc = json.loads(v2_pf.read_text(encoding="utf-8"))
        rec_meta = [e for e in v2_pf_doc["traceEvents"] if e.get("ph") == "M" and e.get("args", {}).get("name") == "JIT:record"]
        assert len(rec_meta) == 1 and rec_meta[0]["tid"] == sjprof.VIRTUAL_TID_JIT_RECORD
        rec_evs = [e for e in v2_pf_doc["traceEvents"] if e.get("tid") == sjprof.VIRTUAL_TID_JIT_RECORD and e.get("ph") == "X"]
        assert len(rec_evs) == len(v2_pd.rec_spans)
        assert any(e.get("ph") == "C" and e.get("name") == "Lua Alloc (KB)" for e in v2_pf_doc["traceEvents"])

        # Speedscope --alloc emits 3rd bytes allocation profile
        v2_ss_al = td_p / "v2_alloc.speedscope.json"
        run_cmd([str(SJPROF_BIN), "speedscope", str(v2_bin), "--alloc", "-o", str(v2_ss_al)])
        ss_al_doc = json.loads(v2_ss_al.read_text(encoding="utf-8"))
        assert any(pr.get("unit") == "bytes" and "Allocations" in pr.get("name", "") for pr in ss_al_doc["profiles"])

        # HTML v2: includes JIT:record track, alloc tables, and remains 100% offline
        v2_ht = td_p / "v2_report.html"
        run_cmd([str(SJPROF_BIN), "html", str(v2_bin), "-o", str(v2_ht)])
        v2_ht_txt = v2_ht.read_text(encoding="utf-8")
        assert "http://" not in v2_ht_txt and "https://" not in v2_ht_txt
        assert "JIT:record" in v2_ht_txt and "tbl-alloc-sites" in v2_ht_txt

        # Interactive SVG Flamegraphs: lua, zones, alloc, --alloc-type, --start-ms/--end-ms, --icicle, multi-file merge
        for kind in ("lua", "zones", "alloc"):
            fg_out = td_p / f"fg_{kind}.svg"
            run_cmd([str(SJPROF_BIN), "flamegraph", str(v2_bin), "--kind", kind, "-o", str(fg_out)])
            ET.parse(fg_out)  # strict XML 1.0 validation (also verifies Ctrl\001\007CharZone sanitization!)
            fg_txt = fg_out.read_text(encoding="utf-8")
            assert "Reset Zoom" in fg_txt and "Search (Ctrl+F)" in fg_txt
        fg_filt = td_p / "fg_alloc_table_icicle.svg"
        run_cmd([
            str(SJPROF_BIN), "flamegraph", str(v2_bin), str(v2_bin),
            "--kind", "alloc", "--alloc-type", "table", "--start-ms", "0", "--end-ms", "60000",
            "--icicle", "-o", str(fg_filt),
        ])
        ET.parse(fg_filt)

        # Tracy-optimized Perfetto JSON invariants (single + multi-process)
        tr_json = td_p / "v2_for_tracy.json"
        sjprof.export_perfetto([v2_pd, diag_pd], tr_json, for_tracy=True)
        tr_doc = json.loads(tr_json.read_text(encoding="utf-8"))
        tr_evs = tr_doc["traceEvents"]
        # Verify uint32-safe tids & strictly balanced B/E per (pid, tid)
        be_depth: dict[tuple[int, int], int] = {}
        for ev in tr_evs:
            if "tid" in ev:
                assert 0 <= int(ev["tid"]) <= 0xFFFFFFFF, f"Tracy tid overflow: {ev}"
            ph = ev.get("ph")
            if ph in ("B", "E"):
                key = (ev["pid"], ev["tid"])
                be_depth[key] = be_depth.get(key, 0) + (1 if ph == "B" else -1)
                assert be_depth[key] >= 0, f"Tracy B/E underflow on {key}"
            if ph == "i" and ev.get("cat") != "frame":
                assert "frame" not in ev["name"].lower(), f"Tracy non-frame instant must not contain 'frame': {ev['name']}"
        assert all(d == 0 for d in be_depth.values()), f"Tracy B/E unbalanced: {be_depth}"
        assert any(e.get("ph") == "i" and e.get("cat") == "frame" and e["name"].endswith("Frame") for e in tr_evs)
        assert any(
            e.get("ph") == "C" and any(k.endswith("heap_total_bytes") for k in e.get("args", {}))
            for e in tr_evs
        )

        # Native Tracy CLI export (when tracy-import-chrome is available in environment)
        try:
            sjprof.find_tracy_import_chrome()
            has_tracy = True
        except FileNotFoundError:
            has_tracy = False
        if has_tracy:
            tr_out = td_p / "v2_merged.tracy"
            run_cmd([str(SJPROF_BIN), "tracy", str(v2_bin), str(diag_bin), "-o", str(tr_out)])
            assert tr_out.is_file() and tr_out.stat().st_size > 100
            csv_env = os.environ.get("SJPROF_TRACY_CSVEXPORT") or shutil.which("tracy-csvexport")
            csv_bin = Path(csv_env) if csv_env else None
            if csv_bin and csv_bin.is_file():
                csv_out = run_cmd([str(csv_bin), str(tr_out)])
                assert "JIT:record_" in csv_out or "AllocAndGC" in csv_out

        # v1 backward compatibility check on real v1 stress capture if provided via env
        v1_env = os.environ.get("SJPROF_V1_SAMPLE")
        v1_sample = Path(v1_env) if v1_env else None
        if v1_sample and v1_sample.is_file():
            v1_pd = sjprof.parse_sjprof(v1_sample)
            assert v1_pd.version == 1 and len(v1_pd.frames) > 0
            assert "STARVEJIT ADVANCED PROFILER REPORT" in sjprof.format_report(v1_pd, top_n=5)
            v1_fg = td_p / "v1_compat.svg"
            sjprof.export_flamegraph([v1_pd], v1_fg, kind="lua", start_ms=0.0, end_ms=5000.0)
            ET.parse(v1_fg)

    print("  [PASS] SJProf CLI end-to-end (v1+v2 parser, report, Perfetto single+merged+JIT:record, Speedscope O/C+alloc, offline HTML5, SVG flamegraph lua/zones/alloc, native Tracy export, cadence/gaps, spike-Lua, mod-buckets, coarse-CPU, GC-finalizer nesting)")


if __name__ == "__main__":
    test_cli_end_to_end()
