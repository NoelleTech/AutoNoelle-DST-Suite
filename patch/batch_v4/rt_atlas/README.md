# AutoNoelle-DST-Suite

非侵入式《饥荒联机版》(Don't Starve Together) macOS 原生 OpenGL 2.1 动态渲染合批优化套件与 10 场景自动化渲染基准测试 Mod。

不修改游戏本体二进制、`shaders.zip` 或贴图资源，通过 `DYLD_INSERT_LIBRARIES` 注入 `libdst_batch.dylib`，在图形 API 层将 `anim`、`anim_skinned`、`anim_bloom`、`anim_bloom_skinned` 着色器下连续相同状态的动画部件动态合并提交，大幅削减 Draw Call 与 GL 状态切换开销。

## 核心演进架构（V2 / V3 / V4）

- **V2 同图集合批**：单批锁定单一 `tex0`，对连续相同图集、matrix/color/params 兼容的动画图元合并 VBO/IBO 提交。
- **V3 多纹理槽跨贴图合批（推荐日常启用，`DST_RT_ATLAS_SIZE=0`）**：单批收集最多 **10 个纹理单元槽位**（`tex0` + `9` 个动态采样槽），注入 fragment shader 按顶点属性路由采样，彻底跨越“相邻实体图集不同就打断合批”的瓶颈，且直接使用原生压缩贴图（DXT5，1 B/px）。
- **V4 GPU FBO RT 动态图集（实验分支 `feat/v4-rt-dynamic-atlas`）**：构建 `16384×16384`（或 `8192×8192`）RGBA8 Render Target（5 级 mip，64×64 瓦片网格），逐 mip 通过 FBO Blit 将热点动画图集动态晋升并驻留到单张大 RT（含 LRU 淘汰 + V3 混合回退），实测 **100% 消除贴图切批（`tex=0`）**，Draw Call 在 V3 基础上再降 **40%~55%**。

## 目录结构

- `dst_batch.cpp`：V2/V3/V4 原生合批器（延迟 uniform 同步、冗余 GL 状态抑制、单批动态 VBO/IBO、`DynamicRTAtlas`、`-[NSOpenGLContext flushBuffer]` 帧边界 hook）
- `Makefile`：编译 `x86_64` 架构 `libdst_batch.dylib` 与 `test_batch_math`
- `test_batch_math.cpp`：KTEX Mip 哈希、列主序矩阵乘法、蒙皮骨骼解码、Triangle Strip 绕序与动态 RT 图集瓦片/LRU 单元测试（7 项测试）
- `launch_dst_batched.sh`：携带 `DYLD_INSERT_LIBRARIES` 与 `DST_BATCH_MODE` 的启动脚本（默认 `pigman`，可选 `all` / `telemetry` / `off`）
- `bench_mod_snapshot/`：`render_bench_50x50` 测试 Mod 快照（`425×425` 世界 / `2500` 可玩地皮、100 建筑类型 + 300 地面物品 + 950 无 AI 生物、自动采集 10 场景含 `S4_EX`）

## 编译与单元测试

```bash
make clean && make all && make test
```

## 启动、参数与热切换

```bash
# 1. 日常推荐：纯 V3（10 纹理槽 + 零额外显存开销）
DST_RT_ATLAS_SIZE=0 SteamAppId=322330 ./launch_dst_batched.sh all

# 2. 实验性 V4：启用 16K RT 动态图集（可选 8192 / 16384，默认 16384）
DST_RT_ATLAS_SIZE=16384 SteamAppId=322330 ./launch_dst_batched.sh all

# 3. 运行中热切换合批模式（off / telemetry / pigman / all）：
printf "all\n" > ~/Documents/Klei/DoNotStarveTogether/dst_batch_mode.txt
```

运行日志与每帧合批统计输出到 `~/Documents/Klei/DoNotStarveTogether/dst_batch_stats.log`。

---

## 百种实体同场三方基准对比（原版 vs 纯 V3 vs V4 16K RT）

同一存档同条件对比：
- **测试环境**：`OSX_STEAM`，Apple M4，`GL_VERSION: 2.1 Metal - 91.7`，`Threaded Renderer: DISABLED`
- **测试存档**：`Map: 425x425 (Playable=2500) | Buildings=100 | Items=300 | Creatures=950 | TotalEnts=3579`（`S1` 为 `Ents=3580`）
- **对比版本**：
  1. **原版对照**：`mode=off` + `DST_RT_ATLAS_SIZE=0`
  2. **纯 V3 10 纹理槽**：`mode=all` + `DST_RT_ATLAS_SIZE=0`
  3. **V4 16K RT 动态图集**：`mode=all` + `DST_RT_ATLAS_SIZE=16384`（5 mips，64×64 tiles）

### 1. 10 场景帧率与帧时间对比

| 场景 | 原版 (`mode=off`) | 纯 V3 (`10-slot`) | V4 (`16K RT`) | V3 vs 原版 | V4 vs 原版 | 场景说明 |
| --- | ---: | ---: | ---: | ---: | ---: | --- |
| `S0_empty_turf` | 56.99 FPS (17.55 ms) | 56.90 FPS (17.57 ms) | 56.87 FPS (17.59 ms) | -0.2% | -0.2% | 空地皮基线 |
| `S1_buildings_100` | 57.30 FPS (17.45 ms) | 56.92 FPS (17.57 ms) | 56.80 FPS (17.60 ms) | -0.7% | -0.9% | 100 建筑 |
| `S2_creatures_interleaved` | 30.94 FPS (32.33 ms, P95 37.19) | **52.63 FPS** (19.00 ms, P95 23.20) | 51.20 FPS (19.53 ms, P95 22.58) | **+70.1%** | +65.5% | 多种生物交错重压（全图集混合） |
| `S3_creatures_grouped` | 31.52 FPS (31.73 ms, P95 36.21) | **51.93 FPS** (19.26 ms, P95 23.93) | 45.74 FPS (21.86 ms, P95 26.46) | **+64.8%** | +45.1% | 多种生物分组重压 |
| `S4_creatures_single_atlas` | 39.15 FPS (25.54 ms, P95 29.96) | **53.22 FPS** (18.79 ms, P95 23.57) | 45.94 FPS (21.77 ms, P95 26.63) | **+35.9%** | +17.3% | 单一生物同图集同步 `idle_loop` |
| `S4_EX` | 41.31 FPS (24.21 ms, P95 29.99) | **57.53 FPS** (17.38 ms, P95 21.52) | 54.88 FPS (18.22 ms, P95 21.97) | **+39.3%** | +32.8% | 4 动作交错 + 32 相位 + 4 朝向均匀 |
| `S5_creatures_anim_paused` | 39.19 FPS (25.52 ms) | **54.65 FPS** (18.30 ms) | 47.11 FPS (21.23 ms) | **+39.4%** | +20.2% | 生物暂停动画 |
| `S6_creatures_hidden` | 56.87 FPS (17.58 ms) | 56.98 FPS (17.55 ms) | 56.93 FPS (17.57 ms) | +0.2% | +0.1% | 隐藏全部生物 |
| `S7_creatures_fastanim_off` | 31.65 FPS (31.60 ms) | **52.89 FPS** (18.91 ms) | 48.84 FPS (20.47 ms) | **+67.1%** | +54.3% | 关闭 FastAnims |
| `S8_frame_profiler` | 31.29 FPS (31.96 ms) | **52.92 FPS** (18.89 ms) | 48.94 FPS (20.43 ms) | **+69.1%** | +56.4% | 帧剖析模式 |

### 2. Draw Call 与切批原因实测（`dst_batch_stats.log` 抽样）

| 场景 / 视角 | 纯 V3（输入图元 -> 输出批次） | V4 16K RT（输入图元 -> 输出批次） | V4 相对 V3 批数降幅 | V3 `tex` 切批 | V4 `tex` 切批 | V4 RT 命中率 / 驻留 |
| --- | ---: | ---: | ---: | ---: | ---: | --- |
| 默认玩家视角 | `6,356.2 -> 95.0` (-98.5%) | **`6,361.9 -> 58.0`** (-99.1%) | **-38.9%** | `tex=39` | **`tex=0`** | `100.0%` (`83` 张 / `2,500` tiles) |
| `S1` 100 建筑 | `2,606.0 -> 119.0` (-95.4%) | **`2,608.1 -> 54.0`** (-97.9%) | **-54.6%** | `tex=65` | **`tex=0`** | `99.6%` (`339` 张 / `3,549` tiles) |
| `S2` 多生物交错 | `16,664.9 -> 254.0` (-98.5%) | **`16,683.1 -> 141.0`** (-99.2%) | **-44.5%** | `tex=114` | **`tex=0`** | `91.8%` (`169` 张 / `3,424` tiles) |
| `S3` 多生物分组 | `17,125.7 -> 270.0` (-98.4%) | **`17,114.0 -> 152.0`** (-99.1%) | **-43.7%** | `tex=119` | **`tex=0`** | `91.1%` (`166` 张 / `3,392` tiles) |
| `S4` 单图集重压 | `12,908.7 -> 194.0` (-98.5%) | **`12,907.7 -> 167.0`** (-98.7%) | **-13.9%** | `tex=25` | **`tex=0`** | `100.0%` (`166` 张 / `3,392` tiles) |

### 3. 工程结论与性能瓶颈解析

1. **V3 已带来跨代级帧率飞跃**：在最重压的交错/分组百种生物场景（`S2`/`S3`/`S7`/`S8`），纯 V3 将帧率从 **30.94~31.65 FPS** 直接拉升至 **51.93~52.92 FPS（+64.8%~+70.1%）**，P95 帧时间由 **36~37 ms** 降至 **23 ms** 级别。
2. **V4 达成了极致的纹理合批目标（`tex=0`）**：`16K×16K` RT 成功承载高达 **339 张** 驻留动画贴图（命中率 **91.1%~100.0%**），将 `S2` 的 `tex=114`、`S3` 的 `tex=119`、`S1` 的 `tex=65` 全部压至 **0**，总 Draw Call 从 ~1.7 万先降到 ~250（V3）再砍半到 **54~152 批**。
3. **为什么当前版本中纯 V3 的 FPS 反超 V4 16K RT？**
   - **渲染瓶颈已转移**：当 Draw Call 从 `16,700` 降到 `254` 后，继续压到 `141` 所省下的 GL API 提交时间已经极微；此时剩余打断原因主要为 `PARAMS`（`par=75~84`，UV/裁剪参数变化）、`COLOUR_XFORM`（`col=24~28`）和纹理槽状态切换（`st=37~77`）。
   - **压缩贴图 vs RGBA8 采样带宽**：DST 原生贴图为 DXT5 压缩格式（1 B/px），而 V4 RT 需使用 `RGBA8`（4 B/px）且 `16K×16K` 5 级 mip 占用约 **1.33 GB** 显存，大屏高密叠加透明混合下 GPU 纹理采样/带宽及 L2 局部性成本高于直接采样小尺寸原生 DXT5 贴图。
   - **V4 热路径锁开销**：当前 V4 `TryBatchDraw` 中每次绘制多次获取 `g_tex_meta_mutex`（约 `4~6 ms/f` CPU 合批耗时，`batch_cpu_ms` 略高于无锁或极轻量的 V3 路径）。
4. **日常使用建议**：当前阶段日常游玩与高并发百种实体同屏推荐 **`DST_RT_ATLAS_SIZE=0`（纯 V3 10 纹理槽）**，兼具最高帧率（~52~57 FPS）、最小显存占用和稳定低 P95 延迟；`feat/v4-rt-dynamic-atlas` 分支保留作为 V4 GPU 动态图集方案基线（后续若需继续压榨 Draw Call，可搭配 per-draw SSBO/UBO 消除 `PARAMS`/`COLOUR_XFORM` 切批，并将 V4 降为 `8K` 或按热点阈值触发、元数据改无锁表）。

---

## 历史参考：V2 实测基准数据（10 种生物各 100 只测试世界）

早期测试世界（100 个建筑 + 1,000 只无 AI 生物，10 种各 100 只）下 V2 同图集合批对比：

| 场景 | `mode=pigman` (仅合批猪人) | `mode=all` (全动画图集自动合批) | 说明 |
| --- | ---: | ---: | --- |
| `S0_empty_turf` | 56.96 FPS (17.56 ms) | 56.86 FPS (17.59 ms) | 空地皮基线 |
| `S1_buildings_100` | 56.97 FPS (17.55 ms) | 57.07 FPS (17.52 ms) | 100 建筑 |
| `S2_creatures_interleaved` | 26.30 FPS (38.02 ms) | **37.77 FPS** (26.47 ms, +43.6%) | 10 种生物交错（`20,974 -> 1,016` 批） |
| `S3_creatures_grouped` | 27.66 FPS (36.16 ms) | **40.69 FPS** (24.58 ms, +47.1%) | 10 种生物分组（`19,894 -> 798` 批） |
| `S4_creatures_single_atlas` | **57.22 FPS** (17.48 ms) | 55.06 FPS (18.16 ms) | 1,000 猪人同步 `idle_loop`（`pigman` 下 `12,912 -> 28` 批） |
| `S4_EX` | 55.49 FPS (18.02 ms) | **58.02 FPS** (17.24 ms, P95 19.71 ms) | 1,000 猪人 4 动作交错 + 32 相位 + 4 朝向均匀（`pigman` 下 `11,875 -> 24` 批） |
| `S5_creatures_anim_paused` | 56.97 FPS (17.55 ms) | 56.63 FPS (17.66 ms) | 1,000 猪人暂停动画 |
| `S6_creatures_hidden` | 56.94 FPS (17.56 ms) | 56.89 FPS (17.58 ms) | 隐藏全部生物 |
| `S7_creatures_fastanim_off` | 23.83 FPS (41.96 ms) | **36.71 FPS** (27.24 ms, +54.0%) | 关闭 FastAnims |
| `S8_frame_profiler` | 25.60 FPS (39.06 ms) | **36.49 FPS** (27.40 ms, +42.5%) | 帧剖析模式 |

## 后续路线

- **参数与矩阵下沉顶点属性 / UBO**：消除剩余 `par=75~84` 与 `col=24~28` 切批，进一步逼近零状态打断。
- **V4 无锁元数据与 8K 自适应模式**：消除 `g_tex_meta_mutex` 热路径锁并降低 RT 采样带宽。
- **Windows OpenGL / DLL 移植版**
