#!/usr/bin/env python3
"""CLI for DST multi-build codegen, drift verification, full binary verification & build comparison."""

from __future__ import annotations

import argparse
import json
import pathlib
import subprocess
import sys

if __package__ in (None, ""):
    sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[2]))

from tools.dst_build.codegen import (
    check_active_build_drift,
    generate_profiles,
    write_generated,
)
from tools.dst_build.compare_builds import compare_build_bundles
from tools.dst_build.port import _find_scripts_zips, port_dst_build
from tools.dst_build.schema import (
    DEFAULT_REPO,
    builds_root,
    discover_binary_triple,
    get_active_build_id,
    get_supported_build_ids,
    list_known_builds,
    load_active_build,
    load_build,
)
from tools.dst_build.store import render_compacted_tree, write_text_atomic
from tools.dst_build.verify_all import run_full_build_verification, verify_runtime_profiles


def compact_builds(repo: pathlib.Path, *, check: bool = False) -> int:
    """Re-derive shared luna_schema.json + common.json and compact every build."""
    active = load_active_build(repo)
    known = [(bid, *(lambda b: (b.meta, b.bindings))(load_build(bid, repo))) for bid in list_known_builds(repo)]
    root = builds_root(repo)
    rendered = render_compacted_tree(known, active.bindings)
    if check:
        drifted = [rel for rel, txt in rendered.items() if not (root / rel).is_file() or (root / rel).read_text("utf-8") != txt]
        if drifted:
            for rel in drifted:
                print(f"[FAIL] Non-canonical build manifest: dst/builds/{rel}", file=sys.stderr)
            return 1
        print(f"[OK] {len(rendered)} dst/builds JSON files are canonically compacted.")
        return 0
    for rel, txt in rendered.items():
        write_text_atomic(root / rel, txt)
    print(f"[OK] Compacted {len(known)} builds ({len(rendered)} JSON files under dst/builds/).")
    return 0


def verify_all_builds(repo: pathlib.Path, args: argparse.Namespace) -> int:
    """Run static 3-role verification across every supported DST build."""
    results = {}
    for bid in get_supported_build_ids(repo):
        root = args.dst_dir.resolve() / bid
        ok, report, errors = run_full_build_verification(
            load_build(bid, repo),
            discover_binary_triple(dst_dir=root),
            repo=repo,
            check_sha256=not args.no_sha256,
        )
        results[bid] = {"checks": report["checks"], "errors": errors}
        status = "PASS" if ok else f"FAIL ({len(errors)} errors)"
        print(f"  DST {bid}: {status} {report['checks']}")
        for error in errors[:20]:
            print(f"    [FAIL] {bid}: {error}", file=sys.stderr)
    if args.json:
        args.json.parent.mkdir(parents=True, exist_ok=True)
        write_generated(args.json, json.dumps(results, indent=2) + "\n")
    return int(any(r["errors"] for r in results.values()))


def verify_matrix(repo: pathlib.Path, args: argparse.Namespace) -> int:
    """Check every shipped profile against its own immutable binary set."""
    results = {}
    for bid in get_supported_build_ids(repo):
        root = args.dst_dir.resolve() / bid
        print(f"=== DST {bid} ===", flush=True)
        ok, report, errors = run_full_build_verification(
            load_build(bid, repo), discover_binary_triple(dst_dir=root),
            repo=repo, check_sha256=True,
        )
        results[bid] = {"checks": report["checks"], "errors": errors}
        if not ok:
            for error in errors:
                print(f"[FAIL] {bid} {error}", file=sys.stderr)
            continue
        print(f"  Role checks: {report['checks']}", flush=True)
        for tool, options in (
            ("verify_win64_rvas.py", []),
            ("verify_bin_cfg.py", ["--strict", "--require-dst", "--dll", str(args.dll), "--so", str(args.so)]),
        ):
            cmd = [sys.executable, str(repo / "tools" / tool), "--build", bid, "--dst-dir", str(root), *options]
            try:
                status = subprocess.run(cmd, cwd=repo, timeout=300)
            except subprocess.TimeoutExpired:
                errors.append(f"{tool} timed out")
            else:
                if status.returncode:
                    errors.append(f"{tool} exited with {status.returncode}")
    if args.json:
        args.json.parent.mkdir(parents=True, exist_ok=True)
        write_generated(args.json, json.dumps(results, indent=2) + "\n")
    for bid, result in results.items():
        print(f"{bid}: {result['errors'] or 'PASS'}")
    return int(any(r["errors"] for r in results.values()))


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="StarveJIT DST multi-build profile tool")
    ap.add_argument("--repo", type=pathlib.Path, default=DEFAULT_REPO)
    sub = ap.add_subparsers(dest="cmd", required=True)

    for cmd_name, cmd_help in (
        ("generate", "Generate C .inc slices for a DST build"),
        ("codegen", "Regenerate C .inc slices across all supported DST builds (or --build)"),
    ):
        p_gen = sub.add_parser(cmd_name, help=cmd_help)
        selection = p_gen.add_mutually_exclusive_group()
        selection.add_argument("--build", default=None, help="Build ID (default: active build)")
        selection.add_argument("--all", action="store_true", help="Regenerate every supported build")
        p_gen.add_argument(
            "--set-active",
            action="store_true",
            help="Also update dst/builds/active_build.json and active_*.inc redirectors",
        )

    p_compact = sub.add_parser("compact", help="Compact dst/builds JSON manifests against luna_schema.json & common.json")
    p_compact.add_argument("--check", action="store_true", help="Verify canonical compaction without writing files")

    sub.add_parser("check-drift", help="Verify zero drift between active build.json and repo files")

    p_ver = sub.add_parser("verify", help="Verify all 3 role binaries against a DST build profile")
    p_ver.add_argument("--build", default=None, help="Build ID (default: active build)")
    p_ver.add_argument("--dst-dir", default=None, help="Directory holding all 3 binaries")
    p_ver.add_argument("--bin-lin", default=None, help="Path to Linux dedicated server ELF64")
    p_ver.add_argument("--bin-srv", default=None, help="Path to Win64 dedicated server EXE")
    p_ver.add_argument("--bin-cli", default=None, help="Path to Win64 client EXE")
    p_ver.add_argument("--check-sha256", action="store_true", help="Require exact SHA-256 match")

    p_vall = sub.add_parser("verify-all", help="Verify all supported DST build profiles against <dst-dir>/<build>")
    p_vall.add_argument("--dst-dir", type=pathlib.Path, required=True, help="Directory containing a folder per build ID")
    p_vall.add_argument("--no-sha256", action="store_true", help="Skip SHA-256 check")
    p_vall.add_argument("--json", type=pathlib.Path, default=None, help="Write per-build verification summary")

    libs = argparse.ArgumentParser(add_help=False)
    libs.add_argument("--so", type=pathlib.Path, help="Linux engine library (default: lib/libstarvejit_dst.so)")
    libs.add_argument("--dll", type=pathlib.Path, help="Windows engine library (default: lib/win64/dbghelp.dll)")
    sub.add_parser("check-runtime", parents=[libs], help="Require the release profiles in both built libraries")
    p_matrix = sub.add_parser("matrix", parents=[libs], help="Verify all shipped profiles, Windows bindings and strict CFG checks")
    p_matrix.add_argument("--dst-dir", type=pathlib.Path, required=True, help="Directory containing a folder per build ID")
    p_matrix.add_argument("--json", type=pathlib.Path, help="Write a per-build summary")

    p_cmp = sub.add_parser("compare", help="Offline comparison between two checked-in DST builds")
    p_cmp.add_argument("--old-build", required=True)
    p_cmp.add_argument("--new-build", required=True)
    p_cmp.add_argument("--json", type=pathlib.Path, default=None)

    p_port = sub.add_parser(
        "port",
        aliases=["upgrade"],
        help="Auto-solve 3-role RVAs, layouts, contracts & prologues for a new DST build (fail-closed)",
    )
    p_port.add_argument("--from", dest="from_build", default=None, help="Reference DST build ID (default: active build)")
    p_port.add_argument("--to", dest="to_build", required=True, help="Target DST build ID")
    p_port.add_argument("--dst-dir", type=pathlib.Path, default=None, help="Directory holding target 3-role binaries")
    p_port.add_argument("--bin-lin", type=pathlib.Path, default=None, help="Target Linux server ELF64")
    p_port.add_argument("--bin-srv", type=pathlib.Path, default=None, help="Target Win64 server EXE")
    p_port.add_argument("--bin-cli", type=pathlib.Path, default=None, help="Target Win64 client EXE")
    p_port.add_argument(
        "--from-dst-dir",
        type=pathlib.Path,
        default=None,
        help="Directory holding reference --from 3-role binaries (default: <dst-dir>/../<from>)",
    )
    p_port.add_argument(
        "--alt-win-srv",
        type=pathlib.Path,
        action="append",
        default=[],
        help="Alternate Authenticode-signed Win64 server EXE (e.g. Steam App 343050 vs 322330)",
    )
    p_port.add_argument(
        "--scripts-zip",
        type=pathlib.Path,
        action="append",
        default=[],
        help="Target scripts.zip path(s) (auto-discovered under --dst-dir if omitted)",
    )
    p_port.add_argument(
        "--out-dir",
        type=pathlib.Path,
        default=None,
        help="Write candidate build.json/bindings.json/*.inc here instead of dst/builds/<to>",
    )
    p_port.add_argument("--json", type=pathlib.Path, default=None, help="Write detailed JSON port/audit report")
    p_port.add_argument("--set-active", action="store_true", help="Promote --to if 100%% of fail-closed gates pass")
    p_port.add_argument(
        "--allow-semantic-diffs",
        action="store_true",
        help="Acknowledge audited CRITICAL C++ semantic diffs after updating engine .inc contracts",
    )

    args = ap.parse_args(argv)
    repo = args.repo.resolve()

    if args.cmd in ("matrix", "check-runtime"):
        args.so = args.so.resolve() if args.so else repo / "lib/libstarvejit_dst.so"
        args.dll = args.dll.resolve() if args.dll else repo / "lib/win64/dbghelp.dll"
        issues = check_active_build_drift(load_active_build(repo), repo)
        issues.extend(verify_runtime_profiles(args.so, args.dll, repo))
        if issues:
            for issue in issues:
                print(f"[FAIL] {issue}", file=sys.stderr)
            return 1
        if args.cmd == "matrix":
            return verify_matrix(repo, args)
        print("[OK] Runtime profiles for all roles:", ", ".join(get_supported_build_ids(repo)))
        return 0

    if args.cmd in ("generate", "codegen"):
        if args.all and args.set_active:
            ap.error("--all cannot be combined with --set-active")
        bid = args.build or get_active_build_id(repo)
        all_builds = args.all or (args.cmd == "codegen" and not args.build and not args.set_active)
        written = generate_profiles(repo, bid, set_active=args.set_active, all_builds=all_builds)
        label = ", ".join(get_supported_build_ids(repo)) if all_builds or args.set_active else bid
        print(f"[OK] Generated {len(written)} profile files for DST {label}.")
        return 0

    if args.cmd == "compact":
        return compact_builds(repo, check=args.check)

    if args.cmd == "verify-all":
        return verify_all_builds(repo, args)

    if args.cmd == "check-drift":
        bundle = load_active_build(repo=repo)
        issues = check_active_build_drift(bundle, repo=repo)
        if issues:
            print(f"[FAIL] Active DST Build {bundle.build_id} drift detected:", file=sys.stderr)
            for msg in issues:
                print(f"  - {msg}", file=sys.stderr)
            return 1
        print(f"[OK] Zero drift for active DST Build {bundle.build_id}.")
        return 0

    if args.cmd == "verify":
        bid = args.build or get_active_build_id(repo)
        bundle = load_build(bid, repo=repo)
        triple = discover_binary_triple(
            bin_lin=args.bin_lin,
            bin_srv=args.bin_srv,
            bin_cli=args.bin_cli,
            dst_dir=args.dst_dir,
        )
        ok, report, errors = run_full_build_verification(
            bundle, triple, repo=repo, check_sha256=args.check_sha256
        )
        print(f"=== StarveJIT Multi-Role Static Verification (DST Build {bid}) ===")
        for role, desc in report["identities"].items():
            print(f"  [{role}] {desc}")
        if report["checks"]:
            c = report["checks"]
            print(
                f"  Coverage: luna_tables={c['luna_tables_verified']} "
                f"injector_oracle={c['injector_oracle_checks']} "
                f"win64_client={c['win64_client_checks']} "
                f"linux_engine={c['linux_engine_checks']} "
                f"struct_layouts={c.get('struct_layout_checks', 0)}"
            )
        if not ok:
            print(f"\n[FAIL] {len(errors)} verification error(s):", file=sys.stderr)
            for e in errors[:50]:
                print(f"  - {e}", file=sys.stderr)
            if len(errors) > 50:
                print(f"  ... and {len(errors) - 50} more", file=sys.stderr)
            return 1
        print(f"\n[PASS] 100% of multi-role static checks passed for DST Build {bid}.")
        return 0

    if args.cmd == "compare":
        old_b = load_build(args.old_build, repo=repo)
        new_b = load_build(args.new_build, repo=repo)
        diff = compare_build_bundles(old_b, new_b)
        print(f"=== Offline Build Comparison: {old_b.build_id} -> {new_b.build_id} ===")
        print(f"  Contract changes: {len(diff['contract_diffs'])} {diff['contract_diffs']}")
        print(f"  Typed ABI layout changes: {len(diff['layout_diffs'])}")
        for ld in diff["layout_diffs"]:
            st = ld.get("status", "changed")
            dstr = f"{ld['delta']:+#x}" if ld["delta"] is not None else st
            print(f"    - {ld['class']} [{ld['abi']}].{ld['field']} ({st}): {ld['old']} -> {ld['new']} ({dstr})")
        print(f"  Luna<T> method table changes: {len(diff['luna_method_table_diffs'])}")
        for md in diff["luna_method_table_diffs"]:
            print(
                f"    - {md['role']} {md['class']} ({md['status']}): "
                f"{md['old_count']} -> {md['new_count']} "
                f"(+{md['added_methods']}, -{md['removed_methods']}, reordered={md['reordered']})"
            )
        print(f"  Changed engine RVA counts: {diff['changed_counts']}")
        for scope, kd in diff.get("symbol_key_diffs", {}).items():
            if kd["added"] or kd["removed"]:
                print(f"    - {scope} symbol keys: +{kd['added']} -{kd['removed']}")
        for scope, delta in diff["hook_diffs"].items():
            print(f"  {scope}: {delta['changed']} changed, "
                  f"{len(delta['added'])} added, {len(delta['removed'])} removed")
        if args.json:
            args.json.parent.mkdir(parents=True, exist_ok=True)
            write_generated(args.json, json.dumps(diff, indent=2) + "\n")
        return 0

    if args.cmd in ("port", "upgrade"):
        from_bid = args.from_build or get_active_build_id(repo)
        from_dir = args.from_dst_dir
        if from_dir is None and args.dst_dir is not None:
            cand = args.dst_dir.resolve().parent / from_bid
            if cand.is_dir():
                from_dir = cand
        if from_dir is None:
            ap.error("--from-dst-dir is required when <dst-dir>/../<from> does not exist")
        old_paths = discover_binary_triple(dst_dir=from_dir)
        new_paths = discover_binary_triple(
            bin_lin=args.bin_lin,
            bin_srv=args.bin_srv,
            bin_cli=args.bin_cli,
            dst_dir=args.dst_dir,
        )
        old_zips = _find_scripts_zips(from_dir)
        new_zips = list(args.scripts_zip) or _find_scripts_zips(args.dst_dir)
        ready_ok, _, report = port_dst_build(
            from_bid,
            args.to_build,
            old_paths,
            new_paths,
            repo=repo,
            out_dir=args.out_dir,
            alt_win_srv_paths=args.alt_win_srv,
            old_scripts_zip=old_zips[0] if old_zips else None,
            new_scripts_zips=new_zips,
            set_active=args.set_active,
            allow_semantic_diffs=args.allow_semantic_diffs,
        )
        print(f"=== StarveJIT Intelligent Multi-Role Port: {from_bid} -> {args.to_build} ===")
        print(f"  Output directory:       {report['output_dir']}")
        print(f"  Solver stats:           {report['solver_stats']}")
        print(f"  Contract changes ({len(report['contract_diffs'])}):   {report['contract_diffs']}")
        print(f"  Struct layout diffs:    {len(report['layout_diffs'])} (warnings={len(report['layout_warnings'])})")
        for ld in report["layout_diffs"]:
            dstr = f"{ld['delta']:+#x}" if ld["delta"] is not None else ld.get("status", "changed")
            print(f"    - {ld['class']}[{ld['abi']}].{ld['field']}: {ld['old']} -> {ld['new']} ({dstr})")
        print(f"  Luna<T> table diffs:    {len(report['luna_table_diffs'])}")
        if report["scripts_diff"]:
            sd = report["scripts_diff"]
            print(
                f"  scripts.zip Lua diff:   +{len(sd['added'])} -{len(sd['removed'])} ~{len(sd['modified'])} modified"
            )
        print(f"  Static check coverage:  {report['verification_checks']}")
        print(f"  Unresolved RVAs:        {len(report['unresolved_rvas'])}")
        for u in report["unresolved_rvas"][:20]:
            print(f"    [UNRESOLVED] {u['role']} {u['symbol']}: old={u['old_rva']} ({u['method']})")
        print(f"  Verification errors:    {len(report['verification_errors'])}")
        for ve in report["verification_errors"][:25]:
            print(f"    [VERIFY FAIL] {ve}")
        crit = report["critical_semantic_changes"]
        print(
            f"  Semantic C++ body diffs: {len(crit)} CRITICAL, {report['info_semantic_changes_count']} INFO"
        )
        for sc in crit[:20]:
            print(
                f"    [SEMANTIC] {sc['role']} {sc['symbol']} ({sc['old_rva']}->{sc['new_rva']}, "
                f"sz {sc['old_size']}->{sc['new_size']}B, sim={sc['similarity']})"
            )
        if args.json:
            args.json.parent.mkdir(parents=True, exist_ok=True)
            write_generated(args.json, json.dumps(report, indent=2) + "\n")
        if not ready_ok:
            print(
                "\n[REVIEW REQUIRED] Candidate profile generated, but fail-closed gate blocked activation "
                "(inspect unresolved RVAs / verification errors / CRITICAL semantic C++ body diffs above).",
                file=sys.stderr,
            )
            return 1
        print(f"\n[PASS] DST Build {args.to_build} ported and passed 100% of static & semantic gates.")
        return 0

    return 1


if __name__ == "__main__":
    raise SystemExit(main())
