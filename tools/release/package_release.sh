#!/usr/bin/env bash
# Package StarveJIT GitHub Release archives + SHA256SUMS.txt.
#
# Usage:
#   tools/release/package_release.sh [VERSION] [--pgo-dir DIR] [--out DIR] [--workshop-dir DIR]
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/../.." && pwd)"

VERSION="v$(awk -F'"' '/^version = / {print $2; exit}' "$ROOT_DIR/workshop/modinfo.lua")"
if [[ -z "${VERSION#v}" ]]; then
    echo "Error: failed to parse version from $ROOT_DIR/workshop/modinfo.lua" >&2
    exit 1
fi
DST_BUILD="$(python3 -c 'import json,sys; cfg=json.load(open(sys.argv[1])); print(", ".join([cfg["active_build"], *cfg["compatibility_builds"]]))' "$ROOT_DIR/dst/builds/active_build.json")"
if [[ -z "$DST_BUILD" ]]; then
    echo "Error: failed to parse active_build from $ROOT_DIR/dst/builds/active_build.json" >&2
    exit 1
fi
PGO_DIR=""
OUT_DIR=""

if [[ $# -gt 0 && "$1" != --* ]]; then
    VERSION="v${1#v}"
    shift
fi

if [[ ! "${VERSION#v}" =~ ^(0|[1-9][0-9]{0,8})(\.(0|[1-9][0-9]{0,8})){2}$ ]]; then
    echo "Invalid release version" >&2
    exit 2
fi
WS_SYNC_DIR="$ROOT_DIR/dist/workshop/$VERSION/StarveJIT"
while [[ $# -gt 0 ]]; do
    case "$1" in
        --pgo-dir) PGO_DIR="$2"; shift 2 ;;
        --out)     OUT_DIR="$2"; shift 2 ;;
        --workshop-dir) WS_SYNC_DIR="$2"; shift 2 ;;
        -h|--help)
            sed -n '2,6p' "$0"
            exit 0
            ;;
        *)
            echo "Unknown option: $1" >&2
            exit 2
            ;;
    esac
done

if [[ -z "$PGO_DIR" && -s "$ROOT_DIR/pgo_out/StarveJIT/reporter.version" && -f "$ROOT_DIR/pgo_out/libstarvejit_dst.so" ]]; then
    if [[ "$(tr -d '\r\n' < "$ROOT_DIR/pgo_out/StarveJIT/reporter.version")" == "${VERSION#v}" ]]; then
        PGO_DIR="$ROOT_DIR/pgo_out"
    else
        echo "[package_release] Skipping stale $ROOT_DIR/pgo_out (reporter.version != ${VERSION#v})"
    fi
fi

if [[ -z "$OUT_DIR" ]]; then
    OUT_DIR="$ROOT_DIR/dist/release/$VERSION"
fi

# Resolve Linux binaries (prefer PGO+LTO artifacts when present)
if [[ -n "$PGO_DIR" ]]; then
    SJ_REPORTER_LINUX_DIR="${SJ_REPORTER_LINUX_DIR:-$PGO_DIR/StarveJIT}"
    LINUX_VM_SO="$PGO_DIR/libstarvejit.so"
    LINUX_DST_SO="$PGO_DIR/libstarvejit_dst.so"
    LINUX_BIN="$PGO_DIR/starvejit"
    echo "[package_release] Using Linux PGO/LTO binaries from $PGO_DIR"
else
    LINUX_VM_SO="$ROOT_DIR/lib/libstarvejit.so"
    LINUX_DST_SO="$ROOT_DIR/lib/libstarvejit_dst.so"
    LINUX_BIN="$ROOT_DIR/bin/starvejit"
    echo "[package_release] Using standard Linux binaries from $ROOT_DIR/lib and $ROOT_DIR/bin"
fi

WIN64_DLL="$ROOT_DIR/lib/win64/dbghelp.dll"
source "$SCRIPT_DIR/stage_reporter.sh"
WIN64_EXE="$ROOT_DIR/bin/starvejit.exe"
check_windows_imports "$WIN64_EXE"

for req in "$LINUX_VM_SO" "$LINUX_DST_SO" "$LINUX_BIN" "$WIN64_DLL" "$WIN64_EXE"; do
    if [[ ! -f "$req" ]]; then
        echo "Error: required binary missing: $req" >&2
        echo "Run 'make dst && make dst-win64' (or tools/release/build_pgo.sh) first." >&2
        exit 1
    fi
done

begin_package release

# Stable order, owner, permissions and timestamps keep the signed archive
# hashes independent of the packaging host and invocation order.
package_zip() {
    python3 - "$STAGE_DIR" "$1" "$OUT_DIR/$1.zip" <<'PYZIP'
from pathlib import Path
import sys, zipfile
base, folder, output = sys.argv[1:]
with zipfile.ZipFile(output, "w") as zf:
    for path in sorted((Path(base) / folder).rglob("*")):
        if path.is_file():
            entry = zipfile.ZipInfo(path.relative_to(base).as_posix())
            entry.external_attr = (0o100755 if path.suffix == ".sh" else 0o100644) << 16
            zf.writestr(entry, path.read_bytes(), compress_type=zipfile.ZIP_DEFLATED, compresslevel=9)
PYZIP
}
package_tar() {
    tar --sort=name --mtime=@0 --owner=0 --group=0 --numeric-owner --format=ustar \
        --mode='u+rwX,go+rX,go-w' -C "$STAGE_DIR" -cf - "$1" | gzip -n > "$OUT_DIR/$1.tar.gz"
}

W_NAME="StarveJIT-${VERSION}-win64-dst"
W_DIR="$STAGE_DIR/$W_NAME"
L_NAME="StarveJIT-${VERSION}-linux-x64-dst-server"
L_DIR="$STAGE_DIR/$L_NAME"
stage_runtime "$W_DIR" "$L_DIR" "${VERSION#v}"


# 1. Windows x64 DST Client + Hosted/Dedicated Server + Proton bundle (.zip)
cp -f "$ROOT_DIR/tools/install.ps1" "$W_DIR/install.ps1"
install -m 755 "$ROOT_DIR/tools/install.sh" "$W_DIR/install_linux.sh"
cp -f "$ROOT_DIR/dst/scripts/starvejit-dst-win64-install.bat" "$W_DIR/install_windows.bat"
cp -f "$ROOT_DIR/dst/scripts/starvejit-dst-win64-uninstall.bat" "$W_DIR/uninstall_windows.bat"
# Keep the direct download and bundled copy identical.
cp -f "$ROOT_DIR/dst/scripts/starvejit-dst-win64-diagnose.bat" "$OUT_DIR/diagnose_windows.bat"
cp -f "$OUT_DIR/diagnose_windows.bat" "$W_DIR/diagnose_windows.bat"
cp -f "$ROOT_DIR/dst/scripts/starvejit-dst-win64-install" "$W_DIR/install_proton.sh"
cp -f "$ROOT_DIR/dst/scripts/starvejit-dst-win64-uninstall" "$W_DIR/uninstall_proton.sh"
chmod +x "$W_DIR/install_proton.sh" "$W_DIR/uninstall_proton.sh"
cat > "$W_DIR/README.txt" <<EOF
StarveJIT ${VERSION} — Windows & Proton Installation Guide / 安装说明
========================================================================

[中文说明]
本安装包适用于《饥荒联机版》（Build ${DST_BUILD}，64位）客户端与自建房：

1. Windows 客户端 / 自建房 / 专用服：
   - 安装：双击运行 install_windows.bat（支持自动识别自定义 Steam 库，专服目录可直接拖到 install_windows.bat 上）
   - 卸载：由脚本安装时请双击运行 uninstall_windows.bat 以恢复原备份 DLL 并保留无关文件
   - 安装或启动失败时，可双击 diagnose_windows.bat。它会自动向 Sentry 上传系统信息和日志，可能包含个人信息。上传成功后，请分享诊断编号。仅在本地保存报告请运行 diagnose_windows.bat --no-upload。
   - 纯手动方式：先备份目标 bin64\\ 中已有的 dbghelp.dll（如有），再复制本目录的 dbghelp.dll 及 StarveJIT/ 下的三个上报文件；手动移除时仅删除当初复制的文件并恢复备份（切勿盲目删除其他无关文件）

2. Linux / Steam Deck (Proton) 客户端：
   - 需要 Bash 和 Python 3.8+。先用 Proton 启动游戏一次并退出。
   - 运行 bash install_proton.sh 安装或更新，运行 bash uninstall_proton.sh 卸载。
   - 加 --dry-run 只预览路径，或用 --dst-dir "游戏目录" --compat-dir "库目录/steamapps/compatdata/322330" 手动指定。

------------------------------------------------------------------------

[English]
This archive targets Don't Starve Together (builds ${DST_BUILD}, 64-bit):

1. Windows Client / Self-Hosted / Dedicated Server:
   - Install:   Double-click install_windows.bat (auto-detects custom Steam libraries; drag a Dedicated Server folder onto it to target a server)
   - Uninstall: If installed via script, run uninstall_windows.bat so any backed-up DLL is restored and unrelated files are kept
   - If installation or startup fails, double-click diagnose_windows.bat. It uploads system details and logs to Sentry automatically. These may contain personal data. Share the Report ID after a successful upload. To save a local report only, run diagnose_windows.bat --no-upload.
   - Manual:    Back up any pre-existing <DST>\\bin64\\dbghelp.dll first, then copy dbghelp.dll and the three reporter files in StarveJIT/ into <DST>\\bin64\\; to remove a manual copy, delete only the files you copied and restore any backup (keep unrelated files)

2. Linux / Steam Deck (Proton):
   - Requires Bash and Python 3.8+. Start DST once with Proton, then quit.
   - Run bash install_proton.sh to install or update and bash uninstall_proton.sh to remove.
   - Add --dry-run to preview paths or --dst-dir "game directory" --compat-dir "library/steamapps/compatdata/322330" to select them.

GitHub: https://github.com/f1sherb0y/StarveJIT
License: MIT
EOF
cat >> "$W_DIR/README.txt" <<EOF

默认开启故障上报，包含真实日志、Lua 局部变量、运行数据及崩溃现场，可能包含个人信息。
Crash reporting is enabled by default. Logs, Lua locals, runtime data and Windows minidumps can contain private information.
关闭 / Disable: bin64/StarveJIT/StarveJITReporter.exe --disable
仅本进程关闭 / Disable for this process: STARVEJIT_REPORTS=0
https://github.com/f1sherb0y/StarveJIT/blob/main/docs/windows-crash-reporting.md
EOF
cp -f "$ROOT_DIR/LICENSE" "$W_DIR/LICENSE"

package_zip "$W_NAME"

# 2. Linux x64 DST Dedicated Server bundle (.tar.gz)
install -m 755 "$ROOT_DIR/tools/install.sh" "$L_DIR/install_linux.sh"
cp -f "$ROOT_DIR/dst/scripts/starvejit-dst-launch" "$L_DIR/starvejit-dst-launch"
chmod +x "$L_DIR/starvejit-dst-launch"
cat > "$L_DIR/README.txt" <<EOF
StarveJIT ${VERSION} — Linux x64 Dedicated Server Guide / 专用服安装说明
========================================================================

[中文说明]
Linux x86-64《饥荒联机版》专用服务器（Build ${DST_BUILD}，64位）：
- 运行 bash install_linux.sh --server 安装到 ~/.local/share/StarveJIT，卸载时加 --uninstall。SteamCMD 可加 --server-dir "专服目录"。
- 使用封装脚本启动：./starvejit-dst-launch "<服务器可执行文件路径>" -cluster Cluster_1 -shard Master
- 或设置环境变量：LD_PRELOAD="<本目录>/libstarvejit_dst.so" ./dontstarve_dedicated_server_nullrenderer_x64 ...
- 卸载：移除上述启动前缀即可恢复原版。

------------------------------------------------------------------------

[English]
Linux x86-64 Don't Starve Together Dedicated Server (builds ${DST_BUILD}, 64-bit):
- Run bash install_linux.sh --server to install in ~/.local/share/StarveJIT. Add --uninstall to remove. For SteamCMD use --server-dir "server directory".
- Wrapper:    ./starvejit-dst-launch "<path-to-server-bin>" -cluster Cluster_1 -shard Master
- LD_PRELOAD: LD_PRELOAD="<this-dir>/libstarvejit_dst.so" ./dontstarve_dedicated_server_nullrenderer_x64 ...
- Uninstall:  Remove the wrapper / LD_PRELOAD prefix.

GitHub: https://github.com/f1sherb0y/StarveJIT
License: MIT
EOF
cat >> "$L_DIR/README.txt" <<EOF

默认开启故障上报，包含真实日志、Lua 局部变量、运行数据及崩溃现场，可能包含个人信息。
Crash reporting is enabled by default. Logs, Lua locals, runtime data and Linux backtraces and hang stacks can contain private information.
关闭 / Disable: StarveJIT/starvejit-reporter --disable
仅本进程关闭 / Disable for this process: STARVEJIT_REPORTS=0
https://github.com/f1sherb0y/StarveJIT/blob/main/docs/windows-crash-reporting.md
EOF
cp -f "$ROOT_DIR/LICENSE" "$L_DIR/LICENSE"
package_tar "$L_NAME"

# 3. Linux x64 Standalone CLI + Profiler tools (.tar.gz)
T_NAME="StarveJIT-${VERSION}-linux-x64-tools"
T_DIR="$STAGE_DIR/$T_NAME"
mkdir -p "$T_DIR/bin" "$T_DIR/lib" "$T_DIR/tools"
cp -f "$LINUX_BIN" "$T_DIR/bin/starvejit"
cp -f "$ROOT_DIR/tools/starvejit-prof" "$T_DIR/bin/starvejit-prof"
chmod +x "$T_DIR/bin/starvejit" "$T_DIR/bin/starvejit-prof"
cp -f "$ROOT_DIR/tools/sjprof.py" "$T_DIR/tools/sjprof.py"
chmod +x "$T_DIR/tools/sjprof.py"
cp -R "$ROOT_DIR/tools/sjprof_lib" "$T_DIR/tools/sjprof_lib"
find "$T_DIR/tools/sjprof_lib" -type d -name '__pycache__' -prune -exec rm -rf {} +
find "$T_DIR/tools/sjprof_lib" -type f -name '*.py[co]' -delete
cp -f "$L_DIR/libstarvejit.so" "$T_DIR/lib/libstarvejit.so"
cp -f "$ROOT_DIR/LICENSE" "$T_DIR/LICENSE"
package_tar "$T_NAME"

# 4. Windows x64 Standalone CLI (.zip)
WS_NAME="StarveJIT-${VERSION}-win64-standalone"
WS_DIR="$STAGE_DIR/$WS_NAME"
mkdir -p "$WS_DIR"
cp -f "$WIN64_EXE" "$WS_DIR/starvejit.exe"
cp -f "$ROOT_DIR/LICENSE" "$WS_DIR/LICENSE"
package_zip "$WS_NAME"

# 5. Signed Auto-Updater manifest.json (+ manifest.json.minisig) & SHA256SUMS.txt
python3 "$SCRIPT_DIR/updater_manifest.py" generate \
    --version "${VERSION#v}" \
    --release-dir "$OUT_DIR" \
    --out "$OUT_DIR/manifest.json"
VERIFY_ARGS=()
if [[ ! -f "$OUT_DIR/manifest.json.minisig" ]]; then VERIFY_ARGS+=(--unsigned); fi
python3 "$SCRIPT_DIR/updater_manifest.py" verify "$OUT_DIR/manifest.json" --release-dir "$OUT_DIR" "${VERIFY_ARGS[@]}"

RELEASE_SUM_FILES=(
    diagnose_windows.bat
    "${W_NAME}.zip"
    "${L_NAME}.tar.gz"
    "${T_NAME}.tar.gz"
    "${WS_NAME}.zip"
    manifest.json
)
if [[ -f "$OUT_DIR/manifest.json.minisig" ]]; then
    RELEASE_SUM_FILES+=(manifest.json.minisig)
fi
(
    cd "$OUT_DIR"
    sha256sum "${RELEASE_SUM_FILES[@]}" > SHA256SUMS.txt
)

publish_package
if [[ -d "$WS_SYNC_DIR" ]]; then
    if ! is_package "$WS_SYNC_DIR" workshop ||
       ! python3 "$SCRIPT_DIR/updater_manifest.py" verify "$OUT_DIR/manifest.json" \
            --unsigned --workshop-dir "$WS_SYNC_DIR"; then
        echo "[package_release] Skipping incomplete or stale Workshop package at $WS_SYNC_DIR" >&2
    elif [[ -f "$WS_SYNC_DIR/manifest.json.minisig" && ! -f "$OUT_DIR/manifest.json.minisig" ]]; then
        echo "[package_release] Keeping the signed Workshop manifest until the release is signed." >&2
    else
        # Prepare all three files together. A failed copy or checksum pass
        # must leave the current Workshop manifest/signature pair intact.
        (
            release=$OUT_DIR
            OUT_DIR=$WS_SYNC_DIR
            begin_package workshop
            cp -a -- "$WS_SYNC_DIR/." "$OUT_DIR/"
            install -m 644 "$release/manifest.json" "$OUT_DIR/manifest.json"
            if [[ -f "$release/manifest.json.minisig" ]]; then
                install -m 644 "$release/manifest.json.minisig" "$OUT_DIR/manifest.json.minisig"
            fi
            workshop_checksums "$OUT_DIR"
            publish_package
        )
        echo "[package_release] Synced manifest.json* to $WS_SYNC_DIR"
    fi
fi

echo "[package_release] Release artifacts ready in $OUT_DIR:"
ls -lh "$OUT_DIR"
echo ""
cat "$OUT_DIR/SHA256SUMS.txt"
