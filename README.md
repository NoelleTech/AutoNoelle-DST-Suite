# AutoNoelle-DST-Suite

非侵入式《饥荒联机版》(Don't Starve Together) 跨平台原生 **V3 渲染动态合批**优化套件与 11 场景自动化渲染基准测试 Mod，支持：

- **Windows LuaJIT2 原生插件（推荐）**：`plugin_dst_batch.dll`（通过 DontStarveLuaJit2 Plugin SDK v1 挂载，自动适配 Vulkan / D3D11 / D3D9 ANGLE 后端，纯 V3 合批，仅保留开关）
- **Windows Steam ANGLE 代理**：`libGLESv2.dll` + `libEGL.dll`
- **Windows OpenGL 代理**：`opengl32.dll`
- **macOS OpenGL 2.1 注入**：`libdst_batch.dylib`

不修改游戏本体二进制、`shaders.zip` 或贴图资源，在图形 API 层与渲染热路径中对 `anim`、`anim_skinned`、`anim_bloom`、`anim_bloom_skinned` 及地面块（`ground`）执行 **V3 动态多纹理合批 + GPU Mega-VBO + 引擎热路径直通优化**。主 DLL 已移出 V4 图集模式热切与帧率解锁功能，仅保留 V3 合批及开关控制。

## 项目结构

```text
AutoNoelle-DST-Suite/
├── CMakeLists.txt                       # 跨平台构建（Windows 5 产物 / macOS 2 产物 + ctest）
├── Makefile                             # macOS 快捷构建 -> build/
├── README.md
├── .github/workflows/build.yml          # Windows (x64/x86) + macOS CI 构建与导出校验
├── src/                                 # 核心源码（纯 V3 合批）
│   ├── batch/                           # V3 渲染合批与引擎热路径优化核心
│   │   ├── batch_patch.h / .cpp         # V3 动态多纹理合批、GPU Mega-VBO、地面合批与 anim+bloom 合并
│   │   ├── engine_opt_patch.h / .cpp    # Win64 ShaderApply 缓存、DrawPrimitives/Ground 直通与 AnimRenderNode 内存池
│   │   └── registry.h / .cpp            # 补丁生命周期分发、状态心跳与共享 GL Hook 查找表
│   └── platform/                        # 平台抽象底座与各平台入口
│       ├── gl_api.h                     # 跨平台 GL/GLES 类型、常量与 real_gl* 函数指针表
│       ├── config_parse.h               # 统一配置解析（环境变量 / JSON 设置 / 文本开关）
│       ├── host.h / .cpp                # 跨平台日志、Klei 用户目录、状态心跳与生命周期初始化
│       ├── plugin_api.h                 # 主库 <-> 可选旁路插件 C ABI 接口
│       ├── sidecar_loader.h / .cpp      # 同目录可选旁路插件按需加载器（仅代理模式使用）
│       ├── binary_hook.h                # 跨平台主镜像段扫描与虚表槽位原子 Hook 接口
│       ├── macos/
│       │   ├── binary_hook_macos.cpp    # Mach-O __TEXT/__DATA 特征码扫描与 __DATA 虚表 Hook
│       │   ├── entry_macos.mm           # DYLD_INTERPOSE + dlsym + ObjC flushBuffer
│       │   └── launch_dst.sh            # 携带 DYLD_INSERT_LIBRARIES 与 SteamAppId=322330 的启动脚本
│       └── win32/
│           ├── entry_jit2_plugin.cpp    # DontStarveLuaJit2 Plugin SDK v1 原生插件（主 DLL：plugin_dst_batch.dll）
│           ├── pe_iat_util.h            # PE IAT 遍历与原子改写工具
│           ├── binary_hook_win32.cpp    # PE .text/.rdata 特征码扫描与 VirtualProtect 虚表 Hook
│           └── proxy/                   # 兼容代理 DLL（opengl32.dll / libGLESv2.dll / libEGL.dll）
│               ├── entry_angle_gles2.cpp
│               ├── entry_angle_egl.cpp
│               ├── entry_win32.cpp
│               ├── angle_gles2_forwards.inc
│               ├── angle_egl_forwards.inc
│               ├── opengl32_forwards.inc
│               ├── libGLESv2.def / libEGL.def / opengl32.def
├── archive/                             # 归档保留模块（未编入主 DLL，文件完整保留）
│   ├── batch_v4/                        # 归档 V4 动态图集模块（DXT5 数组图集 & GPU RT 四叉树图集）
│   │   ├── v4_atlases.h
│   │   └── dxt5_atlas_alloc.h
│   ├── fps_unlock/                      # 归档帧率解锁模块（已从 DLL 移出）
│   │   └── fps_unlock_patch.h / .cpp
│   └── anim_interp/                     # 可选独立骨骼补帧旁路插件（dst_anim_interp）
│       ├── anim_interp_math.h
│       ├── anim_interp_win64_resolver.h
│       └── anim_interp_patch.cpp
├── tests/                               # 单元测试（ctest）
│   ├── test_batch_math.cpp              # 数学、分配器、压缩与拓扑单元测试
│   ├── test_host_config.cpp             # 配置解析与开关优先级单元测试
│   └── test_anim_interp.cpp             # 骨骼插值单元测试
└── mod/                                 # DST 客户端模组与插件包（仅保留合批开关）
    ├── dst_render_batch/                # 独立客户端 Mod + LuaJIT2 原生插件包（放 DST/mods/dst_render_batch/）
    ├── plugin_dst_batch/                # LuaJIT2 内置双入口插件包（放 DontStarveLuaJit2/plugins/plugin_dst_batch/）
    ├── dst_native_settings/             # 独立客户端设置 Mod（供 opengl32/ANGLE/macOS 代理开关合批）
    └── render_bench_50x50/              # 11 场景自动化渲染基准测试 Mod（含 S4_EX 与 S9_megabase_interleaved）
```

## 核心 V3 合批架构（仅开关，无模式热切）

- **V3 动态多纹理合批（零额外显存）**
  - 按硬件 `GL_MAX_TEXTURE_IMAGE_UNITS` 动态扩展至 **14 ~ 26 个纹理采样槽**（GL 2.1 / ES 2.0 16 单元下使用 10 专用 + 4 借用 = 14 槽；ES 3.0 32 单元下使用多达 26 个零还原专用槽），配 `16` 组材质槽（`BATCH_PARAMS` + `BATCH_COLOUR_XFORM`）、`24B` 紧凑交错顶点、`batch_key_version` O(1) 状态比对、代际时间戳 O(1) 纹理槽去重与延迟 GL 状态同步。
- **ES 3.0+ GPU-Driven Mega-VBO + Multi-Draw**
  - 静态动画与地面块通过持久化 Mega-VBO + `GL_ANGLE_multi_draw` / `glMultiDrawArraysIndirectEXT` 零顶点拷贝提交，并支持 `anim` 与 `anim_bloom` 跨程序同批合并。
- **Win64 引擎热路径直通优化**
  - `ShaderApply` 缓存、`DrawPrimitives`/`DrawPrimAlt` 直通合批器与 `AnimRenderNode` 无锁 Slab 内存池。
- **开关控制**
  - Mod 配置项仅保留启用/禁用插件开关；游戏内「设置 → 画面」提供 V3 合批开关（开启 / 关闭，约 1 秒生效），不再包含 V4 图集模式切换或帧率解锁选项。

## macOS 编译与运行

```bash
# 编译 libdst_batch.dylib、libdst_anim_interp.dylib 与单元测试（产物输出到 build/）
make clean && make && make test

# 或使用 CMake 构建
cmake -B build_cmake && cmake --build build_cmake && ctest --test-dir build_cmake --output-on-failure

# 默认启动（已内置导出 SteamAppId=322330 防止 Steam 重启丢失注入）
./src/platform/macos/launch_dst.sh on

# 运行中开关合批（on / off）：
printf "on\n" > ~/Documents/Klei/DoNotStarveTogether/dst_batch_mode.txt
```

运行日志输出到 `~/Documents/Klei/DoNotStarveTogether/dst_batch_stats.log`。

## Windows 编译与部署

### 1. 使用 MSVC 构建（x64 对应 `bin64\`，Win32 对应 `bin\`）

```powershell
cmake -B build_win64 -G "Visual Studio 17 2022" -A x64
cmake --build build_win64 --config Release
ctest --test-dir build_win64 -C Release --output-on-failure
```

构建将产出 5 个静态链接 CRT 的 DLL：
- `plugin_dst_batch.dll`（主 DLL：LuaJIT2 原生插件，纯 V3 合批 `DST_BATCH_ONLY=1`）
- `libGLESv2.dll` + `libEGL.dll`（Steam ANGLE 代理，纯 V3 合批）
- `opengl32.dll`（OpenGL 代理，纯 V3 合批）
- `dst_anim_interp.dll`（归档可选骨骼补帧旁路插件）

### 2. 部署方式（三选一）

1. **DontStarveLuaJit2 原生插件（推荐，Windows x64）**：
   - **独立 Mod 方式**：将 `mod/dst_render_batch/` 复制到 `<DST>/mods/dst_render_batch/`，并将 `build_win64/Release/plugin_dst_batch.dll` 放入该目录，在游戏模组列表中启用即可。
   - **内置插件方式**：将 `mod/plugin_dst_batch/` 与 `plugin_dst_batch.dll` 放入 `DontStarveLuaJit2/plugins/plugin_dst_batch/`。
2. **Steam ANGLE 代理**：
   - 将游戏目录 `bin64\` 下的原版 `libGLESv2.dll`、`libEGL.dll` 分别重命名为 `libGLESv2_orig.dll`、`libEGL_orig.dll`，再放入编译产物 `libGLESv2.dll`、`libEGL.dll`，配合 `mod/dst_native_settings/` 在游戏内开关。
3. **OpenGL 代理**：
   - 将 `opengl32.dll` 放入 `bin64\`（32 位放入 `bin\`），配合 `mod/dst_native_settings/` 使用。

支持通过环境变量 `DST_BATCH_MODE=on|off` / `DST_BATCH_PROFILE=1` 或配置文件开关：
`%USERPROFILE%\Documents\Klei\DoNotStarveTogether\dst_batch_mode.txt`；日志路径：`dst_batch_stats.log`。

---

## 11 场景实测基准对比（`OSX_STEAM` / Apple M4）

测试环境：`OSX_STEAM`，Apple M4，`GL_VERSION: 2.1 Metal - 91.7`，`Threaded Renderer: DISABLED`，测试世界 `425×425`（`Playable=2500` 地皮），含 100 建筑 + 300 地面物品 + 950 无 AI 生物（`TotalEnts=3579`，`S1` 为 `3580`），`S9_megabase_interleaved` 将 59 种去重生物与 20 种建筑共 ~79 种贴图全交错排布于 `40×25` 网格。

### 1. 11 场景帧率与帧时间对比

| 场景 | 原版 (`off`) | 纯 V3 (`10-slot`) | **V3-polish (`14-tex + 16-mat`)** | 相对原版 | 场景说明 |
| --- | ---: | ---: | ---: | ---: | --- |
| `S0_empty_turf` | 56.78 FPS (17.61 ms) | 56.76 FPS (17.62 ms) | **56.77 FPS** (17.61 ms) | -0.0% | 空地皮基线 |
| `S1_buildings_100` | 56.90 FPS (17.58 ms) | 56.76 FPS (17.62 ms) | **56.87 FPS** (17.58 ms) | -0.1% | 100 种建筑 |
| `S2_creatures_interleaved` | 32.63 FPS (30.64 ms) | 58.31 FPS (17.15 ms) | **58.64 FPS** (17.05 ms, P95 17.28) | **+79.7%** | 百种实体全交错重压 |
| `S3_creatures_grouped` | 32.75 FPS (30.54 ms) | 57.36 FPS (17.43 ms) | **58.45 FPS** (17.11 ms) | **+78.5%** | 百种实体分组重压 |
| `S4_creatures_single_atlas` | 41.86 FPS (23.89 ms) | 59.03 FPS (16.94 ms) | **58.37 FPS** (17.13 ms, P95 17.36) | **+39.4%** | 单一生物同图集同步 `idle_loop` |
| `S4_EX` | 44.40 FPS (22.52 ms) | 59.26 FPS (16.87 ms) | **58.08 FPS** (17.22 ms, P95 17.46) | **+30.8%** | 4 动作交错 + 32 相位 + 4 朝向 |
| `S5_creatures_anim_paused` | 42.61 FPS (23.47 ms) | 59.51 FPS (16.80 ms) | **58.28 FPS** (17.16 ms, P95 17.37) | **+36.8%** | 生物暂停动画 |
| `S6_creatures_hidden` | 56.68 FPS (17.64 ms) | 56.82 FPS (17.60 ms) | **56.84 FPS** (17.59 ms) | +0.3% | 隐藏全部生物 |
| `S7_creatures_fastanim_off` | 33.26 FPS (30.07 ms) | 58.07 FPS (17.22 ms) | **58.46 FPS** (17.11 ms) | **+75.8%** | 关闭 FastAnims |
| `S8_frame_profiler` | 33.44 FPS (29.90 ms) | 57.08 FPS (17.52 ms) | **58.35 FPS** (17.14 ms) | **+74.5%** | 帧剖析模式 |
| `S9_megabase_interleaved` | 28.00 FPS (35.71 ms) | 51.21 FPS (19.53 ms) | **57.99 FPS** (17.25 ms, P50 16.92) | **+107.1%** | **79 种贴图全交错大基地（~20.7K 图元）** |

### 2. 批数、切批原因与提交耗时对比（`dst_batch_stats.log` 抽样）

| 场景 / 视角 | 纯 V3 (`10-slot`) | **V3-polish (`14-tex + 16-mat`)** | 批数降幅 (vs 10-slot) | `avg_tex/b` | `flush_ms/f` | 切批分布 (`prog / tex / col / par / st`) |
| --- | ---: | ---: | ---: | ---: | ---: | --- |
| 默认玩家视角 (`6.36K`) | 96.0 批 | **47.0 批** | **-51.0%** | 10.81 | **0.50 ms** | `14 / 31 / 0 / 0 / 2` |
| `S1` 100 建筑 (`2.61K`) | 119.0 批 | **82.0 批** | **-31.1%** | 9.48 | **0.91 ms** | `28 / 45 / 0 / 0 / 8` |
| `S2` 百种实体交错 (`16.66K`) | 256.0 批 | **132.0 批** | **-48.4%** | 11.24 | **1.23 ms** | `34 / 95 / 0 / 0 / 2` |
| `S3` 百种实体分组 (`17.12K`) | 267.0 批 | **129.0 批** | **-51.7%** | 10.81 | **1.23 ms** | `40 / 86 / 0 / 0 / 2` |
| `S4` 单图集重压 (`12.91K`) | 192.0 批 | **93.0 批** | **-51.6%** | 4.35 | **0.98 ms** | `70 / 17 / 0 / 0 / 2` |
| `S9` 79 贴图大基地 (`20.66K`) | 288.0 批 | **174.7 批** | **-39.3%** | 9.49 | **1.51 ms** | `77 / 94 / 0 / 0 / 2` |
