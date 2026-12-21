-- Run the shipped menu callback in a small offline DST UI fixture.
local entry = assert(arg[1], "expected path to modmain.lua")
local builds = {select(2, unpack(arg))}
assert(#builds > 0, "expected supported DST builds")
local unknown = "0"
for _, build in ipairs(builds) do
    assert(build ~= unknown)
end

local function noop() end
local function test(version, lang, installed, supported, expected, extra_globals, expect_auto_override)
    local label, onmenu, popup
    local globals = setmetatable({
        APP_VERSION = version,
        LOC = {GetLocaleCode = function() return lang end},
        RESOLUTION_X = 1592, RESOLUTION_Y = 866, UICOLOURS = {},
        TheFrontEnd = {PushScreen = function(_, dialog) popup = dialog end},
    }, {__index = _G})
    if extra_globals then
        for k, v in pairs(extra_globals) do globals[k] = v end
    end
    if installed then
        globals.starvejit = type(installed) == "table" and installed or {
            status = function() return true end,
            version = type(installed) == "string" and installed or "StarveJIT 1.2.11",
            os = "Windows", arch = "x64",
        }
    end
    local button = {
        SetText = function(_, text) label = text end,
        SetFont = noop, SetTextSize = noop, SetTextColour = noop,
        SetTextFocusColour = noop, SetPosition = noop,
        text = {SetHAlign = noop, GetRegionSize = function() return 81, 20 end},
        SetOnClick = function(self, click) self.click = click end,
    }
    globals.require = function(module)
        if module == "widgets/textbutton" then return function() return button end end
        if module == "screens/redux/popupdialog" then
            return function(title, body, buttons) return {title = title, body = body, buttons = buttons} end
        end
        error("Unexpected UI module " .. module)
    end
    local env = setmetatable({
        GLOBAL = globals, modinfo = {version = "1.2.11"},
        GetModConfigData = function(key)
            if extra_globals and extra_globals._test_cfg and extra_globals._test_cfg[key] ~= nil then
                return extra_globals._test_cfg[key]
            end
            return key ~= "log_status"
        end,
        AddClassPostConstruct = function(_, fn) onmenu = fn end,
    }, {__index = _G})
    setfenv(assert(loadfile(entry)), env)()
    local screen = {fixed_root = {AddChild = function(_, b) return b end}, OnBecomeActive = noop}
    onmenu(screen)
    assert(label == expected, tostring(version) .. " " .. lang .. " unexpected badge " .. tostring(label) .. " (want " .. tostring(expected) .. ")")
    local want_auto = expect_auto_override
    if want_auto == nil then
        want_auto = supported and not installed
    end
    assert((screen.OnBecomeActive ~= noop) == want_auto, "unexpected automatic prompt for " .. tostring(expected))
    button.click()
    assert(popup and type(popup.title) == "string" and type(popup.body) == "string", "missing popup")
    if not supported and not extra_globals then
        for _, build in ipairs(builds) do assert(popup.body:find(build, 1, true), build) end
    end
    return popup
end

local labels = {
    en = {
        "Install StarveJIT", "StarveJIT (Patch pending)",
        "StarveJIT (Unsupported OS)", "StarveJIT (Use 64-bit)",
        "StarveJIT 1.2.10 (Update)",
    },
    zh = {
        "安装 StarveJIT", "StarveJIT（等待适配）",
        "StarveJIT（不支持 macOS）", "StarveJIT（请用 64 位）",
        "StarveJIT 1.2.10（可更新）",
    },
    zht = {
        "安裝 StarveJIT", "StarveJIT（等待適配）",
        "StarveJIT（不支援 macOS）", "StarveJIT（請用 64 位元）",
        "StarveJIT 1.2.10（可更新）",
    },
    ko = {
        "StarveJIT 설치", "StarveJIT (패치 대기 중)",
        "StarveJIT (macOS 미지원)", "StarveJIT (64비트 필요)",
        "StarveJIT 1.2.10 (업데이트)",
    },
}
for lang, text in pairs(labels) do
    for _, build in ipairs(builds) do
        test(tonumber(build), lang, false, true, text[1])
        local p_win = test(build, lang, false, true, text[1], {PLATFORM = "WIN32_STEAM", APP_ARCHITECTURE = "x64"})
        assert(p_win.body:find("install_windows.bat", 1, true) and p_win.body:find("install_proton.sh", 1, true), "win_or_proton body")
        local p_deck = test(build, lang, false, true, text[1], {PLATFORM = "WIN32_STEAM", IS_STEAM_DECK = true})
        assert(p_deck.body:find("Konsole", 1, true) and not p_deck.body:find("install_windows.bat", 1, true), "steam_deck body")
        local p_lin = test(build, lang, false, true, text[1], {PLATFORM = "LINUX_STEAM"}, true)
        assert(p_lin.body:find("Proton", 1, true), "linux_native body")
        local p_osx = test(build, lang, false, true, text[3], {PLATFORM = "OSX_STEAM"}, false)
        assert(p_osx.body:find("macOS", 1, true), "osx body")
        local p_x32 = test(build, lang, false, true, text[4], {PLATFORM = "WIN32_STEAM", APP_ARCHITECTURE = "x32"}, true)
        assert(p_x32.body:find("bin64", 1, true), "x32 body")
        local p_act = test(build, lang, true, true, "StarveJIT 1.2.11")
        assert(not p_act.body:find("StarveJIT/", 1, true), "active popup must not recommend blanket StarveJIT/ deletion")
        assert(p_act.body:find("uninstall_windows.bat", 1, true) and p_act.body:find("uninstall_proton.sh", 1, true), "active popup must direct scripted installs to matching uninstaller")
        test(build, lang, "StarveJIT 1.2.10", true, text[5], nil, false)
    end
    test(unknown, lang, false, false, text[2])
end

-- Verify modinfo.lua configuration_options (target_fps & anim_tween) load cleanly
-- inside DST's restricted modinfo sandbox across official & third-party locale codes,
-- and verify modinfo_chs.lua / modinfo_cht.lua stay 100% in sync with modinfo.lua.
local modinfo_path = entry:gsub("modmain%.lua$", "modinfo.lua")
local modinfo_chs_path = entry:gsub("modmain%.lua$", "modinfo_chs.lua")
local modinfo_cht_path = entry:gsub("modmain%.lua$", "modinfo_cht.lua")

local function deep_eq(a, b)
    if type(a) ~= type(b) then return false end
    if type(a) ~= "table" then return a == b end
    for k, v in pairs(a) do
        if not deep_eq(v, b[k]) then return false end
    end
    for k in pairs(b) do
        if a[k] == nil then return false end
    end
    return true
end

local loaded_mi = {}
for _, loc in ipairs({ "en", "zh", "chs", "zhs", "schinese", "zht", "cht", "tchinese", "ko", "kor" }) do
    local mi_env = { locale = loc }
    setfenv(assert(loadfile(modinfo_path)), mi_env)()
    assert(type(mi_env.configuration_options) == "table", "missing configuration_options")
    local saw_fps, saw_tween = false, false
    for _, opt in ipairs(mi_env.configuration_options) do
        if opt.name == "target_fps" then
            saw_fps = true
            assert(opt.default == 60 and #opt.options >= 8, "unexpected target_fps options")
        elseif opt.name == "anim_tween" then
            saw_tween = true
            assert(opt.default == "auto" and #opt.options == 3, "unexpected anim_tween options")
        end
    end
    assert(saw_fps and saw_tween, "missing target_fps or anim_tween in modinfo.lua for " .. loc)
    loaded_mi[loc] = mi_env
end
assert(loaded_mi.chs.description == loaded_mi.zh.description, "chs locale mismatch in modinfo.lua")
assert(loaded_mi.cht.description == loaded_mi.zht.description, "cht locale mismatch in modinfo.lua")
assert(loaded_mi.kor.description == loaded_mi.ko.description, "kor locale mismatch in modinfo.lua")

for _, pair in ipairs({ { modinfo_chs_path, loaded_mi.zh, "modinfo_chs.lua" }, { modinfo_cht_path, loaded_mi.zht, "modinfo_cht.lua" } }) do
    local ov_env = {}
    setfenv(assert(loadfile(pair[1])), ov_env)()
    assert(ov_env.description == pair[2].description, pair[3] .. " description drifted from modinfo.lua")
    assert(deep_eq(ov_env.configuration_options, pair[2].configuration_options), pair[3] .. " configuration_options drifted from modinfo.lua")
end

-- Verify third-party language pack mods (LanguageTranslator.defaultlang = "chs"/"cht"/"ko"
-- while official LOC.GetLocaleCode() still returns "en") localize modmain.lua properly.
test(builds[1], "en", false, true, labels.zh[1], { LanguageTranslator = { defaultlang = "chs" } })
test(builds[1], "en", false, true, labels.zht[1], { LanguageTranslator = { defaultlang = "cht" } })
test(builds[1], "en", false, true, labels.ko[1], { LanguageTranslator = { defaultlang = "korean" } })

-- Verify modmain.lua applies target_fps & anim_tween via starvejit C bridge and
-- reports live FPS/Tween state in StarveJITStatus().
do
    local set_fps_arg, set_tween_arg
    local globals = setmetatable({
        APP_VERSION = builds[1],
        LOC = { GetLocaleCode = function() return "en" end },
        RESOLUTION_X = 1920, RESOLUTION_Y = 1080, UICOLOURS = {},
        starvejit = {
            status = function() return true end,
            version = "StarveJIT 1.2.11",
            os = "Windows", arch = "x64",
            set_target_fps = function(v) set_fps_arg = v; return true, v end,
            set_anim_tween = function(v) set_tween_arg = v; return true, v end,
            client_fps_status = function()
                return {
                    fps_installed = true,
                    target_fps = set_fps_arg or 60,
                    monitor_hz = 165,
                    tween_installed = true,
                    tween_yielded = false,
                    tween_mode = set_tween_arg or "auto",
                    tween_active = true,
                }
            end,
        },
    }, { __index = _G })
    local cfg = { target_fps = 144, anim_tween = "on", show_menu_badge = false, jit_enabled = true, log_status = false }
    local env = setmetatable({
        GLOBAL = globals, modinfo = { version = "1.2.11" },
        GetModConfigData = function(k) return cfg[k] end,
        AddClassPostConstruct = noop,
    }, { __index = _G })
    setfenv(assert(loadfile(entry)), env)()
    assert(set_fps_arg == 144, "expected set_target_fps(144), got " .. tostring(set_fps_arg))
    assert(set_tween_arg == "on", "expected set_anim_tween('on'), got " .. tostring(set_tween_arg))
    local summary = globals.StarveJITStatus()
    assert(summary:find("FPS=144, Tween=ON", 1, true), "unexpected StarveJITStatus: " .. tostring(summary))
end

-- Verify upgrade & downgrade safety across:
-- 1) Tagged old 1.2.8 DLL (lacking FPS API) with 144 FPS + tween=on -> prompts installer update
-- 2) Same-version stripped DLL lacking FPS API with 144 FPS -> prompts capability update
-- 3) Newer 1.3.0 DLL paired with 1.2.11 companion -> never offers a downgrade
do
    local hi_cfg = { _test_cfg = { target_fps = 144, anim_tween = "on", show_menu_badge = true, jit_enabled = true, log_status = false } }
    local p_old = test(builds[1], "en", "StarveJIT 1.2.8", true, "StarveJIT 1.2.8 (Update)", hi_cfg, true)
    assert(p_old.title == "StarveJIT Update", "expected update popup title for 1.2.8 DLL")
    assert(p_old.body:find("Frame Rate Limit", 1, true) and p_old.body:find("install_windows.bat", 1, true),
        "expected missing FPS capability notice + installer instructions, got: " .. tostring(p_old.body))

    local p_cap = test(builds[1], "en", "StarveJIT 1.2.11", true, "StarveJIT 1.2.11 (Update)", hi_cfg, true)
    assert(p_cap.title == "StarveJIT Update" and p_cap.body:find("dbghelp.dll", 1, true),
        "expected capability update prompt when same-semver DLL lacks FPS functions")

    local newer_full = {
        status = function() return true end,
        version = "StarveJIT 1.3.0",
        os = "Windows", arch = "x64",
        set_target_fps = function(v) return true, v end,
        set_anim_tween = function(v) return true, v end,
        client_fps_status = function()
            return { fps_installed = true, target_fps = 144, monitor_hz = 144, tween_installed = true, tween_active = true }
        end,
    }
    local p_new = test(builds[1], "en", newer_full, true, "StarveJIT 1.3.0", hi_cfg, false)
    assert(p_new.title == "StarveJIT 1.3.0" and p_new.body:find("Engine active", 1, true),
        "newer 1.3.0 DLL must never be offered a downgrade to 1.2.11")

    local p_new_stripped = test(builds[1], "en", "StarveJIT 1.3.0", true, "StarveJIT 1.3.0", hi_cfg, false)
    assert(p_new_stripped.title == "StarveJIT 1.3.0" and p_new_stripped.body:find("Engine active", 1, true),
        "downgrade guard must hold unconditionally when installed semver > companion semver")
end

-- The replicated type can change without a stormlevel dirty event. Only the
-- two HUD overlays need resynchronizing, even when the menu badge is hidden.
do
    local construct, changed, poll, fades = nil, nil, nil, 0
    local kind, level = 0, 0
    local function fade(self, value)
        self.fadeto = value
        fades = fades + 1
    end
    local sand, moon = { fadeto = 0, FadeTo = fade }, { fadeto = 0, FadeTo = fade }
    local owner = {
        HUD = { sandover = sand, moonstormover = moon },
        GetStormLevel = function(_, requested)
            return (not requested or requested == kind) and level or 0
        end,
    }
    moon.inst = {
        ListenForEvent = function(_, event, fn, source)
            assert(event == "stormlevel" and source == owner)
            changed = fn
        end,
        DoPeriodicTask = function(_, _, fn)
            assert(not poll, "duplicate storm watcher")
            poll = fn
            return { Cancel = function() poll = nil end }
        end,
    }
    local globals = setmetatable({
        APP_VERSION = builds[1], starvejit = {version = "StarveJIT 1.2.11"},
        STORM_TYPES = { SANDSTORM = 1, MOONSTORM = 2 },
        TheFrontEnd = { GetFadeLevel = function() return 0 end },
    }, {__index = _G})
    local env = setmetatable({
        GLOBAL = globals, modinfo = {version = "1.2.11"},
        GetModConfigData = function() return false end,
        AddClassPostConstruct = function(path, fn)
            assert(path == "widgets/moonstormover")
            construct = fn
        end,
    }, {__index = _G})
    setfenv(assert(loadfile(entry)), env)()
    assert(construct, "missing storm overlay repair")
    construct(moon, owner)
    assert(not poll)
    kind, level, sand.fadeto = 1, 1, 1
    changed(owner, {stormtype = kind, level = level})
    poll()
    assert(fades == 0)
    kind = 2
    owner.HUD.sandover = nil
    poll()
    assert(fades == 0, "leave incomplete HUDs alone")
    owner.HUD.sandover = sand
    poll()
    assert(sand.fadeto == 0 and moon.fadeto == 1)
    poll()
    assert(fades == 2, "stable overlays must not restart their fades")
    kind = 1
    poll()
    assert(sand.fadeto == 1 and moon.fadeto == 0)
    kind, level, sand.fadeto = 0, 0, 0
    changed(owner, {stormtype = kind, level = level})
    assert(not poll, "clear weather should not poll")
end

print("WORKSHOP_STATUS_OK", #builds, "builds, 4 locales, 5 platform modes")
