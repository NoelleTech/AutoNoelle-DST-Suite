#include "anim_interp_math.h"
#include "anim_interp_win64_resolver.h"
#include "../../src/platform/binary_hook.h"
#include "../../src/platform/plugin_api.h"

#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <string>
#include <vector>

namespace {

DstHostApi g_host{};

std::atomic<bool> g_desired_enabled{true};
std::atomic<bool> g_enabled{false};
std::atomic<int> g_hooks_installed{0};
std::atomic<int> g_hooks_expected{0};
std::atomic<uint64_t> g_render_frame{0};

std::atomic<uint64_t> g_stats_nz_subtick_frames{0};
std::atomic<uint64_t> g_stats_subtick_ms_sum_x100{0};
std::atomic<uint64_t> g_stats_queue_boosts{0};
std::atomic<uint64_t> g_stats_renders{0};
std::atomic<uint64_t> g_stats_interp_hits{0};
std::atomic<uint64_t> g_stats_interp_elems{0};
std::atomic<uint64_t> g_stats_snap_skips{0};
std::atomic<uint64_t> g_stats_cache_hits{0};
std::atomic<uint64_t> g_stats_cache_misses{0};
std::atomic<uint64_t> g_stats_sim_ticks{0};
std::atomic<uint64_t> g_cache_gen{1};
std::atomic<bool> g_sim_sync_active{false};
std::atomic<int> g_frame_time_scale_x100{100};
bool g_periodic_stats_enabled = false;
uint64_t g_stats_window_frames = 0;
std::chrono::steady_clock::time_point g_stats_window_start = std::chrono::steady_clock::now();

dst::anim_interp::SubtickClock g_clock;

#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 1, 2)))
#endif
void PluginLog(const char* fmt, ...) {
    if (!g_host.log_line) return;
    char buf[512] = {};
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    g_host.log_line(buf);
}

std::string PluginGetEnv(const char* name) {
    if (!g_host.get_env || !name) return {};
    char buf[256] = {};
    const size_t n = g_host.get_env(name, buf, sizeof(buf));
    if (n == 0) return {};
    return std::string(buf);
}

bool ParseToggleString(const std::string& raw, bool& out_val) {
    size_t b = 0;
    while (b < raw.size() && std::isspace(static_cast<unsigned char>(raw[b]))) ++b;
    size_t e = raw.size();
    while (e > b && std::isspace(static_cast<unsigned char>(raw[e - 1]))) --e;
    if (b >= e) return false;

    std::string s;
    s.reserve(e - b);
    for (size_t i = b; i < e; ++i) {
        s.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(raw[i]))));
    }

    if (s == "on" || s == "1" || s == "true" || s == "yes") {
        out_val = true;
        return true;
    }
    if (s == "off" || s == "0" || s == "false" || s == "no") {
        out_val = false;
        return true;
    }
    return false;
}

void PollHotToggleSetting(bool log_changes = true) {
    if (!g_host.read_anim_interp_setting) return;

    int enabled_int = 0;
    if (g_host.read_anim_interp_setting(&enabled_int) == 0) return;

    const bool next_desired = (enabled_int != 0);
    const bool prev_desired = g_desired_enabled.exchange(next_desired, std::memory_order_relaxed);
    if (!next_desired) {
        const bool was_enabled = g_enabled.exchange(false, std::memory_order_relaxed);
        if (log_changes && (prev_desired || was_enabled)) {
            PluginLog("[DSTAnimInterp] Hot toggle: OFF");
        }
    } else if (log_changes && !prev_desired && !g_enabled.load(std::memory_order_relaxed)) {
        PluginLog("[DSTAnimInterp] Hot toggle: ON (armed for next sim tick)");
    }
}

#if (defined(__APPLE__) && defined(__x86_64__)) || (defined(_WIN32) && (defined(_M_X64) || defined(__x86_64__)))

using namespace dst::anim_interp;

#if defined(__APPLE__) && defined(__x86_64__)
AnimOffsets g_off = {
    0x18,  // anim_state_entity
    0x28,  // anim_state_cur_time
    0x2c,  // anim_state_delta_mult
    0x90,  // anim_state_loop_mode
    0x99,  // anim_state_paused
    0xf0,  // anim_state_anim_inst
    0x128, // anim_state_animate_while_paused
    0xb8,  // entity_sim
    0x184, // entity_is_paused
    0x110, // anim_inst_time
    0xb0,  // render_node_anim
    0xc0,  // render_node_mode
    0xc4,  // render_node_time
    0x44,  // sim_time_scale
    0x0,   // sim_tick (unused on macOS)
    0x278, // sim_accum
};
#else
// Populated dynamically at startup by ResolveWin64Layout() before any vtable hook is installed.
AnimOffsets g_off{};
#endif

using PFN_AnimState_Update = void (*)(void* self, float tick_dt);
using PFN_AnimInstance_QueueRender = void (*)(void* anim_inst, void* scene, void* render_list);
using PFN_AnimRenderNode_Render = void (*)(void* node, void* ctx);
#if defined(_WIN32)
using PFN_Sim_Dtor = void* (*)(void* self, unsigned int flags);
#else
using PFN_Sim_Dtor = void (*)(void* self);
#endif

PFN_AnimState_Update g_orig_Update = nullptr;
PFN_AnimInstance_QueueRender g_orig_QueueRender = nullptr;
PFN_AnimRenderNode_Render g_orig_Render = nullptr;
PFN_Sim_Dtor g_orig_SimDtor[4] = {};
#if defined(_WIN32)
intptr_t g_sim_dtor_adj[4] = {};
#endif

std::atomic<const uint8_t*> g_active_sim{nullptr};
bool g_sim_dtor_hooked = false;
float g_sim_tick_dt = 1.0f / 30.0f;
float g_frame_subtick = 0.0f;

#if defined(_WIN32)
template <int Idx>
void* Hook_Sim_Dtor(void* self, unsigned int flags) {
    const uint8_t* actual_sim = self ? (reinterpret_cast<const uint8_t*>(self) - g_sim_dtor_adj[Idx]) : nullptr;
    if (actual_sim && g_active_sim.load(std::memory_order_acquire) == actual_sim) {
        g_active_sim.store(nullptr, std::memory_order_release);
        g_sim_sync_active.store(false, std::memory_order_relaxed);
    }
    g_cache_gen.fetch_add(1, std::memory_order_release);
    return g_orig_SimDtor[Idx] ? g_orig_SimDtor[Idx](self, flags) : self;
}
#else
template <int Idx>
void Hook_Sim_Dtor(void* self) {
    if (g_active_sim.load(std::memory_order_acquire) == self) {
        g_active_sim.store(nullptr, std::memory_order_release);
        g_sim_sync_active.store(false, std::memory_order_relaxed);
    }
    g_cache_gen.fetch_add(1, std::memory_order_release);
    if (g_orig_SimDtor[Idx]) {
        g_orig_SimDtor[Idx](self);
    }
}
#endif

ActiveAnimTable g_active_anims;
uint64_t g_last_counted_sim_frame = UINT64_MAX;
uint32_t g_sim_tick_seq = 0;
#if defined(_WIN32)
const uint8_t* g_last_tick_sim = nullptr;
uint32_t g_last_sim_tick_val = UINT32_MAX;
#endif

uint64_t g_last_wall_clock_frame = UINT64_MAX;
bool g_has_wall_clock = false;
std::chrono::steady_clock::time_point g_last_wall_clock_time;

void Hook_AnimState_Update(void* self, float tick_dt) {
    const uint64_t frame = g_render_frame.load(std::memory_order_relaxed);
    const auto* p = reinterpret_cast<const uint8_t*>(self);
    const uint8_t* sim_for_tick = nullptr;
    if (g_sim_dtor_hooked && p) {
        const uint8_t* ent_pre = *reinterpret_cast<const uint8_t* const*>(p + g_off.anim_state_entity);
        if (ent_pre) {
            sim_for_tick = *reinterpret_cast<const uint8_t* const*>(ent_pre + g_off.entity_sim);
            if (sim_for_tick) {
                g_active_sim.store(sim_for_tick, std::memory_order_release);
            }
        }
    }

    bool is_new_sim_tick = false;
#if defined(_WIN32)
    if (sim_for_tick != nullptr) {
        const uint32_t sim_tick = *reinterpret_cast<const uint32_t*>(sim_for_tick + g_off.sim_tick);
        if (sim_for_tick != g_last_tick_sim || sim_tick != g_last_sim_tick_val) {
            g_last_tick_sim = sim_for_tick;
            g_last_sim_tick_val = sim_tick;
            g_last_counted_sim_frame = frame;
            is_new_sim_tick = true;
        }
    } else
#endif
    if (frame != g_last_counted_sim_frame) {
        g_last_counted_sim_frame = frame;
        is_new_sim_tick = true;
    }

    if (is_new_sim_tick) {
        if (std::isfinite(tick_dt) && tick_dt >= 0.001f && tick_dt <= 0.25f) {
            g_sim_tick_dt = tick_dt;
        }
        ++g_sim_tick_seq;
        if (g_sim_tick_seq == 0u) ++g_sim_tick_seq;
        if (g_desired_enabled.load(std::memory_order_relaxed) && !g_enabled.load(std::memory_order_relaxed)) {
            g_enabled.store(true, std::memory_order_relaxed);
            PluginLog("[DSTAnimInterp] Activated cleanly on sim tick boundary (seq=%u)", g_sim_tick_seq);
        }
        g_stats_sim_ticks.fetch_add(1, std::memory_order_relaxed);
        g_clock.OnSimTick(frame, tick_dt);
    }

    const float cur_time_before = self ? *reinterpret_cast<const float*>(p + g_off.anim_state_cur_time) : 0.0f;

    if (g_orig_Update) {
        g_orig_Update(self, tick_dt);
    }

    if (g_sim_dtor_hooked && self && !sim_for_tick) {
        const uint8_t* entity = *reinterpret_cast<const uint8_t* const*>(p + g_off.anim_state_entity);
        if (entity) {
            const uint8_t* sim = *reinterpret_cast<const uint8_t* const*>(entity + g_off.entity_sim);
            if (sim) {
                g_active_sim.store(sim, std::memory_order_release);
            }
        }
    }

    if (!g_enabled.load(std::memory_order_relaxed) || !self) {
        return;
    }

    const float cur_time_after = *reinterpret_cast<const float*>(p + g_off.anim_state_cur_time);
    if (cur_time_after == cur_time_before) {
        return;
    }
    const uint8_t* entity = *reinterpret_cast<const uint8_t* const*>(p + g_off.anim_state_entity);
    if (entity && *(entity + g_off.entity_is_paused) != 0) {
        return; // entity->m_isPaused
    }
    if (*(p + g_off.anim_state_paused) != 0 || *(p + g_off.anim_state_animate_while_paused) != 0) {
        return; // m_paused || m_animateWhilePaused
    }
    const int32_t loop_mode = *reinterpret_cast<const int32_t*>(p + g_off.anim_state_loop_mode);
    if (loop_mode == 2) {
        return; // Percent-driven animation
    }
    const float delta_mult = *reinterpret_cast<const float*>(p + g_off.anim_state_delta_mult);
    if (delta_mult == 0.0f) {
        return;
    }
    void* anim_inst = *reinterpret_cast<void* const*>(p + g_off.anim_state_anim_inst);
    if (!anim_inst) {
        return;
    }

    g_active_anims.Record(reinterpret_cast<uintptr_t>(anim_inst), g_sim_tick_seq, delta_mult);
}

struct TimeRestoreGuard {
    float* ptr = nullptr;
    float orig = 0.0f;
    ~TimeRestoreGuard() {
        if (ptr) {
            *ptr = orig;
        }
    }
};

void Hook_AnimInstance_QueueRender(void* anim_inst, void* scene, void* render_list) {
    if (!g_orig_QueueRender) return;

    const uint64_t frame = g_render_frame.load(std::memory_order_relaxed);
    const uint8_t* sim = g_sim_dtor_hooked ? g_active_sim.load(std::memory_order_acquire) : nullptr;
    float subtick = g_frame_subtick;

    if (sim != nullptr) {
        // Read live Sim::m_simAccum directly (L1-hot float) so Threaded Renderer never reuses a stale frame's subtick.
        const float raw_accum = *reinterpret_cast<const float*>(sim + g_off.sim_accum);
        subtick = ClampSimAccumToSubtick(raw_accum, g_sim_tick_dt);
        if (frame != g_last_wall_clock_frame) {
            g_last_wall_clock_frame = frame;
            g_frame_subtick = subtick;
            const float time_scale = *reinterpret_cast<const float*>(sim + g_off.sim_time_scale);
            const float ts_safe = std::isfinite(time_scale) ? time_scale : 1.0f;
            g_frame_time_scale_x100.store(static_cast<int>(ts_safe * 100.0f + 0.5f), std::memory_order_relaxed);
            g_sim_sync_active.store(true, std::memory_order_relaxed);
            if (subtick > 0.0001f) {
                g_stats_nz_subtick_frames.fetch_add(1, std::memory_order_relaxed);
                const uint64_t ms_x100 = static_cast<uint64_t>(subtick * 100000.0f + 0.5f);
                g_stats_subtick_ms_sum_x100.fetch_add(ms_x100, std::memory_order_relaxed);
            }
        }
    } else if (frame != g_last_wall_clock_frame) {
        g_last_wall_clock_frame = frame;
        if (!g_sim_dtor_hooked) {
            const auto now = std::chrono::steady_clock::now();
            float wall_dt = 1.0f / 60.0f;
            if (g_has_wall_clock) {
                wall_dt = std::chrono::duration<float>(now - g_last_wall_clock_time).count();
            } else {
                g_has_wall_clock = true;
            }
            g_last_wall_clock_time = now;
            g_sim_sync_active.store(false, std::memory_order_relaxed);
            g_frame_time_scale_x100.store(100, std::memory_order_relaxed);
            g_frame_subtick = g_clock.OnRenderFrame(frame, wall_dt, 1.0f);
        } else {
            g_sim_sync_active.store(false, std::memory_order_relaxed);
            g_frame_time_scale_x100.store(100, std::memory_order_relaxed);
            g_frame_subtick = 0.0f;
        }
        subtick = g_frame_subtick;

        if (subtick > 0.0001f) {
            g_stats_nz_subtick_frames.fetch_add(1, std::memory_order_relaxed);
            const uint64_t ms_x100 = static_cast<uint64_t>(subtick * 100000.0f + 0.5f);
            g_stats_subtick_ms_sum_x100.fetch_add(ms_x100, std::memory_order_relaxed);
        }
    }

    if (g_enabled.load(std::memory_order_relaxed) && subtick > 0.0001f && anim_inst) {
        float delta_mult = 0.0f;
        if (g_active_anims.Lookup(reinterpret_cast<uintptr_t>(anim_inst), g_sim_tick_seq, delta_mult)) {
            float* time_ptr = reinterpret_cast<float*>(reinterpret_cast<uint8_t*>(anim_inst) + g_off.anim_inst_time);
            const float orig_time = *time_ptr;
            TimeRestoreGuard guard{time_ptr, orig_time};
            *time_ptr = orig_time + subtick * delta_mult;
            g_stats_queue_boosts.fetch_add(1, std::memory_order_relaxed);
            g_orig_QueueRender(anim_inst, scene, render_list);
            return;
        }
    }

    g_orig_QueueRender(anim_inst, scene, render_list);
}

struct ScratchBuffer {
    std::vector<DstAnimElement> elems;
};

struct FrameSwapGuard {
    DstAnimFrame* frame = nullptr;
    const DstAnimElement* saved_elems = nullptr;
    uint32_t* depth_ptr = nullptr;

    ~FrameSwapGuard() {
        if (frame) {
            frame->elems = saved_elems;
        }
        if (depth_ptr) {
            --(*depth_ptr);
        }
    }
};

void Hook_AnimRenderNode_Render(void* node, void* ctx) {
    g_stats_renders.fetch_add(1, std::memory_order_relaxed);

    if (!g_orig_Render) return;

    if (!g_enabled.load(std::memory_order_relaxed) || !node) {
        g_orig_Render(node, ctx);
        return;
    }

    const auto* p = reinterpret_cast<const uint8_t*>(node);
    const DstAnimation* orig_anim = *reinterpret_cast<const DstAnimation* const*>(p + g_off.render_node_anim);
    const int32_t mode = *reinterpret_cast<const int32_t*>(p + g_off.render_node_mode);
    const float time = *reinterpret_cast<const float*>(p + g_off.render_node_time);

    if (orig_anim && orig_anim->frames && orig_anim->num_frames > 1u && orig_anim->fps > 0.0f) {
        const FramePair fp = ComputeFramePair(orig_anim->num_frames, orig_anim->fps, mode, time);
        if (fp.should_interp) {
            DstAnimFrame& f0 = const_cast<DstAnimFrame*>(orig_anim->frames)[fp.idx0];
            const DstAnimFrame& f1 = orig_anim->frames[fp.idx1];
            if (f0.elems && f0.num_elems > 0u && f0.num_elems <= 512u && f1.elems && f1.num_elems > 0u) {
                thread_local FramePairCache t_pair_cache;
                thread_local uint64_t t_cache_gen = 0;
                const uint64_t cur_gen = g_cache_gen.load(std::memory_order_acquire);
                if (t_cache_gen != cur_gen) {
                    t_pair_cache.Clear();
                    t_cache_gen = cur_gen;
                }

                bool cache_hit = false;
                const PrecomputedFramePair& pair =
                    t_pair_cache.GetOrBuild(orig_anim, fp.idx0, fp.idx1, f0, f1, &cache_hit);
                if (cache_hit) {
                    g_stats_cache_hits.fetch_add(1, std::memory_order_relaxed);
                } else {
                    g_stats_cache_misses.fetch_add(1, std::memory_order_relaxed);
                }

                g_stats_interp_hits.fetch_add(1, std::memory_order_relaxed);
                if (pair.interp_count > 0) {
                    g_stats_interp_elems.fetch_add(pair.interp_count, std::memory_order_relaxed);
                }
                if (pair.snap_count > 0) {
                    g_stats_snap_skips.fetch_add(pair.snap_count, std::memory_order_relaxed);
                }

                if (pair.moving.empty()) {
                    g_orig_Render(node, ctx);
                    return;
                }

                thread_local ScratchBuffer t_ring[8];
                thread_local uint32_t t_depth = 0;

                ScratchBuffer& scratch = t_ring[t_depth & 7u];
                ++t_depth;
                scratch.elems.resize(f0.num_elems);

                EvaluatePrecomputedFramePair(f0, pair, fp.frac, scratch.elems.data());

                FrameSwapGuard guard{&f0, f0.elems, &t_depth};
                f0.elems = scratch.elems.data();
                g_orig_Render(node, ctx);
                return;
            }
        }
    }

    g_orig_Render(node, ctx);
}

#if defined(__APPLE__) && defined(__x86_64__)
bool InstallMacOSVtableHooks() {
    using namespace dst::binary_hook;

    g_hooks_expected.store(4, std::memory_order_relaxed);

    ImageSection text_sec{};
    ImageSection data_sec{};
    if (!GetMainTextSection(text_sec) || !GetMainVtableSection(data_sec)) {
        PluginLog("[DSTAnimInterp] Failed to locate Mach-O __TEXT/__DATA sections");
        return false;
    }

    static const uint8_t kSigRenderBytes[] = {
        0x55, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53,
        0x48, 0x81, 0xec, 0xd8, 0x02, 0x00, 0x00,
        0x48, 0x89, 0xf3, 0x49, 0x89, 0xfc,
        0x48, 0x8b, 0x05, 0x00, 0x00, 0x00, 0x00,
        0x48, 0x8b, 0x00,
        0x48, 0x89, 0x84, 0x24, 0xd0, 0x02, 0x00, 0x00,
        0x48, 0x8b, 0x86, 0x68, 0x09, 0x00, 0x00,
        0x48, 0x8b, 0x78, 0x28,
        0xe8, 0x00, 0x00, 0x00, 0x00,
        0x49, 0x8b, 0xbc, 0x24, 0xb0, 0x00, 0x00, 0x00,
        0x41, 0x8b, 0xb4, 0x24, 0xc0, 0x00, 0x00, 0x00,
        0xf3, 0x41, 0x0f, 0x10, 0x84, 0x24, 0xc4, 0x00, 0x00, 0x00
    };
    static constexpr char kSigRenderMask[] =
        "xxxxxxxxxxxxxxxxxxxxxxxxxx????xxxxxxxxxxxxxxxxxxxxxxx????xxxxxxxxxxxxxxxxxxxxxxxxxx";
    static_assert(sizeof(kSigRenderMask) - 1 == sizeof(kSigRenderBytes), "Render mask mismatch");

    static const uint8_t kSigQueueRenderBytes[] = {
        0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53,
        0xf6, 0x87, 0x64, 0x02, 0x00, 0x00, 0x01, 0x0f, 0x85, 0x00, 0x00, 0x00, 0x00,
        0x48, 0x89, 0xfb, 0x48, 0x83, 0xbf, 0xc8, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x84, 0x00, 0x00, 0x00, 0x00,
        0x48, 0x83, 0xbb, 0xd0, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x84, 0x00, 0x00, 0x00, 0x00,
        0x49, 0x89, 0xd7, 0x49, 0x89, 0xf4, 0xbf, 0xf8, 0x01, 0x00, 0x00, 0xe8, 0x00, 0x00, 0x00, 0x00,
        0x49, 0x89, 0xc6, 0x48, 0x89, 0xc7, 0x48, 0x89, 0xde, 0x4c, 0x89, 0xe2, 0xe8, 0x00, 0x00, 0x00, 0x00
    };
    static constexpr char kSigQueueRenderMask[] =
        "xxxxxxxxxxxxxxxxxx????xxxxxxxxxxxxx????xxxxxxxxxx????xxxxxxxxxxxx????xxxxxxxxxxxxx????";
    static_assert(sizeof(kSigQueueRenderMask) - 1 == sizeof(kSigQueueRenderBytes), "QueueRender mask mismatch");

    static const uint8_t kSigUpdateThunkBytes[] = {
        0x31, 0xf6, 0xe9, 0x00, 0x00, 0x00, 0x00,
        0x90,
        0x31, 0xf6, 0x80, 0xbf, 0x28, 0x01, 0x00, 0x00, 0x00,
        0x40, 0x0f, 0x94, 0xc6, 0xe9, 0x00, 0x00, 0x00, 0x00
    };
    static constexpr char kSigUpdateThunkMask[] =
        "xxx????xxxxxxxxxxxxxxx????";
    static_assert(sizeof(kSigUpdateThunkMask) - 1 == sizeof(kSigUpdateThunkBytes), "UpdateThunk mask mismatch");

    size_t render_matches = 0;
    size_t queue_matches = 0;
    size_t update_matches = 0;
    void* fn_render = FindUniquePattern(text_sec, {kSigRenderBytes, kSigRenderMask, sizeof(kSigRenderBytes)}, &render_matches);
    void* fn_queue_render = FindUniquePattern(text_sec, {kSigQueueRenderBytes, kSigQueueRenderMask, sizeof(kSigQueueRenderBytes)}, &queue_matches);
    void* fn_update = FindUniquePattern(text_sec, {kSigUpdateThunkBytes, kSigUpdateThunkMask, sizeof(kSigUpdateThunkBytes)}, &update_matches);

    if (!fn_render || !fn_queue_render || !fn_update) {
        PluginLog("[DSTAnimInterp] Signature scan failed (render=%zu queue=%zu update=%zu)",
                  render_matches, queue_matches, update_matches);
        return false;
    }

    size_t slot_render_matches = 0;
    size_t slot_update_matches = 0;
    void** slot_render = FindUniquePointerSlot(data_sec, fn_render, &slot_render_matches);
    void** slot_update = FindUniquePointerSlot(data_sec, fn_update, &slot_update_matches);
    void** queue_slots[4] = {};
    const size_t queue_slot_count = FindPointerSlots(data_sec, fn_queue_render, queue_slots, 4);

    if (!slot_render || !slot_update || queue_slot_count < 1u || queue_slot_count > 2u) {
        PluginLog("[DSTAnimInterp] Vtable slot scan failed (render=%zu queue=%zu update=%zu)",
                  slot_render_matches, queue_slot_count, slot_update_matches);
        return false;
    }

    if (slot_render[-1] != nullptr || slot_render[-2] != nullptr) {
        PluginLog("[DSTAnimInterp] Unexpected AnimRenderNode vtable header (non-null RTTI/offset_to_top)");
        return false;
    }
    for (size_t i = 0; i < queue_slot_count; ++i) {
        if (queue_slots[i][1] == nullptr) {
            PluginLog("[DSTAnimInterp] Unexpected QueueRender vtable neighbor at slot %zu", i);
            return false;
        }
    }

    void* orig_render_ptr = nullptr;
    void* orig_update_ptr = nullptr;
    if (!PatchPointerSlot(slot_update, reinterpret_cast<void*>(&Hook_AnimState_Update), &orig_update_ptr) ||
        !PatchPointerSlot(slot_render, reinterpret_cast<void*>(&Hook_AnimRenderNode_Render), &orig_render_ptr)) {
        PluginLog("[DSTAnimInterp] Failed to patch Update/Render vtable slots");
        return false;
    }

    void* orig_queue_ptr = nullptr;
    for (size_t i = 0; i < queue_slot_count; ++i) {
        void* prev_ptr = nullptr;
        if (!PatchPointerSlot(queue_slots[i], reinterpret_cast<void*>(&Hook_AnimInstance_QueueRender), &prev_ptr)) {
            PluginLog("[DSTAnimInterp] Failed to patch QueueRender slot %zu", i);
            return false;
        }
        if (!orig_queue_ptr) orig_queue_ptr = prev_ptr;
    }

    g_orig_Update = reinterpret_cast<PFN_AnimState_Update>(orig_update_ptr);
    g_orig_QueueRender = reinterpret_cast<PFN_AnimInstance_QueueRender>(orig_queue_ptr);
    g_orig_Render = reinterpret_cast<PFN_AnimRenderNode_Render>(orig_render_ptr);

    int installed = 2 + static_cast<int>(queue_slot_count);
    int expected = installed;

    // Optional lifetime-safe Sim::~Sim hooks so QueueRender can read Sim->m_simAccum (+0x278)
    // and Sim->m_timeScale (+0x44) directly without risk of dangling Sim* on world unload.
    static const uint8_t kSigSimV30Bytes[] = {
        0x48, 0x83, 0xec, 0x18, 0x8b, 0x46, 0x08, 0x83, 0xf8, 0x0a, 0x74, 0x18, 0x83, 0xf8, 0x0b, 0x75,
        0x29, 0x83, 0x7f, 0x70, 0x00, 0x74, 0x23, 0x48, 0x8d, 0x74, 0x24, 0x10, 0xc7, 0x06, 0x0b, 0x00,
        0x00, 0x00, 0xeb, 0x11, 0x83, 0x7f, 0x70, 0x00, 0x74, 0x10, 0x48, 0x8d, 0x74, 0x24, 0x08, 0xc7,
        0x06, 0x0a, 0x00, 0x00, 0x00, 0xe8, 0x00, 0x00, 0x00, 0x00, 0xb0, 0x01, 0x48, 0x83, 0xc4, 0x18,
        0xc3
    };
    static constexpr char kSigSimV30Mask[] =
        "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx????xxxxxxx";
    static_assert(sizeof(kSigSimV30Mask) - 1 == sizeof(kSigSimV30Bytes), "Sim_v30 mask mismatch");

    size_t sim_v30_matches = 0;
    void* fn_sim_v30 = FindUniquePattern(text_sec, {kSigSimV30Bytes, kSigSimV30Mask, sizeof(kSigSimV30Bytes)}, &sim_v30_matches);
    void** sim_v30_slots[4] = {};
    const size_t sim_slot_count = fn_sim_v30
        ? FindPointerSlots(data_sec, fn_sim_v30, sim_v30_slots, 4)
        : 0u;

    bool sim_vtable_ok = (fn_sim_v30 != nullptr && sim_slot_count >= 1u && sim_slot_count <= 2u);
    for (size_t i = 0; sim_vtable_ok && i < sim_slot_count; ++i) {
        void** slot = sim_v30_slots[i]; // vtable +0x30
        if (slot[-8] != nullptr || slot[-7] != nullptr ||
            reinterpret_cast<intptr_t>(slot[5]) != -32) {
            sim_vtable_ok = false;
        }
    }

    if (sim_vtable_ok) {
        expected += static_cast<int>(sim_slot_count * 2u);
        void* dtor_hooks[4] = {
            reinterpret_cast<void*>(&Hook_Sim_Dtor<0>),
            reinterpret_cast<void*>(&Hook_Sim_Dtor<1>),
            reinterpret_cast<void*>(&Hook_Sim_Dtor<2>),
            reinterpret_cast<void*>(&Hook_Sim_Dtor<3>),
        };
        int dtor_patched = 0;
        for (size_t i = 0; i < sim_slot_count; ++i) {
            void** slot = sim_v30_slots[i];
            void* orig0 = nullptr;
            void* orig1 = nullptr;
            const size_t idx0 = i * 2u;
            const size_t idx1 = i * 2u + 1u;
            if (PatchPointerSlot(&slot[-6], dtor_hooks[idx0], &orig0) &&
                PatchPointerSlot(&slot[-5], dtor_hooks[idx1], &orig1)) {
                g_orig_SimDtor[idx0] = reinterpret_cast<PFN_Sim_Dtor>(orig0);
                g_orig_SimDtor[idx1] = reinterpret_cast<PFN_Sim_Dtor>(orig1);
                dtor_patched += 2;
            }
        }
        if (dtor_patched == static_cast<int>(sim_slot_count * 2u)) {
            g_sim_dtor_hooked = true;
            installed += dtor_patched;
        } else {
            PluginLog("[DSTAnimInterp] Failed to patch all Sim::~Sim slots; using wall-clock fallback");
        }
    } else {
        PluginLog("[DSTAnimInterp] Sim vtable scan skipped (matches=%zu slots=%zu); using wall-clock fallback",
                  sim_v30_matches, sim_slot_count);
    }

    g_hooks_expected.store(expected, std::memory_order_relaxed);
    g_hooks_installed.store(installed, std::memory_order_relaxed);

    PluginLog("[DSTAnimInterp] Installed %d/%d macOS __DATA vtable hooks (render=%p queue=%p x%zu update=%p sim_dtor=%d)",
              installed, expected, fn_render, fn_queue_render, queue_slot_count, fn_update, g_sim_dtor_hooked ? 1 : 0);
    return true;
}
#else
bool InstallWin64VtableHooks() {
    using namespace dst::binary_hook;

    g_hooks_expected.store(4, std::memory_order_relaxed);

    ImageSection text_sec{};
    ImageSection rdata_sec{};
    ImageSection data_sec{};
    if (!GetMainTextSection(text_sec) || !GetMainVtableSection(rdata_sec) || !GetMainDataSection(data_sec)) {
        PluginLog("[DSTAnimInterp] Failed to locate PE .text/.rdata/.data sections");
        return false;
    }

    const SectionView text_view{text_sec.base, reinterpret_cast<uint64_t>(text_sec.base), text_sec.size};
    const SectionView rdata_view{rdata_sec.base, reinterpret_cast<uint64_t>(rdata_sec.base), rdata_sec.size};
    const SectionView data_view{data_sec.base, reinterpret_cast<uint64_t>(data_sec.base), data_sec.size};

    Win64ResolvedLayout resolved{};
    if (!ResolveWin64Layout(text_view, rdata_view, data_view, resolved)) {
        PluginLog("[DSTAnimInterp] Win64 dynamic resolution failed: %s (render=%zu queue=%zu update=%zu)",
                  resolved.error.c_str(), resolved.render_matches, resolved.queue_matches, resolved.update_matches);
        return false;
    }

    g_off = resolved.offsets;
    PluginLog("[DSTAnimInterp] Resolved Win64 offsets dynamically: AS(ent=+0x%zx time=+0x%zx mult=+0x%zx mode=+0x%zx paused=+0x%zx inst=+0x%zx awp=+0x%zx) Ent(sim=+0x%zx paused=+0x%zx) Inst(time=+0x%zx) Node(anim=+0x%zx mode=+0x%zx time=+0x%zx) Sim(ts=+0x%zx tick=+0x%zx accum=+0x%zx) ctor_vt=%d dur_ok=%d",
              g_off.anim_state_entity,
              g_off.anim_state_cur_time,
              g_off.anim_state_delta_mult,
              g_off.anim_state_loop_mode,
              g_off.anim_state_paused,
              g_off.anim_state_anim_inst,
              g_off.anim_state_animate_while_paused,
              g_off.entity_sim,
              g_off.entity_is_paused,
              g_off.anim_inst_time,
              g_off.render_node_anim,
              g_off.render_node_mode,
              g_off.render_node_time,
              g_off.sim_time_scale,
              g_off.sim_tick,
              g_off.sim_accum,
              resolved.render_ctor_vtable_matched ? 1 : 0,
              resolved.anim_duration_layout_checked ? 1 : 0);

    auto* slot_update = reinterpret_cast<void**>(static_cast<uintptr_t>(resolved.slot_update_va));
    auto* slot_render = reinterpret_cast<void**>(static_cast<uintptr_t>(resolved.slot_render_va));

    g_orig_Update = reinterpret_cast<PFN_AnimState_Update>(*slot_update);
    g_orig_Render = reinterpret_cast<PFN_AnimRenderNode_Render>(*slot_render);
    g_orig_QueueRender = reinterpret_cast<PFN_AnimInstance_QueueRender>(
        *reinterpret_cast<void**>(static_cast<uintptr_t>(resolved.queue_slots_va[0])));

    void* orig_render_ptr = nullptr;
    void* orig_update_ptr = nullptr;
    if (!PatchPointerSlot(slot_update, reinterpret_cast<void*>(&Hook_AnimState_Update), &orig_update_ptr) ||
        !PatchPointerSlot(slot_render, reinterpret_cast<void*>(&Hook_AnimRenderNode_Render), &orig_render_ptr)) {
        PluginLog("[DSTAnimInterp] Failed to patch Win64 Update/Render vtable slots");
        return false;
    }

    void* orig_queue_ptr = nullptr;
    for (size_t i = 0; i < resolved.queue_slot_count; ++i) {
        auto* qslot = reinterpret_cast<void**>(static_cast<uintptr_t>(resolved.queue_slots_va[i]));
        void* prev_ptr = nullptr;
        if (!PatchPointerSlot(qslot, reinterpret_cast<void*>(&Hook_AnimInstance_QueueRender), &prev_ptr)) {
            PluginLog("[DSTAnimInterp] Failed to patch Win64 QueueRender slot %zu", i);
            return false;
        }
        if (!orig_queue_ptr) orig_queue_ptr = prev_ptr;
    }

    g_orig_Update = reinterpret_cast<PFN_AnimState_Update>(orig_update_ptr);
    g_orig_QueueRender = reinterpret_cast<PFN_AnimInstance_QueueRender>(orig_queue_ptr);
    g_orig_Render = reinterpret_cast<PFN_AnimRenderNode_Render>(orig_render_ptr);

    int installed = 2 + static_cast<int>(resolved.queue_slot_count);
    int expected = installed;

    if (resolved.sim_sync_ok) {
        expected += static_cast<int>(resolved.sim_slot_count * 2u);
        void* dtor_hooks[4] = {
            reinterpret_cast<void*>(&Hook_Sim_Dtor<0>),
            reinterpret_cast<void*>(&Hook_Sim_Dtor<1>),
            reinterpret_cast<void*>(&Hook_Sim_Dtor<2>),
            reinterpret_cast<void*>(&Hook_Sim_Dtor<3>),
        };
        int dtor_patched = 0;
        for (size_t i = 0; i < resolved.sim_slot_count; ++i) {
            const size_t idx0 = i * 2u;
            const size_t idx1 = i * 2u + 1u;
            auto* thunk_slot = reinterpret_cast<void**>(static_cast<uintptr_t>(resolved.sim_thunk_slots_va[i]));
            auto* primary_slot = reinterpret_cast<void**>(static_cast<uintptr_t>(resolved.sim_primary_slots_va[i]));

            g_sim_dtor_adj[idx0] = resolved.sim_thunk_adj[i];
            g_sim_dtor_adj[idx1] = 0;
            g_orig_SimDtor[idx0] = reinterpret_cast<PFN_Sim_Dtor>(*thunk_slot);
            g_orig_SimDtor[idx1] = reinterpret_cast<PFN_Sim_Dtor>(*primary_slot);

            void* orig0 = nullptr;
            void* orig1 = nullptr;
            if (PatchPointerSlot(thunk_slot, dtor_hooks[idx0], &orig0) &&
                PatchPointerSlot(primary_slot, dtor_hooks[idx1], &orig1)) {
                g_orig_SimDtor[idx0] = reinterpret_cast<PFN_Sim_Dtor>(orig0);
                g_orig_SimDtor[idx1] = reinterpret_cast<PFN_Sim_Dtor>(orig1);
                dtor_patched += 2;
            }
        }
        if (dtor_patched == static_cast<int>(resolved.sim_slot_count * 2u)) {
            g_sim_dtor_hooked = true;
            installed += dtor_patched;
        } else {
            PluginLog("[DSTAnimInterp] Failed to patch all Win64 Sim::~Sim slots; using wall-clock fallback");
        }
    } else {
        PluginLog("[DSTAnimInterp] Win64 Sim sync unavailable (sim_v30=%zu); using wall-clock fallback",
                  resolved.sim_v30_matches);
    }

    g_hooks_expected.store(expected, std::memory_order_relaxed);
    g_hooks_installed.store(installed, std::memory_order_relaxed);

    PluginLog("[DSTAnimInterp] Installed %d/%d Win64 .rdata vtable hooks (render=%p queue=%p x%zu update=%p sim_dtor=%d)",
              installed,
              expected,
              reinterpret_cast<void*>(static_cast<uintptr_t>(resolved.fn_render_va)),
              reinterpret_cast<void*>(static_cast<uintptr_t>(resolved.fn_queue_render_va)),
              resolved.queue_slot_count,
              reinterpret_cast<void*>(static_cast<uintptr_t>(resolved.fn_update_va)),
              g_sim_dtor_hooked ? 1 : 0);
    return true;
}
#endif

#endif // (__APPLE__ && __x86_64__) || (_WIN32 && x64)

} // namespace

DST_PLUGIN_EXPORT int DST_PLUGIN_CALL dst_plugin_init(const DstHostApi* host) {
    if (!host || host->abi_version != DST_PLUGIN_ABI_VERSION ||
        !host->log_line || !host->get_data_file_path || !host->get_env ||
        !host->read_anim_interp_setting) {
        return 0;
    }
    g_host = *host;

    const std::string env = PluginGetEnv("DST_ANIM_INTERP");
    if (!env.empty()) {
        bool parsed = true;
        if (ParseToggleString(env, parsed)) {
            g_desired_enabled.store(parsed, std::memory_order_relaxed);
        }
    }
    {
        bool stats_on = false;
        const std::string stats_env = PluginGetEnv("DST_ANIM_INTERP_STATS");
        if (!stats_env.empty() && ParseToggleString(stats_env, stats_on)) {
            g_periodic_stats_enabled = stats_on;
        } else {
            const std::string prof_env = PluginGetEnv("DST_BATCH_PROFILE");
            if (!prof_env.empty() && ParseToggleString(prof_env, stats_on)) {
                g_periodic_stats_enabled = stats_on;
            }
        }
        g_stats_window_frames = 0;
        g_stats_window_start = std::chrono::steady_clock::now();
    }
    PollHotToggleSetting(false);

#if defined(__APPLE__) && defined(__x86_64__)
    return InstallMacOSVtableHooks() ? 1 : 0;
#elif defined(_WIN32) && (defined(_M_X64) || defined(__x86_64__))
    return InstallWin64VtableHooks() ? 1 : 0;
#else
    PluginLog("[DSTAnimInterp] Architecture vtable signatures not yet registered; enable failed");
    return 0;
#endif
}

DST_PLUGIN_EXPORT void DST_PLUGIN_CALL dst_plugin_on_end_of_frame(void) {
    const uint64_t frame = g_render_frame.fetch_add(1, std::memory_order_relaxed) + 1;
    ++g_stats_window_frames;
    if (frame % 30u == 0u) {
        PollHotToggleSetting(true);
    }
    if (frame % 60u == 0u) {
        if (!g_periodic_stats_enabled) {
            return;
        }
        const auto now = std::chrono::steady_clock::now();
        const double sec = std::chrono::duration<double>(now - g_stats_window_start).count();
        if (sec < 2.0) {
            return;
        }
        const uint64_t win_frames = g_stats_window_frames;
        g_stats_window_frames = 0;
        g_stats_window_start = now;

        const uint64_t nz_frames = g_stats_nz_subtick_frames.exchange(0, std::memory_order_relaxed);
        const uint64_t sum_ms_x100 = g_stats_subtick_ms_sum_x100.exchange(0, std::memory_order_relaxed);
        const uint64_t boosts = g_stats_queue_boosts.exchange(0, std::memory_order_relaxed);
        const uint64_t renders = g_stats_renders.exchange(0, std::memory_order_relaxed);
        const uint64_t hits = g_stats_interp_hits.exchange(0, std::memory_order_relaxed);
        const uint64_t elems = g_stats_interp_elems.exchange(0, std::memory_order_relaxed);
        const uint64_t snaps = g_stats_snap_skips.exchange(0, std::memory_order_relaxed);
        const uint64_t chits = g_stats_cache_hits.exchange(0, std::memory_order_relaxed);
        const uint64_t cmiss = g_stats_cache_misses.exchange(0, std::memory_order_relaxed);
        const uint64_t ticks = g_stats_sim_ticks.exchange(0, std::memory_order_relaxed);
        const double avg_subtick_ms = nz_frames > 0
            ? (static_cast<double>(sum_ms_x100) / 100.0) / static_cast<double>(nz_frames)
            : 0.0;
        const double cache_pct = (chits + cmiss) > 0
            ? (100.0 * static_cast<double>(chits) / static_cast<double>(chits + cmiss))
            : 0.0;

        const double ts = static_cast<double>(g_frame_time_scale_x100.load(std::memory_order_relaxed)) / 100.0;

        PluginLog(
            "[DSTAnimInterp] enabled=%d hooks=%d/%d sim_sync=%d ts=%.2f nz_subtick_frames=%llu/%llu avg_subtick_ms=%.2f queue_boosts=%llu renders=%llu interp_hits=%llu interp_elems=%llu snap_skips=%llu cache=%.1f%%(%llu/%llu) sim_ticks=%llu",
            g_enabled.load(std::memory_order_relaxed) ? 1 : 0,
            g_hooks_installed.load(std::memory_order_relaxed),
            g_hooks_expected.load(std::memory_order_relaxed),
            g_sim_sync_active.load(std::memory_order_relaxed) ? 1 : 0,
            ts,
            static_cast<unsigned long long>(nz_frames),
            static_cast<unsigned long long>(win_frames),
            avg_subtick_ms,
            static_cast<unsigned long long>(boosts),
            static_cast<unsigned long long>(renders),
            static_cast<unsigned long long>(hits),
            static_cast<unsigned long long>(elems),
            static_cast<unsigned long long>(snaps),
            cache_pct,
            static_cast<unsigned long long>(chits),
            static_cast<unsigned long long>(chits + cmiss),
            static_cast<unsigned long long>(ticks));
    }
}
