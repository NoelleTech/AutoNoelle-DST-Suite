-- plugins/plugin_dst_batch/modinfo.lua
-- Safe under engine sandbox: data + function defs only (no TheNet at top-level).
-- Required by DontStarveLuaJit2 Injector schema: dual-entry packages (native + lua)
-- MUST declare a boolean enabled_by option in configuration_options.

-- Engine-required / compatibility (DST InitializeModInfo)
name = "Render Batch"
description = "Native GL/Vulkan V3 render batching plugin (dynamic multi-texture + GPU Mega-VBO + ground batching) with On/Off toggle."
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

configuration_options = {
    {
        name = "EnableRenderBatch",
        label = translate({ en = "Enable render batch plugin", zh = "启用渲染合批插件" }),
        hover = translate({
            en = "Load native GL/Vulkan V3 render batching plugin (Windows x64).",
            zh = "加载原生 GL/Vulkan V3 渲染合批插件（仅 Windows x64）。",
        }),
        options = toggle,
        default = true,
        disabled_value = false,
        disabled_by = disable_by_non_win,
        require_restart = true,
        host_gate = true,
    },
}
