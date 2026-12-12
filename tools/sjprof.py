#!/usr/bin/env python3
"""StarveJIT Advanced Profiler (SJProf) — Analyzer, Exporter, HTML UI & Live DST Driver.

Subcommands:
  report     <file.sjprof ...>   Print detailed CLI root-cause report (zones, spikes, Lua, JIT, GC, alloc)
  perfetto   <file.sjprof ...>   Export Chrome Trace / Perfetto JSON (supports Server+Client merge!)
  tracy      <file.sjprof ...>   Export native Tracy v0.15.0 (.tracy) capture via tracy-import-chrome
  flamegraph <file.sjprof ...>   Export offline interactive SVG flamegraph (lua, zones, or alloc)
  speedscope <file.sjprof>       Export Speedscope flamegraph JSON (sampled Lua + evented zones)
  html       <file.sjprof ...>   Generate self-contained interactive HTML5 timeline + flamegraph report
  run        <script.lua>        Profile a standalone Lua script via StarveJIT and analyze
  capture    [server|client|both] Live timed capture from DST via dst-debugger (dstd)
"""
from __future__ import annotations

import argparse
import bisect
import collections
from concurrent.futures import ThreadPoolExecutor
import html as html_mod
import json
import math
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import time
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any

SJ_PROF_FLAG_COARSE_CPU = 1 << 0

CAT_NAMES = {
    0: "dst_cpp",
    1: "dst_lua",
    2: "vm_gc",
    3: "vm_jit",
    4: "user",
    5: "frame",
}

VM_BUCKETS = [
    "JIT Native",
    "Interpreter",
    "C (from Lua)",
    "GC",
    "JIT Compile",
    "C++ Engine (outside Lua)",
]

TRLINK_NAMES = {
    0: "none",
    1: "root",
    2: "loop",
    3: "tail-rec",
    4: "up-rec",
    5: "down-rec",
    6: "interp",
    7: "return",
    8: "stitch",
}

ALLOC_TYPE_NAMES = [
    "other",
    "table",
    "table_data",
    "string",
    "closure",
    "upval",
    "udata",
    "thread",
    "proto",
    "buffer",
    "trace",
    "cdata",
]

EXIT_STATE_NAMES = [
    "warming",
    "compiling",
    "snap-done-aborted",
    "snap-done-tail",
    "stitch",
    "pic-warming",
    "pic-miss",
    "pic-full",
    "pic-closed",
    "pic-disqualified",
    "gc",
    "ccall-poly",
    "profile",
    "error",
    "maxside",
]

FLUSH_REASON_NAMES = [
    "unknown",
    "maxtrace",
    "mcode_full",
    "mcode_os",
    "user",
    "hook",
    "profile",
    "basemt",
    "setupval",
    "ccall_defer",
]

EVICT_STAGE_NAMES = [
    "ok",
    "hook_gc_or_small",
    "ccall_depth",
    "live_lt_2",
    "all_pinned",
    "no_reclaimable_slabs",
    "keep_closure_all",
    "reclaim_failed",
    "reclaim_only",
]

REC_OUTCOME_NAMES = [
    "JIT:record_ok",
    "JIT:record_side",
    "JIT:record_stitch",
    "JIT:record_abort",
    "JIT:record_abort_side",
    "JIT:record_abort_stitch",
]

VIRTUAL_TID_LUA_SAMPLER = 0x70000001
VIRTUAL_TID_JIT_RECORD  = 0x70000002
VIRTUAL_TID_ALLOC_SAMP  = 0x70000003

ROOT_DIR = Path(__file__).resolve().parent.parent


@dataclass
class ZoneStat:
    name_id: int
    cat: int
    count: int
    total_wall_ns: int
    self_wall_ns: int
    total_cpu_ns: int
    self_cpu_ns: int
    max_wall_ns: int
    min_wall_ns: int


@dataclass
class Event:
    ts_ns: int
    dur_ns: int
    cpu_ns: int
    name_id: int
    arg_id: int
    aux: int
    depth: int
    kind: int
    cat: int


@dataclass
class ThreadData:
    tid: int
    name: str
    is_main: bool
    dropped_events: int
    zstats: list[ZoneStat]
    events: list[Event]


@dataclass
class FrameRecord:
    ts_ns: int
    wall_ns: int
    cpu_ns: int
    lua_wall_ns: int
    gc_wall_ns: int
    jit_wall_ns: int
    heap_bytes: int
    old_bytes: int
    mcode_bytes: int
    active_traces: int
    compiles: int
    aborts: int
    flushes: int
    evictions: int
    texits: int
    alloc_bytes: int = 0
    rec_abort_ns: int = 0
    rec_work_ns: int = 0


@dataclass
class TraceMeta:
    traceno: int
    parent: int
    exitno: int
    linktype: int
    pic_hub: bool
    nins: int
    szmcode: int
    loc_str_id: int
    timer_hits: int
    total_exits: int


@dataclass
class AbortEntry:
    loc_str_id: int
    reason_str_id: int
    err_code: int
    count: int
    wasted_wall_ns: int = 0
    wasted_work_ns: int = 0
    wasted_ir: int = 0
    wasted_snap: int = 0
    retries: int = 0


@dataclass
class TExitEntry:
    traceno: int
    exitno: int
    snap_loc_str_id: int
    count: int
    exit_state: int = 0
    pic_kind: int = 0
    pic_has_stub: bool = False
    key_overflow: bool = False
    pic_count: int = 0
    distinct_keys: int = 0
    last_abort_err: int = 0
    abort_count: int = 0
    last_abort_reason_id: int = 0


@dataclass
class JitRecSpan:
    ts_ns: int
    dur_ns: int
    work_ns: int
    traceno: int
    parent: int
    exitno: int
    loc_str_id: int
    reason_str_id: int
    nins: int
    nsnap: int
    bc_count: int
    retries: int
    outcome: int


@dataclass
class AllocSample:
    ts_ns: int
    bytes: int
    obj_bytes: int
    traceno: int
    cpp_zone_id: int
    obj_type: int
    frames: list[int]


@dataclass
class EvictRecord:
    ts_ns: int
    dur_ns: int
    mcode_before: int
    mcode_after: int
    live_traces: int
    evicted_traces: int
    total_slabs: int
    reclaimable_slabs: int
    picked_slabs: int
    reclaimed_slabs: int
    blk_exitstub: int
    blk_pinned: int
    blk_pic_stub: int
    blk_cross_link: int
    need_mcode: bool
    succeeded: bool
    fail_stage: int


@dataclass
class FlushRecord:
    ts_ns: int
    mcode_bytes: int
    prev_traces: int
    total_slabs: int
    slabs_exitstub: int
    slabs_pic_stub: int
    reason: int


@dataclass
class Sample:
    ts_ns: int
    weight: int
    traceno: int
    cpp_zone_id: int
    vmstate: str
    frames: list[int]


@dataclass
class AsyncZone:
    zone_str_id: int
    vm_bucket: int
    ticks: int


@dataclass
class ProfileData:
    path: str
    version: int
    flags: int
    start_realtime_ns: int
    duration_wall_ns: int
    duration_cpu_ns: int
    exe_base: int
    pid: int
    sample_interval_us: int
    sample_mode: str
    is_windows: bool
    jit_enabled: bool
    proc_name: str
    label: str
    summary: dict[str, Any]
    strings: list[str]
    threads: list[ThreadData]
    frames: list[FrameRecord]
    traces: dict[int, TraceMeta]
    aborts: list[AbortEntry]
    texits: list[TExitEntry]
    samples: list[Sample]
    async_zones: list[AsyncZone]
    rec_spans: list[JitRecSpan] = field(default_factory=list)
    alloc_samples: list[AllocSample] = field(default_factory=list)
    evict_diags: list[EvictRecord] = field(default_factory=list)
    flush_diags: list[FlushRecord] = field(default_factory=list)
    alloc_interval_bytes: int = 0

    def s(self, sid: int) -> str:
        if 0 < sid < len(self.strings):
            return self.strings[sid]
        return ""

    @property
    def coarse_cpu(self) -> bool:
        return bool(self.flags & SJ_PROF_FLAG_COARSE_CPU)

    @property
    def display_name(self) -> str:
        if self.label and self.proc_name and self.label.lower() not in self.proc_name.lower():
            return f"{self.proc_name} ({self.label})"
        return self.label or self.proc_name or Path(self.path).stem


# ---- Binary .sjprof v1/v2 Parser ------------------------------------------

def parse_sjprof(path: str | Path) -> ProfileData:
    raw = Path(path).read_bytes()
    off = 0
    if len(raw) < 16 or raw[:8] != b"SJPROF01":
        raise ValueError(f"{path}: invalid SJPROF magic (got {raw[:8]!r})")
    off = 8

    version, flags = struct.unpack_from("<II", raw, off); off += 8
    if version not in (1, 2):
        raise ValueError(f"{path}: unsupported SJPROF version {version}")

    hdr_fmt = "<QQQQIIBBBB"
    (start_realtime_ns, duration_wall_ns, duration_cpu_ns, exe_base,
     pid, sample_interval_us, sample_mode_b, is_win_b, jit_on_b, _res) = struct.unpack_from(
        hdr_fmt, raw, off
    )
    off += struct.calcsize(hdr_fmt)
    proc_name = raw[off:off + 64].split(b"\x00", 1)[0].decode("utf-8", "replace"); off += 64
    label = raw[off:off + 64].split(b"\x00", 1)[0].decode("utf-8", "replace"); off += 64

    cnt_fmt = "<8I"
    (num_strings, num_threads, num_frames, num_samples,
     num_traces, num_aborts, num_texits, num_azones) = struct.unpack_from(cnt_fmt, raw, off)
    off += struct.calcsize(cnt_fmt)

    gc_fmt = "<17Q"
    gc_fields = struct.unpack_from(gc_fmt, raw, off); off += struct.calcsize(gc_fmt)
    jit_fmt = "<IIQQIIIIQQQQII"
    (jit_compiles, jit_side_traces, jit_compile_wall_ns, jit_compile_max_ns,
     jit_aborts, jit_flushes, jit_evicts, jit_active_traces,
     jit_evicted_traces, jit_evicted_mcode_bytes, jit_total_exits,
     total_sample_weight, dropped_samples, _pad) = struct.unpack_from(jit_fmt, raw, off)
    off += struct.calcsize(jit_fmt)
    vm_fmt = "<6Q"
    async_vm_ticks = list(struct.unpack_from(vm_fmt, raw, off)); off += struct.calcsize(vm_fmt)

    summary = {
        "gc_total_wall_ns": gc_fields[0],
        "gc_minor_count": gc_fields[1],
        "gc_minor_wall_ns": gc_fields[2],
        "gc_minor_max_ns": gc_fields[3],
        "gc_minor_freed": gc_fields[4],
        "gc_major_step_count": gc_fields[5],
        "gc_major_step_wall_ns": gc_fields[6],
        "gc_major_step_max_ns": gc_fields[7],
        "gc_atomic_count": gc_fields[8],
        "gc_atomic_wall_ns": gc_fields[9],
        "gc_atomic_max_ns": gc_fields[10],
        "gc_full_count": gc_fields[11],
        "gc_full_wall_ns": gc_fields[12],
        "gc_full_max_ns": gc_fields[13],
        "gc_start_bytes": gc_fields[14],
        "gc_peak_bytes": gc_fields[15],
        "gc_end_bytes": gc_fields[16],
        "jit_compiles": jit_compiles,
        "jit_side_traces": jit_side_traces,
        "jit_compile_wall_ns": jit_compile_wall_ns,
        "jit_compile_max_ns": jit_compile_max_ns,
        "jit_aborts": jit_aborts,
        "jit_flushes": jit_flushes,
        "jit_evicts": jit_evicts,
        "jit_active_traces": jit_active_traces,
        "jit_evicted_traces": jit_evicted_traces,
        "jit_evicted_mcode_bytes": jit_evicted_mcode_bytes,
        "jit_total_exits": jit_total_exits,
        "total_sample_weight": total_sample_weight,
        "dropped_samples": dropped_samples,
        "async_vm_ticks": async_vm_ticks,
    }

    # 2. String Table
    strings = [""]
    for _ in range(num_strings):
        (slen,) = struct.unpack_from("<H", raw, off); off += 2
        strings.append(raw[off:off + slen].decode("utf-8", "replace"))
        off += slen

    # 3. Threads
    threads: list[ThreadData] = []
    ev_struct = struct.Struct("<QQQIIIHBB")
    zs_struct = struct.Struct("<IBBH7Q")
    for _ in range(num_threads):
        (tid,) = struct.unpack_from("<Q", raw, off); off += 8
        tname = raw[off:off + 32].split(b"\x00", 1)[0].decode("utf-8", "replace"); off += 32
        is_main, nz, nev, dropped = struct.unpack_from("<4I", raw, off); off += 16

        zstats: list[ZoneStat] = []
        for _ in range(nz):
            nid, cat, _p1, _p2, cnt, tw, sw, tc, sc, mx, mn = zs_struct.unpack_from(raw, off)
            off += zs_struct.size
            zstats.append(ZoneStat(nid, cat, cnt, tw, sw, tc, sc, mx, mn))

        events: list[Event] = []
        for _ in range(nev):
            ts, dur, cpu, nid, aid, aux, dep, knd, cat = ev_struct.unpack_from(raw, off)
            off += ev_struct.size
            events.append(Event(ts, dur, cpu, nid, aid, aux, dep, knd, cat))

        threads.append(ThreadData(tid, tname, bool(is_main), dropped, zstats, events))

    # 4. Frames
    frames: list[FrameRecord] = []
    fr_struct = struct.Struct("<9Q6I")
    for _ in range(num_frames):
        vals = fr_struct.unpack_from(raw, off); off += fr_struct.size
        frames.append(FrameRecord(*vals))

    # 5. Traces
    traces: dict[int, TraceMeta] = {}
    tr_struct = struct.Struct("<IIHBBIIIQQ")
    for _ in range(num_traces):
        trno, par, ex, lt, pic, nins, szmc, loc_id, thits, tex = tr_struct.unpack_from(raw, off)
        off += tr_struct.size
        traces[trno] = TraceMeta(trno, par, ex, lt, bool(pic), nins, szmc, loc_id, thits, tex)

    # 6. Aborts
    aborts: list[AbortEntry] = []
    ab_struct = struct.Struct("<4I")
    for _ in range(num_aborts):
        loc_id, rsn_id, ec, cnt = ab_struct.unpack_from(raw, off); off += ab_struct.size
        aborts.append(AbortEntry(loc_id, rsn_id, ec, cnt))

    # 7. Trace Exits
    texits: list[TExitEntry] = []
    te_struct = struct.Struct("<IIIQ")
    for _ in range(num_texits):
        trno, ex, loc_id, cnt = te_struct.unpack_from(raw, off); off += te_struct.size
        texits.append(TExitEntry(trno, ex, loc_id, cnt))

    # 8. Lua Stack Samples
    samples: list[Sample] = []
    sp_struct = struct.Struct("<QIIIBB")
    for _ in range(num_samples):
        ts, w, trno, cz, vm_b, dep = sp_struct.unpack_from(raw, off); off += sp_struct.size
        fids = list(struct.unpack_from(f"<{dep}I", raw, off)) if dep > 0 else []
        off += dep * 4
        samples.append(Sample(ts, w, trno, cz, chr(vm_b) if 32 <= vm_b < 127 else "?", fids))

    # 9. Async Zones
    async_zones: list[AsyncZone] = []
    az_struct = struct.Struct("<IBBHQ")
    for _ in range(num_azones):
        zid, vmb, _p1, _p2, ticks = az_struct.unpack_from(raw, off); off += az_struct.size
        async_zones.append(AsyncZone(zid, vmb, ticks))

    # 10. v2 Extended Diagnostics
    rec_spans: list[JitRecSpan] = []
    alloc_samples: list[AllocSample] = []
    evict_diags: list[EvictRecord] = []
    flush_diags: list[FlushRecord] = []
    alloc_interval_bytes = 0

    if version >= 2:
        if raw[off:off + 4] != b"SJV2":
            raise ValueError(f"{path}: missing SJV2 section marker at offset {off}")
        off += 4
        (num_rec_spans, num_alloc_samples, num_evict_diags, num_flush_diags,
         num_abort_ext, num_texit_ext, num_frame_ext, alloc_interval_bytes) = struct.unpack_from("<8I", raw, off)
        off += 32

        mgc = struct.unpack_from("<10Q", raw, off); off += 80
        summary.update({
            "gc_minor_nursery_scanned": mgc[0],
            "gc_minor_remset_scanned": mgc[1],
            "gc_minor_remset_bytes": mgc[2],
            "gc_minor_oldweak_scanned": mgc[3],
            "gc_minor_oldthreads_scanned": mgc[4],
            "gc_minor_str_dirty_buckets": mgc[5],
            "gc_minor_promoted_bytes": mgc[6],
            "gc_minor_promoted_objs": mgc[7],
            "gc_minor_freed_bytes": mgc[8],
            "gc_minor_freed_objs": mgc[9],
        })

        jrec = struct.unpack_from("<12Q", raw, off); off += 96
        summary.update({
            "jit_rec_ok_count": jrec[0],
            "jit_rec_ok_wall_ns": jrec[1],
            "jit_rec_ok_work_ns": jrec[2],
            "jit_rec_ok_ir": jrec[3],
            "jit_rec_ok_snap": jrec[4],
            "jit_rec_abort_count": jrec[5],
            "jit_rec_abort_wall_ns": jrec[6],
            "jit_rec_abort_work_ns": jrec[7],
            "jit_rec_abort_ir": jrec[8],
            "jit_rec_abort_snap": jrec[9],
            "jit_rec_retries": jrec[10],
            "jit_rec_max_abort_ns": jrec[11],
        })

        jpic = struct.unpack_from("<7Q", raw, off); off += 56
        summary.update({
            "jit_pic_armed": jpic[0],
            "jit_pic_promoted": jpic[1],
            "jit_pic_inserts": jpic[2],
            "jit_pic_full_exits": jpic[3],
            "jit_pic_miss_exits": jpic[4],
            "jit_pic_closed_exits": jpic[5],
            "jit_pic_disqual_exits": jpic[6],
        })

        jev = struct.unpack_from("<11Q", raw, off); off += 88
        jfl_reasons = list(struct.unpack_from("<10I", raw, off)); off += 40
        summary.update({
            "jit_evict_attempts": jev[0],
            "jit_evict_failures": jev[1],
            "jit_evict_reclaim_only": jev[2],
            "jit_evict_mcode_attempts": jev[3],
            "jit_evict_mcode_failures": jev[4],
            "jit_evict_slabs_picked": jev[5],
            "jit_evict_slabs_reclaimed": jev[6],
            "jit_evict_blk_exitstub": jev[7],
            "jit_evict_blk_pinned": jev[8],
            "jit_evict_blk_pic_stub": jev[9],
            "jit_evict_blk_cross_link": jev[10],
            "jit_flush_reasons": jfl_reasons,
        })

        alloc_tot_b, alloc_tot_s, alloc_drop_s, n_atypes = struct.unpack_from("<QQII", raw, off); off += 24
        alloc_b_by_t: list[int] = []
        alloc_c_by_t: list[int] = []
        for _ in range(n_atypes):
            ab, ac = struct.unpack_from("<QQ", raw, off); off += 16
            alloc_b_by_t.append(ab)
            alloc_c_by_t.append(ac)
        summary.update({
            "alloc_interval_bytes": alloc_interval_bytes,
            "alloc_total_bytes": alloc_tot_b,
            "alloc_total_samples": alloc_tot_s,
            "alloc_dropped_samples": alloc_drop_s,
            "alloc_bytes_by_type": alloc_b_by_t,
            "alloc_count_by_type": alloc_c_by_t,
        })

        # 10b. JIT Recording Spans
        rs_struct = struct.Struct("<QQQIIIIIHHHBB")
        for _ in range(num_rec_spans):
            vals = rs_struct.unpack_from(raw, off); off += rs_struct.size
            rec_spans.append(JitRecSpan(*vals))

        # 10c. Sampled Lua Allocations
        as_struct = struct.Struct("<QQIIIBB")
        for _ in range(num_alloc_samples):
            ts, by, oby, trno, cz, otype, dep = as_struct.unpack_from(raw, off); off += as_struct.size
            fids = list(struct.unpack_from(f"<{dep}I", raw, off)) if dep > 0 else []
            off += dep * 4
            alloc_samples.append(AllocSample(ts, by, oby, trno, cz, otype, fids))

        # 10d. Abort Extended Info
        abx_struct = struct.Struct("<QQQQI")
        for i in range(num_abort_ext):
            ww, wwk, wir, wsn, ret = abx_struct.unpack_from(raw, off); off += abx_struct.size
            if i < len(aborts):
                aborts[i].wasted_wall_ns = ww
                aborts[i].wasted_work_ns = wwk
                aborts[i].wasted_ir = wir
                aborts[i].wasted_snap = wsn
                aborts[i].retries = ret

        # 10e. Trace Exit Extended Info
        tex_struct = struct.Struct("<BBBBHHHII")
        for i in range(num_texit_ext):
            es, pk, phs, ko, pc, dk, lae, ac, lar = tex_struct.unpack_from(raw, off); off += tex_struct.size
            if i < len(texits):
                texits[i].exit_state = es
                texits[i].pic_kind = pk
                texits[i].pic_has_stub = bool(phs)
                texits[i].key_overflow = bool(ko)
                texits[i].pic_count = pc
                texits[i].distinct_keys = dk
                texits[i].last_abort_err = lae
                texits[i].abort_count = ac
                texits[i].last_abort_reason_id = lar

        # 10f. Eviction Diagnostic Records
        evr_struct = struct.Struct("<QQQQIIIIIIIIIIBBBB")
        for _ in range(num_evict_diags):
            vals = evr_struct.unpack_from(raw, off); off += evr_struct.size
            evict_diags.append(EvictRecord(
                ts_ns=vals[0], dur_ns=vals[1], mcode_before=vals[2], mcode_after=vals[3],
                live_traces=vals[4], evicted_traces=vals[5], total_slabs=vals[6],
                reclaimable_slabs=vals[7], picked_slabs=vals[8], reclaimed_slabs=vals[9],
                blk_exitstub=vals[10], blk_pinned=vals[11], blk_pic_stub=vals[12],
                blk_cross_link=vals[13], need_mcode=bool(vals[14]), succeeded=bool(vals[15]),
                fail_stage=vals[16],
            ))

        # 10g. Flush Diagnostic Records
        flr_struct = struct.Struct("<QQIIIIBBBB")
        for _ in range(num_flush_diags):
            vals = flr_struct.unpack_from(raw, off); off += flr_struct.size
            flush_diags.append(FlushRecord(
                ts_ns=vals[0], mcode_bytes=vals[1], prev_traces=vals[2],
                total_slabs=vals[3], slabs_exitstub=vals[4], slabs_pic_stub=vals[5],
                reason=vals[6],
            ))

        # 10h. Frame Extended Info
        frx_struct = struct.Struct("<QQQ")
        for i in range(num_frame_ext):
            ab, ra, rw = frx_struct.unpack_from(raw, off); off += frx_struct.size
            if i < len(frames):
                frames[i].alloc_bytes = ab
                frames[i].rec_abort_ns = ra
                frames[i].rec_work_ns = rw

    if off != len(raw):
        raise ValueError(f"{path}: trailing bytes after parse (read {off}, total {len(raw)})")

    return ProfileData(
        path=str(path),
        version=version,
        flags=flags,
        start_realtime_ns=start_realtime_ns,
        duration_wall_ns=duration_wall_ns,
        duration_cpu_ns=duration_cpu_ns,
        exe_base=exe_base,
        pid=pid,
        sample_interval_us=sample_interval_us,
        sample_mode=chr(sample_mode_b) if 32 <= sample_mode_b < 127 else "z",
        is_windows=bool(is_win_b),
        jit_enabled=bool(jit_on_b),
        proc_name=proc_name,
        label=label,
        summary=summary,
        strings=strings,
        threads=threads,
        frames=frames,
        traces=traces,
        aborts=aborts,
        texits=texits,
        samples=samples,
        async_zones=async_zones,
        rec_spans=rec_spans,
        alloc_samples=alloc_samples,
        evict_diags=evict_diags,
        flush_diags=flush_diags,
        alloc_interval_bytes=alloc_interval_bytes,
    )


# ---- Analytics Engine -----------------------------------------------------

def merge_zone_stats(prof: ProfileData) -> list[dict[str, Any]]:
    merged: dict[tuple[str, int], dict[str, Any]] = {}
    for th in prof.threads:
        for zs in th.zstats:
            name = prof.s(zs.name_id)
            if not name:
                continue
            key = (name, zs.cat)
            m = merged.get(key)
            if m is None:
                m = {
                    "name": name,
                    "cat": CAT_NAMES.get(zs.cat, "other"),
                    "calls": 0,
                    "total_wall_ns": 0,
                    "self_wall_ns": 0,
                    "total_cpu_ns": 0,
                    "self_cpu_ns": 0,
                    "max_wall_ns": 0,
                    "min_wall_ns": zs.min_wall_ns,
                    "threads": set(),
                }
                merged[key] = m
            m["calls"] += zs.count
            m["total_wall_ns"] += zs.total_wall_ns
            m["self_wall_ns"] += zs.self_wall_ns
            m["total_cpu_ns"] += zs.total_cpu_ns
            m["self_cpu_ns"] += zs.self_cpu_ns
            if zs.max_wall_ns > m["max_wall_ns"]:
                m["max_wall_ns"] = zs.max_wall_ns
            if zs.min_wall_ns < m["min_wall_ns"]:
                m["min_wall_ns"] = zs.min_wall_ns
            m["threads"].add("Main" if th.is_main else th.name)
    out = []
    for m in merged.values():
        m["threads"] = sorted(m["threads"])
        out.append(m)
    return out


_RE_JIT_PREFIX = re.compile(r"^\[JIT #\d+\]\s*")
_RE_FUNC_SUFFIX = re.compile(r"\s+\([^)]*\)$")
_RE_LINE_SUFFIX = re.compile(r":\d+$")
_RE_MOD_WORKSHOP = re.compile(r"(?:^|/)mods/(workshop-[^/]+)(?:/|$)")
_RE_MOD_LOCAL = re.compile(r"(?:^|/)mods/([^/]+)(?:/|$)")
_RE_SCRIPTS_COMP = re.compile(r"(?:^|/)scripts/components/(.+?)(?:\.lua)?$")
_RE_SCRIPTS_PREFAB = re.compile(r"(?:^|/)scripts/prefabs/(.+?)(?:\.lua)?$")
_RE_SCRIPTS_WIDGET = re.compile(r"(?:^|/)scripts/widgets/(.+?)(?:\.lua)?$")
_RE_SCRIPTS_SCREEN = re.compile(r"(?:^|/)scripts/screens/(.+?)(?:\.lua)?$")
_RE_SCRIPTS_SG = re.compile(r"(?:^|/)scripts/stategraphs/(.+?)(?:\.lua)?$")
_RE_SCRIPTS_BRAIN = re.compile(r"(?:^|/)scripts/brains/(.+?)(?:\.lua)?$")
_RE_SCRIPTS_BEHAV = re.compile(r"(?:^|/)scripts/behaviours/(.+?)(?:\.lua)?$")
_RE_SCRIPTS_SUBDIR = re.compile(r"(?:^|/)scripts/([^/]+)/")
_RE_SCRIPTS_CORE = re.compile(r"(?:^|/)scripts/([^/]+)$")


def classify_lua_bucket(frame_name: str) -> tuple[str, str]:
    """Classify a sampled Lua/C/JIT frame into a DST (bucket, type) pair."""
    s = frame_name.replace("\\", "/").strip()
    if s.startswith("[JIT #"):
        s = _RE_JIT_PREFIX.sub("", s, count=1).strip()
        if not s:
            return ("[JIT (unknown)]", "jit")
    if s.startswith("[C]"):
        return ("[C / Engine]", "c")
    if s.startswith("[builtin"):
        return ("[Lua Builtin]", "builtin")
    if s.startswith("[str "):
        return ("[Dynamic Chunk]", "dynamic")
    if not s or s == "<unknown>":
        return ("<unknown>", "other")

    src = _RE_FUNC_SUFFIX.sub("", s)
    src = _RE_LINE_SUFFIX.sub("", src)
    m = _RE_MOD_WORKSHOP.search(src)
    if m:
        return (f"mod:{m.group(1)}", "mod")
    m = _RE_MOD_LOCAL.search(src)
    if m:
        return (f"mod:{m.group(1)}", "mod")
    m = _RE_SCRIPTS_COMP.search(src)
    if m:
        return (f"component:{m.group(1)}", "component")
    m = _RE_SCRIPTS_PREFAB.search(src)
    if m:
        return (f"prefab:{m.group(1)}", "prefab")
    m = _RE_SCRIPTS_WIDGET.search(src)
    if m:
        return (f"widget:{m.group(1)}", "widget")
    m = _RE_SCRIPTS_SCREEN.search(src)
    if m:
        return (f"screen:{m.group(1)}", "screen")
    m = _RE_SCRIPTS_SG.search(src)
    if m:
        return (f"stategraph:{m.group(1)}", "stategraph")
    m = _RE_SCRIPTS_BRAIN.search(src)
    if m:
        return (f"brain:{m.group(1)}", "brain")
    m = _RE_SCRIPTS_BEHAV.search(src)
    if m:
        return (f"behaviour:{m.group(1)}", "behaviour")
    m = _RE_SCRIPTS_SUBDIR.search(src)
    if m:
        return (f"scripts/{m.group(1)}", "core")
    m = _RE_SCRIPTS_CORE.search(src)
    if m:
        return (f"core:{m.group(1)}", "core")
    base = src.rsplit("/", 1)[-1] or src
    return (f"script:{base}", "script")


def analyze_samples(prof: ProfileData) -> dict[str, Any]:
    self_w: dict[str, int] = collections.Counter()
    tot_w: dict[str, int] = collections.Counter()
    vm_by_func: dict[str, dict[str, int]] = collections.defaultdict(lambda: collections.Counter())
    stacks: dict[tuple[str, ...], int] = collections.Counter()
    by_phase: dict[str, dict[str, int]] = collections.defaultdict(lambda: collections.Counter())
    mod_self_w: dict[str, int] = collections.Counter()
    mod_tot_w: dict[str, int] = collections.Counter()
    mod_type: dict[str, str] = {}
    mod_self_fn: dict[str, dict[str, int]] = collections.defaultdict(lambda: collections.Counter())
    mod_incl_fn: dict[str, dict[str, int]] = collections.defaultdict(lambda: collections.Counter())
    bucket_cache: dict[str, tuple[str, str]] = {}
    total_w = 0

    def get_bucket(nm: str) -> tuple[str, str]:
        res = bucket_cache.get(nm)
        if res is None:
            res = classify_lua_bucket(nm)
            bucket_cache[nm] = res
        return res

    for sp in prof.samples:
        w = sp.weight
        total_w += w
        if not sp.frames:
            continue
        names = [prof.s(fid) or "<unknown>" for fid in sp.frames]
        leaf = names[-1]
        self_w[leaf] += w
        vm_by_func[leaf][sp.vmstate] += w
        leaf_b, leaf_t = get_bucket(leaf)
        mod_self_w[leaf_b] += w
        mod_type[leaf_b] = leaf_t
        mod_self_fn[leaf_b][leaf] += w

        seen_fn = set()
        for nm in names:
            if nm not in seen_fn:
                seen_fn.add(nm)
                tot_w[nm] += w
        # Iterate leaf -> root so mod_incl_fn attributes each bucket to its innermost (hottest) frame
        seen_mod = set()
        for nm in reversed(names):
            b, bt = get_bucket(nm)
            mod_type[b] = bt
            if b not in seen_mod:
                seen_mod.add(b)
                mod_tot_w[b] += w
                mod_incl_fn[b][nm] += w
        stacks[tuple(names)] += w
        phase = prof.s(sp.cpp_zone_id) if sp.cpp_zone_id else "(top)"
        by_phase[phase][leaf] += w

    hot_funcs = []
    for nm, sw in self_w.items():
        hot_funcs.append({
            "name": nm,
            "self_w": sw,
            "total_w": tot_w[nm],
            "self_pct": (sw * 100.0 / total_w) if total_w else 0.0,
            "total_pct": (tot_w[nm] * 100.0 / total_w) if total_w else 0.0,
            "vm": dict(vm_by_func[nm]),
        })
    hot_funcs.sort(key=lambda x: (-x["self_w"], -x["total_w"]))

    hot_stacks = [
        {"stack": list(st), "weight": w, "pct": (w * 100.0 / total_w) if total_w else 0.0}
        for st, w in stacks.most_common(25)
    ]

    phase_summary = {}
    for phase, ctr in by_phase.items():
        ptot = sum(ctr.values())
        phase_summary[phase] = {
            "total_w": ptot,
            "pct_of_samples": (ptot * 100.0 / total_w) if total_w else 0.0,
            "top": [{"name": k, "w": v, "pct": v * 100.0 / ptot} for k, v in ctr.most_common(5)],
        }

    by_module = []
    for b, tw in mod_tot_w.items():
        sw = mod_self_w.get(b, 0)
        fn_ctr = mod_self_fn[b] if mod_self_fn[b] else mod_incl_fn[b]
        top_fn = fn_ctr.most_common(1)[0][0] if fn_ctr else ""
        by_module.append({
            "bucket": b,
            "type": mod_type.get(b, "other"),
            "self_w": sw,
            "total_w": tw,
            "self_pct": (sw * 100.0 / total_w) if total_w else 0.0,
            "total_pct": (tw * 100.0 / total_w) if total_w else 0.0,
            "top_func": top_fn,
        })
    by_module.sort(key=lambda x: (-x["self_w"], -x["total_w"], x["bucket"]))

    return {
        "total_weight": total_w,
        "hot_funcs": hot_funcs,
        "hot_stacks": hot_stacks,
        "by_phase": phase_summary,
        "by_module": by_module,
        "collapsed_stacks": stacks,
    }


def analyze_allocs(prof: ProfileData) -> dict[str, Any]:
    sm = prof.summary
    total_b = sm.get("alloc_total_bytes", 0)
    total_s = sm.get("alloc_total_samples", 0)
    by_type_b = sm.get("alloc_bytes_by_type") or []
    by_type_c = sm.get("alloc_count_by_type") or []

    site_b: dict[str, int] = collections.Counter()
    site_c: dict[str, int] = collections.Counter()
    site_type: dict[str, dict[int, int]] = collections.defaultdict(lambda: collections.Counter())
    mod_b: dict[str, int] = collections.Counter()
    mod_type: dict[str, str] = {}
    mod_top_site: dict[str, dict[str, int]] = collections.defaultdict(lambda: collections.Counter())
    stacks: dict[tuple[str, ...], int] = collections.Counter()
    bucket_cache: dict[str, tuple[str, str]] = {}

    def get_bucket(nm: str) -> tuple[str, str]:
        res = bucket_cache.get(nm)
        if res is None:
            res = classify_lua_bucket(nm)
            bucket_cache[nm] = res
        return res

    sample_bytes_sum = 0
    for asmp in prof.alloc_samples:
        b = asmp.bytes
        sample_bytes_sum += b
        if not asmp.frames:
            continue
        names = [prof.s(fid) or "<unknown>" for fid in asmp.frames]
        leaf = names[-1]
        site_b[leaf] += b
        site_c[leaf] += 1
        site_type[leaf][asmp.obj_type] += b
        lb, lt = get_bucket(leaf)
        mod_b[lb] += b
        mod_type[lb] = lt
        mod_top_site[lb][leaf] += b
        stacks[tuple(names)] += b

    denom = total_b if total_b > 0 else (sample_bytes_sum if sample_bytes_sum > 0 else 1)

    types = []
    for idx, tname in enumerate(ALLOC_TYPE_NAMES):
        tb = by_type_b[idx] if idx < len(by_type_b) else 0
        tc = by_type_c[idx] if idx < len(by_type_c) else 0
        if tb > 0 or tc > 0:
            types.append({
                "type": tname,
                "bytes": tb,
                "kb": tb / 1024.0,
                "pct": (tb * 100.0 / denom) if denom else 0.0,
                "samples": tc,
            })
    types.sort(key=lambda x: -x["bytes"])

    hot_sites = []
    for nm, b in site_b.most_common():
        dom_t = site_type[nm].most_common(1)[0][0] if site_type[nm] else 0
        tname = ALLOC_TYPE_NAMES[dom_t] if 0 <= dom_t < len(ALLOC_TYPE_NAMES) else "other"
        hot_sites.append({
            "name": nm,
            "bytes": b,
            "kb": b / 1024.0,
            "pct": (b * 100.0 / denom) if denom else 0.0,
            "samples": site_c[nm],
            "dom_type": tname,
        })

    by_module = []
    for bk, b in mod_b.most_common():
        tsite = mod_top_site[bk].most_common(1)[0][0] if mod_top_site[bk] else ""
        by_module.append({
            "bucket": bk,
            "type": mod_type.get(bk, "other"),
            "bytes": b,
            "kb": b / 1024.0,
            "pct": (b * 100.0 / denom) if denom else 0.0,
            "top_site": tsite,
        })

    hot_stacks = [
        {"stack": list(st), "bytes": b, "kb": b / 1024.0, "pct": (b * 100.0 / denom) if denom else 0.0}
        for st, b in stacks.most_common(20)
    ]

    return {
        "interval_bytes": prof.alloc_interval_bytes,
        "total_bytes": total_b or sample_bytes_sum,
        "total_samples": total_s or len(prof.alloc_samples),
        "stored_samples": len(prof.alloc_samples),
        "dropped_samples": sm.get("alloc_dropped_samples", 0),
        "by_type": types,
        "hot_sites": hot_sites,
        "by_module": by_module,
        "hot_stacks": hot_stacks,
        "collapsed_stacks": stacks,
    }


def _correlate_samples_window(
    prof: ProfileData,
    sample_ts: list[int],
    t_start: int,
    t_end: int,
    limit: int = 5,
) -> dict[str, Any]:
    if not sample_ts or t_end < t_start:
        return {"weight": 0, "count": 0, "top_lua": [], "top_paths": []}
    lo = bisect.bisect_left(sample_ts, t_start)
    hi = bisect.bisect_right(sample_ts, t_end)
    if lo >= hi:
        return {"weight": 0, "count": 0, "top_lua": [], "top_paths": []}

    leaf_w: dict[str, int] = collections.Counter()
    leaf_vm: dict[str, dict[str, int]] = collections.defaultdict(lambda: collections.Counter())
    path_w: dict[str, int] = collections.Counter()
    tot_w = 0
    for sp in prof.samples[lo:hi]:
        w = sp.weight
        tot_w += w
        if not sp.frames:
            continue
        names = [prof.s(fid) or "<unknown>" for fid in sp.frames]
        leaf = names[-1]
        leaf_w[leaf] += w
        leaf_vm[leaf][sp.vmstate] += w
        path_w[" <- ".join(reversed(names[-3:]))] += w

    top_lua = []
    for nm, w in leaf_w.most_common(limit):
        dom_vm = leaf_vm[nm].most_common(1)[0][0] if leaf_vm[nm] else "?"
        top_lua.append({
            "name": nm,
            "w": w,
            "pct": (w * 100.0 / tot_w) if tot_w else 0.0,
            "vm": dom_vm,
        })
    top_paths = [
        {"path": p, "w": w, "pct": (w * 100.0 / tot_w) if tot_w else 0.0}
        for p, w in path_w.most_common(3)
    ]
    return {"weight": tot_w, "count": hi - lo, "top_lua": top_lua, "top_paths": top_paths}


def _correlate_events_into_windows(
    prof: ProfileData,
    windows: list[tuple[int, int, int]],
    all_threads: bool = False,
    skip_exact_container: bool = False,
) -> dict[int, dict[Any, list[int]]]:
    """Correlate zone events across disjoint time windows in O(E log K)."""
    results: dict[int, dict[Any, list[int]]] = {wid: {} for wid, _, _ in windows}
    if not windows:
        return results
    sorted_wins = sorted(windows, key=lambda x: x[1])
    win_starts = [w[1] for w in sorted_wins]

    target_threads = prof.threads if all_threads else [th for th in prof.threads if th.is_main]
    for th in target_threads:
        tlabel = "Main" if th.is_main else th.name
        for ev in th.events:
            if ev.kind != 1 or ev.dur_ns <= 0:
                continue
            ev_s = ev.ts_ns
            ev_e = ev_s + ev.dur_ns
            idx = bisect.bisect_right(win_starts, ev_e) - 1
            while idx >= 0:
                wid, ws, we = sorted_wins[idx]
                if we < ev_s:
                    break
                if not (skip_exact_container and ev.depth == 0 and ev_s == ws and ev.dur_ns == (we - ws)):
                    ov_s = ev_s if ev_s > ws else ws
                    ov_e = ev_e if ev_e < we else we
                    if ov_e > ov_s:
                        nm = prof.s(ev.name_id)
                        if nm:
                            ov_w = ov_e - ov_s
                            ov_c = int(ev.cpu_ns * ov_w / ev.dur_ns) if ev.dur_ns > 0 else ev.cpu_ns
                            key = (tlabel, nm) if all_threads else nm
                            bucket = results[wid]
                            rec = bucket.get(key)
                            if rec is None:
                                bucket[key] = [ov_w, ov_c, 1]
                            else:
                                rec[0] += ov_w
                                rec[1] += ov_c
                                rec[2] += 1
                idx -= 1
    return results


def analyze_frames(prof: ProfileData, top_spikes: int = 8) -> dict[str, Any]:
    if not prof.frames:
        return {"count": 0, "spikes": [], "cadence": {}, "gap_stalls": [], "frame_dts_ms": [], "frame_gaps_ms": []}

    walls = sorted(f.wall_ns for f in prof.frames)
    n = len(walls)
    avg_w = sum(walls) / n
    avg_c = sum(f.cpu_ns for f in prof.frames) / n
    avg_l = sum(f.lua_wall_ns for f in prof.frames) / n
    avg_g = sum(f.gc_wall_ns for f in prof.frames) / n
    avg_j = sum(f.jit_wall_ns for f in prof.frames) / n
    over33 = sum(1 for w in walls if w >= 33_333_333)
    over50 = sum(1 for w in walls if w >= 50_000_000)
    over100 = sum(1 for w in walls if w >= 100_000_000)

    # Frame-to-frame cadence (dt) and inter-frame gaps (gap = dt - next_wall)
    frame_dts_ns: list[int] = [prof.frames[0].wall_ns]
    frame_gaps_ns: list[int] = [0]
    gap_records: list[tuple[int, int, int, int, int]] = []  # (idx, gap_start, gap_end, dt_ns, gap_ns)
    for i in range(1, n):
        prev_end = prof.frames[i - 1].ts_ns
        cur_end = prof.frames[i].ts_ns
        cur_wall = prof.frames[i].wall_ns
        dt_ns = (cur_end - prev_end) if cur_end >= prev_end else cur_wall
        cur_start = max(0, cur_end - cur_wall)
        gap_end = cur_start if cur_start >= prev_end else prev_end
        gap_ns = gap_end - prev_end
        frame_dts_ns.append(dt_ns)
        frame_gaps_ns.append(gap_ns)
        gap_records.append((i, prev_end, gap_end, dt_ns, gap_ns))

    cadence: dict[str, Any] = {}
    if gap_records:
        dts_sorted = sorted(r[3] for r in gap_records)
        gaps_sorted = sorted(r[4] for r in gap_records)
        m = len(dts_sorted)
        dt_avg = sum(dts_sorted) / m
        gap_avg = sum(gaps_sorted) / m
        cadence = {
            "intervals": m,
            "fps_avg": (1e9 / dt_avg) if dt_avg > 0 else 0.0,
            "dt_avg_ms": dt_avg / 1e6,
            "dt_p50_ms": dts_sorted[m // 2] / 1e6,
            "dt_p90_ms": dts_sorted[(m * 90) // 100] / 1e6,
            "dt_p95_ms": dts_sorted[(m * 95) // 100] / 1e6,
            "dt_p99_ms": dts_sorted[(m * 99) // 100] / 1e6,
            "dt_max_ms": dts_sorted[-1] / 1e6,
            "dt_over_30ms": sum(1 for d in dts_sorted if d >= 30_000_000),
            "dt_over_33ms": sum(1 for d in dts_sorted if d >= 33_333_333),
            "dt_over_50ms": sum(1 for d in dts_sorted if d >= 50_000_000),
            "dt_over_100ms": sum(1 for d in dts_sorted if d >= 100_000_000),
            "gap_avg_ms": gap_avg / 1e6,
            "gap_p95_ms": gaps_sorted[(m * 95) // 100] / 1e6,
            "gap_max_ms": gaps_sorted[-1] / 1e6,
            "gap_over_30ms": sum(1 for g in gaps_sorted if g >= 30_000_000),
            "gap_over_33ms": sum(1 for g in gaps_sorted if g >= 33_333_333),
            "gap_over_50ms": sum(1 for g in gaps_sorted if g >= 50_000_000),
            "gap_over_100ms": sum(1 for g in gaps_sorted if g >= 100_000_000),
        }

    sample_ts = [sp.ts_ns for sp in prof.samples]

    # Correlate top spike frames with main-thread nested zones AND Lua samples
    ranked = sorted(enumerate(prof.frames), key=lambda kv: -kv[1].wall_ns)[:top_spikes]
    spike_windows = []
    for idx, fr in ranked:
        t_end = fr.ts_ns
        t_start = max(0, t_end - fr.wall_ns)
        spike_windows.append((idx, t_start, t_end))
    spike_zone_map = _correlate_events_into_windows(
        prof, spike_windows, all_threads=False, skip_exact_container=True
    )

    spikes = []
    for idx, fr in ranked:
        t_end = fr.ts_ns
        t_start = max(0, t_end - fr.wall_ns)
        zone_totals = spike_zone_map.get(idx, {})
        top_inside = sorted(
            ({"name": k, "wall_ms": v[0] / 1e6, "cpu_ms": v[1] / 1e6, "calls": v[2]}
             for k, v in zone_totals.items()),
            key=lambda x: -x["wall_ms"],
        )[:6]
        samp_corr = _correlate_samples_window(prof, sample_ts, t_start, t_end, limit=5)
        wall_ms = fr.wall_ns / 1e6
        if prof.coarse_cpu:
            if wall_ms >= 50.0:
                sp_cpu_ms: float | None = min(fr.cpu_ns / 1e6, wall_ms)
                sp_wait_ms: float | None = max(0.0, wall_ms - sp_cpu_ms)
            else:
                sp_cpu_ms = None
                sp_wait_ms = None
        else:
            sp_cpu_ms = fr.cpu_ns / 1e6
            sp_wait_ms = max(0.0, (fr.wall_ns - fr.cpu_ns) / 1e6)
        spikes.append({
            "frame_idx": idx + 1,
            "t_ms": fr.ts_ns / 1e6,
            "wall_ms": wall_ms,
            "dt_ms": frame_dts_ns[idx] / 1e6,
            "gap_ms": frame_gaps_ns[idx] / 1e6,
            "cpu_ms": sp_cpu_ms,
            "wait_ms": sp_wait_ms,
            "lua_ms": fr.lua_wall_ns / 1e6,
            "gc_ms": fr.gc_wall_ns / 1e6,
            "jit_ms": fr.jit_wall_ns / 1e6,
            "heap_kb": fr.heap_bytes / 1024.0,
            "compiles": fr.compiles,
            "aborts": fr.aborts,
            "flushes": fr.flushes,
            "evictions": fr.evictions,
            "texits": fr.texits,
            "inside_zones": top_inside,
            "top_lua": samp_corr["top_lua"],
            "top_paths": samp_corr["top_paths"],
            "sample_weight": samp_corr["weight"],
        })

    # Correlate worst inter-frame gap stalls (>33.3ms) across ALL threads & Lua samples
    big_gaps = sorted(
        (r for r in gap_records if r[4] >= 33_333_333),
        key=lambda r: -r[4],
    )[:top_spikes]
    gap_windows = [(r[0], r[1], r[2]) for r in big_gaps]
    gap_zone_map = _correlate_events_into_windows(
        prof, gap_windows, all_threads=True, skip_exact_container=False
    )
    gap_stalls = []
    for idx, g_start, g_end, dt_ns, gap_ns in big_gaps:
        zmap = gap_zone_map.get(idx, {})
        top_gz = sorted(
            ({"thread": k[0], "name": k[1], "wall_ms": v[0] / 1e6, "calls": v[2]}
             for k, v in zmap.items()),
            key=lambda x: -x["wall_ms"],
        )[:6]
        samp_corr = _correlate_samples_window(prof, sample_ts, g_start, g_end, limit=4)
        gap_stalls.append({
            "after_frame": idx,
            "before_frame": idx + 1,
            "t_start_ms": g_start / 1e6,
            "t_end_ms": g_end / 1e6,
            "dt_ms": dt_ns / 1e6,
            "gap_ms": gap_ns / 1e6,
            "next_wall_ms": prof.frames[idx].wall_ns / 1e6,
            "zones": top_gz,
            "top_lua": samp_corr["top_lua"],
            "sample_weight": samp_corr["weight"],
        })

    return {
        "count": n,
        "avg_ms": avg_w / 1e6,
        "avg_cpu_ms": avg_c / 1e6,
        "avg_lua_ms": avg_l / 1e6,
        "avg_gc_ms": avg_g / 1e6,
        "avg_jit_ms": avg_j / 1e6,
        "p50_ms": walls[n // 2] / 1e6,
        "p90_ms": walls[(n * 90) // 100] / 1e6,
        "p95_ms": walls[(n * 95) // 100] / 1e6,
        "p99_ms": walls[(n * 99) // 100] / 1e6,
        "max_ms": walls[-1] / 1e6,
        "over_30ms": sum(1 for w in walls if w >= 30_000_000),
        "over_33ms": over33,
        "over_50ms": over50,
        "over_100ms": over100,
        "cadence": cadence,
        "spikes": spikes,
        "gap_stalls": gap_stalls,
        "frame_dts_ms": [round(d / 1e6, 3) for d in frame_dts_ns],
        "frame_gaps_ms": [round(g / 1e6, 3) for g in frame_gaps_ns],
    }


# ---- CLI Report Formatter -------------------------------------------------

def format_report(prof: ProfileData, top_n: int = 20, sort_by: str = "self", top_spikes: int = 8) -> str:
    lines: list[str] = []
    dur_ms = prof.duration_wall_ns / 1e6
    cpu_ms = prof.duration_cpu_ns / 1e6
    cpu_pct = (cpu_ms * 100.0 / dur_ms) if dur_ms > 0 else 0.0
    wait_ms = max(0.0, dur_ms - cpu_ms)
    tot_ev = sum(len(th.events) for th in prof.threads)
    tot_drop = sum(th.dropped_events for th in prof.threads)
    sm = prof.summary

    lines.append("=" * 88)
    lines.append(f"  STARVEJIT ADVANCED PROFILER REPORT — {prof.display_name}")
    lines.append("=" * 88)
    lines.append(
        f"  File: {prof.path} | OS: {'Win64/Proton' if prof.is_windows else 'Linux x64'} | "
        f"PID: {prof.pid} | JIT: {'ON' if prof.jit_enabled else 'OFF'}"
    )
    cpu_note = " [coarse 10ms OS clock]" if prof.coarse_cpu else ""
    lines.append(
        f"  Wall: {dur_ms:,.1f} ms | Main CPU: {cpu_ms:,.1f} ms ({cpu_pct:.1f}%) | "
        f"Wait/Blocked: {wait_ms:,.1f} ms ({max(0.0, 100.0 - cpu_pct):.1f}%){cpu_note}"
    )
    alloc_info = ""
    if prof.version >= 2 and (prof.alloc_interval_bytes > 0 or sm.get("alloc_total_bytes", 0) > 0):
        alloc_info = (
            f" | Alloc: {sm.get('alloc_total_bytes', 0)/1024.0:,.1f}KB "
            f"({len(prof.alloc_samples):,}@{prof.alloc_interval_bytes//1024}KB)"
        )
    lines.append(
        f"  Threads: {len(prof.threads)} | Events: {tot_ev:,} (dropped: {tot_drop:,}) | "
        f"Frames: {len(prof.frames):,} | Samples: {len(prof.samples):,} "
        f"(interval={prof.sample_interval_us}us, mode='{prof.sample_mode}'){alloc_info}"
    )

    # 1. Frames, Cadence & Spike Inspector
    fr = analyze_frames(prof, top_spikes=top_spikes)
    if fr["count"] > 0:
        lines.append("")
        lines.append("-- 1. Frame Pacing (MSPT), Cadence & Spike Inspector " + "-" * 35)
        if prof.coarse_cpu:
            avg_cpu_txt = f"~{min(fr['avg_cpu_ms'], fr['avg_ms']):.2f}ms" if fr["count"] >= 20 else "n/a"
        else:
            avg_cpu_txt = f"{fr['avg_cpu_ms']:.2f}ms"
        lines.append(
            f"  Update MSPT: {fr['count']} frames | Avg: {fr['avg_ms']:.2f}ms (CPU {avg_cpu_txt}, "
            f"Lua {fr['avg_lua_ms']:.2f}ms, GC {fr['avg_gc_ms']:.2f}ms, JIT {fr['avg_jit_ms']:.2f}ms)"
        )
        lines.append(
            f"  Update P50: {fr['p50_ms']:.2f}ms | P90: {fr['p90_ms']:.2f}ms | P95: {fr['p95_ms']:.2f}ms | "
            f"P99: {fr['p99_ms']:.2f}ms | Max: {fr['max_ms']:.2f}ms | "
            f">=30ms: {fr['over_30ms']} | >=33.333ms: {fr['over_33ms']} | >=50ms: {fr['over_50ms']} | >=100ms: {fr['over_100ms']}"
        )
        cad = fr.get("cadence") or {}
        if cad.get("intervals", 0) > 0:
            lines.append(
                f"  Cadence (dt): {cad['fps_avg']:.1f} FPS avg | dt Avg: {cad['dt_avg_ms']:.2f}ms | "
                f"P50: {cad['dt_p50_ms']:.2f}ms | P95: {cad['dt_p95_ms']:.2f}ms | "
                f"P99: {cad['dt_p99_ms']:.2f}ms | Max: {cad['dt_max_ms']:.2f}ms | "
                f">=30ms: {cad['dt_over_30ms']} | >=33.333ms: {cad['dt_over_33ms']} | >=50ms: {cad['dt_over_50ms']} | >=100ms: {cad['dt_over_100ms']}"
            )
            lines.append(
                f"  Inter-Frame Gap (outside Update): Avg: {cad['gap_avg_ms']:.2f}ms | "
                f"P95: {cad['gap_p95_ms']:.2f}ms | Max: {cad['gap_max_ms']:.2f}ms | "
                f">=30ms: {cad['gap_over_30ms']} | >=33.333ms: {cad['gap_over_33ms']} | >=50ms: {cad['gap_over_50ms']} | >=100ms: {cad['gap_over_100ms']}"
            )
        lines.append("  Worst Spike Frames (Update duration):")
        for sp in fr["spikes"]:
            flags = []
            if prof.coarse_cpu:
                if sp["cpu_ms"] is not None:
                    eff_cpu = sp["cpu_ms"]
                    eff_wait = sp["wait_ms"] or 0.0
                    cpu_s = f"~{eff_cpu:5.1f}ms"
                    if eff_wait >= 30.0 and eff_wait > sp["wall_ms"] * 0.4:
                        flags.append(f"WAIT~{eff_wait:.1f}ms")
                else:
                    cpu_s = "    n/a"
            else:
                cpu_s = f"{sp['cpu_ms']:6.2f}ms"
                if (sp["wait_ms"] or 0.0) >= 5.0 and (sp["wait_ms"] or 0.0) > sp["wall_ms"] * 0.3:
                    flags.append(f"WAIT={sp['wait_ms']:.1f}ms")
            if sp["flushes"]:
                flags.append(f"FLUSH={sp['flushes']}")
            if sp["evictions"]:
                flags.append(f"EVICT={sp['evictions']}")
            if sp["compiles"]:
                flags.append(f"cmp={sp['compiles']}")
            if sp["aborts"]:
                flags.append(f"abt={sp['aborts']}")
            flag_s = (" [" + " ".join(flags) + "]") if flags else ""
            lines.append(
                f"    #{sp['frame_idx']:<4d} @ t={sp['t_ms']:7.1f}ms: wall={sp['wall_ms']:7.2f}ms "
                f"cpu={cpu_s} lua={sp['lua_ms']:6.2f}ms gc={sp['gc_ms']:5.2f}ms "
                f"jit={sp['jit_ms']:5.2f}ms heap={sp['heap_kb']:,.0f}KB{flag_s}"
            )
            if sp["inside_zones"]:
                parts = [f"{z['name']}={z['wall_ms']:.1f}ms" for z in sp["inside_zones"][:5]]
                lines.append(f"          inside: {', '.join(parts)}")
            if sp.get("top_lua"):
                lparts = [f"{lf['name']} ({lf['pct']:.0f}%)" for lf in sp["top_lua"][:3]]
                lines.append(f"          lua   : {', '.join(lparts)} [{sp['sample_weight']} samples]")
        if fr.get("gap_stalls"):
            lines.append("  Worst Inter-Frame Gap Stalls (>33.3ms outside Update):")
            for gs in fr["gap_stalls"]:
                lines.append(
                    f"    #{gs['after_frame']}->#{gs['before_frame']} "
                    f"@ t={gs['t_start_ms']:7.1f}..{gs['t_end_ms']:7.1f}ms: "
                    f"gap={gs['gap_ms']:7.2f}ms (dt={gs['dt_ms']:7.2f}ms, next_upd={gs['next_wall_ms']:.2f}ms)"
                )
                if gs["zones"]:
                    zparts = [
                        f"[{z['thread']}]{z['name']}={z['wall_ms']:.1f}ms"
                        for z in gs["zones"][:5]
                    ]
                    lines.append(f"          zones : {', '.join(zparts)}")
                else:
                    lines.append("          zones : (no instrumented zones — OS sleep / SwapBuffers / GPU / driver stall)")
                if gs.get("top_lua"):
                    lparts = [f"{lf['name']} ({lf['pct']:.0f}%)" for lf in gs["top_lua"][:3]]
                    lines.append(f"          lua   : {', '.join(lparts)} [{gs['sample_weight']} samples]")

    # 2. Async Wall-Clock VM State & Stall Zones
    vm_ticks = sm["async_vm_ticks"]
    tot_ticks = sum(vm_ticks)
    if tot_ticks > 0:
        lines.append("")
        lines.append("-- 2. VM State & Engine Wall-Clock Attribution (Async Timer) " + "-" * 27)
        bar_parts = []
        for idx, bname in enumerate(VM_BUCKETS):
            pct = vm_ticks[idx] * 100.0 / tot_ticks
            if vm_ticks[idx] > 0:
                bar_parts.append(f"{bname}: {pct:.1f}% ({vm_ticks[idx]})")
        lines.append("  " + " | ".join(bar_parts))
        if prof.async_zones:
            az_by_name: dict[str, list[int]] = collections.defaultdict(lambda: [0] * 7)
            for az in prof.async_zones:
                nm = prof.s(az.zone_str_id) or "(no active zone)"
                az_by_name[nm][az.vm_bucket] += az.ticks
                az_by_name[nm][6] += az.ticks
            top_az = sorted(az_by_name.items(), key=lambda kv: -kv[1][6])[:10]
            lines.append("  Top Active Zones at Async Timer Ticks (catches blocking C++ stalls!):")
            for nm, arr in top_az:
                pct = arr[6] * 100.0 / tot_ticks
                dom = max(range(6), key=lambda i: arr[i])
                lines.append(f"    {pct:5.1f}% ({arr[6]:5d} ticks)  {nm:<40s}  [{VM_BUCKETS[dom]}]")

    # 3. Zones Table
    zones = merge_zone_stats(prof)
    if zones:
        eff_sort = "self" if (prof.coarse_cpu and sort_by == "cpu") else sort_by
        sort_key = {
            "self": lambda z: -z["self_wall_ns"],
            "total": lambda z: -z["total_wall_ns"],
            "cpu": lambda z: -z["total_cpu_ns"],
            "max": lambda z: -z["max_wall_ns"],
            "calls": lambda z: -z["calls"],
        }.get(eff_sort, lambda z: -z["self_wall_ns"])
        zones.sort(key=sort_key)
        lines.append("")
        sort_note = f"{eff_sort} (cpu unavailable on coarse clock)" if (prof.coarse_cpu and sort_by == "cpu") else eff_sort
        lines.append(f"-- 3. Native C++ & Lua Zones (top {min(top_n, len(zones))}, sorted by {sort_note}) " + "-" * 32)
        lines.append(
            f"  {'Zone':<34s} {'Cat':<7s} {'Calls':>7s} {'Self ms':>8s} {'Self%':>6s} "
            f"{'Tot ms':>8s} {'CPU ms':>8s} {'CPU/W':>6s} {'Max ms':>7s}"
        )
        for z in zones[:top_n]:
            tw = z["total_wall_ns"] / 1e6
            sw = z["self_wall_ns"] / 1e6
            tc = z["total_cpu_ns"] / 1e6
            mx = z["max_wall_ns"] / 1e6
            spct = (sw * 100.0 / dur_ms) if dur_ms > 0 else 0.0
            if prof.coarse_cpu:
                cpu_s = f"{'n/a':>8s}"
                ratio_s = f"{'n/a':>6s} "
            else:
                cpu_s = f"{tc:8.2f}"
                ratio = (tc * 100.0 / tw) if tw > 0.001 else 100.0
                ratio_s = f"{ratio:5.0f}%" + ("*" if ratio < 70.0 and tw >= 2.0 else " ")
            thr_tag = ""
            if z["threads"] and z["threads"] != ["Main"]:
                thr_tag = " [" + ",".join(z["threads"][:2]) + "]"
            full_nm = z["name"] + thr_tag
            nm = full_nm if len(full_nm) <= 34 else full_nm[:31] + "..."
            lines.append(
                f"  {nm:<34s} {z['cat']:<7s} {z['calls']:7d} {sw:8.2f} {spct:5.1f}% "
                f"{tw:8.2f} {cpu_s} {ratio_s} {mx:7.2f}"
            )
        if prof.coarse_cpu:
            lines.append("  (Per-zone CPU omitted: coarse 10ms OS thread CPU clock under Wine/Proton; see Session CPU & Async Active Zones)")
        else:
            lines.append("  (* CPU/W < 70% indicates wall-clock wait/sleep/lock/GPU stall inside zone)")

    # 4. Sampled Lua Functions, Mod/Subsystem Attribution & Call Stacks
    sa = analyze_samples(prof)
    if sa["total_weight"] > 0:
        lines.append("")
        lines.append(f"-- 4. Hot Lua / C / JIT Functions (Sampled, total weight={sa['total_weight']:,}) " + "-" * 18)
        lines.append(f"  {'Self%':>6s} {'Tot%':>6s} {'Self':>6s}  {'VM':<11s} {'Function / Trace'}")
        for hf in sa["hot_funcs"][:top_n]:
            vm_str = " ".join(f"{k}:{v}" for k, v in sorted(hf["vm"].items(), key=lambda kv: -kv[1])[:2])
            lines.append(
                f"  {hf['self_pct']:5.1f}% {hf['total_pct']:5.1f}% {hf['self_w']:6d}  {vm_str:<11s} {hf['name']}"
            )
        if sa.get("by_module"):
            lines.append("")
            lines.append("-- 4b. Per-Mod / Per-Subsystem Lua Attribution " + "-" * 41)
            lines.append(f"  {'Self%':>6s} {'Incl%':>6s} {'Self':>6s} {'Incl':>6s}  {'Type':<10s} {'Mod / Subsystem':<28s} {'Top Function'}")
            for bm in sa["by_module"][:min(top_n, 25)]:
                bname = bm["bucket"] if len(bm["bucket"]) <= 28 else bm["bucket"][:25] + "..."
                tfn = bm["top_func"] if len(bm["top_func"]) <= 44 else bm["top_func"][:41] + "..."
                lines.append(
                    f"  {bm['self_pct']:5.1f}% {bm['total_pct']:5.1f}% {bm['self_w']:6d} {bm['total_w']:6d}  "
                    f"{bm['type']:<10s} {bname:<28s} {tfn}"
                )
        if sa["hot_stacks"]:
            lines.append("  Top Call Paths (leaf <- caller):")
            for hs in sa["hot_stacks"][:8]:
                path_s = " <- ".join(reversed(hs["stack"][-4:]))
                lines.append(f"    {hs['pct']:5.1f}% ({hs['weight']:5d})  {path_s}")

    # 5. JIT Diagnostics
    lines.append("")
    lines.append("-- 5. StarveJIT Compiler Diagnostics " + "-" * 51)
    lines.append(
        f"  Compiles: {sm['jit_compiles']} (side={sm['jit_side_traces']}) | "
        f"Compile time: {sm['jit_compile_wall_ns']/1e6:.2f}ms (max={sm['jit_compile_max_ns']/1e6:.2f}ms) | "
        f"Active traces: {sm['jit_active_traces']}"
    )
    lines.append(
        f"  Aborts: {sm['jit_aborts']} | Flushes: {sm['jit_flushes']} | "
        f"Evictions: {sm['jit_evicts']} (traces={sm['jit_evicted_traces']}, "
        f"mcode={sm['jit_evicted_mcode_bytes']/1024.0:.1f}KB) | Total Exits: {sm['jit_total_exits']:,}"
    )
    if prof.version >= 2:
        rec_ok = sm.get("jit_rec_ok_count", 0)
        rec_ab = sm.get("jit_rec_abort_count", 0)
        if rec_ok > 0 or rec_ab > 0:
            lines.append(
                f"  Recording: OK {rec_ok}x (span={sm.get('jit_rec_ok_wall_ns',0)/1e6:.2f}ms, "
                f"work={sm.get('jit_rec_ok_work_ns',0)/1e6:.2f}ms, IR={sm.get('jit_rec_ok_ir',0):,}, "
                f"snap={sm.get('jit_rec_ok_snap',0):,}) | "
                f"Wasted/Aborted {rec_ab}x (span={sm.get('jit_rec_abort_wall_ns',0)/1e6:.2f}ms, "
                f"work={sm.get('jit_rec_abort_work_ns',0)/1e6:.2f}ms, max={sm.get('jit_rec_max_abort_ns',0)/1e6:.2f}ms, "
                f"IR={sm.get('jit_rec_abort_ir',0):,}, snap={sm.get('jit_rec_abort_snap',0):,}, "
                f"retries={sm.get('jit_rec_retries',0)})"
            )
        pic_tot = (
            sm.get("jit_pic_armed", 0) + sm.get("jit_pic_promoted", 0) + sm.get("jit_pic_inserts", 0)
            + sm.get("jit_pic_full_exits", 0) + sm.get("jit_pic_miss_exits", 0)
            + sm.get("jit_pic_closed_exits", 0) + sm.get("jit_pic_disqual_exits", 0)
        )
        if pic_tot > 0:
            lines.append(
                f"  SJPIC Health: armed={sm.get('jit_pic_armed',0)} promoted={sm.get('jit_pic_promoted',0)} "
                f"inserts={sm.get('jit_pic_inserts',0)} | exits: miss={sm.get('jit_pic_miss_exits',0):,} "
                f"full={sm.get('jit_pic_full_exits',0):,} closed={sm.get('jit_pic_closed_exits',0):,} "
                f"disqualified={sm.get('jit_pic_disqual_exits',0):,}"
            )
        ev_att = sm.get("jit_evict_attempts", 0)
        fl_reasons = sm.get("jit_flush_reasons") or []
        if ev_att > 0 or any(fl_reasons):
            rparts = [
                f"{FLUSH_REASON_NAMES[i]}={c}"
                for i, c in enumerate(fl_reasons)
                if c > 0 and i < len(FLUSH_REASON_NAMES)
            ]
            rstr = ", ".join(rparts) if rparts else "none"
            lines.append(
                f"  MCode & Eviction: attempts={ev_att} (fail={sm.get('jit_evict_failures',0)}, "
                f"reclaim_only={sm.get('jit_evict_reclaim_only',0)}, "
                f"mcode_att={sm.get('jit_evict_mcode_attempts',0)}, mcode_fail={sm.get('jit_evict_mcode_failures',0)}) | "
                f"slabs reclaimed={sm.get('jit_evict_slabs_reclaimed',0)}/{sm.get('jit_evict_slabs_picked',0)} | "
                f"Flush reasons: {rstr}"
            )
            lines.append(
                f"    Slab Blockers (cumulative): exitstub={sm.get('jit_evict_blk_exitstub',0)} "
                f"pinned={sm.get('jit_evict_blk_pinned',0)} "
                f"pic_stub={sm.get('jit_evict_blk_pic_stub',0)} "
                f"cross_link={sm.get('jit_evict_blk_cross_link',0)}"
            )
            if prof.evict_diags:
                bad_ev = [e for e in prof.evict_diags if not e.succeeded] or prof.evict_diags
                lines.append(f"    Eviction Events ({len(prof.evict_diags)} recorded, showing up to 5):")
                for er in bad_ev[:5]:
                    stg = EVICT_STAGE_NAMES[er.fail_stage] if 0 <= er.fail_stage < len(EVICT_STAGE_NAMES) else str(er.fail_stage)
                    lines.append(
                        f"      t={er.ts_ns/1e6:7.1f}ms {'mcode' if er.need_mcode else 'slots':<5s} "
                        f"{'OK' if er.succeeded else 'FAIL':<4s}({stg}) "
                        f"evict={er.evicted_traces}/{er.live_traces} "
                        f"slabs={er.total_slabs}(recl={er.reclaimable_slabs},pick={er.picked_slabs},freed={er.reclaimed_slabs}) "
                        f"blk[estub={er.blk_exitstub} pin={er.blk_pinned} pic={er.blk_pic_stub} xl={er.blk_cross_link}] "
                        f"mc={er.mcode_before>>10}->{er.mcode_after>>10}KB"
                    )
            if prof.flush_diags:
                lines.append(f"    Flush Events ({len(prof.flush_diags)} recorded, showing up to 5):")
                for fl in prof.flush_diags[:5]:
                    rn = FLUSH_REASON_NAMES[fl.reason] if 0 <= fl.reason < len(FLUSH_REASON_NAMES) else str(fl.reason)
                    lines.append(
                        f"      t={fl.ts_ns/1e6:7.1f}ms reason={rn:<11s} prev_traces={fl.prev_traces:<5d} "
                        f"mcode={fl.mcode_bytes/1024.0:,.0f}KB slabs={fl.total_slabs} "
                        f"(exitstub={fl.slabs_exitstub}, pic_stub={fl.slabs_pic_stub})"
                    )

    hot_traces = sorted(
        (t for t in prof.traces.values() if t.timer_hits > 0 or t.total_exits > 0),
        key=lambda t: (-t.timer_hits, -t.total_exits),
    )[:10]
    if hot_traces:
        lines.append("  Top Hot JIT Traces:")
        for t in hot_traces:
            lt = TRLINK_NAMES.get(t.linktype, str(t.linktype))
            pic_s = " [PIC]" if t.pic_hub else ""
            lines.append(
                f"    Trace #{t.traceno:<4d} hits={t.timer_hits:<5d} exits={t.total_exits:<7d} "
                f"ir={t.nins:<4d} mc={t.szmcode:<5d}B ({lt}){pic_s}  {prof.s(t.loc_str_id)}"
            )

    if prof.aborts:
        top_ab = sorted(prof.aborts, key=lambda a: (-a.count, -a.wasted_work_ns))[:10]
        lines.append("  Top JIT Trace Aborts:")
        for a in top_ab:
            if prof.version >= 2 and (a.wasted_wall_ns > 0 or a.wasted_ir > 0 or a.retries > 0):
                extra = (
                    f" [work={a.wasted_work_ns/1e6:.2f}ms span={a.wasted_wall_ns/1e6:.2f}ms "
                    f"ir={a.wasted_ir} snap={a.wasted_snap}"
                    + (f" retry={a.retries}" if a.retries else "")
                    + "]"
                )
            else:
                extra = ""
            lines.append(f"    {a.count:6d}x  {prof.s(a.reason_str_id):<34s} @ {prof.s(a.loc_str_id)}{extra}")

    if prof.texits:
        top_te = sorted(prof.texits, key=lambda e: (-e.count, -e.abort_count))[:10]
        lines.append("  Top Trace Exit Hotspots:")
        for te in top_te:
            tmeta = prof.traces.get(te.traceno)
            tloc = prof.s(te.snap_loc_str_id) or (prof.s(tmeta.loc_str_id) if tmeta else "")
            if prof.version >= 2:
                st_nm = EXIT_STATE_NAMES[te.exit_state] if 0 <= te.exit_state < len(EXIT_STATE_NAMES) else str(te.exit_state)
                diag_bits = [st_nm]
                if te.pic_has_stub or te.pic_count > 0:
                    diag_bits.append(f"pic={te.pic_count}")
                if te.distinct_keys > 0:
                    diag_bits.append(f"keys={te.distinct_keys}{'+' if te.key_overflow else ''}")
                if te.last_abort_reason_id:
                    diag_bits.append(f"abort={prof.s(te.last_abort_reason_id)}({te.abort_count}x)")
                diag_s = " [" + ", ".join(diag_bits) + "]"
            else:
                diag_s = ""
            lines.append(f"    {te.count:8,d}x  Trace #{te.traceno:<4d} exit #{te.exitno:<3d}  {tloc}{diag_s}")

    # 6. GC Diagnostics
    lines.append("")
    lines.append("-- 6. Generational & Incremental GC Diagnostics " + "-" * 40)
    gc_pct = (sm["gc_total_wall_ns"] * 100.0 / prof.duration_wall_ns) if prof.duration_wall_ns else 0.0
    lines.append(
        f"  Total GC: {sm['gc_total_wall_ns']/1e6:.2f}ms ({gc_pct:.2f}% of wall) | "
        f"Heap: {sm['gc_start_bytes']/1024.0:,.0f}KB -> {sm['gc_end_bytes']/1024.0:,.0f}KB "
        f"(peak {sm['gc_peak_bytes']/1024.0:,.0f}KB)"
    )
    lines.append(
        f"  Minor GC: {sm['gc_minor_count']}x ({sm['gc_minor_wall_ns']/1e6:.2f}ms, "
        f"max={sm['gc_minor_max_ns']/1e6:.2f}ms, freed={sm['gc_minor_freed']/1024.0:,.0f}KB)"
    )
    if prof.version >= 2 and sm["gc_minor_count"] > 0:
        lines.append(
            f"    Minor Internals: nursery_scanned={sm.get('gc_minor_nursery_scanned',0):,} | "
            f"remset_scanned={sm.get('gc_minor_remset_scanned',0):,} ({sm.get('gc_minor_remset_bytes',0)/1024.0:,.1f}KB) | "
            f"promoted={sm.get('gc_minor_promoted_bytes',0)/1024.0:,.1f}KB ({sm.get('gc_minor_promoted_objs',0):,} objs) | "
            f"freed={sm.get('gc_minor_freed_bytes',0)/1024.0:,.1f}KB ({sm.get('gc_minor_freed_objs',0):,} objs)"
        )
        lines.append(
            f"    Minor Roots/Str: oldweak={sm.get('gc_minor_oldweak_scanned',0):,} | "
            f"oldthreads={sm.get('gc_minor_oldthreads_scanned',0):,} | "
            f"str_dirty_buckets={sm.get('gc_minor_str_dirty_buckets',0):,}"
        )
    lines.append(
        f"  Major Steps: {sm['gc_major_step_count']}x ({sm['gc_major_step_wall_ns']/1e6:.2f}ms, "
        f"max={sm['gc_major_step_max_ns']/1e6:.2f}ms) | "
        f"Atomic: {sm['gc_atomic_count']}x ({sm['gc_atomic_wall_ns']/1e6:.2f}ms, "
        f"max={sm['gc_atomic_max_ns']/1e6:.2f}ms) | "
        f"Full: {sm['gc_full_count']}x ({sm['gc_full_wall_ns']/1e6:.2f}ms, "
        f"max={sm['gc_full_max_ns']/1e6:.2f}ms)"
    )

    # 7. Sampled Lua Allocation Profiler (v2)
    aa = analyze_allocs(prof)
    if aa["total_bytes"] > 0:
        lines.append("")
        lines.append(
            f"-- 7. Sampled Lua Allocation Profiler (total={aa['total_bytes']/1024.0:,.1f}KB, "
            f"interval={aa['interval_bytes']:,}B) " + "-" * 14
        )
        lines.append(
            f"  Samples: {aa['total_samples']:,} (stored={aa['stored_samples']:,}, dropped={aa['dropped_samples']:,})"
        )
        if aa["by_type"]:
            tparts = [f"{t['type']}={t['kb']:,.1f}KB({t['pct']:.1f}%)" for t in aa["by_type"][:8]]
            lines.append("  By Object Type: " + " | ".join(tparts))
        if aa["hot_sites"]:
            lines.append(f"  Top Allocation Sites (top {min(top_n, len(aa['hot_sites']))}):")
            lines.append(f"    {'Share':>6s} {'Alloc KB':>10s} {'Samples':>7s}  {'Type':<10s} {'Site'}")
            for hs in aa["hot_sites"][:min(top_n, 15)]:
                lines.append(
                    f"    {hs['pct']:5.1f}% {hs['kb']:10,.1f} {hs['samples']:7d}  {hs['dom_type']:<10s} {hs['name']}"
                )
        if aa["by_module"]:
            lines.append("  Top Allocating Mods / Subsystems:")
            for bm in aa["by_module"][:10]:
                lines.append(
                    f"    {bm['pct']:5.1f}% {bm['kb']:10,.1f}KB  {bm['bucket']:<28s}  {bm['top_site']}"
                )
        if aa["hot_stacks"]:
            lines.append("  Top Allocation Call Paths (leaf <- caller):")
            for st in aa["hot_stacks"][:6]:
                path_s = " <- ".join(reversed(st["stack"][-4:]))
                lines.append(f"    {st['pct']:5.1f}% ({st['kb']:8,.1f}KB)  {path_s}")

    lines.append("=" * 88)
    return "\n".join(lines)


# ---- Perfetto / Chrome Trace JSON Exporter (Single or Multi-Process) ------

def _safe_u32_tid(raw_tid: int, fallback: int) -> int:
    t = raw_tid if raw_tid > 0 else fallback
    if t >= 0x70000000:
        t = (t & 0x6FFFFFFF) or fallback
    return t


def export_perfetto(
    profs: list[ProfileData],
    out_path: str | Path,
    max_events: int = 500000,
    for_tracy: bool = False,
) -> dict[str, int]:
    """Export one or more captures onto a synchronized Perfetto/Chrome Trace timeline.

    When ``for_tracy=True``, applies upstream Tracy v0.15.0 ``tracy-import-chrome``
    optimizations: strictly well-nested B/E pairs, uint32-safe tids, <32k unique
    SourceLocation capping, continuous FrameSet marking, memory ``_bytes`` plots,
    and process-prefixed thread/plot labels for multi-process captures.
    """
    valid_rt = [p.start_realtime_ns for p in profs if p.start_realtime_ns > 0]
    epoch_ns = min(valid_rt) if valid_rt else 0
    multi_proc = len(profs) > 1

    trace_events: list[dict[str, Any]] = []
    emitted_zones = 0
    tracy_loc_names: set[str] = set()
    TRACY_MAX_LOCS = 20000

    for pidx, prof in enumerate(profs, start=1):
        pid = pidx
        proc_tag = (prof.label or prof.proc_name or f"P{pidx}").strip()
        pfx = f"[{proc_tag}] " if (for_tracy and multi_proc) else ""
        base_off_ns = (prof.start_realtime_ns - epoch_ns) if (epoch_ns and prof.start_realtime_ns >= epoch_ns) else 0
        # Guard against wildly skewed clocks (>1 hour apart -> align to 0)
        if base_off_ns > 3600_000_000_000:
            base_off_ns = 0

        trace_events.append({
            "name": "process_name", "ph": "M", "pid": pid, "tid": 0,
            "args": {"name": prof.display_name},
        })
        trace_events.append({
            "name": "process_sort_index", "ph": "M", "pid": pid, "tid": 0,
            "args": {"sort_index": pidx},
        })

        # Determine event thinning threshold if total events exceed max_events
        total_raw = sum(len(th.events) for th in prof.threads)
        min_dur_ns = 0
        if total_raw > max_events:
            durs = sorted(e.dur_ns for th in prof.threads for e in th.events if e.kind == 1)
            if len(durs) > max_events:
                min_dur_ns = durs[len(durs) - max_events]

        main_tid = 1
        used_tids: set[int] = set()
        for tidx, th in enumerate(prof.threads):
            tid = _safe_u32_tid(th.tid, tidx + 1) if for_tracy else (th.tid or (tidx + 1))
            while for_tracy and tid in used_tids:
                tid += 1
            used_tids.add(tid)
            if th.is_main:
                main_tid = tid
            th_label = f"{pfx}{'Main/Sim' if th.is_main else th.name}"
            trace_events.append({
                "name": "thread_name", "ph": "M", "pid": pid, "tid": tid,
                "args": {"name": th_label},
            })
            trace_events.append({
                "name": "thread_sort_index", "ph": "M", "pid": pid, "tid": tid,
                "args": {"sort_index": 0 if th.is_main else (tidx + 10)},
            })

            if for_tracy:
                # Strictly well-nested B/E stream prevents Tracy LIFO inversion on equal timestamps
                z_evs = [
                    ev for ev in th.events
                    if ev.kind == 1 and ev.dur_ns > 0 and not (ev.dur_ns < min_dur_ns and ev.depth > 1)
                ]
                z_evs.sort(key=lambda e: (e.ts_ns, -e.dur_ns, e.depth))
                active_stack: list[tuple[int, str, str]] = []  # (end_ns, name, cat)
                for ev in z_evs:
                    s_ns = base_off_ns + ev.ts_ns
                    e_ns = s_ns + ev.dur_ns
                    while active_stack and active_stack[-1][0] <= s_ns:
                        a_end, a_nm, a_cat = active_stack.pop()
                        trace_events.append({
                            "name": a_nm, "cat": a_cat, "ph": "E",
                            "pid": pid, "tid": tid, "ts": round(a_end / 1000.0, 3),
                        })
                    if active_stack and e_ns > active_stack[-1][0]:
                        e_ns = active_stack[-1][0]
                    if e_ns <= s_ns:
                        continue
                    name = prof.s(ev.name_id) or "<zone>"
                    cat = CAT_NAMES.get(ev.cat, "other")
                    if name not in tracy_loc_names:
                        if len(tracy_loc_names) < TRACY_MAX_LOCS:
                            tracy_loc_names.add(name)
                        else:
                            name = "[zone:other]"
                    args: dict[str, Any] = {}
                    if ev.arg_id:
                        args["detail"] = prof.s(ev.arg_id)
                    if ev.aux:
                        args["aux"] = ev.aux
                    b_obj: dict[str, Any] = {
                        "name": name, "cat": cat, "ph": "B",
                        "pid": pid, "tid": tid, "ts": round(s_ns / 1000.0, 3),
                    }
                    if args:
                        b_obj["args"] = args
                    trace_events.append(b_obj)
                    active_stack.append((e_ns, name, cat))
                    emitted_zones += 1
                while active_stack:
                    a_end, a_nm, a_cat = active_stack.pop()
                    trace_events.append({
                        "name": a_nm, "cat": a_cat, "ph": "E",
                        "pid": pid, "tid": tid, "ts": round(a_end / 1000.0, 3),
                    })
                # Emit non-zone instants & counters
                for ev in th.events:
                    ts_us = (base_off_ns + ev.ts_ns) / 1000.0
                    name = prof.s(ev.name_id)
                    cat = CAT_NAMES.get(ev.cat, "other")
                    if ev.kind == 2:
                        # Avoid accidental FrameMark creation by scrubbing 'frame' from the entire message
                        raw_msg = f"{pfx}{name or 'mark'}"
                        if ev.arg_id:
                            raw_msg = f"{raw_msg}: {prof.s(ev.arg_id)}"
                        msg = re.sub(r"(?i)frame", "tick", raw_msg)
                        trace_events.append({
                            "name": msg, "cat": cat, "ph": "i", "s": "t",
                            "pid": pid, "tid": tid, "ts": round(ts_us, 3),
                        })
                    elif ev.kind == 3:
                        val = struct.unpack("<f", struct.pack("<I", ev.aux))[0]
                        safe_val = round(val, 4) if math.isfinite(val) else 0.0
                        ckey = f"{pfx}{name}" if name else f"{pfx}counter"
                        trace_events.append({
                            "name": ckey, "cat": cat, "ph": "C",
                            "pid": pid, "ts": round(ts_us, 3),
                            "args": {ckey: safe_val},
                        })
            else:
                for ev in th.events:
                    ts_us = (base_off_ns + ev.ts_ns) / 1000.0
                    name = prof.s(ev.name_id)
                    cat = CAT_NAMES.get(ev.cat, "other")
                    if ev.kind == 1:
                        if ev.dur_ns < min_dur_ns and ev.depth > 1:
                            continue
                        dur_us = ev.dur_ns / 1000.0
                        cpu_us = ev.cpu_ns / 1000.0
                        obj: dict[str, Any] = {
                            "name": name, "cat": cat, "ph": "X",
                            "pid": pid, "tid": tid,
                            "ts": round(ts_us, 3), "dur": round(dur_us, 3),
                        }
                        if not prof.coarse_cpu:
                            obj["tdur"] = round(cpu_us, 3)
                        args = {}
                        if ev.arg_id:
                            args["detail"] = prof.s(ev.arg_id)
                        if ev.aux:
                            args["aux"] = ev.aux
                        if not prof.coarse_cpu and ev.dur_ns > ev.cpu_ns + 500_000:
                            args["wait_ms"] = round((ev.dur_ns - ev.cpu_ns) / 1e6, 3)
                        if args:
                            obj["args"] = args
                        trace_events.append(obj)
                        emitted_zones += 1
                    elif ev.kind == 2:
                        obj = {
                            "name": name, "cat": cat, "ph": "i", "s": "t",
                            "pid": pid, "tid": tid, "ts": round(ts_us, 3),
                        }
                        if ev.arg_id or ev.aux:
                            obj["args"] = {}
                            if ev.arg_id:
                                obj["args"]["detail"] = prof.s(ev.arg_id)
                            if ev.aux:
                                obj["args"]["aux"] = ev.aux
                        trace_events.append(obj)
                    elif ev.kind == 3:
                        val = struct.unpack("<f", struct.pack("<I", ev.aux))[0]
                        safe_val = round(val, 4) if math.isfinite(val) else 0.0
                        trace_events.append({
                            "name": name, "cat": cat, "ph": "C",
                            "pid": pid, "ts": round(ts_us, 3),
                            "args": {"value": safe_val},
                        })

        # Independent JIT:record virtual track (never overlaps Main/Sim!)
        if prof.rec_spans:
            rec_tid = VIRTUAL_TID_JIT_RECORD
            trace_events.append({
                "name": "thread_name", "ph": "M", "pid": pid, "tid": rec_tid,
                "args": {"name": f"{pfx}JIT:record"},
            })
            trace_events.append({
                "name": "thread_sort_index", "ph": "M", "pid": pid, "tid": rec_tid,
                "args": {"sort_index": 2},
            })
            prev_rec_end_us = 0.0
            for rs in prof.rec_spans:
                rname = REC_OUTCOME_NAMES[rs.outcome] if 0 <= rs.outcome < len(REC_OUTCOME_NAMES) else "JIT:record"
                ts_us = (base_off_ns + rs.ts_ns) / 1000.0
                dur_us = max(rs.dur_ns / 1000.0, 0.001 if for_tracy else 0.0)
                if for_tracy and ts_us < prev_rec_end_us:
                    ts_us = prev_rec_end_us
                prev_rec_end_us = ts_us + dur_us
                rargs: dict[str, Any] = {
                    "detail": prof.s(rs.loc_str_id),
                    "work_ms": round(rs.work_ns / 1e6, 4),
                    "ir": rs.nins,
                    "snap": rs.nsnap,
                    "bc": rs.bc_count,
                    "retries": rs.retries,
                    "traceno": rs.traceno,
                }
                if rs.reason_str_id:
                    rargs["reason"] = prof.s(rs.reason_str_id)
                if rs.parent:
                    rargs["parent"] = rs.parent
                    rargs["exitno"] = rs.exitno
                if for_tracy:
                    trace_events.append({
                        "name": rname, "cat": "vm_jit", "ph": "B",
                        "pid": pid, "tid": rec_tid, "ts": round(ts_us, 3), "args": rargs,
                    })
                    trace_events.append({
                        "name": rname, "cat": "vm_jit", "ph": "E",
                        "pid": pid, "tid": rec_tid, "ts": round(ts_us + dur_us, 3),
                    })
                else:
                    trace_events.append({
                        "name": rname, "cat": "vm_jit", "ph": "X",
                        "pid": pid, "tid": rec_tid,
                        "ts": round(ts_us, 3), "dur": round(dur_us, 3),
                        "args": rargs,
                    })

        # Synthetic Lua Sampler track aligned right under Main/Sim
        if prof.samples:
            samp_tid = VIRTUAL_TID_LUA_SAMPLER
            trace_events.append({
                "name": "thread_name", "ph": "M", "pid": pid, "tid": samp_tid,
                "args": {"name": f"{pfx}Lua Sampler ({prof.sample_interval_us}us)"},
            })
            trace_events.append({
                "name": "thread_sort_index", "ph": "M", "pid": pid, "tid": samp_tid,
                "args": {"sort_index": 1},
            })
            step_us = max(prof.sample_interval_us, 250)
            prev_end_us = 0.0
            for sp in prof.samples:
                if not sp.frames:
                    continue
                leaf = prof.s(sp.frames[-1]) or "<unknown>"
                stack_str = " <- ".join(prof.s(f) for f in reversed(sp.frames[-8:]))
                dur_us = min(sp.weight * step_us, 50_000)
                end_us = (base_off_ns + sp.ts_ns) / 1000.0
                ts_us = max(prev_end_us, end_us - dur_us)
                if end_us > ts_us:
                    dur_us = end_us - ts_us
                else:
                    dur_us = min(dur_us, 100.0)
                if dur_us <= 0.0:
                    dur_us = 1.0
                prev_end_us = ts_us + dur_us
                ev_name = leaf
                sargs: dict[str, Any] = {
                    "vmstate": sp.vmstate,
                    "weight": sp.weight,
                    "trace": sp.traceno,
                    "cpp_zone": prof.s(sp.cpp_zone_id),
                    "stack": stack_str,
                }
                if for_tracy:
                    if ev_name not in tracy_loc_names:
                        if len(tracy_loc_names) < TRACY_MAX_LOCS:
                            tracy_loc_names.add(ev_name)
                        else:
                            sargs["leaf"] = leaf
                            ev_name = "[Lua:other]"
                    trace_events.append({
                        "name": ev_name, "cat": f"lua_sample_{sp.vmstate}", "ph": "B",
                        "pid": pid, "tid": samp_tid, "ts": round(ts_us, 3), "args": sargs,
                    })
                    trace_events.append({
                        "name": ev_name, "cat": f"lua_sample_{sp.vmstate}", "ph": "E",
                        "pid": pid, "tid": samp_tid, "ts": round(ts_us + dur_us, 3),
                    })
                else:
                    trace_events.append({
                        "name": ev_name, "cat": f"lua_sample_{sp.vmstate}", "ph": "X",
                        "pid": pid, "tid": samp_tid,
                        "ts": round(ts_us, 3), "dur": round(dur_us, 3),
                        "args": sargs,
                    })

        # Frame counter tracks + spike & inter-frame gap markers
        has_alloc_frames = any(f.alloc_bytes > 0 or f.rec_abort_ns > 0 or f.rec_work_ns > 0 for f in prof.frames)
        safe_pfx = re.sub(r"(?i)frame", "tick", pfx) if pfx else ""
        prev_end_ns = None
        for idx, fr in enumerate(prof.frames):
            ts_us = (base_off_ns + fr.ts_ns) / 1000.0
            dt_ns = (fr.ts_ns - prev_end_ns) if (prev_end_ns is not None and fr.ts_ns >= prev_end_ns) else fr.wall_ns
            gap_ns = max(0, dt_ns - fr.wall_ns) if prev_end_ns is not None else 0
            if for_tracy:
                # Continuous FrameSet marker in Tracy (consistent name containing 'Frame')
                trace_events.append({
                    "name": f"{pfx}Frame", "cat": "frame", "ph": "i", "s": "p",
                    "pid": pid, "tid": main_tid, "ts": round(ts_us, 3),
                })
                mspt_args: dict[str, Any] = {
                    f"{pfx}wall_ms": round(fr.wall_ns / 1e6, 3),
                    f"{pfx}dt_ms": round(dt_ns / 1e6, 3),
                    f"{pfx}gap_ms": round(gap_ns / 1e6, 3),
                    f"{pfx}lua_ms": round(fr.lua_wall_ns / 1e6, 3),
                    f"{pfx}gc_ms": round(fr.gc_wall_ns / 1e6, 3),
                    f"{pfx}jit_ms": round(fr.jit_wall_ns / 1e6, 3),
                }
                if not prof.coarse_cpu:
                    mspt_args[f"{pfx}cpu_ms"] = round(fr.cpu_ns / 1e6, 3)
                trace_events.append({
                    "name": f"{pfx}Frame MSPT", "ph": "C", "pid": pid, "ts": round(ts_us, 3),
                    "args": mspt_args,
                })
                # Memory plots ending in '_bytes' are auto-formatted as KB/MB Memory by tracy-import-chrome!
                mem_args: dict[str, Any] = {
                    f"{pfx}heap_total_bytes": fr.heap_bytes,
                    f"{pfx}heap_old_bytes": fr.old_bytes,
                    f"{pfx}mcode_bytes": fr.mcode_bytes,
                }
                if has_alloc_frames:
                    mem_args[f"{pfx}alloc_bytes"] = fr.alloc_bytes
                trace_events.append({
                    "name": f"{pfx}Memory", "ph": "C", "pid": pid, "ts": round(ts_us, 3),
                    "args": mem_args,
                })
                jit_args: dict[str, Any] = {
                    f"{pfx}active_traces": fr.active_traces,
                    f"{pfx}texits": fr.texits,
                }
                if has_alloc_frames:
                    jit_args[f"{pfx}rec_abort_ms"] = round(fr.rec_abort_ns / 1e6, 3)
                    jit_args[f"{pfx}rec_work_ms"] = round(fr.rec_work_ns / 1e6, 3)
                trace_events.append({
                    "name": f"{pfx}JIT", "ph": "C", "pid": pid, "ts": round(ts_us, 3),
                    "args": jit_args,
                })
                # Spike/gap messages MUST NOT contain 'frame' (case-insensitive) in Tracy!
                if fr.wall_ns >= 50_000_000:
                    trace_events.append({
                        "name": f"{safe_pfx}Spike #{idx+1} ({fr.wall_ns/1e6:.1f}ms, gc={fr.gc_wall_ns/1e6:.1f}ms, jit={fr.jit_wall_ns/1e6:.1f}ms)",
                        "cat": "spike", "ph": "i", "s": "t",
                        "pid": pid, "tid": main_tid, "ts": round(ts_us, 3),
                    })
                if gap_ns >= 50_000_000 and prev_end_ns is not None:
                    gap_ts_us = (base_off_ns + prev_end_ns) / 1000.0
                    trace_events.append({
                        "name": f"{safe_pfx}Inter-Tick Gap #{idx}->#{idx+1} ({gap_ns/1e6:.1f}ms)",
                        "cat": "spike", "ph": "i", "s": "t",
                        "pid": pid, "tid": main_tid, "ts": round(gap_ts_us, 3),
                    })
            else:
                mspt_args = {
                    "wall_ms": round(fr.wall_ns / 1e6, 3),
                    "dt_ms": round(dt_ns / 1e6, 3),
                    "gap_ms": round(gap_ns / 1e6, 3),
                    "lua_ms": round(fr.lua_wall_ns / 1e6, 3),
                    "gc_ms": round(fr.gc_wall_ns / 1e6, 3),
                    "jit_ms": round(fr.jit_wall_ns / 1e6, 3),
                }
                if not prof.coarse_cpu:
                    mspt_args["cpu_ms"] = round(fr.cpu_ns / 1e6, 3)
                trace_events.append({
                    "name": "Frame MSPT", "ph": "C", "pid": pid, "ts": round(ts_us, 3),
                    "args": mspt_args,
                })
                trace_events.append({
                    "name": "Lua Heap (KB)", "ph": "C", "pid": pid, "ts": round(ts_us, 3),
                    "args": {
                        "total_kb": round(fr.heap_bytes / 1024.0, 1),
                        "old_kb": round(fr.old_bytes / 1024.0, 1),
                    },
                })
                trace_events.append({
                    "name": "JIT Activity", "ph": "C", "pid": pid, "ts": round(ts_us, 3),
                    "args": {
                        "active_traces": fr.active_traces,
                        "mcode_kb": round(fr.mcode_bytes / 1024.0, 1),
                        "exits": fr.texits,
                    },
                })
                if has_alloc_frames:
                    trace_events.append({
                        "name": "Lua Alloc (KB)", "ph": "C", "pid": pid, "ts": round(ts_us, 3),
                        "args": {
                            "alloc_kb": round(fr.alloc_bytes / 1024.0, 1),
                            "rec_abort_ms": round(fr.rec_abort_ns / 1e6, 3),
                            "rec_work_ms": round(fr.rec_work_ns / 1e6, 3),
                        },
                    })
                if fr.wall_ns >= 50_000_000:
                    sp_args = {
                        "wall_ms": round(fr.wall_ns / 1e6, 2),
                        "dt_ms": round(dt_ns / 1e6, 2),
                    }
                    if not prof.coarse_cpu:
                        sp_args["cpu_ms"] = round(fr.cpu_ns / 1e6, 2)
                        sp_args["wait_ms"] = round(max(0, fr.wall_ns - fr.cpu_ns) / 1e6, 2)
                    trace_events.append({
                        "name": f"Frame Spike #{idx+1} ({fr.wall_ns/1e6:.1f}ms)",
                        "cat": "frame", "ph": "i", "s": "p",
                        "pid": pid, "tid": main_tid, "ts": round(ts_us, 3),
                        "args": sp_args,
                    })
                if gap_ns >= 50_000_000 and prev_end_ns is not None:
                    gap_ts_us = (base_off_ns + prev_end_ns) / 1000.0
                    trace_events.append({
                        "name": f"Inter-Frame Gap #{idx}->#{idx+1} ({gap_ns/1e6:.1f}ms)",
                        "cat": "frame", "ph": "i", "s": "p",
                        "pid": pid, "tid": main_tid, "ts": round(gap_ts_us, 3),
                        "args": {
                            "gap_ms": round(gap_ns / 1e6, 2),
                            "dt_ms": round(dt_ns / 1e6, 2),
                        },
                    })
            prev_end_ns = fr.ts_ns

    out = {"displayTimeUnit": "ms", "traceEvents": trace_events}
    Path(out_path).parent.mkdir(parents=True, exist_ok=True)
    with open(out_path, "w", encoding="utf-8") as fp:
        json.dump(out, fp, separators=(",", ":"), allow_nan=False)
    return {"total_events": len(trace_events), "zone_events": emitted_zones}


# ---- Native Tracy v0.15.0 (.tracy) Exporter -------------------------------

def find_tracy_import_chrome(explicit: str | None = None) -> Path:
    if explicit:
        p = Path(explicit)
        if p.is_file() and os.access(p, os.X_OK):
            return p
        raise FileNotFoundError(f"tracy-import-chrome not found or not executable: {explicit}")
    env_p = os.environ.get("SJPROF_TRACY_IMPORT")
    if env_p:
        p = Path(env_p)
        if p.is_file() and os.access(p, os.X_OK):
            return p
    which_p = shutil.which("tracy-import-chrome")
    if which_p:
        return Path(which_p)
    candidates = [
        ROOT_DIR / "tools" / "tracy-import-chrome",
        ROOT_DIR / "bin" / "tracy-import-chrome",
        Path.home() / ".local" / "bin" / "tracy-import-chrome",
    ]
    for cand in candidates:
        if cand.is_file() and os.access(cand, os.X_OK):
            return cand
    raise FileNotFoundError(
        "cannot locate 'tracy-import-chrome' (checked --tracy-import, $SJPROF_TRACY_IMPORT, PATH, "
        "tools/, bin/, ~/.local/bin/)"
    )


def export_tracy(
    profs: list[ProfileData],
    out_path: str | Path,
    tracy_import: str | None = None,
    max_events: int = 500000,
) -> dict[str, Any]:
    """Export one or more captures directly to a native Tracy (.tracy) file."""
    imp_bin = find_tracy_import_chrome(tracy_import)
    out_p = Path(out_path)
    out_p.parent.mkdir(parents=True, exist_ok=True)
    scratch_base = Path(os.environ.get("TMPDIR") or tempfile.gettempdir())
    if not scratch_base.is_dir():
        scratch_base = out_p.parent
    tmp_fd, tmp_name = tempfile.mkstemp(prefix="sjprof_tracy_", suffix=".json", dir=str(scratch_base))
    os.close(tmp_fd)
    tmp_json = Path(tmp_name)
    try:
        info = export_perfetto(profs, tmp_json, max_events=max_events, for_tracy=True)
        res = subprocess.run(
            [str(imp_bin), str(tmp_json), str(out_p)],
            capture_output=True,
            text=True,
            timeout=180,
        )
        if res.returncode != 0:
            raise RuntimeError(
                f"tracy-import-chrome failed (rc={res.returncode}): "
                f"{res.stderr.strip()} {res.stdout.strip()}"
            )
        if not out_p.is_file() or out_p.stat().st_size == 0:
            raise RuntimeError(f"tracy-import-chrome did not produce a valid file: {out_p}")
        return {
            "total_events": info["total_events"],
            "zone_events": info["zone_events"],
            "tracy_bytes": out_p.stat().st_size,
            "importer": str(imp_bin),
        }
    finally:
        try:
            tmp_json.unlink()
        except OSError:
            pass


# ---- Interactive Offline SVG Flamegraph Exporter --------------------------

def _collect_zone_stacks(
    prof: ProfileData,
    start_ns: int | None,
    end_ns: int | None,
) -> dict[tuple[str, ...], int]:
    """Reconstruct exact self-time (microseconds) per main-thread zone stack."""
    main_th = next((th for th in prof.threads if th.is_main), None)
    if not main_th:
        return {}
    evs = [e for e in main_th.events if e.kind == 1 and e.dur_ns > 0]
    if not evs:
        return {}
    evs.sort(key=lambda e: (e.ts_ns, -e.dur_ns, e.depth))

    # Build interval tree via stack and accumulate self_ns per exact stack path
    stacks_ns: dict[tuple[str, ...], int] = collections.Counter()
    # stack entries: [start_ns, end_ns, name, child_ns]
    stk: list[list[Any]] = []

    def close_top() -> None:
        s0, e0, nm, ch_ns = stk.pop()
        self_ns = max(0, (e0 - s0) - ch_ns)
        if self_ns > 0:
            path = tuple([x[2] for x in stk] + [nm])
            stacks_ns[path] += self_ns
        if stk:
            stk[-1][3] += (e0 - s0)

    for ev in evs:
        s0 = ev.ts_ns
        e0 = ev.ts_ns + ev.dur_ns
        if start_ns is not None and e0 <= start_ns:
            continue
        if end_ns is not None and s0 >= end_ns:
            continue
        if start_ns is not None and s0 < start_ns:
            s0 = start_ns
        if end_ns is not None and e0 > end_ns:
            e0 = end_ns
        if e0 <= s0:
            continue
        while stk and stk[-1][1] <= s0:
            close_top()
        if stk and e0 > stk[-1][1]:
            e0 = stk[-1][1]
        if e0 <= s0:
            continue
        nm = prof.s(ev.name_id) or "<zone>"
        stk.append([s0, e0, nm, 0])
    while stk:
        close_top()

    # Convert ns -> integer microseconds (rounding up small nonzero leaves to >=1us)
    out: dict[tuple[str, ...], int] = collections.Counter()
    for path, ns in stacks_ns.items():
        us = max(1, (ns + 500) // 1000)
        out[path] += us
    return out


def _svg_frame_color(name: str, kind: str) -> str:
    if name == "root" or name.startswith("all "):
        return "#30363d"
    if name.startswith("[JIT #"):
        h = sum(ord(c) * (i + 1) for i, c in enumerate(name)) % 22
        return f"hsl({130 + h},55%,36%)"
    if name.startswith("[JIT Compiler]") or name.startswith("JIT:"):
        return "#8957e5"
    if name.startswith("GC:"):
        return "#da3633"
    if name.startswith("[C]") or name.startswith("[VM/C"):
        h = sum(ord(c) * (i + 1) for i, c in enumerate(name)) % 24
        return f"hsl({205 + h},68%,42%)"
    if name.startswith("[builtin"):
        return "#7c3aed"
    h = 0
    for ch in name:
        h = (h * 31 + ord(ch)) & 0xFFFFFFFF
    if kind == "alloc":
        return f"hsl({175 + (h % 35)},60%,36%)"
    if kind == "zones":
        return f"hsl({25 + (h % 35)},68%,42%)"
    return f"hsl({12 + (h % 44)},72%,42%)"


def _fmt_fg_unit(val: int, kind: str, sample_us: int) -> str:
    if kind == "alloc":
        if val >= 1024 * 1024:
            return f"{val / (1024.0 * 1024.0):.2f} MB"
        if val >= 1024:
            return f"{val / 1024.0:.1f} KB"
        return f"{val} B"
    if kind == "zones":
        if val >= 1000:
            return f"{val / 1000.0:.2f} ms"
        return f"{val} us"
    if sample_us > 0:
        est_ms = (val * sample_us) / 1000.0
        return f"{val:,} samples (~{est_ms:.1f} ms)"
    return f"{val:,} samples"


def export_flamegraph(
    profs: list[ProfileData],
    out_path: str | Path,
    kind: str = "lua",
    title: str | None = None,
    width: int = 1400,
    min_pct: float = 0.1,
    start_ms: float | None = None,
    end_ms: float | None = None,
    vm_states: set[str] | None = None,
    exclude_vm: set[str] | None = None,
    alloc_type: str | None = None,
    icicle: bool = False,
) -> dict[str, Any]:
    """Export a 100% offline, standalone interactive SVG flamegraph."""
    if kind not in ("lua", "zones", "alloc"):
        raise ValueError(f"unsupported flamegraph kind: {kind!r} (expected lua, zones, or alloc)")

    start_ns = int(start_ms * 1e6) if start_ms is not None else None
    end_ns = int(end_ms * 1e6) if end_ms is not None else None
    alloc_type_idx: int | None = None
    if alloc_type:
        if alloc_type not in ALLOC_TYPE_NAMES:
            raise ValueError(f"unknown alloc_type {alloc_type!r}; valid: {', '.join(ALLOC_TYPE_NAMES)}")
        alloc_type_idx = ALLOC_TYPE_NAMES.index(alloc_type)

    collapsed: dict[tuple[str, ...], int] = collections.Counter()
    sample_us = profs[0].sample_interval_us if (profs and len({p.sample_interval_us for p in profs}) == 1) else 0

    for prof in profs:
        if kind == "lua":
            for sp in prof.samples:
                if start_ns is not None and sp.ts_ns < start_ns:
                    continue
                if end_ns is not None and sp.ts_ns > end_ns:
                    continue
                if vm_states and sp.vmstate not in vm_states:
                    continue
                if exclude_vm and sp.vmstate in exclude_vm:
                    continue
                if not sp.frames:
                    continue
                names = tuple(prof.s(fid) or "<unknown>" for fid in sp.frames)
                collapsed[names] += sp.weight
        elif kind == "zones":
            z_stacks = _collect_zone_stacks(prof, start_ns, end_ns)
            for st, us in z_stacks.items():
                collapsed[st] += us
        elif kind == "alloc":
            for asmp in prof.alloc_samples:
                if start_ns is not None and asmp.ts_ns < start_ns:
                    continue
                if end_ns is not None and asmp.ts_ns > end_ns:
                    continue
                if alloc_type_idx is not None and asmp.obj_type != alloc_type_idx:
                    continue
                if not asmp.frames:
                    continue
                names = tuple(prof.s(fid) or "<unknown>" for fid in asmp.frames)
                collapsed[names] += asmp.bytes

    # Build trie
    root: dict[str, Any] = {"n": "all", "v": 0, "self": 0, "c": {}}
    for st, val in collapsed.items():
        root["v"] += val
        cur = root
        for fn in st:
            ch = cur["c"].get(fn)
            if ch is None:
                ch = {"n": fn, "v": 0, "self": 0, "c": {}}
                cur["c"][fn] = ch
            ch["v"] += val
            cur = ch
        cur["self"] += val

    total_v = root["v"]
    min_val = (total_v * max(0.0, min_pct) / 100.0) if total_v > 0 else 0.0

    # Layout rectangles: (x_frac, w_frac, depth, name, val, self_val)
    rects: list[tuple[float, float, int, str, int, int]] = []
    max_depth = 1

    def layout(node: dict[str, Any], x0: float, depth: int) -> None:
        nonlocal max_depth
        if depth + 1 > max_depth:
            max_depth = depth + 1
        w_frac = (node["v"] / total_v) if total_v > 0 else 1.0
        rects.append((x0, w_frac, depth, node["n"], node["v"], node["self"]))
        cx = x0
        for ch in sorted(node["c"].values(), key=lambda k: (-k["v"], k["n"])):
            if ch["v"] < min_val:
                continue
            layout(ch, cx, depth + 1)
            cx += ch["v"] / total_v

    if total_v > 0:
        layout(root, 0.0, 0)

    W = max(600, int(width))
    pad_x = 12
    plot_w = W - 2 * pad_x
    hdr_h = 62
    row_h = 19
    ftr_h = 34
    H = hdr_h + max(max_depth, 4) * row_h + ftr_h + 12

    kind_title = {"lua": "Lua + JIT CPU", "zones": "Native C++ & Lua Zones", "alloc": "Sampled Lua Allocations"}[kind]
    if title:
        main_title = title
    else:
        pnames = " + ".join(p.display_name for p in profs[:3])
        if len(profs) > 3:
            pnames += f" (+{len(profs) - 3})"
        main_title = f"StarveJIT Flamegraph — {kind_title} ({pnames})"

    sub_parts = [f"Total: {_fmt_fg_unit(total_v, kind, sample_us)}", f"Frames rendered: {len(rects):,}"]
    if start_ms is not None or end_ms is not None:
        s_txt = f"{start_ms:.0f}" if start_ms is not None else "0"
        e_txt = f"{end_ms:.0f}" if end_ms is not None else "end"
        sub_parts.append(f"Window: {s_txt}..{e_txt}ms")
    if alloc_type:
        sub_parts.append(f"Type: {alloc_type}")
    if vm_states:
        sub_parts.append(f"VM: {','.join(sorted(vm_states))}")
    if exclude_vm:
        sub_parts.append(f"Exclude VM: {','.join(sorted(exclude_vm))}")
    subtitle = " | ".join(sub_parts)

    _RE_XML_BAD = re.compile(r"[\x00-\x08\x0b\x0c\x0e-\x1f\x7f]")

    def xesc(s: str) -> str:
        clean = _RE_XML_BAD.sub("?", s).replace("\n", " ").replace("\r", " ").replace("\t", " ")
        return html_mod.escape(clean, quote=True)

    svg: list[str] = []
    svg.append('<?xml version="1.0" encoding="UTF-8" standalone="no"?>')
    svg.append(
        f'<svg version="1.1" width="{W}" height="{H}" viewBox="0 0 {W} {H}" '
        f'xmlns="http://www.w3.org/2000/svg">'
    )
    svg.append("<style>")
    svg.append(
        "text{font-family:-apple-system,BlinkMacSystemFont,'Segoe UI',Roboto,monospace;}"
        ".f{cursor:pointer;}"
        ".f rect{stroke:#0d1117;stroke-width:0.6;rx:2;ry:2;}"
        ".f:hover rect{stroke:#e6edf3;stroke-width:1.2;}"
        ".btn{cursor:pointer;}"
        ".btn rect{fill:#21262d;stroke:#30363d;stroke-width:1;rx:4;ry:4;}"
        ".btn:hover rect{fill:#30363d;stroke:#58a6ff;}"
    )
    svg.append("</style>")
    svg.append(f'<rect x="0" y="0" width="{W}" height="{H}" fill="#0d1117"/>')
    svg.append(
        f'<text x="{pad_x}" y="24" fill="#58a6ff" font-size="15" font-weight="700">{xesc(main_title)}</text>'
    )
    svg.append(
        f'<text x="{pad_x}" y="44" fill="#8b949e" font-size="11">{xesc(subtitle)}</text>'
    )
    # Interactive buttons
    bx_reset = W - pad_x - 210
    bx_search = W - pad_x - 102
    svg.append(
        f'<g class="btn" id="btn-reset" onclick="resetZoom()">'
        f'<rect x="{bx_reset}" y="12" width="98" height="24"/>'
        f'<text x="{bx_reset + 49}" y="28" fill="#e6edf3" font-size="11" text-anchor="middle">Reset Zoom</text></g>'
    )
    svg.append(
        f'<g class="btn" id="btn-search" onclick="promptSearch()">'
        f'<rect x="{bx_search}" y="12" width="102" height="24"/>'
        f'<text x="{bx_search + 51}" y="28" fill="#e6edf3" font-size="11" text-anchor="middle">Search (Ctrl+F)</text></g>'
    )
    svg.append(f'<g id="frames" data-total="{total_v}" data-plot-w="{plot_w}" data-pad-x="{pad_x}">')

    if total_v == 0:
        svg.append(
            f'<text x="{W // 2}" y="{hdr_h + 40}" fill="#8b949e" font-size="13" text-anchor="middle">'
            f'No {xesc(kind)} data matched the selected filters.</text>'
        )
    else:
        for x_frac, w_frac, depth, name, val, self_v in rects:
            rx = pad_x + x_frac * plot_w
            rw = max(0.6, w_frac * plot_w)
            if icicle:
                ry = hdr_h + depth * row_h
            else:
                ry = hdr_h + (max_depth - 1 - depth) * row_h
            pct = (val * 100.0 / total_v) if total_v else 0.0
            spct = (self_v * 100.0 / total_v) if total_v else 0.0
            fill = _svg_frame_color(name, kind)
            val_s = _fmt_fg_unit(val, kind, sample_us)
            self_s = _fmt_fg_unit(self_v, kind, sample_us)
            tip = f"{name} — Total: {val_s} ({pct:.2f}%), Self: {self_s} ({spct:.2f}%)"
            max_chars = int((rw - 6) / 6.7)
            lbl = ""
            if max_chars >= 3:
                lbl = name if len(name) <= max_chars else (name[:max_chars - 2] + "..")
            svg.append(
                f'<g class="f" data-x="{x_frac:.10f}" data-w="{w_frac:.10f}" data-d="{depth}" '
                f'data-v="{val}" data-n="{xesc(name)}" data-tip="{xesc(tip)}" data-fill="{fill}">'
                f'<title>{xesc(tip)}</title>'
                f'<rect x="{rx:.2f}" y="{ry}" width="{rw:.2f}" height="{row_h - 1}" fill="{fill}"/>'
                f'<text x="{rx + 3:.2f}" y="{ry + 13}" fill="#f0f6fc" font-size="11">{xesc(lbl)}</text></g>'
            )

    svg.append("</g>")
    fy = H - 12
    svg.append(
        f'<text id="details" x="{pad_x}" y="{fy}" fill="#e6edf3" font-size="12">'
        f'Hover a frame for details, click to zoom, Ctrl+F to search.</text>'
    )
    svg.append(
        f'<text id="matched" x="{W - pad_x}" y="{fy}" fill="#fde047" font-size="12" text-anchor="end"></text>'
    )
    svg.append(r"""<script type="application/ecmascript"><![CDATA[
(function(){
  var g = document.getElementById("frames");
  var details = document.getElementById("details");
  var matched = document.getElementById("matched");
  if(!g) return;
  var total = parseFloat(g.getAttribute("data-total")) || 1;
  var plotW = parseFloat(g.getAttribute("data-plot-w")) || 1000;
  var padX = parseFloat(g.getAttribute("data-pad-x")) || 12;
  var nodes = Array.prototype.slice.call(g.querySelectorAll("g.f"));
  var searchRe = null;

  function fitLabel(textEl, name, rw){
    var mc = Math.floor((rw - 6) / 6.7);
    if(mc < 3){ textEl.textContent = ""; return; }
    textEl.textContent = (name.length <= mc) ? name : (name.slice(0, mc - 2) + "..");
  }

  function zoomTo(zNode){
    var zx = zNode ? parseFloat(zNode.getAttribute("data-x")) : 0;
    var zw = zNode ? parseFloat(zNode.getAttribute("data-w")) : 1;
    var zd = zNode ? parseInt(zNode.getAttribute("data-d"), 10) : -1;
    if(zw <= 0) zw = 1;
    for(var i = 0; i < nodes.length; i++){
      var nd = nodes[i];
      var nx = parseFloat(nd.getAttribute("data-x"));
      var nw = parseFloat(nd.getAttribute("data-w"));
      var ndp = parseInt(nd.getAttribute("data-d"), 10);
      var rect = nd.querySelector("rect");
      var txt = nd.querySelector("text");
      var nm = nd.getAttribute("data-n");
      var eps = 1e-7;
      if(ndp < zd){
        if(nx <= zx + eps && nx + nw >= zx + zw - eps){
          nd.style.display = "";
          nd.style.opacity = "0.45";
          rect.setAttribute("x", padX.toFixed(2));
          rect.setAttribute("width", plotW.toFixed(2));
          txt.setAttribute("x", (padX + 3).toFixed(2));
          fitLabel(txt, nm, plotW);
        } else {
          nd.style.display = "none";
        }
      } else {
        if(nx + nw <= zx + eps || nx >= zx + zw - eps){
          nd.style.display = "none";
        } else {
          nd.style.display = "";
          nd.style.opacity = "1";
          var sx = Math.max(0, (nx - zx) / zw);
          var ex = Math.min(1, (nx + nw - zx) / zw);
          var rx = padX + sx * plotW;
          var rw = Math.max(0.6, (ex - sx) * plotW);
          rect.setAttribute("x", rx.toFixed(2));
          rect.setAttribute("width", rw.toFixed(2));
          txt.setAttribute("x", (rx + 3).toFixed(2));
          fitLabel(txt, nm, rw);
        }
      }
    }
  }

  function applySearch(q){
    searchRe = null;
    if(q){
      try { searchRe = new RegExp(q, "i"); } catch(e) { searchRe = null; }
    }
    var intervals = [];
    for(var i = 0; i < nodes.length; i++){
      var nd = nodes[i];
      var rect = nd.querySelector("rect");
      var txt = nd.querySelector("text");
      var nm = nd.getAttribute("data-n");
      var orig = nd.getAttribute("data-fill");
      var hit = searchRe ? searchRe.test(nm) : (q ? nm.toLowerCase().indexOf(q.toLowerCase()) >= 0 : false);
      if(q && hit){
        rect.setAttribute("fill", "#eab308");
        txt.setAttribute("fill", "#0d1117");
        var x = parseFloat(nd.getAttribute("data-x"));
        var w = parseFloat(nd.getAttribute("data-w"));
        intervals.push([x, x + w]);
      } else {
        rect.setAttribute("fill", orig);
        txt.setAttribute("fill", "#f0f6fc");
      }
    }
    if(!q){ matched.textContent = ""; return; }
    intervals.sort(function(a,b){ return a[0] - b[0]; });
    var covered = 0, curS = -1, curE = -1;
    for(var j = 0; j < intervals.length; j++){
      var a = intervals[j][0], b = intervals[j][1];
      if(a > curE){ if(curE > curS) covered += (curE - curS); curS = a; curE = b; }
      else if(b > curE){ curE = b; }
    }
    if(curE > curS) covered += (curE - curS);
    matched.textContent = "Matched: " + (covered * 100).toFixed(2) + "% (" + q + ")";
  }

  for(var i = 0; i < nodes.length; i++){
    (function(nd){
      nd.addEventListener("mouseenter", function(){ details.textContent = nd.getAttribute("data-tip") || ""; });
      nd.addEventListener("click", function(){ zoomTo(nd); });
    })(nodes[i]);
  }
  window.resetZoom = function(){ zoomTo(null); };
  window.promptSearch = function(){
    var q = window.prompt("Highlight frames matching regex or substring (empty clears):", "");
    if(q !== null) applySearch(q.trim());
  };
  window.addEventListener("keydown", function(e){
    if((e.ctrlKey || e.metaKey) && (e.key === "f" || e.key === "F")){
      e.preventDefault();
      window.promptSearch();
    } else if(e.key === "Escape"){
      applySearch("");
      zoomTo(null);
    }
  });
})();
]]></script>""")
    svg.append("</svg>\n")

    out_p = Path(out_path)
    out_p.parent.mkdir(parents=True, exist_ok=True)
    out_p.write_text("\n".join(svg), encoding="utf-8")
    return {"frames": len(rects), "total": total_v, "kind": kind}


# ---- Speedscope Flamegraph JSON Exporter ----------------------------------

def export_speedscope(prof: ProfileData, out_path: str | Path, include_alloc: bool = False) -> dict[str, int]:
    frame_index: dict[str, int] = {}
    frames_list: list[dict[str, Any]] = []

    def intern_frame(name: str) -> int:
        idx = frame_index.get(name)
        if idx is None:
            idx = len(frames_list)
            frame_index[name] = idx
            frames_list.append({"name": name})
        return idx

    profiles: list[dict[str, Any]] = []

    # Profile 1: Sampled Lua + JIT Call Stacks
    if prof.samples:
        ss_samples = []
        ss_weights = []
        step_us = max(prof.sample_interval_us, 1)
        for sp in prof.samples:
            if not sp.frames:
                continue
            ss_samples.append([intern_frame(prof.s(fid) or "<unknown>") for fid in sp.frames])
            ss_weights.append(sp.weight * step_us)
        if ss_samples:
            profiles.append({
                "type": "sampled",
                "name": f"Lua + JIT Call Stacks ({prof.display_name})",
                "unit": "microseconds",
                "startValue": 0,
                "endValue": sum(ss_weights),
                "samples": ss_samples,
                "weights": ss_weights,
            })

    # Profile 2: Main-thread Native C++ & Lua Zones (evented O/C)
    main_th = next((th for th in prof.threads if th.is_main), None)
    if main_th:
        zone_evs = [e for e in main_th.events if e.kind == 1 and e.dur_ns > 0]
        if zone_evs:
            # Build strictly well-nested O/C stream from non-overlapping interval tree
            zone_evs.sort(key=lambda e: (e.ts_ns, -e.dur_ns, e.depth))
            oc: list[dict[str, Any]] = []
            active_stack: list[tuple[int, int]] = []  # (end_ns, frame_idx)
            for ev in zone_evs:
                start_ns = ev.ts_ns
                end_ns = ev.ts_ns + ev.dur_ns
                while active_stack and active_stack[-1][0] <= start_ns:
                    a_end, a_fid = active_stack.pop()
                    oc.append({"type": "C", "frame": a_fid, "at": round(a_end / 1000.0, 3)})
                if active_stack and end_ns > active_stack[-1][0]:
                    end_ns = active_stack[-1][0]
                if end_ns <= start_ns:
                    continue
                fid = intern_frame(prof.s(ev.name_id) or "<zone>")
                oc.append({"type": "O", "frame": fid, "at": round(start_ns / 1000.0, 3)})
                active_stack.append((end_ns, fid))
            while active_stack:
                a_end, a_fid = active_stack.pop()
                oc.append({"type": "C", "frame": a_fid, "at": round(a_end / 1000.0, 3)})
            if oc:
                profiles.append({
                    "type": "evented",
                    "name": f"Native C++ & Lua Zones ({prof.display_name})",
                    "unit": "microseconds",
                    "startValue": oc[0]["at"],
                    "endValue": oc[-1]["at"],
                    "events": oc,
                })

    # Optional Profile 3: Sampled Lua Allocations (bytes)
    if include_alloc and prof.alloc_samples:
        al_samples = []
        al_weights = []
        for asmp in prof.alloc_samples:
            if not asmp.frames:
                continue
            al_samples.append([intern_frame(prof.s(fid) or "<unknown>") for fid in asmp.frames])
            al_weights.append(asmp.bytes)
        if al_samples:
            profiles.append({
                "type": "sampled",
                "name": f"Lua Allocations ({prof.display_name})",
                "unit": "bytes",
                "startValue": 0,
                "endValue": sum(al_weights),
                "samples": al_samples,
                "weights": al_weights,
            })

    doc = {
        "$schema": "https://www.speedscope.app/file-format-schema.json",
        "version": "0.0.1",
        "shared": {"frames": frames_list},
        "profiles": profiles,
        "name": f"StarveJIT Profile — {prof.display_name}",
        "exporter": "StarveJIT SJProf 2.0",
    }
    Path(out_path).parent.mkdir(parents=True, exist_ok=True)
    with open(out_path, "w", encoding="utf-8") as fp:
        json.dump(doc, fp, separators=(",", ":"))
    return {"profiles": len(profiles), "frames": len(frames_list)}


# ---- Self-Contained Interactive HTML5 Profiler UI -------------------------

def _build_flame_tree(collapsed: dict[tuple[str, ...], int], limit_children: int = 80) -> dict[str, Any]:
    root: dict[str, Any] = {"n": "root", "v": 0, "c": {}}
    for stack, w in collapsed.items():
        root["v"] += w
        cur = root
        for fn in stack:
            ch = cur["c"].get(fn)
            if ch is None:
                ch = {"n": fn, "v": 0, "c": {}}
                cur["c"][fn] = ch
            ch["v"] += w
            cur = ch

    def pack(node: dict[str, Any]) -> dict[str, Any]:
        kids = sorted(node["c"].values(), key=lambda x: -x["v"])[:limit_children]
        out: dict[str, Any] = {"n": node["n"], "v": node["v"]}
        if kids:
            out["c"] = [pack(k) for k in kids]
        return out

    return pack(root)


def export_html(profs: list[ProfileData], out_path: str | Path, max_timeline_events: int = 45000) -> None:
    valid_rt = [p.start_realtime_ns for p in profs if p.start_realtime_ns > 0]
    epoch_ns = min(valid_rt) if valid_rt else 0

    payload_profs = []
    for p in profs:
        base_off_ms = ((p.start_realtime_ns - epoch_ns) / 1e6) if (epoch_ns and p.start_realtime_ns >= epoch_ns) else 0.0
        if base_off_ms > 3_600_000.0:
            base_off_ms = 0.0

        fr = analyze_frames(p, top_spikes=12)
        sa = analyze_samples(p)
        aa = analyze_allocs(p)
        zones = merge_zone_stats(p)
        zones.sort(key=lambda z: -z["self_wall_ns"])

        # Prepare compact timeline tracks (downsample ultra-short inner events if needed)
        total_raw = sum(len(th.events) for th in p.threads)
        min_dur_ns = 0
        if total_raw > max_timeline_events:
            durs = sorted(e.dur_ns for th in p.threads for e in th.events if e.kind == 1)
            if len(durs) > max_timeline_events:
                min_dur_ns = durs[len(durs) - max_timeline_events]

        str_table: list[str] = []
        str_idx: dict[str, int] = {}

        def si(s: str) -> int:
            idx = str_idx.get(s)
            if idx is None:
                idx = len(str_table)
                str_idx[s] = idx
                str_table.append(s)
            return idx

        tracks = []
        for th in p.threads:
            evs = []
            max_d = 0
            for e in th.events:
                if e.kind == 1:
                    if e.dur_ns < min_dur_ns and e.depth > 1:
                        continue
                    if e.depth > max_d:
                        max_d = e.depth
                    # [ts_ms, dur_ms, cpu_ms, depth, cat, name_idx, detail_idx]
                    evs.append([
                        round(base_off_ms + e.ts_ns / 1e6, 3),
                        round(e.dur_ns / 1e6, 3),
                        round(e.cpu_ns / 1e6, 3),
                        e.depth,
                        e.cat,
                        si(p.s(e.name_id)),
                        si(p.s(e.arg_id)) if e.arg_id else -1,
                    ])
            tracks.append({
                "name": "Main/Sim" if th.is_main else th.name,
                "is_main": th.is_main,
                "tid": th.tid,
                "max_depth": max_d + 1,
                "events": evs,
            })

        # Independent JIT:record virtual track in HTML timeline (zero overlap with Main/Sim!)
        if p.rec_spans:
            rec_evs = []
            for rs in p.rec_spans[:max_timeline_events]:
                rname = REC_OUTCOME_NAMES[rs.outcome] if 0 <= rs.outcome < len(REC_OUTCOME_NAMES) else "JIT:record"
                det_parts = [p.s(rs.loc_str_id)]
                if rs.reason_str_id:
                    det_parts.append(f"reason={p.s(rs.reason_str_id)}")
                det_parts.append(f"work={rs.work_ns/1e6:.3f}ms ir={rs.nins} snap={rs.nsnap} bc={rs.bc_count}")
                rec_evs.append([
                    round(base_off_ms + rs.ts_ns / 1e6, 3),
                    round(max(rs.dur_ns, 1000) / 1e6, 3),
                    round(rs.work_ns / 1e6, 3),
                    0,
                    3,
                    si(rname),
                    si(" | ".join(det_parts)),
                ])
            tracks.append({
                "name": "JIT:record",
                "is_main": False,
                "tid": VIRTUAL_TID_JIT_RECORD,
                "max_depth": 1,
                "events": rec_evs,
            })

        sm = p.summary
        dur_ms = p.duration_wall_ns / 1e6
        cpu_ms = p.duration_cpu_ns / 1e6
        dts_ms = fr.pop("frame_dts_ms", [])
        gaps_ms = fr.pop("frame_gaps_ms", [])
        payload_profs.append({
            "name": p.display_name,
            "os": "Win64/Proton" if p.is_windows else "Linux x64",
            "coarse_cpu": p.coarse_cpu,
            "pid": p.pid,
            "jit_enabled": p.jit_enabled,
            "base_off_ms": round(base_off_ms, 3),
            "dur_ms": round(dur_ms, 2),
            "cpu_ms": round(cpu_ms, 2),
            "cpu_pct": round((cpu_ms * 100.0 / dur_ms) if dur_ms else 0.0, 1),
            "sample_us": p.sample_interval_us,
            "sample_mode": p.sample_mode,
            "num_samples": len(p.samples),
            "dropped_events": sum(th.dropped_events for th in p.threads),
            "vm_ticks": sm["async_vm_ticks"],
            "gc": {
                "total_ms": round(sm["gc_total_wall_ns"] / 1e6, 2),
                "minor_count": sm["gc_minor_count"],
                "minor_ms": round(sm["gc_minor_wall_ns"] / 1e6, 2),
                "minor_max_ms": round(sm["gc_minor_max_ns"] / 1e6, 2),
                "minor_freed_kb": round(sm["gc_minor_freed"] / 1024.0, 1),
                "minor_nursery_scanned": sm.get("gc_minor_nursery_scanned", 0),
                "minor_remset_scanned": sm.get("gc_minor_remset_scanned", 0),
                "minor_promoted_kb": round(sm.get("gc_minor_promoted_bytes", 0) / 1024.0, 1),
                "minor_freed_exact_kb": round(sm.get("gc_minor_freed_bytes", 0) / 1024.0, 1),
                "major_step_count": sm["gc_major_step_count"],
                "major_step_ms": round(sm["gc_major_step_wall_ns"] / 1e6, 2),
                "atomic_count": sm["gc_atomic_count"],
                "atomic_ms": round(sm["gc_atomic_wall_ns"] / 1e6, 2),
                "atomic_max_ms": round(sm["gc_atomic_max_ns"] / 1e6, 2),
                "full_count": sm["gc_full_count"],
                "full_ms": round(sm["gc_full_wall_ns"] / 1e6, 2),
                "start_kb": round(sm["gc_start_bytes"] / 1024.0, 1),
                "peak_kb": round(sm["gc_peak_bytes"] / 1024.0, 1),
                "end_kb": round(sm["gc_end_bytes"] / 1024.0, 1),
            },
            "jit": {
                "compiles": sm["jit_compiles"],
                "side_traces": sm["jit_side_traces"],
                "compile_ms": round(sm["jit_compile_wall_ns"] / 1e6, 2),
                "compile_max_ms": round(sm["jit_compile_max_ns"] / 1e6, 2),
                "aborts": sm["jit_aborts"],
                "flushes": sm["jit_flushes"],
                "evicts": sm["jit_evicts"],
                "evicted_traces": sm["jit_evicted_traces"],
                "evicted_mcode_kb": round(sm["jit_evicted_mcode_bytes"] / 1024.0, 1),
                "total_exits": sm["jit_total_exits"],
                "active_traces": sm["jit_active_traces"],
                "rec_ok_count": sm.get("jit_rec_ok_count", 0),
                "rec_ok_work_ms": round(sm.get("jit_rec_ok_work_ns", 0) / 1e6, 2),
                "rec_abort_count": sm.get("jit_rec_abort_count", 0),
                "rec_abort_ms": round(sm.get("jit_rec_abort_wall_ns", 0) / 1e6, 2),
                "rec_abort_work_ms": round(sm.get("jit_rec_abort_work_ns", 0) / 1e6, 2),
                "rec_retries": sm.get("jit_rec_retries", 0),
                "pic_armed": sm.get("jit_pic_armed", 0),
                "pic_promoted": sm.get("jit_pic_promoted", 0),
                "pic_full_exits": sm.get("jit_pic_full_exits", 0),
                "pic_miss_exits": sm.get("jit_pic_miss_exits", 0),
                "evict_attempts": sm.get("jit_evict_attempts", 0),
                "evict_failures": sm.get("jit_evict_failures", 0),
                "evict_blk_exitstub": sm.get("jit_evict_blk_exitstub", 0),
                "evict_blk_pinned": sm.get("jit_evict_blk_pinned", 0),
                "evict_blk_pic_stub": sm.get("jit_evict_blk_pic_stub", 0),
                "evict_blk_cross_link": sm.get("jit_evict_blk_cross_link", 0),
            },
            "alloc": {
                "interval_bytes": aa["interval_bytes"],
                "total_kb": round(aa["total_bytes"] / 1024.0, 1),
                "samples": aa["total_samples"],
                "by_type": [
                    {"type": t["type"], "kb": round(t["kb"], 1), "pct": round(t["pct"], 1), "samples": t["samples"]}
                    for t in aa["by_type"]
                ],
                "hot_sites": [
                    {
                        "name": s["name"], "kb": round(s["kb"], 1), "pct": round(s["pct"], 1),
                        "samples": s["samples"], "dom_type": s["dom_type"],
                    }
                    for s in aa["hot_sites"][:80]
                ],
            },
            "frame_stats": fr,
            "frames": [
                [
                    round(base_off_ms + f.ts_ns / 1e6, 2),
                    round(f.wall_ns / 1e6, 3),
                    round(f.cpu_ns / 1e6, 3),
                    round(f.lua_wall_ns / 1e6, 3),
                    round(f.gc_wall_ns / 1e6, 3),
                    round(f.jit_wall_ns / 1e6, 3),
                    round(f.heap_bytes / 1024.0, 1),
                    round(f.mcode_bytes / 1024.0, 1),
                    f.active_traces,
                    f.compiles,
                    f.aborts,
                    f.flushes,
                    f.texits,
                    dts_ms[idx] if idx < len(dts_ms) else round(f.wall_ns / 1e6, 3),
                    gaps_ms[idx] if idx < len(gaps_ms) else 0.0,
                ]
                for idx, f in enumerate(p.frames)
            ],
            "zones": [
                {
                    "name": z["name"],
                    "cat": z["cat"],
                    "threads": ", ".join(z["threads"]),
                    "calls": z["calls"],
                    "total_ms": round(z["total_wall_ns"] / 1e6, 3),
                    "self_ms": round(z["self_wall_ns"] / 1e6, 3),
                    "self_pct": round((z["self_wall_ns"] / 1e6) * 100.0 / dur_ms, 2) if dur_ms else 0.0,
                    "cpu_ms": None if p.coarse_cpu else round(z["total_cpu_ns"] / 1e6, 3),
                    "cpu_ratio": None if p.coarse_cpu else round((z["total_cpu_ns"] * 100.0 / z["total_wall_ns"]) if z["total_wall_ns"] else 100.0, 1),
                    "avg_us": round((z["total_wall_ns"] / z["calls"]) / 1000.0, 2) if z["calls"] else 0.0,
                    "max_ms": round(z["max_wall_ns"] / 1e6, 3),
                }
                for z in zones[:250]
            ],
            "hot_lua": sa["hot_funcs"][:150],
            "modules": sa["by_module"][:120],
            "flame": _build_flame_tree(sa["collapsed_stacks"]),
            "traces": [
                {
                    "tr": t.traceno,
                    "hits": t.timer_hits,
                    "exits": t.total_exits,
                    "nins": t.nins,
                    "mc": t.szmcode,
                    "link": TRLINK_NAMES.get(t.linktype, str(t.linktype)),
                    "pic": t.pic_hub,
                    "loc": p.s(t.loc_str_id),
                }
                for t in sorted(p.traces.values(), key=lambda x: (-x.timer_hits, -x.total_exits))[:80]
                if t.timer_hits > 0 or t.total_exits > 0
            ],
            "aborts": [
                {
                    "count": a.count, "reason": p.s(a.reason_str_id), "loc": p.s(a.loc_str_id),
                    "work_ms": round(a.wasted_work_ns / 1e6, 2), "ir": a.wasted_ir, "retries": a.retries,
                }
                for a in sorted(p.aborts, key=lambda x: -x.count)[:80]
            ],
            "texits": [
                {
                    "count": te.count, "tr": te.traceno, "ex": te.exitno,
                    "state": EXIT_STATE_NAMES[te.exit_state] if 0 <= te.exit_state < len(EXIT_STATE_NAMES) else "",
                    "pic": te.pic_count,
                    "keys": te.distinct_keys,
                    "last_abort": p.s(te.last_abort_reason_id) if te.last_abort_reason_id else "",
                    "loc": p.s(te.snap_loc_str_id) or (p.s(p.traces[te.traceno].loc_str_id) if te.traceno in p.traces else ""),
                }
                for te in sorted(p.texits, key=lambda x: -x.count)[:80]
            ],
            "async_zones": [
                {"name": p.s(az.zone_str_id) or "(no zone)", "vm": VM_BUCKETS[az.vm_bucket], "ticks": az.ticks}
                for az in sorted(p.async_zones, key=lambda x: -x.ticks)[:40]
            ],
            "tl_strings": str_table,
            "tracks": tracks,
        })

    data_json = (
        json.dumps({"profiles": payload_profs, "vm_buckets": VM_BUCKETS}, separators=(",", ":"), allow_nan=False)
        .replace("</", "<\\/")
        .replace("\u2028", "\\u2028")
        .replace("\u2029", "\\u2029")
    )
    title = html_mod.escape(" & ".join(p.display_name for p in profs))

    html_text = _HTML_TEMPLATE.replace("__TITLE__", title).replace("__DATA_JSON__", data_json)
    Path(out_path).parent.mkdir(parents=True, exist_ok=True)
    Path(out_path).write_text(html_text, encoding="utf-8")


_HTML_TEMPLATE = r"""<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8"/>
<meta name="viewport" content="width=device-width,initial-scale=1"/>
<title>StarveJIT Profiler — __TITLE__</title>
<style>
:root{--bg:#0d1117;--panel:#161b22;--border:#30363d;--text:#e6edf3;--muted:#8b949e;--accent:#58a6ff;--green:#3fb950;--yellow:#d29922;--red:#f85149;--purple:#a371f7;--cyan:#39c5cf;}
*{box-sizing:border-box;margin:0;padding:0}
body{background:var(--bg);color:var(--text);font:13px/1.45 -apple-system,BlinkMacSystemFont,"Segoe UI",Roboto,monospace;padding:16px}
header{display:flex;flex-wrap:wrap;align-items:center;justify-content:space-between;gap:12px;border-bottom:1px solid var(--border);padding-bottom:12px;margin-bottom:14px}
h1{font-size:18px;font-weight:700;color:var(--accent)}
.tabs,.pselect{display:flex;gap:6px;flex-wrap:wrap}
button{background:var(--panel);color:var(--text);border:1px solid var(--border);padding:6px 12px;border-radius:6px;cursor:pointer;font:inherit}
button:hover{border-color:var(--accent)}
button.active{background:var(--accent);color:#0d1117;border-color:var(--accent);font-weight:700}
.kpis{display:grid;grid-template-columns:repeat(auto-fit,minmax(160px,1fr));gap:10px;margin-bottom:14px}
.kpi{background:var(--panel);border:1px solid var(--border);border-radius:8px;padding:10px 12px}
.kpi .lbl{color:var(--muted);font-size:11px;text-transform:uppercase;letter-spacing:.4px}
.kpi .val{font-size:20px;font-weight:700;margin-top:2px}
.kpi .sub{color:var(--muted);font-size:11px;margin-top:2px}
.card{background:var(--panel);border:1px solid var(--border);border-radius:8px;padding:12px;margin-bottom:14px}
.card h2{font-size:14px;margin-bottom:8px;color:var(--text);display:flex;justify-content:space-between;align-items:center}
.bar-row{display:flex;height:20px;border-radius:4px;overflow:hidden;margin:6px 0;background:#21262d}
.legend{display:flex;flex-wrap:wrap;gap:12px;font-size:11px;color:var(--muted);margin-top:4px}
.dot{display:inline-block;width:10px;height:10px;border-radius:2px;margin-right:4px;vertical-align:middle}
canvas{width:100%;display:block;border-radius:4px;background:#0a0e14;cursor:crosshair}
.controls{display:flex;gap:8px;align-items:center;flex-wrap:wrap;margin-bottom:8px}
input[type=text]{background:#0a0e14;color:var(--text);border:1px solid var(--border);border-radius:6px;padding:5px 10px;font:inherit;min-width:220px}
table{width:100%;border-collapse:collapse;font-size:12px}
th,td{padding:5px 8px;border-bottom:1px solid #21262d;text-align:left;white-space:nowrap}
th{color:var(--muted);cursor:pointer;user-select:none;position:sticky;top:0;background:var(--panel)}
th:hover{color:var(--accent)}
td.num,th.num{text-align:right;font-variant-numeric:tabular-nums}
tr:hover td{background:#1c2330}
.warn{color:var(--yellow);font-weight:700}
.bad{color:var(--red);font-weight:700}
.good{color:var(--green)}
.tbl-wrap{max-height:520px;overflow:auto}
.tl-wrap{max-height:680px;overflow-y:auto;border-radius:4px}
#tooltip{position:fixed;pointer-events:none;background:#0b1018ee;border:1px solid var(--accent);border-radius:6px;padding:8px 10px;font-size:12px;z-index:99;display:none;max-width:480px;word-break:break-word;box-shadow:0 6px 24px #000a}
.hidden{display:none}
.grid2{display:grid;grid-template-columns:1fr 1fr;gap:14px}
@media(max-width:960px){.grid2{grid-template-columns:1fr}}
</style>
</head>
<body>
<header>
  <div>
    <h1>StarveJIT Advanced Profiler</h1>
    <div id="subtitle" style="color:var(--muted);font-size:12px"></div>
  </div>
  <div class="pselect" id="pselect"></div>
  <div class="tabs" id="tabs">
    <button class="active" data-tab="overview">Overview & Spikes</button>
    <button data-tab="timeline">Timeline</button>
    <button data-tab="flame">Flamegraph</button>
    <button data-tab="zones">Zones</button>
    <button data-tab="hotlua">Lua & JIT / GC</button>
  </div>
</header>

<div id="tab-overview">
  <div class="kpis" id="kpis"></div>
  <div class="card">
    <h2>VM State & Engine Wall-Clock Breakdown (Async Timer)</h2>
    <div class="bar-row" id="vm-bar"></div>
    <div class="legend" id="vm-legend"></div>
  </div>
  <div class="card">
    <h2>
      <span>Frame MSPT & Cadence Timeline</span>
      <span style="display:flex;gap:8px;align-items:center">
        <button id="fr-mode" style="padding:3px 9px;font-size:11px">Mode: Update MSPT</button>
        <span style="font-size:11px;color:var(--muted)">Click any bar to inspect spike</span>
      </span>
    </h2>
    <canvas id="cv-frames" height="190"></canvas>
    <div id="spike-detail" style="margin-top:8px;font-size:12px;color:var(--muted)"></div>
  </div>
  <div class="card">
    <h2>Top Worst Spike Frames (Update + Correlated Zones & Lua Stacks)</h2>
    <div class="tbl-wrap"><table id="tbl-spikes"></table></div>
  </div>
  <div class="grid2">
    <div class="card">
      <h2>Worst Inter-Frame Stalls (&gt;33.3ms Outside Update)</h2>
      <div class="tbl-wrap"><table id="tbl-gaps"></table></div>
    </div>
    <div class="card">
      <h2>Async Active Zones (Wall Stall Detector)</h2>
      <div class="tbl-wrap"><table id="tbl-azones"></table></div>
    </div>
  </div>
</div>

<div id="tab-timeline" class="hidden">
  <div class="card">
    <div class="controls">
      <input type="text" id="tl-search" placeholder="Highlight zone name..."/>
      <button id="tl-reset">Reset Zoom</button>
      <button id="tl-all">All Processes</button>
      <span id="tl-info" style="color:var(--muted);font-size:12px">Wheel = zoom, Drag = pan</span>
    </div>
    <div class="tl-wrap"><canvas id="cv-tl" height="520"></canvas></div>
  </div>
</div>

<div id="tab-flame" class="hidden">
  <div class="card">
    <div class="controls">
      <input type="text" id="fl-search" placeholder="Highlight Lua function / trace..."/>
      <button id="fl-reset">Reset Zoom</button>
      <span id="fl-info" style="color:var(--muted);font-size:12px">Click any frame to zoom in</span>
    </div>
    <canvas id="cv-flame" height="500"></canvas>
  </div>
</div>

<div id="tab-zones" class="hidden">
  <div class="card">
    <div class="controls"><input type="text" id="z-filter" placeholder="Filter zones..."/></div>
    <div class="tbl-wrap"><table id="tbl-zones"></table></div>
  </div>
</div>

<div id="tab-hotlua" class="hidden">
  <div class="card">
    <h2>Per-Mod / Per-Subsystem Lua Attribution</h2>
    <div class="controls"><input type="text" id="m-filter" placeholder="Filter mod, component, prefab, widget..."/></div>
    <div class="tbl-wrap"><table id="tbl-modules"></table></div>
  </div>
  <div class="grid2">
    <div class="card">
      <h2>Hot Sampled Lua / C / JIT Functions</h2>
      <div class="tbl-wrap"><table id="tbl-lua"></table></div>
    </div>
    <div class="card">
      <h2>Top JIT Aborts</h2>
      <div class="tbl-wrap"><table id="tbl-aborts"></table></div>
    </div>
  </div>
  <div class="grid2">
    <div class="card">
      <h2>Top Hot JIT Traces</h2>
      <div class="tbl-wrap"><table id="tbl-traces"></table></div>
    </div>
    <div class="card">
      <h2>Top Trace Exits &amp; SJPIC State</h2>
      <div class="tbl-wrap"><table id="tbl-texits"></table></div>
    </div>
  </div>
  <div class="grid2">
    <div class="card">
      <h2>Sampled Lua Allocations by Site</h2>
      <div class="tbl-wrap"><table id="tbl-alloc-sites"></table></div>
    </div>
    <div class="card">
      <h2>Sampled Lua Allocations by Object Type</h2>
      <div class="tbl-wrap"><table id="tbl-alloc-types"></table></div>
    </div>
  </div>
</div>

<div id="tooltip"></div>
<script>
const DATA = __DATA_JSON__;
const CAT_COLORS = ["#3b82f6","#10b981","#ef4444","#a855f7","#f59e0b","#06b6d4"];
const VM_COLORS = ["#3fb950","#d29922","#58a6ff","#f85149","#a371f7","#6e7681"];
let curIdx = 0, curTab = "overview", tlAllProcs = DATA.profiles.length > 1, frCadenceMode = false;
const tip = document.getElementById("tooltip");
function showTip(ev, html){ tip.innerHTML = html; tip.style.display = "block"; tip.style.left = Math.min(window.innerWidth-360, ev.clientX+14)+"px"; tip.style.top = Math.min(window.innerHeight-180, ev.clientY+14)+"px"; }
function hideTip(){ tip.style.display = "none"; }
function esc(s){ return String(s).replace(/[&<>"]/g, c => ({"&":"&amp;","<":"&lt;",">":"&gt;",'"':"&quot;"}[c])); }

// Process switcher
const psel = document.getElementById("pselect");
DATA.profiles.forEach((p, i) => {
  const b = document.createElement("button");
  b.textContent = p.name;
  if(i===0) b.className = "active";
  b.onclick = () => {
    curIdx = i;
    [...psel.children].forEach((c,j)=>c.classList.toggle("active",j===i));
    renderAll();
  };
  psel.appendChild(b);
});

// Tabs
document.querySelectorAll("#tabs button").forEach(b => {
  b.onclick = () => {
    curTab = b.dataset.tab;
    document.querySelectorAll("#tabs button").forEach(x => x.classList.toggle("active", x===b));
    ["overview","timeline","flame","zones","hotlua"].forEach(t => document.getElementById("tab-"+t).classList.toggle("hidden", t!==curTab));
    if(curTab==="timeline") renderTimeline();
    if(curTab==="flame") renderFlame();
    if(curTab==="overview") renderFramesChart();
  };
});

document.getElementById("fr-mode").onclick = () => {
  frCadenceMode = !frCadenceMode;
  document.getElementById("fr-mode").textContent = frCadenceMode ? "Mode: Cadence dt (Update + Gap)" : "Mode: Update MSPT";
  document.getElementById("fr-mode").classList.toggle("active", frCadenceMode);
  renderFramesChart();
};

function renderTable(el, cols, rows, defaultSortIdx, desc=true){
  let sIdx = defaultSortIdx, sDesc = desc;
  function draw(){
    const sorted = [...rows].sort((a,b)=>{
      const av = a[cols[sIdx].k], bv = b[cols[sIdx].k];
      if(av == null && bv == null) return 0;
      if(av == null) return 1;
      if(bv == null) return -1;
      if(typeof av === "number" && typeof bv === "number") return sDesc ? bv - av : av - bv;
      return sDesc ? String(bv).localeCompare(String(av)) : String(av).localeCompare(String(bv));
    });
    let h = "<thead><tr>" + cols.map((c,i)=>`<th class="${c.num?'num':''}" data-i="${i}">${esc(c.l)}${i===sIdx?(sDesc?' ▼':' ▲'):''}</th>`).join("") + "</tr></thead><tbody>";
    for(const r of sorted){
      h += "<tr>" + cols.map(c => `<td class="${c.num?'num':''} ${c.cls?c.cls(r):''}">${c.fmt?c.fmt(r[c.k],r):esc(r[c.k] == null ? "" : r[c.k])}</td>`).join("") + "</tr>";
    }
    h += "</tbody>";
    el.innerHTML = h;
    el.querySelectorAll("th").forEach(th => th.onclick = () => {
      const i = +th.dataset.i;
      if(sIdx===i) sDesc=!sDesc; else { sIdx=i; sDesc=!!cols[i].num; }
      draw();
    });
  }
  draw();
}

function renderOverview(){
  const p = DATA.profiles[curIdx];
  const cpuClockTag = p.coarse_cpu ? " | CPU Clock: Coarse 10ms (per-zone CPU n/a)" : "";
  document.getElementById("subtitle").textContent = `${p.os} | PID ${p.pid} | JIT ${p.jit_enabled?'ON':'OFF'} | Sample ${p.sample_us}us (${p.sample_mode}) | Dropped events: ${p.dropped_events}${cpuClockTag}`;
  const fs = p.frame_stats || {};
  const cad = fs.cadence || {};
  const kpis = [
    ["Wall / CPU", `${p.dur_ms.toFixed(1)} ms`, `CPU ${p.cpu_ms.toFixed(1)} ms (${p.cpu_pct}%)`],
    ["Update MSPT", fs.count ? `${fs.avg_ms.toFixed(2)} ms` : "n/a", fs.count ? `P95 ${fs.p95_ms.toFixed(1)} | Max ${fs.max_ms.toFixed(1)} ms` : "No frame zones"],
    ["Cadence / FPS", cad.intervals ? `${cad.fps_avg.toFixed(1)} FPS` : "n/a", cad.intervals ? `dt P95 ${cad.dt_p95_ms.toFixed(1)}ms | Max gap ${cad.gap_max_ms.toFixed(1)}ms` : "Need >=2 frames"],
    ["GC Total", `${p.gc.total_ms.toFixed(2)} ms`, `Minor ${p.gc.minor_count}x (max ${p.gc.minor_max_ms}ms) | Peak ${p.gc.peak_kb.toFixed(0)} KB`],
    ["JIT Compile", `${p.jit.compile_ms.toFixed(2)} ms`, `${p.jit.compiles} traces (${p.jit.aborts} aborts, ${p.jit.flushes} flush)`],
    ["Trace Exits", p.jit.total_exits.toLocaleString(), `Active ${p.jit.active_traces} | Evicted ${p.jit.evicted_traces}`],
    ["Lua Samples", p.num_samples.toLocaleString(), `${p.sample_us}us mode='${esc(p.sample_mode)}'`],
  ];
  document.getElementById("kpis").innerHTML = kpis.map(([l,v,s])=>`<div class="kpi"><div class="lbl">${esc(l)}</div><div class="val">${esc(v)}</div><div class="sub">${s}</div></div>`).join("");

  const tot = p.vm_ticks.reduce((a,b)=>a+b,0);
  const bar = document.getElementById("vm-bar"), leg = document.getElementById("vm-legend");
  if(tot > 0){
    bar.innerHTML = p.vm_ticks.map((v,i)=> v ? `<div style="width:${(v*100/tot).toFixed(2)}%;background:${VM_COLORS[i]}" title="${esc(DATA.vm_buckets[i])}: ${(v*100/tot).toFixed(1)}%"></div>` : "").join("");
    leg.innerHTML = p.vm_ticks.map((v,i)=> v ? `<span><span class="dot" style="background:${VM_COLORS[i]}"></span>${esc(DATA.vm_buckets[i])}: <b>${(v*100/tot).toFixed(1)}%</b> (${v})</span>` : "").join("");
  } else {
    bar.innerHTML = ""; leg.textContent = "No async timer samples collected.";
  }

  document.getElementById("spike-detail").textContent = "";
  renderFramesChart();
  renderTable(document.getElementById("tbl-spikes"), [
    {k:"frame_idx",l:"#",num:true},
    {k:"t_ms",l:"Time ms",num:true,fmt:v=>v.toFixed(1)},
    {k:"wall_ms",l:"Wall ms",num:true,fmt:v=>v.toFixed(2),cls:r=>r.wall_ms>=100?"bad":r.wall_ms>=33.3?"warn":""},
    {k:"cpu_ms",l:"CPU ms",num:true,fmt:v=>v==null?"n/a":(p.coarse_cpu?"~"+v.toFixed(1):v.toFixed(2))},
    {k:"wait_ms",l:"Wait ms",num:true,fmt:v=>v==null?"n/a":(p.coarse_cpu?"~"+v.toFixed(1):v.toFixed(2)),cls:r=>{
      if(r.wait_ms==null) return "";
      if(p.coarse_cpu) return (r.wall_ms>=50 && r.wait_ms>=30 && r.wait_ms>r.wall_ms*0.4)?"bad":"";
      return r.wait_ms>=20?"bad":"";
    }},
    {k:"lua_ms",l:"Lua ms",num:true,fmt:v=>v.toFixed(2)},
    {k:"gc_ms",l:"GC ms",num:true,fmt:v=>v.toFixed(2)},
    {k:"inside_zones",l:"Top Inside Zones",fmt:zs=>(zs||[]).slice(0,3).map(z=>`${esc(z.name)}=${z.wall_ms.toFixed(1)}ms`).join(", ")},
    {k:"top_lua",l:"Top Sampled Lua / C / JIT",fmt:(ls,r)=>{
      if(!ls || !ls.length) return `<span style="color:var(--muted)">—</span>`;
      return ls.slice(0,2).map(x=>`${esc(x.name)} (${x.pct.toFixed(0)}%)`).join(", ") + ` <span style="color:var(--muted)">[${r.sample_weight||0}]</span>`;
    }},
  ], fs.spikes || [], 2, true);

  renderTable(document.getElementById("tbl-gaps"), [
    {k:"after_frame",l:"Between",fmt:(v,r)=>`#${r.after_frame}->#${r.before_frame}`},
    {k:"t_start_ms",l:"Start ms",num:true,fmt:v=>v.toFixed(1)},
    {k:"gap_ms",l:"Gap ms",num:true,fmt:v=>v.toFixed(2),cls:r=>r.gap_ms>=100?"bad":r.gap_ms>=33.3?"warn":""},
    {k:"dt_ms",l:"dt ms",num:true,fmt:v=>v.toFixed(2)},
    {k:"zones",l:"Active Zones (All Threads)",fmt:zs=>zs&&zs.length?zs.slice(0,3).map(z=>`[${esc(z.thread)}]${esc(z.name)}=${z.wall_ms.toFixed(1)}ms`).join(", "):`<span style="color:var(--muted)">(uninstrumented wait / OS / GPU)</span>`},
    {k:"top_lua",l:"Sampled Lua",fmt:ls=>ls&&ls.length?ls.slice(0,2).map(x=>`${esc(x.name)} (${x.pct.toFixed(0)}%)`).join(", "):`<span style="color:var(--muted)">—</span>`},
  ], fs.gap_stalls || [], 2, true);

  renderTable(document.getElementById("tbl-azones"), [
    {k:"name",l:"Active Zone"},
    {k:"vm",l:"VM State"},
    {k:"ticks",l:"Ticks",num:true},
  ], p.async_zones, 2, true);
}

function renderFramesChart(){
  const p = DATA.profiles[curIdx];
  const cv = document.getElementById("cv-frames");
  const w = Math.max(200, cv.clientWidth || 800), h = 190;
  cv.width = w * devicePixelRatio; cv.height = h * devicePixelRatio;
  const ctx = cv.getContext("2d"); ctx.scale(devicePixelRatio, devicePixelRatio);
  ctx.clearRect(0,0,w,h);
  const frames = p.frames;
  if(!frames.length){ ctx.fillStyle="#8b949e"; ctx.fillText("No frame boundary records in this capture.", 12, 30); return; }
  const valOf = f => frCadenceMode ? (f[13] != null ? f[13] : f[1]) : f[1];
  let maxMs = 40;
  for(const f of frames){ const v = valOf(f); if(v > maxMs) maxMs = v; }
  const plotW = Math.max(80, w - 52);
  // Guide lines 16.7ms and 33.3ms
  for(const ref of [16.67, 33.33]){
    const y = h - 22 - (ref / maxMs) * (h - 34);
    if(y > 10){
      ctx.strokeStyle = "#30363d"; ctx.setLineDash([4,4]); ctx.beginPath(); ctx.moveTo(42, y); ctx.lineTo(w, y); ctx.stroke(); ctx.setLineDash([]);
      ctx.fillStyle="#8b949e"; ctx.font="10px monospace"; ctx.fillText(ref.toFixed(0)+"ms", 4, y+3);
    }
  }
  function drawBar(f, x, barW){
    const primary = valOf(f);
    const totH = (primary / maxMs) * (h - 34);
    if(frCadenceMode){
      const updH = Math.min(totH, (f[1] / maxMs) * (h - 34));
      ctx.fillStyle = primary >= 100 ? "#f8514977" : primary >= 33.3 ? "#a371f777" : "#58a6ff55";
      ctx.fillRect(x, h - 22 - totH, barW, totH);
      ctx.fillStyle = f[1] >= 100 ? "#f85149" : f[1] >= 33.3 ? "#d29922" : "#3fb950";
      ctx.fillRect(x, h - 22 - updH, barW, updH);
    } else if(p.coarse_cpu){
      ctx.fillStyle = f[1] >= 100 ? "#f85149" : f[1] >= 33.3 ? "#d29922" : "#3fb950";
      ctx.fillRect(x, h - 22 - totH, barW, totH);
    } else {
      const cpuH = Math.min(totH, (f[2] / maxMs) * (h - 34));
      ctx.fillStyle = f[1] >= 100 ? "#f8514955" : f[1] >= 33.3 ? "#d2992255" : "#3fb95044";
      ctx.fillRect(x, h - 22 - totH, barW, totH);
      ctx.fillStyle = f[1] >= 100 ? "#f85149" : f[1] >= 33.3 ? "#d29922" : "#3fb950";
      ctx.fillRect(x, h - 22 - cpuH, barW, cpuH);
    }
  }
  // Map every frame into [44, 44+plotW] (peak-preserving column binning when frames > plotW)
  const colPeakIdx = [];
  if(frames.length <= plotW){
    const bw = plotW / frames.length;
    const barW = Math.max(1, bw - (bw >= 3 ? 1 : 0));
    frames.forEach((f, i) => drawBar(f, 44 + i * bw, barW));
  } else {
    const nCols = Math.floor(plotW);
    for(let c = 0; c < nCols; c++){
      const i0 = Math.floor((c * frames.length) / nCols);
      const i1 = Math.max(i0 + 1, Math.floor(((c + 1) * frames.length) / nCols));
      let best = i0;
      for(let i = i0 + 1; i < i1 && i < frames.length; i++) if(valOf(frames[i]) > valOf(frames[best])) best = i;
      colPeakIdx[c] = best;
      drawBar(frames[best], 44 + c, 1);
    }
  }
  function hitFrame(clientX){
    const r = cv.getBoundingClientRect();
    const px = clientX - r.left - 44;
    if(px < 0 || px >= plotW) return -1;
    if(frames.length <= plotW) return Math.min(frames.length - 1, Math.floor((px / plotW) * frames.length));
    const col = Math.min(colPeakIdx.length - 1, Math.floor(px));
    return col >= 0 ? colPeakIdx[col] : -1;
  }
  const spikeByIdx = new Map(((p.frame_stats && p.frame_stats.spikes) || []).map(s => [s.frame_idx - 1, s]));
  const gapByIdx = new Map(((p.frame_stats && p.frame_stats.gap_stalls) || []).map(g => [g.before_frame - 1, g]));
  cv.onmousemove = ev => {
    const idx = hitFrame(ev.clientX);
    if(idx >= 0 && idx < frames.length){
      const f = frames[idx];
      const dt = f[13] != null ? f[13] : f[1];
      const gap = f[14] != null ? f[14] : 0;
      const fps = dt > 0 ? (1000 / dt).toFixed(1) : "n/a";
      const cpuPart = p.coarse_cpu
        ? (f[1] >= 50 ? `CPU: ~${Math.min(f[2],f[1]).toFixed(1)}ms` : `CPU: n/a (coarse)`)
        : `CPU: ${f[2]}ms | Wait: ${Math.max(0,f[1]-f[2]).toFixed(2)}ms`;
      showTip(ev, `<b>Frame #${idx+1}</b> @ ${f[0]}ms<br>Update Wall: <b>${f[1]}ms</b> | ${cpuPart}<br>Cadence dt: <b>${dt}ms</b> (${fps} FPS) | Inter-Frame Gap: <b>${gap}ms</b><br>Lua: ${f[3]}ms | GC: ${f[4]}ms | JIT: ${f[5]}ms<br>Heap: ${f[6]}KB | Traces: ${f[8]} | Exits: ${f[12]}`);
    } else hideTip();
  };
  cv.onmouseleave = hideTip;
  cv.onclick = ev => {
    const idx = hitFrame(ev.clientX);
    if(idx >= 0 && idx < frames.length){
      const f = frames[idx];
      const dt = f[13] != null ? f[13] : f[1];
      const gap = f[14] != null ? f[14] : 0;
      const cpuPart = p.coarse_cpu
        ? (f[1] >= 50 ? `CPU: ~${Math.min(f[2],f[1]).toFixed(1)}ms` : `CPU: n/a`)
        : `CPU: <b>${f[2]}ms</b>, Wait: <b>${Math.max(0,f[1]-f[2]).toFixed(2)}ms</b>`;
      let extra = "";
      const sp = spikeByIdx.get(idx);
      if(sp){
        if(sp.inside_zones && sp.inside_zones.length)
          extra += `<br>Inside zones: ${sp.inside_zones.slice(0,5).map(z=>`<b>${esc(z.name)}</b>=${z.wall_ms.toFixed(1)}ms`).join(", ")}`;
        if(sp.top_lua && sp.top_lua.length)
          extra += `<br>Sampled Lua: ${sp.top_lua.slice(0,4).map(l=>`<b>${esc(l.name)}</b> (${l.pct.toFixed(0)}%)`).join(", ")} [${sp.sample_weight||0} samples]`;
        if(sp.top_paths && sp.top_paths.length)
          extra += `<br>Hot call path: <code>${esc(sp.top_paths[0].path)}</code> (${sp.top_paths[0].pct.toFixed(0)}%)`;
      }
      const gs = gapByIdx.get(idx);
      if(gs){
        const gzTxt = (gs.zones && gs.zones.length)
          ? gs.zones.slice(0,4).map(z=>`[${esc(z.thread)}]<b>${esc(z.name)}</b>=${z.wall_ms.toFixed(1)}ms`).join(", ")
          : `(uninstrumented wait / OS / GPU)`;
        extra += `<br>Preceding inter-frame gap (#${gs.after_frame}->#${gs.before_frame}, <b>${gs.gap_ms.toFixed(2)}ms</b>): ${gzTxt}`;
        if(gs.top_lua && gs.top_lua.length)
          extra += `<br>Gap sampled Lua: ${gs.top_lua.slice(0,3).map(l=>`<b>${esc(l.name)}</b> (${l.pct.toFixed(0)}%)`).join(", ")}`;
      }
      document.getElementById("spike-detail").innerHTML =
        `Selected <b>Frame #${idx+1}</b> @ t=${f[0]}ms — Wall: <b>${f[1]}ms</b>, dt: <b>${dt}ms</b>, Gap: <b>${gap}ms</b>, ${cpuPart}, Lua: ${f[3]}ms, GC: ${f[4]}ms, JIT: ${f[5]}ms, Heap: ${f[6]}KB, Compiles: ${f[9]}, Aborts: ${f[10]}, Flushes: ${f[11]}${extra}`;
    }
  };
}

// Zoomable Timeline
let tlMin = 0, tlMax = 100, tlDrag = null, tlHitBoxes = [];
function resetTlRange(){
  const list = tlAllProcs ? DATA.profiles : [DATA.profiles[curIdx]];
  tlMin = Math.min(...list.map(p=>p.base_off_ms));
  tlMax = Math.max(...list.map(p=>p.base_off_ms + Math.max(p.dur_ms, 1)));
}
function renderTimeline(){
  const cv = document.getElementById("cv-tl");
  const list = tlAllProcs ? DATA.profiles : [DATA.profiles[curIdx]];
  const rowH = 18, hdrH = 22;
  let totalRows = 0;
  for(const p of list) for(const tr of p.tracks) totalRows += Math.min(tr.max_depth, 18) + 1.5;
  const Hcss = Math.max(420, Math.min(6000, Math.ceil(totalRows * rowH + 40)));
  cv.style.height = Hcss + "px";
  const W = Math.max(200, cv.clientWidth || 800);
  cv.width = W * devicePixelRatio; cv.height = Hcss * devicePixelRatio;
  const ctx = cv.getContext("2d"); ctx.scale(devicePixelRatio, devicePixelRatio);
  ctx.clearRect(0,0,W,Hcss);
  const span = Math.max(0.01, tlMax - tlMin);
  const q = document.getElementById("tl-search").value.trim().toLowerCase();
  tlHitBoxes = [];

  // Time ruler
  ctx.fillStyle = "#161b22"; ctx.fillRect(0,0,W,20);
  ctx.fillStyle = "#8b949e"; ctx.font = "11px monospace";
  for(let i=0;i<=8;i++){
    const t = tlMin + span * (i/8), x = (i/8)*W;
    ctx.strokeStyle="#21262d"; ctx.beginPath(); ctx.moveTo(x,20); ctx.lineTo(x,Hcss); ctx.stroke();
    ctx.fillText(t.toFixed(span<20?2:1)+"ms", x+3, 14);
  }

  let y = 24;
  for(const p of list){
    const strs = p.tl_strings;
    for(const tr of p.tracks){
      ctx.fillStyle = "#161b22"; ctx.fillRect(0, y, W, hdrH);
      ctx.fillStyle = "#58a6ff"; ctx.font = "bold 11px monospace";
      ctx.fillText(`${p.name} — ${tr.name} (tid ${tr.tid})`, 8, y + 14);
      y += hdrH + 2;
      const maxD = Math.min(tr.max_depth, 18);
      for(const ev of tr.events){
        const ts = ev[0], dur = ev[1], d = ev[3];
        if(d >= maxD || ts + dur < tlMin || ts > tlMax) continue;
        const rawW = (dur / span) * W;
        if(rawW < 0.7 && d > 1) continue;
        const x1 = ((ts - tlMin) / span) * W;
        const bw = Math.max(1.2, rawW);
        const cx1 = Math.max(0, x1), cx2 = Math.min(W, x1 + bw), cbw = cx2 - cx1;
        if(cbw <= 0) continue;
        const ey = y + d * rowH;
        const name = strs[ev[5]] || "";
        const hi = q && name.toLowerCase().includes(q);
        ctx.fillStyle = hi ? "#fde047" : (CAT_COLORS[ev[4]] || "#58a6ff");
        ctx.globalAlpha = q && !hi ? 0.25 : 0.88;
        ctx.fillRect(cx1, ey, cbw, rowH - 2);
        // CPU portion bright bottom strip (only when high-res per-zone CPU clock is available)
        if(!p.coarse_cpu && cbw >= 4 && ev[2] < dur * 0.85){
          ctx.fillStyle = "#ffffffaa";
          ctx.fillRect(cx1, ey + rowH - 4, Math.max(1, (ev[2]/Math.max(dur,0.001))*cbw), 2);
        }
        ctx.globalAlpha = 1;
        if(cbw > 34){
          ctx.fillStyle = hi ? "#000" : "#fff";
          ctx.font = "11px monospace";
          ctx.save(); ctx.beginPath(); ctx.rect(cx1+2, ey, cbw-4, rowH-2); ctx.clip();
          ctx.fillText(name, cx1+3, ey+12);
          ctx.restore();
        }
        if(cbw >= 1.2 && tlHitBoxes.length < 30000) tlHitBoxes.push([cx1, ey, cbw, rowH-2, name, ev, strs, p.name, !!p.coarse_cpu]);
      }
      y += maxD * rowH + 8;
    }
  }
  document.getElementById("tl-info").textContent = `Window: ${tlMin.toFixed(2)}ms .. ${tlMax.toFixed(2)}ms (${span.toFixed(2)}ms) | Wheel=zoom, Drag=pan`;
}

const cvTl = document.getElementById("cv-tl");
cvTl.onwheel = ev => {
  ev.preventDefault();
  const r = cvTl.getBoundingClientRect(), frac = (ev.clientX - r.left) / r.width;
  const span = tlMax - tlMin, mid = tlMin + frac * span;
  const factor = ev.deltaY > 0 ? 1.35 : 0.72;
  const nspan = Math.max(0.05, span * factor);
  tlMin = mid - frac * nspan; tlMax = tlMin + nspan;
  renderTimeline();
};
cvTl.onmousedown = ev => { tlDrag = {x: ev.clientX, min: tlMin, max: tlMax}; };
window.addEventListener("mouseup", () => { tlDrag = null; });
cvTl.onmousemove = ev => {
  if(tlDrag){
    const dx = ev.clientX - tlDrag.x, span = tlDrag.max - tlDrag.min;
    const shift = -(dx / Math.max(1, cvTl.clientWidth)) * span;
    tlMin = tlDrag.min + shift; tlMax = tlDrag.max + shift;
    renderTimeline(); return;
  }
  const r = cvTl.getBoundingClientRect(), mx = ev.clientX - r.left, my = ev.clientY - r.top;
  for(let i = tlHitBoxes.length - 1; i >= 0; i--){
    const b = tlHitBoxes[i];
    if(mx >= b[0]-1 && mx <= b[0]+b[2]+1 && my >= b[1] && my <= b[1]+b[3]){
      const e = b[5], det = e[6] >= 0 ? `<br>Detail: ${esc(b[6][e[6]])}` : "";
      const cpuTxt = b[8]
        ? `CPU: n/a (coarse OS clock)`
        : `CPU: ${e[2]}ms | Wait: ${Math.max(0, e[1]-e[2]).toFixed(3)}ms`;
      showTip(ev, `<b>${esc(b[4])}</b> (${esc(b[7])})<br>Start: ${e[0]}ms | Wall: <b>${e[1]}ms</b> | ${cpuTxt}${det}`);
      return;
    }
  }
  hideTip();
};
cvTl.onmouseleave = hideTip;
document.getElementById("tl-reset").onclick = () => { resetTlRange(); renderTimeline(); };
document.getElementById("tl-all").onclick = () => { tlAllProcs = !tlAllProcs; document.getElementById("tl-all").classList.toggle("active", tlAllProcs); resetTlRange(); renderTimeline(); };
document.getElementById("tl-search").oninput = renderTimeline;

// Interactive Flamegraph
let flZoomNode = null, flBoxes = [];
function flColor(name){
  if(name.startsWith("[JIT")) return "#2ea043";
  if(name.startsWith("[C]")) return "#1f6feb";
  if(name.startsWith("[builtin")) return "#8957e5";
  let h=0; for(let i=0;i<name.length;i++) h=(h*31+name.charCodeAt(i))>>>0;
  return `hsl(${(h%50)+15},72%,42%)`;
}
function renderFlame(){
  const p = DATA.profiles[curIdx];
  const root = flZoomNode || p.flame;
  const cv = document.getElementById("cv-flame");
  const W = Math.max(200, cv.clientWidth || 800), rowH = 20;
  function depthOf(n){
    if(!n || !n.c || !n.c.length) return 1;
    let m = 0;
    for(const ch of n.c){ const d = depthOf(ch); if(d > m) m = d; }
    return 1 + m;
  }
  const maxD = Math.max(6, depthOf(root));
  const Hcss = Math.max(320, maxD * rowH + 24);
  cv.style.height = Hcss + "px";
  cv.width = W * devicePixelRatio; cv.height = Hcss * devicePixelRatio;
  const ctx = cv.getContext("2d"); ctx.scale(devicePixelRatio, devicePixelRatio);
  ctx.clearRect(0,0,W,Hcss);
  flBoxes = [];
  const flInfo = document.getElementById("fl-info");
  flInfo.textContent = flZoomNode ? `Zoomed: ${flZoomNode.n} (${(flZoomNode.v*100/(p.flame.v||1)).toFixed(1)}% of root) — Click Reset Zoom to return` : "Click any frame to zoom in";
  if(!root || !root.v){ ctx.fillStyle="#8b949e"; ctx.fillText("No Lua stack samples collected.", 12, 30); return; }
  const q = document.getElementById("fl-search").value.trim().toLowerCase();
  const rootTot = p.flame.v || 1;
  const zoomTot = root.v || 1;
  function drawNode(node, x, w, depth){
    if(w < 0.8) return;
    const y = depth * rowH + 4;
    const hi = q && node.n.toLowerCase().includes(q);
    ctx.fillStyle = hi ? "#fde047" : (depth===0 ? "#30363d" : flColor(node.n));
    ctx.globalAlpha = q && !hi ? 0.25 : 0.92;
    ctx.fillRect(x, y, Math.max(1, w - 1), rowH - 2);
    ctx.globalAlpha = 1;
    if(w > 32){
      ctx.fillStyle = hi ? "#000" : "#fff"; ctx.font = "11px monospace";
      ctx.save(); ctx.beginPath(); ctx.rect(x+2, y, w-5, rowH-2); ctx.clip();
      ctx.fillText(node.n, x+3, y+13); ctx.restore();
    }
    flBoxes.push([x, y, w, rowH-2, node]);
    if(node.c){
      let cx = x;
      for(const ch of node.c){
        const cw = (ch.v / node.v) * w;
        drawNode(ch, cx, cw, depth + 1);
        cx += cw;
      }
    }
  }
  drawNode(root, 0, W, 0);
  cv.onmousemove = ev => {
    const r = cv.getBoundingClientRect(), mx = ev.clientX-r.left, my = ev.clientY-r.top;
    for(const b of flBoxes){
      if(mx>=b[0] && mx<=b[0]+b[2] && my>=b[1] && my<=b[1]+b[3]){
        const nd = b[4];
        const kidsV = nd.c ? nd.c.reduce((a,k)=>a+k.v, 0) : 0;
        const selfV = Math.max(0, nd.v - kidsV);
        const zInfo = flZoomNode ? ` | Zoomed: ${(nd.v*100/zoomTot).toFixed(1)}%` : "";
        showTip(ev, `<b>${esc(nd.n)}</b><br>Total: <b>${(nd.v*100/rootTot).toFixed(2)}%</b> (${nd.v})${zInfo}<br>Self: <b>${(selfV*100/rootTot).toFixed(2)}%</b> (${selfV} samples)`);
        return;
      }
    }
    hideTip();
  };
  cv.onmouseleave = hideTip;
  cv.onclick = ev => {
    const r = cv.getBoundingClientRect(), mx = ev.clientX-r.left, my = ev.clientY-r.top;
    for(const b of flBoxes){
      if(mx>=b[0] && mx<=b[0]+b[2] && my>=b[1] && my<=b[1]+b[3]){ flZoomNode = b[4]; renderFlame(); return; }
    }
  };
}
document.getElementById("fl-reset").onclick = () => { flZoomNode = null; renderFlame(); };
document.getElementById("fl-search").oninput = renderFlame;

function renderZones(){
  const p = DATA.profiles[curIdx];
  const q = document.getElementById("z-filter").value.trim().toLowerCase();
  const rows = q ? p.zones.filter(z => z.name.toLowerCase().includes(q) || z.cat.includes(q)) : p.zones;
  renderTable(document.getElementById("tbl-zones"), [
    {k:"name",l:"Zone"},
    {k:"cat",l:"Cat"},
    {k:"threads",l:"Thread"},
    {k:"calls",l:"Calls",num:true},
    {k:"self_ms",l:"Self ms",num:true,fmt:v=>v.toFixed(2)},
    {k:"self_pct",l:"Self%",num:true,fmt:v=>v.toFixed(1)+"%"},
    {k:"total_ms",l:"Total ms",num:true,fmt:v=>v.toFixed(2)},
    {k:"cpu_ms",l:"CPU ms",num:true,fmt:v=>v==null?"n/a":v.toFixed(2)},
    {k:"cpu_ratio",l:"CPU/W%",num:true,fmt:v=>v==null?"n/a":v.toFixed(0)+"%",cls:r=>(r.cpu_ratio!=null&&r.cpu_ratio<70&&r.total_ms>=2)?"bad":""},
    {k:"avg_us",l:"Avg us",num:true,fmt:v=>v.toFixed(1)},
    {k:"max_ms",l:"Max ms",num:true,fmt:v=>v.toFixed(2)},
  ], rows, 4, true);
}
document.getElementById("z-filter").oninput = renderZones;

function renderModules(){
  const p = DATA.profiles[curIdx];
  const q = document.getElementById("m-filter").value.trim().toLowerCase();
  const mods = p.modules || [];
  const rows = q ? mods.filter(m => m.bucket.toLowerCase().includes(q) || m.type.toLowerCase().includes(q) || m.top_func.toLowerCase().includes(q)) : mods;
  renderTable(document.getElementById("tbl-modules"), [
    {k:"type",l:"Type"},
    {k:"bucket",l:"Mod / Subsystem"},
    {k:"self_pct",l:"Self%",num:true,fmt:v=>v.toFixed(1)+"%"},
    {k:"total_pct",l:"Incl%",num:true,fmt:v=>v.toFixed(1)+"%"},
    {k:"self_w",l:"Self",num:true},
    {k:"total_w",l:"Incl",num:true},
    {k:"top_func",l:"Top Function"},
  ], rows, 2, true);
}
document.getElementById("m-filter").oninput = renderModules;

function renderHotLua(){
  const p = DATA.profiles[curIdx];
  renderModules();
  renderTable(document.getElementById("tbl-lua"), [
    {k:"self_pct",l:"Self%",num:true,fmt:v=>v.toFixed(1)+"%"},
    {k:"total_pct",l:"Tot%",num:true,fmt:v=>v.toFixed(1)+"%"},
    {k:"self_w",l:"Self",num:true},
    {k:"name",l:"Function / Trace"},
  ], p.hot_lua, 0, true);
  renderTable(document.getElementById("tbl-aborts"), [
    {k:"count",l:"Count",num:true},
    {k:"work_ms",l:"Work ms",num:true,fmt:v=>(v||0).toFixed(2)},
    {k:"ir",l:"Wasted IR",num:true},
    {k:"reason",l:"Abort Reason"},
    {k:"loc",l:"Location"},
  ], p.aborts, 0, true);
  renderTable(document.getElementById("tbl-traces"), [
    {k:"tr",l:"Trace",num:true},
    {k:"hits",l:"Hits",num:true},
    {k:"exits",l:"Exits",num:true},
    {k:"nins",l:"IR",num:true},
    {k:"mc",l:"MC B",num:true},
    {k:"link",l:"Link"},
    {k:"loc",l:"Location"},
  ], p.traces, 1, true);
  renderTable(document.getElementById("tbl-texits"), [
    {k:"count",l:"Exits",num:true},
    {k:"tr",l:"Trace",num:true},
    {k:"ex",l:"Exit#",num:true},
    {k:"state",l:"State"},
    {k:"keys",l:"Keys",num:true},
    {k:"last_abort",l:"Last Abort"},
    {k:"loc",l:"Snapshot Location"},
  ], p.texits, 0, true);
  const al = p.alloc || {};
  renderTable(document.getElementById("tbl-alloc-sites"), [
    {k:"pct",l:"Share%",num:true,fmt:v=>v.toFixed(1)+"%"},
    {k:"kb",l:"Alloc KB",num:true,fmt:v=>v.toFixed(1)},
    {k:"samples",l:"Samples",num:true},
    {k:"dom_type",l:"Type"},
    {k:"name",l:"Allocation Site"},
  ], al.hot_sites || [], 1, true);
  renderTable(document.getElementById("tbl-alloc-types"), [
    {k:"type",l:"Object Type"},
    {k:"kb",l:"Alloc KB",num:true,fmt:v=>v.toFixed(1)},
    {k:"pct",l:"Share%",num:true,fmt:v=>v.toFixed(1)+"%"},
    {k:"samples",l:"Samples",num:true},
  ], al.by_type || [], 1, true);
}

function renderAll(){
  flZoomNode = null;
  const tlAllBtn = document.getElementById("tl-all");
  tlAllBtn.classList.toggle("hidden", DATA.profiles.length <= 1);
  tlAllBtn.classList.toggle("active", tlAllProcs);
  resetTlRange();
  renderOverview();
  renderZones();
  renderHotLua();
  if(curTab==="timeline") renderTimeline();
  if(curTab==="flame") renderFlame();
}
let resizeTimer = null;
window.addEventListener("resize", () => {
  clearTimeout(resizeTimer);
  resizeTimer = setTimeout(() => {
    if(curTab==="overview") renderFramesChart();
    if(curTab==="timeline") renderTimeline();
    if(curTab==="flame") renderFlame();
  }, 80);
});
renderAll();
</script>
</body>
</html>
"""


# ---- Standalone Script Profiler (`run`) -----------------------------------

def _lua_quote(s: str) -> str:
    """Return a Lua 5.1-safe double-quoted string literal."""
    out = ['"']
    for ch in s:
        o = ord(ch)
        if ch == "\\":
            out.append("\\\\")
        elif ch == '"':
            out.append('\\"')
        elif ch == "\n":
            out.append("\\n")
        elif ch == "\r":
            out.append("\\r")
        elif ch == "\t":
            out.append("\\t")
        elif o < 32 or o == 127:
            out.append(f"\\{o:03d}")
        else:
            out.append(ch)
    out.append('"')
    return "".join(out)


def cmd_run(args: argparse.Namespace) -> int:
    sj_bin = Path(args.starvejit) if args.starvejit else (ROOT_DIR / "bin" / "starvejit")
    if not sj_bin.is_file():
        print(f"error: StarveJIT binary not found at {sj_bin}", file=sys.stderr)
        return 1
    out_dir = Path(args.out) if args.out else Path(tempfile.gettempdir()) / f"sjprof_run_{int(time.time())}"
    out_dir.mkdir(parents=True, exist_ok=True)
    sjprof_path = out_dir / "capture.sjprof"

    script = Path(args.script).resolve()
    if not script.is_file():
        print(f"error: script not found: {script}", file=sys.stderr)
        return 1

    wrapper = out_dir / "_sjprof_wrap.lua"
    alloc_opt = f", alloc_bytes = {args.alloc_bytes}" if args.alloc_bytes is not None else ""
    wrapper.write_text(
        f"local p = starvejit.profiler\n"
        f"if type(arg) == 'table' then arg[0] = {_lua_quote(str(script))} end\n"
        f"p.start({{ sample_us = {args.sample_us}, mode = {_lua_quote(args.mode)}, label = {_lua_quote(script.name)}{alloc_opt} }})\n"
        f"local fn, err = loadfile({_lua_quote(str(script))})\n"
        f"if not fn then p.stop(); error(err, 0) end\n"
        f"local ok, rerr = xpcall(function() return fn(unpack(arg)) end, debug.traceback)\n"
        f"local _, derr = p.stop({_lua_quote(str(sjprof_path))})\n"
        f"if derr then io.stderr:write('profiler dump error: ' .. tostring(derr) .. '\\n') end\n"
        f"if not ok then error(rerr, 0) end\n",
        encoding="utf-8",
    )

    cmd = [str(sj_bin)]
    if args.joff:
        cmd.append("-joff")
    cmd.append(str(wrapper))
    cmd.extend(args.script_args)
    rc = subprocess.run(cmd).returncode
    try:
        wrapper.unlink()
    except OSError:
        pass
    if not sjprof_path.is_file():
        print(f"error: capture file not written: {sjprof_path}", file=sys.stderr)
        return rc or 1

    prof = parse_sjprof(sjprof_path)
    print(format_report(prof, top_n=args.top, sort_by=args.sort))
    if args.perfetto:
        pf = (out_dir / "trace.json") if args.perfetto == "__DEFAULT__" else Path(args.perfetto)
        export_perfetto([prof], pf)
        print(f"Perfetto trace: {pf}")
    if args.speedscope:
        sf = (out_dir / "flame.speedscope.json") if args.speedscope == "__DEFAULT__" else Path(args.speedscope)
        export_speedscope(prof, sf)
        print(f"Speedscope:     {sf}")
    if args.flamegraph:
        fgf = (out_dir / f"flamegraph_{args.flamegraph_kind}.svg") if args.flamegraph == "__DEFAULT__" else Path(args.flamegraph)
        export_flamegraph([prof], fgf, kind=args.flamegraph_kind)
        print(f"SVG Flamegraph: {fgf}")
    if args.tracy:
        tf = (out_dir / "trace.tracy") if args.tracy == "__DEFAULT__" else Path(args.tracy)
        export_tracy([prof], tf, tracy_import=args.tracy_import)
        print(f"Tracy capture:  {tf}")
    if args.html:
        hf = (out_dir / "report.html") if args.html == "__DEFAULT__" else Path(args.html)
        export_html([prof], hf)
        print(f"HTML report:    {hf}")
    return rc


# ---- Live DST Dual-Side Capture (`capture`) -------------------------------

def _find_dstd(explicit: str | None) -> Path:
    if explicit:
        p = Path(explicit)
        if p.is_file():
            return p
        raise FileNotFoundError(f"dstd not found at {explicit}")
    for cand in [
        ROOT_DIR.parent / "dst-debugger" / "dstd",
        Path.cwd() / "dstd",
        Path.cwd() / "dst-debugger" / "dstd",
    ]:
        if cand.is_file():
            return cand
    found = shutil.which("dstd")
    if found:
        return Path(found)
    raise FileNotFoundError("cannot locate dst-debugger/dstd (pass --dstd /path/to/dstd)")


def _to_win_path(linux_path: Path) -> str:
    return "Z:" + str(linux_path.resolve()).replace("/", "\\")


def _dstd_eval(dstd: Path, role: str, lua_code: str, timeout: float = 30.0) -> str:
    res = subprocess.run(
        [str(dstd), "eval", role, "-t", str(max(1, int(math.ceil(timeout)))), "--", lua_code],
        cwd=str(dstd.parent),
        capture_output=True,
        text=True,
        timeout=timeout + 5.0,
    )
    if res.returncode != 0:
        raise RuntimeError(f"dstd eval {role} failed (rc={res.returncode}): {res.stderr.strip()} {res.stdout.strip()}")
    return res.stdout.strip()


def cmd_capture(args: argparse.Namespace) -> int:
    dstd = _find_dstd(args.dstd)
    target = args.target or args.side or "both"
    sides = ["server", "client"] if target == "both" else [target]
    out_dir = Path(args.out) if args.out else Path(tempfile.gettempdir()) / f"sjprof_dst_{int(time.time())}"
    out_dir.mkdir(parents=True, exist_ok=True)

    # Verify starvejit.profiler exists and pre-detect OS on requested side(s)
    side_os: dict[str, str] = {}
    for role in sides:
        chk = _dstd_eval(
            dstd, role,
            "return starvejit ~= nil and starvejit.profiler ~= nil and starvejit.os or 'MISSING'",
        )
        os_val = chk.strip().strip('"')
        if os_val in ("", "MISSING", "false", "nil"):
            print(
                f"error: starvejit.profiler is not available on live {role} (got {chk!r}). "
                f"Rebuild & restart {role} with the updated StarveJIT binary.",
                file=sys.stderr,
            )
            return 1
        side_os[role] = os_val

    def make_start_lua(role: str) -> str:
        fz_part = f", frame_zone = {_lua_quote(args.frame_zone)}" if args.frame_zone else ""
        ab_part = f", alloc_bytes = {args.alloc_bytes}" if args.alloc_bytes is not None else ""
        return (
            f"return starvejit.profiler.start({{ "
            f"sample_us = {args.sample_us}, mode = {_lua_quote(args.mode)}, "
            f"max_events = {args.max_events}, min_zone_ns = {args.min_zone_ns}, "
            f"ring = {'true' if args.ring else 'false'}, label = {_lua_quote(role)}{fz_part}{ab_part} }})"
        )

    started: list[str] = []
    profs: list[ProfileData] = []
    try:
        print(
            f"[sjprof] Starting capture on {', '.join(sides)} "
            f"(duration={args.duration}s, sample={args.sample_us}us, mode={args.mode})...",
            flush=True,
        )
        if len(sides) > 1:
            with ThreadPoolExecutor(max_workers=len(sides)) as ex:
                futs = {role: ex.submit(_dstd_eval, dstd, role, make_start_lua(role)) for role in sides}
                for role, fut in futs.items():
                    fut.result()
                    started.append(role)
        else:
            _dstd_eval(dstd, sides[0], make_start_lua(sides[0]))
            started.append(sides[0])

        if args.duration > 0:
            time.sleep(args.duration)
        else:
            input("[sjprof] Press Enter to stop capture... ")

        def stop_side(role: str) -> Path:
            out_file = out_dir / f"{role}.sjprof"
            dump_path = _to_win_path(out_file) if side_os[role] == "Windows" else str(out_file.resolve())
            lua_stop = (
                f"local res, err = starvejit.profiler.stop({_lua_quote(dump_path)})\n"
                f"if not res then error(tostring(err), 0) end\n"
                f"return {{ dur_ms = res.duration_ms, events = res.events, samples = res.samples, frames = res.frame_count }}"
            )
            print(f"[sjprof] Stopping & dumping {role} -> {out_file} ...", flush=True)
            _dstd_eval(dstd, role, lua_stop, timeout=60.0)
            return out_file

        stopped_files: dict[str, Path] = {}
        if len(sides) > 1:
            with ThreadPoolExecutor(max_workers=len(sides)) as ex:
                futs = {role: ex.submit(stop_side, role) for role in sides}
                for role, fut in futs.items():
                    stopped_files[role] = fut.result()
                    if role in started:
                        started.remove(role)
        else:
            stopped_files[sides[0]] = stop_side(sides[0])
            started.clear()

        for role in sides:
            out_file = stopped_files[role]
            if not out_file.is_file():
                print(f"error: expected capture file missing: {out_file}", file=sys.stderr)
                return 1
            profs.append(parse_sjprof(out_file))
    finally:
        # Ensure no side is left profiling if interrupted or an error occurred
        for role in list(started):
            try:
                _dstd_eval(dstd, role, "if starvejit and starvejit.profiler then starvejit.profiler.stop() end", timeout=10.0)
            except Exception:
                pass

    for p in profs:
        print(format_report(p, top_n=args.top, sort_by=args.sort, top_spikes=args.spikes))

    if not args.no_perfetto:
        pf = out_dir / ("merged.trace.json" if len(profs) > 1 else f"{profs[0].label or 'capture'}.trace.json")
        info = export_perfetto(profs, pf)
        print(f"[sjprof] Perfetto trace ({info['total_events']:,} events): {pf}")
    if not args.no_speedscope:
        for p in profs:
            sf = out_dir / f"{p.label or 'capture'}.speedscope.json"
            export_speedscope(p, sf)
            print(f"[sjprof] Speedscope flamegraph: {sf}")
    if not args.no_html:
        hf = out_dir / "report.html"
        export_html(profs, hf)
        print(f"[sjprof] Interactive HTML report: {hf}")
    if args.flamegraph:
        for p in profs:
            fgf = out_dir / f"{p.label or 'capture'}_{args.flamegraph_kind}_flamegraph.svg"
            export_flamegraph([p], fgf, kind=args.flamegraph_kind)
            print(f"[sjprof] Interactive SVG flamegraph: {fgf}")
    if args.tracy:
        tf = out_dir / ("merged.tracy" if len(profs) > 1 else f"{profs[0].label or 'capture'}.tracy")
        tinfo = export_tracy(profs, tf, tracy_import=args.tracy_import)
        print(f"[sjprof] Native Tracy capture ({tinfo['tracy_bytes']:,} bytes): {tf}")
    return 0


# ---- CLI Entry Point ------------------------------------------------------

def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(prog="starvejit-prof", description="StarveJIT Advanced Profiler CLI")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_rep = sub.add_parser("report", help="Print detailed CLI diagnostic report from .sjprof file(s)")
    p_rep.add_argument("files", nargs="+", help=".sjprof file(s)")
    p_rep.add_argument("--top", type=int, default=20, help="Top N rows per section")
    p_rep.add_argument("--sort", choices=["self", "total", "cpu", "max", "calls"], default="self")
    p_rep.add_argument("--spikes", type=int, default=8, help="Top N spike frames")

    p_pf = sub.add_parser("perfetto", help="Export Perfetto / Chrome Trace JSON (merges multiple captures!)")
    p_pf.add_argument("files", nargs="+", help=".sjprof file(s) (e.g. server.sjprof client.sjprof)")
    p_pf.add_argument("-o", "--out", required=True, help="Output .json path")
    p_pf.add_argument("--max-events", type=int, default=500000)

    p_tr = sub.add_parser("tracy", help="Export native Tracy v0.15.0 (.tracy) capture via tracy-import-chrome")
    p_tr.add_argument("files", nargs="+", help=".sjprof file(s) (e.g. server.sjprof client.sjprof)")
    p_tr.add_argument("-o", "--out", required=True, help="Output .tracy path")
    p_tr.add_argument("--tracy-import", help="Explicit path to tracy-import-chrome binary")
    p_tr.add_argument("--max-events", type=int, default=500000)

    p_fg = sub.add_parser("flamegraph", help="Export offline interactive SVG flamegraph (lua, zones, or alloc)")
    p_fg.add_argument("files", nargs="+", help=".sjprof file(s) (multiple files are merged)")
    p_fg.add_argument("-o", "--out", required=True, help="Output .svg path")
    p_fg.add_argument("--kind", choices=["lua", "zones", "alloc"], default="lua", help="Flamegraph source (default: lua)")
    p_fg.add_argument("--title", help="Custom SVG title")
    p_fg.add_argument("--width", type=int, default=1400, help="SVG width in pixels (default: 1400)")
    p_fg.add_argument("--min-pct", type=float, default=0.1, help="Minimum frame width percent (default: 0.1)")
    p_fg.add_argument("--start-ms", type=float, default=None, help="Include only events/samples >= start_ms")
    p_fg.add_argument("--end-ms", type=float, default=None, help="Include only events/samples <= end_ms")
    p_fg.add_argument("--vm-states", help="Comma-separated VM state filter for lua (e.g. N,I,C)")
    p_fg.add_argument("--exclude-vm", help="Comma-separated VM states to exclude for lua (e.g. G,J)")
    p_fg.add_argument("--alloc-type", choices=ALLOC_TYPE_NAMES, help="Filter alloc flamegraph by object type")
    p_fg.add_argument("--icicle", action="store_true", help="Top-down icicle layout instead of bottom-up flamegraph")

    p_ss = sub.add_parser("speedscope", help="Export Speedscope flamegraph JSON")
    p_ss.add_argument("file", help=".sjprof file")
    p_ss.add_argument("-o", "--out", required=True, help="Output .speedscope.json path")
    p_ss.add_argument("--alloc", action="store_true", help="Include sampled Lua allocation profile")

    p_html = sub.add_parser("html", help="Generate self-contained interactive HTML5 profiler UI")
    p_html.add_argument("files", nargs="+", help=".sjprof file(s)")
    p_html.add_argument("-o", "--out", required=True, help="Output .html path")
    p_html.add_argument("--max-events", type=int, default=45000)

    p_run = sub.add_parser("run", help="Profile a standalone Lua script with StarveJIT")
    p_run.add_argument("script", help="Lua script path")
    p_run.add_argument("--starvejit", help="Path to starvejit binary")
    p_run.add_argument("--out", "--out-dir", dest="out", help="Output directory")
    p_run.add_argument("--sample-us", type=int, default=1000)
    p_run.add_argument("--alloc-bytes", type=int, default=None, help="Lua allocation sampling interval in bytes (default: 65536, 0=off)")
    p_run.add_argument("--mode", choices=["z", "f", "l"], default="z")
    p_run.add_argument("--joff", action="store_true", help="Run with JIT disabled")
    p_run.add_argument("--top", type=int, default=20)
    p_run.add_argument("--sort", choices=["self", "total", "cpu", "max", "calls"], default="self")
    p_run.add_argument("--perfetto", nargs="?", const="__DEFAULT__", metavar="PATH", help="Export Perfetto JSON (optional output path)")
    p_run.add_argument("--tracy", nargs="?", const="__DEFAULT__", metavar="PATH", help="Export native Tracy capture (optional output path)")
    p_run.add_argument("--tracy-import", help="Explicit path to tracy-import-chrome binary")
    p_run.add_argument("--flamegraph", nargs="?", const="__DEFAULT__", metavar="PATH", help="Export interactive SVG flamegraph (optional output path)")
    p_run.add_argument("--flamegraph-kind", choices=["lua", "zones", "alloc"], default="lua")
    p_run.add_argument("--speedscope", nargs="?", const="__DEFAULT__", metavar="PATH", help="Export Speedscope JSON (optional output path)")
    p_run.add_argument("--html", nargs="?", const="__DEFAULT__", metavar="PATH", help="Export interactive HTML5 report (optional output path)")
    p_run.add_argument("script_args", nargs="*", help="Arguments passed to script (put after --)")

    p_cap = sub.add_parser("capture", help="Live timed capture from running DST server/client via dstd")
    p_cap.add_argument("side", nargs="?", choices=["server", "client", "both"], default=None)
    p_cap.add_argument("--target", choices=["server", "client", "both"], default=None, help="Target side(s) (alias for positional side)")
    p_cap.add_argument("--duration", type=float, default=5.0, help="Capture duration in seconds (0 = wait for Enter)")
    p_cap.add_argument("--sample-us", type=int, default=1000)
    p_cap.add_argument("--alloc-bytes", type=int, default=None, help="Lua allocation sampling interval in bytes (default: 65536, 0=off)")
    p_cap.add_argument("--mode", choices=["z", "f", "l"], default="z")
    p_cap.add_argument("--max-events", type=int, default=1000000)
    p_cap.add_argument("--min-zone-ns", type=int, default=0)
    p_cap.add_argument("--frame-zone", help="Override depth-0 frame boundary zone name (default: Update)")
    p_cap.add_argument("--ring", action="store_true", help="Ring buffer mode (keep most recent events)")
    p_cap.add_argument("--out", "--out-dir", dest="out", help="Output directory (default: $TMPDIR/sjprof_dst_<ts>)")
    p_cap.add_argument("--dstd", help="Path to dst-debugger/dstd")
    p_cap.add_argument("--top", type=int, default=20)
    p_cap.add_argument("--sort", choices=["self", "total", "cpu", "max", "calls"], default="self")
    p_cap.add_argument("--spikes", type=int, default=8)
    p_cap.add_argument("--no-perfetto", action="store_true")
    p_cap.add_argument("--no-speedscope", action="store_true")
    p_cap.add_argument("--no-html", action="store_true")
    p_cap.add_argument("--flamegraph", action="store_true", help="Also export interactive SVG flamegraphs")
    p_cap.add_argument("--flamegraph-kind", choices=["lua", "zones", "alloc"], default="lua")
    p_cap.add_argument("--tracy", action="store_true", help="Also export native Tracy .tracy file")
    p_cap.add_argument("--tracy-import", help="Explicit path to tracy-import-chrome binary")

    args = ap.parse_args(argv)

    if args.cmd == "report":
        for f in args.files:
            prof = parse_sjprof(f)
            print(format_report(prof, top_n=args.top, sort_by=args.sort, top_spikes=args.spikes))
        return 0
    if args.cmd == "perfetto":
        profs = [parse_sjprof(f) for f in args.files]
        info = export_perfetto(profs, args.out, max_events=args.max_events)
        print(f"Wrote Perfetto trace ({info['total_events']:,} events, {info['zone_events']:,} zones) -> {args.out}")
        return 0
    if args.cmd == "tracy":
        profs = [parse_sjprof(f) for f in args.files]
        info = export_tracy(profs, args.out, tracy_import=args.tracy_import, max_events=args.max_events)
        print(
            f"Wrote native Tracy capture ({info['tracy_bytes']:,} bytes, "
            f"{info['total_events']:,} events via {Path(info['importer']).name}) -> {args.out}"
        )
        return 0
    if args.cmd == "flamegraph":
        profs = [parse_sjprof(f) for f in args.files]
        vm_set = {s.strip() for s in args.vm_states.split(",") if s.strip()} if args.vm_states else None
        ex_set = {s.strip() for s in args.exclude_vm.split(",") if s.strip()} if args.exclude_vm else None
        info = export_flamegraph(
            profs,
            args.out,
            kind=args.kind,
            title=args.title,
            width=args.width,
            min_pct=args.min_pct,
            start_ms=args.start_ms,
            end_ms=args.end_ms,
            vm_states=vm_set,
            exclude_vm=ex_set,
            alloc_type=args.alloc_type,
            icicle=args.icicle,
        )
        print(f"Wrote interactive SVG flamegraph (kind={info['kind']}, {info['frames']:,} frames) -> {args.out}")
        return 0
    if args.cmd == "speedscope":
        prof = parse_sjprof(args.file)
        info = export_speedscope(prof, args.out, include_alloc=args.alloc)
        print(f"Wrote Speedscope JSON ({info['profiles']} profiles, {info['frames']} frames) -> {args.out}")
        return 0
    if args.cmd == "html":
        profs = [parse_sjprof(f) for f in args.files]
        export_html(profs, args.out, max_timeline_events=args.max_events)
        print(f"Wrote interactive HTML5 report -> {args.out}")
        return 0
    if args.cmd == "run":
        if args.script_args and args.script_args[0] == "--":
            args.script_args = args.script_args[1:]
        return cmd_run(args)
    if args.cmd == "capture":
        return cmd_capture(args)
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
