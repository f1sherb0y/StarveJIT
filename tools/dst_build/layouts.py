"""Automated C++ struct layout specification, binary-disassembly verifier & cross-build extractor.

Covers 19 Klei C++ engine, component, simulation, Bullet physics, and Win64 client subsystems
across Linux x86-64 SysV (`linux_server`) and Win64 MSVC (`windows_server` + `windows_client`).
"""

from __future__ import annotations

import bisect
from collections import Counter
import copy
import dataclasses
import difflib
import pathlib
import re
import struct
from typing import Callable, Dict, Iterable, List, Optional, Sequence, Set, Tuple, Union

try:
    from tools.bin_cfg.binary_disasm import BinaryImage
except ModuleNotFoundError:
    from bin_cfg.binary_disasm import BinaryImage  # type: ignore[no-redef]

from .pe_elf import ELF64Image, PE64Image
from .schema import BuildBundle, hex_int
from .solver import RE_HEX_TARGET, RoleSolver

# Ordered class -> C macro prefix map (`SJ_<PREFIX>_LIN_OFF_<FIELD>` / `SJ_<PREFIX>_WIN_OFF_<FIELD>`).
# Keep existing 4 prefixes (`SJ_PHYS`, `SJ_ANIM`, `SJ_DRAWABLE_ANIM`, `SJ_EM`) 100% identical!
LAYOUT_CLASS_PREFIXES: Dict[str, Tuple[str, int]] = {
    "cPhysicsComponent": ("SJ_PHYS", 2),
    "cAnimStateComponent": ("SJ_ANIM", 3),
    "cDrawableAnim": ("SJ_DRAWABLE_ANIM", 3),
    "cEntityManager": ("SJ_EM", 3),
    "cEntity": ("SJ_ENT", 3),
    "cTransformComponent": ("SJ_TR", 3),
    "cNetworkComponent": ("SJ_NETCOMP", 3),
    "cNetVar": ("SJ_NETVAR", 2),
    "cSoundEmitterComponent": ("SJ_SOUND", 2),
    "cLightComponent": ("SJ_LIGHT", 2),
    "cFollowerComponent": ("SJ_FOLLOWER", 2),
    "cMiniMapEntityComponent": ("SJ_MINIMAP", 2),
    "cUITransformComponent": ("SJ_UITR", 3),
    "SpatialHash": ("SJ_SH", 2),
    "cSimulation": ("SJ_SIM", 3),
    "btRigidBody": ("SJ_BT_BODY", 3),
    "btDiscreteDynamicsWorld": ("SJ_BT_WORLD", 3),
    "btBroadphaseProxy": ("SJ_BT_PROXY", 2),
    "cWin64Client": ("SJ_WCLI", 4),
}

RE_SIGNED_STRUCT_MEM = re.compile(
    r"\[(?:r(?:ax|bx|cx|dx|si|di|bp)|r(?:8|9|10|11|12|13|14|15))"
    r"(?:\+(?:r(?:ax|bx|cx|dx|si|di|bp)|r(?:8|9|10|11|12|13|14|15))(?:\*[1248])?)?"
    r"(?:([+-]0x[0-9a-fA-F]+))?\]"
)
RE_REG_ADD_IMM = re.compile(
    r"^add\s+(?:r(?:ax|bx|cx|dx|si|di|bp)|r(?:8|9|10|11|12|13|14|15)),\s*(-?0x[0-9a-fA-F]+)\b"
)
RE_GP64 = re.compile(r"\b(?:r(?:ax|bx|cx|dx|si|di|bp)|r(?:8|9|10|11|12|13|14|15))\b")
RE_GP32 = re.compile(r"\b(?:e(?:ax|bx|cx|dx|si|di|bp)|r(?:8|9|10|11|12|13|14|15)d)\b")
RE_GP8_16 = re.compile(
    r"\b(?:[abcd]x|[sd]i|bp|[abcd][lh]|(?:si|di|bp)l|r(?:8|9|10|11|12|13|14|15)[wb])\b"
)


def insn_signed_struct_disps(ins_op: str, *, ins_mn: str, allow_reg_add: bool = False) -> List[int]:
    if ins_mn in ("call", "callq", "jmp", "jmpq"):
        return []
    main = ins_op.partition("#")[0].strip()
    out: List[int] = []
    for m in RE_SIGNED_STRUCT_MEM.finditer(main):
        out.append(int(m.group(1), 16) if m.group(1) else 0)
    if allow_reg_add and ins_mn == "add":
        ma = RE_REG_ADD_IMM.match(f"add {main}")
        if ma:
            out.append(int(ma.group(1), 16))
    return out


def eval_linux_rva_dict(pairs: Sequence[Sequence[str]]) -> Dict[str, int]:
    lr: Dict[str, int] = {}
    for k, expr in pairs:
        s = expr.strip()
        m_hex = re.fullmatch(r"(0x[0-9a-fA-F]+|\d+)[uUlL]*", s)
        if m_hex:
            lr[k] = int(m_hex.group(1), 0)
            continue
        e = re.sub(r"\b(0x[0-9a-fA-F]+|\d+)[uUlL]*\b", r"\1", s)
        e = re.sub(r"\bDST_\w+\b", lambda m: str(lr.get(m.group(0), m.group(0))), e)
        try:
            lr[k] = int(eval(e, {"__builtins__": {}}, {}))
        except Exception:
            pass
    return lr


def fmt_off_like(old_val: str, new_int: int) -> str:
    m = re.fullmatch(r"0x([0-9a-fA-F]+)", old_val.strip())
    w = len(m.group(1)) if m else 2
    return f"0x{new_int:0{w}x}"


@dataclasses.dataclass(frozen=True)
class AnchorRef:
    """Declarative binary anchor recipe for resolving a function or code site RVA."""

    kind: str
    args: Tuple[Union[str, int], ...] = ()
    follow_tail_jmp: bool = False
    enclosing_fn: bool = False


def lin_rva(key: str, *, follow_tail_jmp: bool = False, enclosing_fn: bool = False) -> AnchorRef:
    return AnchorRef("lin_rva", (key,), follow_tail_jmp=follow_tail_jmp, enclosing_fn=enclosing_fn)


def lin_vslot(vtbl_key: str, slot_off: int) -> AnchorRef:
    return AnchorRef("lin_vslot", (vtbl_key, slot_off))


def win_prof(group: str, key: str, *, follow_tail_jmp: bool = False, enclosing_fn: bool = False) -> AnchorRef:
    return AnchorRef("win_prof", (group, key), follow_tail_jmp=follow_tail_jmp, enclosing_fn=enclosing_fn)


def win_vslot(group: str, vtbl_key: str, slot_off: int) -> AnchorRef:
    return AnchorRef("win_vslot", (group, vtbl_key, slot_off))


def win_cli(key: str, offset_delta: int = 0, *, enclosing_fn: bool = False) -> AnchorRef:
    return AnchorRef("win_cli", (key, offset_delta), enclosing_fn=enclosing_fn)


def luna_m(cls_name: str, method: str) -> AnchorRef:
    return AnchorRef("luna_m", (cls_name, method))


def luna_callee(cls_name: str, method: str, call_idx: int = -1) -> AnchorRef:
    return AnchorRef("luna_callee", (cls_name, method, call_idx))


def luna_ctor(cls_name: str) -> AnchorRef:
    return AnchorRef("luna_ctor", (cls_name,))


def win_uf_caller() -> AnchorRef:
    return AnchorRef("win_uf_caller", ())


def fn_callee(base_anchor: AnchorRef, call_idx: int = -1) -> AnchorRef:
    return AnchorRef("fn_callee", (base_anchor, call_idx))


def pic_jtbl_case(base_anchor: AnchorRef, case_idx: int) -> AnchorRef:
    return AnchorRef("pic_jtbl_case", (base_anchor, case_idx))


@dataclasses.dataclass(frozen=True)
class FieldSpec:
    """Specification for verifying and extracting one `(class, abi, field)` offset."""

    field: str
    anchor: Optional[AnchorRef] = None
    max_bytes: int = 0x280
    disp_bias: int = 0  # insn_disp == field_off + disp_bias
    roles: Optional[Tuple[str, ...]] = None  # override default roles for ABI (e.g. ("windows_client",))
    special: str = ""  # "", "waker", "related_begin", "related_end", "derived_delta", "client_raw_u8", "client_raw_u32"
    base_field: str = ""
    delta: int = 0
    alt_anchor: Optional[AnchorRef] = None  # optional secondary cross-check / fallback anchor
    allow_reg_add: bool = False  # also match `add <reg64>, 0xNN` subobject pointer arithmetic


# ---------------------------------------------------------------------------
# Authoritative 19-Class Layout Anchor Table (Linux x86-64 SysV & Win64 MSVC)
# ---------------------------------------------------------------------------

CLASS_FIELD_SPECS: Dict[str, Dict[str, Tuple[FieldSpec, ...]]] = {
    "cPhysicsComponent": {
        "linux_x64": (
            FieldSpec("owner_ent", lin_rva("DST_OFF_PHYS_UPDATE_ACTIVE")),
            FieldSpec("waker", lin_rva("DST_OFF_DB_PHYSICS_SETMVEL_FN"), special="waker"),
            FieldSpec("related_begin", lin_rva("DST_OFF_PHYS_DTOR"), special="related_begin"),
            FieldSpec("related_end", lin_rva("DST_OFF_PHYS_DTOR"), special="related_end"),
            FieldSpec("transform", lin_rva("DST_OFF_DB_PHYSICS_SETMVEL_FN")),
            FieldSpec("radius", luna_m("Physics", "GetRadius")),
            FieldSpec("mass", luna_m("Physics", "GetMass")),
            FieldSpec("height", luna_m("Physics", "GetHeight")),
            FieldSpec("damping", lin_rva("DST_OFF_DB_PHYSICS_SETDAMP_FN")),
            FieldSpec("world", lin_rva("DST_OFF_PHYS_ADD_TO_WORLD")),
            FieldSpec("friction", lin_rva("DST_OFF_DB_PHYSICS_SETFRIC_FN")),
            FieldSpec("motor_x", luna_m("Physics", "GetMotorVel")),
            FieldSpec("motor_y", luna_m("Physics", "GetMotorVel")),
            FieldSpec("motor_z", luna_m("Physics", "GetMotorVel")),
            FieldSpec("saved_motor_x", lin_rva("DST_OFF_DB_PHYSICS_SETMVELOVR_FN")),
            FieldSpec(
                "saved_motor_y",
                lin_rva("DST_OFF_DB_PHYSICS_SETMVELOVR_FN"),
                special="derived_delta",
                base_field="saved_motor_x",
                delta=0x04,
                disp_bias=-0x04,
            ),
            FieldSpec("saved_motor_z", lin_rva("DST_OFF_DB_PHYSICS_SETMVELOVR_FN")),
            FieldSpec("body", lin_rva("DST_OFF_PHYS_UPDATE_ACTIVE")),
            FieldSpec("shape", lin_rva("DST_OFF_DB_PHYSICS_SETSHAPE_FN"), max_bytes=0x500),
            FieldSpec("sec_world_obj", lin_rva("DST_OFF_PHYS_REM_FROM_WORLD")),
            FieldSpec("motion_state", lin_rva("DST_OFF_DB_PHYSICS_SETSHAPE_FN"), max_bytes=0x500),
            FieldSpec("restitution", lin_rva("DST_OFF_DB_PHYSICS_SETREST_FN")),
            FieldSpec("active", luna_m("Physics", "IsActive")),
            FieldSpec("keep_on_sleep", lin_rva("DST_OFF_PHYS_UPDATE_ACTIVE")),
            FieldSpec("wake_cnt", lin_rva("DST_OFF_PHYS_UPDATE_ACTIVE")),
            FieldSpec("cmask", luna_m("Physics", "GetCollisionMask")),
            FieldSpec("local_cmask", lin_rva("DST_OFF_PHYS_ADD_TO_WORLD")),
            FieldSpec("cgroup", luna_m("Physics", "GetCollisionGroup")),
            FieldSpec("prior_rep_flags", lin_vslot("DST_OFF_VTBL_COMP_PHYSICS", 0xB0)),
            FieldSpec("dirty_rep_flags", lin_vslot("DST_OFF_VTBL_COMP_PHYSICS", 0xB0)),
        ),
        "win64_msvc": (
            FieldSpec("owner_ent", win_prof("bullet", "phys_update_active")),
            FieldSpec("waker", win_prof("direct", "fn_phys_set_mvel"), special="waker"),
            FieldSpec("related_begin", win_prof("bullet", "phys_setshape_dup"), special="related_begin"),
            FieldSpec("related_end", win_prof("bullet", "phys_setshape_dup"), special="related_end"),
            FieldSpec(
                "transform",
                win_prof("direct", "fn_phys_set_mvel"),
                alt_anchor=win_prof("direct", "fn_phys_set_mvel", follow_tail_jmp=True),
            ),
            FieldSpec("radius", luna_m("Physics", "GetRadius")),
            FieldSpec("mass", luna_m("Physics", "GetMass")),
            FieldSpec("height", luna_m("Physics", "GetHeight")),
            FieldSpec("damping", win_prof("direct", "fn_phys_set_damp")),
            FieldSpec("world", win_prof("bullet", "phys_add_to_world")),
            FieldSpec("friction", win_prof("direct", "fn_phys_set_frict")),
            FieldSpec("motor_x", luna_m("Physics", "GetMotorVel")),
            FieldSpec("motor_y", luna_m("Physics", "GetMotorVel")),
            FieldSpec("motor_z", luna_m("Physics", "GetMotorVel")),
            FieldSpec("saved_motor_x", win_prof("direct", "fn_phys_set_mvelovr")),
            FieldSpec("saved_motor_y", win_prof("direct", "fn_phys_set_mvelovr")),
            FieldSpec("saved_motor_z", win_prof("direct", "fn_phys_set_mvelovr")),
            FieldSpec("body", win_prof("bullet", "phys_update_active")),
            FieldSpec("shape", win_prof("direct", "fn_phys_set_shape"), max_bytes=0x500),
            FieldSpec("sec_world_obj", win_prof("bullet", "phys_rem_from_world")),
            FieldSpec("motion_state", win_prof("direct", "fn_phys_set_shape"), max_bytes=0x500),
            FieldSpec("restitution", win_prof("direct", "fn_phys_set_restit")),
            FieldSpec("active", luna_m("Physics", "IsActive")),
            FieldSpec("keep_on_sleep", win_prof("bullet", "phys_update_active")),
            FieldSpec("wake_cnt", win_prof("bullet", "phys_update_active")),
            FieldSpec("cmask", luna_m("Physics", "GetCollisionMask")),
            FieldSpec("local_cmask", win_prof("bullet", "phys_add_to_world")),
            FieldSpec("cgroup", luna_m("Physics", "GetCollisionGroup")),
            FieldSpec("prior_rep_flags", win_vslot("rm3", "vtbl_comp_physics", 0xB0)),
            FieldSpec("dirty_rep_flags", win_vslot("rm3", "vtbl_comp_physics", 0xB0)),
        ),
    },
    "cAnimStateComponent": {
        "linux_x64": (
            FieldSpec("owner_ent", lin_rva("DST_OFF_DB_ANIM_SETFINOFS_FN")),
            FieldSpec("time", lin_rva("DST_OFF_DB_ANIM_SETTIME_FN")),
            FieldSpec("dt_multiplier", lin_rva("DST_OFF_DB_ANIM_SETDTMUL_FN")),
            FieldSpec("cur_anim_hash", luna_m("AnimState", "GetCurrentAnimationHash")),
            FieldSpec("bank_hash", luna_m("AnimState", "GetBankHash")),
            FieldSpec("build_hash", lin_rva("DST_OFF_DB_ANIM_SETBUILD_FN")),
            FieldSpec("skin_build_hash", lin_rva("DST_OFF_DB_ANIM_SETBUILD_FN")),
            FieldSpec("play_mode", lin_rva("DST_OFF_DB_ANIM_SETFRAME_FN")),
            FieldSpec("ray_test_on_bb", lin_rva("DST_OFF_DB_ANIM_SETRAYTEST_FN")),
            FieldSpec("paused", lin_rva("DST_OFF_DB_ANIM_PAUSERES_FN")),
            FieldSpec("prior_rep_flags", lin_vslot("DST_OFF_VTBL_COMP_ANIMSTATE", 0xB0)),
            FieldSpec("dirty_rep_flags", lin_vslot("DST_OFF_VTBL_COMP_ANIMSTATE", 0xB0)),
            FieldSpec("rep_time", lin_rva("DST_OFF_DB_ANIM_SETTIME_FN")),
            FieldSpec("add_colour", lin_rva("DST_OFF_ANIM_SETADDCOL_FN")),
            FieldSpec("mult_colour", lin_rva("DST_OFF_ANIM_SETMULTCOL_FN")),
            FieldSpec("hue", lin_rva("DST_OFF_DB_ANIM_SETHUE_FN")),
            FieldSpec("saturation", lin_rva("DST_OFF_DB_ANIM_SETSAT_FN")),
            FieldSpec("brightness", lin_rva("DST_OFF_DB_ANIM_SETBRIGHT_FN")),
            FieldSpec("override_flags", lin_rva("DST_OFF_DB_ANIM_SETHUE_FN")),
            FieldSpec("drawable", lin_rva("DST_OFF_DB_ANIM_SETFRAME_FN")),
            FieldSpec("facing", luna_m("AnimState", "GetCurrentFacing")),
            FieldSpec("animate_while_paused", lin_rva("DST_OFF_DB_ANIM_ANIMPAUSED_FN")),
            FieldSpec("hidden_begin", lin_rva("DST_OFF_DB_ANIM_HIDE_FN")),
            FieldSpec("hidden_end", lin_rva("DST_OFF_DB_ANIM_HIDE_FN")),
            FieldSpec("hidden_cap", lin_rva("DST_OFF_DB_ANIM_HIDE_FN")),
            FieldSpec("sort_order", lin_rva("DST_OFF_DB_ANIM_SETSORTORD_FN")),
        ),
        "win64_msvc": (
            FieldSpec("owner_ent", luna_callee("AnimState", "GetCurrentFacing", 0)),
            FieldSpec(
                "time",
                win_cli("anim_time_copy", 2),
                roles=("windows_client",),
                special="client_raw_u8",
                alt_anchor=win_prof("direct", "fn_anim_set_time"),
            ),
            FieldSpec("dt_multiplier", win_prof("direct", "fn_anim_set_dtmult")),
            FieldSpec("cur_anim_hash", luna_m("AnimState", "GetCurrentAnimationHash")),
            FieldSpec("bank_hash", luna_m("AnimState", "GetBankHash")),
            FieldSpec("build_hash", win_prof("direct", "fn_anim_set_build")),
            FieldSpec("skin_build_hash", win_prof("direct", "fn_anim_set_build")),
            FieldSpec("play_mode", win_prof("direct", "fn_anim_set_frame")),
            FieldSpec("ray_test_on_bb", win_prof("direct", "fn_anim_set_raytest")),
            FieldSpec("paused", win_prof("direct", "fn_anim_set_paused")),
            FieldSpec("prior_rep_flags", win_vslot("rm3", "vtbl_comp_animstate", 0xB0)),
            FieldSpec("dirty_rep_flags", win_vslot("rm3", "vtbl_comp_animstate", 0xB0)),
            FieldSpec("rep_time", win_prof("direct", "fn_anim_set_time")),
            FieldSpec("add_colour", win_prof("direct", "fn_anim_set_addcol")),
            FieldSpec("mult_colour", win_prof("direct", "fn_anim_set_multcol")),
            FieldSpec("hue", win_prof("direct", "fn_anim_set_hue")),
            FieldSpec("saturation", win_prof("direct", "fn_anim_set_sat")),
            FieldSpec("brightness", win_prof("direct", "fn_anim_set_bri")),
            FieldSpec("override_flags", win_prof("direct", "fn_anim_set_hue")),
            FieldSpec("drawable", win_prof("direct", "fn_anim_set_frame")),
            FieldSpec("facing", luna_m("AnimState", "GetCurrentFacing")),
            FieldSpec(
                "animate_while_paused",
                win_cli("anim_while_paused"),
                roles=("windows_client",),
            ),
            FieldSpec("hidden_begin", win_prof("direct", "fn_anim_hide")),
            FieldSpec("hidden_end", win_prof("direct", "fn_anim_hide")),
            FieldSpec(
                "hidden_cap",
                win_prof("direct", "fn_anim_hide"),
                special="derived_delta",
                base_field="hidden_begin",
                delta=0x10,
                disp_bias=-0x18,  # verifies vec alloc_proxy base (hidden_cap - 0x18) in fn_anim_hide
            ),
            FieldSpec("sort_order", win_prof("direct", "fn_anim_set_sortord")),
        ),
    },
    "cDrawableAnim": {
        "linux_x64": (
            FieldSpec("inherit_sort", luna_m("AnimState", "GetInheritsSortKey")),
            FieldSpec("layer", lin_rva("DST_OFF_DB_ANIM_SETLAYER_FN")),
            FieldSpec("cur_anim_def", lin_rva("DST_OFF_DB_ANIM_SETFRAME_FN")),
        ),
        "win64_msvc": (
            FieldSpec("inherit_sort", luna_m("AnimState", "GetInheritsSortKey")),
            FieldSpec("layer", win_prof("direct", "fn_anim_set_layer")),
            FieldSpec("cur_anim_def", win_prof("direct", "fn_anim_set_frame")),
            FieldSpec("time", win_cli("anim_time_copy", 5), roles=("windows_client",), special="client_raw_u32"),
            FieldSpec("ui", win_cli("anim_render_ui", 3), roles=("windows_client",), special="client_raw_u32"),
        ),
    },
    "cEntityManager": {
        "linux_x64": (
            FieldSpec("next_guid", lin_rva("DST_OFF_EM_CREATE_ENTITY"), max_bytes=0x450),
            FieldSpec("next_local_guid", lin_rva("DST_OFF_EM_CREATE_ENTITY"), max_bytes=0x450),
            FieldSpec("sim", lin_rva("DST_OFF_EM_CREATE_ENTITY"), max_bytes=0x450),
            FieldSpec("wall_update_lists_begin", lin_rva("DST_OFF_EM_WALL_UPDATE"), max_bytes=0x450),
            FieldSpec("wall_update_lists_end", lin_rva("DST_OFF_EM_WALL_UPDATE"), max_bytes=0x450),
            FieldSpec("update_lists_begin", lin_rva("DST_OFF_EM_UPDATE"), max_bytes=0x450),
            FieldSpec("update_lists_end", lin_rva("DST_OFF_EM_UPDATE"), max_bytes=0x450),
            FieldSpec("post_update_lists_begin", lin_rva("DST_OFF_POSTUPDATE"), max_bytes=0x260),
            FieldSpec("post_update_lists_end", lin_rva("DST_OFF_POSTUPDATE"), max_bytes=0x260),
            FieldSpec("ents_begin", lin_rva("DST_OFF_GET_ENT_BY_GUID"), max_bytes=0x260),
            FieldSpec("ents_end", lin_rva("DST_OFF_GET_ENT_BY_GUID"), max_bytes=0x260),
            FieldSpec("new_ents_begin", lin_rva("DST_OFF_GET_ENT_BY_GUID"), max_bytes=0x260),
            FieldSpec("new_ents_end", lin_rva("DST_OFF_GET_ENT_BY_GUID"), max_bytes=0x260),
            FieldSpec("awake_ents_begin", lin_rva("DST_OFF_EM_SET_SLEEPING"), max_bytes=0x450),
            FieldSpec("awake_ents_end", lin_rva("DST_OFF_EM_SET_SLEEPING"), max_bytes=0x450),
            FieldSpec("complist_begin", lin_rva("DST_OFF_ENT_ADD_PHYSICS"), max_bytes=0x680),
            FieldSpec("complist_end", lin_rva("DST_OFF_ENT_ADD_PHYSICS"), max_bytes=0x680),
            FieldSpec("factory_mutex", lin_rva("DST_OFF_ENT_ADD_PHYSICS"), max_bytes=0x680),
            FieldSpec("factories_begin", lin_rva("DST_OFF_ENT_ADD_PHYSICS"), max_bytes=0x680),
            FieldSpec("factories_end", lin_rva("DST_OFF_ENT_ADD_PHYSICS"), max_bytes=0x680),
            FieldSpec("ent_chunks", lin_rva("DST_OFF_EM_CREATE_ENTITY"), max_bytes=0x680),
            FieldSpec("ent_chunk_cnt", lin_rva("DST_OFF_EM_CREATE_ENTITY"), max_bytes=0x680),
            FieldSpec("spatial_hash", lin_rva("DST_OFF_EM_CHECK_SLEEPERS"), max_bytes=0x680),
            FieldSpec("awake_spatial_hash", lin_rva("DST_OFF_EM_SET_SLEEPING"), max_bytes=0x680),
            FieldSpec("sleep_on", lin_rva("DST_OFF_POSTUPDATE"), max_bytes=0x260),
            FieldSpec("sleep_dirty", lin_rva("DST_OFF_EM_CHECK_SLEEPERS"), max_bytes=0x680),
        ),
        "win64_msvc": (
            FieldSpec("next_guid", win_prof("direct", "fn_em_create_ent"), max_bytes=0x450),
            FieldSpec("next_local_guid", win_prof("direct", "fn_em_create_ent"), max_bytes=0x450),
            FieldSpec("sim", win_prof("direct", "fn_em_create_ent"), max_bytes=0x450),
            FieldSpec("update_lists_begin", win_prof("core", "em_update"), max_bytes=0x450),
            FieldSpec("update_lists_end", win_prof("core", "em_update"), max_bytes=0x450),
            FieldSpec("wall_update_lists_begin", win_prof("core", "em_wallupdate"), max_bytes=0x450),
            FieldSpec("wall_update_lists_end", win_prof("core", "em_wallupdate"), max_bytes=0x450),
            FieldSpec("post_update_lists_begin", win_prof("core", "entmgr_postupdate"), max_bytes=0x260),
            FieldSpec("post_update_lists_end", win_prof("core", "entmgr_postupdate"), max_bytes=0x260),
            FieldSpec("ents_begin", win_prof("core", "entmgr_get_by_guid"), max_bytes=0x260),
            FieldSpec("ents_end", win_prof("core", "entmgr_get_by_guid"), max_bytes=0x260),
            FieldSpec("new_ents_begin", win_prof("direct", "fn_em_create_ent"), max_bytes=0x450),
            FieldSpec("new_ents_end", win_prof("direct", "fn_em_create_ent"), max_bytes=0x450),
            FieldSpec("spatial_hash", win_prof("spatial", "em_find_entities"), max_bytes=0x260),
            FieldSpec("sleep_on", win_prof("core", "entmgr_postupdate"), max_bytes=0x260),
            FieldSpec("sleep_dirty", win_prof("core", "em_flush_pending"), max_bytes=0x600),
        ),
    },
    "cEntity": {
        "linux_x64": (
            FieldSpec("guid", luna_m("Entity", "GetGUID")),
            FieldSpec("name_str", luna_m("Entity", "GetName")),
            FieldSpec("prefab_str", lin_rva("DST_OFF_DB_ENTITY_SETPREFAB_FN")),
            FieldSpec("prefab_hash", lin_rva("DST_OFF_DB_ENTITY_SETPREFAB_FN")),
            FieldSpec("children_begin", lin_rva("DST_OFF_ENT_DTOR"), max_bytes=0x450),
            FieldSpec("children_end", lin_rva("DST_OFF_ENT_DTOR"), max_bytes=0x450),
            FieldSpec("parent", luna_m("Entity", "GetParent")),
            FieldSpec("platform_children_begin", lin_rva("DST_OFF_DB_TRANSFORM_SETROT_FN")),
            FieldSpec("platform_children_end", lin_rva("DST_OFF_DB_TRANSFORM_SETROT_FN")),
            FieldSpec("platform", luna_m("Entity", "GetPlatform")),
            FieldSpec("sim", lin_rva("DST_OFF_ENT_SETPARENT_FN"), max_bytes=0x450),
            FieldSpec("comps_begin", lin_rva("DST_OFF_ENT_SETPARENT_FN"), max_bytes=0x450),
            FieldSpec("comps_end", lin_rva("DST_OFF_ENT_SETPARENT_FN"), max_bytes=0x450),
            FieldSpec("scene_node", lin_rva("DST_OFF_ENT_SETPARENT_FN"), max_bytes=0x450),
            FieldSpec("ui_node", lin_rva("DST_OFF_ENT_SETPARENT_FN"), max_bytes=0x450),
            FieldSpec("visible", luna_m("Entity", "IsVisible")),
            FieldSpec("selected", luna_m("Entity", "SetSelected")),
            FieldSpec("tagset", lin_rva("DST_OFF_DB_LIGHT_ENABLE_FN")),
            FieldSpec("tags_dirty", lin_rva("DST_OFF_ENT_POST_SERIALIZE"), max_bytes=0x350),
            FieldSpec("netvars_tree", lin_rva("DST_OFF_ENT_POST_SERIALIZE"), max_bytes=0x350),
            FieldSpec("nv_ever_dirty", lin_rva("DST_OFF_ENT_POST_SERIALIZE"), max_bytes=0x350),
            FieldSpec("nv_dirty_rearm", lin_rva("DST_OFF_ENT_POST_SERIALIZE"), max_bytes=0x350),
            FieldSpec("sleeping", luna_m("Entity", "IsAwake")),
            FieldSpec("can_sleep", luna_m("Entity", "SetCanSleep")),
            FieldSpec("in_limbo", luna_m("Entity", "SetInLimbo")),
            FieldSpec("in_spatial_hash", lin_rva("DST_OFF_ENT_SETPARENT_FN"), max_bytes=0x450),
            FieldSpec("has_local_dirty_nv", luna_m("Entity", "FlushLocalDirtyNetVars")),
            FieldSpec("net_comp", luna_m("Entity", "SetPristine")),
            FieldSpec("transform_comp", lin_rva("DST_OFF_ENT_DTOR"), max_bytes=0x450),
            FieldSpec("animstate_comp", lin_rva("DST_OFF_FOLLOWER_POSTUPDATE"), max_bytes=0x350),
            FieldSpec("pos_source_comp", lin_rva("DST_OFF_ENT_UPD_CACHED_POS")),
            FieldSpec("cached_pos_x", lin_rva("DST_OFF_ENT_UPD_CACHED_POS")),
            FieldSpec(
                "cached_pos_y",
                lin_rva("DST_OFF_ENT_UPD_CACHED_POS"),
                special="derived_delta",
                base_field="cached_pos_x",
                delta=0x04,
                disp_bias=-0x04,
            ),
            FieldSpec("cached_pos_z", lin_rva("DST_OFF_ENT_UPD_CACHED_POS")),
            FieldSpec("retired", luna_m("Entity", "IsValid")),
        ),
        "win64_msvc": (
            FieldSpec("guid", luna_m("Entity", "GetGUID")),
            FieldSpec("name_str", luna_m("Entity", "GetName"), allow_reg_add=True),
            FieldSpec("prefab_str", luna_m("Entity", "GetPrefabName"), allow_reg_add=True),
            FieldSpec("prefab_hash", win_prof("direct", "fn_ent_set_prefab")),
            FieldSpec("children_begin", win_prof("direct", "fn_ent_retire"), max_bytes=0x450),
            FieldSpec("children_end", win_prof("direct", "fn_ent_retire"), max_bytes=0x450),
            FieldSpec("parent", luna_m("Entity", "GetParent")),
            FieldSpec("platform_children_begin", win_prof("direct", "fn_tr_set_rot")),
            FieldSpec("platform_children_end", win_prof("direct", "fn_tr_set_rot")),
            FieldSpec("platform", luna_m("Entity", "GetPlatform")),
            FieldSpec("sim", win_prof("direct", "fn_ent_proxy_ctor")),
            FieldSpec("comps_begin", win_prof("proxies", "ent_set_parent_cpp"), max_bytes=0x450),
            FieldSpec("comps_end", win_prof("proxies", "ent_set_parent_cpp"), max_bytes=0x450),
            FieldSpec("scene_node", win_prof("proxies", "ent_set_parent_cpp"), max_bytes=0x450),
            FieldSpec("ui_node", win_prof("proxies", "ent_set_parent_cpp"), max_bytes=0x450),
            FieldSpec("visible", luna_m("Entity", "IsVisible")),
            FieldSpec("selected", luna_m("Entity", "SetSelected")),
            FieldSpec("tagset", win_prof("rm3", "ent_postser_fn"), max_bytes=0x350),
            FieldSpec("tags_dirty", win_prof("rm3", "ent_postser_fn"), max_bytes=0x350),
            FieldSpec("netvars_tree", win_prof("rm3", "ent_postser_fn"), max_bytes=0x350),
            FieldSpec("nv_ever_dirty", win_prof("rm3", "ent_postser_fn"), max_bytes=0x350),
            FieldSpec("nv_dirty_rearm", win_prof("rm3", "ent_postser_fn"), max_bytes=0x350),
            FieldSpec("sleeping", luna_m("Entity", "IsAwake")),
            FieldSpec("can_sleep", luna_m("Entity", "SetCanSleep")),
            FieldSpec("in_limbo", luna_m("Entity", "SetInLimbo")),
            FieldSpec("in_spatial_hash", win_prof("proxies", "ent_set_parent_cpp"), max_bytes=0x450),
            FieldSpec("has_local_dirty_nv", luna_m("Entity", "FlushLocalDirtyNetVars")),
            FieldSpec("net_comp", luna_m("Entity", "SetPristine")),
            FieldSpec("transform_comp", win_prof("direct", "fn_ent_retire"), max_bytes=0x450),
            FieldSpec("animstate_comp", win_prof("core", "fn_follower_pu"), max_bytes=0x350),
            FieldSpec("pos_source_comp", win_prof("spatial", "ent_upd_cached_pos")),
            FieldSpec("cached_pos_x", win_prof("spatial", "ent_upd_cached_pos")),
            FieldSpec("cached_pos_y", win_prof("spatial", "ent_upd_cached_pos")),
            FieldSpec("cached_pos_z", win_prof("spatial", "ent_upd_cached_pos")),
            FieldSpec("retired", luna_m("Entity", "IsValid")),
        ),
    },
    "cTransformComponent": {
        "linux_x64": (
            FieldSpec("owner_ent", lin_rva("DST_OFF_DB_TRANSFORM_SETROT_FN")),
            FieldSpec("follower_comp", lin_vslot("DST_OFF_VTBL_COMP_TRANSFORM", 0xB0)),
            FieldSpec("local_pos_x", lin_rva("DST_OFF_DB_TRANSFORM_UPDATE_FN"), max_bytes=0x680),
            FieldSpec("local_pos_y", lin_rva("DST_OFF_DB_TRANSFORM_UPDATE_FN"), max_bytes=0x680),
            FieldSpec("local_pos_z", lin_rva("DST_OFF_DB_TRANSFORM_UPDATE_FN"), max_bytes=0x680),
            FieldSpec("scale_x", lin_rva("DST_OFF_DB_TRANSFORM_SETSCALE_FN")),
            FieldSpec("scale_y", lin_rva("DST_OFF_DB_TRANSFORM_SETSCALE_FN")),
            FieldSpec("scale_z", lin_rva("DST_OFF_DB_TRANSFORM_SETSCALE_FN")),
            FieldSpec("rotation", luna_m("Transform", "GetRotation")),
            FieldSpec("local_mat", lin_rva("DST_OFF_DB_TRANSFORM_UPDATE_FN"), max_bytes=0x680),
            FieldSpec("local_inv_mat", lin_rva("DST_OFF_DB_TRANSFORM_UPDATE_FN"), max_bytes=0x680),
            FieldSpec("world_mat", lin_rva("DST_OFF_DB_TRANSFORM_UPDATE_FN"), max_bytes=0x680),
            FieldSpec("world_inv_mat", lin_rva("DST_OFF_DB_TRANSFORM_UPDATE_FN"), max_bytes=0x680),
            FieldSpec("facing", luna_m("Transform", "GetFacing")),
            FieldSpec("on_platform", luna_callee("Transform", "SetIsOnPlatform")),
            FieldSpec("prior_rep_flags", lin_vslot("DST_OFF_VTBL_COMP_TRANSFORM", 0xB0)),
            FieldSpec("dirty_rep_flags", lin_vslot("DST_OFF_VTBL_COMP_TRANSFORM", 0xB0)),
        ),
        "win64_msvc": (
            FieldSpec("owner_ent", win_prof("direct", "fn_tr_set_rot")),
            FieldSpec("follower_comp", win_vslot("rm3", "vtbl_comp_transform", 0xB0)),
            FieldSpec("local_pos_x", win_prof("direct", "fn_tr_update"), max_bytes=0x680),
            FieldSpec("local_pos_y", win_prof("direct", "fn_tr_update"), max_bytes=0x680),
            FieldSpec("local_pos_z", win_prof("direct", "fn_tr_update"), max_bytes=0x680),
            FieldSpec("scale_x", win_prof("direct", "fn_tr_set_scale")),
            FieldSpec("scale_y", win_prof("direct", "fn_tr_set_scale")),
            FieldSpec("scale_z", win_prof("direct", "fn_tr_set_scale")),
            FieldSpec("rotation", luna_m("Transform", "GetRotation")),
            FieldSpec("local_mat", win_prof("direct", "fn_tr_update"), max_bytes=0x680),
            FieldSpec("local_inv_mat", win_prof("direct", "fn_tr_update"), max_bytes=0x680),
            FieldSpec("world_mat", win_prof("direct", "fn_tr_update"), max_bytes=0x680),
            FieldSpec("world_inv_mat", win_prof("direct", "fn_tr_update"), max_bytes=0x680),
            FieldSpec("facing", luna_m("Transform", "GetFacing")),
            FieldSpec("on_platform", win_prof("direct", "fn_tr_set_on_plat")),
            FieldSpec("prior_rep_flags", win_vslot("rm3", "vtbl_comp_transform", 0xB0)),
            FieldSpec("dirty_rep_flags", win_vslot("rm3", "vtbl_comp_transform", 0xB0)),
        ),
    },
    "cNetworkComponent": {
        "linux_x64": (
            FieldSpec("owner_ent", lin_rva("DST_OFF_RM3_NETCOMP_POSTSER_FN")),
            FieldSpec("replica_subobj", lin_rva("DST_OFF_NETCOMP_CTOR")),
            FieldSpec("vis_mask", lin_rva("DST_OFF_NETCOMP_IS_VIS_INNER")),
            FieldSpec("bitstream", lin_rva("DST_OFF_RM3_NETCOMP_POSTSER_FN")),
            FieldSpec("last_ser_mode", lin_rva("DST_OFF_NETCOMP_SERIALIZE_IMPL"), max_bytes=0x450),
        ),
        "win64_msvc": (
            FieldSpec("owner_ent", win_prof("rm3", "netcomp_postser"), disp_bias=-0x20),
            FieldSpec("replica_subobj", luna_m("Network", "GetNetworkID")),
            FieldSpec("vis_mask", win_prof("rm3", "set_vismask"), disp_bias=-0x20),
            FieldSpec("bitstream", win_prof("rm3", "netcomp_postser"), disp_bias=-0x20),
            FieldSpec("last_ser_mode", win_prof("rm3", "netcomp_serialize"), max_bytes=0x450, disp_bias=-0x20),
        ),
    },
    "cNetVar": {
        "linux_x64": (
            FieldSpec("dirty_flags", lin_rva("DST_OFF_NETVAR_CTOR")),
            FieldSpec("event_str", lin_rva("DST_OFF_ENT_PUSH_DIRTY_EV")),
            FieldSpec("event_len", lin_rva("DST_OFF_ENT_PUSH_DIRTY_EV")),
            FieldSpec("owner_ent", lin_rva("DST_OFF_NETVAR_CTOR")),
            FieldSpec("val", lin_rva("DST_OFF_NV_SL_FLOAT")),
            FieldSpec("ushortarray_begin", lin_vslot("DST_OFF_NV_VTBL_USHORTARRAY", 0x48)),
            FieldSpec("ushortarray_end", lin_vslot("DST_OFF_NV_VTBL_USHORTARRAY", 0x48)),
            FieldSpec(
                "ushortarray_cap",
                lin_vslot("DST_OFF_NV_VTBL_USHORTARRAY", 0x48),
                special="derived_delta",
                base_field="ushortarray_begin",
                delta=0x10,
                disp_bias=-0x10,
            ),
        ),
        "win64_msvc": (
            FieldSpec("dirty_flags", win_prof("nv", "mark_dirty")),
            FieldSpec("event_str", luna_callee("Entity", "FlushLocalDirtyNetVars")),
            FieldSpec("event_len", luna_callee("Entity", "FlushLocalDirtyNetVars")),
            FieldSpec("owner_ent", win_prof("nv", "mark_dirty")),
            FieldSpec("val", luna_ctor("net_ushortarray")),
            FieldSpec("ushortarray_begin", luna_ctor("net_ushortarray")),
            FieldSpec("ushortarray_end", luna_ctor("net_ushortarray")),
            FieldSpec("ushortarray_cap", luna_ctor("net_ushortarray")),
        ),
    },
    "cSoundEmitterComponent": {
        "linux_x64": (
            FieldSpec("owner_ent", lin_rva("DST_OFF_SOUND_POSTUPDATE")),
            FieldSpec("events_begin", lin_rva("DST_OFF_SOUND_POSTUPDATE")),
            FieldSpec("events_end", lin_rva("DST_OFF_SOUND_POSTUPDATE")),
            FieldSpec("enabled", lin_rva("DST_OFF_SOUND_POSTUPDATE")),
            FieldSpec("muted", lin_rva("DST_OFF_DB_SOUND_SETMUTE_FN")),
            FieldSpec("prior_rep_flags", lin_vslot("DST_OFF_VTBL_COMP_SOUNDEMITTER", 0xB0)),
            FieldSpec("dirty_rep_flags", lin_vslot("DST_OFF_VTBL_COMP_SOUNDEMITTER", 0xB0)),
            FieldSpec("param_sounds", lin_rva("DST_OFF_DB_SOUND_SETVOL_FN")),
            FieldSpec("active_sounds", lin_rva("DST_OFF_DB_SOUND_SETVOL_FN")),
            FieldSpec("volume_mult", lin_rva("DST_OFF_DB_SND_OVERVOLMULT_FN")),
        ),
        "win64_msvc": (
            FieldSpec("owner_ent", win_prof("core", "fn_soundemitter_pu")),
            FieldSpec("events_begin", win_prof("core", "fn_soundemitter_pu")),
            FieldSpec("events_end", win_prof("core", "fn_soundemitter_pu")),
            FieldSpec("enabled", win_prof("core", "fn_soundemitter_pu")),
            FieldSpec("muted", win_prof("direct", "fn_snd_set_mute")),
            FieldSpec("prior_rep_flags", win_vslot("rm3", "vtbl_comp_soundemit", 0xB0)),
            FieldSpec("dirty_rep_flags", win_vslot("rm3", "vtbl_comp_soundemit", 0xB0)),
            FieldSpec("param_sounds", win_prof("direct", "fn_snd_set_vol")),
            FieldSpec("active_sounds", win_prof("direct", "fn_snd_set_vol")),
            FieldSpec("volume_mult", luna_callee("SoundEmitter", "OverrideVolumeMultiplier")),
        ),
    },
    "cLightComponent": {
        "linux_x64": (
            FieldSpec("owner_ent", lin_rva("DST_OFF_DB_LIGHT_ENABLE_FN")),
            FieldSpec("calc_radius", luna_m("Light", "GetCalculatedRadius")),
            FieldSpec("falloff", lin_rva("DST_OFF_DB_LIGHT_SETFALLOFF_FN")),
            FieldSpec("intensity", lin_rva("DST_OFF_DB_LIGHT_SETINTENS_FN")),
            FieldSpec("radius", lin_rva("DST_OFF_DB_LIGHT_SETRADIUS_FN")),
            FieldSpec("colour_rgb", lin_rva("DST_OFF_DB_LIGHT_SETCOLOUR_FN")),
            FieldSpec("enabled", lin_rva("DST_OFF_DB_LIGHT_ENABLE_FN")),
            FieldSpec("disable_on_remove", lin_rva("DST_OFF_DB_LIGHT_SETDISSR_FN")),
            FieldSpec("client_modulated", lin_rva("DST_OFF_DB_LIGHT_ENCLIMOD_FN")),
            FieldSpec("prior_rep_flags", lin_vslot("DST_OFF_VTBL_COMP_LIGHT", 0xB0)),
            FieldSpec("dirty_rep_flags", lin_vslot("DST_OFF_VTBL_COMP_LIGHT", 0xB0)),
        ),
        "win64_msvc": (
            FieldSpec("owner_ent", win_prof("direct", "fn_light_enable")),
            FieldSpec("calc_radius", luna_m("Light", "GetCalculatedRadius")),
            FieldSpec("falloff", win_prof("direct", "fn_light_set_falloff")),
            FieldSpec("intensity", win_prof("direct", "fn_light_set_intens")),
            FieldSpec("radius", win_prof("direct", "fn_light_set_rad")),
            FieldSpec("colour_rgb", win_prof("direct", "fn_light_set_colour")),
            FieldSpec("enabled", win_prof("direct", "fn_light_enable")),
            FieldSpec("disable_on_remove", luna_callee("Light", "SetDisableOnSceneRemoval")),
            FieldSpec("client_modulated", win_prof("direct", "fn_light_en_climod")),
            FieldSpec("prior_rep_flags", win_vslot("rm3", "vtbl_comp_light", 0xB0)),
            FieldSpec("dirty_rep_flags", win_vslot("rm3", "vtbl_comp_light", 0xB0)),
        ),
    },
    "cFollowerComponent": {
        "linux_x64": (
            FieldSpec("owner_ent", lin_rva("DST_OFF_FOLLOWER_POSTUPDATE"), max_bytes=0x350),
            FieldSpec("symbol_hash", lin_rva("DST_OFF_FOLLOWER_POSTUPDATE"), max_bytes=0x350),
            FieldSpec("offset_x", lin_rva("DST_OFF_DB_FOL_SETOFFSET_FN", follow_tail_jmp=True)),
            FieldSpec("offset_y", lin_rva("DST_OFF_DB_FOL_SETOFFSET_FN", follow_tail_jmp=True)),
            FieldSpec("offset_z", lin_rva("DST_OFF_DB_FOL_SETOFFSET_FN", follow_tail_jmp=True)),
            FieldSpec("target_guid", lin_rva("DST_OFF_DB_FOL_SETOFFSET_FN")),
            FieldSpec("target_ent", lin_rva("DST_OFF_FOLLOWER_POSTUPDATE"), max_bytes=0x350),
            FieldSpec("offset_dirty", lin_rva("DST_OFF_DB_FOL_SETOFFSET_FN", follow_tail_jmp=True)),
            FieldSpec("owner_transform", lin_rva("DST_OFF_FOLLOWER_POSTUPDATE"), max_bytes=0x350),
            FieldSpec("dirty_rep_flags", lin_rva("DST_OFF_DB_FOL_SETOFFSET_FN", follow_tail_jmp=True)),
            FieldSpec(
                "prior_rep_flags",
                lin_rva("DST_OFF_DB_FOL_SETOFFSET_FN", follow_tail_jmp=True),
                special="derived_delta",
                base_field="dirty_rep_flags",
                delta=-0x01,
                disp_bias=0x01,
            ),
        ),
        "win64_msvc": (
            FieldSpec("owner_ent", win_prof("core", "fn_follower_pu"), max_bytes=0x350),
            FieldSpec("symbol_hash", win_prof("core", "fn_follower_pu"), max_bytes=0x350),
            FieldSpec("offset_x", win_prof("direct", "fn_fol_set_offset")),
            FieldSpec("offset_y", win_prof("direct", "fn_fol_set_offset")),
            FieldSpec("offset_z", win_prof("direct", "fn_fol_set_offset")),
            FieldSpec("target_guid", win_prof("direct", "fn_fol_set_offset")),
            FieldSpec("target_ent", win_prof("core", "fn_follower_pu"), max_bytes=0x350),
            FieldSpec("offset_dirty", win_prof("direct", "fn_fol_set_offset")),
            FieldSpec("owner_transform", win_prof("core", "fn_follower_pu"), max_bytes=0x350),
            FieldSpec("dirty_rep_flags", win_prof("direct", "fn_fol_set_offset")),
            FieldSpec(
                "prior_rep_flags",
                win_prof("direct", "fn_fol_set_offset"),
                special="derived_delta",
                base_field="dirty_rep_flags",
                delta=-0x01,
                disp_bias=0x01,
            ),
        ),
    },
    "cMiniMapEntityComponent": {
        "linux_x64": (
            FieldSpec("priority", luna_callee("MiniMapEntity", "SetPriority")),
            FieldSpec("icon_hash", lin_rva("DST_OFF_DB_MINIMAP_SETICON_FN")),
            FieldSpec("enabled", lin_rva("DST_OFF_DB_MINIMAP_SETEN_FN")),
            FieldSpec("prior_rep_flags", lin_vslot("DST_OFF_VTBL_COMP_MINIMAP", 0xB0)),
            FieldSpec("dirty_rep_flags", lin_vslot("DST_OFF_VTBL_COMP_MINIMAP", 0xB0)),
            FieldSpec("can_use_cache", lin_rva("DST_OFF_DB_MM_SETCANUSECACHE_FN")),
            FieldSpec("is_proxy", lin_rva("DST_OFF_DB_MM_SETISPROXY_FN")),
        ),
        "win64_msvc": (
            FieldSpec("priority", win_prof("direct", "fn_mm_set_prio")),
            FieldSpec("icon_hash", win_prof("direct", "fn_mm_set_icon")),
            FieldSpec("enabled", win_prof("direct", "fn_mm_set_enabled")),
            FieldSpec("prior_rep_flags", win_vslot("rm3", "vtbl_comp_minimap", 0xB0)),
            FieldSpec("dirty_rep_flags", win_vslot("rm3", "vtbl_comp_minimap", 0xB0)),
            FieldSpec("can_use_cache", luna_callee("MiniMapEntity", "SetCanUseCache")),
            FieldSpec("is_proxy", luna_callee("MiniMapEntity", "SetIsProxy")),
        ),
    },
    "cUITransformComponent": {
        "linux_x64": (
            FieldSpec("owner_ent", luna_callee("UITransform", "ClearScissor")),
            FieldSpec("h_anchor", luna_callee("UITransform", "SetHAnchor")),
            FieldSpec("v_anchor", luna_callee("UITransform", "SetVAnchor")),
            FieldSpec("scale_mode", luna_callee("UITransform", "SetScaleMode")),
            FieldSpec("local_pos_x", luna_callee("UITransform", "SetPosition")),
            FieldSpec(
                "local_pos_y",
                luna_callee("UITransform", "SetPosition"),
                special="derived_delta",
                base_field="local_pos_x",
                delta=0x04,
                disp_bias=-0x04,
            ),
            FieldSpec("local_pos_z", luna_callee("UITransform", "SetPosition")),
            FieldSpec("scale_x", luna_m("UITransform", "GetScale")),
            FieldSpec("scale_y", luna_m("UITransform", "GetScale")),
            FieldSpec("scale_z", luna_m("UITransform", "GetScale")),
            FieldSpec("rotation", luna_m("UITransform", "GetRotation")),
            FieldSpec("facing", luna_callee("UITransform", "SetFacing")),
            FieldSpec("max_prop_upscale", luna_callee("UITransform", "SetMaxPropUpscale")),
            FieldSpec("scissor_ptr", luna_callee("UITransform", "SetScissor")),
            FieldSpec("dirty_flags", luna_callee("UITransform", "ClearScissor")),
        ),
        "win64_msvc": (
            FieldSpec("owner_ent", luna_callee("UITransform", "ClearScissor")),
            FieldSpec("h_anchor", luna_callee("UITransform", "SetHAnchor")),
            FieldSpec("v_anchor", luna_callee("UITransform", "SetVAnchor")),
            FieldSpec("scale_mode", luna_callee("UITransform", "SetScaleMode")),
            FieldSpec("local_pos_x", luna_callee("UITransform", "SetPosition")),
            FieldSpec("local_pos_y", luna_callee("UITransform", "SetPosition")),
            FieldSpec("local_pos_z", luna_callee("UITransform", "SetPosition")),
            FieldSpec("scale_x", luna_m("UITransform", "GetScale")),
            FieldSpec("scale_y", luna_m("UITransform", "GetScale")),
            FieldSpec("scale_z", luna_m("UITransform", "GetScale")),
            FieldSpec("rotation", luna_m("UITransform", "GetRotation")),
            FieldSpec("facing", luna_callee("UITransform", "SetFacing")),
            FieldSpec("max_prop_upscale", luna_callee("UITransform", "SetMaxPropUpscale")),
            FieldSpec("scissor_ptr", luna_callee("UITransform", "SetScissor")),
            FieldSpec("dirty_flags", luna_callee("UITransform", "ClearScissor")),
        ),
    },
    "SpatialHash": {
        "linux_x64": (
            FieldSpec("cells_begin", lin_rva("DST_OFF_SH_UPDATE_POS")),
            FieldSpec("cells_end", lin_rva("DST_OFF_SH_UPDATE_POS")),
            FieldSpec("ent_map", lin_rva("DST_OFF_SH_UPDATE_POS")),
            FieldSpec("cell_size", lin_rva("DST_OFF_SH_UPDATE_POS")),
        ),
        "win64_msvc": (
            FieldSpec("cells_begin", win_prof("spatial", "sh_upd_ent_pos")),
            FieldSpec("cells_end", win_prof("spatial", "sh_upd_ent_pos")),
            FieldSpec("ent_map", win_prof("spatial", "sh_upd_ent_pos")),
            FieldSpec("cell_size", win_prof("spatial", "sh_upd_ent_pos")),
        ),
    },
    "cSimulation": {
        "linux_x64": (
            FieldSpec("time_scale", luna_m("Sim", "GetTimeScale")),
            FieldSpec("paused", lin_rva("DST_OFF_SIM_FIXED_UPDATE")),
            FieldSpec("entity_mgr", luna_m("Sim", "GetNumberOfEntities")),
            FieldSpec("sim_step", luna_m("Sim", "GetStep")),
            FieldSpec("sim_tick", luna_m("Sim", "GetTick")),
            FieldSpec("static_tick", luna_m("Sim", "GetStaticTick")),
            FieldSpec("lua_state", lin_rva("DST_OFF_SIM_UPDATE")),
            FieldSpec("game_ptr", lin_rva("DST_OFF_SIM_UPDATE")),
            FieldSpec("fixed_sim_acc", lin_rva("DST_OFF_SIM_FIXED_UPDATE")),
        ),
        "win64_msvc": (
            FieldSpec("time_scale", luna_m("Sim", "GetTimeScale")),
            FieldSpec("paused", win_cli("sim_frame_step", enclosing_fn=True), roles=("windows_client",), max_bytes=0x600),
            FieldSpec("entity_mgr", luna_m("Sim", "GetNumberOfEntities")),
            FieldSpec("sim_step", luna_m("Sim", "GetStep")),
            FieldSpec("sim_tick", luna_m("Sim", "GetTick")),
            FieldSpec("static_tick", luna_m("Sim", "GetStaticTick")),
            FieldSpec("lua_state", win_prof("core", "sim_update_gc")),
            FieldSpec("game_ptr", win_prof("core", "em_update")),
            FieldSpec("fixed_sim_acc", win_cli("sim_frame_step", enclosing_fn=True), roles=("windows_client",), max_bytes=0x600),
        ),
    },
    "btRigidBody": {
        "linux_x64": (
            FieldSpec("world_transform", lin_rva("DST_OFF_BT_PROCEED_TO_TR", follow_tail_jmp=True)),
            FieldSpec("interp_world_transform", lin_rva("DST_OFF_BT_PRED_UNCON_FN")),
            FieldSpec("interp_lin_vel", lin_rva("DST_OFF_BT_SYNC_SINGLE_MOTION")),
            FieldSpec("interp_ang_vel", lin_rva("DST_OFF_BT_SYNC_SINGLE_MOTION")),
            FieldSpec("broadphase_handle", lin_rva("DST_OFF_PHYS_ADD_TO_WORLD")),
            FieldSpec("collision_shape", lin_rva("DST_OFF_BT_INTEG_TRANSFORMS"), max_bytes=0x450),
            FieldSpec("collision_flags", lin_rva("DST_OFF_BT_PRED_UNCON_FN")),
            FieldSpec("island_tag", lin_rva("DST_OFF_BT_BUILD_ISLANDS"), max_bytes=0x450),
            FieldSpec("activation_state", lin_rva("DST_OFF_BT_UPDATE_ACT_STATE"), max_bytes=0x350),
            FieldSpec("deactivation_time", lin_rva("DST_OFF_BT_UPDATE_ACT_STATE"), max_bytes=0x350),
            FieldSpec("friction", lin_rva("DST_OFF_DB_PHYSICS_SETFRIC_FN")),
            FieldSpec("restitution", lin_rva("DST_OFF_DB_PHYSICS_SETREST_FN")),
            FieldSpec("internal_type", lin_rva("DST_OFF_BT_SYNC_MOTION")),
            FieldSpec("hit_fraction", lin_rva("DST_OFF_BT_INTEG_TRANSFORMS"), max_bytes=0x450),
            FieldSpec("ccd_motion_threshold", lin_rva("DST_OFF_BT_INTEG_TRANSFORMS"), max_bytes=0x450),
            FieldSpec("linear_velocity", lin_rva("DST_OFF_BT_APPLY_DAMPING")),
            FieldSpec("angular_velocity", lin_rva("DST_OFF_BT_APPLY_DAMPING")),
            FieldSpec("linear_damping", lin_rva("DST_OFF_BT_APPLY_DAMPING")),
            FieldSpec("angular_damping", lin_rva("DST_OFF_BT_APPLY_DAMPING")),
            FieldSpec("additional_damping", lin_rva("DST_OFF_BT_APPLY_DAMPING")),
            FieldSpec("lin_sleep_thresh", lin_rva("DST_OFF_BT_UPDATE_ACT_STATE"), max_bytes=0x350),
            FieldSpec("ang_sleep_thresh", lin_rva("DST_OFF_BT_UPDATE_ACT_STATE"), max_bytes=0x350),
            FieldSpec("motion_state", lin_rva("DST_OFF_BT_SYNC_MOTION")),
        ),
        "win64_msvc": (
            FieldSpec("world_transform", win_prof("bullet", "proceed_to_tr", follow_tail_jmp=True)),
            FieldSpec("interp_world_transform", win_prof("bullet", "pred_uncon")),
            FieldSpec("interp_lin_vel", win_prof("bullet", "sync_single_motion"), allow_reg_add=True),
            FieldSpec("interp_ang_vel", win_prof("bullet", "sync_single_motion")),
            FieldSpec("broadphase_handle", win_prof("bullet", "phys_add_to_world")),
            FieldSpec("collision_shape", win_prof("bullet", "integ_transforms"), max_bytes=0x450),
            FieldSpec("collision_flags", win_prof("bullet", "pred_uncon")),
            FieldSpec("island_tag", win_uf_caller(), max_bytes=0x160),
            FieldSpec("activation_state", win_prof("bullet", "update_act_state"), max_bytes=0x350),
            FieldSpec("deactivation_time", win_prof("bullet", "update_act_state"), max_bytes=0x350),
            FieldSpec("friction", win_prof("direct", "fn_phys_set_frict")),
            FieldSpec("restitution", win_prof("direct", "fn_phys_set_restit")),
            FieldSpec("internal_type", win_prof("bullet", "sync_motion_states")),
            FieldSpec("hit_fraction", win_prof("bullet", "integ_transforms"), max_bytes=0x450),
            FieldSpec("ccd_motion_threshold", win_prof("bullet", "integ_transforms"), max_bytes=0x450),
            FieldSpec("linear_velocity", win_prof("bullet", "apply_damping")),
            FieldSpec("angular_velocity", win_prof("bullet", "apply_damping")),
            FieldSpec("linear_damping", win_prof("bullet", "apply_damping")),
            FieldSpec("angular_damping", win_prof("bullet", "apply_damping")),
            FieldSpec("additional_damping", win_prof("bullet", "apply_damping")),
            FieldSpec("lin_sleep_thresh", win_prof("bullet", "update_act_state"), max_bytes=0x350),
            FieldSpec("ang_sleep_thresh", win_prof("bullet", "update_act_state"), max_bytes=0x350),
            FieldSpec("motion_state", win_prof("bullet", "sync_single_motion")),
        ),
    },
    "btDiscreteDynamicsWorld": {
        "linux_x64": (
            FieldSpec("col_objs_count", lin_rva("DST_OFF_BT_SYNC_MOTION")),
            FieldSpec("col_objs_data", lin_rva("DST_OFF_BT_SYNC_MOTION")),
            FieldSpec("dispatch_info_ccd", lin_rva("DST_OFF_BT_INTEG_TRANSFORMS"), max_bytes=0x450),
            FieldSpec("broadphase", lin_rva("DST_OFF_BT_INTEG_TRANSFORMS"), max_bytes=0x450),
            FieldSpec("non_static_bodies_count", lin_rva("DST_OFF_BT_PRED_UNCON_FN")),
            FieldSpec("non_static_bodies_data", lin_rva("DST_OFF_BT_PRED_UNCON_FN")),
            FieldSpec("local_time", lin_rva("DST_OFF_BT_SYNC_SINGLE_MOTION")),
            FieldSpec("sync_all_motion_states", lin_rva("DST_OFF_BT_SYNC_MOTION")),
            FieldSpec("latency_motion_state", lin_rva("DST_OFF_BT_SYNC_SINGLE_MOTION")),
        ),
        "win64_msvc": (
            FieldSpec("col_objs_count", win_prof("bullet", "sync_motion_states")),
            FieldSpec("col_objs_data", win_prof("bullet", "sync_motion_states")),
            FieldSpec("dispatch_info_ccd", win_prof("bullet", "integ_transforms"), max_bytes=0x450),
            FieldSpec("broadphase", win_prof("bullet", "integ_transforms"), max_bytes=0x450),
            FieldSpec("non_static_bodies_count", win_prof("bullet", "pred_uncon")),
            FieldSpec("non_static_bodies_data", win_prof("bullet", "pred_uncon")),
            FieldSpec("local_time", win_prof("bullet", "sync_single_motion")),
            FieldSpec("sync_all_motion_states", win_prof("bullet", "sync_motion_states")),
            FieldSpec("latency_motion_state", win_prof("bullet", "sync_single_motion")),
        ),
    },
    "btBroadphaseProxy": {
        "linux_x64": (
            FieldSpec("client_object", lin_rva("DST_OFF_BT_DEFAULT_NEAR_CB")),
            FieldSpec("collision_filter_group", lin_rva("DST_OFF_BT_ADD_PAIR")),
            FieldSpec("collision_filter_mask", lin_rva("DST_OFF_BT_ADD_PAIR")),
        ),
        "win64_msvc": (
            FieldSpec("client_object", win_prof("bullet", "cache_clean_proxy")),
            FieldSpec("collision_filter_group", win_prof("bullet", "cache_add")),
            FieldSpec("collision_filter_mask", win_prof("bullet", "cache_add")),
        ),
    },
    "cWin64Client": {
        "win64_msvc": (
            FieldSpec("netmgr_is_client", luna_m("NetworkProxy", "GetIsClient"), roles=("windows_client",)),
            FieldSpec("netmgr_is_server", luna_m("NetworkProxy", "GetIsServer"), roles=("windows_client",)),
            FieldSpec("netmgr_done_loading_map", luna_callee("NetworkProxy", "DoneLoadingMap"), roles=("windows_client",)),
            FieldSpec("netmgr_is_hosting", luna_m("NetworkProxy", "GetIsHosting"), roles=("windows_client",)),
            FieldSpec("rm3_rakpeer", win_cli("rm3_on_frame_packet"), roles=("windows_client",)),
            FieldSpec("rm3_cur_dealloc_rep", win_cli("rm3_bcast_destr"), roles=("windows_client",)),
            FieldSpec("rm3_worlds", win_cli("rm3_bcast_destr"), roles=("windows_client",)),
            FieldSpec("rm3_vis_maps_base", win_prof("rm3", "set_vismask"), roles=("windows_client",)),
            FieldSpec(
                "game_static_scheduler",
                win_cli("sim_frame_step", enclosing_fn=True),
                roles=("windows_client",),
                max_bytes=0x600,
            ),
            FieldSpec("game_frame_interval", win_cli("game_frame_interval_store"), roles=("windows_client",), max_bytes=0x40),
            FieldSpec("game_netbook_mode", win_cli("game_set_netbook_mode"), roles=("windows_client",)),
            FieldSpec("renderer_matrix_depth", win_cli("get_matrix"), roles=("windows_client",)),
            FieldSpec("renderer_matrix_views", win_cli("get_matrix"), roles=("windows_client",)),
            FieldSpec("renderer_render_pass", win_cli("mesh_world_stage"), roles=("windows_client",), max_bytes=0x40),
            FieldSpec("shader_vs_stage", win_cli("shader_apply_uniforms"), roles=("windows_client",)),
            FieldSpec("shader_ps_stage", win_cli("shader_apply_uniforms"), roles=("windows_client",)),
            FieldSpec("shader_gl_program", win_cli("shader_apply_uniforms"), roles=("windows_client",)),
            FieldSpec("shader_uniform_defs", win_cli("shader_apply_uniforms"), roles=("windows_client",)),
            FieldSpec("uniform_table_ptr", win_cli("mesh_push"), roles=("windows_client",)),
            FieldSpec("uniform_buckets", win_cli("shader_apply_list"), roles=("windows_client",)),
            FieldSpec("uniform_num_buckets", win_cli("shader_apply_list"), roles=("windows_client",)),
            FieldSpec("uniform_stacks_begin", win_cli("mesh_push"), roles=("windows_client",)),
        ),
    },
}


# ---------------------------------------------------------------------------
# Binary Context & Anchor Resolver
# ---------------------------------------------------------------------------
class RoleAnchorContext:
    """Memoized per-role binary + disassembly context for fast anchor resolution."""

    def __init__(
        self,
        role: str,
        raw_img: Union[ELF64Image, PE64Image],
        bin_img: BinaryImage,
        bindings: Dict,
    ):
        self.role = role
        self.raw = raw_img
        self.bin = bin_img
        self.bindings = bindings
        self.lr = eval_linux_rva_dict(bindings["linux_engine_rvas"]) if role == "linux_server" else {}
        self.lua_rvas: Set[int] = (
            {hex_int(v) for v in bindings["linux_lua_symbols"].values()}
            if role == "linux_server"
            else {hex_int(v) for v in bindings["win64_lua_symbols"][role].values()}
        )
        self._extra_luna_cache: Dict[str, Tuple[int, int, List[Dict]]] = {}
        self._fn_end_map: Dict[int, int] = {
            fn: max(e for _, e in spans)
            for fn, spans in bin_img.fn_chunks.items()
            if spans
        }
        self._uf_caller_site: Optional[int] = None

    def _follow_tail_jmp(self, fn_rva: int, max_insns: int = 10) -> int:
        insns = self.slice_insns(fn_rva, 0x60)
        for ins in insns[:max_insns]:
            if ins.mn == "jmp":
                op_main = ins.op.partition("#")[0].strip()
                mt = RE_HEX_TARGET.match(op_main)
                if mt:
                    return int(mt.group(1), 16) - self.bin.img_base
        return fn_rva

    def slice_rvas(self, fn_rva: int, max_bytes: int = 0x280) -> List[int]:
        arr = self.bin.all_insns_sorted_rva
        fde_end = self._fn_end_map.get(fn_rva, 0)
        end_rva = min(fde_end, fn_rva + max_bytes) if fde_end > fn_rva else (fn_rva + max_bytes)
        p0 = bisect.bisect_left(arr, fn_rva)
        p1 = bisect.bisect_left(arr, end_rva)
        rvas = arr[p0:p1]
        if fde_end <= fn_rva:
            # Stop at adjacent function boundary if FDE bounds are absent (e.g. mid-function site)
            trimmed: List[int] = []
            for r in rvas:
                ins = self.bin.insn_by_rva[r]
                if r > fn_rva and (ins.mn == "endbr64" or ins.mn.startswith("int3")):
                    break
                trimmed.append(r)
            return trimmed
        return rvas

    def slice_insns(self, fn_rva: int, max_bytes: int = 0x280):
        return [self.bin.insn_by_rva[r] for r in self.slice_rvas(fn_rva, max_bytes)]

    def fn_disps(self, fn_rva: int, max_bytes: int = 0x280, *, allow_reg_add: bool = False) -> Set[int]:
        disps: Set[int] = set()
        for ins in self.slice_insns(fn_rva, max_bytes):
            disps.update(insn_signed_struct_disps(ins.op, allow_reg_add=allow_reg_add, ins_mn=ins.mn))
        return disps

    def _luna_table_info(self, cls_name: str) -> Tuple[int, List[Dict]]:
        rt = self.bindings["luna_tables"][self.role]
        if cls_name in rt:
            reg_rva = hex_int(rt[cls_name]["reg_table_rva"])
            ents, _ = self.raw.parse_luna_reg_table(reg_rva)
            return reg_rva, ents or []
        if cls_name not in self._extra_luna_cache:
            self._extra_luna_cache[cls_name] = self.raw.discover_luna_tables([cls_name])[cls_name]
        reg_rva, _, ents = self._extra_luna_cache[cls_name]
        return reg_rva, ents

    def _luna_mfunc(self, cls_name: str, method: str) -> int:
        _, ents = self._luna_table_info(cls_name)
        return next(e["mfunc_rva"] for e in ents if e["name"] == method)

    def _luna_callee(self, cls_name: str, method: str, call_idx: int) -> int:
        m_rva = self._luna_mfunc(cls_name, method)
        fde_end = self._fn_end_map.get(m_rva, m_rva + 0x260)
        targets: List[int] = []
        for ins in self.slice_insns(m_rva, 0x280):
            if ins.mn in ("call", "jmp"):
                op_main = ins.op.partition("#")[0].strip()
                mt = RE_HEX_TARGET.match(op_main)
                if mt:
                    tgt = int(mt.group(1), 16) - self.bin.img_base
                    if (
                        self.raw.sec_of_rva(tgt) == ".text"
                        and tgt not in self.lua_rvas
                        and not (m_rva <= tgt < fde_end)
                    ):
                        targets.append(tgt)
        if not targets:
            return m_rva
        return targets[call_idx]

    def _luna_ctor(self, cls_name: str) -> int:
        reg_rva, _ = self._luna_table_info(cls_name)
        t_va, t_vsz, t_raw, _ = self.raw.sec_map[".text"]
        tb = self.raw.data[t_raw : t_raw + t_vsz]
        for m in re.finditer(rb"[\x48\x4c]\x8d[\x05\x0d\x15\x1d\x25\x2d\x35\x3d](....)", tb, re.S):
            pos = m.start()
            tgt = t_va + pos + 7 + struct.unpack_from("<i", tb, pos + 3)[0]
            if tgt == reg_rva:
                # Scan backwards in Luna<T>::Register(L) for `lea rdx/rsi, [rip+...]` loading constructor
                w0 = max(0, pos - 0x110)
                cands: List[int] = []
                for p in range(w0, pos):
                    if tb[p] == 0x48 and tb[p + 1] == 0x8D and tb[p + 2] in (0x15, 0x35):
                        ct = t_va + p + 7 + struct.unpack_from("<i", tb, p + 3)[0]
                        if self.raw.sec_of_rva(ct) == ".text":
                            cands.append(ct)
                if cands:
                    return cands[-1]
        raise ValueError(f"{self.role} Luna<{cls_name}> constructor not found via reg_table 0x{reg_rva:x}")

    def _win_uf_caller(self) -> int:
        if self._uf_caller_site is not None:
            return self._uf_caller_site
        wp = self.bindings["win64_engine_profiles"][self.role]
        uf_rva = hex_int(wp["bullet"]["uf_sort_islands"])
        t_va, t_vsz, t_raw, _ = self.raw.sec_map[".text"]
        tb = self.raw.data[t_raw : t_raw + t_vsz]
        for m in re.finditer(rb"\xe8(....)", tb, re.S):
            pos = m.start()
            if t_va + pos + 5 + struct.unpack_from("<i", tb, pos + 1)[0] == uf_rva:
                self._uf_caller_site = t_va + pos + 5
                return self._uf_caller_site
        raise ValueError(f"{self.role}: call to uf_sort_islands (0x{uf_rva:x}) not found")

    def resolve_anchor(self, ref: AnchorRef) -> int:
        k = ref.kind
        a = ref.args
        if k == "lin_rva":
            rva = self.lr[str(a[0])]
        elif k == "lin_vslot":
            vt = self.lr[str(a[0])]
            rva = self.raw.read_ptr_rva(vt + int(a[1])) or 0
        elif k == "win_prof":
            wp = self.bindings["win64_engine_profiles"][self.role]
            rva = hex_int(wp[str(a[0])][str(a[1])])
        elif k == "win_vslot":
            wp = self.bindings["win64_engine_profiles"][self.role]
            vt = hex_int(wp[str(a[0])][str(a[1])])
            rva = self.raw.read_ptr_rva(vt + int(a[2])) or 0
        elif k == "win_cli":
            crvas = self.bindings["win64_client_exclusive"]["rvas"]
            wp_cli = self.bindings["win64_engine_profiles"]["windows_client"]
            key = str(a[0])
            if key in crvas:
                base = hex_int(crvas[key])
            elif key in wp_cli["direct"]:
                base = hex_int(wp_cli["direct"][key])
            else:
                base = hex_int(wp_cli["rm3"][key])
            rva = base + int(a[1])
        elif k == "luna_m":
            rva = self._luna_mfunc(str(a[0]), str(a[1]))
        elif k == "luna_callee":
            rva = self._luna_callee(str(a[0]), str(a[1]), int(a[2]))
        elif k == "luna_ctor":
            rva = self._luna_ctor(str(a[0]))
        elif k == "win_uf_caller":
            rva = self._win_uf_caller()
        elif k == "fn_callee":
            base_ref = a[0]
            assert isinstance(base_ref, AnchorRef)
            parent_rva = self.resolve_anchor(base_ref)
            fde_end = self._fn_end_map.get(parent_rva, parent_rva + 0x450)
            targets: List[int] = []
            for ins in self.slice_insns(parent_rva, 0x900):
                if ins.mn in ("call", "jmp"):
                    op_main = ins.op.partition("#")[0].strip()
                    mt = RE_HEX_TARGET.match(op_main)
                    if mt:
                        tgt = int(mt.group(1), 16) - self.bin.img_base
                        if (
                            self.raw.sec_of_rva(tgt) == ".text"
                            and tgt not in self.lua_rvas
                            and not (parent_rva <= tgt < fde_end)
                        ):
                            targets.append(tgt)
            rva = targets[int(a[1])] if targets else parent_rva
        elif k == "pic_jtbl_case":
            base_ref = a[0]
            case_idx = int(a[1])
            assert isinstance(base_ref, AnchorRef)
            parent_rva = self.resolve_anchor(base_ref)
            fde_end = self._fn_end_map.get(parent_rva, parent_rva + 0x450)
            p_off = self.raw.rva_to_off(parent_rva)
            assert p_off is not None
            fn_bytes = self.raw.data[p_off : p_off + max(0x40, fde_end - parent_rva)]
            rva = 0
            for m in re.finditer(rb"[\x48\x4c]\x8d[\x05\x0d\x15\x1d\x25\x2d\x35\x3d](....)", fn_bytes, re.S):
                pos = m.start()
                jtbl_rva = parent_rva + pos + 7 + struct.unpack_from("<i", fn_bytes, pos + 3)[0]
                if self.raw.sec_of_rva(jtbl_rva) in (".rodata", ".rdata") and b"\xff\xe0" in fn_bytes[pos + 7 : pos + 32]:
                    j_off = self.raw.rva_to_off(jtbl_rva + case_idx * 4)
                    if j_off is not None:
                        rel = struct.unpack_from("<i", self.raw.data, j_off)[0]
                        cand = (jtbl_rva + rel) & 0xFFFFFFFF
                        if parent_rva <= cand < fde_end:
                            rva = cand
                            break
            if not rva:
                raise ValueError(f"{self.role}: PIC jump-table case {case_idx} not found in 0x{parent_rva:x}")
        else:
            raise ValueError(f"Unknown AnchorRef kind: {k!r}")

        if ref.enclosing_fn and rva:
            idx = bisect.bisect_right(self.bin.chunk_starts, rva) - 1
            if idx >= 0:
                cs, ce, root_fn = self.bin.chunks[idx]
                if cs <= rva < ce:
                    rva = root_fn
        if ref.follow_tail_jmp and rva:
            rva = self._follow_tail_jmp(rva)
        return rva


# ---------------------------------------------------------------------------
# Alignment-Based Cross-Build Field Extractor
# ---------------------------------------------------------------------------
def _layout_align_token(
    solver: RoleSolver,
    bimg: BinaryImage,
    rva: int,
    is_old: bool,
    fn_start: int,
    fn_end: int,
) -> str:
    ins = bimg.insn_by_rva[rva]
    mn = ins.mn
    tgt_info = solver._insn_target(bimg, rva)
    if tgt_info is not None:
        kind, tgt = tgt_info
        if fn_start <= tgt < fn_end:
            return f"{mn} LOCAL_{kind}"
        if is_old:
            mapped = solver.mapping.get(tgt)
            if mapped is not None:
                return f"{mn} {kind}:0x{mapped:x}"
        elif solver.is_mapped_new_rva(tgt):
            return f"{mn} {kind}:0x{tgt:x}"
        return f"{mn} {kind}_EXT"
    op_main = ins.op.partition("#")[0].strip()
    op_norm = RE_SIGNED_STRUCT_MEM.sub("[PTR+DISP]", op_main)
    op_norm = re.sub(r"\[rsp(?:[+-]0x[0-9a-fA-F]+)?\]", "[RSP]", op_norm)
    op_norm = re.sub(r"\[rip[+-]0x[0-9a-fA-F]+\]", "[RIP]", op_norm)
    op_norm = RE_GP64.sub("R64", op_norm)
    op_norm = RE_GP32.sub("R32", op_norm)
    op_norm = RE_GP8_16.sub("R8", op_norm)
    op_norm = re.sub(r"\b0x[0-9a-fA-F]{3,}\b", "IMM", op_norm)
    return f"{mn} {op_norm}"


def extract_aligned_displacement(
    solver: RoleSolver,
    old_ctx: RoleAnchorContext,
    new_ctx: RoleAnchorContext,
    old_fn: int,
    new_fn: int,
    old_disp: int,
    max_bytes: int = 0x680,
    allow_reg_add: bool = False,
) -> Tuple[Optional[int], str]:
    rvas_a = old_ctx.slice_rvas(old_fn, max_bytes=max_bytes)
    rvas_b = new_ctx.slice_rvas(new_fn, max_bytes=max_bytes)
    if not rvas_a or not rvas_b:
        return None, "empty_disasm"
    end_a = rvas_a[-1] + 16
    end_b = rvas_b[-1] + 16

    def collect_votes(imap: Dict[int, int]) -> Counter:
        v: Counter = Counter()
        for ra in rvas_a:
            ia = solver.bin_old.insn_by_rva[ra]
            da = insn_signed_struct_disps(ia.op, allow_reg_add=allow_reg_add, ins_mn=ia.mn)
            if old_disp not in da:
                continue
            rb = imap.get(ra)
            if rb is None or rb not in solver.bin_new.insn_by_rva:
                continue
            ib = solver.bin_new.insn_by_rva[rb]
            db = insn_signed_struct_disps(ib.op, allow_reg_add=allow_reg_add, ins_mn=ib.mn)
            if len(db) == 1:
                v[db[0]] += 1
            elif len(da) == len(db):
                for xa, xb in zip(da, db):
                    if xa == old_disp:
                        v[xb] += 1
        return v

    votes = collect_votes(solver.align_function_insns(old_fn, new_fn))
    top_cnt = votes.most_common(1)[0][1] if votes else 0
    if (
        not votes
        or (len(votes) > 1 and top_cnt * 4 < sum(votes.values()) * 3)
        or (top_cnt == 1 and len(rvas_a) > 40)
    ):
        toks_a = [_layout_align_token(solver, solver.bin_old, r, True, old_fn, end_a) for r in rvas_a]
        toks_b = [_layout_align_token(solver, solver.bin_new, r, False, new_fn, end_b) for r in rvas_b]
        sm = difflib.SequenceMatcher(None, toks_a, toks_b, autojunk=False)
        min_blk = 2 if len(rvas_a) > 40 else 1
        reg_imap = {
            rvas_a[ia + t]: rvas_b[ib + t]
            for ia, ib, n in sm.get_matching_blocks()
            if n >= min_blk
            for t in range(n)
        }
        has_unmatched_disp = any(
            ra not in reg_imap
            and old_disp
            in insn_signed_struct_disps(
                solver.bin_old.insn_by_rva[ra].op,
                allow_reg_add=allow_reg_add,
                ins_mn=solver.bin_old.insn_by_rva[ra].mn,
            )
            for ra in rvas_a
        )
        if has_unmatched_disp:
            used_b = set(reg_imap.values())
            rem_a = [i for i, ra in enumerate(rvas_a) if ra not in reg_imap]
            rem_b = [j for j, rb in enumerate(rvas_b) if rb not in used_b]
            if rem_a and rem_b:
                sm2 = difflib.SequenceMatcher(
                    None,
                    [toks_a[i] for i in rem_a],
                    [toks_b[j] for j in rem_b],
                    autojunk=False,
                )
                for ma, mb, n in sm2.get_matching_blocks():
                    run_start = 0
                    for t in range(1, n + 1):
                        if (
                            t == n
                            or rem_a[ma + t] != rem_a[ma + t - 1] + 1
                            or rem_b[mb + t] != rem_b[mb + t - 1] + 1
                        ):
                            if t - run_start >= 2:
                                for k in range(run_start, t):
                                    reg_imap[rvas_a[rem_a[ma + k]]] = rvas_b[rem_b[mb + k]]
                            run_start = t
        votes2 = collect_votes(reg_imap)
        if votes2:
            votes = votes2

    if votes:
        best, cnt = votes.most_common(1)[0]
        tot = sum(votes.values())
        if cnt == tot or (cnt >= 2 and cnt * 4 >= tot * 3):
            return best, f"aligned({cnt}/{tot})"
        return best, f"AMBIGUOUS({dict(votes)})"

    all_db: Set[int] = set()
    for rb in rvas_b[:16]:
        ins = solver.bin_new.insn_by_rva[rb]
        for d in insn_signed_struct_disps(ins.op, ins_mn=ins.mn, allow_reg_add=allow_reg_add):
            if d != 0 or old_disp == 0:
                all_db.add(d)
        if ins.mn in ("ret", "retq"):
            break
    if len(all_db) == 1:
        return next(iter(all_db)), "singleton_getter"

    return None, "NOT_FOUND"


# ---------------------------------------------------------------------------
# Public Verifier & Cross-Build Extractor
# ---------------------------------------------------------------------------
def verify_all_struct_layouts(
    bundle: BuildBundle,
    role_paths: Dict[str, pathlib.Path],
    lin_img: ELF64Image,
    srv_img: PE64Image,
    cli_img: PE64Image,
    waker_loader_fn: Callable[[pathlib.Path, int, int], Set[int]],
) -> Tuple[int, List[str]]:
    """
    Verify every C++ struct field offset in `bundle.meta["layouts"]` against actual
    disassembled instruction displacements across `linux_server`, `windows_server`,
    and `windows_client`. Fails closed on any missing or mismatched displacement!
    """
    errors: List[str] = []
    checks = 0

    ctxs: Dict[str, RoleAnchorContext] = {
        "linux_server": RoleAnchorContext(
            "linux_server",
            lin_img,
            BinaryImage("linux_server", role_paths["linux_server"], is_pe=False, abi="sysv"),
            bundle.bindings,
        ),
        "windows_server": RoleAnchorContext(
            "windows_server",
            srv_img,
            BinaryImage("windows_server", role_paths["windows_server"], is_pe=True, abi="win64"),
            bundle.bindings,
        ),
        "windows_client": RoleAnchorContext(
            "windows_client",
            cli_img,
            BinaryImage("windows_client", role_paths["windows_client"], is_pe=True, abi="win64"),
            bundle.bindings,
        ),
    }
    has_related = bool(bundle.meta["contracts"]["phys_setshape_checks_related_list"])
    layouts = bundle.meta.get("layouts", {})

    for cls_name, abi_specs in CLASS_FIELD_SPECS.items():
        if cls_name not in layouts:
            errors.append(f"build.json missing required layout class {cls_name!r}")
            continue
        cls_layouts = layouts[cls_name]
        for abi_name, specs in abi_specs.items():
            if abi_name not in cls_layouts:
                errors.append(f"build.json missing required ABI {cls_name}.{abi_name}")
                continue
            field_map = cls_layouts[abi_name]
            default_roles = ("linux_server",) if abi_name == "linux_x64" else ("windows_server", "windows_client")

            for sp in specs:
                if sp.field not in field_map:
                    errors.append(f"build.json missing required field {cls_name}.{abi_name}.{sp.field}")
                    continue
                exp_off = hex_int(field_map[sp.field])

                if sp.special in ("related_begin", "related_end") and not has_related:
                    checks += 1
                    if exp_off != 0:
                        errors.append(
                            f"{cls_name}.{abi_name}.{sp.field}: expected 0x00 when related-list contract is false, got 0x{exp_off:x}"
                        )
                    continue

                if sp.special == "derived_delta":
                    checks += 1
                    base_off = hex_int(field_map[sp.base_field])
                    if exp_off != base_off + sp.delta:
                        errors.append(
                            f"{cls_name}.{abi_name}.{sp.field}=0x{exp_off:x} != {sp.base_field}(0x{base_off:x})+0x{sp.delta:x}"
                        )

                target_roles = sp.roles if sp.roles is not None else default_roles
                for role in target_roles:
                    ctx = ctxs[role]
                    if sp.special == "waker":
                        assert sp.anchor is not None
                        setter_rva = ctx.resolve_anchor(sp.anchor)
                        base_va = 0 if role == "linux_server" else ctx.raw.img_base  # type: ignore[union-attr]
                        checks += 1
                        got_set = waker_loader_fn(role_paths[role], setter_rva, base_va)
                        if got_set != {exp_off}:
                            errors.append(
                                f"{role} {cls_name}.waker expected 0x{exp_off:x}, "
                                f"observed {[hex(x) for x in sorted(got_set)]} via SetMotorVel 0x{setter_rva:x}"
                            )
                        continue

                    if sp.special in ("client_raw_u8", "client_raw_u32"):
                        assert sp.anchor is not None
                        site_rva = ctx.resolve_anchor(sp.anchor)
                        nbytes = 1 if sp.special == "client_raw_u8" else 4
                        raw_b = ctx.raw.read_rva(site_rva, nbytes)
                        got_val = (
                            raw_b[0]
                            if (raw_b and nbytes == 1)
                            else (struct.unpack("<I", raw_b)[0] if (raw_b and len(raw_b) == 4) else None)
                        )
                        checks += 1
                        if got_val != exp_off:
                            errors.append(
                                f"{role} layout {cls_name}.{sp.field}=0x{exp_off:x} != raw site 0x{site_rva:x} ({got_val})"
                            )
                        if sp.alt_anchor is None:
                            continue
                        # Also verify against disassembled C++ method on both server & client!
                        for wrole in default_roles:
                            wctx = ctxs[wrole]
                            afn = wctx.resolve_anchor(sp.alt_anchor)
                            ds = wctx.fn_disps(afn, sp.max_bytes)
                            checks += 1
                            if exp_off not in ds:
                                errors.append(
                                    f"{wrole} layout {cls_name}.{sp.field}=0x{exp_off:x} not found in fn 0x{afn:x} "
                                    f"(disps={[hex(x) for x in sorted(ds)]})"
                                )
                        continue

                    assert sp.anchor is not None
                    fn_rva = ctx.resolve_anchor(sp.anchor)
                    exp_disp = exp_off + sp.disp_bias
                    ds = ctx.fn_disps(fn_rva, sp.max_bytes, allow_reg_add=sp.allow_reg_add)
                    if exp_disp not in ds and sp.alt_anchor is not None:
                        alt_rva = ctx.resolve_anchor(sp.alt_anchor)
                        ds_alt = ctx.fn_disps(alt_rva, sp.max_bytes, allow_reg_add=sp.allow_reg_add)
                        if exp_disp in ds_alt:
                            ds = ds_alt
                            fn_rva = alt_rva
                    checks += 1
                    if exp_disp not in ds:
                        errors.append(
                            f"{role} layout {cls_name}.{sp.field}=0x{exp_off:x} (disp={exp_disp:#x}) "
                            f"not found in fn 0x{fn_rva:x} (disps={[hex(x) for x in sorted(ds)]})"
                        )

    return checks, errors


def extract_all_struct_layouts(
    old_bundle: BuildBundle,
    role_paths_new: Dict[str, pathlib.Path],
    solvers: Dict[str, RoleSolver],
    new_bindings: Dict,
    has_related_list: bool,
    waker_loader_fn: Callable[[pathlib.Path, int, int], Set[int]],
) -> Tuple[Dict, List[str]]:
    """
    Automatically extract all 19 C++ struct layouts across Linux x86-64 and Win64 MSVC
    directly from the new binaries' disassembled methods/sites.
    """
    layouts = copy.deepcopy(old_bundle.meta["layouts"])
    warnings: List[str] = []

    old_ctxs: Dict[str, RoleAnchorContext] = {
        r: RoleAnchorContext(r, solvers[r].raw_old, solvers[r].bin_old, old_bundle.bindings)
        for r in ("linux_server", "windows_server", "windows_client")
    }
    new_ctxs: Dict[str, RoleAnchorContext] = {
        r: RoleAnchorContext(r, solvers[r].raw_new, solvers[r].bin_new, new_bindings)
        for r in ("linux_server", "windows_server", "windows_client")
    }

    for cls_name, abi_specs in CLASS_FIELD_SPECS.items():
        if cls_name not in layouts:
            continue
        for abi_name, specs in abi_specs.items():
            if abi_name not in layouts[cls_name]:
                continue
            old_map = old_bundle.meta["layouts"][cls_name][abi_name]
            new_map = layouts[cls_name][abi_name]
            primary_role = "linux_server" if abi_name == "linux_x64" else "windows_server"

            derived_specs: List[FieldSpec] = []
            for sp in specs:
                if sp.field not in old_map:
                    continue
                role = sp.roles[0] if sp.roles else primary_role
                solver = solvers[role]
                octx = old_ctxs[role]
                nctx = new_ctxs[role]
                old_val_str = old_map[sp.field]
                old_off = hex_int(old_val_str)

                if sp.special == "derived_delta":
                    derived_specs.append(sp)
                    continue

                if sp.special in ("related_begin", "related_end"):
                    if not has_related_list:
                        new_map[sp.field] = "0x00"
                        continue
                    if old_off == 0:
                        if sp.field == "related_begin":
                            assert sp.anchor is not None
                            scan_rva = nctx.resolve_anchor(sp.anchor)
                            disps = nctx.fn_disps(scan_rva, 0x60 if abi_name == "win64_msvc" else 0x260)
                            wb = hex_int(new_map["waker"])
                            pairs = sorted(d for d in disps if 0x18 < d < wb and (d + 8) in disps)
                            if len(pairs) == 1:
                                new_map["related_begin"] = f"0x{pairs[0]:02x}"
                                new_map["related_end"] = f"0x{pairs[0] + 8:02x}"
                            else:
                                warnings.append(f"{role} {cls_name}.related_begin discovery candidates: {pairs}")
                        continue

                if sp.special == "waker":
                    assert sp.anchor is not None
                    setter_new = nctx.resolve_anchor(sp.anchor)
                    base_va = 0 if role == "linux_server" else nctx.raw.img_base  # type: ignore[union-attr]
                    wset = waker_loader_fn(role_paths_new[role], setter_new, base_va)
                    if len(wset) == 1:
                        new_map[sp.field] = fmt_off_like(old_val_str, next(iter(wset)))
                    else:
                        warnings.append(f"{role} {cls_name}.waker ambiguous: {sorted(hex(x) for x in wset)}")
                    continue

                if sp.special in ("client_raw_u8", "client_raw_u32"):
                    assert sp.anchor is not None
                    site_new = nctx.resolve_anchor(sp.anchor)
                    nb = 1 if sp.special == "client_raw_u8" else 4
                    rb = nctx.raw.read_rva(site_new, nb)
                    if rb and len(rb) == nb:
                        v = rb[0] if nb == 1 else struct.unpack("<I", rb)[0]
                        new_map[sp.field] = fmt_off_like(old_val_str, v)
                    else:
                        warnings.append(f"{role} {cls_name}.{sp.field}: raw read failed @ 0x{site_new:x}")
                    continue

                assert sp.anchor is not None
                ofn = octx.resolve_anchor(sp.anchor)
                nfn = nctx.resolve_anchor(sp.anchor)
                eff_max_bytes = 0x350 if sp.max_bytes == 0x280 else sp.max_bytes
                val_disp, how = extract_aligned_displacement(
                    solver,
                    octx,
                    nctx,
                    ofn,
                    nfn,
                    old_off + sp.disp_bias,
                    max_bytes=eff_max_bytes,
                    allow_reg_add=sp.allow_reg_add,
                )
                if (val_disp is None or how.startswith("AMBIGUOUS")) and sp.alt_anchor is not None:
                    ofn2 = octx.resolve_anchor(sp.alt_anchor)
                    nfn2 = nctx.resolve_anchor(sp.alt_anchor)
                    val_disp, how = extract_aligned_displacement(
                        solver,
                        octx,
                        nctx,
                        ofn2,
                        nfn2,
                        old_off + sp.disp_bias,
                        max_bytes=eff_max_bytes,
                        allow_reg_add=sp.allow_reg_add,
                    )
                if val_disp is not None and not how.startswith("AMBIGUOUS"):
                    new_map[sp.field] = fmt_off_like(old_val_str, val_disp - sp.disp_bias)
                else:
                    warnings.append(f"{role} {cls_name}.{sp.field}: {how}")

            for sp in derived_specs:
                new_map[sp.field] = fmt_off_like(old_map[sp.field], hex_int(new_map[sp.base_field]) + sp.delta)

            # Reconcile std::vector (begin, end) and (spatial_hash, awake_spatial_hash) +/-8 pairs
            by_name = {sp.field: sp for sp in specs}
            adj_pairs: List[Tuple[str, str]] = [
                (sp.field, sp.field[:-6] + "_end")
                for sp in specs
                if sp.field.endswith("_begin") and (sp.field[:-6] + "_end") in by_name
            ]
            if "spatial_hash" in by_name and "awake_spatial_hash" in by_name:
                adj_pairs.append(("spatial_hash", "awake_spatial_hash"))
            for bfield, efield in adj_pairs:
                sp_b = by_name[bfield]
                sp_e = by_name[efield]
                if bfield not in old_map or efield not in old_map:
                    continue
                b_warn = [w for w in warnings if f"{cls_name}.{bfield}:" in w]
                e_warn = [w for w in warnings if f"{cls_name}.{efield}:" in w]
                b_val = hex_int(new_map[bfield])
                e_val = hex_int(new_map[efield])
                if not b_warn and not e_warn and b_val > 0 and e_val > 0 and b_val + 8 != e_val:
                    # Pair-consistency repair when an edited function cast a single vote onto the partner slot
                    if sp_b.anchor is not None:
                        role = sp_b.roles[0] if sp_b.roles else primary_role
                        fn_disps = new_ctxs[role].fn_disps(
                            new_ctxs[role].resolve_anchor(sp_b.anchor), max(sp_b.max_bytes, 0x680)
                        )
                        has_e_minus_8 = (e_val - 8 + sp_b.disp_bias) in fn_disps
                        has_b_plus_8 = (b_val + 8 + sp_e.disp_bias) in fn_disps
                        if has_e_minus_8 and not has_b_plus_8:
                            new_map[bfield] = fmt_off_like(old_map[bfield], e_val - 8)
                        elif has_b_plus_8 and not has_e_minus_8:
                            new_map[efield] = fmt_off_like(old_map[efield], b_val + 8)
                    continue
                if bool(b_warn) == bool(e_warn):
                    continue
                if b_warn and sp_b.anchor is not None:
                    role = sp_b.roles[0] if sp_b.roles else primary_role
                    fn_disps = new_ctxs[role].fn_disps(
                        new_ctxs[role].resolve_anchor(sp_b.anchor), max(sp_b.max_bytes, 0x680)
                    )
                    cand_b = hex_int(new_map[efield]) - 8
                    if (cand_b + sp_b.disp_bias) in fn_disps:
                        new_map[bfield] = fmt_off_like(old_map[bfield], cand_b)
                        warnings = [w for w in warnings if w not in b_warn]
                elif e_warn and sp_e.anchor is not None:
                    role = sp_e.roles[0] if sp_e.roles else primary_role
                    fn_disps = new_ctxs[role].fn_disps(
                        new_ctxs[role].resolve_anchor(sp_e.anchor), max(sp_e.max_bytes, 0x680)
                    )
                    cand_e = hex_int(new_map[bfield]) + 8
                    if (cand_e + sp_e.disp_bias) in fn_disps:
                        new_map[efield] = fmt_off_like(old_map[efield], cand_e)
                        warnings = [w for w in warnings if w not in e_warn]

    return layouts, warnings


def _register_extended_layout_specs() -> None:
    from .layout_specs_ext import (
        EXTRA_CLASS_FIELD_SPECS,
        EXTRA_EXISTING_CLASS_FIELDS,
        EXTRA_LAYOUT_CLASS_PREFIXES,
    )

    LAYOUT_CLASS_PREFIXES.update(EXTRA_LAYOUT_CLASS_PREFIXES)
    for cls_nm, abi_ext in EXTRA_EXISTING_CLASS_FIELDS.items():
        cur_abis = CLASS_FIELD_SPECS[cls_nm]
        for abi_nm, ext_specs in abi_ext.items():
            existing_names = {sp.field for sp in cur_abis.get(abi_nm, ())}
            cur_abis[abi_nm] = tuple(cur_abis.get(abi_nm, ())) + tuple(
                sp for sp in ext_specs if sp.field not in existing_names
            )
    CLASS_FIELD_SPECS.update(EXTRA_CLASS_FIELD_SPECS)


_register_extended_layout_specs()
