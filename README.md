# AutoNoelle-DST-Suite

非侵入式《饥荒联机版》(Don't Starve Together) macOS 原生 OpenGL 2.1 动态渲染合批优化套件与 10 场景自动化渲染基准测试 Mod。

不修改游戏本体二进制、`shaders.zip` 或贴图资源，通过 `DYLD_INSERT_LIBRARIES` 注入 `libdst_batch.dylib`，在图形 API 层将 `anim`、`anim_skinned`、`anim_bloom`、`anim_bloom_skinned` 着色器下连续相同状态的动画部件动态合并提交，大幅削减 Draw Call 与 GL 状态切换开销。

## 目录结构

- `dst_batch.cpp`：V2 零分配无锁原生合批器（延迟 uniform 同步、冗余 GL 状态抑制、单批动态 VBO/IBO、`-[NSOpenGLContext flushBuffer]` 帧边界 hook）
- `Makefile`：编译 `x86_64` 架构 `libdst_batch.dylib` 与 `test_batch_math`
- `test_batch_math.cpp`：KTEX Mip 哈希、列主序矩阵乘法、蒙皮骨骼解码与 Triangle Strip 绕序单元测试
- `launch_dst_batched.sh`：携带 `DYLD_INSERT_LIBRARIES` 与 `DST_BATCH_MODE` 的启动脚本（默认 `pigman`，可选 `all` / `telemetry` / `off`）
- `bench_mod_snapshot/`：`render_bench_50x50` 测试 Mod 快照（50×50 平整草地、100 建筑 + 10×100 无 AI 生物、自动采集 10 场景含 `S4_EX`）

## 编译与单元测试

```bash
make clean && make all && make test
```

## 启动与热切换

```bash
SteamAppId=322330 ./launch_dst_batched.sh all

# 运行中热切换合批模式（off / telemetry / pigman / all）：
printf "all\n" > ~/Documents/Klei/DoNotStarveTogether/dst_batch_mode.txt
```

运行日志与每帧合批统计输出到 `~/Documents/Klei/DoNotStarveTogether/dst_batch_stats.log`。

## V2 实测基准数据

测试环境：`OSX_STEAM`，Apple M4，`GL_VERSION: 2.1 Metal - 91.7`，`Threaded Renderer: DISABLED`，测试世界含 100 个建筑 + 1,000 只无 AI 生物（10 种各 100 只）。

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

- **V3 多纹理槽跨贴图合批（Multi-Texture Batching）**：单批动态收集多张不同贴图并在 fragment shader 中按顶点槽位采样，消除 `S2`/`S3` 因 `glBindTexture` 引起的频繁切批
- **Windows OpenGL / DLL 移植版**
