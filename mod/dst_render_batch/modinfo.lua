-- dst_render_batch/modinfo.lua
-- Standalone client-only DST Mod + DontStarveLuaJit2 native plugin package (batching only).
-- Self-contained: safe under both DST InitializeModInfo and jit2 Injector parse_plugin_modinfo.

local lc = locale
local function tr(t)
    t.zhr = t.zh
    t.zht = t.zht or t.zh
    return t[lc] or t.en
end

name = tr({
    en = "DST Render Batch (LuaJIT2 Plugin)",
    zh = "原生渲染合批 (LuaJIT2 插件)",
})
description = tr({
    en = "Native GL/Vulkan animation batching + FPS unlock plugin for DontStarveLuaJit2 with hot-switchable modes (V3 Multi-Tex / V4 DXT5 Array Atlas / V4 RT Atlas) and Render FPS Limit in Settings -> Graphics. Windows x64 client-only.",
    zh = "面向 DontStarveLuaJit2 的原生 GL/Vulkan 动画合批与帧率解锁插件，支持在「设置 → 画面」中热切换 V3 多纹理 / V4 DXT5 数组图集 / V4 RT 图集以及渲染帧率上限（60~240 / 垂直同步 / 无限制）。仅 Windows x64 客户端。",
})
author = "AutoNoelle"
version = "1.0.0"
api_version = 10

dont_starve_compatible = false
reign_of_giants_compatible = false
shipwrecked_compatible = false
dst_compatible = true

client_only_mod = true
server_only_mod = false
all_clients_require_mod = false

priority = 37

local toggle_opts = {
    { description = tr({ en = "Enabled", zh = "启用" }), data = true },
    { description = tr({ en = "Disabled", zh = "禁用" }), data = false },
}

configuration_options = {
    {
        name = "EnableRenderBatch",
        label = tr({ en = "Enable render batch plugin", zh = "启用渲染合批插件" }),
        hover = tr({
            en = "Enable native GL/Vulkan animation batching plugin (Windows x64, requires restart to load/unload native DLL).",
            zh = "启用原生 GL/Vulkan 动画合批插件（仅 Windows x64，开关原生插件需重启游戏生效）。",
        }),
        options = toggle_opts,
        default = true,
        disabled_value = false,
        require_restart = true,
        host_gate = true,
    },
    {
        name = "RenderBatchMode",
        label = tr({ en = "Batching mode (hot-switch)", zh = "渲染合批模式（热切换）" }),
        hover = tr({
            en = "Default batching mode on startup. Choose 'Follow Graphics' to keep your in-game Settings -> Graphics hot-switch selection.",
            zh = "启动时的默认合批模式；选“跟随画面设置”则保留游戏内「设置 → 画面」热切换的结果。",
        }),
        options = {
            { description = tr({ en = "Follow Graphics", zh = "跟随画面设置" }), data = "follow" },
            { description = tr({ en = "V3 Multi-Tex", zh = "V3 多纹理合批" }), data = "all" },
            { description = tr({ en = "V4 DXT5 Atlas (6x8K)", zh = "V4 DXT5 图集 (6×8K)" }), data = "dxt5_atlas" },
            { description = tr({ en = "V4 RT Atlas (FBO)", zh = "V4 RT 图集 (FBO)" }), data = "rt_atlas" },
            { description = tr({ en = "Off", zh = "关闭" }), data = "off" },
        },
        default = "follow",
        disabled_value = "off",
        disabled_by = {
            option = "EnableRenderBatch",
            value = false,
            reason = tr({ en = "Requires Render Batch plugin enabled", zh = "需要先启用渲染合批插件" }),
        },
    },
    {
        name = "RenderFpsLimit",
        label = tr({ en = "Render FPS limit (hot-switch)", zh = "渲染帧率上限（热切换）" }),
        hover = tr({
            en = "Unlock 60 FPS cap (sim stays 30 FPS). Choose 'Follow Graphics' to keep your in-game Settings -> Graphics selection. Disable LuaJIT2's built-in Render FPS plugin if using this.",
            zh = "解除原版 60 帧渲染上限（逻辑仍为 30 FPS）。选“跟随画面设置”则保留「设置 → 画面」热切换结果；使用此项时请关闭 LuaJIT2 自带的渲染帧率插件以避免冲突。",
        }),
        options = {
            { description = tr({ en = "Follow Graphics", zh = "跟随画面设置" }), data = "follow" },
            { description = tr({ en = "Unlimited", zh = "无限制" }), data = 0 },
            { description = tr({ en = "VSync", zh = "垂直同步" }), data = -1 },
            { description = "240 FPS", data = 240 },
            { description = "144 FPS", data = 144 },
            { description = "120 FPS", data = 120 },
            { description = "90 FPS", data = 90 },
            { description = "60 FPS", data = 60 },
        },
        default = "follow",
        disabled_value = 60,
        disabled_by = {
            option = "EnableRenderBatch",
            value = false,
            reason = tr({ en = "Requires Render Batch plugin enabled", zh = "需要先启用渲染合批插件" }),
        },
    },
}
