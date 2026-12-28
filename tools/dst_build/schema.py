"""Schema loader, binary path resolver, and strict mixed-build identity verifier."""

from __future__ import annotations

import dataclasses
import json
import os
import pathlib
from typing import Dict, List, Optional, Tuple, Union

from .pe_elf import ELF64Image, PE64Image, open_binary_image
from .store import expand_bindings, expand_meta, load_shared

BUILD_ROLES = ("linux_server", "windows_server", "windows_client")
DEFAULT_REPO = pathlib.Path(__file__).resolve().parents[2]


def hex_int(val: Union[int, str]) -> int:
    if isinstance(val, int):
        return val
    return int(str(val).strip(), 0)


@dataclasses.dataclass
class BuildBundle:
    build_id: str
    build_dir: pathlib.Path
    meta: Dict
    bindings: Dict

    def role_meta(self, role: str) -> Dict:
        return self.meta["roles"][role]

    def client_render_bindings(self) -> Dict:
        """Share the engine's AnimState identities with the client renderer."""
        client = self.bindings["win64_client_exclusive"]
        engine = self.bindings["win64_engine_profiles"]["windows_client"]
        rvas = dict(client["rvas"])
        rvas["vtbl_comp_animstate"] = engine["rm3"]["vtbl_comp_animstate"]
        for name in ("fn_anim_set_paused", "fn_anim_set_dtmult", "fn_anim_set_frame"):
            rvas[name] = engine["direct"][name]
        return {**client, "rvas": rvas}

    def linux_comp_anchors(self) -> Dict[int, int]:
        raw = self.meta["roles"]["linux_server"]["comp_vtable_anchors"]
        return {hex_int(slot): hex_int(target) for slot, target in raw.items()}

    def check_c_allowlist(self) -> Dict[Tuple[str, str, str], Tuple[set, str]]:
        role_to_bin = {
            "linux_server": "linux_srv",
            "windows_server": "win64_srv",
            "windows_client": "win64_cli",
        }
        out: Dict[Tuple[str, str, str], Tuple[set, str]] = {}
        for item in self.meta.get("check_c_allowlist", []):
            bin_nm = role_to_bin.get(item["role"], item["role"])
            key = (bin_nm, item["wrapper_fn"], item["rva_name"])
            targets = {hex_int(t) for t in item["allowed_vcall_targets"]}
            out[key] = (targets, item["reason"])
        return out


def builds_root(repo: pathlib.Path = DEFAULT_REPO) -> pathlib.Path:
    return repo / "dst" / "builds"


def get_supported_build_ids(repo: pathlib.Path = DEFAULT_REPO) -> List[str]:
    """Ordered release set. A work-in-progress directory never enables a build."""
    path = builds_root(repo) / "active_build.json"
    cfg = json.loads(path.read_text(encoding="utf-8"))
    compat = cfg["compatibility_builds"]
    if not isinstance(compat, list):
        raise ValueError(f"{path}: compatibility_builds must be a list")
    ids = [cfg["active_build"], *compat]
    if not all(isinstance(bid, str) and bid.isascii() and bid.isdecimal() for bid in ids):
        raise ValueError(f"{path}: expected decimal DST build IDs")
    if len(set(ids)) != len(ids):
        raise ValueError(f"{path}: duplicate DST build ID")
    return ids


def get_active_build_id(repo: pathlib.Path = DEFAULT_REPO) -> str:
    return get_supported_build_ids(repo)[0]


def list_known_builds(repo: pathlib.Path = DEFAULT_REPO) -> List[str]:
    root = builds_root(repo)
    if not root.is_dir():
        return []
    return sorted(
        p.name
        for p in root.iterdir()
        if p.is_dir() and (p / "build.json").is_file()
    )


def load_build(
    build_id: str,
    repo: pathlib.Path = DEFAULT_REPO,
    require_bindings: bool = True,
) -> BuildBundle:
    if not str(build_id).isascii() or not str(build_id).isdecimal():
        raise ValueError(f"Invalid DST build ID: {build_id!r}")
    bdir = builds_root(repo) / str(build_id)
    meta_path = bdir / "build.json"
    if not meta_path.is_file():
        raise FileNotFoundError(f"Unknown DST build {build_id!r}: missing {meta_path}")
    luna, common = load_shared(builds_root(repo))
    meta = expand_meta(json.loads(meta_path.read_text(encoding="utf-8")), common, str(meta_path))
    if str(meta.get("build")) != str(build_id):
        raise ValueError(f"{meta_path}: build field {meta.get('build')!r} != directory {build_id!r}")
    for role in BUILD_ROLES:
        if role not in meta.get("roles", {}):
            raise ValueError(f"{meta_path}: missing role {role!r}")
    bind_path = bdir / "bindings.json"
    if bind_path.is_file():
        bindings = expand_bindings(
            json.loads(bind_path.read_text(encoding="utf-8")), luna, common, str(bind_path)
        )
        if str(bindings.get("build")) != str(build_id):
            raise ValueError(f"{bind_path}: build does not match directory {build_id!r}")
    elif require_bindings:
        raise FileNotFoundError(f"Missing bindings manifest: {bind_path}")
    else:
        bindings = {}
    return BuildBundle(build_id=str(build_id), build_dir=bdir, meta=meta, bindings=bindings)


def load_active_build(
    repo: pathlib.Path = DEFAULT_REPO,
    require_bindings: bool = True,
) -> BuildBundle:
    return load_build(get_active_build_id(repo), repo=repo, require_bindings=require_bindings)


def _steam_roots() -> List[pathlib.Path]:
    roots: List[pathlib.Path] = []
    if os.environ.get("DST_STEAMAPPS"):
        roots.append(pathlib.Path(os.environ["DST_STEAMAPPS"]) / "common")
    home = pathlib.Path.home()
    roots.extend(
        [
            pathlib.Path("/mnt/data/SteamLibrary/steamapps/common"),
            home / ".local/share/Steam/steamapps/common",
            home / ".steam/steam/steamapps/common",
            pathlib.Path("/opt/steam/steamapps/common"),
        ]
    )
    return roots


def _resolve_one_binary(
    explicit: Optional[Union[str, pathlib.Path]],
    dst_dir: Optional[Union[str, pathlib.Path]],
    env_vars: Tuple[str, ...],
    direct_name: str,
    steam_rel: str,
) -> pathlib.Path:
    if explicit is not None and str(explicit).strip():
        return pathlib.Path(explicit)
    if dst_dir is None:
        for ev in env_vars:
            val = os.environ.get(ev)
            if val and val.strip():
                return pathlib.Path(val)
        dst_dir = os.environ.get("DST_DIR")
    if dst_dir is not None and str(dst_dir).strip():
        d = pathlib.Path(dst_dir)
        for cand in (d / direct_name, d / "bin64" / direct_name):
            if cand.is_file():
                return cand
        return d / direct_name
    roots = _steam_roots()
    for root in roots:
        cand = root / steam_rel
        if cand.is_file():
            return cand
    return roots[0] / steam_rel


def discover_binary_triple(
    bin_lin: Optional[Union[str, pathlib.Path]] = None,
    bin_srv: Optional[Union[str, pathlib.Path]] = None,
    bin_cli: Optional[Union[str, pathlib.Path]] = None,
    dst_dir: Optional[Union[str, pathlib.Path]] = None,
) -> Dict[str, pathlib.Path]:
    """
    Unified DST binary discovery across verify_win64_rvas.py, verify_bin_cfg.py, and dst_build:
      1. Explicit CLI arguments always take highest priority.
      2. Accepts BOTH env var naming schemes (DST_WIN64_SRV / DST_WIN64_SERVER, etc.).
      3. Optional `--dst-dir` staging directory containing flat or `bin64/` binaries.
      4. SteamLibrary fallback.
    """
    return {
        "linux_server": _resolve_one_binary(
            bin_lin,
            dst_dir,
            ("DST_LINUX_SRV", "DST_LINUX_SERVER"),
            "dontstarve_dedicated_server_nullrenderer_x64",
            "Don't Starve Together Dedicated Server/bin64/dontstarve_dedicated_server_nullrenderer_x64",
        ),
        "windows_server": _resolve_one_binary(
            bin_srv,
            dst_dir,
            ("DST_WIN64_SRV", "DST_WIN64_SERVER"),
            "dontstarve_dedicated_server_nullrenderer_x64.exe",
            "Don't Starve Together/bin64/dontstarve_dedicated_server_nullrenderer_x64.exe",
        ),
        "windows_client": _resolve_one_binary(
            bin_cli,
            dst_dir,
            ("DST_WIN64_CLI", "DST_WIN64_CLIENT"),
            "dontstarve_steam_x64.exe",
            "Don't Starve Together/bin64/dontstarve_steam_x64.exe",
        ),
    }


def match_role_identity(
    img: Union[PE64Image, ELF64Image], role: str, role_meta: Dict
) -> Tuple[bool, str]:
    if role == "linux_server":
        if img.is_pe or not isinstance(img, ELF64Image):
            return False, f"expected ELF64 for linux_server, got PE64 ({img.path})"
        exp_bid = role_meta["gnu_build_id"].lower()
        got_bid = (img.build_id or "").lower()
        if got_bid != exp_bid:
            return False, f"GNU Build-ID {got_bid or '<none>'} != expected {exp_bid}"
        return True, f"build_id={got_bid} size={img.size_bytes}"
    if not img.is_pe or not isinstance(img, PE64Image):
        return False, f"expected PE64 for {role}, got ELF64 ({img.path})"
    exp_ts = hex_int(role_meta["timestamp"])
    exp_sz = hex_int(role_meta["size_of_image"])
    exp_ep = hex_int(role_meta["entry_point"])
    ok = img.ts == exp_ts and img.img_sz == exp_sz and img.ep == exp_ep
    desc = f"ts=0x{img.ts:08x} img_sz=0x{img.img_sz:08x} ep=0x{img.ep:06x} size={img.size_bytes}"
    if not ok:
        return (
            False,
            f"{desc} != expected (ts=0x{exp_ts:08x}, img_sz=0x{exp_sz:08x}, ep=0x{exp_ep:06x})",
        )
    return True, desc


def find_supported_build(path: pathlib.Path, role: str, repo: pathlib.Path = DEFAULT_REPO) -> Optional[BuildBundle]:
    """Match an installed role against released profiles only."""
    image = open_binary_image(pathlib.Path(path))
    for build_id in get_supported_build_ids(repo):
        bundle = load_build(build_id, repo)
        matches, _ = match_role_identity(image, role, bundle.role_meta(role))
        if matches:
            return bundle
    return None


def identify_known_build(
    img: Union[PE64Image, ELF64Image],
    role: str,
    repo: pathlib.Path = DEFAULT_REPO,
) -> Optional[str]:
    for bid in list_known_builds(repo):
        bundle = load_build(bid, repo=repo, require_bindings=False)
        ok, _ = match_role_identity(img, role, bundle.role_meta(role))
        if ok:
            return bid
    return None


def verify_triple_identities(
    bundle: BuildBundle,
    role_paths: Dict[str, pathlib.Path],
    repo: pathlib.Path = DEFAULT_REPO,
    check_sha256: bool = False,
) -> Tuple[bool, Dict[str, str], List[str]]:
    """
    Verify binary identities for any subset (or full triple) of roles against `bundle`.
    Detects and explicitly reports mixed-build binary sets (e.g. Windows 768513 + Linux 765779).
    """
    errors: List[str] = []
    summaries: Dict[str, str] = {}
    detected_builds: Dict[str, str] = {}

    for role, path in role_paths.items():
        if not path.is_file():
            errors.append(f"{role}: missing binary file {path}")
            continue
        img = open_binary_image(path)
        rm = bundle.role_meta(role)
        ok, desc = match_role_identity(img, role, rm)
        matched_bid = bundle.build_id if ok else identify_known_build(img, role, repo=repo)
        detected_builds[role] = matched_bid or "unknown"
        summaries[role] = f"{path} [{desc}] -> build={detected_builds[role]}"
        if not ok:
            extra = f" (matches known DST build {matched_bid})" if matched_bid else ""
            errors.append(
                f"{role} identity mismatch for target build {bundle.build_id}: {desc}{extra} ({path})"
            )
            continue
        if check_sha256:
            allowed_shas = [rm["sha256"].lower()] if rm.get("sha256") else []
            allowed_shas.extend(s.lower() for s in rm.get("alt_sha256", ()))
            if not allowed_shas:
                errors.append(f"{role} missing SHA-256 in profile {bundle.build_id}")
            elif img.sha256.lower() not in allowed_shas:
                errors.append(
                    f"{role} SHA-256 mismatch: got {img.sha256} != expected {rm['sha256']} ({path})"
                )

    distinct = sorted(set(detected_builds.values()))
    if len(distinct) > 1:
        mix_desc = ", ".join(f"{r}={b}" for r, b in sorted(detected_builds.items()))
        errors.insert(0, f"Mixed-build binary set rejected: {mix_desc}")

    return len(errors) == 0, summaries, errors
