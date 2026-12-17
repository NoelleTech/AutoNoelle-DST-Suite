-- plugins/plugin_dst_batch/modinfo.lua
-- Safe under engine sandbox: data + function defs only (no TheNet at top-level).

-- Engine-required / compatibility (DST InitializeModInfo)
name = "Render Batch"
description = "Native GL/Vulkan animation batching, skeletal animation interpolation, and FPS unlock."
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
            en = "Load native GL/Vulkan animation batching, skeletal interpolation, and FPS unlock plugin (Windows x64).",
            zh = "加载原生 GL/Vulkan 动画合批、骨骼补帧与帧率解锁插件（仅 Windows x64）。",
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
            en = "Choose batching strategy: V3 Multi-Tex (0 extra VRAM), V4 4x8K DXT5 Atlas (~341 MB VRAM), or V4 GPU RT Atlas. Choose 'Follow Graphics' to defer to Settings -> Graphics hot-switch.",
            zh = "选择合批方式：V3 多纹理（零额外显存）、V4 4×8K DXT5 压缩动态图集（~341 MB 显存）或 V4 GPU RT 动态图集；选“跟随画面设置”则保留「设置 → 画面」热切结果。",
        }),
        options = {
            { description = translate({ en = "Follow Graphics", zh = "跟随画面设置" }), data = "follow" },
            { description = translate({ en = "V3 Multi-Tex", zh = "V3 多纹理合批" }), data = "all" },
            { description = translate({ en = "V4 DXT5 Atlas (4x8K)", zh = "V4 DXT5 图集 (4×8K)" }), data = "dxt5_atlas" },
            { description = translate({ en = "V4 RT Atlas (FBO)", zh = "V4 RT 图集 (FBO)" }), data = "rt_atlas" },
            { description = translate({ en = "Off", zh = "禁用" }), data = "off" },
        },
        default = "follow",
        disabled_value = "off",
        disabled_by = disable_by_render_batch_off,
    },
    {
        name = "RenderBatchAnimInterp",
        label = translate({ en = "Skeletal animation interpolation", zh = "骨骼动画补帧" }),
        hover = translate({
            en = "Interpolate skeletal keyframes between 30 FPS simulation ticks for high-refresh displays.",
            zh = "在 30 FPS 逻辑步之间对骨骼关键帧进行平滑补帧，适配高刷新率显示器。",
        }),
        options = toggle,
        default = true,
        disabled_value = false,
        disabled_by = disable_by_render_batch_off,
    },
    {
        name = "RenderBatchFpsLimit",
        label = translate({ en = "Native render FPS limit", zh = "原生渲染帧率上限" }),
        hover = translate({
            en = "Override native FPS unlock cap. Choose 'Follow Graphics' to defer to Settings -> Graphics or existing dst_native_settings.",
            zh = "覆盖原生帧率解锁上限；选择“跟随画面设置”则保持「设置 → 画面」中的配置不变。",
        }),
        options = {
            { description = translate({ en = "Follow Graphics", zh = "跟随画面设置" }), data = -2 },
            { description = translate({ en = "VSync", zh = "垂直同步" }), data = -1 },
            { description = translate({ en = "Unlimited", zh = "无限制" }), data = 0 },
            { description = "60 FPS", data = 60 },
            { description = "90 FPS", data = 90 },
            { description = "120 FPS", data = 120 },
            { description = "144 FPS", data = 144 },
            { description = "165 FPS", data = 165 },
            { description = "200 FPS", data = 200 },
            { description = "240 FPS", data = 240 },
        },
        default = -2,
        disabled_value = -2,
        disabled_by = disable_by_render_batch_off,
    },
}
