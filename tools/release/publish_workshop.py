#!/usr/bin/env python3
"""Publish StarveJIT to Steam Workshop via the running Steam desktop client.

Why this script exists instead of raw `steamcmd +workshop_build_item`:
  1. DST checks the Workshop item's `version:<ver>` tag against `modinfo.lua`'s
     `version`. `steamcmd +workshop_build_item` VDF files cannot set Workshop
     tags, leaving stale `version:<old>` tags that trap subscribers in DST's
     infinite "Mod Out of Date" update loop.
  2. `steamcmd +login` starts a competing Steam login session that kicks the
     running Steam desktop client offline and breaks Steam Cloud Sync.

This tool calls the Steamworks flat C API (`ISteamUGC_v016` + `ISteamUtils_v010`)
through the already-running Steam desktop client (`SteamAppId=322330`) using
staged UGC submissions:
  - Full release: uploads primary `english` title/description, binary content,
    preview image, visibility, and exact tags (`client_only_mod`, `tweak`,
    `utility`, `version:<ver>`), then submits each additional localized
    title/description (`schinese`, `tchinese`, `koreana`) without re-uploading
    content or mutating visibility/tags, and verifies live tags via
    `GetPublishedFileDetails`.
  - `--descriptions-only`: updates localized titles/descriptions only, leaving
    binary content, preview, visibility, and live Workshop tags untouched.
  - `--tags-only`: updates Workshop tags only, leaving binary content, preview,
    visibility, and descriptions untouched.
"""

import argparse
import ctypes
import json
import os
from pathlib import Path
import re
import sys
import time
import urllib.error
import urllib.parse
import urllib.request

REPO_ROOT = Path(__file__).resolve().parents[2]
DEFAULT_APP_ID = 322330
DEFAULT_PUBLISHED_FILE_ID = 3853257361
DEFAULT_TITLE = "StarveJIT"
DEFAULT_VISIBILITY = 0  # k_ERemoteStoragePublishedFileVisibilityPublic
BASE_TAGS = ("client_only_mod", "tweak", "utility")
# Steamworks API language identifiers paired with workshop/description_*.txt.
# "english" MUST come first: Steam uses "english" as the global fallback slot
# for all visitors whose Steam UI language does not have a dedicated entry.
DEFAULT_WORKSHOP_DESCRIPTIONS = (
    ("english", "description_en.txt"),
    ("schinese", "description_zh.txt"),
    ("tchinese", "description_zht.txt"),
    ("koreana", "description_ko.txt"),
)

SUBMIT_ITEM_UPDATE_CALLBACK_ID = 3404  # SubmitItemUpdateResult_t::k_iCallback
K_ERESULT_OK = 1

DEFAULT_STEAM_API_CANDIDATES = (
    "/mnt/data/SteamLibrary/steamapps/common/Don't Starve Together Dedicated Server/bin64/lib64/libsteam_api.so",
    "/mnt/data/SteamLibrary/steamapps/common/Don't Starve Together/bin64/lib64/libsteam_api.so",
    str(Path.home() / ".local/share/Steam/steamapps/common/Don't Starve Together Dedicated Server/bin64/lib64/libsteam_api.so"),
    str(Path.home() / ".local/share/Steam/steamapps/common/Don't Starve Together/bin64/lib64/libsteam_api.so"),
)

GET_PUBLISHED_FILE_DETAILS_URL = (
    "https://api.steampowered.com/ISteamRemoteStorage/GetPublishedFileDetails/v1/"
)

ITEM_UPDATE_STATUS_NAMES = {
    0: "Invalid",
    1: "PreparingConfig",
    2: "PreparingContent",
    3: "UploadingContent",
    4: "UploadingPreviewFile",
    5: "CommittingChanges",
}

ERESULT_NAMES = {
    1: "k_EResultOK",
    2: "k_EResultFail",
    3: "k_EResultNoConnection",
    8: "k_EResultInvalidParam",
    9: "k_EResultFileNotFound",
    15: "k_EResultAccessDenied",
    16: "k_EResultTimeout",
    20: "k_EResultServiceUnavailable",
    21: "k_EResultNotLoggedOn",
    24: "k_EResultInsufficientPrivilege",
    25: "k_EResultLimitExceeded",
    29: "k_EResultDuplicateRequest",
    44: "k_EResultLockingFailed",
}


class SteamParamStringArray_t(ctypes.Structure):
    if sys.version_info >= (3, 14):
        _layout_ = "ms"
    _pack_ = 4
    _fields_ = [
        ("m_ppStrings", ctypes.POINTER(ctypes.c_char_p)),
        ("m_nNumStrings", ctypes.c_int32),
    ]


class SubmitItemUpdateResult_t(ctypes.Structure):
    if sys.version_info >= (3, 14):
        _layout_ = "ms"
    _pack_ = 4
    _fields_ = [
        ("m_eResult", ctypes.c_int32),
        ("m_bUserNeedsToAcceptWorkshopLegalAgreement", ctypes.c_bool),
        ("m_nPublishedFileId", ctypes.c_uint64),
    ]


class WorkshopPublishError(RuntimeError):
    """Structured error raised when a staged Workshop submission fails."""

    def __init__(
        self,
        message: str,
        *,
        completed_languages: list[str],
        failed_language: str | None,
        pending_languages: list[str],
        content_uploaded: bool,
        tags_updated: bool,
        legal_agreement_needed: bool,
        verified_live_tags: list[str] | None = None,
        verification_error: str | None = None,
    ) -> None:
        super().__init__(message)
        self.completed_languages = completed_languages
        self.failed_language = failed_language
        self.pending_languages = pending_languages
        self.content_uploaded = content_uploaded
        self.tags_updated = tags_updated
        self.legal_agreement_needed = legal_agreement_needed
        self.verified_live_tags = verified_live_tags
        self.verification_error = verification_error


def parse_modinfo_version(modinfo_path: Path) -> str:
    if not modinfo_path.is_file():
        raise FileNotFoundError(f"Missing modinfo.lua: {modinfo_path}")
    text = modinfo_path.read_text(encoding="utf-8")
    m = re.search(r'(?m)^version\s*=\s*"([^"]+)"', text)
    if not m:
        raise ValueError(f"Could not parse version = \"...\" from {modinfo_path}")
    ver = m.group(1).strip()
    if not re.fullmatch(r"\d+\.\d+\.\d+", ver):
        raise ValueError(f"Unexpected version format in {modinfo_path}: {ver!r}")
    return ver


def build_tags(version: str) -> list[str]:
    return [*BASE_TAGS, f"version:{version}"]


def resolve_steam_api_lib(explicit: str | None) -> Path:
    if explicit:
        p = Path(explicit).expanduser().resolve()
        if not p.is_file():
            raise FileNotFoundError(f"libsteam_api.so not found at {p}")
        return p
    env_lib = os.environ.get("STARVEJIT_STEAM_API_LIB")
    if env_lib:
        p = Path(env_lib).expanduser().resolve()
        if not p.is_file():
            raise FileNotFoundError(f"STARVEJIT_STEAM_API_LIB not found at {p}")
        return p
    for cand in DEFAULT_STEAM_API_CANDIDATES:
        p = Path(cand)
        if p.is_file():
            return p.resolve()
    raise FileNotFoundError(
        "Could not locate libsteam_api.so. Pass --steam-api-lib or set STARVEJIT_STEAM_API_LIB."
    )


def resolve_content_dir(explicit: str | None, version: str) -> Path:
    if explicit:
        return Path(explicit).expanduser().resolve()
    versioned = REPO_ROOT / "dist" / "workshop" / f"v{version}" / "StarveJIT"
    if versioned.is_dir():
        return versioned
    return REPO_ROOT / "dist" / "workshop" / "StarveJIT"


def validate_content_dir(content_dir: Path, expected_version: str) -> None:
    if not content_dir.is_dir():
        raise FileNotFoundError(
            f"Workshop content directory not found: {content_dir}. "
            f"Run tools/release/package_workshop.sh --out dist/workshop/v{expected_version}/StarveJIT first."
        )
    staged_ver = parse_modinfo_version(content_dir / "modinfo.lua")
    if staged_ver != expected_version:
        raise ValueError(
            f"Staged {content_dir / 'modinfo.lua'} version {staged_ver!r} != repo version {expected_version!r}"
        )
    required_files = [
        "modmain.lua",
        "modinfo_chs.lua",
        "modinfo_cht.lua",
        "README.txt",
        "SHA256SUMS.txt",
        "install.ps1",
        "install_windows.bat",
        "uninstall_windows.bat",
        "diagnose_windows.bat",
        "install_linux.sh",
        "install_proton.sh",
        "uninstall_proton.sh",
        "bin64/dbghelp.dll",
        "bin64/StarveJIT/StarveJITReporter.exe",
        "bin64/StarveJIT/dsn.txt",
        "bin64/StarveJIT/reporter.version",
        "linux64/libstarvejit.so",
        "linux64/libstarvejit_dst.so",
        "linux64/starvejit-dst-launch",
        "linux64/StarveJIT/starvejit-reporter",
        "linux64/StarveJIT/dsn.txt",
        "linux64/StarveJIT/reporter.version",
    ]
    missing = [rel for rel in required_files if not (content_dir / rel).is_file() or (content_dir / rel).stat().st_size == 0]
    if missing:
        raise ValueError(f"Incomplete staged Workshop folder {content_dir}: missing/empty {', '.join(missing)}")
    for rv_rel in ("bin64/StarveJIT/reporter.version", "linux64/StarveJIT/reporter.version"):
        rv = (content_dir / rv_rel).read_text(encoding="utf-8").strip()
        if rv != expected_version:
            raise ValueError(f"{content_dir / rv_rel} is {rv!r}, expected {expected_version!r}")


def check_vdf_file(vdf_path: Path, expected_app_id: int, expected_file_id: int, expected_content_dir: Path | None) -> list[str]:
    if not vdf_path.is_file():
        raise FileNotFoundError(f"VDF file not found: {vdf_path}")
    text = vdf_path.read_text(encoding="utf-8", errors="replace")
    kv = {}
    for m in re.finditer(r'"([^"]+)"\s+"((?:[^"\\]|\\.)*)"', text):
        key = m.group(1).lower()
        if key not in kv:
            kv[key] = m.group(2)
    issues = []
    if kv.get("appid") != str(expected_app_id):
        issues.append(f"appid={kv.get('appid')!r} (expected {expected_app_id})")
    if kv.get("publishedfileid") != str(expected_file_id):
        issues.append(f"publishedfileid={kv.get('publishedfileid')!r} (expected {expected_file_id})")
    if expected_content_dir is not None and kv.get("contentfolder"):
        vdf_dir = Path(kv["contentfolder"]).resolve()
        if vdf_dir != expected_content_dir.resolve():
            issues.append(f"contentfolder={vdf_dir} (expected {expected_content_dir})")
    if kv.get("previewfile") and not Path(kv["previewfile"]).is_file():
        issues.append(f"previewfile does not exist: {kv['previewfile']}")
    print(f"[VDF-CHECK] Parsed {vdf_path}: appid={kv.get('appid')} publishedfileid={kv.get('publishedfileid')} title={kv.get('title')!r}")
    print(
        "[WARN] Do NOT upload via `steamcmd +workshop_build_item`: VDF uploads cannot set the "
        "Workshop `version:<ver>` tag (triggering DST's infinite 'Mod Out of Date' loop) and "
        "`steamcmd +login` kicks the running Steam desktop client offline (breaking Steam Cloud Sync)."
    )
    return issues


def load_steamworks_bindings(lib_path: Path) -> ctypes.CDLL:
    lib = ctypes.CDLL(str(lib_path))

    sigs = {
        "SteamAPI_Init": ([], ctypes.c_bool),
        "SteamAPI_Shutdown": ([], None),
        "SteamAPI_RunCallbacks": ([], None),
        "SteamAPI_SteamUGC_v016": ([], ctypes.c_void_p),
        "SteamAPI_SteamUtils_v010": ([], ctypes.c_void_p),
        "SteamAPI_ISteamUGC_StartItemUpdate": ([ctypes.c_void_p, ctypes.c_uint32, ctypes.c_uint64], ctypes.c_uint64),
        "SteamAPI_ISteamUGC_SetItemTitle": ([ctypes.c_void_p, ctypes.c_uint64, ctypes.c_char_p], ctypes.c_bool),
        "SteamAPI_ISteamUGC_SetItemUpdateLanguage": ([ctypes.c_void_p, ctypes.c_uint64, ctypes.c_char_p], ctypes.c_bool),
        "SteamAPI_ISteamUGC_SetItemDescription": ([ctypes.c_void_p, ctypes.c_uint64, ctypes.c_char_p], ctypes.c_bool),
        "SteamAPI_ISteamUGC_SetItemVisibility": ([ctypes.c_void_p, ctypes.c_uint64, ctypes.c_int], ctypes.c_bool),
        "SteamAPI_ISteamUGC_SetItemPreview": ([ctypes.c_void_p, ctypes.c_uint64, ctypes.c_char_p], ctypes.c_bool),
        "SteamAPI_ISteamUGC_SetItemContent": ([ctypes.c_void_p, ctypes.c_uint64, ctypes.c_char_p], ctypes.c_bool),
        "SteamAPI_ISteamUGC_SetItemTags": (
            [ctypes.c_void_p, ctypes.c_uint64, ctypes.POINTER(SteamParamStringArray_t)],
            ctypes.c_bool,
        ),
        "SteamAPI_ISteamUGC_SubmitItemUpdate": ([ctypes.c_void_p, ctypes.c_uint64, ctypes.c_char_p], ctypes.c_uint64),
        "SteamAPI_ISteamUGC_GetItemUpdateProgress": (
            [ctypes.c_void_p, ctypes.c_uint64, ctypes.POINTER(ctypes.c_uint64), ctypes.POINTER(ctypes.c_uint64)],
            ctypes.c_int,
        ),
        "SteamAPI_ISteamUtils_IsAPICallCompleted": (
            [ctypes.c_void_p, ctypes.c_uint64, ctypes.POINTER(ctypes.c_bool)],
            ctypes.c_bool,
        ),
        "SteamAPI_ISteamUtils_GetAPICallFailureReason": ([ctypes.c_void_p, ctypes.c_uint64], ctypes.c_int),
        "SteamAPI_ISteamUtils_GetAPICallResult": (
            [
                ctypes.c_void_p,
                ctypes.c_uint64,
                ctypes.c_void_p,
                ctypes.c_int,
                ctypes.c_int,
                ctypes.POINTER(ctypes.c_bool),
            ],
            ctypes.c_bool,
        ),
    }
    for name, (argtypes, restype) in sigs.items():
        fn = getattr(lib, name)
        fn.argtypes = argtypes
        fn.restype = restype
    return lib


def fetch_published_file_details(published_file_id: int, timeout: int = 20) -> dict:
    payload = urllib.parse.urlencode(
        {"itemcount": "1", "publishedfileids[0]": str(published_file_id)}
    ).encode("ascii")
    req = urllib.request.Request(
        GET_PUBLISHED_FILE_DETAILS_URL,
        data=payload,
        headers={"User-Agent": "StarveJIT-Workshop-Publisher"},
    )
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        raw = json.loads(resp.read().decode("utf-8"))
    details = raw.get("response", {}).get("publishedfiledetails", [])
    if not details:
        raise RuntimeError(f"Empty publishedfiledetails response for {published_file_id}")
    item = details[0]
    if item.get("result") != 1:
        raise RuntimeError(f"Steam Web API returned result={item.get('result')} for {published_file_id}")
    return item


def verify_live_tags(published_file_id: int, expected_version: str, retries: int = 6, delay: float = 3.0) -> list[str]:
    want_tag = f"version:{expected_version}"
    last_tags: list[str] = []
    for attempt in range(1, retries + 1):
        item = fetch_published_file_details(published_file_id)
        tags = [t.get("tag", "") for t in item.get("tags", []) if isinstance(t, dict)]
        last_tags = tags
        if want_tag in tags and all(t in tags for t in BASE_TAGS):
            return tags
        if attempt < retries:
            time.sleep(delay)
    raise RuntimeError(
        f"Live Workshop item {published_file_id} tags {last_tags!r} missing required tag {want_tag!r} "
        f"(expected {build_tags(expected_version)!r})"
    )


def _submit_single_ugc_update(
    lib: ctypes.CDLL,
    ugc: int,
    utils: int,
    app_id: int,
    published_file_id: int,
    steam_lang: str | None,
    title: str | None,
    description: str | None,
    visibility: int | None,
    preview_file: Path | None,
    content_dir: Path | None,
    param_tags: SteamParamStringArray_t | None,
    tags: list[str] | None,
    changenote: str,
    timeout: int,
) -> SubmitItemUpdateResult_t:
    handle = lib.SteamAPI_ISteamUGC_StartItemUpdate(ugc, app_id, published_file_id)
    if not handle:
        raise RuntimeError(f"StartItemUpdate({app_id}, {published_file_id}) returned invalid handle 0")

    if steam_lang is not None:
        if not lib.SteamAPI_ISteamUGC_SetItemUpdateLanguage(ugc, handle, steam_lang.encode("ascii")):
            raise RuntimeError(f"SetItemUpdateLanguage({steam_lang!r}) returned false")
    if title is not None:
        if not lib.SteamAPI_ISteamUGC_SetItemTitle(ugc, handle, title.encode("utf-8")):
            raise RuntimeError("SetItemTitle() returned false")
    if description is not None:
        if not lib.SteamAPI_ISteamUGC_SetItemDescription(ugc, handle, description.encode("utf-8")):
            raise RuntimeError(f"SetItemDescription(lang={steam_lang!r}) returned false")
    if visibility is not None:
        if not lib.SteamAPI_ISteamUGC_SetItemVisibility(ugc, handle, visibility):
            raise RuntimeError(f"SetItemVisibility({visibility}) returned false")
    if preview_file is not None:
        if not lib.SteamAPI_ISteamUGC_SetItemPreview(ugc, handle, str(preview_file).encode("utf-8")):
            raise RuntimeError(f"SetItemPreview({preview_file}) returned false")
    if content_dir is not None:
        if not lib.SteamAPI_ISteamUGC_SetItemContent(ugc, handle, str(content_dir).encode("utf-8")):
            raise RuntimeError(f"SetItemContent({content_dir}) returned false")
    if param_tags is not None:
        if not lib.SteamAPI_ISteamUGC_SetItemTags(ugc, handle, ctypes.byref(param_tags)):
            raise RuntimeError(f"SetItemTags({tags}) returned false")

    call_handle = lib.SteamAPI_ISteamUGC_SubmitItemUpdate(ugc, handle, changenote.encode("utf-8"))
    if not call_handle:
        raise RuntimeError("SubmitItemUpdate() returned invalid SteamAPICall_t 0")

    label = f"lang={steam_lang}" if steam_lang else "tags-only"
    print(f"Submitted Workshop update for {published_file_id} ({label}, call={call_handle}); polling progress...")
    deadline = time.monotonic() + timeout
    io_failed = ctypes.c_bool(False)
    last_status = -1
    last_pct = -1

    while True:
        lib.SteamAPI_RunCallbacks()

        processed = ctypes.c_uint64(0)
        total = ctypes.c_uint64(0)
        status = lib.SteamAPI_ISteamUGC_GetItemUpdateProgress(
            ugc, handle, ctypes.byref(processed), ctypes.byref(total)
        )
        pct = int((processed.value * 100) // total.value) if total.value > 0 else -1
        if status != last_status or (pct >= 0 and pct // 10 != last_pct // 10):
            sname = ITEM_UPDATE_STATUS_NAMES.get(status, f"Status({status})")
            if total.value > 0:
                print(f"  [{sname}] {processed.value}/{total.value} bytes ({pct}%)")
            elif status != 0:
                print(f"  [{sname}]")
            last_status = status
            last_pct = pct

        if lib.SteamAPI_ISteamUtils_IsAPICallCompleted(utils, call_handle, ctypes.byref(io_failed)):
            break
        if time.monotonic() >= deadline:
            raise TimeoutError(f"Timed out after {timeout}s waiting for SubmitItemUpdateResult_t (3404)")
        time.sleep(0.2)

    if io_failed.value:
        reason = lib.SteamAPI_ISteamUtils_GetAPICallFailureReason(utils, call_handle)
        raise RuntimeError(f"SubmitItemUpdate API call failed (failure_reason={reason})")

    result = SubmitItemUpdateResult_t()
    res_failed = ctypes.c_bool(False)
    ok = lib.SteamAPI_ISteamUtils_GetAPICallResult(
        utils,
        call_handle,
        ctypes.byref(result),
        ctypes.sizeof(result),
        SUBMIT_ITEM_UPDATE_CALLBACK_ID,
        ctypes.byref(res_failed),
    )
    if not ok or res_failed.value:
        reason = lib.SteamAPI_ISteamUtils_GetAPICallFailureReason(utils, call_handle)
        raise RuntimeError(f"GetAPICallResult(3404) failed (ok={ok}, failed={res_failed.value}, reason={reason})")
    if result.m_eResult != K_ERESULT_OK:
        rname = ERESULT_NAMES.get(result.m_eResult, f"EResult({result.m_eResult})")
        raise RuntimeError(f"SubmitItemUpdateResult_t ({label}) returned {rname} ({result.m_eResult})")
    return result


def publish_live(
    lib: ctypes.CDLL,
    app_id: int,
    published_file_id: int,
    title: str,
    localized_descriptions: list[tuple[str, str]],
    visibility: int | None,
    preview_file: Path | None,
    content_dir: Path | None,
    tags: list[str],
    changenote: str,
    tags_only: bool,
    descriptions_only: bool,
    timeout: int,
    verify_primary_version: str | None = None,
) -> SubmitItemUpdateResult_t:
    os.environ["SteamAppId"] = str(app_id)
    os.environ["SteamGameId"] = str(app_id)

    if not lib.SteamAPI_Init():
        raise RuntimeError(
            f"SteamAPI_Init() failed for SteamAppId={app_id}. "
            "Ensure the Steam desktop client is running and logged into the Workshop owner account "
            "(do NOT use `steamcmd +login`, which kicks the desktop client offline)."
        )

    try:
        ugc = lib.SteamAPI_SteamUGC_v016()
        utils = lib.SteamAPI_SteamUtils_v010()
        if not ugc or not utils:
            raise RuntimeError(f"Failed to acquire Steamworks interfaces (ugc={ugc}, utils={utils})")

        tag_bytes = [t.encode("utf-8") for t in tags]
        c_tag_array = (ctypes.c_char_p * len(tag_bytes))(*tag_bytes)
        param_tags = SteamParamStringArray_t(
            m_ppStrings=ctypes.cast(c_tag_array, ctypes.POINTER(ctypes.c_char_p)),
            m_nNumStrings=len(tag_bytes),
        )

        if tags_only:
            return _submit_single_ugc_update(
                lib=lib,
                ugc=ugc,
                utils=utils,
                app_id=app_id,
                published_file_id=published_file_id,
                steam_lang=None,
                title=None,
                description=None,
                visibility=None,
                preview_file=None,
                content_dir=None,
                param_tags=param_tags,
                tags=tags,
                changenote=changenote,
                timeout=timeout,
            )

        last_result: SubmitItemUpdateResult_t | None = None
        completed_languages: list[str] = []
        legal_agreement_needed = False
        content_uploaded = False
        tags_updated = False

        for idx, (steam_lang, desc_text) in enumerate(localized_descriptions):
            is_primary = idx == 0
            is_full_primary = is_primary and not descriptions_only
            use_visibility = visibility if is_full_primary else None
            use_preview = preview_file if is_full_primary else None
            use_content = content_dir if is_full_primary else None
            use_param_tags = param_tags if is_full_primary else None
            use_tags = tags if is_full_primary else None
            use_changenote = changenote if is_full_primary else ""

            try:
                res = _submit_single_ugc_update(
                    lib=lib,
                    ugc=ugc,
                    utils=utils,
                    app_id=app_id,
                    published_file_id=published_file_id,
                    steam_lang=steam_lang,
                    title=title,
                    description=desc_text,
                    visibility=use_visibility,
                    preview_file=use_preview,
                    content_dir=use_content,
                    param_tags=use_param_tags,
                    tags=use_tags,
                    changenote=use_changenote,
                    timeout=timeout,
                )
            except Exception as exc:
                pending_languages = [lang for lang, _ in localized_descriptions[idx:]]
                verified_live_tags: list[str] | None = None
                verification_error: str | None = None

                if completed_languages and tags_updated and verify_primary_version is not None:
                    try:
                        verified_live_tags = verify_live_tags(
                            published_file_id, verify_primary_version, retries=2, delay=1.0
                        )
                    except Exception as vexc:
                        verification_error = str(vexc)

                if completed_languages:
                    tag_status = (
                        f", verified_live_tags={verified_live_tags}"
                        if verified_live_tags is not None
                        else (
                            f", primary_tag_verify_error={verification_error!r}"
                            if verification_error
                            else ""
                        )
                    )
                    guidance = (
                        "Primary upload already committed; run --descriptions-only to retry remaining "
                        "translations without re-uploading binary content (or --dry-run to inspect live state first)."
                        if content_uploaded
                        else "Earlier language update(s) already committed; retry remaining translations with --descriptions-only."
                    )
                    msg = (
                        f"Partial Workshop update failure on lang={steam_lang!r}: {exc} | "
                        f"completed_languages={completed_languages}, pending_languages={pending_languages}, "
                        f"content_uploaded={content_uploaded}, tags_updated={tags_updated}, "
                        f"legal_agreement_needed={legal_agreement_needed}{tag_status}. {guidance}"
                    )
                else:
                    msg = (
                        f"Workshop primary submission failed on lang={steam_lang!r}: {exc} | "
                        f"completed_languages=[], pending_languages={pending_languages}. "
                        "If the call timed out or failed ambiguously, check remote Workshop state with "
                        "--dry-run before repeating a binary content upload."
                    )

                raise WorkshopPublishError(
                    msg,
                    completed_languages=completed_languages,
                    failed_language=steam_lang,
                    pending_languages=pending_languages,
                    content_uploaded=content_uploaded,
                    tags_updated=tags_updated,
                    legal_agreement_needed=legal_agreement_needed,
                    verified_live_tags=verified_live_tags,
                    verification_error=verification_error,
                ) from exc

            last_result = res
            completed_languages.append(steam_lang)
            if res.m_bUserNeedsToAcceptWorkshopLegalAgreement:
                legal_agreement_needed = True
            if is_full_primary:
                content_uploaded = use_content is not None
                tags_updated = True

        assert last_result is not None
        last_result.m_bUserNeedsToAcceptWorkshopLegalAgreement = legal_agreement_needed
        return last_result
    finally:
        lib.SteamAPI_Shutdown()


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description=(
            "Publish StarveJIT to Steam Workshop via Steamworks ISteamUGC_v016 "
            "(syncs version:<ver> tag and never kicks the running Steam desktop client)."
        )
    )
    parser.add_argument("--dry-run", action="store_true", help="Validate inputs, symbols, and live tags without mutating Workshop")
    parser.add_argument("--tags-only", action="store_true", help="Update only Workshop tags (skip content/description/preview upload)")
    parser.add_argument(
        "--descriptions-only",
        action="store_true",
        help="Update multi-language Workshop titles/descriptions only (leaves binary content, visibility, and tags untouched)",
    )
    parser.add_argument("--content-dir", help="Staged Workshop mod directory (default: dist/workshop/v<ver>/StarveJIT)")
    parser.add_argument("--vdf-check", type=Path, help="Validate a legacy workshop .vdf and warn against steamcmd upload")
    parser.add_argument("--changenote", help="Workshop changenote text (default: 'StarveJIT v<ver>')")
    parser.add_argument("--title", default=DEFAULT_TITLE, help=f"Workshop item title (default: {DEFAULT_TITLE!r})")
    parser.add_argument(
        "--description-file",
        type=Path,
        default=None,
        help="Override with a single Workshop BBCode description file (default: upload all 4 localized workshop/description_{en,zh,zht,ko}.txt)",
    )
    parser.add_argument(
        "--language",
        default="english",
        help="Steamworks language code used when --description-file is specified (default: 'english')",
    )
    parser.add_argument(
        "--preview-file",
        type=Path,
        default=REPO_ROOT / "workshop" / "icon.png",
        help="Workshop preview image (default: workshop/icon.png)",
    )
    parser.add_argument("--published-file-id", type=int, default=DEFAULT_PUBLISHED_FILE_ID)
    parser.add_argument("--app-id", type=int, default=DEFAULT_APP_ID)
    parser.add_argument("--visibility", type=int, default=DEFAULT_VISIBILITY, choices=(0, 1, 2, 3))
    parser.add_argument("--steam-api-lib", help="Path to libsteam_api.so (or env STARVEJIT_STEAM_API_LIB)")
    parser.add_argument("--timeout", type=int, default=300, help="SubmitItemUpdate poll timeout in seconds")
    parser.add_argument("--no-verify-live", action="store_true", help="Skip Steam Web API GetPublishedFileDetails query")
    args = parser.parse_args(argv)

    if args.tags_only and args.descriptions_only:
        raise ValueError("--tags-only and --descriptions-only are mutually exclusive")

    version = parse_modinfo_version(REPO_ROOT / "workshop" / "modinfo.lua")
    tags = build_tags(version)
    changenote = args.changenote or f"StarveJIT v{version}"

    preview_file = args.preview_file.expanduser().resolve()
    localized_descriptions: list[tuple[str, str]] = []
    localized_sources: list[tuple[str, Path, int]] = []
    content_dir: Path | None = None

    if not args.tags_only:
        if args.description_file is not None:
            desc_specs = [(args.language, args.description_file.expanduser().resolve())]
        else:
            desc_specs = [
                (steam_lang, (REPO_ROOT / "workshop" / fname).resolve())
                for steam_lang, fname in DEFAULT_WORKSHOP_DESCRIPTIONS
            ]

        for steam_lang, dpath in desc_specs:
            if not dpath.is_file() or dpath.stat().st_size == 0:
                raise FileNotFoundError(f"Description file missing or empty ({steam_lang}): {dpath}")
            raw_bytes = dpath.read_bytes()
            if len(raw_bytes) > 8000:
                raise ValueError(f"{dpath} ({steam_lang}) is {len(raw_bytes)} UTF-8 bytes (exceeds Steam 8,000-byte limit)")
            dtext = raw_bytes.decode("utf-8")
            if re.search(r"\[/?code\]", dtext, re.IGNORECASE):
                raise ValueError(f"{dpath} ({steam_lang}) contains forbidden [code] BBCode tag")
            if not args.descriptions_only and f"v{version}" not in dtext:
                raise ValueError(f"{dpath} ({steam_lang}) does not mention v{version}")
            localized_descriptions.append((steam_lang, dtext))
            localized_sources.append((steam_lang, dpath, len(raw_bytes)))

        if not args.descriptions_only:
            if not preview_file.is_file() or preview_file.stat().st_size == 0:
                raise FileNotFoundError(f"Preview image missing or empty: {preview_file}")
            content_dir = resolve_content_dir(args.content_dir, version)
            validate_content_dir(content_dir, version)

    if args.vdf_check is not None:
        vdf_issues = check_vdf_file(args.vdf_check.expanduser().resolve(), args.app_id, args.published_file_id, content_dir)
        if vdf_issues:
            raise ValueError("VDF check failed: " + "; ".join(vdf_issues))

    steam_api_lib = resolve_steam_api_lib(args.steam_api_lib)
    lib = load_steamworks_bindings(steam_api_lib)

    mode_name = (
        "dry-run"
        if args.dry_run
        else ("tags-only" if args.tags_only else ("descriptions-only" if args.descriptions_only else "full-update"))
    )
    print(f"StarveJIT Workshop Publisher (v{version})")
    print(f"  App ID:            {args.app_id}")
    print(f"  PublishedFileId:   {args.published_file_id}")
    print(f"  Mode:              {mode_name}")
    print(f"  Steamworks lib:    {steam_api_lib} (ISteamUGC_v016 + ISteamUtils_v010 loaded)")
    if args.descriptions_only:
        print("  Tags:              (unchanged; --descriptions-only preserves existing Workshop tags)")
    else:
        print(f"  Planned tags:      {tags}")
    if not args.tags_only:
        print(f"  Title:             {args.title}")
        if args.descriptions_only:
            print("  Visibility:        (unchanged; --descriptions-only preserves existing visibility)")
        else:
            print(f"  Visibility:        {args.visibility}")
        print("  Descriptions:")
        for steam_lang, dpath, nbytes in localized_sources:
            print(f"    - {steam_lang:10s}: {dpath} ({nbytes}/8000 UTF-8 bytes)")
        if not args.descriptions_only:
            print(f"  Preview:           {preview_file} ({preview_file.stat().st_size} bytes)")
            print(f"  Content dir:       {content_dir}")
    print(f"  Changenote:        {changenote if not args.descriptions_only else '(empty; metadata-only)'}")

    # Warn if a stale local dev copy exists alongside the Steam Workshop subscription.
    for dst_mods in (
        Path("/mnt/data/SteamLibrary/steamapps/common/Don't Starve Together/mods/StarveJIT"),
        Path.home() / ".local/share/Steam/steamapps/common/Don't Starve Together/mods/StarveJIT",
    ):
        if dst_mods.exists():
            print(f"[WARN] Local dev mod folder detected at {dst_mods}; remove it to avoid duplicating workshop-{args.published_file_id} in DST.")

    if args.dry_run:
        if not args.no_verify_live:
            try:
                live = fetch_published_file_details(args.published_file_id)
                live_tags = [t.get("tag", "") for t in live.get("tags", []) if isinstance(t, dict)]
                match_str = "IN SYNC" if f"version:{version}" in live_tags else f"OUT OF SYNC (missing version:{version})"
                print(f"  Live Workshop:     title={live.get('title')!r} visibility={live.get('visibility')} tags={live_tags} [{match_str}]")
            except (urllib.error.URLError, RuntimeError, OSError) as exc:
                print(f"  [WARN] Could not query live Steam Web API during dry-run: {exc}", file=sys.stderr)
        print("[OK] Dry-run complete (no SteamAPI_Init called, zero live mutations).")
        return 0

    result = publish_live(
        lib=lib,
        app_id=args.app_id,
        published_file_id=args.published_file_id,
        title=args.title,
        localized_descriptions=localized_descriptions,
        visibility=None if (args.tags_only or args.descriptions_only) else args.visibility,
        preview_file=None if (args.tags_only or args.descriptions_only) else preview_file,
        content_dir=content_dir,
        tags=tags,
        changenote=changenote,
        tags_only=args.tags_only,
        descriptions_only=args.descriptions_only,
        timeout=args.timeout,
        verify_primary_version=None if (args.no_verify_live or args.descriptions_only) else version,
    )
    completed_summary = (
        "tags-only"
        if args.tags_only
        else ", ".join(lang for lang, _ in localized_descriptions)
    )
    print(
        f"[OK] SubmitItemUpdate succeeded ({completed_summary}): publishedfileid={result.m_nPublishedFileId}, "
        f"legal_agreement_needed={result.m_bUserNeedsToAcceptWorkshopLegalAgreement}"
    )

    if not args.no_verify_live:
        if args.descriptions_only:
            live = fetch_published_file_details(args.published_file_id)
            live_tags = [t.get("tag", "") for t in live.get("tags", []) if isinstance(t, dict)]
            print(f"[OK] Live Steam Web API verified descriptions-only update (existing tags preserved: {live_tags})")
        elif args.tags_only:
            live_tags = verify_live_tags(args.published_file_id, version)
            print(f"[OK] Live Steam Web API verified tags-only update: {live_tags}")
        else:
            live_tags = verify_live_tags(args.published_file_id, version)
            print(f"[OK] Live Steam Web API verified full release tags: {live_tags}")

    print(f"URL: https://steamcommunity.com/sharedfiles/filedetails/?id={args.published_file_id}")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except Exception as exc:
        print(f"[ERROR] {exc}", file=sys.stderr)
        sys.exit(1)
