#include "engine_opt_patch.h"
#include "batch_patch.h"
#include "../platform/config_parse.h"
#include "../platform/host.h"

#include <atomic>
#include <cstdint>
#include <cstring>
#include <vector>

#if defined(_WIN32) && (defined(_M_X64) || defined(__x86_64__))
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #include <windows.h>
    #define DST_ENGINE_OPT_WIN64 1
#else
    #define DST_ENGINE_OPT_WIN64 0
#endif

namespace dst::engine_opt {

#if DST_ENGINE_OPT_WIN64

namespace {

using ShaderApplyFn = void (*)(void* prog, void* uniform_table, void* gl_state);
using DrawPrimitivesFn = void (*)(void* dev, const float* mw_rowmajor, int first, int count, int prim_type);
using DrawPrimAltFn = void (*)(void* dev, const float* mw_rowmajor, int first, int prim_type);
using AnimNodeCtorFn = void* (*)(void* self, void* anim_state, void* matrix);
using KleiMallocInternalFn = void* (*)(int heap_id, size_t size, uint32_t align, uint32_t flags,
                                       uint32_t tag, const char* file, uint32_t line);
using KleiFreeInternalFn = void (*)(int heap_id, void* ptr);
using CommitRenderStateFn = void (*)(void* dev);
using GlUniformMat23Fn = void (DST_GL_APIENTRY*)(GLint location, GLsizei count, GLboolean transpose, const GLfloat* value);

struct EngineOffsets {
    bool initialized = false;
    bool shader_hook_active = false;
    bool draw_hook_active = false;
    bool ground_hook_active = false;
    bool anim_pool_hook_active = false;

    uintptr_t mod_start = 0;
    uintptr_t mod_end = 0;
    uintptr_t text_start = 0;
    uintptr_t text_end = 0;
    uintptr_t rdata_start = 0;
    uintptr_t rdata_end = 0;
    void* relay_page = nullptr;

    // GLShaderProgram::Apply (0x140387610) & ApplyStage (0x140386F90)
    ShaderApplyFn orig_shader_apply = nullptr;
    uint32_t off_gl_prog = 0;        // 0xEC
    uint32_t off_vs_stage = 0;       // 0x08
    uint32_t off_fs_stage = 0;       // 0x60
    uint32_t off_cache_vec = 0;      // 0x158
    uint32_t off_ut_buckets = 0;     // 0x8010
    uint32_t off_ut_nbuckets = 0;    // 0x8018
    uint32_t off_ut_stacks = 0;      // 0x8388
    GlUniformMat23Fn* iat_uniform_mat2fv = nullptr;
    GlUniformMat23Fn* iat_uniform_mat3fv = nullptr;

    // GLRenderDevice::DrawPrimitives (0x140379E10) & DrawPrimAlt (0x140379D30)
    DrawPrimitivesFn orig_draw_primitives = nullptr;
    DrawPrimAltFn orig_draw_prim_alt = nullptr;
    uint32_t off_dev_ut = 0;              // 0x188
    uint32_t off_prog_vdecl_mask = 0;     // 0xF0
    uint32_t matrix_w_stack_idx = 7;

    // Component D: AnimRenderNode per-frame slab pool (skips global CriticalSection + linear pool scan in KleiMalloc/KleiFree)
    AnimNodeCtorFn orig_anim_node_ctor = nullptr;
    KleiMallocInternalFn orig_klei_malloc_internal = nullptr;
    KleiFreeInternalFn orig_klei_free_internal = nullptr;
};

EngineOffsets g_eng;

constexpr uint32_t kSlabClasses = 4u;
constexpr uint32_t kSlabClassShift = 24u; // 16 MB virtual address region per size class
constexpr size_t kSlabRegionBytes = static_cast<size_t>(1u) << kSlabClassShift;
constexpr size_t kSlabReserveBytes = kSlabRegionBytes * kSlabClasses; // 64 MB total virtual reservation
constexpr size_t kSlabCommitStep = 256u * 1024u;
constexpr size_t kSlabBlockSizes[kSlabClasses] = {64u, 96u, 192u, 512u};

struct AnimSlabPool {
    uintptr_t base = 0;
    std::atomic<DWORD> owner_tid{0};
    void* local_free[kSlabClasses] = {};
    size_t bumped[kSlabClasses] = {};
    size_t committed[kSlabClasses] = {};
    std::atomic<void*> remote_free[kSlabClasses] = {};
};

AnimSlabPool g_slab;

constexpr size_t kMaxFastBindings = 64;
constexpr size_t kFpcCacheSize = 64;
constexpr size_t kProgHandleSlots = 1024;
constexpr size_t kVbHandleSlots = 16384;
constexpr size_t kVboMaskSlots = 65536;

struct FastUniformBinding {
    uint32_t stack_byte_off; // stack_idx * 0x90
    uint32_t* cached_ver_ptr;
    GLint gl_loc;
    int32_t arr_count;
    uint8_t type;
};

struct FastProgCache {
    void* prog = nullptr;
    void* uniform_table = nullptr;
    const void* vs_begin = nullptr;
    const void* vs_end = nullptr;
    const void* fs_begin = nullptr;
    const void* fs_end = nullptr;
    const void* groups_begin = nullptr;
    GLuint gl_prog = 0;
    uint32_t prog_vdecl_mask = 0;
    uint32_t count = 0;
    uint32_t non_mw_count = 0;
    bool valid = false;
    FastUniformBinding bindings[kMaxFastBindings];
};

struct CachedProgHandle {
    void* prog_obj = nullptr;
    FastProgCache* fpc = nullptr;
    GLuint gl_prog = 0;
    uint32_t prog_vdecl_mask = 0;
    bool valid = false;
};

struct CachedGroundVb {
    GLuint gl_vbo = 0;
    GLsizei draw_count = 0;
};

struct ThreadEngineCache {
    FastProgCache fpc[kFpcCacheSize];
    CachedProgHandle prog_by_handle[kProgHandleSlots];
    GLuint vb_gl_by_handle[kVbHandleSlots];
    CachedGroundVb ground_vb_by_handle[kVbHandleSlots];
    uint8_t vbo_in_cache[kVboMaskSlots];
    std::vector<uint32_t> cached_vb_handles;
    std::vector<uint32_t> cached_ground_vb_handles;
    bool ground_mw_valid = false;
    float last_ground_mw[16] = {0};
    int anim_ctor_depth = 0;
    uint8_t slab_owner_state = 0; // 0 = unknown, 1 = owner (render thread), 2 = other thread

    void ClearAll() {
        for (size_t i = 0; i < kFpcCacheSize; ++i) {
            fpc[i].prog = nullptr;
            fpc[i].valid = false;
        }
        for (size_t i = 0; i < kProgHandleSlots; ++i) {
            prog_by_handle[i].valid = false;
            prog_by_handle[i].prog_obj = nullptr;
            prog_by_handle[i].fpc = nullptr;
        }
        std::memset(vb_gl_by_handle, 0, sizeof(vb_gl_by_handle));
        std::memset(ground_vb_by_handle, 0, sizeof(ground_vb_by_handle));
        std::memset(vbo_in_cache, 0, sizeof(vbo_in_cache));
        cached_vb_handles.clear();
        cached_ground_vb_handles.clear();
        ground_mw_valid = false;
    }

    void InvalidateProgram(GLuint gl_prog) {
        if (gl_prog == 0) return;
        for (size_t i = 0; i < kFpcCacheSize; ++i) {
            if (fpc[i].gl_prog == gl_prog) {
                fpc[i].prog = nullptr;
                fpc[i].valid = false;
            }
        }
        for (size_t i = 0; i < kProgHandleSlots; ++i) {
            if (prog_by_handle[i].valid && prog_by_handle[i].gl_prog == gl_prog) {
                prog_by_handle[i].valid = false;
                prog_by_handle[i].prog_obj = nullptr;
                prog_by_handle[i].fpc = nullptr;
            }
        }
        ground_mw_valid = false;
    }

    void InvalidateVbo(GLuint gl_vbo) {
        if (gl_vbo == 0) return;
        if (gl_vbo < kVboMaskSlots && vbo_in_cache[gl_vbo] == 0) {
            return;
        }
        size_t w = 0;
        for (size_t r = 0; r < cached_vb_handles.size(); ++r) {
            const uint32_t h = cached_vb_handles[r];
            if (h < kVbHandleSlots && vb_gl_by_handle[h] == gl_vbo) {
                vb_gl_by_handle[h] = 0;
            } else {
                cached_vb_handles[w++] = h;
            }
        }
        cached_vb_handles.resize(w);

        size_t gw = 0;
        for (size_t r = 0; r < cached_ground_vb_handles.size(); ++r) {
            const uint32_t h = cached_ground_vb_handles[r];
            if (h < kVbHandleSlots && ground_vb_by_handle[h].gl_vbo == gl_vbo) {
                ground_vb_by_handle[h].gl_vbo = 0;
                ground_vb_by_handle[h].draw_count = 0;
            } else {
                cached_ground_vb_handles[gw++] = h;
            }
        }
        cached_ground_vb_handles.resize(gw);

        if (gl_vbo < kVboMaskSlots) {
            vbo_in_cache[gl_vbo] = 0;
        }
    }

    void RecordVbHandle(uint32_t vb_handle, GLuint gl_vbo) {
        if (vb_handle >= kVbHandleSlots || gl_vbo == 0) return;
        if (vb_gl_by_handle[vb_handle] == gl_vbo) return;
        if (vb_gl_by_handle[vb_handle] == 0) {
            cached_vb_handles.push_back(vb_handle);
        }
        vb_gl_by_handle[vb_handle] = gl_vbo;
        if (gl_vbo < kVboMaskSlots) {
            vbo_in_cache[gl_vbo] = 1;
        }
    }

    void RecordGroundVbHandle(uint32_t vb_handle, GLuint gl_vbo, GLsizei draw_count) {
        if (vb_handle >= kVbHandleSlots || gl_vbo == 0 || draw_count <= 0) return;
        CachedGroundVb& gv = ground_vb_by_handle[vb_handle];
        if (gv.gl_vbo == gl_vbo && gv.draw_count == draw_count) return;
        if (gv.gl_vbo == 0) {
            cached_ground_vb_handles.push_back(vb_handle);
        }
        gv.gl_vbo = gl_vbo;
        gv.draw_count = draw_count;
        if (gl_vbo < kVboMaskSlots) {
            vbo_in_cache[gl_vbo] = 1;
        }
    }
};

thread_local ThreadEngineCache tl_eng;

struct KleiHashNode {
    uint32_t key;
    uint32_t val;
    KleiHashNode* next;
};

bool MatchPattern(const uint8_t* p, const int16_t* pat, size_t len) {
    for (size_t i = 0; i < len; ++i) {
        if (pat[i] >= 0 && p[i] != static_cast<uint8_t>(pat[i])) {
            return false;
        }
    }
    return true;
}

bool LocateExecutableSections(EngineOffsets& eng) {
    HMODULE exe = GetModuleHandleW(nullptr);
    if (!exe) return false;
    const auto* base = reinterpret_cast<const uint8_t*>(exe);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return false;

    eng.mod_start = reinterpret_cast<uintptr_t>(base);
    eng.mod_end = eng.mod_start + nt->OptionalHeader.SizeOfImage;

    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++sec) {
        if (std::memcmp(sec->Name, ".text", 5) == 0 && sec->Name[5] == '\0') {
            eng.text_start = eng.mod_start + sec->VirtualAddress;
            eng.text_end = eng.text_start + sec->Misc.VirtualSize;
        } else if (std::memcmp(sec->Name, ".rdata", 6) == 0 && sec->Name[6] == '\0') {
            eng.rdata_start = eng.mod_start + sec->VirtualAddress;
            eng.rdata_end = eng.rdata_start + sec->Misc.VirtualSize;
        }
    }
    return eng.text_end > eng.text_start && eng.rdata_end > eng.rdata_start;
}

bool LookupUniformStackIdx(const uint8_t* ut, uint32_t param_hash, uint32_t& out_stack_idx) {
    const uint32_t nbuckets = *reinterpret_cast<const uint32_t*>(ut + g_eng.off_ut_nbuckets);
    const auto* buckets = *reinterpret_cast<KleiHashNode* const* const*>(ut + g_eng.off_ut_buckets);
    if (nbuckets == 0u || !buckets) return false;

    KleiHashNode* const end_node = buckets[nbuckets];
    KleiHashNode* node = buckets[param_hash % nbuckets];
    while (node && node != end_node) {
        if (node->key == param_hash) {
            out_stack_idx = node->val;
            return true;
        }
        node = node->next;
    }
    return false;
}

bool AppendStageBindings(const uint8_t* stage, const uint8_t* groups_base, const uint8_t* ut,
                         FastProgCache& fpc) {
    const auto* idx_cur = *reinterpret_cast<const uint32_t* const*>(stage + 0x40);
    const auto* idx_end = *reinterpret_cast<const uint32_t* const*>(stage + 0x48);
    if (idx_cur == idx_end) return true;
    if (!idx_cur || !idx_end || idx_cur > idx_end || !groups_base) return false;

    for (; idx_cur < idx_end; ++idx_cur) {
        const uint32_t gidx = *idx_cur;
        const uint8_t* const grp = groups_base + static_cast<size_t>(gidx) * 0x48u;
        const auto* p_begin = *reinterpret_cast<const uint8_t* const*>(grp + 0x30);
        const auto* p_end = *reinterpret_cast<const uint8_t* const*>(grp + 0x38);
        if (p_begin == p_end) continue;
        if (!p_begin || !p_end || p_begin > p_end) return false;

        const int32_t type = *reinterpret_cast<const int32_t*>(grp + 0x00);
        if (type < 0 || type > 20 ||
            type == 9 || (type >= 11 && type <= 14) || (type >= 16 && type <= 19)) {
            return false;
        }

        const auto* arr_begin = *reinterpret_cast<const uint8_t* const*>(grp + 0x10);
        const auto* arr_end = *reinterpret_cast<const uint8_t* const*>(grp + 0x18);
        int32_t arr_cnt = 1;
        if (arr_end > arr_begin) {
            const ptrdiff_t n = (arr_end - arr_begin) / 24;
            if (n > 1) arr_cnt = static_cast<int32_t>(n);
        }

        const size_t n_params = static_cast<size_t>(p_end - p_begin) / 0x18u;
        for (size_t pi = 0; pi < n_params; ++pi) {
            if (fpc.count >= kMaxFastBindings) return false;
            const uint8_t* const param = p_begin + pi * 0x18u;
            const uint32_t hash = *reinterpret_cast<const uint32_t*>(param + 0x00);
            uint32_t stack_idx = 0;
            if (!LookupUniformStackIdx(ut, hash, stack_idx)) {
                return false;
            }
            FastUniformBinding& b = fpc.bindings[fpc.count++];
            b.stack_byte_off = stack_idx * 0x90u;
            b.cached_ver_ptr = reinterpret_cast<uint32_t*>(const_cast<uint8_t*>(param + 0x10));
            b.gl_loc = *reinterpret_cast<const GLint*>(param + 0x14);
            b.arr_count = arr_cnt;
            b.type = static_cast<uint8_t>(type);
        }
    }
    return true;
}

inline void DispatchUniformDirect(const FastUniformBinding& b, const float* data) {
    switch (b.type) {
        case 0:
        case 1:
            dst::batch::Hook_glUniform1f(b.gl_loc, data[0]);
            break;
        case 2:
            dst::batch::Hook_glUniform2fv(b.gl_loc, b.arr_count, data);
            break;
        case 3:
            dst::batch::Hook_glUniform3fv(b.gl_loc, b.arr_count, data);
            break;
        case 4:
            dst::batch::Hook_glUniform4fv(b.gl_loc, b.arr_count, data);
            break;
        case 5:
            dst::batch::Hook_glUniform1fv(b.gl_loc, 1, data);
            break;
        case 6:
            dst::batch::Hook_glUniform2fv(b.gl_loc, 2, data);
            break;
        case 7:
            dst::batch::Hook_glUniform3fv(b.gl_loc, 3, data);
            break;
        case 8:
            dst::batch::Hook_glUniform4fv(b.gl_loc, 4, data);
            break;
        case 10:
            if (g_eng.iat_uniform_mat2fv && *g_eng.iat_uniform_mat2fv) {
                (*g_eng.iat_uniform_mat2fv)(b.gl_loc, 1, GL_TRUE, data);
            }
            break;
        case 15:
            if (g_eng.iat_uniform_mat3fv && *g_eng.iat_uniform_mat3fv) {
                (*g_eng.iat_uniform_mat3fv)(b.gl_loc, 1, GL_TRUE, data);
            }
            break;
        case 20:
            dst::batch::Hook_glUniformMatrix4fv(b.gl_loc, 1, GL_FALSE, data);
            break;
        default:
            break;
    }
}

inline FastProgCache* GetOrBuildFastProgCache(void* prog_v, void* ut_v) {
    auto* const prog = reinterpret_cast<const uint8_t*>(prog_v);
    auto* const ut = reinterpret_cast<const uint8_t*>(ut_v);
    const GLuint gl_prog = *reinterpret_cast<const GLuint*>(prog + g_eng.off_gl_prog);
    const uint8_t* const vs_stage = prog + g_eng.off_vs_stage;
    const uint8_t* const fs_stage = prog + g_eng.off_fs_stage;
    const void* const vs_begin = *reinterpret_cast<const void* const*>(vs_stage + 0x40);
    const void* const vs_end = *reinterpret_cast<const void* const*>(vs_stage + 0x48);
    const void* const fs_begin = *reinterpret_cast<const void* const*>(fs_stage + 0x40);
    const void* const fs_end = *reinterpret_cast<const void* const*>(fs_stage + 0x48);
    const uint8_t* const groups_base = *reinterpret_cast<const uint8_t* const*>(prog + g_eng.off_cache_vec + 0x08);

    const size_t slot = (reinterpret_cast<uintptr_t>(prog_v) >> 5) & (kFpcCacheSize - 1);
    FastProgCache& c = tl_eng.fpc[slot];
    if (c.prog == prog_v && c.valid &&
        c.gl_prog == gl_prog &&
        c.uniform_table == ut_v &&
        c.vs_begin == vs_begin && c.vs_end == vs_end &&
        c.fs_begin == fs_begin && c.fs_end == fs_end &&
        c.groups_begin == groups_base) {
        return &c;
    }

    c.prog = prog_v;
    c.uniform_table = ut_v;
    c.vs_begin = vs_begin;
    c.vs_end = vs_end;
    c.fs_begin = fs_begin;
    c.fs_end = fs_end;
    c.groups_begin = groups_base;
    c.gl_prog = gl_prog;
    c.prog_vdecl_mask = g_eng.off_prog_vdecl_mask
                            ? *reinterpret_cast<const uint32_t*>(prog + g_eng.off_prog_vdecl_mask)
                            : 0u;
    c.count = 0;
    c.valid = false;

    if (AppendStageBindings(vs_stage, groups_base, ut, c) &&
        AppendStageBindings(fs_stage, groups_base, ut, c)) {
        // Partition MatrixW bindings (stack 7) to the tail so skip_matrix_w loop has zero branches.
        const uint32_t mw_off = g_eng.matrix_w_stack_idx * 0x90u;
        uint32_t lo = 0;
        uint32_t hi = c.count;
        while (lo < hi) {
            if (c.bindings[lo].stack_byte_off == mw_off) {
                --hi;
                FastUniformBinding tmp = c.bindings[lo];
                c.bindings[lo] = c.bindings[hi];
                c.bindings[hi] = tmp;
            } else {
                ++lo;
            }
        }
        c.non_mw_count = lo;
        c.valid = true;
        return &c;
    }
    return nullptr;
}

inline bool SyncUniformBindings(const FastProgCache& c, const uint8_t* ut, bool skip_matrix_w) {
    const uint8_t* const stacks_base = *reinterpret_cast<const uint8_t* const*>(ut + g_eng.off_ut_stacks);
    if (!stacks_base) return false;

    const uint32_t n = skip_matrix_w ? c.non_mw_count : c.count;
    const FastUniformBinding* const bs = c.bindings;
    for (uint32_t i = 0; i < n; ++i) {
        const FastUniformBinding& b = bs[i];
        const uint8_t* const st = stacks_base + b.stack_byte_off;
        const uint32_t depth = *reinterpret_cast<const uint32_t*>(st + 0x88);
        if (depth == 0u) return false;
        const uint8_t* const top = (st + 0x08) + static_cast<size_t>(depth - 1u) * 0x10u;
        const uint32_t ver = *reinterpret_cast<const uint32_t*>(top);
        if (*b.cached_ver_ptr == ver) continue;
        *b.cached_ver_ptr = ver;
        const float* const data = *reinterpret_cast<const float* const*>(top + 0x08);
        DispatchUniformDirect(b, data);
    }
    return true;
}

void Hook_ShaderApply(void* prog_v, void* ut_v, void* gl_state_v) {
    auto* const gl_state = reinterpret_cast<uint8_t*>(gl_state_v);
    const uint32_t desired_prog_handle = *reinterpret_cast<const uint32_t*>(gl_state + 0x1C);

    FastProgCache* fpc = GetOrBuildFastProgCache(prog_v, ut_v);
    if (!fpc) {
        // Still record gl_prog + prog_vdecl_mask (with fpc=nullptr) so FastDrawPrimAlt can
        // fast-path ground programs whose uniforms (e.g. MatrixPVW) go through orig_shader_apply.
        if (desired_prog_handle < kProgHandleSlots && prog_v != nullptr) {
            const auto* prog = reinterpret_cast<const uint8_t*>(prog_v);
            const GLuint gl_prog = *reinterpret_cast<const GLuint*>(prog + g_eng.off_gl_prog);
            if (gl_prog != 0) {
                CachedProgHandle& ch = tl_eng.prog_by_handle[desired_prog_handle];
                if (!ch.valid || ch.prog_obj != prog_v || ch.gl_prog != gl_prog) {
                    ch.prog_obj = prog_v;
                    ch.fpc = nullptr;
                    ch.gl_prog = gl_prog;
                    ch.prog_vdecl_mask = g_eng.off_prog_vdecl_mask
                                             ? *reinterpret_cast<const uint32_t*>(prog + g_eng.off_prog_vdecl_mask)
                                             : 0u;
                    ch.valid = true;
                }
            }
        }
        g_eng.orig_shader_apply(prog_v, ut_v, gl_state_v);
        return;
    }

    if (desired_prog_handle < kProgHandleSlots) {
        CachedProgHandle& ch = tl_eng.prog_by_handle[desired_prog_handle];
        if (!ch.valid || ch.prog_obj != prog_v || ch.gl_prog != fpc->gl_prog || ch.fpc != fpc) {
            ch.prog_obj = prog_v;
            ch.fpc = fpc;
            ch.gl_prog = fpc->gl_prog;
            ch.prog_vdecl_mask = fpc->prog_vdecl_mask;
            ch.valid = true;
        }
    }

    if (*reinterpret_cast<const uint32_t*>(gl_state + 0x18) != desired_prog_handle) {
        dst::batch::Hook_glUseProgram(fpc->gl_prog);
        *reinterpret_cast<uint32_t*>(gl_state + 0x18) = desired_prog_handle;
    }

    if (!SyncUniformBindings(*fpc, reinterpret_cast<const uint8_t*>(ut_v), false)) {
        g_eng.orig_shader_apply(prog_v, ut_v, gl_state_v);
    }
}

void FastAnimDrawPrimitives(void* dev_v, const float* mw_rowmajor, int first, int count, int prim_type) {
    auto* const dev = reinterpret_cast<uint8_t*>(dev_v);
    if (dst::batch::IsFastAnimGpuPathEligible() &&
        prim_type == 6 && count > 0 && mw_rowmajor != nullptr &&
        *reinterpret_cast<const int32_t*>(dev + 0x20) == -1) {
        const uint32_t vb_handle = *reinterpret_cast<const uint32_t*>(dev + 0x14);
        const uint32_t prog_handle = *reinterpret_cast<const uint32_t*>(dev + 0x2C);
        const uint32_t bound_vdecl = *reinterpret_cast<const uint32_t*>(dev + 0x18);
        const uint32_t desired_vdecl = *reinterpret_cast<const uint32_t*>(dev + 0x1C);

        if (vb_handle < kVbHandleSlots && prog_handle < kProgHandleSlots &&
            bound_vdecl == desired_vdecl) {
            const GLuint gl_vbo = tl_eng.vb_gl_by_handle[vb_handle];
            const CachedProgHandle& ch = tl_eng.prog_by_handle[prog_handle];
            if (gl_vbo != 0 && ch.valid && ch.fpc && ch.fpc->valid &&
                *reinterpret_cast<const uint32_t*>(dev + 0x30) == ch.prog_vdecl_mask) {
                void* const ut_v = *reinterpret_cast<void* const*>(dev + g_eng.off_dev_ut);
                FastProgCache* fpc = ch.fpc;
                if (fpc->uniform_table != ut_v || fpc->prog != ch.prog_obj) {
                    fpc = GetOrBuildFastProgCache(ch.prog_obj, ut_v);
                }
                if (fpc) {
                    // 1. Commit any dirty GL render state (stencil/depth/colormask).
                    auto* const vtbl = *reinterpret_cast<void* const* const*>(dev_v);
                    reinterpret_cast<CommitRenderStateFn>(vtbl[2])(dev_v);

                    // 2. Sync active shader program if changed.
                    if (*reinterpret_cast<const uint32_t*>(dev + 0x28) != prog_handle) {
                        dst::batch::Hook_glUseProgram(fpc->gl_prog);
                        *reinterpret_cast<uint32_t*>(dev + 0x28) = prog_handle;
                    }

                    // 3. Sync all non-MatrixW uniforms (handles PARAMS/COLOUR_XFORM push & pop).
                    if (SyncUniformBindings(*fpc, reinterpret_cast<const uint8_t*>(ut_v), true)) {
                        // 4. Direct zero-transpose GPU batch submit!
                        if (dst::batch::TryFastAnimGpuDraw(fpc->gl_prog, gl_vbo, mw_rowmajor, first, count)) {
                            *reinterpret_cast<uint32_t*>(dev + 0x10) = vb_handle;
                            return;
                        }
                    }
                }
            }
        }
    }

    // Fallback to original DrawPrimitives (also populates caches on first draw of a VB/prog).
    g_eng.orig_draw_primitives(dev_v, mw_rowmajor, first, count, prim_type);

    if (prim_type == 6 && count > 0 && dst::batch::IsStandardAnimVao0State()) {
        const uint32_t vb_handle = *reinterpret_cast<const uint32_t*>(dev + 0x14);
        const GLuint gl_vbo = dst::batch::GetTrackedBoundVbo();
        if (vb_handle < kVbHandleSlots && gl_vbo != 0) {
            tl_eng.RecordVbHandle(vb_handle, gl_vbo);
        }
    }
}

void FastDrawPrimAlt(void* dev_v, const float* mw_rowmajor, int first, int prim_type) {
    auto* const dev = reinterpret_cast<uint8_t*>(dev_v);
    if (prim_type == 6 && mw_rowmajor != nullptr && tl_eng.ground_mw_valid &&
        *reinterpret_cast<const int32_t*>(dev + 0x20) == -1) {
        const uint32_t vb_handle = *reinterpret_cast<const uint32_t*>(dev + 0x14);
        const uint32_t prog_handle = *reinterpret_cast<const uint32_t*>(dev + 0x2C);
        const uint32_t bound_vdecl = *reinterpret_cast<const uint32_t*>(dev + 0x18);
        const uint32_t desired_vdecl = *reinterpret_cast<const uint32_t*>(dev + 0x1C);

        if (vb_handle < kVbHandleSlots && prog_handle < kProgHandleSlots &&
            bound_vdecl == desired_vdecl) {
            const CachedGroundVb& gv = tl_eng.ground_vb_by_handle[vb_handle];
            const CachedProgHandle& ch = tl_eng.prog_by_handle[prog_handle];
            if (gv.gl_vbo != 0 && gv.draw_count > 0 && ch.valid &&
                *reinterpret_cast<const uint32_t*>(dev + 0x30) == ch.prog_vdecl_mask &&
                *reinterpret_cast<const uint32_t*>(dev + 0x28) == prog_handle &&
                dst::batch::IsGroundBatchActive(ch.gl_prog) &&
                std::memcmp(mw_rowmajor, tl_eng.last_ground_mw, 16 * sizeof(float)) == 0) {
                // Commit any dirty GL render state; if state changed, TryFastGroundGpuDraw sees deferred_state_mask != 0 and falls back.
                auto* const vtbl = *reinterpret_cast<void* const* const*>(dev_v);
                reinterpret_cast<CommitRenderStateFn>(vtbl[2])(dev_v);

                if (dst::batch::TryFastGroundGpuDraw(ch.gl_prog, gv.gl_vbo, first, gv.draw_count)) {
                    *reinterpret_cast<uint32_t*>(dev + 0x10) = vb_handle;
                    return;
                }
            }
        }
    }

    g_eng.orig_draw_prim_alt(dev_v, mw_rowmajor, first, prim_type);

    if (prim_type == 6 && mw_rowmajor != nullptr) {
        const GLuint cur_prog = dst::batch::GetTrackedBoundProgram();
        if (cur_prog != 0 && dst::batch::IsGroundBatchActive(cur_prog)) {
            std::memcpy(tl_eng.last_ground_mw, mw_rowmajor, 16 * sizeof(float));
            tl_eng.ground_mw_valid = true;
            const uint32_t vb_handle = *reinterpret_cast<const uint32_t*>(dev + 0x14);
            const GLuint gl_vbo = dst::batch::GetTrackedBoundVbo();
            const GLsizei draw_cnt = dst::batch::GetLastGroundDrawCount();
            if (vb_handle < kVbHandleSlots && gl_vbo != 0 && draw_cnt > 0) {
                tl_eng.RecordGroundVbHandle(vb_handle, gl_vbo, draw_cnt);
            }
        } else {
            tl_eng.ground_mw_valid = false;
        }
    }
}

void* AllocNearExecutablePage(uintptr_t anchor_start, uintptr_t anchor_end) {
    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    const uintptr_t gran = si.dwAllocationGranularity ? si.dwAllocationGranularity : 0x10000u;
    constexpr uintptr_t kMaxDist = 0x70000000u; // ~1.75GB well within ±2GB rel32

    // Search forward from anchor_end first, then backward from anchor_start.
    uintptr_t lo = (anchor_start > kMaxDist) ? (anchor_start - kMaxDist) : gran;
    uintptr_t hi = anchor_end + kMaxDist;

    auto try_range = [&](uintptr_t start, uintptr_t end) -> void* {
        uintptr_t addr = (start + gran - 1u) & ~(gran - 1u);
        while (addr < end) {
            MEMORY_BASIC_INFORMATION mbi{};
            if (VirtualQuery(reinterpret_cast<const void*>(addr), &mbi, sizeof(mbi)) == 0) {
                break;
            }
            if (mbi.State == MEM_FREE && mbi.RegionSize >= 4096) {
                uintptr_t cand = (reinterpret_cast<uintptr_t>(mbi.BaseAddress) + gran - 1u) & ~(gran - 1u);
                if (cand >= start && cand + 4096 <= end) {
                    void* p = VirtualAlloc(reinterpret_cast<void*>(cand), 4096,
                                           MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
                    if (p) return p;
                }
            }
            const uintptr_t next = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
            if (next <= addr) break;
            addr = next;
        }
        return nullptr;
    };

    if (void* p = try_range(anchor_end, hi)) return p;
    return try_range(lo, anchor_start);
}

bool InstallShaderApplyVtableHook(EngineOffsets& eng) {
    // Signature of GLShaderProgram::Apply (0x140387610):
    // 48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 48 83 EC 20
    // 41 8B 40 1C 49 8B F8 48 8B EA 48 8B F1 41 39 40 18 74 14
    // 8B 89 [off_gl_prog:4] FF 15 [rel32] 44 8B 5F 1C 44 89 5F 18
    // 48 8D 4E [off_vs:1] 48 8D 96 [off_cache:4] 4C 8B CF 4C 8B C5 E8 [rel32:ApplyStage]
    // 48 8D 4E [off_fs:1] 48 8D 96 [off_cache:4]
    static constexpr int16_t kSigShaderApply[] = {
        0x48, 0x89, 0x5C, 0x24, 0x08,
        0x48, 0x89, 0x6C, 0x24, 0x10,
        0x48, 0x89, 0x74, 0x24, 0x18,
        0x57,
        0x48, 0x83, 0xEC, 0x20,
        0x41, 0x8B, 0x40, 0x1C,
        0x49, 0x8B, 0xF8,
        0x48, 0x8B, 0xEA,
        0x48, 0x8B, 0xF1,
        0x41, 0x39, 0x40, 0x18,
        0x74, 0x14,
        0x8B, 0x89, -1, -1, 0x00, 0x00,
        0xFF, 0x15, -1, -1, -1, -1,
        0x44, 0x8B, 0x5F, 0x1C,
        0x44, 0x89, 0x5F, 0x18,
        0x48, 0x8D, 0x4E, -1,
        0x48, 0x8D, 0x96, -1, -1, 0x00, 0x00,
        0x4C, 0x8B, 0xCF,
        0x4C, 0x8B, 0xC5,
        0xE8, -1, -1, -1, -1,
        0x48, 0x8D, 0x4E, -1,
        0x48, 0x8D, 0x96, -1, -1, 0x00, 0x00
    };
    constexpr size_t kSigLen = sizeof(kSigShaderApply) / sizeof(kSigShaderApply[0]);

    const auto* text = reinterpret_cast<const uint8_t*>(eng.text_start);
    const size_t text_len = eng.text_end - eng.text_start;

    uintptr_t va_apply = 0;
    uintptr_t va_stage = 0;
    for (size_t i = 0; i + kSigLen <= text_len; ++i) {
        if (text[i] != 0x48 || text[i + 1] != 0x89 || text[i + 20] != 0x41) continue;
        if (!MatchPattern(text + i, kSigShaderApply, kSigLen)) continue;

        uint32_t off_gl_prog = 0;
        uint32_t off_cache1 = 0, off_cache2 = 0;
        int32_t stage_rel = 0;
        std::memcpy(&off_gl_prog, text + i + 41, 4);
        const uint8_t off_vs = text[i + 62];
        std::memcpy(&off_cache1, text + i + 66, 4);
        std::memcpy(&stage_rel, text + i + 77, 4);
        const uint8_t off_fs = text[i + 84];
        std::memcpy(&off_cache2, text + i + 88, 4);
        if (off_cache1 != off_cache2) continue;

        const uintptr_t cand_stage = eng.text_start + i + 81 + static_cast<intptr_t>(stage_rel);
        if (cand_stage < eng.text_start || cand_stage + 0x480 > eng.text_end) continue;

        va_apply = eng.text_start + i;
        va_stage = cand_stage;
        eng.off_gl_prog = off_gl_prog;
        eng.off_vs_stage = off_vs;
        eng.off_fs_stage = off_fs;
        eng.off_cache_vec = off_cache1;
        break;
    }

    if (!va_apply || !va_stage) {
        dst::host::LogMsg("ENGINE_OPT: GLShaderProgram::Apply signature not found");
        return false;
    }

    // Extract UniformStackTable offsets & mat2/mat3 IAT pointers from ApplyStage body (first 0x480 bytes).
    const auto* sp = reinterpret_cast<const uint8_t*>(va_stage);
    bool found_ut_hash = false;
    bool found_ut_stacks = false;
    int mat23_found = 0;
    for (size_t k = 0; k + 20 < 0x480; ++k) {
        // 44 8B 87 [nbuckets:4] 4C 8B 8F [buckets:4]
        if (!found_ut_hash &&
            sp[k] == 0x44 && sp[k + 1] == 0x8B && sp[k + 2] == 0x87 &&
            sp[k + 7] == 0x4C && sp[k + 8] == 0x8B && sp[k + 9] == 0x8F) {
            std::memcpy(&eng.off_ut_nbuckets, sp + k + 3, 4);
            std::memcpy(&eng.off_ut_buckets, sp + k + 10, 4);
            found_ut_hash = true;
        }
        // 48 03 8F [stacks:4] 39 B1 88 00 00 00
        if (!found_ut_stacks &&
            sp[k] == 0x48 && sp[k + 1] == 0x03 && sp[k + 2] == 0x8F &&
            sp[k + 7] == 0x39 && sp[k + 8] == 0xB1 && sp[k + 9] == 0x88 && sp[k + 10] == 0x00) {
            std::memcpy(&eng.off_ut_stacks, sp + k + 3, 4);
            found_ut_stacks = true;
        }
        // case 10 (mat2fv) and case 15 (mat3fv): BA 01 00 00 00 41 B0 01 FF 15 [rel32]
        if (sp[k] == 0xBA && sp[k + 1] == 0x01 && sp[k + 2] == 0x00 && sp[k + 3] == 0x00 && sp[k + 4] == 0x00 &&
            sp[k + 5] == 0x41 && sp[k + 6] == 0xB0 && sp[k + 7] == 0x01 &&
            sp[k + 8] == 0xFF && sp[k + 9] == 0x15) {
            int32_t rel = 0;
            std::memcpy(&rel, sp + k + 10, 4);
            const uintptr_t iat_va = va_stage + k + 14 + static_cast<intptr_t>(rel);
            if (iat_va >= eng.mod_start && iat_va + sizeof(void*) <= eng.mod_end) {
                if (mat23_found == 0) eng.iat_uniform_mat2fv = reinterpret_cast<GlUniformMat23Fn*>(iat_va);
                else if (mat23_found == 1) eng.iat_uniform_mat3fv = reinterpret_cast<GlUniformMat23Fn*>(iat_va);
                ++mat23_found;
            }
        }
    }

    if (!found_ut_hash || !found_ut_stacks) {
        dst::host::LogMsg("ENGINE_OPT: ApplyStage internal offsets not found (hash=%d, stacks=%d)",
                          found_ut_hash ? 1 : 0, found_ut_stacks ? 1 : 0);
        return false;
    }

    // Scan .rdata for all 8-byte vtable entries pointing to va_apply.
    std::vector<uintptr_t*> vtable_slots;
    for (uintptr_t p = eng.rdata_start; p + sizeof(uintptr_t) <= eng.rdata_end; p += sizeof(uintptr_t)) {
        if (*reinterpret_cast<const uintptr_t*>(p) == va_apply) {
            vtable_slots.push_back(reinterpret_cast<uintptr_t*>(p));
        }
    }
    if (vtable_slots.empty() || vtable_slots.size() > 8) {
        dst::host::LogMsg("ENGINE_OPT: unexpected ShaderApply vtable count=%zu", vtable_slots.size());
        return false;
    }

    eng.orig_shader_apply = reinterpret_cast<ShaderApplyFn>(va_apply);

    size_t patched = 0;
    for (uintptr_t* slot : vtable_slots) {
        DWORD old_prot = 0;
        if (VirtualProtect(slot, sizeof(uintptr_t), PAGE_READWRITE, &old_prot)) {
            *slot = reinterpret_cast<uintptr_t>(&Hook_ShaderApply);
            VirtualProtect(slot, sizeof(uintptr_t), old_prot, &old_prot);
            ++patched;
        }
    }

    eng.shader_hook_active = (patched == vtable_slots.size());
    dst::host::LogMsg(
        "ENGINE_OPT: ShaderApply vtable hook %s (va=%p, slots=%zu/%zu, gl_prog=+0x%X, ut_b=+0x%X, ut_st=+0x%X)",
        eng.shader_hook_active ? "ACTIVE" : "PARTIAL_FAIL",
        reinterpret_cast<void*>(va_apply), patched, vtable_slots.size(),
        eng.off_gl_prog, eng.off_ut_buckets, eng.off_ut_stacks);
    return eng.shader_hook_active;
}

bool InstallAnimDrawFastHook(EngineOffsets& eng) {
    // Signature of GLRenderDevice::DrawPrimitives (0x140379E10):
    // 48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 48 83 EC 20
    // 48 8B 01 41 8B F1 41 8B E8 48 8B DA 48 8B F9 FF 50 10
    // 4C 8B C3 BA 07 00 00 00 48 8B CF E8 [rel32:PushParam]
    // 48 8B CF E8 [rel32:BindActiveVB]
    // 8B 57 2C 48 8B 8F [off_prog_tbl:4] E8 [rel32:HandleTableGet]
    // 48 8B 97 [off_ut:4] 4C 8D 47 10 4C 8B 08 48 8B C8 41 FF 51 10
    // 83 7F 20 FF
    static constexpr int16_t kSigDrawPrimitives[] = {
        0x48, 0x89, 0x5C, 0x24, 0x08,
        0x48, 0x89, 0x6C, 0x24, 0x10,
        0x48, 0x89, 0x74, 0x24, 0x18,
        0x57,
        0x48, 0x83, 0xEC, 0x20,
        0x48, 0x8B, 0x01,
        0x41, 0x8B, 0xF1,
        0x41, 0x8B, 0xE8,
        0x48, 0x8B, 0xDA,
        0x48, 0x8B, 0xF9,
        0xFF, 0x50, 0x10,
        0x4C, 0x8B, 0xC3,
        0xBA, 0x07, 0x00, 0x00, 0x00,
        0x48, 0x8B, 0xCF,
        0xE8, -1, -1, -1, -1,
        0x48, 0x8B, 0xCF,
        0xE8, -1, -1, -1, -1,
        0x8B, 0x57, 0x2C,
        0x48, 0x8B, 0x8F, -1, -1, 0x00, 0x00,
        0xE8, -1, -1, -1, -1,
        0x48, 0x8B, 0x97, -1, -1, 0x00, 0x00,
        0x4C, 0x8D, 0x47, 0x10,
        0x4C, 0x8B, 0x08,
        0x48, 0x8B, 0xC8,
        0x41, 0xFF, 0x51, 0x10,
        0x83, 0x7F, 0x20, 0xFF
    };
    constexpr size_t kSigLen = sizeof(kSigDrawPrimitives) / sizeof(kSigDrawPrimitives[0]);

    const auto* text = reinterpret_cast<const uint8_t*>(eng.text_start);
    const size_t text_len = eng.text_end - eng.text_start;

    uintptr_t va_draw = 0;
    uintptr_t va_bind_vb = 0;
    for (size_t i = 0; i + kSigLen <= text_len; ++i) {
        if (text[i] != 0x48 || text[i + 20] != 0x48 || text[i + 41] != 0xBA) continue;
        if (!MatchPattern(text + i, kSigDrawPrimitives, kSigLen)) continue;

        int32_t bind_vb_rel = 0;
        std::memcpy(&bind_vb_rel, text + i + 58, 4);
        const uintptr_t cand_bind_vb = eng.text_start + i + 62 + static_cast<intptr_t>(bind_vb_rel);
        if (cand_bind_vb < eng.text_start || cand_bind_vb + 0xB0 > eng.text_end) continue;

        uint32_t off_ut = 0;
        std::memcpy(&off_ut, text + i + 80, 4);

        va_draw = eng.text_start + i;
        va_bind_vb = cand_bind_vb;
        eng.off_dev_ut = off_ut;
        break;
    }

    if (!va_draw || !va_bind_vb) {
        dst::host::LogMsg("ENGINE_OPT: GLRenderDevice::DrawPrimitives signature not found");
        return false;
    }

    // Extract off_prog_vdecl_mask from BindActiveVB: 8B 8E [off:4] 39 4B 30
    const auto* bv = reinterpret_cast<const uint8_t*>(va_bind_vb);
    bool found_mask = false;
    for (size_t k = 0; k + 9 < 0xB0; ++k) {
        if (bv[k] == 0x8B && bv[k + 1] == 0x8E &&
            bv[k + 6] == 0x39 && bv[k + 7] == 0x4B && bv[k + 8] == 0x30) {
            std::memcpy(&eng.off_prog_vdecl_mask, bv + k + 2, 4);
            found_mask = true;
            break;
        }
    }
    if (!found_mask) {
        dst::host::LogMsg("ENGINE_OPT: BindActiveVB prog_vdecl_mask offset not found");
        return false;
    }

    // Find all E8 rel32 call sites targeting va_draw in .text (expected: 3 AnimRender sites).
    std::vector<uintptr_t> call_sites;
    for (size_t i = 0; i + 5 <= text_len; ++i) {
        if (text[i] != 0xE8) continue;
        int32_t rel = 0;
        std::memcpy(&rel, text + i + 1, 4);
        const uintptr_t site = eng.text_start + i;
        if (site + 5 + static_cast<intptr_t>(rel) == va_draw) {
            call_sites.push_back(site);
        }
    }
    if (call_sites.empty() || call_sites.size() > 8) {
        dst::host::LogMsg("ENGINE_OPT: unexpected DrawPrimitives call site count=%zu", call_sites.size());
        return false;
    }

    void* relay = eng.relay_page ? eng.relay_page : AllocNearExecutablePage(eng.text_start, eng.text_end);
    if (!relay) {
        dst::host::LogMsg("ENGINE_OPT: failed to allocate near relay page for DrawPrimitives");
        return false;
    }
    eng.relay_page = relay;

    // Emit 12-byte absolute jump stub at offset 0: mov rax, imm64; jmp rax
    DWORD tmp_prot = 0;
    VirtualProtect(relay, 4096, PAGE_EXECUTE_READWRITE, &tmp_prot);
    auto* stub = reinterpret_cast<uint8_t*>(relay);
    stub[0] = 0x48;
    stub[1] = 0xB8;
    const uintptr_t target_fn = reinterpret_cast<uintptr_t>(&FastAnimDrawPrimitives);
    std::memcpy(stub + 2, &target_fn, sizeof(target_fn));
    stub[10] = 0xFF;
    stub[11] = 0xE0;

    VirtualProtect(relay, 4096, PAGE_EXECUTE_READ, &tmp_prot);
    FlushInstructionCache(GetCurrentProcess(), relay, 16);

    eng.orig_draw_primitives = reinterpret_cast<DrawPrimitivesFn>(va_draw);

    const uintptr_t relay_va = reinterpret_cast<uintptr_t>(relay);
    size_t patched = 0;
    for (uintptr_t site : call_sites) {
        const intptr_t diff = static_cast<intptr_t>(relay_va) - static_cast<intptr_t>(site + 5);
        if (diff < INT32_MIN || diff > INT32_MAX) continue;
        const int32_t new_rel = static_cast<int32_t>(diff);
        auto* disp_ptr = reinterpret_cast<int32_t*>(site + 1);
        DWORD old_prot = 0;
        if (VirtualProtect(disp_ptr, sizeof(int32_t), PAGE_EXECUTE_READWRITE, &old_prot)) {
            *disp_ptr = new_rel;
            VirtualProtect(disp_ptr, sizeof(int32_t), old_prot, &old_prot);
            FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(site), 5);
            ++patched;
        }
    }

    eng.draw_hook_active = (patched == call_sites.size());
    dst::host::LogMsg(
        "ENGINE_OPT: AnimDrawPrimitives fast-path %s (va=%p, relay=%p, sites=%zu/%zu, ut=+0x%X, vmask=+0x%X)",
        eng.draw_hook_active ? "ACTIVE" : "PARTIAL_FAIL",
        reinterpret_cast<void*>(va_draw), relay, patched, call_sites.size(),
        eng.off_dev_ut, eng.off_prog_vdecl_mask);
    return eng.draw_hook_active;
}

bool InstallGroundDrawAltHook(EngineOffsets& eng) {
    // Signature of GLRenderDevice::DrawPrimAlt (0x140379D30):
    // 48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 48 83 EC 20
    // 48 8B 01 49 63 F1 41 8B E8 48 8B DA 48 8B F9 FF 50 10
    // 4C 8B C3 BA 07 00 00 00 48 8B CF E8 [rel32]
    // 48 8B CF E8 [rel32]
    // 8B 57 2C 48 8B 8F [off_prog_tbl:4] 48 8B D8 E8 [rel32]
    // 48 8B 97 [off_ut:4] 4C 8B 08 4C 8D 47 10 48 8B C8 41 FF 51 10
    // 83 7F 20 FF
    static constexpr int16_t kSigDrawPrimAlt[] = {
        0x48, 0x89, 0x5C, 0x24, 0x08,
        0x48, 0x89, 0x6C, 0x24, 0x10,
        0x48, 0x89, 0x74, 0x24, 0x18,
        0x57,
        0x48, 0x83, 0xEC, 0x20,
        0x48, 0x8B, 0x01,
        0x49, 0x63, 0xF1,
        0x41, 0x8B, 0xE8,
        0x48, 0x8B, 0xDA,
        0x48, 0x8B, 0xF9,
        0xFF, 0x50, 0x10,
        0x4C, 0x8B, 0xC3,
        0xBA, 0x07, 0x00, 0x00, 0x00,
        0x48, 0x8B, 0xCF,
        0xE8, -1, -1, -1, -1,
        0x48, 0x8B, 0xCF,
        0xE8, -1, -1, -1, -1,
        0x8B, 0x57, 0x2C,
        0x48, 0x8B, 0x8F, -1, -1, 0x00, 0x00,
        0x48, 0x8B, 0xD8,
        0xE8, -1, -1, -1, -1,
        0x48, 0x8B, 0x97, -1, -1, 0x00, 0x00,
        0x4C, 0x8B, 0x08,
        0x4C, 0x8D, 0x47, 0x10,
        0x48, 0x8B, 0xC8,
        0x41, 0xFF, 0x51, 0x10,
        0x83, 0x7F, 0x20, 0xFF
    };
    constexpr size_t kSigLen = sizeof(kSigDrawPrimAlt) / sizeof(kSigDrawPrimAlt[0]);

    const auto* text = reinterpret_cast<const uint8_t*>(eng.text_start);
    const size_t text_len = eng.text_end - eng.text_start;

    uintptr_t va_draw_alt = 0;
    for (size_t i = 0; i + kSigLen <= text_len; ++i) {
        if (text[i] != 0x48 || text[i + 20] != 0x48 || text[i + 23] != 0x49) continue;
        if (!MatchPattern(text + i, kSigDrawPrimAlt, kSigLen)) continue;
        va_draw_alt = eng.text_start + i;
        break;
    }
    if (!va_draw_alt) {
        dst::host::LogMsg("ENGINE_OPT: GLRenderDevice::DrawPrimAlt signature not found");
        return false;
    }

    std::vector<uintptr_t> call_sites;
    for (size_t i = 0; i + 5 <= text_len; ++i) {
        if (text[i] != 0xE8) continue;
        int32_t rel = 0;
        std::memcpy(&rel, text + i + 1, 4);
        const uintptr_t site = eng.text_start + i;
        if (site + 5 + static_cast<intptr_t>(rel) == va_draw_alt) {
            call_sites.push_back(site);
        }
    }
    if (call_sites.empty() || call_sites.size() > 64) {
        dst::host::LogMsg("ENGINE_OPT: unexpected DrawPrimAlt call site count=%zu", call_sites.size());
        return false;
    }

    void* relay = eng.relay_page ? eng.relay_page : AllocNearExecutablePage(eng.text_start, eng.text_end);
    if (!relay) {
        dst::host::LogMsg("ENGINE_OPT: failed to allocate near relay page for DrawPrimAlt");
        return false;
    }
    eng.relay_page = relay;

    // Emit 12-byte jump stub at relay + 32
    DWORD tmp_prot = 0;
    VirtualProtect(relay, 4096, PAGE_EXECUTE_READWRITE, &tmp_prot);
    auto* stub = reinterpret_cast<uint8_t*>(relay) + 32;
    stub[0] = 0x48;
    stub[1] = 0xB8;
    const uintptr_t target_fn = reinterpret_cast<uintptr_t>(&FastDrawPrimAlt);
    std::memcpy(stub + 2, &target_fn, sizeof(target_fn));
    stub[10] = 0xFF;
    stub[11] = 0xE0;
    VirtualProtect(relay, 4096, PAGE_EXECUTE_READ, &tmp_prot);
    FlushInstructionCache(GetCurrentProcess(), stub, 16);

    eng.orig_draw_prim_alt = reinterpret_cast<DrawPrimAltFn>(va_draw_alt);

    const uintptr_t relay_va = reinterpret_cast<uintptr_t>(stub);
    size_t patched = 0;
    for (uintptr_t site : call_sites) {
        const intptr_t diff = static_cast<intptr_t>(relay_va) - static_cast<intptr_t>(site + 5);
        if (diff < INT32_MIN || diff > INT32_MAX) continue;
        const int32_t new_rel = static_cast<int32_t>(diff);
        auto* disp_ptr = reinterpret_cast<int32_t*>(site + 1);
        DWORD old_prot = 0;
        if (VirtualProtect(disp_ptr, sizeof(int32_t), PAGE_EXECUTE_READWRITE, &old_prot)) {
            *disp_ptr = new_rel;
            VirtualProtect(disp_ptr, sizeof(int32_t), old_prot, &old_prot);
            FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(site), 5);
            ++patched;
        }
    }

    eng.ground_hook_active = (patched == call_sites.size());
    dst::host::LogMsg(
        "ENGINE_OPT: GroundDrawPrimAlt fast-path %s (va=%p, relay=%p, sites=%zu/%zu)",
        eng.ground_hook_active ? "ACTIVE" : "PARTIAL_FAIL",
        reinterpret_cast<void*>(va_draw_alt), stub, patched, call_sites.size());
    return eng.ground_hook_active;
}

__declspec(noinline) void* AllocSlabSlow(uint32_t cls) {
    if (g_slab.remote_free[cls].load(std::memory_order_relaxed) != nullptr) {
        void* list = g_slab.remote_free[cls].exchange(nullptr, std::memory_order_acquire);
        if (list != nullptr) {
            g_slab.local_free[cls] = *reinterpret_cast<void**>(list);
            return list;
        }
    }
    const size_t blk = kSlabBlockSizes[cls];
    const size_t pos = g_slab.bumped[cls];
    if (pos + blk > g_slab.committed[cls]) {
        if (g_slab.committed[cls] + kSlabCommitStep > kSlabRegionBytes) {
            return nullptr;
        }
        void* commit_addr = reinterpret_cast<void*>(
            g_slab.base + static_cast<uintptr_t>(cls) * kSlabRegionBytes + g_slab.committed[cls]);
        if (!VirtualAlloc(commit_addr, kSlabCommitStep, MEM_COMMIT, PAGE_READWRITE)) {
            return nullptr;
        }
        g_slab.committed[cls] += kSlabCommitStep;
    }
    g_slab.bumped[cls] = pos + blk;
    return reinterpret_cast<void*>(g_slab.base + static_cast<uintptr_t>(cls) * kSlabRegionBytes + pos);
}

__declspec(noinline) void FreeSlabRemote(uint32_t cls, void* p) {
    void* head = g_slab.remote_free[cls].load(std::memory_order_relaxed);
    do {
        *reinterpret_cast<void**>(p) = head;
    } while (!g_slab.remote_free[cls].compare_exchange_weak(
        head, p, std::memory_order_release, std::memory_order_relaxed));
}

void* FastAnimRenderNodeCtor(void* self, void* anim_state, void* matrix) {
    if (tl_eng.slab_owner_state == 0) {
        DWORD expected = 0;
        const DWORD tid = GetCurrentThreadId();
        if (g_slab.owner_tid.compare_exchange_strong(expected, tid, std::memory_order_acq_rel) ||
            expected == tid) {
            tl_eng.slab_owner_state = 1;
        } else {
            tl_eng.slab_owner_state = 2;
        }
    }
    ++tl_eng.anim_ctor_depth;
    void* ret = g_eng.orig_anim_node_ctor(self, anim_state, matrix);
    --tl_eng.anim_ctor_depth;
    return ret;
}

void* Hook_KleiMalloc(size_t size) {
    if (size <= 512u && tl_eng.anim_ctor_depth > 0 && tl_eng.slab_owner_state == 1) {
        const uint32_t cls = (size <= 64u) ? 0u : ((size <= 96u) ? 1u : ((size <= 192u) ? 2u : 3u));
        void* p = g_slab.local_free[cls];
        if (p != nullptr) {
            g_slab.local_free[cls] = *reinterpret_cast<void**>(p);
            return p;
        }
        p = AllocSlabSlow(cls);
        if (p != nullptr) {
            return p;
        }
    }
    return g_eng.orig_klei_malloc_internal(0, size, 8u, 0u, 0xBu, nullptr, 0u);
}

void Hook_KleiFree(void* p) {
    const uintptr_t off = reinterpret_cast<uintptr_t>(p) - g_slab.base;
    if (off < kSlabReserveBytes) {
        const uint32_t cls = static_cast<uint32_t>(off >> kSlabClassShift);
        if (tl_eng.slab_owner_state == 1) {
            *reinterpret_cast<void**>(p) = g_slab.local_free[cls];
            g_slab.local_free[cls] = p;
            return;
        }
        FreeSlabRemote(cls, p);
        return;
    }
    g_eng.orig_klei_free_internal(0, p);
}

void EmitAbsJumpStub(void* relay_base, size_t offset, uintptr_t target_fn) {
    DWORD tmp_prot = 0;
    VirtualProtect(relay_base, 4096, PAGE_EXECUTE_READWRITE, &tmp_prot);
    auto* stub = reinterpret_cast<uint8_t*>(relay_base) + offset;
    stub[0] = 0x48;
    stub[1] = 0xB8;
    std::memcpy(stub + 2, &target_fn, sizeof(target_fn));
    stub[10] = 0xFF;
    stub[11] = 0xE0;
    VirtualProtect(relay_base, 4096, PAGE_EXECUTE_READ, &tmp_prot);
    FlushInstructionCache(GetCurrentProcess(), stub, 16);
}

bool AtomicPatchNearJump5(uintptr_t site, uintptr_t dst) {
    if ((site & 7u) != 0u) return false;
    const intptr_t diff = static_cast<intptr_t>(dst) - static_cast<intptr_t>(site + 5);
    if (diff < INT32_MIN || diff > INT32_MAX) return false;
    const int32_t rel = static_cast<int32_t>(diff);

    uint8_t bytes8[8];
    std::memcpy(bytes8, reinterpret_cast<const void*>(site), 8);
    bytes8[0] = 0xE9;
    std::memcpy(bytes8 + 1, &rel, 4);
    int64_t new_qword = 0;
    std::memcpy(&new_qword, bytes8, 8);

    DWORD old_prot = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(site), 8, PAGE_EXECUTE_READWRITE, &old_prot)) {
        return false;
    }
    InterlockedExchange64(reinterpret_cast<volatile LONG64*>(site), new_qword);
    VirtualProtect(reinterpret_cast<void*>(site), 8, old_prot, &old_prot);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(site), 8);
    return true;
}

bool InstallAnimNodeSlabPoolHook(EngineOffsets& eng) {
    // 1. Locate Klei operator new (0x140185BD0) -> calls KleiMallocInternal (0x140185950)
    static constexpr int16_t kSigKleiMalloc[] = {
        0x48, 0x83, 0xEC, 0x48,
        0x33, 0xC0,
        0x48, 0x8B, 0xD1,
        0x45, 0x33, 0xC9,
        0x89, 0x44, 0x24, 0x30,
        0x48, 0x89, 0x44, 0x24, 0x28,
        0x44, 0x8D, 0x40, 0x08,
        0x33, 0xC9,
        0xC7, 0x44, 0x24, 0x20, 0x0B, 0x00, 0x00, 0x00,
        0xE8, -1, -1, -1, -1,
        0x48, 0x83, 0xC4, 0x48,
        0xC3
    };
    // 2. Locate Klei operator delete (0x140185880) -> tail-jumps to KleiFreeInternal (0x1401856F0)
    static constexpr int16_t kSigKleiFree[] = {
        0x48, 0x8B, 0xD1,
        0x33, 0xC9,
        0xE9, -1, -1, -1, -1,
        0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC,
        0x40, 0x53,
        0x48, 0x83, 0xEC, 0x20,
        0x48, 0x8D, 0x0D
    };
    // 3. Locate AnimState::AddRenderNode (0x1400FA581): bump-alloc(0x200) + AnimRenderNode::ctor call site (+0x1F)
    static constexpr int16_t kSigAddRenderNode[] = {
        0xB9, 0x00, 0x02, 0x00, 0x00,
        0x48, 0x89, 0x5C, 0x24, 0x38,
        0xE8, -1, -1, -1, -1,
        0x33, 0xDB,
        0x48, 0x85, 0xC0,
        0x74, 0x13,
        0x4C, 0x8B, 0xC5,
        0x48, 0x8B, 0xD6,
        0x48, 0x8B, 0xC8,
        0xE8, -1, -1, -1, -1
    };

    const auto* text = reinterpret_cast<const uint8_t*>(eng.text_start);
    const size_t text_len = eng.text_end - eng.text_start;

    auto find_unique = [&](const int16_t* pat, size_t len) -> uintptr_t {
        uintptr_t found = 0;
        for (size_t i = 0; i + len <= text_len; ++i) {
            if (text[i] != static_cast<uint8_t>(pat[0])) continue;
            if (!MatchPattern(text + i, pat, len)) continue;
            if (found != 0) return 0; // must be unique
            found = eng.text_start + i;
        }
        return found;
    };

    const uintptr_t va_malloc = find_unique(kSigKleiMalloc, sizeof(kSigKleiMalloc) / sizeof(kSigKleiMalloc[0]));
    const uintptr_t va_free = find_unique(kSigKleiFree, sizeof(kSigKleiFree) / sizeof(kSigKleiFree[0]));
    const uintptr_t va_add_node = find_unique(kSigAddRenderNode, sizeof(kSigAddRenderNode) / sizeof(kSigAddRenderNode[0]));
    if (!va_malloc || !va_free || !va_add_node) {
        dst::host::LogMsg("ENGINE_OPT: AnimNodeSlabPool signatures incomplete (malloc=%p, free=%p, addnode=%p)",
                          reinterpret_cast<void*>(va_malloc),
                          reinterpret_cast<void*>(va_free),
                          reinterpret_cast<void*>(va_add_node));
        return false;
    }

    int32_t rel_malloc_int = 0, rel_free_int = 0, rel_ctor = 0;
    std::memcpy(&rel_malloc_int, reinterpret_cast<const void*>(va_malloc + 36), 4);
    std::memcpy(&rel_free_int, reinterpret_cast<const void*>(va_free + 6), 4);
    const uintptr_t va_ctor_call = va_add_node + 31;
    std::memcpy(&rel_ctor, reinterpret_cast<const void*>(va_ctor_call + 1), 4);

    const uintptr_t va_malloc_internal = va_malloc + 40 + static_cast<intptr_t>(rel_malloc_int);
    const uintptr_t va_free_internal = va_free + 10 + static_cast<intptr_t>(rel_free_int);
    const uintptr_t va_ctor = va_ctor_call + 5 + static_cast<intptr_t>(rel_ctor);

    if (va_malloc_internal < eng.text_start || va_malloc_internal >= eng.text_end ||
        va_free_internal < eng.text_start || va_free_internal >= eng.text_end ||
        va_ctor < eng.text_start || va_ctor >= eng.text_end) {
        dst::host::LogMsg("ENGINE_OPT: AnimNodeSlabPool decoded targets out of .text range");
        return false;
    }

    void* relay = eng.relay_page ? eng.relay_page : AllocNearExecutablePage(eng.text_start, eng.text_end);
    if (!relay) {
        dst::host::LogMsg("ENGINE_OPT: failed to allocate near relay page for AnimNodeSlabPool");
        return false;
    }
    eng.relay_page = relay;

    void* slab_mem = VirtualAlloc(nullptr, kSlabReserveBytes, MEM_RESERVE, PAGE_NOACCESS);
    if (!slab_mem) {
        dst::host::LogMsg("ENGINE_OPT: failed to reserve 64MB virtual slab for AnimNodeSlabPool");
        return false;
    }
    g_slab.base = reinterpret_cast<uintptr_t>(slab_mem);

    eng.orig_klei_malloc_internal = reinterpret_cast<KleiMallocInternalFn>(va_malloc_internal);
    eng.orig_klei_free_internal = reinterpret_cast<KleiFreeInternalFn>(va_free_internal);
    eng.orig_anim_node_ctor = reinterpret_cast<AnimNodeCtorFn>(va_ctor);

    EmitAbsJumpStub(relay, 64, reinterpret_cast<uintptr_t>(&FastAnimRenderNodeCtor));
    EmitAbsJumpStub(relay, 96, reinterpret_cast<uintptr_t>(&Hook_KleiMalloc));
    EmitAbsJumpStub(relay, 128, reinterpret_cast<uintptr_t>(&Hook_KleiFree));

    const uintptr_t stub_ctor = reinterpret_cast<uintptr_t>(relay) + 64;
    const uintptr_t stub_malloc = reinterpret_cast<uintptr_t>(relay) + 96;
    const uintptr_t stub_free = reinterpret_cast<uintptr_t>(relay) + 128;

    // Order is critical: install Free FIRST, then Malloc, then AnimRenderNode::ctor call site LAST.
    if (!AtomicPatchNearJump5(va_free, stub_free)) {
        dst::host::LogMsg("ENGINE_OPT: failed to patch KleiFree");
        return false;
    }
    if (!AtomicPatchNearJump5(va_malloc, stub_malloc)) {
        dst::host::LogMsg("ENGINE_OPT: failed to patch KleiMalloc");
        return false;
    }

    const intptr_t diff_ctor = static_cast<intptr_t>(stub_ctor) - static_cast<intptr_t>(va_ctor_call + 5);
    if (diff_ctor < INT32_MIN || diff_ctor > INT32_MAX) {
        dst::host::LogMsg("ENGINE_OPT: AnimRenderNode::ctor relay out of rel32 range");
        return false;
    }
    const int32_t new_rel_ctor = static_cast<int32_t>(diff_ctor);
    auto* disp_ptr = reinterpret_cast<int32_t*>(va_ctor_call + 1);
    DWORD old_prot = 0;
    if (!VirtualProtect(disp_ptr, sizeof(int32_t), PAGE_EXECUTE_READWRITE, &old_prot)) {
        dst::host::LogMsg("ENGINE_OPT: failed to protect AnimRenderNode::ctor call site");
        return false;
    }
    *disp_ptr = new_rel_ctor;
    VirtualProtect(disp_ptr, sizeof(int32_t), old_prot, &old_prot);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(va_ctor_call), 5);

    eng.anim_pool_hook_active = true;
    dst::host::LogMsg(
        "ENGINE_OPT: AnimNodeSlabPool ACTIVE (ctor=%p, malloc=%p, free=%p, slab=%p[64MB])",
        reinterpret_cast<void*>(va_ctor),
        reinterpret_cast<void*>(va_malloc),
        reinterpret_cast<void*>(va_free),
        slab_mem);
    return true;
}

} // namespace

void Init() {
    if (g_eng.initialized) return;
    g_eng.initialized = true;

    bool opt_enabled = true;
    {
        const std::string env = dst::host::GetEnv("DST_ENGINE_OPT");
        bool parsed = true;
        if (!env.empty() && dst::config::ParseToggleString(env, parsed)) {
            opt_enabled = parsed;
        }
    }
    if (!opt_enabled) {
        dst::host::LogMsg("ENGINE_OPT: disabled via DST_ENGINE_OPT=0");
        return;
    }

    if (!LocateExecutableSections(g_eng)) {
        dst::host::LogMsg("ENGINE_OPT: failed to locate PE sections");
        return;
    }

    // Component A: Pure .rdata vtable hook on GLShaderProgram::Apply (eliminates per-draw hash-table div/walk).
    if (!InstallShaderApplyVtableHook(g_eng)) {
        return;
    }

    // Component B: Direct AnimRender DrawPrimitives fast-path (skips PushParam/MatrixW transpose/PopParam/CriticalSections).
    bool draw_fast_enabled = true;
    {
        const std::string env = dst::host::GetEnv("DST_ENGINE_DRAW_FAST");
        bool parsed = true;
        if (!env.empty() && dst::config::ParseToggleString(env, parsed)) {
            draw_fast_enabled = parsed;
        }
    }
    if (draw_fast_enabled) {
        InstallAnimDrawFastHook(g_eng);
        InstallGroundDrawAltHook(g_eng);
    } else {
        dst::host::LogMsg("ENGINE_OPT: AnimDrawPrimitives/GroundDrawPrimAlt fast-paths disabled via DST_ENGINE_DRAW_FAST=0");
    }

    // Component D: Render-thread lock-free slab pool for AnimRenderNode per-frame map/vector allocations.
    bool anim_pool_enabled = true;
    {
        const std::string env = dst::host::GetEnv("DST_ENGINE_ANIM_POOL");
        bool parsed = true;
        if (!env.empty() && dst::config::ParseToggleString(env, parsed)) {
            anim_pool_enabled = parsed;
        }
    }
    if (anim_pool_enabled) {
        InstallAnimNodeSlabPoolHook(g_eng);
    } else {
        dst::host::LogMsg("ENGINE_OPT: AnimNodeSlabPool disabled via DST_ENGINE_ANIM_POOL=0");
    }
}

void OnContextReset() {
    tl_eng.ClearAll();
}

void OnDeleteBuffers(GLsizei n, const GLuint* buffers) {
    if ((!g_eng.draw_hook_active && !g_eng.ground_hook_active) || !buffers || n <= 0) return;
    for (GLsizei i = 0; i < n; ++i) {
        tl_eng.InvalidateVbo(buffers[i]);
    }
}

void OnDeleteProgram(GLuint program) {
    if (!g_eng.shader_hook_active || program == 0) return;
    tl_eng.InvalidateProgram(program);
}

void OnLinkProgram(GLuint program) {
    if (!g_eng.shader_hook_active || program == 0) return;
    tl_eng.InvalidateProgram(program);
}

#else

void Init() {}
void OnContextReset() {}
void OnDeleteBuffers(GLsizei, const GLuint*) {}
void OnDeleteProgram(GLuint) {}
void OnLinkProgram(GLuint) {}

#endif // DST_ENGINE_OPT_WIN64

} // namespace dst::engine_opt
