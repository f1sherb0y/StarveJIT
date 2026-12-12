-- StarveJIT Steam Workshop Companion Mod
-- Detects StarveJIT runtime status, checks version parity with this companion mod,
-- applies optional client JIT mode toggle, and shows a clickable Main Menu status badge
-- with a 1-click download link (no manual Workshop folder hunting required).

local G = GLOBAL
local rawget = G.rawget
local rawset = G.rawset
local pcall = G.pcall
local tostring = G.tostring
local type = G.type

local TARGET_DST_BUILD = "765779"
local EXPECTED_SJ_VER = (modinfo and modinfo.version) or "1.1.0"
local RELEASES_URL = "https://github.com/f1sherb0y/StarveJIT/releases/latest"
local GITHUB_URL = "https://github.com/f1sherb0y/StarveJIT"

local SHOW_MENU_BADGE = GetModConfigData("show_menu_badge")
if SHOW_MENU_BADGE == nil then SHOW_MENU_BADGE = true end

local JIT_ENABLED = GetModConfigData("jit_enabled")
if JIT_ENABLED == nil then JIT_ENABLED = true end

local LOG_STATUS = GetModConfigData("log_status")
if LOG_STATUS == nil then LOG_STATUS = true end

-- Detect UI language safely (EN / ZH / ZHT / KO to match modinfo.lua)
local function GetLang()
    local loc = G.LOC and G.LOC.GetLocaleCode and G.LOC.GetLocaleCode() or ""
    if loc == "" then
        loc = G.LanguageTranslator and G.LanguageTranslator.defaultlang or ""
    end
    if loc == "zh" or loc == "zhr" then
        return 2
    elseif loc == "zht" then
        return 3
    elseif loc == "ko" then
        return 4
    end
    return 1
end

local function L(en, zh, zht, ko)
    local lang = GetLang()
    if lang == 2 then return zh end
    if lang == 3 then return zht or zh end
    if lang == 4 then return ko or en end
    return en
end

local function GetStarveJIT()
    local sj = rawget(G, "starvejit")
    if type(sj) == "table" and sj.version ~= nil then
        return sj
    end
    return nil
end

local function ParseSemver(ver_str)
    if type(ver_str) ~= "string" then return nil end
    return ver_str:match("(%d+%.%d+%.%d+)")
end

local function GetStatusSummary()
    local sj = GetStarveJIT()
    local app_build = rawget(G, "APP_VERSION") and tostring(rawget(G, "APP_VERSION")) or "unknown"
    if not sj then
        return {
            active = false,
            version = nil,
            semver = nil,
            update_needed = false,
            os = nil,
            arch = nil,
            jit_on = false,
            app_build = app_build,
            build_match = (app_build == TARGET_DST_BUILD),
        }
    end
    local ok, jit_on = pcall(sj.status)
    local ver_str = tostring(sj.version or "StarveJIT")
    local semver = ParseSemver(ver_str)
    local update_needed = (semver ~= nil and EXPECTED_SJ_VER ~= nil and semver ~= EXPECTED_SJ_VER)
    return {
        active = true,
        version = ver_str,
        semver = semver,
        update_needed = update_needed,
        os = tostring(sj.os or "?"),
        arch = tostring(sj.arch or "?"),
        jit_on = ok and (jit_on == true) or false,
        app_build = app_build,
        build_match = true,
    }
end

-- Apply configured JIT mode when StarveJIT is active
do
    local sj = GetStarveJIT()
    if sj then
        if JIT_ENABLED and type(sj.on) == "function" then
            pcall(sj.on)
        elseif (not JIT_ENABLED) and type(sj.off) == "function" then
            pcall(sj.off)
        end
    end

    if LOG_STATUS then
        local st = GetStatusSummary()
        if st.active then
            print(string.format(
                "[StarveJIT] Active: %s (%s/%s, JIT=%s, DST build=%s)%s",
                st.version, st.os, st.arch, st.jit_on and "ON" or "OFF", st.app_build,
                st.update_needed and (" [Update available: v" .. EXPECTED_SJ_VER .. "]") or ""
            ))
        else
            print(string.format(
                "[StarveJIT] Not active (DST build=%s, target=%s). Download installer: %s",
                st.app_build, TARGET_DST_BUILD, RELEASES_URL
            ))
        end
    end
end

-- Expose a strict.lua-safe console helper: StarveJITStatus()
rawset(G, "StarveJITStatus", function()
    local st = GetStatusSummary()
    if st.active then
        local msg = string.format(
            "[StarveJIT] %s (%s/%s) | JIT: %s | DST Build: %s",
            st.version, st.os, st.arch, st.jit_on and "ON" or "OFF", st.app_build
        )
        print(msg)
        return msg
    else
        local msg = string.format(
            "[StarveJIT] Not installed / bypassed | DST Build: %s (target: %s)",
            st.app_build, TARGET_DST_BUILD
        )
        print(msg)
        return msg
    end
end)

-- Main Menu status badge + 1-click download/info popup
if SHOW_MENU_BADGE then
    AddClassPostConstruct("screens/redux/multiplayermainscreen", function(self)
        if not self or not self.fixed_root then
            return
        end

        local ok_tb, TextButton = pcall(G.require, "widgets/textbutton")
        local ok_pd, PopupDialogScreen = pcall(G.require, "screens/redux/popupdialog")
        if not ok_tb or not TextButton then
            return
        end

        local st = GetStatusSummary()
        local label
        local colour
        local hover_colour

        if st.active and not st.update_needed then
            local mode_str = st.jit_on and "JIT ON" or "INTERP"
            label = string.format("%s · %s", st.version, mode_str)
            colour = { 0.45, 0.90, 0.55, 0.92 }
            hover_colour = { 0.65, 1.00, 0.72, 1.0 }
        elseif st.active and st.update_needed then
            label = L(
                string.format("StarveJIT · Update to v%s", EXPECTED_SJ_VER),
                string.format("StarveJIT · 点击更新至 v%s", EXPECTED_SJ_VER),
                string.format("StarveJIT · 點擊更新至 v%s", EXPECTED_SJ_VER),
                string.format("StarveJIT · v%s 업데이트", EXPECTED_SJ_VER)
            )
            colour = { 1.0, 0.78, 0.35, 0.92 }
            hover_colour = { 1.0, 0.90, 0.55, 1.0 }
        elseif not st.build_match then
            label = L(
                "StarveJIT · Waiting for Patch",
                "StarveJIT · 等待适配新版本",
                "StarveJIT · 等待適配新版本",
                "StarveJIT · 패치 대기 중"
            )
            colour = { 0.95, 0.65, 0.40, 0.92 }
            hover_colour = { 1.0, 0.80, 0.55, 1.0 }
        else
            label = L(
                "StarveJIT · Click to Install",
                "StarveJIT · 点击一键安装",
                "StarveJIT · 點擊一鍵安裝",
                "StarveJIT · 클릭하여 설치"
            )
            colour = { 1.0, 0.78, 0.35, 0.92 }
            hover_colour = { 1.0, 0.90, 0.55, 1.0 }
        end

        local btn = self.fixed_root:AddChild(TextButton("StarveJITStatusBadge"))
        btn:SetFont(G.CHATFONT)
        btn:SetTextSize(18)
        btn:SetText(label)
        btn:SetTextColour(colour)
        btn:SetTextFocusColour(hover_colour)

        local res_x = G.RESOLUTION_X or 1280
        local res_y = G.RESOLUTION_Y or 720
        btn:SetPosition(res_x * 0.5 - 150, -res_y * 0.5 + 46, 0)

        btn:SetOnClick(function()
            if not ok_pd or not PopupDialogScreen or not G.TheFrontEnd then
                return
            end

            local cur = GetStatusSummary()
            local title
            local body
            local primary_text
            local primary_url

            if cur.active and not cur.update_needed then
                title = cur.version
                body = L(
                    string.format(
                        "StarveJIT is active and accelerating both the Client and Client-Hosted Worlds (Master + Caves).\n\n"
                        .. "Platform: %s / %s\n"
                        .. "Client JIT: %s\n"
                        .. "DST Build: %s\n\n"
                        .. "To uninstall anytime, run uninstall_windows.bat (or delete bin64/dbghelp.dll).",
                        cur.os, cur.arch, cur.jit_on and "Enabled" or "Interpreter Only", cur.app_build
                    ),
                    string.format(
                        "StarveJIT 已生效，正在同时加速游戏客户端与自建房（地上 + 洞穴）。\n\n"
                        .. "运行平台：%s / %s\n"
                        .. "客户端 JIT：%s\n"
                        .. "当前 DST 版本：%s\n\n"
                        .. "如需卸载，运行安装包内的 uninstall_windows.bat 或直接删除游戏 bin64/dbghelp.dll。",
                        cur.os, cur.arch, cur.jit_on and "已开启" or "仅解释器", cur.app_build
                    ),
                    string.format(
                        "StarveJIT 已生效，正在同時加速遊戲用戶端與自建房（地上 + 洞穴）。\n\n"
                        .. "執行平台：%s / %s\n"
                        .. "用戶端 JIT：%s\n"
                        .. "目前 DST 版本：%s\n\n"
                        .. "如需移除，請執行安裝包內的 uninstall_windows.bat 或直接刪除遊戲 bin64/dbghelp.dll。",
                        cur.os, cur.arch, cur.jit_on and "已開啟" or "僅直譯器", cur.app_build
                    ),
                    string.format(
                        "StarveJIT가 활성화되어 클라이언트와 로컬 호스트(지상 + 동굴)를 함께 가속하고 있습니다.\n\n"
                        .. "플랫폼: %s / %s\n"
                        .. "클라이언트 JIT: %s\n"
                        .. "DST 빌드: %s\n\n"
                        .. "제거하려면 uninstall_windows.bat을 실행하거나 게임 bin64/dbghelp.dll 파일을 삭제하세요.",
                        cur.os, cur.arch, cur.jit_on and "켜짐" or "인터프리터 전용", cur.app_build
                    )
                )
                primary_text = L("GitHub Page", "访问 GitHub", "前往 GitHub", "GitHub 페이지")
                primary_url = GITHUB_URL
            elseif cur.active and cur.update_needed then
                title = L(
                    "StarveJIT — Update Available",
                    "StarveJIT — 发现新版本",
                    "StarveJIT — 發現新版本",
                    "StarveJIT — 업데이트 가능"
                )
                body = L(
                    string.format(
                        "Installed engine: %s\nLatest companion mod: v%s\n\n"
                        .. "Click \"Download Update\" below, download StarveJIT-*-win64-dst.zip, extract and run install_windows.bat (Linux / Steam Deck: ./install_proton.sh), then restart DST.",
                        cur.version, EXPECTED_SJ_VER
                    ),
                    string.format(
                        "当前已安装引擎：%s\n最新伴生模组版本：v%s\n\n"
                        .. "点击下方「下载更新」，下载 StarveJIT-*-win64-dst.zip，解压后双击 install_windows.bat（Linux / Steam Deck 运行 ./install_proton.sh），重启游戏即可完成更新。",
                        cur.version, EXPECTED_SJ_VER
                    ),
                    string.format(
                        "目前已安裝引擎：%s\n最新伴生模組版本：v%s\n\n"
                        .. "點擊下方「下載更新」，下載 StarveJIT-*-win64-dst.zip，解壓縮後雙擊 install_windows.bat（Linux / Steam Deck 執行 ./install_proton.sh），重啟遊戲即可完成更新。",
                        cur.version, EXPECTED_SJ_VER
                    ),
                    string.format(
                        "설치된 엔진: %s\n최신 보조 모드: v%s\n\n"
                        .. "아래 \"업데이트 다운로드\"를 눌러 StarveJIT-*-win64-dst.zip을 받은 뒤 압축을 풀고 install_windows.bat(Linux / Steam Deck: ./install_proton.sh)을 실행한 다음 DST를 재시작하세요.",
                        cur.version, EXPECTED_SJ_VER
                    )
                )
                primary_text = L("Download Update", "下载更新", "下載更新", "업데이트 다운로드")
                primary_url = RELEASES_URL
            elseif not cur.build_match then
                title = L(
                    "StarveJIT — Waiting for Build Update",
                    "StarveJIT — 等待适配新版本",
                    "StarveJIT — 等待適配新版本",
                    "StarveJIT — 빌드 업데이트 대기 중"
                )
                body = L(
                    string.format(
                        "Your DST client is Build %s, while this StarveJIT release targets Build %s.\n\n"
                        .. "For safety, StarveJIT automatically bypassed injection and fell back to stock Lua 5.1.\n"
                        .. "Check the Releases page for an update matching Build %s.",
                        cur.app_build, TARGET_DST_BUILD, cur.app_build
                    ),
                    string.format(
                        "当前游戏版本为 Build %s，本版 StarveJIT 适配目标为 Build %s。\n\n"
                        .. "为确保稳定，StarveJIT 已自动安全跳过注入并回落至原版引擎。\n"
                        .. "请点击下方按钮查看是否已发布适配 Build %s 的新版安装包。",
                        cur.app_build, TARGET_DST_BUILD, cur.app_build
                    ),
                    string.format(
                        "目前遊戲版本為 Build %s，本版 StarveJIT 適配目標為 Build %s。\n\n"
                        .. "為確保穩定，StarveJIT 已自動安全跳過注入並回退至原版引擎。\n"
                        .. "請點擊下方按鈕查看是否已發布適配 Build %s 的新版安裝包。",
                        cur.app_build, TARGET_DST_BUILD, cur.app_build
                    ),
                    string.format(
                        "현재 DST 빌드는 %s이며, 이 StarveJIT 릴리스는 빌드 %s용입니다.\n\n"
                        .. "안전을 위해 StarveJIT가 자동으로 비활성화되고 기본 Lua 5.1로 실행되었습니다.\n"
                        .. "빌드 %s 대응 업데이트가 릴리스되었는지 확인해 주세요.",
                        cur.app_build, TARGET_DST_BUILD, cur.app_build
                    )
                )
                primary_text = L("Check Releases", "查看新版发布", "查看新版發布", "릴리스 확인")
                primary_url = RELEASES_URL
            else
                title = L(
                    "StarveJIT — Install Guide",
                    "StarveJIT — 安装指引",
                    "StarveJIT — 安裝指引",
                    "StarveJIT — 설치 안내"
                )
                body = L(
                    "StarveJIT's native accelerator is not yet installed in DST's bin64/ folder.\n\n"
                    .. "1. Click \"Download Installer\" below and download StarveJIT-*-win64-dst.zip.\n"
                    .. "2. Extract anywhere and double-click install_windows.bat\n"
                    .. "   (auto-detects custom Steam libraries or lets you pick the DST folder;\n"
                    .. "   Linux / Steam Deck Proton: run ./install_proton.sh).\n"
                    .. "   Manual fallback: copy dbghelp.dll into <DST>/bin64/.\n"
                    .. "3. Restart Don't Starve Together (64-bit client).\n\n"
                    .. "Installing once accelerates both the Client and Self-Hosted Worlds!",
                    "尚未安装 StarveJIT 原生加速文件：\n\n"
                    .. "1. 点击下方「下载安装包」，下载 StarveJIT-*-win64-dst.zip。\n"
                    .. "2. 解压到任意位置，双击运行 install_windows.bat\n"
                    .. "   （支持自动识别自定义 Steam 库，也可手动选择游戏目录；\n"
                    .. "   Linux / Steam Deck Proton 用户运行 ./install_proton.sh）。\n"
                    .. "   手动方式：直接将 dbghelp.dll 复制到游戏根目录的 bin64/ 文件夹。\n"
                    .. "3. 重启《饥荒联机版》（64 位客户端）。\n\n"
                    .. "安装一次即可同时加速客户端与自建房（地上 + 洞穴）！",
                    "尚未安裝 StarveJIT 原生加速檔案：\n\n"
                    .. "1. 點擊下方「下載安裝包」，下載 StarveJIT-*-win64-dst.zip。\n"
                    .. "2. 解壓縮到任意位置，雙擊執行 install_windows.bat\n"
                    .. "   （支援自動辨識自訂 Steam 遊戲庫，亦可手動選擇遊戲目錄；\n"
                    .. "   Linux / Steam Deck Proton 使用者執行 ./install_proton.sh）。\n"
                    .. "   手動方式：直接將 dbghelp.dll 複製到遊戲根目錄的 bin64/ 資料夾。\n"
                    .. "3. 重啟《饑荒聯機版》（64 位元用戶端）。\n\n"
                    .. "安裝一次即可同時加速用戶端與自建房（地上 + 洞穴）！",
                    "StarveJIT 네이티브 가속 파일이 아직 DST bin64/ 폴더에 설치되지 않았습니다.\n\n"
                    .. "1. 아래 \"설치 파일 다운로드\"를 눌러 StarveJIT-*-win64-dst.zip을 받으세요.\n"
                    .. "2. 압축을 풀고 install_windows.bat을 실행하세요\n"
                    .. "   (사용자 지정 Steam 라이브러리 자동 감지 및 폴더 선택 지원;\n"
                    .. "   Linux / Steam Deck Proton: ./install_proton.sh 실행).\n"
                    .. "   수동 설치: dbghelp.dll을 게임 폴더의 bin64/ 안에 직접 복사.\n"
                    .. "3. 64비트 DST를 재시작하면 적용됩니다."
                )
                primary_text = L("Download Installer", "下载安装包", "下載安裝包", "설치 파일 다운로드")
                primary_url = RELEASES_URL
            end

            local buttons = {
                {
                    text = primary_text,
                    cb = function()
                        G.TheFrontEnd:PopScreen()
                        if G.VisitURL then
                            G.VisitURL(primary_url)
                        end
                    end,
                },
                {
                    text = L("Close", "关闭", "關閉", "닫기"),
                    cb = function()
                        G.TheFrontEnd:PopScreen()
                    end,
                },
            }

            G.TheFrontEnd:PushScreen(PopupDialogScreen(title, body, buttons))
        end)

        self.starvejit_badge = btn
    end)
end
