# Shared by the GitHub and Workshop packagers. Keep symbolized build inputs intact.
check_windows_imports() {
    local file="$1" imports
    imports="$("${WIN64_OBJDUMP:-x86_64-w64-mingw32-objdump}" -p "$file" |
        awk '/DLL Name:/ { print tolower($3) }')" || return 1
    if [[ -z "$imports" ]] || grep -Eq '^(libwinpthread|libgcc_s|libstdc\+\+|libssp|libgomp)[^/]*\.dll$' <<<"$imports"; then
        printf 'Invalid or non-standalone Win64 binary %s\nImports:\n%s\n' "$file" "$imports" >&2
        return 1
    fi
}

check_reporter_markers() {
    # The Windows monitor uses _wgetenv as well as getenv.
    python3 - "$1" <<'PY'
from pathlib import Path
import sys

binary = Path(sys.argv[1]).read_bytes()
sys.exit(b"SJ_TEST_" in binary or "SJ_TEST_".encode("utf-16le") in binary)
PY
}

stage_reporter() {
    local target="$1" version="$2" platform="$3" source_dir exe
    case "$platform" in
        win64) source_dir="${SJ_REPORTER_DIR:-$ROOT_DIR/lib/win64/StarveJIT}"
               exe=StarveJITReporter.exe ;;
        linux) source_dir="${SJ_REPORTER_LINUX_DIR:-$ROOT_DIR/lib/StarveJIT}"
               exe=starvejit-reporter ;;
        *) return 1 ;;
    esac
    if [[ ! -s "$source_dir/dsn.txt" || ! -s "$source_dir/$exe" ||
          ! -s "$source_dir/reporter.version" ||
          "$(sed 's/\r$//' "$source_dir/reporter.version")" != "$version" ]] ||
       ! [[ "$(tr -d '\r' < "$source_dir/dsn.txt")" =~ ^https://[a-zA-Z0-9]+@[a-zA-Z0-9.-]+(:[0-9]{1,5})?/[0-9]+$ ]] ||
       ! check_reporter_markers "$source_dir/$exe"; then
        echo "Invalid $platform reporter for $version. Build the production reporter before packaging." >&2
        return 1
    fi
    mkdir -p "$target/StarveJIT" || return 1
    llvm-strip --strip-all -o "$target/StarveJIT/$exe" "$source_dir/$exe" || return 1
    chmod 755 "$target/StarveJIT/$exe" || return 1
    if [[ "$platform" == win64 ]]; then check_windows_imports "$target/StarveJIT/$exe" || return 1; fi
    install -m 644 "$source_dir"/{dsn.txt,reporter.version} "$target/StarveJIT/"
}

stage_runtime() {
    local win="$1" linux="$2" version="$3"
    mkdir -p "$win" "$linux"

    llvm-strip --strip-all -o "$win/dbghelp.dll" "$WIN64_DLL"
    check_windows_imports "$win/dbghelp.dll"
    llvm-strip --strip-all -o "$linux/libstarvejit.so" "$LINUX_VM_SO"
    llvm-strip --strip-all -o "$linux/libstarvejit_dst.so" "$LINUX_DST_SO"
    python3 "$ROOT_DIR/tools/dst_build/cli.py" check-runtime \
        --so "$linux/libstarvejit_dst.so" --dll "$win/dbghelp.dll"

    stage_reporter "$win" "$version" win64
    stage_reporter "$linux" "$version" linux
}

# A checksum filename alone does not establish ownership of an output tree.
is_package() {
    local dir=$1 kind=$2
    [[ -d "$dir" && ! -L "$dir" && -f "$dir/SHA256SUMS.txt" ]] || return 1
    case "$kind" in
        workshop) [[ -f "$dir/modinfo.lua" && -f "$dir/modmain.lua" ]] &&
                  grep -qE '^[0-9a-f]{64}  bin64/dbghelp\.dll$' "$dir/SHA256SUMS.txt" ;;
        release)  [[ -f "$dir/diagnose_windows.bat" ]] &&
                  grep -qE '^[0-9a-f]{64}  StarveJIT-v[0-9.]+-win64-dst\.zip$' "$dir/SHA256SUMS.txt" ;;
        *) return 1 ;;
    esac
}

# Build beside the destination. Failed staging or signing leaves the previous
# package untouched. Never recursively delete an arbitrary --out directory.
begin_package() {
    PACKAGE_DEST=${OUT_DIR%/}
    local parent
    parent=$(dirname -- "$PACKAGE_DEST")
    mkdir -p -- "$parent"
    if [[ -L "$PACKAGE_DEST" || -e "$PACKAGE_DEST" && ! -d "$PACKAGE_DEST" ]]; then
        echo "Invalid package destination: $PACKAGE_DEST" >&2
        return 1
    fi
    if [[ -d "$PACKAGE_DEST" && -n "$(find "$PACKAGE_DEST" -mindepth 1 -maxdepth 1 -print -quit)" ]] &&
       ! is_package "$PACKAGE_DEST" "$1"; then
        echo "Refusing to replace an unrelated directory: $PACKAGE_DEST" >&2
        return 1
    fi
    STAGE_DIR=$(mktemp -d "$parent/.starvejit-package-XXXXXXXX")
    trap 'rm -rf -- "$STAGE_DIR"' EXIT
    OUT_DIR="$STAGE_DIR/output"
    mkdir "$OUT_DIR"
}

publish_package() {
    if [[ -d "$PACKAGE_DEST" ]]; then
        # An interrupted publish must not let the EXIT trap delete the backup.
        trap - EXIT
        mv -T -- "$PACKAGE_DEST" "$STAGE_DIR/previous"
    fi
    if ! mv -T -- "$OUT_DIR" "$PACKAGE_DEST"; then
        if [[ -d "$STAGE_DIR/previous" ]]; then
            echo "Recovering previous package from $STAGE_DIR/previous" >&2
            mv -T -- "$STAGE_DIR/previous" "$PACKAGE_DEST" || return 1
            trap 'rm -rf -- "$STAGE_DIR"' EXIT
        fi
        return 1
    fi
    trap 'rm -rf -- "$STAGE_DIR"' EXIT
    OUT_DIR=$PACKAGE_DEST
}

# Both package orders use the same ordered list, including staged reporters.
workshop_checksums() (
    cd "$1"
    local files=(
        install.ps1 install_windows.bat uninstall_windows.bat diagnose_windows.bat
        install_linux.sh install_proton.sh uninstall_proton.sh linux64/starvejit-dst-launch
        bin64/dbghelp.dll linux64/libstarvejit.so linux64/libstarvejit_dst.so
        bin64/StarveJIT/{StarveJITReporter.exe,dsn.txt,reporter.version}
        linux64/StarveJIT/{starvejit-reporter,dsn.txt,reporter.version}
        manifest.json
    )
    if [[ -f manifest.json.minisig ]]; then files+=(manifest.json.minisig); fi
    local tmp
    tmp=$(mktemp .checksums-XXXXXXXX)
    sha256sum "${files[@]}" > "$tmp"
    mv -f "$tmp" SHA256SUMS.txt
)
