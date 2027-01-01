#!/usr/bin/env bash
# Stage a clean Steam Workshop mod folder bundling the companion Lua mod,
# native binaries (Win64 dbghelp.dll + Linux Dedicated Server .so), and
# one-click install/uninstall scripts.
#
# Usage:
#   tools/release/package_workshop.sh [--pgo-dir DIR] [--out DIR] [--release-dir DIR]
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/../.." && pwd)"

VERSION="$(awk -F'"' '/^version = / {print $2; exit}' "$ROOT_DIR/workshop/modinfo.lua")"
if [[ ! "$VERSION" =~ ^(0|[1-9][0-9]{0,8})(\.(0|[1-9][0-9]{0,8})){2}$ ]]; then
    echo "Error: failed to parse version from $ROOT_DIR/workshop/modinfo.lua" >&2
    exit 1
fi

PGO_DIR=""
RELEASE_DIR="$ROOT_DIR/dist/release/v$VERSION"
OUT_DIR="$ROOT_DIR/dist/workshop/v${VERSION}/StarveJIT"

while [[ $# -gt 0 ]]; do
    case "$1" in
        --pgo-dir) PGO_DIR="$2"; shift 2 ;;
        --out)     OUT_DIR="$2"; shift 2 ;;
        --release-dir) RELEASE_DIR="$2"; shift 2 ;;
        -h|--help)
            sed -n '2,8p' "$0"
            exit 0
            ;;
        *)
            echo "Unknown option: $1" >&2
            exit 2
            ;;
    esac
done

if [[ -z "$PGO_DIR" && -s "$ROOT_DIR/pgo_out/StarveJIT/reporter.version" && -f "$ROOT_DIR/pgo_out/libstarvejit_dst.so" ]]; then
    if [[ "$(tr -d '\r\n' < "$ROOT_DIR/pgo_out/StarveJIT/reporter.version")" == "$VERSION" ]]; then
        PGO_DIR="$ROOT_DIR/pgo_out"
    else
        echo "[package_workshop] Skipping stale $ROOT_DIR/pgo_out (reporter.version != $VERSION)"
    fi
fi

if [[ -n "$PGO_DIR" ]]; then
    SJ_REPORTER_LINUX_DIR="${SJ_REPORTER_LINUX_DIR:-$PGO_DIR/StarveJIT}"
    LINUX_VM_SO="$PGO_DIR/libstarvejit.so"
    LINUX_DST_SO="$PGO_DIR/libstarvejit_dst.so"
    echo "[package_workshop] Using Linux PGO/LTO binaries from $PGO_DIR"
else
    LINUX_VM_SO="$ROOT_DIR/lib/libstarvejit.so"
    LINUX_DST_SO="$ROOT_DIR/lib/libstarvejit_dst.so"
    echo "[package_workshop] Using standard Linux binaries from $ROOT_DIR/lib"
fi

WIN64_DLL="$ROOT_DIR/lib/win64/dbghelp.dll"
source "$SCRIPT_DIR/stage_reporter.sh"

for req in "$WIN64_DLL" "$LINUX_VM_SO" "$LINUX_DST_SO"; do
    if [[ ! -f "$req" ]]; then
        echo "Error: required binary missing: $req" >&2
        echo "Run 'make dst && make dst-win64' (or tools/release/build_pgo.sh) first." >&2
        exit 1
    fi
done

begin_package workshop
stage_runtime "$OUT_DIR/bin64" "$OUT_DIR/linux64" "$VERSION"

# Mod Lua entrypoints & metadata
cp -f "$ROOT_DIR/workshop/modinfo.lua" "$OUT_DIR/modinfo.lua"
cp -f "$ROOT_DIR/workshop/modinfo_chs.lua" "$OUT_DIR/modinfo_chs.lua"
cp -f "$ROOT_DIR/workshop/modinfo_cht.lua" "$OUT_DIR/modinfo_cht.lua"
cp -f "$ROOT_DIR/workshop/modmain.lua" "$OUT_DIR/modmain.lua"
cp -f "$ROOT_DIR/workshop/README.txt" "$OUT_DIR/README.txt"
cp -f "$ROOT_DIR/LICENSE" "$OUT_DIR/LICENSE"

# Optional icon (once drawn & converted to KTEX)
if [[ -f "$ROOT_DIR/workshop/modicon.tex" && -f "$ROOT_DIR/workshop/modicon.xml" ]]; then
    cp -f "$ROOT_DIR/workshop/modicon.tex" "$OUT_DIR/modicon.tex"
    cp -f "$ROOT_DIR/workshop/modicon.xml" "$OUT_DIR/modicon.xml"
else
    echo "[package_workshop] Note: workshop/modicon.tex + modicon.xml not present yet (icon will use DST default until added)."
fi

# Native Windows & Proton installers
cp -f "$ROOT_DIR/tools/install.ps1" "$OUT_DIR/install.ps1"
install -m 755 "$ROOT_DIR/tools/install.sh" "$OUT_DIR/install_linux.sh"
cp -f "$ROOT_DIR/dst/scripts/starvejit-dst-win64-install.bat" "$OUT_DIR/install_windows.bat"
cp -f "$ROOT_DIR/dst/scripts/starvejit-dst-win64-uninstall.bat" "$OUT_DIR/uninstall_windows.bat"
cp -f "$ROOT_DIR/dst/scripts/starvejit-dst-win64-diagnose.bat" "$OUT_DIR/diagnose_windows.bat"
cp -f "$ROOT_DIR/dst/scripts/starvejit-dst-win64-install" "$OUT_DIR/install_proton.sh"
cp -f "$ROOT_DIR/dst/scripts/starvejit-dst-win64-uninstall" "$OUT_DIR/uninstall_proton.sh"
chmod +x "$OUT_DIR/install_proton.sh" "$OUT_DIR/uninstall_proton.sh"

# Linux x64 Dedicated Server launcher
cp -f "$ROOT_DIR/dst/scripts/starvejit-dst-launch" "$OUT_DIR/linux64/starvejit-dst-launch"
chmod +x "$OUT_DIR/linux64/starvejit-dst-launch"

# Signed Auto-Updater manifest.json (+ manifest.json.minisig, reusing dist/release/v$VERSION archive hashes when present)
MANIFEST_ARGS=(
    generate
    --version "$VERSION"
    --workshop-dir "$OUT_DIR"
    --out "$OUT_DIR/manifest.json"
)
MANIFEST_ARGS+=(--optional-release-dir "$RELEASE_DIR")
python3 "$SCRIPT_DIR/updater_manifest.py" "${MANIFEST_ARGS[@]}"
VERIFY_ARGS=()
if [[ ! -f "$OUT_DIR/manifest.json.minisig" ]]; then VERIFY_ARGS+=(--unsigned); fi
python3 "$SCRIPT_DIR/updater_manifest.py" verify "$OUT_DIR/manifest.json" --workshop-dir "$OUT_DIR" "${VERIFY_ARGS[@]}"
workshop_checksums "$OUT_DIR"
publish_package

echo "[package_workshop] Workshop mod staged at $OUT_DIR:"
find "$OUT_DIR" -maxdepth 2 -type f | sort
echo ""
cat "$OUT_DIR/SHA256SUMS.txt"
