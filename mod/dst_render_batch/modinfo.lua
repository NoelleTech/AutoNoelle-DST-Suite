-- dst_render_batch/modinfo.lua
-- Standalone client-only DST Mod + DontStarveLuaJit2 native plugin package (V3 batching only).
-- Self-contained: safe under both DST InitializeModInfo and jit2 Injector parse_plugin_modinfo.

local lc = locale
local function tr(t)
    t.zhr = t.zh
    t.zht = t.zht or t.zh
    return t[lc] or t.en
end

name = tr({
    en = "WildRender · Native Render Booster",
    zh = "野生渲染加速",
})
description = tr({
    en = "Native V3 render batching accelerator for Don't Starve Together (powered by DontStarveLuaJit2).\n\n"
        .. "[Highlights]\n"
        .. "• V3 Dynamic Multi-Texture Batching: Merges cross-entity animation draws to dramatically cut CPU draw-call submissions in megabases and dense scenes.\n"
        .. "• GPU-Driven Offload: Supports Vulkan, Direct3D 11, and Direct3D 9; unlocks GPU Mega-VBO & ground batching on Vulkan (ES 3.1).\n"
        .. "• Engine Hot-Path Opt: Built-in Win64 ShaderApply cache & AnimRenderNode slab pool to lower CPU overhead.\n"
        .. "• Non-Intrusive & Live Toggle: Modifies no game assets; toggle anytime in Settings -> Graphics (~1s live apply).\n\n"
        .. "[Requirements & Usage]\n"
        .. "• Windows x64 client-only (no server installation needed).\n"
        .. "• Requires DontStarveLuaJit2 (v3.6.1+ with external native plugin support).\n"
        .. "• Restart the game after enabling or disabling this mod.",
    zh = "专为《饥荒联机版》打造的原生 V3 渲染合批加速插件（需配合 DontStarveLuaJit2 使用）。\n\n"
        .. "【核心特性】\n"
        .. "• V3 动态多纹理合批：跨实体合并动画绘制，大幅减少 CPU 提交次数，显著缓解大基地与多生物场景卡顿。\n"
        .. "• GPU 并行接管：兼容 Vulkan / Direct3D 11 / Direct3D 9；Vulkan (ES 3.1) 下自动启用 GPU Mega-VBO 与地面合批。\n"
        .. "• 引擎热路径直通：内置 Win64 ShaderApply 缓存与 AnimRenderNode 内存池，进一步降低 CPU 渲染开销。\n"
        .. "• 非侵入可热切：不修改游戏本体与贴图资源，游戏内「设置 → 画面」随时开关（约 1 秒生效）。\n\n"
        .. "【前置与说明】\n"
        .. "• 纯 Windows x64 客户端 Mod，联机无需房主安装。\n"
        .. "• 需前置安装 DontStarveLuaJit2（支持外部原生插件自动加载的 v3.6.1+ 版本）。\n"
        .. "• 首次启用或禁用原生插件后，需重启游戏生效。",
})
author = "AutoNoelle"
version = "1.0.0"
forumthread = ""
api_version = 10

dont_starve_compatible = false
reign_of_giants_compatible = false
shipwrecked_compatible = false
dst_compatible = true

client_only_mod = true
server_only_mod = false
all_clients_require_mod = false

priority = 37

icon_atlas = "modicon.xml"
icon = "modicon.tex"

server_filter_tags = {}

mod_dependencies = {
    { workshop = "3444078585" }, -- DontStarveLuaJit2
}

local toggle_opts = {
    { description = tr({ en = "Enabled", zh = "启用" }), data = true },
    { description = tr({ en = "Disabled", zh = "禁用" }), data = false },
}

configuration_options = {
    {
        name = "EnableRenderBatch",
        label = tr({ en = "Enable WildRender Batch", zh = "启用野生渲染加速" }),
        hover = tr({
            en = "Enable WildRender native V3 render batching plugin (Windows x64, requires restart to load/unload native DLL).",
            zh = "启用「野生渲染加速」原生 V3 渲染合批插件（仅 Windows x64，开关原生 DLL 需重启游戏生效）。",
        }),
        options = toggle_opts,
        default = true,
        disabled_value = false,
        require_restart = true,
        host_gate = true,
    },
}
