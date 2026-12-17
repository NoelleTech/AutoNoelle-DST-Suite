-- plugins/plugin_dst_batch/modinfo.lua
-- Safe under engine sandbox: data + function defs only (no TheNet at top-level).
-- Required by DontStarveLuaJit2 Injector schema: dual-entry packages (native + lua)
-- MUST declare a boolean enabled_by option in configuration_options.

-- Engine-required / compatibility (DST InitializeModInfo)
name = "Render Batch"
description = "Native GL/Vulkan animation batching with hot-switchable modes (V3 / V4 DXT5 / V4 RT)."
author = "AutoNoelle"
version = "1.0.0"
api_version = 10

dont_starve_compatible = false
reign_of_giants_compatible = false
dst_compatible = true

client_only_mod = true
server_only_mod = false
all_clients_require_mod = false

priority = 37

local disable_by_render_batch_off = {
    option = "EnableRenderBatch",
    value = false,
    reason = translate({ en = "Requires Render Batch plugin enabled", zh = "需要先启用渲染合批插件" }),
}

configuration_options = {
    {
        name = "EnableRenderBatch",
        label = translate({ en = "Enable render batch plugin", zh = "启用渲染合批插件" }),
        hover = translate({
            en = "Load native GL/Vulkan animation batching plugin (Windows x64, batching only).",
            zh = "加载原生 GL/Vulkan 动画合批插件（仅 Windows x64，仅合批功能）。",
        }),
        options = toggle,
        default = true,
        disabled_value = false,
        disabled_by = disable_by_non_win,
        require_restart = true,
        host_gate = true,
    },
    {
        name = "RenderBatchMode",
        label = translate({ en = "Native GL batching mode", zh = "原生渲染合批方式" }),
        hover = translate({
            en = "Choose batching strategy: V3 Multi-Tex (14~26 slots, 0 extra VRAM), V4 6x8K DXT5 Array Atlas (~512 MB VRAM), or V4 Quadtree GPU RT Atlas. Choose 'Follow Graphics' to defer to Settings -> Graphics hot-switch.",
            zh = "选择合批方式：V3 动态多纹理（14~26 槽，零额外显存）、V4 6×8K DXT5 纹理数组动态图集（~512 MB 显存）或 V4 四叉树 GPU RT 动态图集；选“跟随画面设置”则保留「设置 → 画面」热切结果。",
        }),
        options = {
            { description = translate({ en = "Follow Graphics", zh = "跟随画面设置" }), data = "follow" },
            { description = translate({ en = "V3 Multi-Tex", zh = "V3 多纹理合批" }), data = "all" },
            { description = translate({ en = "V4 DXT5 Atlas (6x8K)", zh = "V4 DXT5 图集 (6×8K)" }), data = "dxt5_atlas" },
            { description = translate({ en = "V4 RT Atlas (FBO)", zh = "V4 RT 图集 (FBO)" }), data = "rt_atlas" },
            { description = translate({ en = "Off", zh = "禁用" }), data = "off" },
        },
        default = "follow",
        disabled_value = "off",
        disabled_by = disable_by_render_batch_off,
    },
}
