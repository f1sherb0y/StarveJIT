-- Simplified Chinese modinfo overlay for Chinese++ / Chinese Language Pack mods
-- when DST's official language setting is left on English (locale == "en").
description = [[
StarveJIT v1.3.2 —— 《饥荒联机版》（Build 770015 / 768999 / 768736 / 768513 / 765779，64位）性能优化引擎。

故障上报默认开启。游戏或专服发生故障时，向 Sentry 发送未经隐私过滤的日志、Lua 局部变量、模组、硬件、运行数据，以及 Windows / Proton 小型转储或 Linux 调用栈。可能包含聊天、个人信息和内存片段。关闭可设置 STARVEJIT_REPORTS=0，Proton 启动选项使用 STARVEJIT_REPORTS=0 %command%。

- 显著降低大后期与多模组场景下的卡顿与掉帧
- 兼容加密与混淆模组及大型内容模组，世界生成与存档和原版一致
- 单次安装同时作用于客户端与自建房（地上 + 洞穴），遇到不支持的游戏版本时自动回退原版

安装步骤：
1. 退出游戏，打开 Steam 库下的 steamapps/workshop/content/322330/3853257361，或完整解压 GitHub 发布页的 win64-dst 压缩包。
2. 运行一次 install_windows.bat（Proton 用 ./install_proton.sh）。后续签名引擎更新将在后台自动准备并在下次重启生效。自动更新与故障上报相互独立。设置 STARVEJIT_AUTO_UPDATE=0 或创建 bin64/StarveJIT/updates.disabled 可关闭自动更新。
3. 启动 64 位游戏，启用本模组查看引擎版本。

开源地址：https://github.com/f1sherb0y/StarveJIT
]]

configuration_options = {
    {
        name = "target_fps",
        label = "客户端帧率上限",
        hover = "解锁客户端画面与镜头帧率上限（保持 30Hz 世界逻辑与存档和原版 100% 一致）",
        options = {
            { description = "60 帧（原版默认）", data = 60 },
            { description = "跟随显示器刷新率（垂直同步）", data = -1 },
            { description = "75 帧", data = 75 },
            { description = "90 帧", data = 90 },
            { description = "120 帧", data = 120 },
            { description = "144 帧", data = 144 },
            { description = "165 帧", data = 165 },
            { description = "240 帧", data = 240 },
            { description = "不限帧率（上限 1000）", data = 0 },
        },
        default = 60,
    },
    {
        name = "anim_tween",
        label = "高刷动画补帧",
        hover = "原生 C++ 骨骼/图层子帧插值，消除高刷新率下角色与生物 30 帧动画的顿挫感（自动兼容第三方补帧插件）",
        options = {
            { description = "自动（高于 60 帧时开启）", data = "auto" },
            { description = "始终开启（含 60 帧补帧）", data = "on" },
            { description = "关闭", data = "off" },
        },
        default = "auto",
    },
    {
        name = "show_menu_badge",
        label = "主菜单状态文字",
        hover = "在主菜单右下角版本号旁显示 StarveJIT 运行状态，点击可查看安装指引",
        options = {
            { description = "开启", data = true },
            { description = "关闭", data = false },
        },
        default = true,
    },
    {
        name = "jit_enabled",
        label = "客户端 JIT 开关",
        hover = "仅作用于客户端进程；若需同时关闭自建房洞穴/专用服的 JIT，请设置环境变量 STARVEJIT_DST_JIT=0",
        options = {
            { description = "开启 JIT（推荐）", data = true },
            { description = "仅汇编解释器", data = false },
        },
        default = true,
    },
    {
        name = "log_status",
        label = "启动日志状态输出",
        hover = "启动时在 client_log.txt 中打印 StarveJIT 引擎版本与 JIT 状态",
        options = {
            { description = "开启", data = true },
            { description = "关闭", data = false },
        },
        default = true,
    },
}
