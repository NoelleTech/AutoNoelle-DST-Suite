# AutoNoelle-DST-Suite

非侵入式《饥荒联机版》(Don't Starve Together) macOS 原生 OpenGL 2.1 动态渲染合批优化套件与 11 场景自动化渲染基准测试 Mod。

不修改游戏本体二进制、`shaders.zip` 或贴图资源，通过 `DYLD_INSERT_LIBRARIES` 注入 `libdst_batch.dylib`，在图形 API 层将 `anim`、`anim_skinned`、`anim_bloom`、`anim_bloom_skinned` 着色器下连续相同状态的动画部件动态合并提交，大幅削减 Draw Call 与 GL 状态切换开销。

## 核心演进架构（V2 / V3 / V4）

- **V2 同图集合批**：单批锁定单一 `tex0`，对连续相同图集、matrix/color/params 兼容的动画图元合并 VBO/IBO 提交。
- **V3 多纹理槽跨贴图合批（Apple M4 日常首选，`DST_DXT5_ATLAS_PAGES=0`）**：单批收集最多 **10 个纹理单元槽位**（`tex0` + `9` 个动态采样槽），注入 fragment shader 按顶点属性路由采样，直接采样原生 DXT5 小贴图，无需额外显存即享最优硬件纹理缓存局部性。
- **V4 路线 A：多页 8K DXT5 压缩动态图集（分支 `feat/v4-dxt5-dynamic-atlas`，默认启用 4 页）**：
  - 分配最多 **4 页 `8192×8192` 原生 `GL_COMPRESSED_RGBA_S3TC_DXT5_EXT`**（5 级 mip，每页 ~85.3 MB VRAM，4 页共 **341.0 MB**；1 B/px 原生压缩格式，零 FBO 渲染、零重压缩）。
  - 配备 2D Binary Buddy/四叉树精确分配器（[dxt5_atlas_alloc.h](file:///Volumes/Z/SteamLibrary/steamapps/common/Don't%20Starve%20Together/dst_native_batch/dxt5_atlas_alloc.h)）、`shared_ptr` 零拷贝 CPU 压缩块镜像池（512 MB LRU 上限）、无锁原子版本号表 `g_tex_gen_fast`、热点晋升（每帧最多直传 8 张）与 V3 混合槽位兜底，在 79 种贴图重度交错大基地（`S9`）实现 **99.9% 命中率与 `tex=0`**。
- **V4 路线 B：16K RGBA8 GPU FBO RT 动态图集（存档于分支 `feat/v4-rt-dynamic-atlas`）**：
  - 使用未压缩 RGBA8 巨型 RT（1.33 GB VRAM）+ FBO 逐 mip Blit，同样可实现 `tex=0`，但因 4× 采样带宽与 FBO 局部更新尖峰，在 M4 上整体比路线 A 慢 4~9 FPS。

## 目录结构

- `dst_batch.cpp`：V2/V3/V4 路线 A 原生合批器（延迟 uniform 同步、冗余 GL 状态抑制、单批动态 VBO/IBO、多页 DXT5 动态图集、`-[NSOpenGLContext flushBuffer]` 帧边界 hook）
- `dxt5_atlas_alloc.h`：2D Buddy/四叉树精确矩形分配与自动合并器、DXT5 mip 字节计算与半像素防渗色 UV 重映射
- `Makefile`：编译 `x86_64` 架构 `libdst_batch.dylib` 与 `test_batch_math`
- `test_batch_math.cpp`：KTEX Mip 哈希、列主序矩阵乘法、蒙皮骨骼解码、Triangle Strip 绕序、10 槽去重回滚与 DXT5 四叉树/4×4 块对齐单元测试（7 项测试）
- `launch_dst_batched.sh`：携带 `DYLD_INSERT_LIBRARIES` 与 `DST_BATCH_MODE` 的启动脚本（默认 `pigman`，可选 `all` / `telemetry` / `off`）
- `bench_mod_snapshot/`：`render_bench_50x50` 测试 Mod 快照（`425×425` 世界 / `2500` 可玩地皮、100 建筑 + 300 地面物品 + 950 无 AI 生物、自动采集 11 场景含 `S4_EX` 与 `S9_megabase_interleaved`）

## 编译与单元测试

```bash
make clean && make all && make test
```

## 启动、环境变量与热切换

```bash
# 1. 默认启用 V4 路线 A（4 页 8K×8K DXT5，341 MB VRAM）：
SteamAppId=322330 ./launch_dst_batched.sh all

# 2. 自定义页数与尺寸（例如 2 页 8K，或设 0 回退为纯 V3 10 纹理槽）：
DST_DXT5_ATLAS_PAGES=0 SteamAppId=322330 ./launch_dst_batched.sh all
DST_DXT5_ATLAS_PAGES=2 DST_DXT5_ATLAS_SIZE=8192 SteamAppId=322330 ./launch_dst_batched.sh all

# 3. 运行中热切换合批模式（off / telemetry / pigman / all）：
printf "all\n" > ~/Documents/Klei/DoNotStarveTogether/dst_batch_mode.txt
```

运行日志与每帧合批统计输出到 `~/Documents/Klei/DoNotStarveTogether/dst_batch_stats.log`。

---

## 11 场景同场基准对比（原版 vs 纯 V3 vs V4 路线 A 4×8K DXT5）

同一存档同条件下连续采集完成（2026-12-17）：
- **测试环境**：`OSX_STEAM`，Apple M4，`GL_VERSION: 2.1 Metal - 91.7`，`Threaded Renderer: DISABLED`
- **测试存档**：`Map: 425x425 (Playable=2500) | Buildings=100 | Items=300 | Creatures=950 | TotalEnts=3579`（`S1` 为 `Ents=3580`）
- **新增 `S9_megabase_interleaved`**：将 59 种去重生物 build（质数步长交错）与 20 种建筑混排在 `40×25` 紧凑网格内（~79 种不同贴图 Z 轴全交错），专门压测 V3 的 10 纹理槽极限。

### 1. 11 场景帧率与帧时间对比

| 场景 | 原版 (`mode=off`) | 纯 V3 (`10-slot`) | V4 路线 A (`4×8K DXT5`) | V3 vs 原版 | V4-A vs 原版 | 场景说明 |
| --- | ---: | ---: | ---: | ---: | ---: | --- |
| `S0_empty_turf` | 56.78 FPS (17.61 ms) | 56.76 FPS (17.62 ms) | 56.77 FPS (17.61 ms) | -0.0% | -0.0% | 空地皮基线 |
| `S1_buildings_100` | 56.90 FPS (17.58 ms) | 56.76 FPS (17.62 ms) | 56.72 FPS (17.63 ms) | -0.2% | -0.3% | 100 种建筑 |
| `S2_creatures_interleaved` | 32.63 FPS (30.64 ms, P95 32.23) | **58.31 FPS** (17.15 ms, P95 18.20) | 55.86 FPS (17.90 ms, P95 19.26) | **+78.7%** | +71.2% | 百种实体全交错重压 |
| `S3_creatures_grouped` | 32.75 FPS (30.54 ms, P95 31.80) | **57.36 FPS** (17.43 ms, P95 18.74) | 55.17 FPS (18.13 ms, P95 19.18) | **+75.1%** | +68.5% | 百种实体分组重压 |
| `S4_creatures_single_atlas` | 41.86 FPS (23.89 ms, P95 25.00) | **59.03 FPS** (16.94 ms, P95 17.77) | 53.94 FPS (18.54 ms, P95 19.58) | **+41.0%** | +28.9% | 单一生物同图集同步 `idle_loop` |
| `S4_EX` | 44.40 FPS (22.52 ms, P95 24.27) | 59.26 FPS (16.87 ms, P95 17.15) | **59.62 FPS** (16.77 ms, P95 17.15) | +33.5% | **+34.3%** | 4 动作交错 + 32 相位 + 4 朝向 |
| `S5_creatures_anim_paused` | 42.61 FPS (23.47 ms) | **59.51 FPS** (16.80 ms) | 55.05 FPS (18.16 ms) | **+39.7%** | +29.2% | 生物暂停动画 |
| `S6_creatures_hidden` | 56.68 FPS (17.64 ms) | 56.82 FPS (17.60 ms) | 56.92 FPS (17.57 ms) | +0.2% | +0.4% | 隐藏全部生物 |
| `S7_creatures_fastanim_off` | 33.26 FPS (30.07 ms) | **58.07 FPS** (17.22 ms) | 56.06 FPS (17.84 ms) | **+74.6%** | +68.5% | 关闭 FastAnims |
| `S8_frame_profiler` | 33.44 FPS (29.90 ms) | **57.08 FPS** (17.52 ms) | 56.24 FPS (17.78 ms) | **+70.7%** | +68.2% | 帧剖析模式 |
| `S9_megabase_interleaved` | 28.00 FPS (35.71 ms, P95 37.20) | **51.21 FPS** (19.53 ms, P95 20.87) | 49.75 FPS (20.10 ms, P95 21.22) | **+82.9%** | +77.7% | **79 种贴图全交错大基地（~20.7K 图元）** |

### 2. Draw Call、切批与热路径开销对比（`dst_batch_stats.log` 抽样）

| 场景 / 视角 | 纯 V3（输入图元 -> 输出批次） | V4 路线 A（输入图元 -> 输出批次） | V4-A 批数降幅 | V3 `tex` 切批 | V4-A `tex` 切批 | V4-A 命中率 / `maint_ms` |
| --- | ---: | ---: | ---: | ---: | ---: | --- |
| 默认玩家视角 | `6,356.5 -> 96.0` (-98.5%) | **`6,358.2 -> 57.0`** (-99.1%) | **-40.6%** | `38` | **`0`** | `100.0%` (`0.000 ms/f`) |
| `S1` 100 建筑 | `2,607.5 -> 119.0` (-95.4%) | **`2,608.0 -> 54.0`** (-97.9%) | **-54.6%** | `65` | **`0`** | `100.0%` (`0.001 ms/f`) |
| `S2` 百种实体交错 | `16,665.8 -> 257.0` (-98.5%) | **`16,668.8 -> 140.0`** (-99.2%) | **-45.5%** | `115` | **`1`** | `92.6%` (`0.004 ms/f`) |
| `S3` 百种实体分组 | `17,124.4 -> 267.0` (-98.4%) | **`17,130.7 -> 150.0`** (-99.1%) | **-43.8%** | `116` | **`0`** | `91.2%` (`0.004 ms/f`) |
| `S4` 单图集重压 | `12,908.5 -> 192.0` (-98.5%) | **`12,908.9 -> 165.0`** (-98.7%) | **-14.1%** | `25` | **`0`** | `100.0%` (`0.000 ms/f`) |
| `S9` 79 贴图大基地 | `20,673.0 -> 287.9` (-98.6%) | **`20,667.9 -> 171.3`** (-99.2%) | **-40.5%** | `115` | **`0`** | `99.9%` (`0.004 ms/f`) |

### 3. 路线 A（4×8K DXT5） vs 路线 B（16K RGBA8 RT）对比

- **路线 A 彻底碾压路线 B**：保持原生 1 B/px DXT5 压缩格式 + `glCompressedTexSubImage2D` 直传后，VRAM 从 **1.33 GB 降至 341 MB**，彻底消灭 FBO Blit 尖峰（`S3`/`S4` Max 帧时间从 **83.83 ms / 50.56 ms 降至 20.41 ms / 21.61 ms**），帧率在 `S2`/`S3`/`S4`/`S4_EX` 上分别比路线 B 暴涨 **+4.66 / +9.43 / +8.00 / +4.74 FPS**，且零画面错误。

### 4. 核心工程结论

1. **两个方案都带来了巨大收益**：在全交错重压大基地 `S9`（~20,670 次动画 Draw Call），原版仅 **28.00 FPS（P95 37.20 ms）**，**纯 V3 飙升至 51.21 FPS（+82.9%）**，**V4 路线 A 飙升至 49.75 FPS（+77.7%）**，均几乎消除严重卡顿。
2. **为什么路线 A 在 `S9` 把批数再降 40.5%（`288 -> 171`，`tex=0`）且 CPU 还更快（`3.99 ms` vs `4.47 ms`），最终 FPS 仍以纯 V3 领先 ~1.5 FPS？**
   - 当 Draw Call 已压到 `288` 批后，在 Apple M4 + Metal 后端上再少 `115` 次 Draw Call 只省下微弱的驱动提交时间；剩余打断主要是 `PARAMS`（`par=65~84`）和 `COLOUR_XFORM`（`col=22~30`）。
   - 同时，哪怕同样是 DXT5 格式，GPU 从 **4 张 Sparse 8192×8192 大页** 采样仍比直接采样紧凑小图略微损失 L1/L2 Texture Cache 局部性，并在 `S4` 等重 overdraw 场景多付出约 1 ms GPU 采样代价。
3. **选型建议**：
   - **Apple Silicon / 低驱动开销平台（日常游玩）**：推荐 **`DST_DXT5_ATLAS_PAGES=0`（纯 V3 10 纹理槽）**，FPS 最高、零显存增量。
   - **追求极致 Draw Call 削减 / 高 GL 驱动开销平台（如老显卡、Windows OpenGL 等）**：启用 **路线 A（`DST_DXT5_ATLAS_PAGES=4`）**，可将 ~2.07 万 Draw Call 压至 171 批且稳定实现 `tex=0`。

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

- **Per-Draw 常量表（`PARAMS` / `COLOUR_XFORM` 下沉 Uniform 数组 / 属性）**：消除剩余 `par=65~84` 与 `col=22~30` 状态切批，彻底解锁全场景 ~60 FPS。
- **Windows OpenGL / DLL 移植版**
