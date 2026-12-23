"""Comprehensive multi-role static binary verifier for DST build profiles."""

from __future__ import annotations

import pathlib
import re
import struct
import subprocess
from typing import Dict, List, Optional, Set, Tuple

from .pe_elf import ELF64Image, PE64Image
from .prologues import disassemble_windows_batch, verify_build_prologues, verify_stolen_window
from .schema import BuildBundle, DEFAULT_REPO, get_supported_build_ids, hex_int, verify_triple_identities

NON_RVA_LINUX_MACROS = {"DST_OFF_NETCOMP_TYPEID", "DST_OFF_RODATA_SIZE"}
ACTIVE_INC_MAP = {
    "active_meta.inc": "meta.inc",
    "active_linux_rvas.inc": "linux_rvas.inc",
    "active_linux_hooks.inc": "linux_hooks.inc",
    "active_win64_rvas.inc": "win64_rvas.inc",
    "active_win64_hooks.inc": "win64_hooks.inc",
    "active_win64_client.inc": "win64_client.inc",
}


def verify_runtime_profiles(so: pathlib.Path, dll: pathlib.Path, repo: pathlib.Path = DEFAULT_REPO) -> List[str]:
    """Check the per-profile startup labels linked into the actual package inputs.

    A stale pgo_out can have the same StarveJIT version as a new release.
    These strings are emitted by each compiled Linux entry and both Windows
    roles. Metadata alone cannot establish that all were linked.
    """
    expected = set(get_supported_build_ids(repo))
    try:
        linux, win = so.read_bytes(), dll.read_bytes()
    except OSError as exc:
        return [str(exc)]
    issues = []
    for path, data, role, prefix in (
        (so, linux, "linux_server", b"[StarveJIT] Injected into DST Dedicated Server"),
        (dll, win, "windows_server", b"DST Dedicated Server x64"),
        (dll, win, "windows_client", b"DST Client x64"),
    ):
        labels = re.findall(re.escape(prefix) + rb" \(build ([0-9]+)\)", data)
        found = {label.decode("ascii") for label in labels}
        if found != expected:
            issues.append(f"{path}: {role} missing {sorted(expected - found)}, "
                          f"unexpected {sorted(found - expected)}. Rebuild the selected artifacts.")
    return issues


def _read_expanded_inc(
    path: pathlib.Path,
    _seen: Optional[Set[pathlib.Path]] = None,
    bundle: Optional[BuildBundle] = None,
) -> str:
    rp = path.resolve()
    if bundle is not None and rp.name in ACTIVE_INC_MAP:
        rp = (bundle.build_dir / ACTIVE_INC_MAP[rp.name]).resolve()
    seen = set() if _seen is None else _seen
    if rp in seen:
        raise ValueError(f"Circular .inc include: {path}")
    inc_re = re.compile(r'^\s*#\s*include\s+"([^"]+\.inc)"\s*(?:/\*.*?\*/\s*|//[^\n]*)?$')
    out: List[str] = []
    for line in rp.read_text(encoding="utf-8").splitlines(keepends=True):
        m = inc_re.match(line.rstrip("\r\n"))
        if m:
            child = _read_expanded_inc((rp.parent / m.group(1)).resolve(), seen | {rp}, bundle=bundle)
            out.append(child)
            if child and not child.endswith("\n"):
                out.append("\n")
        else:
            out.append(line)
    return "".join(out)


def _strip_comments(src: str) -> str:
    return re.sub(r"/\*.*?\*/|//[^\n]*", "", src, flags=re.S)


def extract_c_int_defines(src: str) -> Dict[str, int]:
    raw_defs: Dict[str, str] = {}
    for m in re.finditer(r"^\s*#define\s+((?:SJ|DST)_[A-Za-z0-9_]+)\s+([^\n\\]+)", src, re.M):
        raw_defs[m.group(1)] = m.group(2).strip()
    defs: Dict[str, int] = {}

    def eval_def(k: str, seen: Set[str]) -> Optional[int]:
        if k in defs:
            return defs[k]
        expr = re.sub(r"\b(0x[0-9a-fA-F]+|\d+)[uUlL]+\b", r"\1", raw_defs[k])
        expr = re.sub(
            r"\b(?:SJ|DST)_[A-Za-z0-9_]+\b",
            lambda mm: str(eval_def(mm.group(0), seen | {mm.group(0)}))
            if mm.group(0) in raw_defs and mm.group(0) not in seen
            else mm.group(0),
            expr,
        )
        if re.fullmatch(r"[0-9a-fA-FxX\s+\-()/*|&<>]+", expr):
            val = int(eval(expr, {"__builtins__": {}}, {}))
            defs[k] = val
            return val
        return None

    for k in raw_defs:
        eval_def(k, {k})
    return defs


def preprocess_sj_conditionals(src: str, defs: Dict[str, int]) -> str:
    """Evaluate `#if / #elif / #else / #endif` blocks referencing `SJ_*` build/layout macros
    and expand `SJ_(LIN|WIN)_SIG_*` comma-separated prologue byte-list macros."""
    sig_macros: Dict[str, str] = {
        m.group(1): m.group(2).strip()
        for m in re.finditer(r"^\s*#define\s+(SJ_(?:LIN|WIN)_SIG_\w+)\s+([^\n\\]+)", src, re.M)
    }

    def eval_cond(expr: str) -> Optional[bool]:
        if not re.search(r"\bSJ_(?:DST|PHYS|ANIM|EM|LIN|WIN)_\w+\b", expr):
            return None
        py = expr
        py = re.sub(
            r"\bdefined\s*\(\s*(\w+)\s*\)|\bdefined\s+(\w+)",
            lambda m: "1" if (m.group(1) or m.group(2)) in defs else "0",
            py,
        )
        py = re.sub(r"\b(0x[0-9a-fA-F]+|\d+)[uUlL]+\b", r"\1", py)
        py = re.sub(
            r"\b[A-Za-z_]\w*\b",
            lambda m: str(defs[m.group(0)]) if m.group(0) in defs else m.group(0),
            py,
        )
        py = py.replace("&&", " and ").replace("||", " or ")
        py = re.sub(r"!(?!=)", " not ", py)
        try:
            return bool(eval(py, {"__builtins__": {}}, {}))
        except Exception:
            return None

    # Stack entries: (managed: bool, parent_active: bool, branch_active: bool, matched_any: bool)
    stack: List[Tuple[bool, bool, bool, bool]] = []
    out: List[str] = []
    dir_re = re.compile(r"^\s*#\s*(if|ifdef|ifndef|elif|else|endif)\b(.*)$")

    for line in src.splitlines(keepends=True):
        parent_active = stack[-1][2] if stack else True
        m = dir_re.match(line.rstrip("\r\n"))
        if m:
            kw, rest = m.group(1), m.group(2).strip()
            if kw in ("if", "ifdef", "ifndef"):
                val = eval_cond(rest) if kw == "if" else None
                if not parent_active:
                    stack.append((True, False, False, True))
                    continue
                if val is not None:
                    stack.append((True, True, val, val))
                    continue
                stack.append((False, True, True, False))
                out.append(line)
                continue
            if kw == "elif" and stack:
                managed, p_act, _, matched = stack[-1]
                if managed:
                    if not p_act or matched:
                        stack[-1] = (True, p_act, False, True)
                    else:
                        v = bool(eval_cond(rest))
                        stack[-1] = (True, True, v, v)
                    continue
                out.append(line)
                continue
            if kw == "else" and stack:
                managed, p_act, _, matched = stack[-1]
                if managed:
                    stack[-1] = (True, p_act, p_act and not matched, True)
                    continue
                out.append(line)
                continue
            if kw == "endif" and stack:
                managed, _, _, _ = stack.pop()
                if managed:
                    continue
                out.append(line)
                continue
        if parent_active:
            if sig_macros and not line.lstrip().startswith("#"):
                line = re.sub(
                    r"\bSJ_(?:LIN|WIN)_SIG_\w+\b",
                    lambda mm: sig_macros.get(mm.group(0), mm.group(0)),
                    line,
                )
            out.append(line)
    return "".join(out)


def parse_c_byte_list(raw_list: str, defs: Dict[str, int]) -> Optional[bytes]:
    expanded = re.sub(
        r"\bSJ_REL32_BYTES\s*\(\s*([^,]+?)\s*,\s*([^)]+?)\s*\)",
        r"(((\1) - (\2)) & 0xff), ((((\1) - (\2)) >> 8) & 0xff), ((((\1) - (\2)) >> 16) & 0xff), ((((\1) - (\2)) >> 24) & 0xff)",
        raw_list,
    )
    vals: List[int] = []
    for tok in expanded.split(","):
        t = tok.strip()
        if not t:
            continue
        t = re.sub(r"\(\s*(?:unsigned\s+char|uint8_t)\s*\)", "", t)
        t = re.sub(r"\b(0x[0-9a-fA-F]+|\d+)[uUlL]+\b", r"\1", t)
        t = re.sub(
            r"\b(?:SJ|DST)_[A-Za-z0-9_]+\b",
            lambda mm: str(defs[mm.group(0)]) if mm.group(0) in defs else mm.group(0),
            t,
        )
        if not re.fullmatch(r"[0-9a-fA-FxX\s+\-()/*|&<>]+", t):
            return None
        try:
            vals.append(int(eval(t, {"__builtins__": {}}, {})) & 0xFF)
        except Exception:
            return None
    return bytes(vals)


def verify_luna_tables(
    bundle: BuildBundle,
    lin_img: ELF64Image,
    srv_img: PE64Image,
    cli_img: PE64Image,
) -> Tuple[int, List[str]]:
    errors: List[str] = []
    checked = 0
    luna_order: List[str] = bundle.bindings["luna_class_order"]
    luna_tables = bundle.bindings["luna_tables"]
    thunk_sig = bytes.fromhex("48895c2408574883ec20ba0100000048")

    role_imgs = [
        ("linux_server", lin_img),
        ("windows_server", srv_img),
        ("windows_client", cli_img),
    ]
    for role, img in role_imgs:
        rtables = luna_tables[role]
        for cls_name in luna_order:
            spec = rtables[cls_name]
            reg_rva = hex_int(spec["reg_table_rva"])
            tag_rva = hex_int(spec["tag_rva"])
            thunk_rva = hex_int(spec["thunk_rva"])
            vtbl_rva = hex_int(spec["vtbl_rva"])
            entries, err = img.parse_luna_reg_table(reg_rva)
            if err is not None or entries is None:
                errors.append(f"{role} Luna<{cls_name}> (0x{reg_rva:x}): {err}")
                continue
            exp_methods = spec["methods"]
            got_methods = [[e["name"], e["kind"]] for e in entries]
            if got_methods != exp_methods:
                errors.append(
                    f"{role} Luna<{cls_name}> method table mismatch: got {len(got_methods)} vs expected {len(exp_methods)}"
                )
            tag_ptr = img.read_ptr_rva(tag_rva)
            tag_str = img.read_cstr_rva(tag_ptr) if tag_ptr else None
            if tag_str != cls_name:
                errors.append(
                    f"{role} Luna<{cls_name}> tag_rva 0x{tag_rva:x} -> {tag_str!r} != {cls_name!r}"
                )
            if img.is_pe:
                if img.read_rva(thunk_rva, 16) != thunk_sig:
                    errors.append(f"{role} Luna<{cls_name}> thunk 0x{thunk_rva:x} prologue mismatch")
                if vtbl_rva and img.sec_of_rva(vtbl_rva) != ".rdata":
                    errors.append(f"{role} Luna<{cls_name}> vtbl 0x{vtbl_rva:x} not in .rdata")
            checked += 1

    return checked, errors


def verify_injectors_and_oracles(
    bundle: BuildBundle,
    lin_img: ELF64Image,
    srv_img: PE64Image,
    cli_img: PE64Image,
) -> Tuple[int, List[str]]:
    errors: List[str] = []
    checks = 0
    endbr = b"\xf3\x0f\x1e\xfa"

    # 1. Linux Lua symbols, injector helpers & oracle stolen prologues
    lin_lua = {k: hex_int(v) for k, v in bundle.bindings["linux_lua_symbols"].items()}
    lin_hlp = {k: hex_int(v) for k, v in bundle.bindings["linux_inject_helpers"].items()}
    lin_all = {**lin_lua, **lin_hlp}

    for nm, rva in lin_all.items():
        checks += 1
        if nm == "simlua_file":
            s = lin_img.read_cstr_rva(rva) or ""
            if "simluaproxy.cpp" not in s:
                errors.append(f"linux_server simlua_file 0x{rva:x}: got {s!r}")
        elif nm == "updategc_collect_ret":
            cs = lin_img.read_rva(rva - 5, 5)
            if not cs or cs[0] != 0xE8:
                errors.append(f"linux_server updategc_collect_ret 0x{rva:x}: not preceded by call rel32")
            else:
                tgt = rva + struct.unpack_from("<i", cs, 1)[0]
                if tgt != lin_all["lua_gc"]:
                    errors.append(
                        f"linux_server updategc_collect_ret 0x{rva:x}: calls 0x{tgt:x} != lua_gc 0x{lin_all['lua_gc']:x}"
                    )
        else:
            if lin_img.read_rva(rva, 4) != endbr:
                errors.append(f"linux_server {nm} 0x{rva:x}: missing endbr64 prologue")

    for oh in bundle.bindings["linux_oracle_hooks"]:
        checks += 1
        nm = oh["name"]
        rva = lin_all[nm]
        exp_sig = bytes.fromhex(oh["sig"].replace(" ", ""))
        if len(exp_sig) != oh["sig_len"]:
            errors.append(f"linux_oracle {nm}: sig_len {oh['sig_len']} != len(sig) {len(exp_sig)}")
            continue
        got = lin_img.read_rva(rva, len(exp_sig))
        if got != exp_sig:
            errors.append(
                f"linux_oracle {nm} 0x{rva:x}: bytes {got.hex() if got else None} != {exp_sig.hex()}"
            )
            continue
        if oh["reloc_off"] >= 0:
            disp_pos = 4 + int(oh["reloc_off"])
            disp = struct.unpack_from("<i", got, disp_pos)[0]
            tgt = rva + disp_pos + 4 + disp
            exp_tgt = (
                lin_all["luaG_errormsg"]
                if oh["reloc_target"] == "luaG_errormsg"
                else hex_int(oh["reloc_target"])
            )
            if tgt != exp_tgt:
                errors.append(
                    f"linux_oracle {nm} 0x{rva:x}: rel32 target 0x{tgt:x} != expected 0x{exp_tgt:x}"
                )

    # 2. Win64 Lua symbols, injector hooks, stdlib & oracle hooks
    # The normal exit list belongs to the executable's CRT. The server
    # statically imports both the proxy and the SDK until after it runs.
    imports = {(dll, name) for dll, _, name in srv_img.iat_map().values()}
    for dll, name in (("msvcr90.dll", "_onexit"), ("msvcr90.dll", "exit"),
                      ("steam_api64.dll", "SteamGameServer_Shutdown")):
        checks += 1
        if (dll, name) not in imports:
            errors.append(f"windows_server: check Steam shutdown lifecycle, missing import {dll}!{name}")
    checks += 1
    if not any(dll == "dbghelp.dll" for dll, _ in imports):
        errors.append("windows_server: dbghelp.dll is no longer a load-time dependency")

    wlua_cli = {k: hex_int(v) for k, v in bundle.bindings["win64_lua_symbols"]["windows_client"].items()}
    wlua_srv = {k: hex_int(v) for k, v in bundle.bindings["win64_lua_symbols"]["windows_server"].items()}
    whlp_cli = {k: hex_int(v) for k, v in bundle.bindings["win64_inject_helpers"]["windows_client"].items()}
    whlp_srv = {k: hex_int(v) for k, v in bundle.bindings["win64_inject_helpers"]["windows_server"].items()}
    wall_cli = {**wlua_cli, **whlp_cli}
    wall_srv = {**wlua_srv, **whlp_srv}

    for e in bundle.bindings["win64_inject_hooks"]:
        nm = e["name"]
        sig = bytes.fromhex(e["sig"].replace(" ", ""))
        for role, img, sym_map in (("windows_client", cli_img, wall_cli), ("windows_server", srv_img, wall_srv)):
            checks += 1
            rva = sym_map[nm]
            got = img.read_rva(rva, 4)
            if got != sig:
                errors.append(f"{role} inject {nm} 0x{rva:x}: got {got.hex() if got else None} != {sig.hex()}")

    for role, img, sym_map in (("windows_client", cli_img, wall_cli), ("windows_server", srv_img, wall_srv)):
        checks += 2
        s = img.read_cstr_rva(sym_map["simlua_file"]) or ""
        if "simluaproxy.cpp" not in s:
            errors.append(f"{role} simlua_file 0x{sym_map['simlua_file']:x}: got {s!r}")
        ret_rva = sym_map["updategc_collect_ret"]
        cs = img.read_rva(ret_rva - 5, 5)
        if not cs or cs[0] != 0xE8 or (ret_rva + struct.unpack_from("<i", cs, 1)[0]) != sym_map["lua_gc"]:
            errors.append(f"{role} updategc_collect_ret 0x{ret_rva:x}: does not follow call lua_gc")

        # Oracle 9-byte lua_error signature & call target check
        checks += 1
        err_rva = sym_map["lua_error"]
        err_sig = bytes.fromhex(bundle.bindings["win64_oracle_lua_error_sig"][role].replace(" ", ""))
        got_err = img.read_rva(err_rva, 9)
        if got_err != err_sig:
            errors.append(
                f"{role} oracle lua_error 0x{err_rva:x}: got {got_err.hex() if got_err else None} != {err_sig.hex()}"
            )
        elif got_err[4] != 0xE8 or (err_rva + 9 + struct.unpack_from("<i", got_err, 5)[0]) != sym_map["luaG_errormsg"]:
            errors.append(f"{role} oracle lua_error 0x{err_rva:x}: call target != luaG_errormsg")

    oracle_helper_sigs = {
        "lua_gettop": "488b4110",
        "lua_settop": "4c8bc185",
        "lua_type": "4883ec28",
        "lua_tonumber": "4883ec38",
        "lua_toboolean": "4883ec28",
        "lua_tolstring": "48895c24",
        "lua_getupvalue": "4883ec28",
        "lua_sethook": "418bc048",
        "lua_getstack": "4c8b4928",
        "lua_getlocal": "48895c24",
        "lua_getinfo": "48895c24",
        "luaG_errormsg": "48895c24",
    }
    for nm, shex in oracle_helper_sigs.items():
        sig = bytes.fromhex(shex)
        for role, img, sym_map in (("windows_client", cli_img, wall_cli), ("windows_server", srv_img, wall_srv)):
            checks += 1
            rva = sym_map[nm]
            if img.read_rva(rva, 4) != sig:
                errors.append(f"{role} oracle helper {nm} 0x{rva:x}: prologue mismatch")

    for oh in bundle.bindings["win64_oracle_hooks"]:
        if oh["direct_only"]:
            continue
        nm = oh["name"]
        sig = bytes.fromhex(oh["sig"].replace(" ", ""))
        slen = int(oh["stolen_len"])
        for role, img, sym_map in (("windows_client", cli_img, wall_cli), ("windows_server", srv_img, wall_srv)):
            checks += 1
            rva = sym_map[nm]
            got = img.read_rva(rva, slen)
            if got != sig[:slen]:
                errors.append(
                    f"{role} oracle {nm} 0x{rva:x}: got {got.hex() if got else None} != {sig[:slen].hex()}"
                )

    return checks, errors


def verify_win64_client_exclusive(
    bundle: BuildBundle,
    cli_img: PE64Image,
) -> Tuple[int, List[str]]:
    errors: List[str] = []
    checks = 0
    cfg = bundle.client_render_bindings()
    rvas = {k: hex_int(v) for k, v in cfg["rvas"].items()}
    sigs = {k: bytes.fromhex(v.replace(" ", "")) for k, v in cfg["signatures"].items()}

    # Check both ends of the simulation's time copy and the adjacent time
    # and UI fields used to construct the renderer's snapshot.
    layouts = bundle.meta["layouts"]
    component = layouts["cAnimStateComponent"]["win64_msvc"]
    drawable = layouts["cDrawableAnim"]["win64_msvc"]
    for field, site, expected in (
        ("cAnimStateComponent.time", rvas["anim_time_copy"] + 2, struct.pack("<B", hex_int(component["time"]))),
        ("cDrawableAnim.time", rvas["anim_time_copy"] + 5, struct.pack("<I", hex_int(drawable["time"]))),
        ("cDrawableAnim.time", rvas["anim_render_ui"] - 10, struct.pack("<I", hex_int(drawable["time"]))),
        ("cDrawableAnim.ui", rvas["anim_render_ui"] + 3, struct.pack("<I", hex_int(drawable["ui"]))),
    ):
        if cli_img.read_rva(site, len(expected)) != expected:
            errors.append(f"windows_client {field} offset disagrees with the copy at {site:#x}")
        checks += 1
    eng_g_netmgr = hex_int(bundle.bindings["win64_engine_profiles"]["windows_client"]["g_netmgr"])
    if hex_int(cfg["g_netmgr"]) != eng_g_netmgr:
        errors.append(
            f"win64_client g_netmgr 0x{hex_int(cfg['g_netmgr']):x} != win64_engine g_netmgr 0x{eng_g_netmgr:x}"
        )
    checks += 1

    # Verify byte signatures
    for field_nm, sig_hex in cfg["byte_checks"].items():
        checks += 1
        rva = rvas[field_nm]
        exp = sigs[sig_hex] if sig_hex in sigs else bytes.fromhex(sig_hex.replace(" ", ""))
        got = cli_img.read_rva(rva, len(exp))
        if got != exp:
            errors.append(
                f"windows_client {field_nm} (0x{rva:x}): got {got.hex() if got else None} != {exp.hex()}"
            )

    # The renderer reads these globals through RIP-relative loads/stores.
    # A different in-range .data address could select the wrong shader or counter.
    for field, displacement, target in cfg["render_references"]:
        checks += 1
        offset = rvas[field] + displacement
        raw = cli_img.read_rva(offset, 4)
        resolved = offset + 4 + struct.unpack("<i", raw)[0] if raw else None
        if resolved != rvas[target] or cli_img.sec_of_rva(rvas[target]) != ".data":
            errors.append(f"windows_client {field}+{displacement} does not reference {target} in .data")

    # Verify vtable slots
    for vt_field, slot_idx, fn_field in cfg["vtable_checks"]:
        checks += 1
        vt_rva = rvas[vt_field]
        fn_rva = rvas[fn_field]
        got_fn = cli_img.read_ptr_rva(vt_rva + int(slot_idx) * 8)
        if got_fn != fn_rva:
            errors.append(
                f"windows_client vtable {vt_field}[{slot_idx}] (0x{vt_rva + int(slot_idx)*8:x}): "
                f"got {hex(got_fn) if got_fn is not None else None} != 0x{fn_rva:x} ({fn_field})"
            )

    # Verify data global section placement
    if cli_img.sec_of_rva(rvas["destruct_min_bits"]) != ".data":
        errors.append(f"windows_client destruct_min_bits 0x{rvas['destruct_min_bits']:x} not in .data")
    checks += 1

    # Verify GLESv2 IAT slots by exact DLL name + ordinal in PE Import Directory!
    iat = cli_img.iat_map()
    for field_nm, spec in cfg["iat_imports"].items():
        checks += 1
        rva = rvas[field_nm]
        exp_dll = spec["dll"].lower()
        exp_ord = spec.get("ordinal")
        exp_name = spec.get("name")
        got_iat = iat.get(rva)
        if got_iat is None:
            errors.append(f"windows_client IAT {field_nm} (0x{rva:x}): not an IAT import slot")
            continue
        g_dll, g_ord, g_name = got_iat
        if g_dll != exp_dll or (exp_ord is not None and g_ord != exp_ord) or (exp_name and g_name != exp_name):
            errors.append(
                f"windows_client IAT {field_nm} (0x{rva:x}): got ({g_dll}, ord={g_ord}, name={g_name}) "
                f"!= expected ({exp_dll}, ord={exp_ord}, name={exp_name})"
            )

    return checks, errors


def verify_linux_engine_opt(
    bundle: BuildBundle,
    lin_img: ELF64Image,
    repo: pathlib.Path = DEFAULT_REPO,
) -> Tuple[int, List[str]]:
    """
    Verify all Linux engine DST_OFF_* RVAs, all opt_verify_bytes / opt_install_* / opt_patch_*
    machine-code byte signatures & masks in dst/opt/linux/*.inc, and the narrow cUITransform
    receiver-exclusion proof against g_addcomp_slots[].
    """
    errors: List[str] = []
    checks = 0
    lin_c_path = repo / "dst" / "opt" / "sj_dst_opt_linux.c"
    meta_src = (bundle.build_dir / "meta.inc").read_text(encoding="utf-8")
    raw_expanded = _strip_comments(meta_src + "\n" + _read_expanded_inc(lin_c_path, bundle=bundle))
    sj_defs = extract_c_int_defines(raw_expanded)
    full_src = preprocess_sj_conditionals(raw_expanded, sj_defs)

    # 1. Resolve all DST_OFF_* and DST_COMP_TYPEID_* macros and verify section placement
    raw_defs: Dict[str, str] = {}
    for m in re.finditer(r"^\s*#define\s+(DST_(?:OFF|COMP_TYPEID)_\w+)\s+([^\n\\]+)", full_src, re.M):
        raw_defs[m.group(1)] = m.group(2).strip()

    defs: Dict[str, int] = dict(sj_defs)

    def eval_def(k: str, seen: Set[str]) -> Optional[int]:
        if k in defs:
            return defs[k]
        expr = re.sub(r"\b(0x[0-9a-fA-F]+|\d+)[uUlL]+\b", r"\1", raw_defs[k])
        expr = re.sub(
            r"\bDST_(?:OFF|COMP_TYPEID)_\w+\b",
            lambda mm: str(eval_def(mm.group(0), seen | {mm.group(0)}))
            if mm.group(0) in raw_defs and mm.group(0) not in seen
            else mm.group(0),
            expr,
        )
        if re.fullmatch(r"[0-9a-fA-FxX\s+\-()/*|&<>]+", expr):
            val = int(eval(expr, {"__builtins__": {}}, {}))
            defs[k] = val
            return val
        return None

    for k in raw_defs:
        v = eval_def(k, {k})
        if v is None:
            errors.append(f"linux_engine: could not evaluate macro {k} = {raw_defs[k]!r}")
            continue
        if not k.startswith("DST_OFF_") or k in NON_RVA_LINUX_MACROS:
            continue
        checks += 1
        sec = lin_img.sec_of_rva(v)
        if sec not in (".text", ".rodata", ".data.rel.ro", ".data", ".bss", ".plt", ".plt.sec", ".got"):
            errors.append(f"linux_engine {k} (0x{v:x}): unexpected ELF section {sec!r}")

    # 2. Verify all static byte arrays passed to opt_verify_bytes / opt_install_* / opt_patch_*
    arrays: Dict[str, List[Tuple[int, bytes]]] = {}
    for m in re.finditer(
        r"static\s+const\s+uint8_t\s+(\w+)\s*\[\s*[^\]]*\s*\]\s*=\s*\{([^}]+)\}",
        full_src,
    ):
        b = parse_c_byte_list(m.group(2), defs)
        if b is not None:
            arrays.setdefault(m.group(1), []).append((m.start(), b))

    def lookup_arr(name: str, pos: int) -> Optional[bytes]:
        cands = [b for p, b in arrays.get(name, []) if p < pos]
        return cands[-1] if cands else None

    def eval_rva_expr(expr_tok: str) -> Optional[int]:
        e = re.sub(r"\b(0x[0-9a-fA-F]+|\d+)[uUlL]+\b", r"\1", expr_tok.strip())
        e = re.sub(
            r"\bDST_(?:OFF|COMP_TYPEID)_\w+\b",
            lambda mm: str(defs[mm.group(0)]) if mm.group(0) in defs else mm.group(0),
            e,
        )
        if not re.fullmatch(r"[0-9a-fA-FxX\s+\-()/*|&<>]+", e):
            return None
        try:
            return int(eval(e, {"__builtins__": {}}, {}))
        except Exception:
            return None

    callorig_sites: List[Tuple[int, int, str, str]] = []

    def resolve_len_tok(tok: str) -> Optional[int]:
        if tok.isdigit():
            return int(tok)
        if tok in defs:
            return int(defs[tok])
        return None

    # Unmasked byte checks: opt_verify_bytes, opt_install_dropin, opt_install_callorig,
    # opt_patch_code_bytes, opt_patch_mid_jmp
    for m in re.finditer(
        r"\b(opt_verify_bytes|opt_install_dropin|opt_install_callorig|opt_patch_code_bytes|opt_patch_mid_jmp)\s*\(\s*"
        r"(DST_OFF_\w+(?:\s*[+\-]\s*(?:0x[0-9a-fA-F]+|\d+)[uUlL]*)?)\s*,\s*(\w+)\s*,\s*(sizeof\(\w+\)|\d+|SJ_LIN_STOLEN_\w+)",
        full_src,
    ):
        fn_kind, off_expr, arr_nm, len_tok = m.groups()
        rva = eval_rva_expr(off_expr)
        arr = lookup_arr(arr_nm, m.start())
        if rva is None or arr is None:
            continue
        explicit_len = resolve_len_tok(len_tok)
        if fn_kind == "opt_install_callorig" and explicit_len is not None:
            n = 4 + explicit_len
            callorig_sites.append((rva, explicit_len, fn_kind, off_expr.strip()))
        else:
            n = explicit_len if explicit_len is not None else len(arr)
        exp = arr[:n]
        got = lin_img.read_rva(rva, n)
        checks += 1
        if got != exp:
            errors.append(
                f"linux_engine {fn_kind}({off_expr.strip()}=0x{rva:x}, {arr_nm}): "
                f"got {got.hex() if got else None} != {exp.hex()}"
            )

    # 5-byte call rel32 patch checks: opt_patch_call_rel32(site_rva, expected5, ...)
    for m in re.finditer(
        r"\bopt_patch_call_rel32\s*\(\s*(DST_OFF_\w+(?:\s*[+\-]\s*(?:0x[0-9a-fA-F]+|\d+)[uUlL]*)?)\s*,\s*(\w+)\s*,",
        full_src,
    ):
        off_expr, arr_nm = m.groups()
        rva = eval_rva_expr(off_expr)
        arr = lookup_arr(arr_nm, m.start())
        if rva is None or arr is None:
            continue
        exp = arr[:5]
        got = lin_img.read_rva(rva, 5)
        checks += 1
        if got != exp:
            errors.append(
                f"linux_engine opt_patch_call_rel32({off_expr.strip()}=0x{rva:x}, {arr_nm}): "
                f"got {got.hex() if got else None} != {exp.hex()}"
            )

    # Masked byte checks: opt_install_callorig_masked, opt_patch_code_bytes_masked
    for m in re.finditer(
        r"\b(opt_install_callorig_masked|opt_patch_code_bytes_masked)\s*\(\s*"
        r"(DST_OFF_\w+)\s*,\s*(\w+)\s*,\s*(\w+)\s*,\s*(sizeof\(\w+\)|\d+|SJ_LIN_STOLEN_\w+)",
        full_src,
    ):
        fn_kind, off_macro, arr_nm, mask_nm, len_tok = m.groups()
        rva = defs.get(off_macro)
        arr = lookup_arr(arr_nm, m.start())
        msk = lookup_arr(mask_nm, m.start())
        if rva is None or arr is None or msk is None:
            continue
        explicit_len = resolve_len_tok(len_tok)
        if fn_kind == "opt_install_callorig_masked" and explicit_len is not None:
            n = 4 + explicit_len
            callorig_sites.append((rva, explicit_len, fn_kind, off_macro))
        else:
            n = explicit_len if explicit_len is not None else len(arr)
        got = lin_img.read_rva(rva, n)
        checks += 1
        if got is None or any((got[i] & msk[i]) != (arr[i] & msk[i]) for i in range(n)):
            errors.append(
                f"linux_engine {fn_kind}({off_macro}=0x{rva:x}, {arr_nm}): "
                f"got {got.hex() if got else None} != masked {arr[:n].hex()} (mask={msk[:n].hex()})"
            )

    # Disassembler-verify exact instruction boundary & relocation safety of EVERY callorig stolen window
    if callorig_sites:
        dis_map = disassemble_windows_batch(
            lin_img.path, 0, [(rva, 4 + st + 8) for rva, st, _, _ in callorig_sites]
        )
        for rva, st, fn_kind, label in callorig_sites:
            checks += 1
            verr = verify_stolen_window(dis_map.get(rva, []), rva + 4, st)
            if verr is not None:
                errors.append(f"linux_engine {fn_kind}({label}=0x{rva:x}) stolen_len={st}: {verr}")

    # Profiler rel32 lea rsi checks: opt_install_callorig_rel_lea_rsi(off, prefix9, str_off, ...)
    for m in re.finditer(
        r"\bopt_install_callorig_rel_lea_rsi\s*\(\s*(DST_OFF_\w+)\s*,\s*(\w+)\s*,\s*(DST_OFF_\w+|0x[0-9a-fA-F]+UL?)",
        full_src,
    ):
        off_macro, arr_nm, str_tok = m.groups()
        rva = defs.get(off_macro)
        str_rva = defs.get(str_tok) if str_tok.startswith("DST_OFF_") else hex_int(str_tok.rstrip("ULul"))
        arr = lookup_arr(arr_nm, m.start())
        if rva is None or str_rva is None or arr is None:
            continue
        got = lin_img.read_rva(rva, 13)
        checks += 1
        if got is None or got[:9] != arr[:9]:
            errors.append(
                f"linux_engine opt_install_callorig_rel_lea_rsi({off_macro}=0x{rva:x}): prefix9 mismatch"
            )
        else:
            disp = struct.unpack_from("<i", got, 9)[0]
            if rva + 13 + disp != str_rva:
                errors.append(
                    f"linux_engine opt_install_callorig_rel_lea_rsi({off_macro}=0x{rva:x}): "
                    f"lea rsi target 0x{rva + 13 + disp:x} != 0x{str_rva:x}"
                )

    # Vtable slot checks: opt_verify_vtable_slot / opt_patch_vtable_slot(slot_rva_expr, expected_fn_rva, ...)
    for m in re.finditer(
        r"\b(?:opt_verify_vtable_slot|opt_patch_vtable_slot)\s*\(\s*"
        r"(DST_OFF_\w+(?:\s*[+\-]\s*(?:0x[0-9a-fA-F]+|\d+)[uUlL]*)?)\s*,\s*(DST_OFF_\w+)",
        full_src,
    ):
        slot_expr, fn_m = m.groups()
        slot_rva = eval_rva_expr(slot_expr)
        fn_rva = defs.get(fn_m)
        if slot_rva is None or fn_rva is None:
            continue
        got_fn = lin_img.read_ptr_rva(slot_rva)
        checks += 1
        if got_fn != fn_rva:
            errors.append(
                f"linux_engine vtable {slot_expr.strip()} (0x{slot_rva:x}): "
                f"got {hex(got_fn) if got_fn is not None else None} != 0x{fn_rva:x} ({fn_m})"
            )

    # Table-driven Linux hook & vtable checks (g_luna_slots, g_addcomp_slots, k_nv_ctor_specs, cComponentProxy, SetParent loops)
    p_luna10 = bytes.fromhex("f30f1efa55be01000000")
    p_addcomp11 = bytes.fromhex("f30f1efa4157be01000000")
    p_nv_ctor11 = bytes.fromhex("f30f1efa4154be01000000")
    for k, v in sorted(defs.items()):
        if not k.startswith("DST_OFF_"):
            continue
        if k.endswith("_THUNK"):
            checks += 1
            got = lin_img.read_rva(v, 10)
            if got != p_luna10:
                errors.append(f"linux_engine Luna thunk {k} (0x{v:x}): got {got.hex() if got else None} != {p_luna10.hex()}")
        elif k.startswith("DST_OFF_ENT_ADD_"):
            checks += 1
            got = lin_img.read_rva(v, 11)
            if got != p_addcomp11:
                errors.append(f"linux_engine Entity:Add* {k} (0x{v:x}): got {got.hex() if got else None} != {p_addcomp11.hex()}")
        elif k.startswith("DST_OFF_NV_LUA_CTOR_"):
            checks += 1
            got = lin_img.read_rva(v, 11)
            if got != p_nv_ctor11:
                errors.append(f"linux_engine net_* Lua ctor {k} (0x{v:x}): got {got.hex() if got else None} != {p_nv_ctor11.hex()}")
        elif k.startswith("DST_OFF_COMP_PROXY_VTBL_"):
            suf = k[len("DST_OFF_COMP_PROXY_VTBL_"):]
            dk = f"DST_OFF_COMP_PROXY_DTOR1_{suf}"
            if dk in defs:
                checks += 1
                got_fn = lin_img.read_ptr_rva(v + 8)
                if got_fn != defs[dk]:
                    errors.append(
                        f"linux_engine {k}+0x8 (0x{v + 8:x}): got {hex(got_fn) if got_fn is not None else None} != 0x{defs[dk]:x} ({dk})"
                    )
        elif k.startswith("DST_OFF_NV_VTBL_"):
            suf = k[len("DST_OFF_NV_VTBL_"):]
            for off, pk in (
                (0x00, f"DST_OFF_NV_DTOR0_{suf}"),
                (0x08, f"DST_OFF_NV_DTOR1_{suf}"),
                (0x38, f"DST_OFF_NV_SL_{suf}"),
                (0x40, f"DST_OFF_NV_SET_{suf}"),
            ):
                if pk in defs:
                    checks += 1
                    got_fn = lin_img.read_ptr_rva(v + off)
                    if got_fn != defs[pk]:
                        errors.append(
                            f"linux_engine {k}+0x{off:x} (0x{v + off:x}): got {hex(got_fn) if got_fn is not None else None} != 0x{defs[pk]:x} ({pk})"
                        )
    for loop_k, exp_hex in (
        ("DST_OFF_ENT_SETPARENT_LOOP1", "4c8ba5d00000004c3ba5d80000007426"),
        ("DST_OFF_ENT_SETPARENT_LOOP2", "488b9dd0000000483b9dd8000000741d"),
    ):
        if loop_k in defs:
            checks += 1
            got = lin_img.read_rva(defs[loop_k], 16)
            if got != bytes.fromhex(exp_hex):
                errors.append(
                    f"linux_engine {loop_k} (0x{defs[loop_k]:x}): got {got.hex() if got else None} != {exp_hex}"
                )

    # 3. Verify Check C cUITransform receiver-exclusion proof against g_addcomp_slots[]
    for item in bundle.meta.get("check_c_allowlist", []):
        if item["role"] != "linux_server":
            continue
        proof = item["receiver_exclusion_proof"]
        ui_type_id = hex_int(proof["excluded_type_id"])
        ui_on_added = hex_int(item["allowed_vcall_targets"][0])
        vslot_on_added = hex_int(proof["vtable_on_added_slot"])
        vslot_get_type = hex_int(proof["vtable_get_type_id_slot"])

        # Build map of TypeID -> [component vtable RVAs] across the whole binary
        vtbls_by_tid: Dict[int, List[int]] = {}
        anchors = bundle.linux_comp_anchors()
        cand_vtbls: Set[int] = set()
        for addr, val in lin_img.rel_map.items():
            for slot_off, anchor_fn in anchors.items():
                if val == anchor_fn:
                    cand_vtbls.add(addr - slot_off)
        for vbase in sorted(cand_vtbls):
            gt_fn = lin_img.rel_map.get(vbase + vslot_get_type, 0)
            gt_bytes = lin_img.read_rva(gt_fn, 10) if gt_fn else None
            if gt_bytes and len(gt_bytes) >= 9 and gt_bytes[:5] == b"\xf3\x0f\x1e\xfa\xe9":
                gt_fn = gt_fn + 9 + struct.unpack_from("<i", gt_bytes, 5)[0]
                gt_bytes = lin_img.read_rva(gt_fn, 10)
            if gt_bytes and len(gt_bytes) >= 10 and gt_bytes[:5] == b"\xf3\x0f\x1e\xfa\xb8":
                tid = struct.unpack_from("<I", gt_bytes, 5)[0]
                vtbls_by_tid.setdefault(tid, []).append(vbase)

        checks += 1
        ui_vtbls = vtbls_by_tid.get(ui_type_id, [])
        if not ui_vtbls or any(lin_img.rel_map.get(vb + vslot_on_added, 0) != ui_on_added for vb in ui_vtbls):
            errors.append(
                f"linux_engine Check C proof failed: 0x{ui_on_added:x} is not OnAddedToEntity for TypeID 0x{ui_type_id:08x}"
            )

        # Confirm all 9 entries in g_addcomp_slots[] exist in binary & exclude cUITransform!
        m_slots = re.search(r"g_addcomp_slots\s*\[[^\]]*\]\s*=\s*\{(.*?)\n\};", full_src, re.S)
        checks += 1
        if not m_slots:
            errors.append("linux_engine Check C proof failed: g_addcomp_slots[] not found in C source")
        else:
            slot_entries = re.findall(
                r'\{\s*"([^"]+)"\s*,\s*(DST_COMP_TYPEID_\w+|0x[0-9a-fA-F]+[uU]*)\s*,',
                m_slots.group(1),
            )
            if len(slot_entries) != 9:
                errors.append(
                    f"linux_engine Check C proof failed: expected 9 g_addcomp_slots[], parsed {len(slot_entries)}"
                )
            for comp_nm, tid_tok in slot_entries:
                checks += 1
                tid_val = defs[tid_tok] if tid_tok in defs else hex_int(tid_tok.rstrip("uU"))
                comp_vtbls = vtbls_by_tid.get(tid_val, [])
                if not comp_vtbls:
                    errors.append(
                        f"linux_engine Check C proof failed: g_addcomp_slots[{comp_nm}] TypeID 0x{tid_val:08x} not found in component vtables"
                    )
                for vb in comp_vtbls:
                    on_added_tgt = lin_img.rel_map.get(vb + vslot_on_added, 0)
                    if tid_val == ui_type_id or on_added_tgt == ui_on_added:
                        errors.append(
                            f"linux_engine Check C proof violated: {comp_nm} (tid=0x{tid_val:08x}) reaches 0x{ui_on_added:x}"
                        )

    return checks, errors


def _fn_ops(bin_path: pathlib.Path, rva: int, base: int = 0, max_bytes: int = 0x260) -> List[str]:
    start = base + rva
    out = subprocess.check_output(
        [
            "objdump",
            "-d",
            "-M",
            "intel",
            f"--start-address={hex(start)}",
            f"--stop-address={hex(start + max_bytes)}",
            str(bin_path),
        ],
        text=True,
        timeout=30,
    )
    ops: List[str] = []
    for line in out.splitlines():
        m = re.match(r"^\s*([0-9a-f]+):\s+(?:[0-9a-f]{2}\s)+\s*(.+)$", line)
        if not m:
            continue
        addr = int(m.group(1), 16)
        ins = m.group(2).split("#")[0].strip()
        if addr > start and (ins == "endbr64" or ins.startswith("int3")):
            break
        ops.append(ins)
    return ops


def _fn_mem_disps(bin_path: pathlib.Path, rva: int, base: int = 0, max_bytes: int = 0x260) -> Set[int]:
    disps: Set[int] = set()
    for ins in _fn_ops(bin_path, rva, base, max_bytes):
        for dm in re.finditer(r"\[(?:r(?:ax|bx|cx|dx|si|di|bp)|r(?:8|9|10|11|12|13|14|15))\+(0x[0-9a-f]+)\]", ins):
            disps.add(int(dm.group(1), 16))
        for dm in re.finditer(r"\[(?:r(?:ax|bx|cx|dx|si|di|bp)|r(?:8|9|10|11|12|13|14|15))\]", ins):
            disps.add(0)
    return disps


def _waker_loads(path: pathlib.Path, setter: int, base: int) -> Set[int]:
    """Follow SetMotorVel to the velocity helper and identify its wake-pointer load."""
    targets = {
        int(m[1], 16) - base
        for ins in _fn_ops(path, setter, base)
        if (m := re.match(r"jmp\s+((?:0x)?[a-f0-9]+)\b", ins))
    }
    if len(targets) != 1:
        return set()
    ops = _fn_ops(path, targets.pop(), base)
    # A generic displacement match also picks up 0x20 on unrelated objects.
    # SysV null-checks the pointer in rdi; MSVC reloads it into rcx for the call.
    if base:
        pattern = r"mov\s+rcx,QWORD PTR \[rbx\+(0x[0-9a-f]+)\]\nmovaps\s+xmm1,xmm0\ncall\s+"
    else:
        pattern = r"mov\s+rdi,QWORD PTR \[rbx\+(0x[0-9a-f]+)\]\ntest\s+rdi,rdi\nje\s+"
    return {int(displacement, 16) for displacement in re.findall(pattern, "\n".join(ops))}


def verify_struct_layouts(
    bundle: BuildBundle,
    role_paths: Dict[str, pathlib.Path],
    lin_img: ELF64Image,
    srv_img: PE64Image,
    cli_img: PE64Image,
) -> Tuple[int, List[str]]:
    """
    Verify every typed C++ struct field offset in build.json (`cPhysicsComponent` and
    `cAnimStateComponent`) against actual disassembled instruction displacements across
    Linux Dedicated Server, Win64 Dedicated Server, and Win64 Client binaries.
    """
    errors: List[str] = []
    checks = 0

    lr: Dict[str, int] = {}
    for k, expr in bundle.bindings["linux_engine_rvas"]:
        e = re.sub(r"\b(0x[0-9a-fA-F]+|\d+)[uUlL]*\b", r"\1", expr)
        for ok, ov in list(lr.items()):
            e = re.sub(rf"\b{ok}\b", str(ov), e)
        try:
            lr[k] = int(eval(e, {"__builtins__": {}}, {}))
        except Exception:
            pass

    def luna_mfunc(img, role: str, cls_name: str, method_name: str) -> int:
        reg_rva = hex_int(bundle.bindings["luna_tables"][role][cls_name]["reg_table_rva"])
        ents, _ = img.parse_luna_reg_table(reg_rva)
        return next(e["mfunc_rva"] for e in (ents or []) if e["name"] == method_name)

    phys_lin = {k: hex_int(v) for k, v in bundle.meta["layouts"]["cPhysicsComponent"]["linux_x64"].items()}
    phys_win = {k: hex_int(v) for k, v in bundle.meta["layouts"]["cPhysicsComponent"]["win64_msvc"].items()}
    anim_lin = {k: hex_int(v) for k, v in bundle.meta["layouts"]["cAnimStateComponent"]["linux_x64"].items()}
    anim_win = {k: hex_int(v) for k, v in bundle.meta["layouts"]["cAnimStateComponent"]["win64_msvc"].items()}
    em_lin = {k: hex_int(v) for k, v in bundle.meta["layouts"]["cEntityManager"]["linux_x64"].items()}
    em_win = {k: hex_int(v) for k, v in bundle.meta["layouts"]["cEntityManager"]["win64_msvc"].items()}
    has_related = bool(bundle.meta["contracts"]["phys_setshape_checks_related_list"])

    disp_cache: Dict[Tuple[str, int, int], Set[int]] = {}

    def get_disps(role: str, path: pathlib.Path, rva: int, base: int, max_bytes: int = 0x260) -> Set[int]:
        key = (role, rva, max_bytes)
        if key not in disp_cache:
            disp_cache[key] = _fn_mem_disps(path, rva, base=base, max_bytes=max_bytes)
        return disp_cache[key]

    def check_waker(role: str, setter: int, base: int, expected: int) -> None:
        nonlocal checks
        checks += 1
        offsets = _waker_loads(role_paths[role], setter, base)
        if offsets != {expected}:
            errors.append(
                f"{role} cPhysicsComponent.waker expected {expected:#x}, "
                f"observed {[hex(x) for x in sorted(offsets)]} via SetMotorVel {setter:#x}"
            )

    check_waker("linux_server", lr["DST_OFF_DB_PHYSICS_SETMVEL_FN"], 0, phys_lin["waker"])
    lin_phys_postser = lin_img.read_ptr_rva(lr["DST_OFF_VTBL_COMP_PHYSICS"] + 0xB0) or 0
    lin_checks = [
        ("cPhysicsComponent.owner_ent", phys_lin["owner_ent"], lr["DST_OFF_PHYS_UPDATE_ACTIVE"]),
        ("cPhysicsComponent.transform", phys_lin["transform"], lr["DST_OFF_DB_PHYSICS_SETMVEL_FN"]),
        ("cPhysicsComponent.radius", phys_lin["radius"], luna_mfunc(lin_img, "linux_server", "Physics", "GetRadius")),
        ("cPhysicsComponent.mass", phys_lin["mass"], luna_mfunc(lin_img, "linux_server", "Physics", "GetMass")),
        ("cPhysicsComponent.height", phys_lin["height"], luna_mfunc(lin_img, "linux_server", "Physics", "GetHeight")),
        ("cPhysicsComponent.world", phys_lin["world"], lr["DST_OFF_PHYS_ADD_TO_WORLD"]),
        ("cPhysicsComponent.motor_x", phys_lin["motor_x"], luna_mfunc(lin_img, "linux_server", "Physics", "GetMotorVel")),
        ("cPhysicsComponent.motor_y", phys_lin["motor_y"], luna_mfunc(lin_img, "linux_server", "Physics", "GetMotorVel")),
        ("cPhysicsComponent.motor_z", phys_lin["motor_z"], luna_mfunc(lin_img, "linux_server", "Physics", "GetMotorVel")),
        ("cPhysicsComponent.body", phys_lin["body"], lr["DST_OFF_PHYS_UPDATE_ACTIVE"]),
        ("cPhysicsComponent.shape", phys_lin["shape"], lr["DST_OFF_DB_PHYSICS_SETSHAPE_FN"]),
        ("cPhysicsComponent.sec_world_obj", phys_lin["sec_world_obj"], lr["DST_OFF_PHYS_REM_FROM_WORLD"]),
        ("cPhysicsComponent.motion_state", phys_lin["motion_state"], lr["DST_OFF_DB_PHYSICS_SETSHAPE_FN"]),
        ("cPhysicsComponent.active", phys_lin["active"], luna_mfunc(lin_img, "linux_server", "Physics", "IsActive")),
        ("cPhysicsComponent.keep_on_sleep", phys_lin["keep_on_sleep"], lr["DST_OFF_PHYS_UPDATE_ACTIVE"]),
        ("cPhysicsComponent.wake_cnt", phys_lin["wake_cnt"], lr["DST_OFF_PHYS_UPDATE_ACTIVE"]),
        ("cPhysicsComponent.cmask", phys_lin["cmask"], luna_mfunc(lin_img, "linux_server", "Physics", "GetCollisionMask")),
        ("cPhysicsComponent.local_cmask", phys_lin["local_cmask"], lr["DST_OFF_PHYS_ADD_TO_WORLD"]),
        ("cPhysicsComponent.cgroup", phys_lin["cgroup"], luna_mfunc(lin_img, "linux_server", "Physics", "GetCollisionGroup")),
        ("cPhysicsComponent.prior_rep_flags", phys_lin["prior_rep_flags"], lin_phys_postser),
        ("cPhysicsComponent.dirty_rep_flags", phys_lin["dirty_rep_flags"], lin_phys_postser),
        ("cAnimStateComponent.hidden_begin", anim_lin["hidden_begin"], lr["DST_OFF_DB_ANIM_HIDE_FN"]),
        ("cAnimStateComponent.hidden_end", anim_lin["hidden_end"], lr["DST_OFF_DB_ANIM_HIDE_FN"]),
        ("cAnimStateComponent.hidden_cap", anim_lin["hidden_cap"], lr["DST_OFF_DB_ANIM_HIDE_FN"]),
        ("cAnimStateComponent.sort_order", anim_lin["sort_order"], lr["DST_OFF_DB_ANIM_SETSORTORD_FN"]),
    ]
    if has_related:
        lin_checks.extend(
            [
                ("cPhysicsComponent.related_begin", phys_lin["related_begin"], lr["DST_OFF_PHYS_DTOR"]),
                ("cPhysicsComponent.related_end", phys_lin["related_end"], lr["DST_OFF_PHYS_DTOR"]),
            ]
        )

    for label, exp_off, fn_rva in lin_checks:
        checks += 1
        ds = get_disps("linux_server", role_paths["linux_server"], fn_rva, 0)
        if exp_off not in ds:
            errors.append(
                f"linux_server layout {label}=0x{exp_off:x} not found in fn 0x{fn_rva:x} "
                f"(disps={[hex(x) for x in sorted(ds)]})"
            )

    lin_em_checks = [
        ("cEntityManager.complist_begin", em_lin["complist_begin"], lr["DST_OFF_ENT_ADD_PHYSICS"], 0x450),
        ("cEntityManager.complist_end", em_lin["complist_end"], lr["DST_OFF_ENT_ADD_PHYSICS"], 0x450),
        ("cEntityManager.factory_mutex", em_lin["factory_mutex"], lr["DST_OFF_ENT_ADD_PHYSICS"], 0x450),
        ("cEntityManager.factories_begin", em_lin["factories_begin"], lr["DST_OFF_ENT_ADD_PHYSICS"], 0x450),
        ("cEntityManager.factories_end", em_lin["factories_end"], lr["DST_OFF_ENT_ADD_PHYSICS"], 0x450),
        ("cEntityManager.ent_chunks", em_lin["ent_chunks"], lr["DST_OFF_EM_CREATE_ENTITY"], 0x450),
        ("cEntityManager.ent_chunk_cnt", em_lin["ent_chunk_cnt"], lr["DST_OFF_EM_CREATE_ENTITY"], 0x450),
        ("cEntityManager.spatial_hash", em_lin["spatial_hash"], lr["DST_OFF_EM_CHECK_SLEEPERS"], 0x450),
        ("cEntityManager.awake_spatial_hash", em_lin["awake_spatial_hash"], lr["DST_OFF_EM_SET_SLEEPING"], 0x450),
        ("cEntityManager.sleep_on", em_lin["sleep_on"], lr["DST_OFF_POSTUPDATE"], 0x260),
        ("cEntityManager.sleep_dirty", em_lin["sleep_dirty"], lr["DST_OFF_EM_CHECK_SLEEPERS"], 0x450),
    ]
    for label, exp_off, fn_rva, mb in lin_em_checks:
        checks += 1
        ds = get_disps("linux_server", role_paths["linux_server"], fn_rva, 0, max_bytes=mb)
        if exp_off not in ds:
            errors.append(
                f"linux_server layout {label}=0x{exp_off:x} not found in fn 0x{fn_rva:x} "
                f"(disps={[hex(x) for x in sorted(ds)]})"
            )

    for role, pe_img in (("windows_server", srv_img), ("windows_client", cli_img)):
        wp = bundle.bindings["win64_engine_profiles"][role]
        check_waker(role, hex_int(wp["direct"]["fn_phys_set_mvel"]), pe_img.img_base, phys_win["waker"])
        w_postser = pe_img.read_ptr_rva(hex_int(wp["rm3"]["vtbl_comp_physics"]) + 0xB0) or 0
        w_checks = [
            ("cPhysicsComponent.owner_ent", phys_win["owner_ent"], hex_int(wp["bullet"]["phys_update_active"])),
            ("cPhysicsComponent.transform", phys_win["transform"], hex_int(wp["direct"]["fn_phys_set_mvel"])),
            ("cPhysicsComponent.radius", phys_win["radius"], luna_mfunc(pe_img, role, "Physics", "GetRadius")),
            ("cPhysicsComponent.mass", phys_win["mass"], luna_mfunc(pe_img, role, "Physics", "GetMass")),
            ("cPhysicsComponent.height", phys_win["height"], luna_mfunc(pe_img, role, "Physics", "GetHeight")),
            ("cPhysicsComponent.world", phys_win["world"], hex_int(wp["bullet"]["phys_add_to_world"])),
            ("cPhysicsComponent.motor_x", phys_win["motor_x"], luna_mfunc(pe_img, role, "Physics", "GetMotorVel")),
            ("cPhysicsComponent.motor_y", phys_win["motor_y"], luna_mfunc(pe_img, role, "Physics", "GetMotorVel")),
            ("cPhysicsComponent.motor_z", phys_win["motor_z"], luna_mfunc(pe_img, role, "Physics", "GetMotorVel")),
            ("cPhysicsComponent.body", phys_win["body"], hex_int(wp["bullet"]["phys_update_active"])),
            ("cPhysicsComponent.shape", phys_win["shape"], hex_int(wp["direct"]["fn_phys_set_shape"])),
            ("cPhysicsComponent.sec_world_obj", phys_win["sec_world_obj"], hex_int(wp["bullet"]["phys_rem_from_world"])),
            ("cPhysicsComponent.motion_state", phys_win["motion_state"], hex_int(wp["direct"]["fn_phys_set_shape"])),
            ("cPhysicsComponent.active", phys_win["active"], luna_mfunc(pe_img, role, "Physics", "IsActive")),
            ("cPhysicsComponent.keep_on_sleep", phys_win["keep_on_sleep"], hex_int(wp["bullet"]["phys_update_active"])),
            ("cPhysicsComponent.wake_cnt", phys_win["wake_cnt"], hex_int(wp["bullet"]["phys_update_active"])),
            ("cPhysicsComponent.cmask", phys_win["cmask"], luna_mfunc(pe_img, role, "Physics", "GetCollisionMask")),
            ("cPhysicsComponent.local_cmask", phys_win["local_cmask"], hex_int(wp["bullet"]["phys_add_to_world"])),
            ("cPhysicsComponent.cgroup", phys_win["cgroup"], luna_mfunc(pe_img, role, "Physics", "GetCollisionGroup")),
            ("cPhysicsComponent.prior_rep_flags", phys_win["prior_rep_flags"], w_postser),
            ("cPhysicsComponent.dirty_rep_flags", phys_win["dirty_rep_flags"], w_postser),
            ("cAnimStateComponent.hidden_begin", anim_win["hidden_begin"], hex_int(wp["direct"]["fn_anim_hide"])),
            ("cAnimStateComponent.hidden_end", anim_win["hidden_end"], hex_int(wp["direct"]["fn_anim_hide"])),
            ("cAnimStateComponent.hidden_cap_vec_base", anim_win["hidden_cap"] - 0x18, hex_int(wp["direct"]["fn_anim_hide"])),
            ("cAnimStateComponent.sort_order", anim_win["sort_order"], hex_int(wp["direct"]["fn_anim_set_sortord"])),
            ("cAnimStateComponent.paused", anim_win["paused"], hex_int(wp["direct"]["fn_anim_set_paused"])),
            ("cAnimStateComponent.dt_multiplier", anim_win["dt_multiplier"], hex_int(wp["direct"]["fn_anim_set_dtmult"])),
            ("cAnimStateComponent.drawable", anim_win["drawable"], hex_int(wp["direct"]["fn_anim_set_frame"])),
        ]
        if role == "windows_client":
            w_checks.append(("cAnimStateComponent.animate_while_paused",
                             anim_win["animate_while_paused"],
                             hex_int(bundle.bindings["win64_client_exclusive"]["rvas"]["anim_while_paused"])))
        if has_related:
            w_checks.extend(
                [
                    ("cPhysicsComponent.related_begin", phys_win["related_begin"], hex_int(wp["bullet"]["phys_setshape_dup"])),
                    ("cPhysicsComponent.related_end", phys_win["related_end"], hex_int(wp["bullet"]["phys_setshape_dup"])),
                ]
            )
        for label, exp_off, fn_rva in w_checks:
            checks += 1
            ds = get_disps(role, role_paths[role], fn_rva, pe_img.img_base)
            if exp_off not in ds:
                errors.append(
                    f"{role} layout {label}=0x{exp_off:x} not found in fn 0x{fn_rva:x} "
                    f"(disps={[hex(x) for x in sorted(ds)]})"
                )
        w_em_checks = [
            ("cEntityManager.spatial_hash", em_win["spatial_hash"], hex_int(wp["spatial"]["em_find_entities"]), 0x260),
            ("cEntityManager.sleep_on", em_win["sleep_on"], hex_int(wp["core"]["entmgr_postupdate"]), 0x260),
            ("cEntityManager.sleep_dirty", em_win["sleep_dirty"], hex_int(wp["core"]["em_flush_pending"]), 0x600),
        ]
        for label, exp_off, fn_rva, mb in w_em_checks:
            checks += 1
            ds = get_disps(role, role_paths[role], fn_rva, pe_img.img_base, max_bytes=mb)
            if exp_off not in ds:
                errors.append(
                    f"{role} layout {label}=0x{exp_off:x} not found in fn 0x{fn_rva:x} "
                    f"(disps={[hex(x) for x in sorted(ds)]})"
                )

    return checks, errors


def run_full_build_verification(
    bundle: BuildBundle,
    role_paths: Dict[str, pathlib.Path],
    repo: pathlib.Path = DEFAULT_REPO,
    check_sha256: bool = False,
) -> Tuple[bool, Dict, List[str]]:
    ok_id, id_summaries, errors = verify_triple_identities(
        bundle, role_paths, repo=repo, check_sha256=check_sha256
    )
    report: Dict = {
        "build": bundle.build_id,
        "identities": id_summaries,
        "checks": {},
    }
    if not ok_id:
        return False, report, errors

    lin_img = ELF64Image(role_paths["linux_server"])
    srv_img = PE64Image(role_paths["windows_server"])
    cli_img = PE64Image(role_paths["windows_client"])

    # Verify read-only ELF PT_LOAD segment (.rodata..eh_frame) / PE .rdata section boundaries recorded in build.json
    rm_lin = bundle.role_meta("linux_server")
    exp_lva = hex_int(rm_lin["rodata_rva"])
    exp_lsz = hex_int(rm_lin["rodata_size"])
    ro_segs = [(va, msz) for (va, msz, fl) in lin_img.load_segments if fl == 4 and va > 0]
    if (exp_lva, exp_lsz) not in ro_segs:
        errors.append(
            f"linux_server PT_LOAD read-only segment mismatch: binary={[(hex(v), hex(s)) for v, s in ro_segs]} != build.json=(0x{exp_lva:x}, 0x{exp_lsz:x})"
        )
    for role_nm, img, sec_nm, rva_key, sz_key in (
        ("windows_server", srv_img, ".rdata", "rdata_rva", "rdata_size"),
        ("windows_client", cli_img, ".rdata", "rdata_rva", "rdata_size"),
    ):
        rm = bundle.role_meta(role_nm)
        exp_va = hex_int(rm[rva_key])
        exp_sz = hex_int(rm[sz_key])
        if sec_nm not in img.sec_map:
            errors.append(f"{role_nm}: missing {sec_nm} section")
        else:
            va, vsz, _, _ = img.sec_map[sec_nm]
            if va != exp_va or vsz != exp_sz:
                errors.append(
                    f"{role_nm} {sec_nm} bounds mismatch: binary=(0x{va:x}, 0x{vsz:x}) != build.json=(0x{exp_va:x}, 0x{exp_sz:x})"
                )

    n_luna, e_luna = verify_luna_tables(bundle, lin_img, srv_img, cli_img)
    n_inj, e_inj = verify_injectors_and_oracles(bundle, lin_img, srv_img, cli_img)
    n_wcli, e_wcli = verify_win64_client_exclusive(bundle, cli_img)
    n_lopt, e_lopt = verify_linux_engine_opt(bundle, lin_img, repo=repo)
    n_lay, e_lay = verify_struct_layouts(bundle, role_paths, lin_img, srv_img, cli_img)
    n_prol, e_prol = (
        verify_build_prologues(bundle, role_paths, lin_img, srv_img, cli_img)
        if bundle.bindings.get("prologues")
        else (0, [])
    )

    report["checks"] = {
        "luna_tables_verified": n_luna,
        "injector_oracle_checks": n_inj,
        "win64_client_checks": n_wcli,
        "linux_engine_checks": n_lopt,
        "struct_layout_checks": n_lay,
        "prologue_checks": n_prol,
    }
    errors.extend(e_luna)
    errors.extend(e_inj)
    errors.extend(e_wcli)
    errors.extend(e_lopt)
    errors.extend(e_lay)
    errors.extend(e_prol)
    return len(errors) == 0, report, errors
