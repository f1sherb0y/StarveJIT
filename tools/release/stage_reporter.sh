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
          "$(tr -d '\r\n' < "$source_dir/reporter.version")" != "$version" ]] ||
       ! [[ "$(tr -d '\r' < "$source_dir/dsn.txt")" =~ ^https://[a-zA-Z0-9]+@[a-zA-Z0-9.-]+(:[0-9]{1,5})?/[0-9]+$ ]] ||
       grep -aq 'SJ_TEST_SOCKET\|SJ_TEST_LOCALAPPDATA' "$source_dir/$exe"; then
        echo "Invalid $platform reporter for $version. Build the production reporter before packaging." >&2
        return 1
    fi
    mkdir -p "$target/StarveJIT"
    llvm-strip --strip-all -o "$target/StarveJIT/$exe" "$source_dir/$exe"
    chmod 755 "$target/StarveJIT/$exe"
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
