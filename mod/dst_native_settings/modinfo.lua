local is_zh = (locale == "zh" or locale == "zhr" or locale == "zht")

name = is_zh and "原生渲染设置 (暂定名)" or "Native Render Settings (WIP)"
description = is_zh
    and "纯客户端设置模组：将原生 V3 渲染合批开关直接嵌入「设置 → 画面」页，无需重启游戏即可开关，并实时显示原生合批状态。"
    or "Client-only settings mod that embeds a Native V3 GL Batching On/Off toggle directly into Settings -> Graphics with live status."
author = "Antigravity"
version = "0.2.0"

api_version = 10
dst_compatible = true
dont_starve_compatible = false
reign_of_giants_compatible = false
shipwrecked_compatible = false

all_clients_require_mod = false
client_only_mod = true
priority = -100

configuration_options = {}
