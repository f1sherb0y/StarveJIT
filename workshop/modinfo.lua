-- StarveJIT Steam Workshop Companion Mod
-- modinfo.lua runs in a restricted sandbox (only `locale` is available).
-- Locale codes: zh / zhr = Simplified Chinese, zht = Traditional Chinese, ko = Korean.
local LANG = (locale == "zh" or locale == "zhr") and 2
    or locale == "zht" and 3
    or locale == "ko" and 4
    or 1

local function T(en, zh, zht, ko)
    if LANG == 2 then return zh end
    if LANG == 3 then return zht end
    if LANG == 4 then return ko end
    return en
end

name = "StarveJIT"
author = "f1sherb0y"
version = "1.0.0"
forumthread = ""
api_version = 10

dst_compatible = true
dont_starve_compatible = false
reign_of_giants_compatible = false
shipwrecked_compatible = false

-- Client-only companion mod: loads on the Main Menu and in any world/server
-- (including self-hosted worlds) without forcing teammates or servers to subscribe.
client_only_mod = true
all_clients_require_mod = false

icon_atlas = "modicon.xml"
icon = "modicon.tex"

description = T([[
StarveJIT v1.0.0 — JIT-accelerated Lua 5.1 engine & native C++ optimization layer for Don't Starve Together (Build 765779, 64-bit).

Highlights:
- High-speed LuaJIT 2.1-based engine with full PUC-Rio Lua 5.1 parity (compatible with vanilla scripts, heavy modpacks, and encrypted/obfuscated .luac mods)
- Non-destructive proxy DLL (Windows / Proton) automatically accelerates BOTH the Client and Client-Hosted Worlds (Master + Caves), plus Linux Dedicated Server LD_PRELOAD support, with 250+ native C++ engine optimizations
- Strict build verification: automatically bypasses safely when DST updates, never modifies game files or breaks saves
- Built-in low-overhead native profiler (starvejit.profiler)

Easy 1-Step Native Setup (No folder hunting!):
1. Enable this mod in Client Mods and click the "StarveJIT" badge in the bottom-right of the Main Menu -> "Download Installer"
2. Extract the zip and double-click install_windows.bat (Linux/Steam Deck: ./install_proton.sh)
3. Restart Don't Starve Together (64-bit) — done!

Open-source (MIT): https://github.com/f1sherb0y/StarveJIT
]], [[
StarveJIT v1.0.0 —— 专为《饥荒联机版》（Build 765779，64位）打造的 Lua 5.1 JIT 加速引擎与 C++ 底层优化层。

核心特性：
- 基于 LuaJIT 2.1 深度定制，完整兼容原版 Lua 5.1 语义、大型模组包及各类加密/混淆 .luac 模组
- 无侵入式代理 DLL（Windows / Proton）安装一次即可同时加速客户端与自建房（地上+洞穴），另附 Linux 专用服 LD_PRELOAD，内置 250+ 项原生 C++ 引擎热路径优化
- 严格版本校验：游戏更新不匹配时自动安全跳过回落原版，不修改游戏本体文件，存档完全互通
- 内置低开销原生性能分析器（starvejit.profiler）

极简一步安装（无需自己找 Steam 文件夹）：
1. 在客户端模组中启用本模组，点击主菜单右下角「StarveJIT」角标 →「下载安装包」
2. 解压下载的压缩包，双击运行 install_windows.bat（Linux / Steam Deck 运行 ./install_proton.sh）
3. 重启 64 位《饥荒联机版》即自动生效！

开源仓库（MIT）：https://github.com/f1sherb0y/StarveJIT
]], [[
StarveJIT v1.0.0 —— 專為《饑荒聯機版》（Build 765779，64位元）打造的 Lua 5.1 JIT 加速引擎與 C++ 底層最佳化層。

核心特性：
- 基於 LuaJIT 2.1 深度客製，完整相容原版 Lua 5.1 語意、大型模組包與各類加密/混淆 .luac 模組
- 無侵入式代理 DLL（Windows / Proton）安裝一次即可同時加速用戶端與自建房（地上+洞穴），另附 Linux 專用伺服器 LD_PRELOAD，內建 250+ 項原生 C++ 引擎熱路徑最佳化
- 嚴格版本校驗：遊戲更新不符時自動安全跳過並回退原版，不修改遊戲本體檔案，存檔完全互通
- 內建低開銷原生效能分析器（starvejit.profiler）

極簡一步安裝（無須自己尋找 Steam 資料夾）：
1. 於用戶端模組中啟用本模組，點擊主選單右下角「StarveJIT」角標 →「下載安裝包」
2. 解壓縮下載的壓縮檔，雙擊執行 install_windows.bat（Linux / Steam Deck 執行 ./install_proton.sh）
3. 重啟 64 位元《饑荒聯機版》即自動生效！

開源專案（MIT）：https://github.com/f1sherb0y/StarveJIT
]], [[
StarveJIT v1.0.0 — Don't Starve Together (Build 765779, 64-bit)용 Lua 5.1 JIT 가속 엔진 및 네이티브 C++ 최적화 레이어.

주요 특징:
- LuaJIT 2.1 기반 커스텀 엔진과 완전한 PUC-Rio Lua 5.1 호환성 (대형 모드팩 및 암호화/난독화 .luac 모드 지원)
- 비파괴 프록시 DLL (Windows / Proton) 한 번 설치로 클라이언트와 호스트 월드(지상+동굴) 모두 자동 가속, Linux 전용 서버 LD_PRELOAD 지원, 250+ 네이티브 C++ 최적화 내장
- 엄격한 빌드 검증: 게임 업데이트 시 자동으로 안전하게 우회하며 게임 파일이나 세이브를 손상하지 않음
- 저오버헤드 네이티브 프로파일러 내장 (starvejit.profiler)

간편 1단계 설치 (폴더를 찾을 필요 없음):
1. 클라이언트 모드에서 활성화 후 메인 메뉴 오른쪽 아래 "StarveJIT" 배지 클릭 → "다운로드"
2. 압축 해제 후 install_windows.bat 더블클릭 (Linux / Steam Deck: ./install_proton.sh)
3. 64비트 DST 재시작으로 완료!

오픈소스 (MIT): https://github.com/f1sherb0y/StarveJIT
]])

configuration_options = {
    {
        name = "show_menu_badge",
        label = T("Main Menu Status Badge", "主菜单状态角标", "主選單狀態角標", "메인 메뉴 상태 배지"),
        hover = T(
            "Display StarveJIT active/setup status above the build number on the main menu",
            "在主菜单右下角版本号上方显示 StarveJIT 运行状态（点击可一键跳转下载安装）",
            "在主選單右下角版本號上方顯示 StarveJIT 執行狀態（點擊可一鍵跳轉下載安裝）",
            "메인 메뉴 오른쪽 아래 빌드 번호 위에 StarveJIT 상태를 표시합니다"
        ),
        options = {
            { description = T("Enabled", "开启", "開啟", "사용"), data = true },
            { description = T("Disabled", "关闭", "關閉", "사용 안 함"), data = false },
        },
        default = true,
    },
    {
        name = "jit_enabled",
        label = T("Client JIT Mode", "客户端 JIT 开关", "用戶端 JIT 開關", "클라이언트 JIT 모드"),
        hover = T(
            "Affects the client process only. To disable JIT for both client and hosted caves/server, set env STARVEJIT_DST_JIT=0",
            "仅作用于客户端进程；若需同时关闭自建房洞穴/专用服的 JIT，请设置环境变量 STARVEJIT_DST_JIT=0",
            "僅作用於用戶端程序；若需同時關閉自建房洞穴/專用服的 JIT，請設定環境變數 STARVEJIT_DST_JIT=0",
            "클라이언트 프로세스에만 적용됩니다. 호스트 동굴/서버까지 끄려면 STARVEJIT_DST_JIT=0을 설정하세요"
        ),
        options = {
            { description = T("JIT On (Recommended)", "开启 JIT（推荐）", "開啟 JIT（推薦）", "JIT 켜기 (권장)"), data = true },
            { description = T("Interpreter Only", "仅汇编解释器", "僅組譯直譯器", "인터프리터 전용"), data = false },
        },
        default = true,
    },
    {
        name = "log_status",
        label = T("Startup Log Status", "启动日志状态输出", "啟動日誌狀態輸出", "시작 로그 상태 출력"),
        hover = T(
            "Print StarveJIT engine version and JIT status to client_log.txt on startup",
            "启动时在 client_log.txt 中打印 StarveJIT 引擎版本与 JIT 状态",
            "啟動時在 client_log.txt 中印出 StarveJIT 引擎版本與 JIT 狀態",
            "시작 시 client_log.txt에 StarveJIT 버전 및 JIT 상태를 기록합니다"
        ),
        options = {
            { description = T("Enabled", "开启", "開啟", "사용"), data = true },
            { description = T("Disabled", "关闭", "關閉", "사용 안 함"), data = false },
        },
        default = true,
    },
}
