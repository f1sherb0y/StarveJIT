#!/usr/bin/env python3
"""Offline unit tests for tools/release/publish_workshop.py."""

import contextlib
import ctypes
import importlib.util
import io
from pathlib import Path
import socket
import tempfile
import unittest
from unittest.mock import Mock, patch

REPO_ROOT = Path(__file__).resolve().parents[2]
PUBLISH_SCRIPT = REPO_ROOT / "tools" / "release" / "publish_workshop.py"


def _load_publisher_module():
    spec = importlib.util.spec_from_file_location("publish_workshop_under_test", PUBLISH_SCRIPT)
    assert spec is not None and spec.loader is not None
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def _make_staged_workshop_dir(root: Path, version: str) -> Path:
    content = root / "StarveJIT"
    (content / "bin64" / "StarveJIT").mkdir(parents=True)
    (content / "linux64" / "StarveJIT").mkdir(parents=True)

    (content / "modinfo.lua").write_text(f'name = "StarveJIT"\nversion = "{version}"\n', encoding="utf-8")
    for rel in (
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
        "linux64/libstarvejit.so",
        "linux64/libstarvejit_dst.so",
        "linux64/starvejit-dst-launch",
        "linux64/StarveJIT/starvejit-reporter",
        "linux64/StarveJIT/dsn.txt",
    ):
        (content / rel).write_text("fixture\n", encoding="utf-8")
    for rv in ("bin64/StarveJIT/reporter.version", "linux64/StarveJIT/reporter.version"):
        (content / rv).write_text(f"{version}\n", encoding="utf-8")
    return content


class PublishWorkshopOfflineTests(unittest.TestCase):
    def setUp(self) -> None:
        self.pub = _load_publisher_module()
        self.local_ver = self.pub.parse_modinfo_version(REPO_ROOT / "workshop" / "modinfo.lua")

    @staticmethod
    def _prev_patch_version(ver: str) -> str:
        major, minor, patch_no = (int(x) for x in ver.split("."))
        return f"{major}.{minor}.{max(0, patch_no - 1)}" if patch_no > 0 else f"{major}.{max(0, minor - 1)}.9"

    def _run_fixture(
        self,
        argv: list[str],
        *,
        fail_call: int = 0,
        live_ver: str | None = None,
        agreement_on_call: int = 1,
    ) -> dict:
        if live_ver is None:
            live_ver = self.local_ver

        lib = Mock()
        lib.SteamAPI_Init.return_value = True
        for attr in (
            "SteamAPI_SteamUGC_v016",
            "SteamAPI_SteamUtils_v010",
            "SteamAPI_ISteamUGC_StartItemUpdate",
            "SteamAPI_ISteamUtils_IsAPICallCompleted",
        ):
            getattr(lib, attr).return_value = 1

        langs: list[str] = []
        submitted: list[str] = []
        succeeded: list[str] = []
        vis_calls: list[int] = []
        tag_calls: list[list[str]] = []
        verify_at: list[int] = []

        def on_lang(_, _handle, raw):
            langs.append(raw.decode("ascii"))
            return True

        def on_vis(_, _handle, val):
            vis_calls.append(val)
            return True

        def on_tags(_, _handle, ptr):
            arr = ptr._obj
            tag_calls.append([arr.m_ppStrings[i].decode("utf-8") for i in range(arr.m_nNumStrings)])
            return True

        def on_submit(*_args):
            submitted.append(langs[-1] if langs else "tags")
            return len(submitted)

        def on_result(_utils, call_id, out_ptr, *_args):
            res = out_ptr._obj
            res.m_nPublishedFileId = self.pub.DEFAULT_PUBLISHED_FILE_ID
            res.m_eResult = 2 if call_id == fail_call else 1
            res.m_bUserNeedsToAcceptWorkshopLegalAgreement = call_id == agreement_on_call
            if call_id != fail_call:
                succeeded.append(submitted[call_id - 1])
            return True

        lib.SteamAPI_ISteamUGC_SetItemUpdateLanguage.side_effect = on_lang
        lib.SteamAPI_ISteamUGC_SetItemVisibility.side_effect = on_vis
        lib.SteamAPI_ISteamUGC_SetItemTags.side_effect = on_tags
        lib.SteamAPI_ISteamUGC_SubmitItemUpdate.side_effect = on_submit
        lib.SteamAPI_ISteamUtils_GetAPICallResult.side_effect = on_result

        def fake_fetch(_pfid, timeout=20):
            _ = timeout
            verify_at.append(len(submitted))
            effective_tags = tag_calls[-1] if tag_calls else self.pub.build_tags(live_ver)
            return {
                "result": 1,
                "title": "StarveJIT",
                "visibility": 2,
                "tags": [{"tag": t} for t in effective_tags],
            }

        with tempfile.TemporaryDirectory() as td:
            staged = _make_staged_workshop_dir(Path(td), self.local_ver)
            full_argv = [*argv]
            if "--tags-only" not in full_argv and "--descriptions-only" not in full_argv and "--content-dir" not in full_argv:
                full_argv.extend(["--content-dir", str(staged)])

            out = io.StringIO()
            err_exc: Exception | None = None
            with (
                patch.object(socket, "create_connection", side_effect=AssertionError("Network access blocked")),
                patch.object(ctypes, "CDLL", side_effect=AssertionError("Native CDLL load blocked")),
                patch.object(self.pub, "resolve_steam_api_lib", return_value=Path("/offline/mock_libsteam_api.so")),
                patch.object(self.pub, "load_steamworks_bindings", return_value=lib),
                patch.object(self.pub, "fetch_published_file_details", side_effect=fake_fetch),
                contextlib.redirect_stdout(out),
            ):
                try:
                    rc = self.pub.main(full_argv)
                except Exception as exc:  # noqa: BLE001
                    rc = -1
                    err_exc = exc

        return {
            "rc": rc,
            "exc": err_exc,
            "stdout": out.getvalue(),
            "content_uploads": lib.SteamAPI_ISteamUGC_SetItemContent.call_count,
            "preview_uploads": lib.SteamAPI_ISteamUGC_SetItemPreview.call_count,
            "vis_calls": vis_calls,
            "tag_calls": tag_calls,
            "submitted": submitted,
            "succeeded": succeeded,
            "verify_at": verify_at,
            "shutdown_calls": lib.SteamAPI_Shutdown.call_count,
        }

    def test_descriptions_only_preserves_visibility_and_older_live_version_tag(self) -> None:
        older_live = self._prev_patch_version(self.local_ver)
        res = self._run_fixture(["--descriptions-only", "--visibility", "0"], live_ver=older_live)
        self.assertEqual(res["rc"], 0, msg=res["stdout"])
        self.assertIsNone(res["exc"])
        self.assertEqual(res["content_uploads"], 0)
        self.assertEqual(res["preview_uploads"], 0)
        self.assertEqual(res["vis_calls"], [])
        self.assertEqual(res["tag_calls"], [])
        self.assertEqual(res["succeeded"], ["english", "schinese", "tchinese", "koreana"])
        self.assertEqual(res["verify_at"], [4])
        self.assertIn("legal_agreement_needed=True", res["stdout"])
        self.assertIn("verified descriptions-only update", res["stdout"])
        self.assertIn(f"version:{older_live}", res["stdout"])
        self.assertEqual(res["shutdown_calls"], 1)

    def test_tags_only_omits_visibility_and_updates_tags_once(self) -> None:
        res = self._run_fixture(["--tags-only", "--visibility", "2"])
        self.assertEqual(res["rc"], 0, msg=res["stdout"])
        self.assertIsNone(res["exc"])
        self.assertEqual(res["content_uploads"], 0)
        self.assertEqual(res["preview_uploads"], 0)
        self.assertEqual(res["vis_calls"], [])
        self.assertEqual(res["tag_calls"], [self.pub.build_tags(self.local_ver)])
        self.assertEqual(res["succeeded"], ["tags"])
        self.assertEqual(res["verify_at"], [1])
        self.assertIn("legal_agreement_needed=True", res["stdout"])
        self.assertIn("verified tags-only update", res["stdout"])

    def test_full_release_sets_selected_visibility_once_and_preserves_agreement_flag(self) -> None:
        res = self._run_fixture(["--visibility", "2"], agreement_on_call=1)
        self.assertEqual(res["rc"], 0, msg=res["stdout"])
        self.assertIsNone(res["exc"])
        self.assertEqual(res["content_uploads"], 1)
        self.assertEqual(res["preview_uploads"], 1)
        self.assertEqual(res["vis_calls"], [2])
        self.assertEqual(res["tag_calls"], [self.pub.build_tags(self.local_ver)])
        self.assertEqual(res["succeeded"], ["english", "schinese", "tchinese", "koreana"])
        self.assertEqual(res["verify_at"], [4])
        self.assertIn("legal_agreement_needed=True", res["stdout"])
        self.assertIn("verified full release tags", res["stdout"])

    def test_second_language_failure_reports_partial_state_and_verifies_primary_tags(self) -> None:
        res = self._run_fixture([], fail_call=2, agreement_on_call=1)
        self.assertIsNotNone(res["exc"])
        exc = res["exc"]
        self.assertIsInstance(exc, self.pub.WorkshopPublishError)
        self.assertEqual(exc.completed_languages, ["english"])
        self.assertEqual(exc.failed_language, "schinese")
        self.assertEqual(exc.pending_languages, ["schinese", "tchinese", "koreana"])
        self.assertTrue(exc.content_uploaded)
        self.assertTrue(exc.tags_updated)
        self.assertTrue(exc.legal_agreement_needed)
        self.assertEqual(exc.verified_live_tags, self.pub.build_tags(self.local_ver))
        self.assertEqual(res["verify_at"], [2])
        msg = str(exc)
        self.assertIn("completed_languages=['english']", msg)
        self.assertIn("pending_languages=['schinese', 'tchinese', 'koreana']", msg)
        self.assertIn("legal_agreement_needed=True", msg)
        self.assertIn("--descriptions-only", msg)
        self.assertEqual(res["shutdown_calls"], 1)

    def test_primary_failure_advises_checking_remote_state_before_reupload(self) -> None:
        res = self._run_fixture([], fail_call=1)
        self.assertIsNotNone(res["exc"])
        exc = res["exc"]
        self.assertIsInstance(exc, self.pub.WorkshopPublishError)
        self.assertEqual(exc.completed_languages, [])
        self.assertEqual(exc.failed_language, "english")
        self.assertEqual(exc.pending_languages, ["english", "schinese", "tchinese", "koreana"])
        self.assertFalse(exc.content_uploaded)
        self.assertIn("--dry-run", str(exc))


if __name__ == "__main__":
    unittest.main()
