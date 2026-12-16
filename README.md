# AutoNoelle-DST-Suite

非侵入式《饥荒联机版》(Don't Starve Together) 跨平台原生 OpenGL 2.1 动态渲染合批优化套件与 11 场景自动化渲染基准测试 Mod（支持 macOS `libdst_batch.dylib` 与 Windows `opengl32.dll` 代理）。

不修改游戏本体二进制、`shaders.zip` 或贴图资源，在图形 API 层将 `anim`、`anim_skinned`、`anim_bloom`、`anim_bloom_skinned` 着色器下连续兼容状态的动画部件动态合并提交，大幅削减 Draw Call 与 GL 状态切换开销。

## 项目结构

```text
dst_native_batch/
├── CMakeLists.txt                   # 跨平台构建（macOS dylib / Windows opengl32.dll + ctest）
├── Makefile                         # macOS 快捷构建 -> build/
├── README.md
├── platform/                        # 平台抽象底座（所有补丁共享）
│   ├── gl_api.h                     # 跨平台 GL 类型/常量、DST_GL_APIENTRY、real_gl* 声明
│   ├── host.h / host.cpp            # 跨平台日志、Klei 用户目录、懒加载与生命周期初始化
│   ├── plugin_api.h                 # 主库 <-> 可选旁路插件 DLL/dylib 的 C ABI 接口
│   ├── sidecar_loader.h / .cpp      # 同目录可选插件按需加载器（缺失或关闭时安全降级）
│   ├── binary_hook.h                # 跨平台主镜像段扫描与虚表槽位原子 Hook 接口
│   ├── macos/
│   │   ├── binary_hook_macos.cpp    # Mach-O __TEXT/__DATA 特征码扫描与 __DATA 虚表 Hook
│   │   ├── entry_macos.mm           # DYLD_INTERPOSE + dlsym + ObjC flushBuffer
│   │   └── launch_dst.sh            # 携带 DYLD_INSERT_LIBRARIES 与 SteamAppId=322330 的启动脚本
│   └── win32/
│       ├── binary_hook_win32.cpp    # PE .text/.rdata 特征码扫描与 VirtualProtect 虚表 Hook
│       ├── entry_win32.cpp          # 安全 DllMain + System32\opengl32.dll 代理 + wgl* Hook
│       ├── opengl32_forwards.inc    # 其余标准 GL 1.1 函数转发清单
│       └── opengl32.def             # Windows opengl32.dll 完整导出表
├── patch/                           # 纯跨平台 C++17 功能补丁层
│   ├── registry.h / registry.cpp    # 补丁生命周期分发与共享 Hook 查找表
│   ├── anim_interp/                 # 可选独立产物：libdst_anim_interp.dylib / dst_anim_interp.dll
│   │   ├── anim_interp_math.h       # float16 编解码、2D Polar/TRS 分解插值与亚帧时钟
│   │   ├── anim_interp_patch.cpp    # 独立旁路插件入口（dst_plugin_init / dst_plugin_on_end_of_frame）
│   │   └── test_anim_interp.cpp     # 骨骼插值与实包 anim.bin 单元测试
│   └── batch/                       # GL 合批核心（纯 GL，不含二进制 Hook）
│       ├── batch_patch.h / .cpp     # V3-polish 原生合批补丁核心（14 纹理槽 + 16 材质槽 + 延迟状态）
│       └── test_batch_math.cpp      # 14 项单元测试
└── mod/
    └── render_bench_50x50/          # 11 场景自动化渲染基准测试 Mod（含 S4_EX 与 S9_megabase_interleaved）
        ├── modinfo.lua
        ├── modmain.lua
        └── modworldgenmain.lua
```

## V3-polish 核心架构（零额外显存）

- **CPU 热路径优化（`TryBatchDraw`）**
  - **按需计时**：默认关闭每帧 3~4 万次 `steady_clock::now()` 调用（可通过 `DST_BATCH_PROFILE=1` 按需开启自耗时统计）。
  - **`batch_key_version` O(1) 比对**：在 `ProgramState` 上维护批次键版本号，仅在影响 `BatchKey` 的 uniform 变化时递增，热路径跳过约 280B 构造与 `memcmp`。
  - **特化快路径 + 裸指针写入**：预分配 `verts`/`indices` 缓冲区，为非蒙皮 4 顶点 `GL_TRIANGLE_STRIP` Quad 与非索引线性绘制提供无查表快路径，索引路径特化 `GL_UNSIGNED_SHORT`。
- **`FlushBatch` 驱动层优化**
  - **专属 `batch_vao`**：按 `GL_VERSION` 优先使用 `APPLE_vertex_array_object`（macOS GL 2.1）或 Core VAO 绑定 28 字节交错顶点布局。
  - **Per-Program Uniform 差量缓存**：缓存上次提交的 `BatchPV`、矩阵、extents 等全局 uniform，相同批间跳过重复上传。
  - **精确尺寸 `GL_STREAM_DRAW`**：直接按当批实际大小提交，避免 Apple OpenGL-on-Metal 驱动下的大缓冲区 Copy-on-Write  stalls。
- **跨贴图与跨材质深度合批**
  - **14 纹理槽位**：保留 `GL_TEXTURE6..15` 为专用槽位，并借用空闲 `GL_TEXTURE0/1/2/5`（提交后自动还原）；将 `SAMPLER[3]`/`[4]` 重写为 `BATCH_LIGHTMAP_TEX` / `BATCH_OCEAN_TEX`，使总 sampler 保持在 16 以内。
  - **16 组材质槽位（`PARAMS` + `COLOUR_XFORM`）**：在 `anim`/`anim_skinned` 伴生着色器中引入 `BATCH_PARAMS[16]`、`BATCH_COLOUR_XFORM[16]` 与顶点材质索引 `BATCH_UV_SM.w`，彻底消除色调/高亮差异引起的切批（`col=0, par=0`）。
  - **延迟状态切批**：拆分逻辑态与真实 GL 状态，批内先改后改回的 `glUseProgram` / `glBlendFunc` / `glEnable` / `glDisable` / `glDepthMask` / `glColorMask` 不再打断合批，差异延迟到下次 Draw 或 GL 屏障前统一同步。

## macOS 编译与运行

```bash
# 编译 libdst_batch.dylib 与单元测试（产物输出到 build/）
make clean && make && make test

# 或使用 CMake 构建
cmake -B build_cmake && cmake --build build_cmake && ctest --test-dir build_cmake --output-on-failure

# 默认启动（已内置导出 SteamAppId=322330 防止 Steam 重启丢失注入）
./platform/macos/launch_dst.sh all

# 开启 TryBatchDraw 细粒度 CPU 耗时采样：
DST_BATCH_PROFILE=1 ./platform/macos/launch_dst.sh all

# 运行中热切换合批模式（off / telemetry / pigman / all）：
printf "all\n" > ~/Documents/Klei/DoNotStarveTogether/dst_batch_mode.txt

# 开关运行时骨骼动画补帧（默认按需加载同目录下的 libdst_anim_interp.dylib / dst_anim_interp.dll；
# 若同目录无该文件则日志记录“开启补间失败”并保持纯 GL 合批稳定运行；设 off 则连旁路库也不加载）：
DST_ANIM_INTERP=on ./platform/macos/launch_dst.sh all
printf "off\n" > ~/Documents/Klei/DoNotStarveTogether/dst_anim_interp.txt
```

运行日志输出到 `~/Documents/Klei/DoNotStarveTogether/dst_batch_stats.log`。

## Windows 编译与部署（`opengl32.dll` 代理）

### 1. 使用 MSVC（x64 开发者命令行，对应 Steam 默认的 `bin64\`）

```powershell
cmake -B build_win64 -G "Visual Studio 17 2022" -A x64
cmake --build build_win64 --config Release
ctest --test-dir build_win64 -C Release --output-on-failure
```

### 2. 或使用 MinGW-w64（本机 / 交叉编译）

```bash
cmake -B build_win64 -G Ninja -DCMAKE_SYSTEM_NAME=Windows -DCMAKE_CXX_COMPILER=x86_64-w64-mingw32-g++ -DCMAKE_BUILD_TYPE=Release
cmake --build build_win64
```

### 3. 部署运行

- 将生成的 `opengl32.dll` 复制到游戏目录的 `bin64\`（与 `dontstarve_steam_x64.exe` 同级；若使用 32 位则编 x86 版放 `bin\`）。
- 启动游戏即可自动加载（默认 `all` 全动画合批），支持通过环境变量 `DST_BATCH_MODE=all|off|telemetry|pigman` / `DST_BATCH_PROFILE=1` 或配置文件热切换：
  `%USERPROFILE%\Documents\Klei\DoNotStarveTogether\dst_batch_mode.txt`
- 日志路径：`%USERPROFILE%\Documents\Klei\DoNotStarveTogether\dst_batch_stats.log`。

## 扩展新补丁

1. 在 `patch/<new_patch>/` 下编写纯跨平台 C++17 逻辑（仅引入 `platform/gl_api.h` 和 `platform/host.h`，不直接包含 OS 头文件或裸调系统 GL 符号）。
2. 在 `patch/registry.h` 与 `patch/registry.cpp` 的 `OnInit()`、`OnEndOfFrame()`、`OnContextReset()` 及对应的静态内联 `Hook_gl*` 中挂载分发。
3. 将新源文件加入 `CMakeLists.txt` 的 `CORE_SOURCES` 与 `Makefile` 的 `SRCS`，macOS 与 Windows 双端即可共享同一底座自动生效。

---

## 11 场景实测基准对比（`OSX_STEAM` / Apple M4）

测试环境：`OSX_STEAM`，Apple M4，`GL_VERSION: 2.1 Metal - 91.7`，`Threaded Renderer: DISABLED`，测试世界 `425×425`（`Playable=2500` 地皮），含 100 建筑 + 300 地面物品 + 950 无 AI 生物（`TotalEnts=3579`，`S1` 为 `3580`），`S9_megabase_interleaved` 将 59 种去重生物与 20 种建筑共 ~79 种贴图全交错排布于 `40×25` 网格。

### 1. 11 场景帧率与帧时间对比

| 场景 | 原版 (`mode=off`) | 纯 V3 (`10-slot`) | V4 路线 A (`4×8K DXT5`) | **V3-polish (`14-tex + 16-mat`)** | 相对原版 | 场景说明 |
| --- | ---: | ---: | ---: | ---: | ---: | --- |
| `S0_empty_turf` | 56.78 FPS (17.61 ms) | 56.76 FPS (17.62 ms) | 56.77 FPS (17.61 ms) | **56.77 FPS** (17.61 ms) | -0.0% | 空地皮基线 |
| `S1_buildings_100` | 56.90 FPS (17.58 ms) | 56.76 FPS (17.62 ms) | 56.72 FPS (17.63 ms) | **56.87 FPS** (17.58 ms) | -0.1% | 100 种建筑 |
| `S2_creatures_interleaved` | 32.63 FPS (30.64 ms) | 58.31 FPS (17.15 ms) | 55.86 FPS (17.90 ms) | **58.64 FPS** (17.05 ms, P95 17.28) | **+79.7%** | 百种实体全交错重压 |
| `S3_creatures_grouped` | 32.75 FPS (30.54 ms) | 57.36 FPS (17.43 ms) | 55.17 FPS (18.13 ms) | **58.45 FPS** (17.11 ms) | **+78.5%** | 百种实体分组重压 |
| `S4_creatures_single_atlas` | 41.86 FPS (23.89 ms) | 59.03 FPS (16.94 ms) | 53.94 FPS (18.54 ms) | **58.37 FPS** (17.13 ms, P95 17.36) | **+39.4%** | 单一生物同图集同步 `idle_loop` |
| `S4_EX` | 44.40 FPS (22.52 ms) | 59.26 FPS (16.87 ms) | 59.62 FPS (16.77 ms) | **58.08 FPS** (17.22 ms, P95 17.46) | **+30.8%** | 4 动作交错 + 32 相位 + 4 朝向 |
| `S5_creatures_anim_paused` | 42.61 FPS (23.47 ms) | 59.51 FPS (16.80 ms) | 55.05 FPS (18.16 ms) | **58.28 FPS** (17.16 ms, P95 17.37) | **+36.8%** | 生物暂停动画 |
| `S6_creatures_hidden` | 56.68 FPS (17.64 ms) | 56.82 FPS (17.60 ms) | 56.92 FPS (17.57 ms) | **56.84 FPS** (17.59 ms) | +0.3% | 隐藏全部生物 |
| `S7_creatures_fastanim_off` | 33.26 FPS (30.07 ms) | 58.07 FPS (17.22 ms) | 56.06 FPS (17.84 ms) | **58.46 FPS** (17.11 ms) | **+75.8%** | 关闭 FastAnims |
| `S8_frame_profiler` | 33.44 FPS (29.90 ms) | 57.08 FPS (17.52 ms) | 56.24 FPS (17.78 ms) | **58.35 FPS** (17.14 ms) | **+74.5%** | 帧剖析模式 |
| `S9_megabase_interleaved` | 28.00 FPS (35.71 ms) | 51.21 FPS (19.53 ms) | 49.75 FPS (20.10 ms) | **57.99 FPS** (17.25 ms, P50 16.92) | **+107.1%** | **79 种贴图全交错大基地（~20.7K 图元）** |

### 2. 批数、切批原因与提交耗时对比（`dst_batch_stats.log` 抽样）

| 场景 / 视角 | 纯 V3 (`10-slot`) | V4-A (`4×8K DXT5`) | **V3-polish (`14-tex + 16-mat`)** | 批数降幅 (vs V3) | `avg_tex/b` | `flush_ms/f` | 切批分布 (`prog / tex / col / par / st`) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| 默认玩家视角 (`6.36K`) | 96.0 批 | 57.0 批 | **47.0 批** | **-51.0%** | 10.81 | **0.50 ms** | `14 / 31 / 0 / 0 / 2` |
| `S1` 100 建筑 (`2.61K`) | 119.0 批 | 54.0 批 | **82.0 批** | **-31.1%** | 9.48 | **0.91 ms** | `28 / 45 / 0 / 0 / 8` |
| `S2` 百种实体交错 (`16.66K`) | 256.0 批 | 140.0 批 | **132.0 批** | **-48.4%** | 11.24 | **1.23 ms** | `34 / 95 / 0 / 0 / 2` |
| `S3` 百种实体分组 (`17.12K`) | 267.0 批 | 150.0 批 | **129.0 批** | **-51.7%** | 10.81 | **1.23 ms** | `40 / 86 / 0 / 0 / 2` |
| `S4` 单图集重压 (`12.91K`) | 192.0 批 | 165.0 批 | **93.0 批** | **-51.6%** | 4.35 | **0.98 ms** | `70 / 17 / 0 / 0 / 2` |
| `S9` 79 贴图大基地 (`20.66K`) | 288.0 批 | 171.3 批 | **174.7 批** | **-39.3%** | 9.49 | **1.51 ms** | `77 / 94 / 0 / 0 / 2` |
