-- Traditional Chinese modinfo overlay for Chinese++ / Chinese Language Pack mods
-- when DST's official language setting is left on English (locale == "en").
description = [[
StarveJIT v1.3.4 —— 《饑荒聯機版》（Build 770015 / 768999 / 768736 / 768513 / 765779，64位元）效能最佳化引擎。

故障上報預設開啟。故障時向 Sentry 傳送未過濾的日誌、Lua 區域變數、模組、硬體、執行資料，以及 Windows / Proton 小型傾印或 Linux 呼叫堆疊，可能包含個人資訊。設定 STARVEJIT_REPORTS=0 關閉。Proton 啟動選項設為 STARVEJIT_REPORTS=0 %command%。

- 顯著降低大後期與多模組場景下的卡頓與掉幀
- 相容加密與混淆模組及大型內容模組，世界生成與存檔和原版一致
- 單次安裝同時作用於用戶端與自建房（地上 + 洞穴），遇到不支援的遊戲版本時自動回退原版

安裝步驟：
1. 結束遊戲，開啟 Steam 收藏庫中的 steamapps/workshop/content/322330/3853257361，或完整解壓縮 GitHub 發布頁的 win64-dst 壓縮檔。
2. 執行一次 install_windows.bat（Proton 用 ./install_proton.sh）。後續簽章引擎更新將於背景自動準備並於下次重啟生效。自動更新與故障上報可分別設定。設定 STARVEJIT_AUTO_UPDATE=0 或建立 bin64/StarveJIT/updates.disabled 可關閉自動更新。
3. 啟動 64 位元遊戲，啟用本模組查看引擎版本。

開源位址：https://github.com/f1sherb0y/StarveJIT
]]

configuration_options = {
    {
        name = "target_fps",
        label = "用戶端幀率上限",
        hover = "解鎖用戶端畫面與鏡頭幀率上限（保持 30Hz 世界邏輯與存檔和原版 100% 一致）",
        options = {
            { description = "60 幀（原版預設）", data = 60 },
            { description = "跟隨顯示器更新率（垂直同步）", data = -1 },
            { description = "75 幀", data = 75 },
            { description = "90 幀", data = 90 },
            { description = "120 幀", data = 120 },
            { description = "144 幀", data = 144 },
            { description = "165 幀", data = 165 },
            { description = "240 幀", data = 240 },
            { description = "不限幀率（上限 1000）", data = 0 },
        },
        default = 60,
    },
    {
        name = "anim_tween",
        label = "高刷動畫補幀",
        hover = "原生 C++ 骨骼/圖層子幀插值，消除高更新率下角色與生物 30 幀動畫的頓挫感（自動相容第三方補幀外掛）",
        options = {
            { description = "自動（高於 60 幀時開啟）", data = "auto" },
            { description = "始終開啟（含 60 幀補幀）", data = "on" },
            { description = "關閉", data = "off" },
        },
        default = "auto",
    },
    {
        name = "show_menu_badge",
        label = "主選單狀態文字",
        hover = "在主選單右下角版本號旁顯示 StarveJIT 執行狀態，點擊可查看安裝指引",
        options = {
            { description = "開啟", data = true },
            { description = "關閉", data = false },
        },
        default = true,
    },
    {
        name = "jit_enabled",
        label = "用戶端 JIT 開關",
        hover = "僅作用於用戶端程序；若需同時關閉自建房洞穴/專用服的 JIT，請設定環境變數 STARVEJIT_DST_JIT=0",
        options = {
            { description = "開啟 JIT（推薦）", data = true },
            { description = "僅組譯直譯器", data = false },
        },
        default = true,
    },
    {
        name = "log_status",
        label = "啟動日誌狀態輸出",
        hover = "啟動時在 client_log.txt 中印出 StarveJIT 引擎版本與 JIT 狀態",
        options = {
            { description = "開啟", data = true },
            { description = "關閉", data = false },
        },
        default = true,
    },
}
