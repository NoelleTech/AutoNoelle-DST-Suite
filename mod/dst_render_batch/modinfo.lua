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
    en = "DST Render Batch (LuaJIT2 Plugin)",
    zh = "原生渲染合批 (LuaJIT2 插件)",
})
description = tr({
    en = "Native GL/Vulkan V3 render batching plugin for DontStarveLuaJit2 (dynamic multi-texture + GPU Mega-VBO + ground batching), with an On/Off toggle in Settings -> Graphics. Windows x64 client-only.",
    zh = "面向 DontStarveLuaJit2 的原生 GL/Vulkan V3 渲染合批插件（动态多纹理 + GPU Mega-VBO + 地面合批），支持在「设置 → 画面」中随时开关。仅 Windows x64 客户端。",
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
            en = "Enable native GL/Vulkan V3 render batching plugin (Windows x64, requires restart to load/unload native DLL).",
            zh = "启用原生 GL/Vulkan V3 渲染合批插件（仅 Windows x64，开关原生插件需重启游戏生效）。",
        }),
        options = toggle_opts,
        default = true,
        disabled_value = false,
        require_restart = true,
        host_gate = true,
    },
}
