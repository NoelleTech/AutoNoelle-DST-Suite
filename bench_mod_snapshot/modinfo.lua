name = "Render & Batch Benchmark (50x50)"
description = "50x50 flat turf test world with 100 buildings, 10x100 AI-disabled creatures, perpetual day, zero events, and rendering/batching inspection commands."
author = "Antigravity"
version = "1.0.0"

api_version = 10
dst_compatible = true
dont_starve_compatible = false
reign_of_giants_compatible = false
shipwrecked_compatible = false

all_clients_require_mod = true
client_only_mod = false

configuration_options =
{
    {
        name = "layout_mode",
        label = "Entity Layout Mode",
        hover = "Controls how the 100 buildings and 1000 creatures are arranged.",
        options =
        {
            { description = "Interleaved (Stress Sort/Batch)", data = "interleaved" },
            { description = "Grouped (By Species)", data = "grouped" },
            { description = "Spread (Full 50x50)", data = "spread" },
        },
        default = "interleaved",
    },
    {
        name = "turf_mode",
        label = "Turf Mode",
        hover = "Single turf tests 1 ground layer; Multi tests 4 ground layers.",
        options =
        {
            { description = "Single Grass (1 Layer)", data = "single" },
            { description = "4 Quadrants (4 Layers)", data = "multi" },
        },
        default = "single",
    },
    {
        name = "auto_bench",
        label = "Auto-Run Benchmark On Join",
        hover = "Automatically runs the 9-scenario benchmark suite 3 seconds after joining.",
        options =
        {
            { description = "Enabled", data = true },
            { description = "Disabled (Manual F8)", data = false },
        },
        default = true,
    },
}
