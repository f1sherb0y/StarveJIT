"""Compact on-disk storage for `dst/builds/` (shared Luna schema + common overlay).

The tools work on one *expanded* dictionary per build: exactly what the old
per-build `bindings.json` / `build.json` files used to contain. On disk, that
data is stored compactly and losslessly:

* `dst/builds/luna_schema.json` holds `luna_class_order` and the ordered
  `Luna<T>` method lists once. Each class has a default list (`"*"`) and
  optional per-role lists. Method tokens are `"Name"` (kind `member`) or
  `"Name:kind"` (e.g. `"set:virtual_member"`).
* `dst/builds/common.json` holds containers that are identical in every
  checked-in build, under `"bindings"` and `"meta"`. A per-build value of
  `"@common"` means "the value at this same key path in common.json".
* `dst/builds/<id>/bindings.json` omits `luna_class_order` and any class
  `"methods"` that match the schema. It stores `linux_engine_rvas` as an ordered
  `{name: value}` object. A build that differs simply writes the value inline,
  for example a full `"methods"` list for one class in one role.

Expansion is the exact inverse of compaction, including key order.
`compact_*()` checks this on every write; if a value cannot be rebuilt exactly,
it is written uncompacted (the legacy format still loads unchanged). Files are
written with `dumps()`: a container stays on one line if it fits in `WIDTH`
columns, all-scalar containers are packed into rows, and anything else gets one
child per line.
"""

from __future__ import annotations

import collections
import copy
import json
import os
import pathlib
import tempfile
from typing import Any, Dict, Iterable, List, Optional, Sequence, Tuple

LUNA_SCHEMA_FILE = "luna_schema.json"
COMMON_FILE = "common.json"
COMMON_REF = "@common"
WIDTH = 120
DEFAULT_KIND = "member"
ZERO_RVA = "0x000000"
LUNA_SPEC_KEYS = ("thunk_rva", "tag_rva", "reg_table_rva", "vtbl_rva", "methods")
LUNA_ROLES = ("linux_server", "windows_server", "windows_client")

# Keys always stored inline: external readers (tests/reporter, frame_pacing/run.ps1,
# parity staging) parse build.json directly, and "build" identifies the file.
_PROTECTED = {
    "bindings": ("build",),
    "meta": ("build", "roles", "scripts_bundles"),
}


# --------------------------------------------------------------------------- JSON
def _same(a: Any, b: Any) -> bool:
    """Order-sensitive structural equality (dict == dict ignores key order)."""
    return json.dumps(a) == json.dumps(b)


def _is_scalar(v: Any) -> bool:
    return not isinstance(v, (dict, list))


def dumps(obj: Any, width: int = WIDTH) -> str:
    """Canonical compact JSON text (trailing newline included)."""
    return _fmt(obj, 0, 0, width) + "\n"


def _fmt(obj: Any, indent: int, prefix: int, width: int) -> str:
    flat = json.dumps(obj)
    comma = 1 if indent else 0
    if _is_scalar(obj) or not obj or indent + prefix + len(flat) + comma <= width:
        return flat
    pad = " " * (indent + 2)
    is_dict = isinstance(obj, dict)
    pairs = list(obj.items()) if is_dict else [(None, v) for v in obj]
    keys = [json.dumps(k) + ": " if is_dict else "" for k, _ in pairs]
    if all(_is_scalar(v) for _, v in pairs):
        rows: List[str] = []
        cur = ""
        for key, (_, v) in zip(keys, pairs):
            tok = key + json.dumps(v)
            if cur and len(pad) + len(cur) + 2 + len(tok) + 1 > width:
                rows.append(cur)
                cur = tok
            else:
                cur = f"{cur}, {tok}" if cur else tok
        rows.append(cur)
    else:
        rows = [key + _fmt(v, indent + 2, len(key), width) for key, (_, v) in zip(keys, pairs)]
    open_c, close_c = ("{", "}") if is_dict else ("[", "]")
    return open_c + "\n" + ",\n".join(pad + r for r in rows) + "\n" + " " * indent + close_c


def write_text_atomic(path: pathlib.Path, text: str) -> None:
    raw = text.encode("utf-8")
    if path.exists() and path.read_bytes() == raw:
        return
    path.parent.mkdir(parents=True, exist_ok=True)
    fd, tmp = tempfile.mkstemp(dir=path.parent, prefix=path.name + ".")
    try:
        with os.fdopen(fd, "wb") as stream:
            stream.write(raw)
        os.chmod(tmp, path.stat().st_mode & 0o777 if path.exists() else 0o644)
        os.replace(tmp, path)
    finally:
        pathlib.Path(tmp).unlink(missing_ok=True)


# ----------------------------------------------------------------- shared files
def load_shared(root: pathlib.Path) -> Tuple[Dict, Dict]:
    """Return `(luna_schema, common)`; missing files mean "nothing shared"."""
    out = []
    for name in (LUNA_SCHEMA_FILE, COMMON_FILE):
        path = root / name
        out.append(json.loads(path.read_text(encoding="utf-8")) if path.is_file() else {})
    return out[0], out[1]


def _tok_to_method(tok: str) -> List[str]:
    name, _, kind = tok.partition(":")
    return [name, kind or DEFAULT_KIND]


def _method_to_tok(m: Sequence[str]) -> str:
    name, kind = m
    if ":" in name:
        raise ValueError(f"Luna method name {name!r} cannot contain ':'")
    return name if kind == DEFAULT_KIND else f"{name}:{kind}"


def schema_methods(luna: Dict, role: str, cls: str) -> Optional[List[List[str]]]:
    spec = luna.get("methods", {}).get(cls)
    if spec is None:
        return None
    toks = spec.get(role, spec.get("*"))
    return None if toks is None else [_tok_to_method(t) for t in toks]


def derive_luna_schema(bindings: Dict) -> Dict:
    """Build a Luna schema from one expanded bindings dict (normally the active build)."""
    tables = bindings["luna_tables"]
    methods: Dict[str, Dict[str, List[str]]] = {}
    for cls in bindings["luna_class_order"]:
        per_role = {
            role: [_method_to_tok(m) for m in tables[role][cls]["methods"]]
            for role in tables
            if cls in tables[role] and "methods" in tables[role][cls]
        }
        if not per_role:
            continue
        default = per_role.get("linux_server", next(iter(per_role.values())))
        entry: Dict[str, List[str]] = {"*": default}
        for role, toks in per_role.items():
            if toks != default:
                entry[role] = toks
        methods[cls] = entry
    return {"luna_class_order": list(bindings["luna_class_order"]), "methods": methods}


# --------------------------------------------------------------- @common overlay
def _lookup(common: Any, path: Tuple, where: str) -> Any:
    node = common
    for key in path:
        if not isinstance(node, dict) or key not in node:
            raise ValueError(f"{where}: {COMMON_REF} at {'.'.join(map(str, path))} has no entry in {COMMON_FILE}")
        node = node[key]
    return copy.deepcopy(node)


def _resolve(node: Any, common: Any, path: Tuple, where: str) -> Any:
    if node == COMMON_REF:
        return _lookup(common, path, where)
    if isinstance(node, dict):
        return {k: _resolve(v, common, path + (k,), where) for k, v in node.items()}
    return node  # lists are stored whole: "@common" refs only replace dict values


def _refify(node: Any, common: Any) -> Any:
    """Replace containers equal to their common.json counterpart with "@common"."""
    if not isinstance(node, dict) or not isinstance(common, dict):
        return node
    out = {}
    for k, v in node.items():
        if k in common:
            c = common[k]
            if isinstance(v, (dict, list)) and v and _same(v, c):
                out[k] = COMMON_REF
                continue
            if isinstance(v, dict) and isinstance(c, dict):
                out[k] = _refify(v, c)
                continue
        out[k] = v
    return out


def derive_common(nodes: Sequence[Any], protected: Iterable[str] = ()) -> Dict:
    """Largest containers identical (key order included) at the same path in every node."""
    if len(nodes) < 2 or not all(isinstance(n, dict) for n in nodes):
        return {}
    skip = set(protected)
    out: Dict[str, Any] = {}
    for k in nodes[0]:
        if k in skip or not all(k in n for n in nodes):
            continue
        vals = [n[k] for n in nodes]
        if isinstance(vals[0], (dict, list)) and vals[0] and all(_same(v, vals[0]) for v in vals):
            out[k] = copy.deepcopy(vals[0])
        elif all(isinstance(v, dict) for v in vals):
            sub = derive_common(vals)
            if sub:
                out[k] = sub
    return out


# ------------------------------------------------------------ bindings / meta
def expand_bindings(raw: Dict, luna: Dict, common: Dict, where: str = "bindings.json") -> Dict:
    """On-disk (compact or legacy) bindings -> expanded in-memory dict."""
    data = _resolve(raw, common.get("bindings", {}), (), where)
    if "luna_class_order" not in data and "luna_class_order" in luna:
        items = list(data.items())
        pos = 1 if items and items[0][0] == "build" else 0
        items.insert(pos, ("luna_class_order", list(luna["luna_class_order"])))
        data = dict(items)
    for role, table in data.get("luna_tables", {}).items():
        for cls, spec in table.items():
            if not isinstance(spec, dict):
                continue
            merged = dict(spec)
            merged.setdefault("thunk_rva", ZERO_RVA)
            merged.setdefault("vtbl_rva", ZERO_RVA)
            if "methods" not in merged:
                methods = schema_methods(luna, role, cls)
                if methods is None:
                    raise ValueError(f"{where}: luna_tables.{role}.{cls} has no methods and none in {LUNA_SCHEMA_FILE}")
                merged["methods"] = methods
            ordered = {k: merged[k] for k in LUNA_SPEC_KEYS if k in merged}
            ordered.update({k: v for k, v in merged.items() if k not in ordered})
            table[cls] = ordered
    rvas = data.get("linux_engine_rvas")
    if isinstance(rvas, dict):
        data["linux_engine_rvas"] = [[k.split("#", 1)[0], v] for k, v in rvas.items()]
    return data


def _compact_bindings_raw(full: Dict, luna: Dict) -> Dict:
    data = copy.deepcopy(full)
    if _same(data.get("luna_class_order"), luna.get("luna_class_order")):
        del data["luna_class_order"]
    for role, table in data.get("luna_tables", {}).items():
        for cls, spec in table.items():
            if not isinstance(spec, dict) or tuple(spec) != LUNA_SPEC_KEYS:
                continue
            if luna and _same(spec["methods"], schema_methods(luna, role, cls)):
                del spec["methods"]
            if luna:
                for zero_key in ("thunk_rva", "vtbl_rva"):
                    if spec.get(zero_key) == ZERO_RVA:
                        del spec[zero_key]
    rvas = data.get("linux_engine_rvas")
    if (
        isinstance(rvas, list)
        and all(isinstance(p, list) and len(p) == 2 and isinstance(p[0], str) and "#" not in p[0] for p in rvas)
    ):
        seen: Dict[str, int] = collections.Counter()
        packed: Dict[str, Any] = {}
        for k, v in rvas:
            seen[k] += 1
            packed[k if seen[k] == 1 else f"{k}#{seen[k]}"] = v
        data["linux_engine_rvas"] = packed
    return data


def compact_bindings(full: Dict, luna: Dict, common: Dict) -> Dict:
    """Expanded bindings -> compact on-disk dict (falls back to `full` if not lossless)."""
    data = _refify(_compact_bindings_raw(full, luna), common.get("bindings", {}))
    try:
        if _same(expand_bindings(copy.deepcopy(data), luna, common), full):
            return data
    except ValueError:
        pass
    return copy.deepcopy(full)


def expand_meta(raw: Dict, common: Dict, where: str = "build.json") -> Dict:
    return _resolve(raw, common.get("meta", {}), (), where)


def compact_meta(full: Dict, common: Dict) -> Dict:
    shared = {k: v for k, v in common.get("meta", {}).items() if k not in _PROTECTED["meta"]}
    data = _refify(copy.deepcopy(full), shared)
    try:
        if _same(expand_meta(copy.deepcopy(data), common), full):
            return data
    except ValueError:
        pass
    return copy.deepcopy(full)


def render_build_files(meta: Dict, bindings: Optional[Dict], luna: Dict, common: Dict) -> Dict[str, str]:
    out = {"build.json": dumps(compact_meta(meta, common))}
    if bindings is not None:
        out["bindings.json"] = dumps(compact_bindings(bindings, luna, common))
    return out


def save_build(
    target_dir: pathlib.Path,
    meta: Dict,
    bindings: Optional[Dict],
    root: pathlib.Path,
    use_shared: bool = True,
) -> None:
    """Write one build's build.json / bindings.json.

    With `use_shared`, values are compacted against `root`'s luna_schema.json and
    common.json. Without it (e.g. `port --out-dir` candidates), the files are
    self-contained: fully expanded, only re-formatted.
    """
    luna, common = load_shared(root) if use_shared else ({}, {})
    for name, text in render_build_files(meta, bindings, luna, common).items():
        write_text_atomic(target_dir / name, text)


def render_compacted_tree(
    bundles: Sequence[Tuple[str, Dict, Dict]], active_bindings: Dict
) -> Dict[str, str]:
    """Re-derive luna_schema.json + common.json from all builds and render every file.

    `bundles` is `[(build_id, meta, bindings), ...]` in expanded form. Returns
    `{relative_path: text}` relative to `dst/builds/`.
    """
    luna = derive_luna_schema(active_bindings)
    raw_binds = [_compact_bindings_raw(b, luna) for _, _, b in bundles]
    common = {
        "bindings": derive_common(raw_binds, _PROTECTED["bindings"]),
        "meta": derive_common([m for _, m, _ in bundles], _PROTECTED["meta"]),
    }
    files = {LUNA_SCHEMA_FILE: dumps(luna), COMMON_FILE: dumps(common)}
    for bid, meta, binds in bundles:
        for name, text in render_build_files(meta, binds, luna, common).items():
            files[f"{bid}/{name}"] = text
    return files
