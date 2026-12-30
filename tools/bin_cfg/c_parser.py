"""Read-only git/worktree C source reader (with .inc expansion) & C lexer/ABI slot parser."""

from __future__ import annotations

import dataclasses
import pathlib
import posixpath
import re
import subprocess
from typing import Dict, List, Optional, Sequence, Set, Tuple


# ---------------------------------------------------------------------------
# Git / Source Reading Helper (strictly read-only, expands local .inc slices)
# ---------------------------------------------------------------------------
_LOCAL_INC_RE = re.compile(
    r'^\s*#\s*include\s+"([^"]+\.inc|(?:[^"]*/)?sj_opt_[^"]+\.h)"\s*(?:/\*.*?\*/\s*|//[^\n]*)?$'
)


def _read_repo_file_raw(repo: pathlib.Path, rel_path: str, git_rev: Optional[str]) -> str:
    if not git_rev or git_rev == "WORKTREE":
        return (repo / rel_path).read_text(encoding="utf-8", errors="replace")
    p = subprocess.run(
        ["git", "-C", str(repo), "show", f"{git_rev}:{rel_path}"],
        capture_output=True,
        text=True,
        check=True,
    )
    return p.stdout


def read_repo_file(
    repo: pathlib.Path,
    rel_path: str,
    git_rev: Optional[str],
    _seen: Optional[Set[str]] = None,
    overrides: Optional[Dict[str, str]] = None,
    _once_headers: Optional[Set[str]] = None,
) -> str:
    norm_rel = posixpath.normpath(rel_path.replace("\\", "/"))
    if overrides:
        norm_rel = overrides.get(norm_rel, norm_rel)
    once_headers = set() if _once_headers is None else _once_headers
    if norm_rel.endswith(".h"):
        if norm_rel in once_headers:
            return ""
        once_headers.add(norm_rel)
    seen = set() if _seen is None else _seen
    if norm_rel in seen:
        raise ValueError(f"Circular .inc include detected: {norm_rel}")
    next_seen = seen | {norm_rel}
    text = _read_repo_file_raw(repo, norm_rel, git_rev)
    base_dir = posixpath.dirname(norm_rel)
    out: List[str] = []
    for line in text.splitlines(keepends=True):
        m = _LOCAL_INC_RE.match(line.rstrip("\r\n"))
        if m:
            inc_rel = posixpath.normpath(posixpath.join(base_dir, m.group(1)))
            child = read_repo_file(repo, inc_rel, git_rev, next_seen, overrides, once_headers)
            out.append(child)
            if child and not child.endswith("\n"):
                out.append("\n")
        else:
            out.append(line)
    return "".join(out)


def read_repo_file_any(
    repo: pathlib.Path,
    candidates: Sequence[str],
    git_rev: Optional[str],
    overrides: Optional[Dict[str, str]] = None,
) -> str:
    """Read the first existing candidate path (supports pre/post-refactor git revisions)."""
    last_err: Optional[Exception] = None
    for rel_path in candidates:
        try:
            return read_repo_file(repo, rel_path, git_rev, overrides=overrides)
        except (FileNotFoundError, subprocess.CalledProcessError) as exc:
            last_err = exc
    assert last_err is not None
    raise last_err


# ---------------------------------------------------------------------------
# C Lexer / Function Parser (comment/string-safe + #if/#else brace-stack safe)
# ---------------------------------------------------------------------------
def strip_c_comments_and_strings(text: str) -> str:
    """Replace comments with spaces/newlines and string/char literals with \"\"/''."""
    out: List[str] = []
    i = 0
    n = len(text)
    while i < n:
        c = text[i]
        if c == "/" and i + 1 < n and text[i + 1] == "*":
            j = text.find("*/", i + 2)
            j = n if j == -1 else j + 2
            out.append("\n" * text[i:j].count("\n"))
            i = j
        elif c == "/" and i + 1 < n and text[i + 1] == "/":
            j = text.find("\n", i + 2)
            j = n if j == -1 else j
            out.append(" ")
            i = j
        elif c in ('"', "'"):
            q = c
            i += 1
            while i < n and text[i] != q:
                if text[i] == "\\":
                    i += 2
                else:
                    i += 1
            i += 1
            out.append('""' if q == '"' else "''")
        else:
            out.append(c)
            i += 1
    return "".join(out)


def strip_c_comments_keep_strings(text: str) -> str:
    """Replace comments with spaces/newlines, preserving string literals."""
    out: List[str] = []
    i = 0
    n = len(text)
    while i < n:
        c = text[i]
        if c == "/" and i + 1 < n and text[i + 1] == "*":
            j = text.find("*/", i + 2)
            j = n if j == -1 else j + 2
            out.append("\n" * text[i:j].count("\n"))
            i = j
        elif c == "/" and i + 1 < n and text[i + 1] == "/":
            j = text.find("\n", i + 2)
            j = n if j == -1 else j
            out.append(" ")
            i = j
        elif c in ('"', "'"):
            q = c
            start = i
            i += 1
            while i < n and text[i] != q:
                if text[i] == "\\":
                    i += 2
                else:
                    i += 1
            i += 1
            out.append(text[start:i])
        else:
            out.append(c)
            i += 1
    return "".join(out)


@dataclasses.dataclass
class CFuncDef:
    name: str
    start_line: int
    end_line: int
    header: str
    body: str
    raw_body: str
    has_no_sse: bool


def parse_c_functions(src: str) -> Dict[str, CFuncDef]:
    """Parse all top-level C function definitions with #if/#else brace-stack tracking."""
    clean = strip_c_comments_and_strings(src)
    raw_lines = src.splitlines()
    lines = clean.splitlines()
    funcs: Dict[str, CFuncDef] = {}

    i = 0
    n = len(lines)
    start_re = re.compile(
        r"^(?:(?:__attribute__\s*\(\(.*?\)\)|SJ_OPT_NO_SSE|SJ_OPT_HOT|SJ_OPT_COLD)\s*)*"
        r"(?:static|SJ_SRV_API|SJ_OPT_API|SJ_OPT_UNUSED_INLINE|SJ_OPT_FORCE_INLINE|SJ_OPT_NOINLINE|inline|const|unsigned|signed|struct|void|int|double|float|char|uint\d+_t|int\d+_t|uintptr_t|size_t)\b"
    )
    while i < n:
        line = lines[i]
        if not line or line[0].isspace() or line.startswith("#") or not start_re.match(line):
            i += 1
            continue
        # Check for preceding __attribute__ / SJ_OPT_NO_SSE lines
        attr_start = i
        if attr_start > 0 and (
            "__attribute__" in raw_lines[attr_start - 1] or "SJ_OPT_NO_SSE" in raw_lines[attr_start - 1]
        ):
            attr_start -= 1
        # Accumulate signature lines until '{' or ';'
        j = i
        hdr_parts = [line]
        while j < n and "{" not in hdr_parts[-1] and ";" not in hdr_parts[-1] and (j - i) < 16:
            j += 1
            if j < n:
                hdr_parts.append(lines[j])
        hdr = " ".join(hdr_parts)
        if "{" not in hdr or "(" not in hdr:
            i += 1
            continue
        pre_brace = hdr.split("{", 1)[0].strip()
        if "=" in pre_brace or ";" in pre_brace:
            i += 1
            continue
        # Extract function name before final parameter list (...)
        # Strip trailing balanced (...)
        if not pre_brace.endswith(")"):
            i += 1
            continue
        pdepth = 0
        pos = len(pre_brace) - 1
        while pos >= 0:
            if pre_brace[pos] == ")":
                pdepth += 1
            elif pre_brace[pos] == "(":
                pdepth -= 1
                if pdepth == 0:
                    break
            pos -= 1
        if pdepth != 0:
            i += 1
            continue
        before_params = pre_brace[:pos].strip()
        m_name = re.search(r"([a-zA-Z_]\w*)\s*$", before_params)
        if not m_name:
            i += 1
            continue
        fname = m_name.group(1)
        if fname in ("if", "while", "for", "switch", "sizeof", "typeof", "return", "else"):
            i += 1
            continue

        # Collect body tracking braces + #if/#else/#endif depth stack
        depth = 0
        started = False
        if_stack: List[Tuple[int, int]] = []  # (depth_at_if, max_branch_depth)
        k = i
        while k < n:
            l = lines[k]
            s = l.strip()
            if s.startswith("#"):
                if re.match(r"#\s*if\b|#\s*ifdef\b|#\s*ifndef\b", s):
                    if_stack.append((depth, depth))
                elif re.match(r"#\s*else\b|#\s*elif\b", s):
                    if if_stack:
                        d0, dm = if_stack[-1]
                        if_stack[-1] = (d0, max(dm, depth))
                        depth = d0
                elif re.match(r"#\s*endif\b", s):
                    if if_stack:
                        d0, dm = if_stack.pop()
                        # If one branch was balanced (same as d0), keep depth
                        if depth != d0 and dm == d0:
                            depth = d0
                k += 1
                continue
            for ch in l:
                if ch == "{":
                    depth += 1
                    started = True
                elif ch == "}":
                    depth -= 1
            if started and depth <= 0:
                break
            k += 1
        raw_hdr = "\n".join(raw_lines[attr_start : j + 1])
        has_no_sse = "no-sse" in raw_hdr or "SJ_OPT_NO_SSE" in raw_hdr
        funcs[fname] = CFuncDef(
            name=fname,
            start_line=i + 1,
            end_line=min(k + 1, n),
            header=pre_brace,
            body="\n".join(lines[i : k + 1]),
            raw_body="\n".join(raw_lines[attr_start : k + 1]),
            has_no_sse=has_no_sse,
        )
        i = k + 1
    return funcs


# ---------------------------------------------------------------------------
# C Type -> ABI Register / Stack Slot Mapper (Win64 x64 & Linux SysV AMD64)
# ---------------------------------------------------------------------------
def split_c_params(param_str: str) -> List[str]:
    s = param_str.strip()
    if not s or s == "void":
        return []
    parts: List[str] = []
    cur: List[str] = []
    depth = 0
    for ch in s:
        if ch in "([":
            depth += 1
            cur.append(ch)
        elif ch in ")]":
            depth -= 1
            cur.append(ch)
        elif ch == "," and depth == 0:
            parts.append("".join(cur).strip())
            cur = []
        else:
            cur.append(ch)
    if cur:
        parts.append("".join(cur).strip())
    return [p for p in parts if p]


def classify_c_param(param: str, abi: str) -> str:
    """
    Classify a single C parameter declaration into ABI class:
      'gpr'      - single 64-bit GPR (int/ptr/array/bool/enum/etc.)
      'xmm'      - single scalar float/double in XMM
      'struct_2gpr' - 16B integer/pointer struct by value on SysV (e.g. SjHashedStr)
      'struct_2xmm' - 12B/16B float struct by value on SysV (e.g. Vector3/Color4)
      'varargs'  - '...'
    """
    p = param.strip()
    if p == "...":
        return "varargs"
    # Pointer or array decay -> always GPR!
    if "*" in p or "[" in p:
        return "gpr"
    # Remove parameter name if present (keep type tokens)
    toks = re.findall(r"[a-zA-Z_]\w*", p)
    # Remove qualifiers
    quals = {"const", "volatile", "restrict", "register", "struct", "enum", "union", "signed", "unsigned"}
    core = [t for t in toks if t not in quals]
    if not core:
        return "gpr"
    # Check float/double
    if core[0] in ("float", "double") or (len(core) >= 2 and core[0] == "long" and core[1] == "double"):
        return "xmm"
    # Known by-value structs in StarveJIT DST C code
    t0 = core[0]
    if abi == "sysv":
        if t0 in ("SjHashedStr", "SjHashedString", "HashedString"):
            return "struct_2gpr"
        if t0 in ("SjVec3", "Vector3", "SjColor4", "Color4", "SjVec2"):
            return "struct_2xmm"
    return "gpr"


def c_sig_to_abi_slots(param_str: str, abi: str) -> Tuple[Set[str], int, bool]:
    """
    Map a C parameter list string to the exact set of ABI input slots
    provided by a caller under `abi` ('win64' or 'sysv').

    Returns: (slot_set, param_count, is_varargs)
    Slot names:
      Win64: 'rcx', 'rdx', 'r8', 'r9', 'xmm0'..'xmm3', 'stack+0x28', 'stack+0x30', ...
      SysV:  'rdi', 'rsi', 'rdx', 'rcx', 'r8', 'r9', 'xmm0'..'xmm7', 'stack+0x08', ...
    """
    params = split_c_params(param_str)
    slots: Set[str] = set()
    is_varargs = False
    nparams = 0

    if abi == "win64":
        gpr_names = ["rcx", "rdx", "r8", "r9"]
        xmm_names = ["xmm0", "xmm1", "xmm2", "xmm3"]
        idx = 0
        for p in params:
            cls = classify_c_param(p, "win64")
            if cls == "varargs":
                is_varargs = True
                continue
            nparams += 1
            if idx < 4:
                slots.add(xmm_names[idx] if cls == "xmm" else gpr_names[idx])
            else:
                off = 0x28 + (idx - 4) * 8
                slots.add(f"stack+0x{off:x}")
            idx += 1
    else:
        gpr_names = ["rdi", "rsi", "rdx", "rcx", "r8", "r9"]
        xmm_names = [f"xmm{i}" for i in range(8)]
        gi = 0
        xi = 0
        stack_off = 0x08
        for p in params:
            cls = classify_c_param(p, "sysv")
            if cls == "varargs":
                is_varargs = True
                continue
            nparams += 1
            if cls == "gpr":
                if gi < 6:
                    slots.add(gpr_names[gi])
                    gi += 1
                else:
                    slots.add(f"stack+0x{stack_off:x}")
                    stack_off += 8
            elif cls == "xmm":
                if xi < 8:
                    slots.add(xmm_names[xi])
                    xi += 1
                else:
                    slots.add(f"stack+0x{stack_off:x}")
                    stack_off += 8
            elif cls == "struct_2gpr":
                if gi + 2 <= 6:
                    slots.add(gpr_names[gi])
                    slots.add(gpr_names[gi + 1])
                    gi += 2
                else:
                    slots.add(f"stack+0x{stack_off:x}")
                    slots.add(f"stack+0x{stack_off + 8:x}")
                    stack_off += 16
            elif cls == "struct_2xmm":
                if xi + 2 <= 8:
                    slots.add(xmm_names[xi])
                    slots.add(xmm_names[xi + 1])
                    xi += 2
                else:
                    slots.add(f"stack+0x{stack_off:x}")
                    slots.add(f"stack+0x{stack_off + 8:x}")
                    stack_off += 16
    return slots, nparams, is_varargs


def extract_typedefs_in_text(text: str) -> Dict[str, Tuple[str, str]]:
    """
    Extract function-pointer typedefs:
      typedef <ret> (*<name>)(<params>);
    Returns: dict[name] -> (ret_type, params_str)
    """
    res: Dict[str, Tuple[str, str]] = {}
    for m in re.finditer(
        r"typedef\s+([^;{}()]+?)\s*\(\s*\*\s*(\w+)\s*\)\s*\(([^;{}]*?)\)\s*;",
        text,
        re.S,
    ):
        ret = " ".join(m.group(1).split())
        name = m.group(2)
        params = " ".join(m.group(3).split())
        res[name] = (ret, params)
    return res


def parse_c_int_macros(src: str, abi: Optional[str] = None) -> Dict[str, int]:
    """
    Extract `#define SJ_*` integer, alias (`#define SJ_A SJ_B` / `SJ_ABI_PICK(lin, win)`),
    and simple `+/-` offset macros from expanded C text.
    """
    clean = strip_c_comments_keep_strings(src)
    if abi == "win64":
        clean = re.sub(
            r"\bSJ_ABI_PICK\s*\(\s*([^,()]+?)\s*,\s*([^,()]+?)\s*\)", r"\2", clean
        )
    elif abi in ("sysv", "linux"):
        clean = re.sub(
            r"\bSJ_ABI_PICK\s*\(\s*([^,()]+?)\s*,\s*([^,()]+?)\s*\)", r"\1", clean
        )

    out: Dict[str, int] = {}
    deferred: List[Tuple[str, str]] = []
    for m in re.finditer(r"^\s*#define\s+(SJ_[A-Za-z0-9_]+)\s+([^\n\\]+)", clean, re.M):
        name = m.group(1)
        expr = m.group(2).strip()
        while expr.startswith("(") and expr.endswith(")"):
            inner = expr[1:-1].strip()
            if inner.count("(") != inner.count(")"):
                break
            expr = inner
        m_num = re.fullmatch(r"(0x[0-9a-fA-F]+|\d+)[uUlL]*", expr)
        if m_num:
            out[name] = int(m_num.group(1), 0)
        elif re.fullmatch(r"(?:SJ_[A-Za-z0-9_]+|0x[0-9a-fA-F]+[uUlL]*|\d+[uUlL]*)(?:\s*[+\-]\s*(?:SJ_[A-Za-z0-9_]+|0x[0-9a-fA-F]+[uUlL]*|\d+[uUlL]*))*", expr):
            deferred.append((name, expr))

    def _eval_tok(tok: str) -> Optional[int]:
        t = tok.strip()
        if t in out:
            return out[t]
        mn = re.fullmatch(r"(0x[0-9a-fA-F]+|\d+)[uUlL]*", t)
        return int(mn.group(1), 0) if mn else None

    for _ in range(6):
        progressed = False
        for name, expr in deferred:
            if name in out:
                continue
            parts = re.split(r"(\+|\-)", expr)
            val = _eval_tok(parts[0])
            if val is None:
                continue
            ok = True
            for idx in range(1, len(parts), 2):
                rhs = _eval_tok(parts[idx + 1])
                if rhs is None:
                    ok = False
                    break
                val = (val + rhs) if parts[idx] == "+" else (val - rhs)
            if ok:
                out[name] = val
                progressed = True
        if not progressed:
            break
    return out


def extract_struct_offsets_from_c(
    body: str, macro_offsets: Optional[Dict[str, int]] = None
) -> Set[int]:
    """
    Extract all constant byte offsets accessed via pointer arithmetic, indexing,
    or `SJ_ABI_RD`/`SJ_ABI_WR`/`SJ_ABI_PTR`/`SJ_ABI_CPTR`/`sj_abi_*` helpers in C
    guard/wrapper code: e.g. `ent + 0xd0`, `ent[0x1b1]`, `comp + SJ_PHYS_LIN_OFF_BODY`,
    `sj_abi_rd_ptr(comp, SJ_PHYS_OFF_BODY)`.
    """
    offs: Set[int] = set()
    # Match `ident + 0xNN` or `ident + NN` (hex preferred, ignore tiny 0/1/2/3/4/8 loop steps unless hex)
    for m in re.finditer(r"\+\s*(0x[0-9a-fA-F]+)[uUlL]*\b", body):
        v = int(m.group(1), 16)
        if 0x04 <= v <= 0x2000:
            offs.add(v)
    # Match `ident[0xNN]`
    for m in re.finditer(r"\[\s*(0x[0-9a-fA-F]+)[uUlL]*\s*\]", body):
        v = int(m.group(1), 16)
        if 0x04 <= v <= 0x2000:
            offs.add(v)
    if macro_offsets:
        for m in re.finditer(r"(?:\+\s*|\[\s*)(SJ_[A-Za-z0-9_]+)\b", body):
            v = macro_offsets.get(m.group(1))
            if v is not None and 0x04 <= v <= 0x2000:
                offs.add(v)
        for m in re.finditer(r",\s*(SJ_[A-Za-z0-9_]*(?:_OFF_[A-Za-z0-9_]+|_OFF))\b", body):
            v = macro_offsets.get(m.group(1))
            if v is not None and 0x04 <= v <= 0x2000:
                offs.add(v)
    return offs
