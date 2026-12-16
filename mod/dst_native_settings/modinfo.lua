local is_zh = (locale == "zh" or locale == "zhr" or locale == "zht")

name = is_zh and "原生渲染设置 (暂定名)" or "Native Render Settings (WIP)"
description = is_zh
    and "纯客户端设置模组：将原生渲染合批与骨骼动画补帧开关直接嵌入「设置 → 画面」页，无需重启游戏即可热切换（约 0.5 秒生效），并实时显示原生模块加载状态。"
    or "Client-only settings mod that embeds Native GL Batching and Skeletal Anim Interpolation toggles directly into Settings -> Graphics with ~0.5s hot-apply and live module status."
author = "Antigravity"
version = "0.1.0"

api_version = 10
dst_compatible = true
dont_starve_compatible = false
reign_of_giants_compatible = false
shipwrecked_compatible = false

all_clients_require_mod = false
client_only_mod = true
priority = -100

configuration_options = {}
