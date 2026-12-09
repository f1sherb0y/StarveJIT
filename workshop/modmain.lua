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
local EXPECTED_SJ_VER = (modinfo and modinfo.version) or "1.0.0"
local RELEASES_URL = "https://github.com/f1sherb0y/StarveJIT/releases/latest"
local GITHUB_URL = "https://github.com/f1sherb0y/StarveJIT"

local SHOW_MENU_BADGE = GetModConfigData("show_menu_badge")
if SHOW_MENU_BADGE == nil then SHOW_MENU_BADGE = true end

local JIT_ENABLED = GetModConfigData("jit_enabled")
if JIT_ENABLED == nil then JIT_ENABLED = true end

local LOG_STATUS = GetModConfigData("log_status")
if LOG_STATUS == nil then LOG_STATUS = true end

-- Detect UI language safely
local function IsChinese()
    local loc = G.LOC and G.LOC.GetLocaleCode and G.LOC.GetLocaleCode() or ""
    if loc == "zh" or loc == "zhr" or loc == "zht" then
        return true
    end
    local lang = G.LanguageTranslator and G.LanguageTranslator.defaultlang or ""
    return lang == "zh" or lang == "zhr" or lang == "zht"
end

local function L(en, zh)
    return IsChinese() and zh or en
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
                string.format("StarveJIT · 点击更新至 v%s", EXPECTED_SJ_VER)
            )
            colour = { 1.0, 0.78, 0.35, 0.92 }
            hover_colour = { 1.0, 0.90, 0.55, 1.0 }
        elseif not st.build_match then
            label = L("StarveJIT · Waiting for Patch", "StarveJIT · 等待适配新版本")
            colour = { 0.95, 0.65, 0.40, 0.92 }
            hover_colour = { 1.0, 0.80, 0.55, 1.0 }
        else
            label = L("StarveJIT · Click to Install", "StarveJIT · 点击一键安装")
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
                    )
                )
                primary_text = L("GitHub Page", "访问 GitHub")
                primary_url = GITHUB_URL
            elseif cur.active and cur.update_needed then
                title = L("StarveJIT — Update Available", "StarveJIT — 发现新版本")
                body = L(
                    string.format(
                        "Installed engine: %s\nLatest companion mod: v%s\n\n"
                        .. "Click \"Download Update\" below, extract the zip, and double-click install_windows.bat (Linux/Steam Deck: ./install_proton.sh), then restart DST.",
                        cur.version, EXPECTED_SJ_VER
                    ),
                    string.format(
                        "当前已安装引擎：%s\n最新伴生模组版本：v%s\n\n"
                        .. "点击下方「下载更新」，解压后双击 install_windows.bat（Linux / Steam Deck 运行 ./install_proton.sh），重启游戏即可完成更新。",
                        cur.version, EXPECTED_SJ_VER
                    )
                )
                primary_text = L("Download Update", "下载更新")
                primary_url = RELEASES_URL
            elseif not cur.build_match then
                title = L("StarveJIT — Waiting for Build Update", "StarveJIT — 等待适配新版本")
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
                    )
                )
                primary_text = L("Check Releases", "查看新版发布")
                primary_url = RELEASES_URL
            else
                title = L("StarveJIT — Easy 1-Step Install", "StarveJIT — 极简一步安装")
                body = L(
                    "StarveJIT's native accelerator is not yet installed in DST's bin64/ folder.\n\n"
                    .. "1. Click \"Download Installer\" below and download StarveJIT-*-win64-dst.zip.\n"
                    .. "2. Extract anywhere and double-click install_windows.bat\n"
                    .. "   (Linux / Steam Deck Proton: run ./install_proton.sh).\n"
                    .. "3. Restart Don't Starve Together (make sure you launch the 64-bit client).\n\n"
                    .. "Installing once automatically accelerates both the Client and Client-Hosted Worlds!",
                    "尚未安装 StarveJIT 原生加速文件（无需手动寻找游戏目录）：\n\n"
                    .. "1. 点击下方「下载安装包」，下载 StarveJIT-*-win64-dst.zip。\n"
                    .. "2. 解压到任意位置，双击运行 install_windows.bat\n"
                    .. "   （Linux / Steam Deck Proton 用户运行 ./install_proton.sh）。\n"
                    .. "3. 重启《饥荒联机版》（请确保通过 Steam 启动 64 位客户端）。\n\n"
                    .. "安装一次即可同时加速客户端与自建房（地上 + 洞穴）！"
                )
                primary_text = L("Download Installer", "下载安装包")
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
                    text = L("Close", "关闭"),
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
