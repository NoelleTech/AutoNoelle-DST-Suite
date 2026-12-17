#include "batch_patch.h"
#include "v4_atlases.h"
#include "../engine_opt/engine_opt_patch.h"
#include "../../platform/config_parse.h"
#include "../../platform/gl_api.h"
#include "../../platform/host.h"

#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
    #include <emmintrin.h>
    #define DST_BATCH_SSE2 1
#else
    #define DST_BATCH_SSE2 0
#endif

namespace dst::batch {

namespace {

using namespace dst::gl;
using dst::host::LogMsg;

// -----------------------------------------------------------------------------
// Mode & Configuration
// -----------------------------------------------------------------------------

enum class BatchMode : int {
    Off = 0,
    Telemetry = 1,
    Pigman = 2,
    All = 3,
    Dxt5Atlas = 4,
    RtAtlas = 5,
};

static std::atomic<int> g_batch_mode{static_cast<int>(BatchMode::All)};

static const char* ModeName(BatchMode m) {
    switch (m) {
        case BatchMode::Off: return "off";
        case BatchMode::Telemetry: return "telemetry";
        case BatchMode::Pigman: return "pigman";
        case BatchMode::All: return "all";
        case BatchMode::Dxt5Atlas: return "dxt5_atlas";
        case BatchMode::RtAtlas: return "rt_atlas";
    }
    return "all";
}

static BatchMode ParseModeString(const char* s) {
    if (!s) return BatchMode::All;
    std::string tok;
    if (!dst::config::ParseBatchModeToken(s, tok)) {
        return BatchMode::All;
    }
    if (tok == "off") return BatchMode::Off;
    if (tok == "telemetry") return BatchMode::Telemetry;
    if (tok == "pigman") return BatchMode::Pigman;
    if (tok == "dxt5_atlas") return BatchMode::Dxt5Atlas;
    if (tok == "rt_atlas") return BatchMode::RtAtlas;
    return BatchMode::All;
}

static constexpr int kMaxTrackedTexUnits = 32;
static constexpr int kMaxDedicatedTexSlots = 26; // GL_TEXTURE6..GL_TEXTURE31 (dedicated, zero restore)
static constexpr int kMaxBatchTexSlots = 26;     // Runtime scales up to 25/26 dedicated (or 10 dedicated + 4 borrowed on 16-unit GL)
static constexpr uint8_t kArrayAtlasSlotSentinel = 255;
static constexpr int kMaxBatchMatSlots = 16;     // PARAMS + COLOUR_XFORM slots per batch
static constexpr uint64_t kProfileSampleMask = 15ULL; // Sample 1 in 16 frames when profile=on (~94% less QPC overhead)
static std::atomic<bool> g_profile_cpu{false};
static bool g_profile_env_override = false;

static void RefreshProfileFromFile() {
    if (g_profile_env_override) return;
    std::FILE* f = std::fopen(dst::host::GetDataFilePath("dst_batch_profile.txt").c_str(), "rb");
    if (!f) return;
    char buf[64] = {};
    const size_t n = std::fread(buf, 1, sizeof(buf) - 1, f);
    std::fclose(f);
    if (n == 0) return;
    bool parsed = false;
    if (dst::config::ParseToggleString(std::string(buf, n), parsed)) {
        g_profile_cpu.store(parsed, std::memory_order_relaxed);
    }
}

static inline float FastSamplerIdx(float raw_u) {
    if (raw_u >= 0.0f && raw_u < 6.0f) {
        if (raw_u < 2.0f) return 0.0f;
        if (raw_u < 4.0f) return 1.0f;
        return 2.0f;
    }
    return std::floor(raw_u * 0.5f);
}

static void RefreshModeFromEnvOrFile() {
    static std::atomic<bool> env_checked{false};
    if (!env_checked.exchange(true)) {
        std::string env_mode = dst::host::GetEnv("DST_BATCH_MODE");
        if (!env_mode.empty()) {
            g_batch_mode.store(static_cast<int>(ParseModeString(env_mode.c_str())), std::memory_order_relaxed);
        }
    }
    std::string file_mode;
    if (dst::host::ReadBatchModeSetting(file_mode)) {
        g_batch_mode.store(static_cast<int>(ParseModeString(file_mode.c_str())), std::memory_order_relaxed);
    }
}

// -----------------------------------------------------------------------------
// Pigman Atlas Hashing & Recognition
// -----------------------------------------------------------------------------

struct AtlasMipSig {
    int width;
    int height;
    int size;
    uint64_t hash;
};

static constexpr AtlasMipSig kPigmanAtlasSigs[] = {
    { 2048, 2048, 4194304, 0xa13ce31f17692e2cULL },
    { 1024, 1024, 1048576, 0x4ebecfdf8e3fc27eULL },
    {  512,  512,  262144, 0x2df601b656eff65fULL },
    {  256,  256,   65536, 0x2d05d10c68be42eeULL },
    {  128,  128,   16384, 0x59b8fae857e70bf8ULL },
    {   64,   64,    4096, 0x4ab97d5d3be92bf6ULL },
    {   32,   32,    1024, 0x60d4eddf51009edeULL },
    {   16,   16,     256, 0x1c5f9d7fbfa5ba0eULL },
    { 1024,  512,  524288, 0x90596c688938757fULL },
    {  512,  256,  131072, 0xed8b2d03bb680473ULL },
    {  256,  128,   32768, 0x1368e77b9b9413e8ULL },
    {  128,   64,    8192, 0xcf59a05fae917541ULL },
    {   64,   32,    2048, 0xf8424bd693929ca9ULL },
    {   32,   16,     512, 0x6915ae887596b44fULL },
};

static uint64_t SampleHash(const uint8_t* buf, size_t n) {
    uint64_t h = 0xcbf29ce484222325ULL;
    if (n <= 4096) {
        for (size_t i = 0; i < n; ++i) {
            h ^= buf[i];
            h *= 0x100000001b3ULL;
        }
        return h;
    }
    for (size_t i = 0; i < 64; ++i) {
        size_t pos = (i * (n - 16)) / 63;
        for (size_t j = 0; j < 16; ++j) {
            h ^= buf[pos + j];
            h *= 0x100000001b3ULL;
        }
    }
    return h;
}

static constexpr size_t kFastTexSlots = 65536;
static std::array<std::atomic<uint8_t>, kFastTexSlots> g_is_pigman_tex{};
static std::mutex g_extra_tex_mutex;
static std::unordered_set<GLuint> g_extra_pigman_tex;

static void MarkPigmanTex(GLuint tex, bool is_pig) {
    if (tex == 0) return;
    if (tex < kFastTexSlots) {
        g_is_pigman_tex[tex].store(is_pig ? 1 : 0, std::memory_order_relaxed);
    } else {
        std::lock_guard<std::mutex> lk(g_extra_tex_mutex);
        if (is_pig) g_extra_pigman_tex.insert(tex);
        else g_extra_pigman_tex.erase(tex);
    }
}

static inline bool IsPigmanTex(GLuint tex) {
    if (tex == 0) return false;
    if (tex < kFastTexSlots) {
        return g_is_pigman_tex[tex].load(std::memory_order_relaxed) != 0;
    }
    std::lock_guard<std::mutex> lk(g_extra_tex_mutex);
    return g_extra_pigman_tex.count(tex) != 0;
}

static void CheckAndTagPigmanMip(GLuint bound_tex, GLint width, GLint height, GLsizei imageSize, const void* data) {
    if (bound_tex == 0 || !data || imageSize <= 0) return;
    for (const auto& sig : kPigmanAtlasSigs) {
        if (sig.width == width && sig.height == height && sig.size == imageSize) {
            uint64_t h = SampleHash(static_cast<const uint8_t*>(data), static_cast<size_t>(imageSize));
            if (h == sig.hash) {
                if (!IsPigmanTex(bound_tex)) {
                    MarkPigmanTex(bound_tex, true);
                    LogMsg("[DSTBatch] Detected pig_build texture id=%u (%dx%d, size=%d, hash=0x%llx)",
                           bound_tex, width, height, imageSize, (unsigned long long)h);
                }
                return;
            }
        }
    }
}

// -----------------------------------------------------------------------------
// Shader Tracking & Companion Batch Program Compilation
// -----------------------------------------------------------------------------

enum class ShaderKind : int {
    Unknown = 0,
    Anim = 1,
    AnimSkinned = 2,
    AnimBloom = 3,
    AnimBloomSkinned = 4,
    Ground = 5,
};

static inline bool IsAnimKind(ShaderKind k) {
    return k == ShaderKind::Anim || k == ShaderKind::AnimSkinned ||
           k == ShaderKind::AnimBloom || k == ShaderKind::AnimBloomSkinned;
}

static const char* ShaderKindName(ShaderKind k) {
    switch (k) {
        case ShaderKind::Unknown: return "unknown";
        case ShaderKind::Anim: return "anim";
        case ShaderKind::AnimSkinned: return "anim_skinned";
        case ShaderKind::AnimBloom: return "anim_bloom";
        case ShaderKind::AnimBloomSkinned: return "anim_bloom_skinned";
        case ShaderKind::Ground: return "ground";
    }
    return "unknown";
}

struct ShaderInfo {
    GLenum type = 0;
    std::string source;
};

enum DirtyBits : uint32_t {
    DIRTY_MATRIX_P       = 1u << 0,
    DIRTY_MATRIX_V       = 1u << 1,
    DIRTY_MATRIX_W       = 1u << 2,
    DIRTY_PV             = 1u << 3,
    DIRTY_FASTANIM_XFORM = 1u << 4,
    DIRTY_FASTANIM_BONES = 1u << 5,
    DIRTY_SAMPLER        = 1u << 6,
    DIRTY_COLOUR_XFORM   = 1u << 7,
    DIRTY_PARAMS         = 1u << 8,
    DIRTY_FLOAT_PARAMS   = 1u << 9,
    DIRTY_LIGHTMAP       = 1u << 10,
    DIRTY_OCEAN_EXT      = 1u << 11,
    DIRTY_OCEAN_BLEND    = 1u << 12,
    DIRTY_TIMEPARAMS     = 1u << 13,
    DIRTY_CAMERARIGHT    = 1u << 14,
};

struct BatchKey {
    GLuint orig_prog = 0;
    int sampler_units[6] = {0, 1, 2, 3, 4, 5};
    GLuint textures[6] = {0, 0, 0, 0, 0, 0};
    float batch_pv[16] = {0};
    float colour_xform[16] = {0};
    float params[3] = {0};
    float float_params[3] = {0};
    float lightmap_extents[4] = {0};
    float ocean_extents[4] = {0};
    float ocean_blend[4] = {0};
    float timeparams[4] = {0};
    float cameraright[3] = {0};

    bool operator==(const BatchKey& o) const {
        return orig_prog == o.orig_prog &&
               memcmp(sampler_units, o.sampler_units, sizeof(sampler_units)) == 0 &&
               memcmp(textures, o.textures, sizeof(textures)) == 0 &&
               memcmp(batch_pv, o.batch_pv, sizeof(batch_pv)) == 0 &&
               memcmp(colour_xform, o.colour_xform, sizeof(colour_xform)) == 0 &&
               memcmp(params, o.params, sizeof(params)) == 0 &&
               memcmp(float_params, o.float_params, sizeof(float_params)) == 0 &&
               memcmp(lightmap_extents, o.lightmap_extents, sizeof(lightmap_extents)) == 0 &&
               memcmp(ocean_extents, o.ocean_extents, sizeof(ocean_extents)) == 0 &&
               memcmp(ocean_blend, o.ocean_blend, sizeof(ocean_blend)) == 0 &&
               memcmp(timeparams, o.timeparams, sizeof(timeparams)) == 0 &&
               memcmp(cameraright, o.cameraright, sizeof(cameraright)) == 0;
    }
};

struct ProgramState {
    static constexpr int kFastLocSlots = 256;

    enum class UTag : uint8_t {
        None = 0,
        MatrixP, MatrixV, MatrixW, PV, FastAnimXform,
        FastAnimBone0, // +0..63
        Sampler0 = FastAnimBone0 + 64, // +0..5
        ColourXform = Sampler0 + 6,
        Params, FloatParams, LightmapExtents, OceanExtents, OceanBlend, TimeParams, CameraRight
    };

    ShaderKind kind = ShaderKind::Unknown;
    GLuint orig_prog = 0;
    GLuint batch_prog = 0;

    GLuint vs_shader = 0;
    GLuint fs_shader = 0;

    GLint orig_pos2d_uv_loc = -1;
    GLint ground_pos_loc = -1;
    GLint ground_uv_loc = -1;
    GLint ground_mw_loc = -1;
    GLint ground_mpvw_loc = -1;
    bool ground_mw_valid = false;
    bool ground_mpvw_valid = false;
    float ground_last_mw[16] = {0};
    float ground_last_mpvw[16] = {0};
    int multi_tex_slots = 0;
    int multi_mat_slots = 0;
    bool is_triple_atlas = false;
    bool uses_es3_array_sampler = false;
    bool batch_tex_uniforms_bound = false;

    // Original uniform locations
    GLint u_matrix_p = -1;
    GLint u_matrix_v = -1;
    GLint u_matrix_w = -1;
    GLint u_pv = -1;
    GLint u_fastanim_xform = -1;
    GLint u_fastanim_bones[64];
    GLint u_sampler[6];
    GLint u_colour_xform = -1;
    GLint u_params = -1;
    GLint u_float_params = -1;
    GLint u_lightmap_extents = -1;
    GLint u_ocean_extents = -1;
    GLint u_ocean_blend = -1;
    GLint u_timeparams = -1;
    GLint u_cameraright = -1;

    // Companion batch program uniform locations
    GLint b_batch_pv = -1;
    GLint b_sampler[6];
    GLint b_batch_tex[kMaxBatchTexSlots];
    GLint b_atlas_arr = -1;
    GLint b_batch_params = -1;
    GLint b_batch_colour_xform = -1;
    GLint b_colour_xform = -1;
    GLint b_params = -1;
    GLint b_float_params = -1;
    GLint b_lightmap_extents = -1;
    GLint b_ocean_extents = -1;
    GLint b_ocean_blend = -1;
    GLint b_timeparams = -1;
    GLint b_cameraright = -1;

    // Cached uniform values + deferred dirty tracking
    uint32_t dirty_mask = 0;
    uint8_t dirty_sampler_mask = 0;
    uint64_t dirty_bones_mask = 0;
    uint32_t init_mask = 0;
    uint8_t init_sampler_mask = 0;
    uint64_t init_bones_mask = 0;

    float matrix_p[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    float matrix_v[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    float matrix_w[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    float pv[16]       = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    float fastanim_xform[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    float fastanim_bones[64 * 4] = {0};
    int sampler_unit[6] = {0, 1, 2, 3, 4, 5};
    float colour_xform[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    float params[3] = {0, 0, 0};
    float float_params[3] = {0, 0, 0};
    float lightmap_extents[4] = {0, 0, 1, 1};
    float ocean_extents[4] = {0, 0, 1, 1};
    float ocean_blend[4] = {0, 0, 0, 0};
    float timeparams[4] = {0, 0, 0, 0};
    float cameraright[3] = {1, 0, 0};

    // Cached PV = P * V so Mat4Mul only runs when P or V changes
    bool pv_cache_valid = false;
    float cached_mul_pv[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};

    // Version counter bumped only when BatchKey-relevant state changes
    uint64_t batch_key_version = 1;
    // Version counter bumped whenever PARAMS or COLOUR_XFORM changes
    uint64_t mat_version = 1;
    // Per-program uniform delta cache for FlushBatch
    bool batch_uniforms_synced = false;
    BatchKey last_batch_key;
    int last_batch_mat_params_cnt = 0;
    int last_batch_mat_cxform_cnt = 0;
    float last_batch_mat_params[kMaxBatchMatSlots * 3] = {0};
    float last_batch_mat_colour_xform[kMaxBatchMatSlots * 16] = {0};

    // Companion GPU-transform program (ES3 instanced MatrixW + glMultiDrawArraysIndirectEXT)
    struct GpuProg {
        GLuint prog = 0;
        GLint b_batch_pv = -1;
        GLint b_sampler[6] = {-1, -1, -1, -1, -1, -1};
        GLint b_batch_tex[kMaxBatchTexSlots];
        GLint b_atlas_arr = -1;
        GLint b_colour_xform = -1;
        GLint b_params = -1;
        GLint b_batch_params = -1;
        GLint b_batch_colour_xform = -1;
        GLint b_float_params = -1;
        GLint b_lightmap_extents = -1;
        GLint b_ocean_extents = -1;
        GLint b_ocean_blend = -1;
        GLint b_timeparams = -1;
        GLint b_cameraright = -1;
        bool tex_uniforms_bound = false;
        bool uniforms_synced = false;
        BatchKey last_batch_key;
        int last_mat_params_cnt = 0;
        int last_mat_cxform_cnt = 0;
        float last_mat_params[kMaxBatchMatSlots * 3] = {0};
        float last_mat_colour_xform[kMaxBatchMatSlots * 16] = {0};
        GpuProg() {
            for (int i = 0; i < kMaxBatchTexSlots; ++i) b_batch_tex[i] = -1;
        }
    } gpu_prog;

    UTag loc_table[kFastLocSlots];
    std::unordered_map<GLint, UTag> loc_map;

    ProgramState() {
        for (int i = 0; i < 64; ++i) u_fastanim_bones[i] = -1;
        for (int i = 0; i < 6; ++i) { u_sampler[i] = -1; b_sampler[i] = -1; }
        for (int i = 0; i < kMaxBatchTexSlots; ++i) b_batch_tex[i] = -1;
        for (int i = 0; i < kFastLocSlots; ++i) loc_table[i] = UTag::None;
    }

    inline UTag LookupLoc(GLint loc) const {
        if (loc >= 0 && loc < kFastLocSlots) return loc_table[loc];
        auto it = loc_map.find(loc);
        return (it != loc_map.end()) ? it->second : UTag::None;
    }
};

static constexpr size_t kFastProgSlots = 4096;
static std::array<std::atomic<ProgramState*>, kFastProgSlots> g_prog_table{};
static std::mutex g_prog_mutex;
static std::unordered_map<GLuint, ShaderInfo> g_shaders;
static std::unordered_map<GLuint, ProgramState*> g_programs;

static bool HasDefine(const std::string& src, const char* macro) {
    const std::string needle = std::string("#define ") + macro;
    size_t pos = 0;
    const size_t mlen = needle.size();
    while ((pos = src.find(needle, pos)) != std::string::npos) {
        bool at_line_start = (pos == 0 || src[pos - 1] == '\n' || src[pos - 1] == '\r');
        size_t after = pos + mlen;
        bool whole_tok = (after >= src.size() ||
                          src[after] == ' ' || src[after] == '\t' ||
                          src[after] == '\r' || src[after] == '\n');
        if (at_line_start && whole_tok) return true;
        pos = after;
    }
    return false;
}

static ShaderKind ClassifyProgram(const std::string& vs, const std::string& fs) {
    if (vs.find("POS2D_UV") == std::string::npos) {
        // Detect static turf/ground shaders (ground.ksh, ground_underground.ksh, ground_overlay.ksh):
        // VS: attribute vec3 POSITION + attribute vec2 TEXCOORD0 + uniform mat4 MatrixPVW + MatrixW
        // FS: NOISE_REPEAT_SIZE + LIGHTMAP_WORLD_EXTENTS
        if (vs.find("POSITION") != std::string::npos &&
            vs.find("TEXCOORD0") != std::string::npos &&
            vs.find("MatrixPVW") != std::string::npos &&
            vs.find("MatrixW") != std::string::npos &&
            fs.find("NOISE_REPEAT_SIZE") != std::string::npos &&
            fs.find("LIGHTMAP_WORLD_EXTENTS") != std::string::npos) {
            return ShaderKind::Ground;
        }
        return ShaderKind::Unknown;
    }
    if (HasDefine(vs, "FADE_OUT") || HasDefine(vs, "HAUNT") ||
        HasDefine(vs, "HOLO") || HasDefine(vs, "UI_HOLO") || HasDefine(vs, "UI_CC") ||
        HasDefine(fs, "FADE_OUT") || HasDefine(fs, "HAUNT") ||
        HasDefine(fs, "HOLO") || HasDefine(fs, "UI_HOLO") || HasDefine(fs, "UI_CC") ||
        HasDefine(fs, "BLOOM") || HasDefine(fs, "BLOOM_STRENGTH") ||
        fs.find("SCREENMAPPING_X") != std::string::npos) {
        return ShaderKind::Unknown;
    }
    bool is_skinned = HasDefine(vs, "SKINNED") &&
                      (vs.find("fastanim_bones") != std::string::npos);
    bool is_non_skinned = (!is_skinned) && (vs.find("MatrixW") != std::string::npos);
    if (!is_skinned && !is_non_skinned) return ShaderKind::Unknown;

    bool is_lighting_anim = (fs.find("CalculateLightingContribution") != std::string::npos) &&
                            (fs.find("COLOUR_XFORM") != std::string::npos);
    bool is_bloom = (!is_lighting_anim) && (fs.find("vec4( 0, 0, 0, colour.a )") != std::string::npos ||
                                            fs.find("vec4(0, 0, 0, colour.a)") != std::string::npos);

    if (is_lighting_anim) {
        return is_skinned ? ShaderKind::AnimSkinned : ShaderKind::Anim;
    }
    if (is_bloom) {
        return is_skinned ? ShaderKind::AnimBloomSkinned : ShaderKind::AnimBloom;
    }
    return ShaderKind::Unknown;
}

static std::string ExtractVersionHeader(const std::string& src) {
    size_t pos = src.find("#version");
    if (pos == 0 || (pos != std::string::npos && src[pos - 1] == '\n')) {
        size_t nl = src.find('\n', pos);
        if (nl != std::string::npos) {
            return src.substr(pos, nl - pos + 1);
        }
    }
    return "";
}

static bool IsIdentChar(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_';
}

static void ReplaceWholeToken(std::string& s, size_t start_pos, const char* token, const char* replacement) {
    const size_t tlen = strlen(token);
    const size_t rlen = strlen(replacement);
    size_t pos = start_pos;
    while ((pos = s.find(token, pos)) != std::string::npos) {
        const bool left_ok = (pos == 0 || !IsIdentChar(s[pos - 1]));
        const size_t after = pos + tlen;
        const bool right_ok = (after >= s.size() || !IsIdentChar(s[after]));
        if (left_ok && right_ok) {
            s.replace(pos, tlen, replacement, rlen);
            pos += rlen;
        } else {
            pos = after;
        }
    }
}

static void ReplaceAllExact(std::string& s, const char* pat, const char* rep) {
    const size_t plen = strlen(pat);
    const size_t rlen = strlen(rep);
    size_t pos = 0;
    while ((pos = s.find(pat, pos)) != std::string::npos) {
        s.replace(pos, plen, rep, rlen);
        pos += rlen;
    }
}

static void CommentOutUniformSamplerArray(std::string& s, size_t limit_pos) {
    size_t pos = 0;
    while (pos < limit_pos) {
        size_t found = s.find("uniform sampler2D SAMPLER[", pos);
        if (found == std::string::npos || found >= limit_pos) break;
        s.insert(found, "// ");
        limit_pos += 3;
        pos = found + 3 + 26;
    }
}

struct BatchTexCaps {
    bool detected = false;
    bool is_es3 = false;
    bool has_array_sampler = false;
    int hw_tex_units = 16;
    int dedicated_slots = 10;
    int max_tex_slots = 14;
    int dedicated_array_unit = -1;
    int unit_order[kMaxBatchTexSlots] = {
        6, 7, 8, 9, 10, 11, 12, 13, 14, 15,
        0, 1, 2, 5
    };
    GLuint dummy_array_tex = 0;

    void ResetWithoutGL() {
        detected = false;
        is_es3 = false;
        has_array_sampler = false;
        hw_tex_units = 16;
        dedicated_slots = 10;
        max_tex_slots = 14;
        dedicated_array_unit = -1;
        dummy_array_tex = 0;
        static constexpr int kDefaultOrder[14] = {6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 0, 1, 2, 5};
        std::memset(unit_order, 0, sizeof(unit_order));
        std::memcpy(unit_order, kDefaultOrder, sizeof(kDefaultOrder));
    }
};

static BatchTexCaps g_tex_caps;

static void EnsureTexCapsDetected(int cur_active_unit) {
    if (g_tex_caps.detected) return;
    dst::gl::EnsureContextFunctionsLoaded();

    const char* ver = real_glGetString ? reinterpret_cast<const char*>(real_glGetString(GL_VERSION)) : nullptr;
    g_tex_caps.is_es3 = v4::IsGlEs3OrNewer(ver);

    GLint hw = 16;
    if (real_glGetIntegerv) {
        v4::DrainGlErrors();
        real_glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS, &hw);
        if (real_glGetError() != GL_NO_ERROR || hw < 8) {
            v4::DrainGlErrors();
            hw = 16;
        }
        GLint comb = hw;
        real_glGetIntegerv(GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS, &comb);
        if (real_glGetError() == GL_NO_ERROR && comb >= 8) {
            hw = std::min(hw, comb);
        } else {
            v4::DrainGlErrors();
        }
    }
    hw = std::max<GLint>(8, std::min<GLint>(kMaxTrackedTexUnits, hw));
    g_tex_caps.hw_tex_units = static_cast<int>(hw);
    g_tex_caps.has_array_sampler = false;
    g_tex_caps.dedicated_array_unit = -1;
    g_tex_caps.dummy_array_tex = 0;

    // On ES 3.0+ with >=20 image units, probe compressed DXT5 GL_TEXTURE_2D_ARRAY support
    // and keep a 4x4x1 dummy array texture bound on the top dedicated unit (e.g. GL_TEXTURE31).
    if (g_tex_caps.is_es3 && hw >= 20 &&
        real_glCompressedTexImage3D && real_glGenTextures && real_glBindTexture &&
        real_glTexParameteri && real_glActiveTexture && real_glGetError) {
        const int arr_unit = static_cast<int>(hw) - 1;
        const int safe_prev_unit = (cur_active_unit >= 0 && cur_active_unit < kMaxTrackedTexUnits) ? cur_active_unit : 0;
        v4::DrainGlErrors();
        real_glActiveTexture(GL_TEXTURE0 + arr_unit);
        GLuint dtex = 0;
        real_glGenTextures(1, &dtex);
        if (dtex != 0) {
            real_glBindTexture(GL_TEXTURE_2D_ARRAY, dtex);
            real_glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_BASE_LEVEL, 0);
            real_glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAX_LEVEL, 0);
            real_glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            real_glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            real_glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            real_glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            static const uint8_t kZeroDxt5Block[16] = {0};
            real_glCompressedTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_COMPRESSED_RGBA_S3TC_DXT5_EXT,
                                        4, 4, 1, 0, 16, kZeroDxt5Block);
            if (real_glGetError() == GL_NO_ERROR) {
                g_tex_caps.has_array_sampler = true;
                g_tex_caps.dedicated_array_unit = arr_unit;
                g_tex_caps.dummy_array_tex = dtex;
            } else {
                real_glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
                if (real_glDeleteTextures) real_glDeleteTextures(1, &dtex);
                v4::DrainGlErrors();
            }
        }
        real_glActiveTexture(GL_TEXTURE0 + safe_prev_unit);
    }

    const int avail_upper = g_tex_caps.has_array_sampler ? (static_cast<int>(hw) - 1) : static_cast<int>(hw);
    const int ded = std::max(0, std::min(kMaxDedicatedTexSlots, avail_upper - 6));
    const int fs_budget = std::max(
        8, std::min(kMaxBatchTexSlots, static_cast<int>(hw) - 2 - (g_tex_caps.has_array_sampler ? 1 : 0)));

    int cnt = 0;
    for (int i = 0; i < ded && cnt < fs_budget; ++i) {
        g_tex_caps.unit_order[cnt++] = 6 + i;
    }
    if (ded < 18) {
        static constexpr int kBorrowed[4] = {0, 1, 2, 5};
        for (int b : kBorrowed) {
            if (cnt >= fs_budget) break;
            g_tex_caps.unit_order[cnt++] = b;
        }
    }
    g_tex_caps.dedicated_slots = std::min(ded, cnt);
    g_tex_caps.max_tex_slots = cnt;
    g_tex_caps.detected = true;

    LogMsg("[DSTBatch] Detected texture caps: GL_MAX_TEXTURE_IMAGE_UNITS=%d, max_batch_tex=%d (dedicated=%d, es3=%d, array_unit=%d)",
           g_tex_caps.hw_tex_units, g_tex_caps.max_tex_slots, g_tex_caps.dedicated_slots,
           g_tex_caps.is_es3 ? 1 : 0, g_tex_caps.dedicated_array_unit);
}

static void AppendSampleTexBinaryTree(std::string& out, int lo, int hi, int indent) {
    auto add_indent = [&](int n) {
        out.append(static_cast<size_t>(n) * 4u, ' ');
    };
    const int count = hi - lo;
    if (count <= 1) {
        add_indent(indent);
        char buf[64];
        std::snprintf(buf, sizeof(buf), "return texture2D(BATCH_TEX%d, uv);\n", lo);
        out += buf;
        return;
    }
    if (count == 2) {
        add_indent(indent);
        char buf[128];
        std::snprintf(buf, sizeof(buf),
                      "return (s < %d.5) ? texture2D(BATCH_TEX%d, uv) : texture2D(BATCH_TEX%d, uv);\n",
                      lo, lo, lo + 1);
        out += buf;
        return;
    }
    const int mid = lo + (count / 2);
    add_indent(indent);
    char hdr[64];
    std::snprintf(hdr, sizeof(hdr), "if (s < %d.5) {\n", mid - 1);
    out += hdr;
    AppendSampleTexBinaryTree(out, lo, mid, indent + 1);
    add_indent(indent);
    out += "} else {\n";
    AppendSampleTexBinaryTree(out, mid, hi, indent + 1);
    add_indent(indent);
    out += "}\n";
}

static std::string StripLeadingVersionHeader(const std::string& src) {
    size_t pos = src.find("#version");
    if (pos == 0 || (pos != std::string::npos && src[pos - 1] == '\n')) {
        size_t nl = src.find('\n', pos);
        if (nl != std::string::npos) {
            std::string out = src.substr(0, pos);
            out.append(src.substr(nl + 1));
            return out;
        }
    }
    return src;
}

static bool FindAnimSamplerBlock(const std::string& orig_fs, size_t& out_main_pos,
                                 size_t& out_if_pos, size_t& out_endif_pos) {
    size_t main_pos = orig_fs.find("void main(");
    if (main_pos == std::string::npos) main_pos = orig_fs.find("void main (");
    if (main_pos == std::string::npos) return false;

    size_t if_pos = orig_fs.find("#if defined( TRIPLE_ATLAS )", main_pos);
    if (if_pos == std::string::npos) if_pos = orig_fs.find("#if defined(TRIPLE_ATLAS)", main_pos);
    if (if_pos == std::string::npos) return false;

    size_t scan = orig_fs.find('\n', if_pos);
    if (scan == std::string::npos) return false;
    scan += 1;
    int depth = 1;
    size_t endif_pos = std::string::npos;
    while (scan < orig_fs.size()) {
        size_t nl = orig_fs.find('\n', scan);
        size_t line_end = (nl == std::string::npos) ? orig_fs.size() : nl;
        size_t p = scan;
        while (p < line_end && (orig_fs[p] == ' ' || orig_fs[p] == '\t')) ++p;
        if (p < line_end && orig_fs[p] == '#') {
            if (orig_fs.compare(p, 3, "#if") == 0) {
                ++depth;
            } else if (orig_fs.compare(p, 6, "#endif") == 0) {
                --depth;
                if (depth == 0) {
                    endif_pos = (nl == std::string::npos) ? orig_fs.size() : (nl + 1);
                    break;
                }
            }
        }
        if (nl == std::string::npos) break;
        scan = nl + 1;
    }
    if (endif_pos == std::string::npos) return false;

    std::string block = orig_fs.substr(if_pos, endif_pos - if_pos);
    if (block.find("PS_TEXCOORD.z") == std::string::npos || block.find("SAMPLER[0]") == std::string::npos) {
        return false;
    }
    out_main_pos = main_pos;
    out_if_pos = if_pos;
    out_endif_pos = endif_pos;
    return true;
}

static bool RewriteFragmentShaderForBatchES3(const std::string& raw_orig_fs, int num_tex_slots,
                                             int num_mat_slots, bool with_array_sampler,
                                             std::string& out_fs) {
    if (num_tex_slots < 4 || num_tex_slots > kMaxBatchTexSlots) return false;
    if (num_mat_slots != 0 && num_mat_slots != 8 && num_mat_slots != 16) return false;

    const std::string orig_fs = StripLeadingVersionHeader(raw_orig_fs);
    size_t main_pos = 0, if_pos = 0, endif_pos = 0;
    if (!FindAnimSamplerBlock(orig_fs, main_pos, if_pos, endif_pos)) return false;

    if (num_mat_slots > 0) {
        size_t cx_decl = orig_fs.find("uniform mat4 COLOUR_XFORM;");
        size_t pr_decl = orig_fs.find("uniform vec3 PARAMS;");
        if (cx_decl == std::string::npos || cx_decl >= main_pos ||
            pr_decl == std::string::npos || pr_decl >= main_pos) {
            return false;
        }
    }

    const bool has_sampler3 = (orig_fs.find("SAMPLER[3]") != std::string::npos);
    const bool has_sampler4 = (orig_fs.find("SAMPLER[4]") != std::string::npos);

    std::string decls;
    decls.reserve(3072);
    decls += "flat in ivec3 PS_SMI;\n";
    for (int i = 0; i < num_tex_slots; ++i) {
        char buf[48];
        std::snprintf(buf, sizeof(buf), "uniform sampler2D BATCH_TEX%d;\n", i);
        decls += buf;
    }
    if (with_array_sampler) {
        decls += "uniform sampler2DArray BATCH_ATLAS_ARR;\n";
    }
    decls += "vec4 DstBatchSampleTex(vec2 uv, int s, int layer) {\n";
    if (with_array_sampler) {
        decls += "    if (s == 255) {\n"
                 "        return texture(BATCH_ATLAS_ARR, vec3(uv, float(layer)));\n"
                 "    }\n";
    } else {
        decls += "    (void)layer;\n";
    }
    decls += "    switch (s) {\n";
    for (int i = 0; i < num_tex_slots; ++i) {
        char buf[80];
        std::snprintf(buf, sizeof(buf), "        case %d: return texture(BATCH_TEX%d, uv);\n", i, i);
        decls += buf;
    }
    decls += "        default: return texture(BATCH_TEX0, uv);\n"
             "    }\n"
             "}\n";
    // Note: GLSL does not support C `(void)layer;` cast; strip unused warning cleanly without cast:
    if (!with_array_sampler) {
        ReplaceAllExact(decls, "    (void)layer;\n", "");
    }

    std::string pre_main = orig_fs.substr(0, main_pos);
    std::string main_hdr_and_pre_if = orig_fs.substr(main_pos, if_pos - main_pos);
    std::string post_if = orig_fs.substr(endif_pos);

    size_t first_sampler = pre_main.find("uniform sampler2D SAMPLER[");
    CommentOutUniformSamplerArray(pre_main, pre_main.size());
    if (has_sampler3 || has_sampler4) {
        std::string top_samplers;
        if (has_sampler3) top_samplers += "uniform sampler2D BATCH_LIGHTMAP_TEX;\n";
        if (has_sampler4) top_samplers += "uniform sampler2D BATCH_OCEAN_TEX;\n";
        size_t ins_pos = (first_sampler != std::string::npos) ? first_sampler : 0;
        if (first_sampler != std::string::npos) {
            size_t endif_after = pre_main.find("#endif", first_sampler);
            if (endif_after != std::string::npos) {
                size_t nl = pre_main.find('\n', endif_after);
                ins_pos = (nl != std::string::npos) ? (nl + 1) : pre_main.size();
            }
        }
        pre_main.insert(ins_pos, top_samplers);
    }
    if (has_sampler3) {
        ReplaceAllExact(pre_main, "SAMPLER[3]", "BATCH_LIGHTMAP_TEX");
        ReplaceAllExact(main_hdr_and_pre_if, "SAMPLER[3]", "BATCH_LIGHTMAP_TEX");
        ReplaceAllExact(post_if, "SAMPLER[3]", "BATCH_LIGHTMAP_TEX");
    }
    if (has_sampler4) {
        ReplaceAllExact(pre_main, "SAMPLER[4]", "BATCH_OCEAN_TEX");
        ReplaceAllExact(main_hdr_and_pre_if, "SAMPLER[4]", "BATCH_OCEAN_TEX");
        ReplaceAllExact(post_if, "SAMPLER[4]", "BATCH_OCEAN_TEX");
    }

    const char* es3_hdr =
        "#version 300 es\n"
        "precision highp float;\n"
        "precision highp int;\n"
        "precision lowp sampler2D;\n"
        "precision lowp sampler2DArray;\n"
        "out vec4 _dst_FragColor;\n";

    out_fs.clear();
    out_fs.reserve(orig_fs.size() + decls.size() + 384);
    out_fs.append(es3_hdr);
    out_fs.append(pre_main);
    out_fs.append(decls);
    const size_t new_main_pos = out_fs.size();
    out_fs.append(main_hdr_and_pre_if);
    out_fs.append("    colour.rgba = DstBatchSampleTex( PS_TEXCOORD.xy, PS_SMI.x, PS_SMI.z );\n");
    out_fs.append(post_if);

    if (num_mat_slots > 0) {
        char cx_rep[64];
        char pr_rep[64];
        std::snprintf(cx_rep, sizeof(cx_rep), "uniform mat4 BATCH_COLOUR_XFORM[%d];", num_mat_slots);
        std::snprintf(pr_rep, sizeof(pr_rep), "uniform vec3 BATCH_PARAMS[%d];", num_mat_slots);

        size_t cx_pos = out_fs.find("uniform mat4 COLOUR_XFORM;");
        if (cx_pos == std::string::npos || cx_pos >= new_main_pos) return false;
        out_fs.replace(cx_pos, std::strlen("uniform mat4 COLOUR_XFORM;"), cx_rep);

        size_t cur_main_pos = out_fs.find("void main(");
        if (cur_main_pos == std::string::npos) cur_main_pos = out_fs.find("void main (");
        if (cur_main_pos == std::string::npos) return false;

        size_t pr_pos = out_fs.find("uniform vec3 PARAMS;");
        if (pr_pos == std::string::npos || pr_pos >= cur_main_pos) return false;
        out_fs.replace(pr_pos, std::strlen("uniform vec3 PARAMS;"), pr_rep);

        cur_main_pos = out_fs.find("void main(");
        if (cur_main_pos == std::string::npos) cur_main_pos = out_fs.find("void main (");
        if (cur_main_pos == std::string::npos) return false;

        std::string head = out_fs.substr(0, cur_main_pos);
        ReplaceWholeToken(head, 0, "PARAMS", "_dst_params");
        out_fs.replace(0, cur_main_pos, head);

        cur_main_pos = out_fs.find("void main(");
        if (cur_main_pos == std::string::npos) cur_main_pos = out_fs.find("void main (");
        size_t brace_pos = out_fs.find('{', cur_main_pos);
        if (brace_pos == std::string::npos) return false;

        const char* inject =
            "\n"
            "    int _dst_mi = PS_SMI.y;\n"
            "    if (_dst_mi >= 128) {\n"
            "        vec4 _dst_bc = DstBatchSampleTex( PS_TEXCOORD.xy, PS_SMI.x, PS_SMI.z );\n"
            "        _dst_FragColor = vec4(0.0, 0.0, 0.0, _dst_bc.a);\n"
            "        return;\n"
            "    }\n"
            "    vec3 _dst_params = BATCH_PARAMS[_dst_mi];\n";
        out_fs.insert(brace_pos + 1, inject);

        const size_t body_start = brace_pos + 1 + std::strlen(inject);
        ReplaceWholeToken(out_fs, body_start, "COLOUR_XFORM", "BATCH_COLOUR_XFORM[_dst_mi]");
        ReplaceWholeToken(out_fs, body_start, "PARAMS", "_dst_params");
    }

    const size_t after_hdr = std::strlen(es3_hdr);
    ReplaceAllExact(out_fs, "precision mediump float;", "precision highp float;");
    ReplaceWholeToken(out_fs, after_hdr, "varying", "in");
    ReplaceWholeToken(out_fs, after_hdr, "texture2D", "texture");
    ReplaceWholeToken(out_fs, after_hdr, "gl_FragColor", "_dst_FragColor");
    return true;
}

static bool RewriteFragmentShaderForBatch(const std::string& orig_fs, int num_tex_slots, int num_mat_slots, std::string& out_fs) {
    if (num_tex_slots < 4 || num_tex_slots > kMaxBatchTexSlots) return false;
    if (num_mat_slots != 0 && num_mat_slots != 8 && num_mat_slots != 16) return false;

    size_t main_pos = 0, if_pos = 0, endif_pos = 0;
    if (!FindAnimSamplerBlock(orig_fs, main_pos, if_pos, endif_pos)) return false;

    if (num_mat_slots > 0) {
        size_t cx_decl = orig_fs.find("uniform mat4 COLOUR_XFORM;");
        size_t pr_decl = orig_fs.find("uniform vec3 PARAMS;");
        if (cx_decl == std::string::npos || cx_decl >= main_pos ||
            pr_decl == std::string::npos || pr_decl >= main_pos) {
            return false;
        }
    }

    std::string decls;
    decls.reserve(3072);
    for (int i = 0; i < num_tex_slots; ++i) {
        char buf[48];
        snprintf(buf, sizeof(buf), "uniform sampler2D BATCH_TEX%d;\n", i);
        decls += buf;
    }

    const bool has_sampler3 = (orig_fs.find("SAMPLER[3]") != std::string::npos);
    const bool has_sampler4 = (orig_fs.find("SAMPLER[4]") != std::string::npos);

    decls += "vec4 DstBatchSampleTex(vec2 uv, float s) {\n";
    AppendSampleTexBinaryTree(decls, 0, num_tex_slots, 1);
    decls += "}\n";

    std::string pre_main = orig_fs.substr(0, main_pos);
    std::string main_hdr_and_pre_if = orig_fs.substr(main_pos, if_pos - main_pos);
    std::string post_if = orig_fs.substr(endif_pos);

    if (num_tex_slots > 10) {
        size_t first_sampler = pre_main.find("uniform sampler2D SAMPLER[");
        CommentOutUniformSamplerArray(pre_main, pre_main.size());
        if (has_sampler3 || has_sampler4) {
            std::string top_samplers;
            if (has_sampler3) top_samplers += "uniform sampler2D BATCH_LIGHTMAP_TEX;\n";
            if (has_sampler4) top_samplers += "uniform sampler2D BATCH_OCEAN_TEX;\n";
            size_t ins_pos = (first_sampler != std::string::npos) ? first_sampler : 0;
            if (first_sampler != std::string::npos) {
                size_t endif_after = pre_main.find("#endif", first_sampler);
                if (endif_after != std::string::npos) {
                    size_t nl = pre_main.find('\n', endif_after);
                    ins_pos = (nl != std::string::npos) ? (nl + 1) : pre_main.size();
                }
            }
            pre_main.insert(ins_pos, top_samplers);
        }
        if (has_sampler3) {
            ReplaceAllExact(pre_main, "SAMPLER[3]", "BATCH_LIGHTMAP_TEX");
            ReplaceAllExact(main_hdr_and_pre_if, "SAMPLER[3]", "BATCH_LIGHTMAP_TEX");
            ReplaceAllExact(post_if, "SAMPLER[3]", "BATCH_LIGHTMAP_TEX");
        }
        if (has_sampler4) {
            ReplaceAllExact(pre_main, "SAMPLER[4]", "BATCH_OCEAN_TEX");
            ReplaceAllExact(main_hdr_and_pre_if, "SAMPLER[4]", "BATCH_OCEAN_TEX");
            ReplaceAllExact(post_if, "SAMPLER[4]", "BATCH_OCEAN_TEX");
        }
    }

    out_fs.clear();
    out_fs.reserve(orig_fs.size() + decls.size() + 256);
    out_fs.append(pre_main);
    out_fs.append(decls);
    const size_t new_main_pos = out_fs.size();
    out_fs.append(main_hdr_and_pre_if);
    out_fs.append("    colour.rgba = DstBatchSampleTex( PS_TEXCOORD.xy, PS_TEXCOORD.z );\n");
    out_fs.append(post_if);

    if (num_mat_slots > 0) {
        char cx_rep[64];
        char pr_rep[96];
        snprintf(cx_rep, sizeof(cx_rep), "uniform mat4 BATCH_COLOUR_XFORM[%d];", num_mat_slots);
        snprintf(pr_rep, sizeof(pr_rep), "uniform vec3 BATCH_PARAMS[%d];\nvarying float PS_MAT_IDX;", num_mat_slots);

        size_t cx_pos = out_fs.find("uniform mat4 COLOUR_XFORM;");
        if (cx_pos == std::string::npos || cx_pos >= new_main_pos) return false;
        out_fs.replace(cx_pos, strlen("uniform mat4 COLOUR_XFORM;"), cx_rep);

        // Recompute main pos after replacement
        size_t cur_main_pos = out_fs.find("void main(");
        if (cur_main_pos == std::string::npos) cur_main_pos = out_fs.find("void main (");
        if (cur_main_pos == std::string::npos) return false;

        size_t pr_pos = out_fs.find("uniform vec3 PARAMS;");
        if (pr_pos == std::string::npos || pr_pos >= cur_main_pos) return false;
        out_fs.replace(pr_pos, strlen("uniform vec3 PARAMS;"), pr_rep);

        cur_main_pos = out_fs.find("void main(");
        if (cur_main_pos == std::string::npos) cur_main_pos = out_fs.find("void main (");
        if (cur_main_pos == std::string::npos) return false;

        // Rewrite #define ALPHA_TEST PARAMS.x / LIGHT_OVERRIDE PARAMS.y / BLOOM_TOGGLE PARAMS.z
        std::string head = out_fs.substr(0, cur_main_pos);
        ReplaceWholeToken(head, 0, "PARAMS", "_dst_params");
        out_fs.replace(0, cur_main_pos, head);

        cur_main_pos = out_fs.find("void main(");
        if (cur_main_pos == std::string::npos) cur_main_pos = out_fs.find("void main (");
        size_t brace_pos = out_fs.find('{', cur_main_pos);
        if (brace_pos == std::string::npos) return false;

        const char* inject =
            "\n"
            "    int _dst_mi = int(PS_MAT_IDX + 0.5);\n"
            "    vec3 _dst_params = BATCH_PARAMS[_dst_mi];\n";
        out_fs.insert(brace_pos + 1, inject);

        const size_t body_start = brace_pos + 1 + strlen(inject);
        ReplaceWholeToken(out_fs, body_start, "COLOUR_XFORM", "BATCH_COLOUR_XFORM[_dst_mi]");
        ReplaceWholeToken(out_fs, body_start, "PARAMS", "_dst_params");
    }

    return true;
}

static GLuint CompileBatchProgram(ShaderKind kind, const std::string& orig_vs, const std::string& orig_fs,
                                  int cur_active_tex_unit,
                                  int* out_multi_tex_slots, int* out_multi_mat_slots,
                                  bool* out_uses_array_sampler,
                                  GLuint* out_gpu_prog = nullptr) {
    if (out_gpu_prog) *out_gpu_prog = 0;
    EnsureTexCapsDetected(cur_active_tex_unit);
    bool needs_ps_pos = (kind == ShaderKind::Anim || kind == ShaderKind::AnimSkinned);
    const std::string vs_header = ExtractVersionHeader(orig_vs);

    auto try_compile_gpu_xform = [&](const std::string& fs_src) -> GLuint {
        std::string vs_src =
            "#version 300 es\n"
            "precision highp float;\n"
            "precision highp int;\n"
            "uniform mat4 BatchPV;\n"
            "layout(location = 0) in vec4 IN_POS_UV;\n"
            "layout(location = 1) in vec3 IN_MW_X;\n"
            "layout(location = 2) in vec3 IN_MW_Y;\n"
            "layout(location = 3) in vec3 IN_MW_Z;\n"
            "layout(location = 4) in vec4 IN_SM;\n"
            "out vec3 PS_TEXCOORD;\n"
            "flat out ivec3 PS_SMI;\n";
        if (needs_ps_pos) {
            vs_src += "out vec3 PS_POS;\n";
        }
        vs_src +=
            "void main()\n"
            "{\n"
            "    float px = IN_POS_UV.x;\n"
            "    float py = IN_POS_UV.y;\n"
            "    float raw_u = IN_POS_UV.z;\n"
            "    float v = IN_POS_UV.w;\n"
            "    vec3 wpos = vec3(\n"
            "        IN_MW_X.x * px + IN_MW_X.y * py + IN_MW_X.z,\n"
            "        IN_MW_Y.x * px + IN_MW_Y.y * py + IN_MW_Y.z,\n"
            "        IN_MW_Z.x * px + IN_MW_Z.y * py + IN_MW_Z.z\n"
            "    );\n"
            "    gl_Position = BatchPV * vec4(wpos, 1.0);\n"
            "    float sidx = floor((raw_u + 0.5) * 0.5);\n"
            "    float u = raw_u - 2.0 * sidx;\n"
            "    int si = int(sidx + 0.5);\n"
            "    float slot = (si <= 0) ? IN_SM.x : ((si == 1) ? IN_SM.y : IN_SM.z);\n"
            "    PS_TEXCOORD = vec3(u, v, 0.0);\n"
            "    PS_SMI = ivec3(int(slot + 0.5), int(IN_SM.w + 0.5), 0);\n";
        if (needs_ps_pos) {
            vs_src += "    PS_POS = wpos;\n";
        }
        vs_src += "}\n";

        GLuint vs = real_glCreateShader(GL_VERTEX_SHADER);
        GLuint fs = real_glCreateShader(GL_FRAGMENT_SHADER);
        const char* vs_c = vs_src.c_str();
        const char* fs_c = fs_src.c_str();
        GLint vs_len = static_cast<GLint>(vs_src.size());
        GLint fs_len = static_cast<GLint>(fs_src.size());
        real_glShaderSource(vs, 1, &vs_c, &vs_len);
        real_glShaderSource(fs, 1, &fs_c, &fs_len);
        real_glCompileShader(vs);
        real_glCompileShader(fs);

        GLint ok_vs = 0, ok_fs = 0;
        real_glGetShaderiv(vs, GL_COMPILE_STATUS, &ok_vs);
        real_glGetShaderiv(fs, GL_COMPILE_STATUS, &ok_fs);
        if (!ok_vs || !ok_fs) {
            char log_buf[1024] = {0};
            if (!ok_vs) {
                real_glGetShaderInfoLog(vs, sizeof(log_buf), nullptr, log_buf);
                LogMsg("[DSTBatch] GPU-xform VS compile failed (%s): %s", ShaderKindName(kind), log_buf);
            }
            if (!ok_fs) {
                real_glGetShaderInfoLog(fs, sizeof(log_buf), nullptr, log_buf);
                LogMsg("[DSTBatch] GPU-xform FS compile failed (%s): %s", ShaderKindName(kind), log_buf);
            }
            real_glDeleteShader(vs);
            real_glDeleteShader(fs);
            return 0;
        }

        GLuint prog = real_glCreateProgram();
        real_glAttachShader(prog, vs);
        real_glAttachShader(prog, fs);
        real_glBindAttribLocation(prog, 0, "IN_POS_UV");
        real_glBindAttribLocation(prog, 1, "IN_MW_X");
        real_glBindAttribLocation(prog, 2, "IN_MW_Y");
        real_glBindAttribLocation(prog, 3, "IN_MW_Z");
        real_glBindAttribLocation(prog, 4, "IN_SM");
        real_glLinkProgram(prog);

        GLint ok_link = 0;
        real_glGetProgramiv(prog, GL_LINK_STATUS, &ok_link);
        if (!ok_link) {
            char log_buf[1024] = {0};
            real_glGetProgramInfoLog(prog, sizeof(log_buf), nullptr, log_buf);
            LogMsg("[DSTBatch] GPU-xform link failed (%s): %s", ShaderKindName(kind), log_buf);
            real_glDeleteProgram(prog);
            real_glDeleteShader(vs);
            real_glDeleteShader(fs);
            return 0;
        }
        real_glDeleteShader(vs);
        real_glDeleteShader(fs);
        return prog;
    };

    auto try_compile = [&](bool es3_mode, bool with_mat_idx, const std::string& fs_src) -> GLuint {
        std::string vs_src;
        if (es3_mode) {
            vs_src =
                "#version 300 es\n"
                "precision highp float;\n"
                "precision highp int;\n"
                "uniform mat4 BatchPV;\n"
                "layout(location = 0) in vec3 BATCH_POS;\n"
                "layout(location = 1) in vec2 BATCH_UV;\n"
                "layout(location = 2) in vec4 BATCH_SM;\n"
                "out vec3 PS_TEXCOORD;\n"
                "flat out ivec3 PS_SMI;\n";
            if (needs_ps_pos) {
                vs_src += "out vec3 PS_POS;\n";
            }
            vs_src +=
                "void main()\n"
                "{\n"
                "    gl_Position = BatchPV * vec4(BATCH_POS, 1.0);\n"
                "    PS_TEXCOORD = vec3(BATCH_UV, 0.0);\n"
                "    PS_SMI = ivec3(BATCH_SM.xyz + 0.5);\n";
            if (needs_ps_pos) {
                vs_src += "    PS_POS = BATCH_POS;\n";
            }
            vs_src += "}\n";
        } else {
            vs_src = vs_header;
            vs_src +=
                "uniform mat4 BatchPV;\n"
                "attribute vec3 BATCH_POS;\n"
                "attribute vec2 BATCH_UV;\n"
                "attribute vec4 BATCH_SM;\n"
                "varying vec3 PS_TEXCOORD;\n";
            if (needs_ps_pos) {
                vs_src += "varying vec3 PS_POS;\n";
            }
            if (with_mat_idx) {
                vs_src += "varying float PS_MAT_IDX;\n";
            }
            vs_src +=
                "void main()\n"
                "{\n"
                "    gl_Position = BatchPV * vec4(BATCH_POS, 1.0);\n"
                "    PS_TEXCOORD = vec3(BATCH_UV, BATCH_SM.x);\n";
            if (needs_ps_pos) {
                vs_src += "    PS_POS = BATCH_POS;\n";
            }
            if (with_mat_idx) {
                vs_src += "    PS_MAT_IDX = BATCH_SM.y;\n";
            }
            vs_src += "}\n";
        }

        GLuint vs = real_glCreateShader(GL_VERTEX_SHADER);
        GLuint fs = real_glCreateShader(GL_FRAGMENT_SHADER);
        const char* vs_c = vs_src.c_str();
        const char* fs_c = fs_src.c_str();
        GLint vs_len = static_cast<GLint>(vs_src.size());
        GLint fs_len = static_cast<GLint>(fs_src.size());
        real_glShaderSource(vs, 1, &vs_c, &vs_len);
        real_glShaderSource(fs, 1, &fs_c, &fs_len);
        real_glCompileShader(vs);
        real_glCompileShader(fs);

        GLint ok_vs = 0, ok_fs = 0;
        real_glGetShaderiv(vs, GL_COMPILE_STATUS, &ok_vs);
        real_glGetShaderiv(fs, GL_COMPILE_STATUS, &ok_fs);
        if (!ok_vs || !ok_fs) {
            char log_buf[1024] = {0};
            if (!ok_vs) {
                real_glGetShaderInfoLog(vs, sizeof(log_buf), nullptr, log_buf);
                LogMsg("[DSTBatch] Companion VS compile failed (%s, es3=%d): %s",
                       ShaderKindName(kind), es3_mode ? 1 : 0, log_buf);
            }
            if (!ok_fs) {
                real_glGetShaderInfoLog(fs, sizeof(log_buf), nullptr, log_buf);
                LogMsg("[DSTBatch] Companion FS compile failed (%s, es3=%d): %s",
                       ShaderKindName(kind), es3_mode ? 1 : 0, log_buf);
            }
            real_glDeleteShader(vs);
            real_glDeleteShader(fs);
            return 0;
        }

        GLuint prog = real_glCreateProgram();
        real_glAttachShader(prog, vs);
        real_glAttachShader(prog, fs);
        real_glBindAttribLocation(prog, 0, "BATCH_POS");
        real_glBindAttribLocation(prog, 1, "BATCH_UV");
        real_glBindAttribLocation(prog, 2, "BATCH_SM");
        real_glLinkProgram(prog);

        GLint ok_link = 0;
        real_glGetProgramiv(prog, GL_LINK_STATUS, &ok_link);
        if (!ok_link) {
            char log_buf[1024] = {0};
            real_glGetProgramInfoLog(prog, sizeof(log_buf), nullptr, log_buf);
            LogMsg("[DSTBatch] Companion link failed (%s, es3=%d): %s",
                   ShaderKindName(kind), es3_mode ? 1 : 0, log_buf);
            real_glDeleteProgram(prog);
            real_glDeleteShader(vs);
            real_glDeleteShader(fs);
            return 0;
        }

        real_glDeleteShader(vs);
        real_glDeleteShader(fs);
        return prog;
    };

    const bool allow_mat = (kind == ShaderKind::Anim || kind == ShaderKind::AnimSkinned);
    const int top_tex = g_tex_caps.max_tex_slots;

    struct Candidate { int tex_slots; int mat_slots; bool es3; bool arr; };
    std::vector<Candidate> cands;
    cands.reserve(12);

    auto push_tex_tier = [&](int tslots, bool es3, bool arr) {
        if (tslots < 8) return;
        if (allow_mat) {
            cands.push_back(Candidate{tslots, 16, es3, arr});
            cands.push_back(Candidate{tslots, 8, es3, arr});
        }
        cands.push_back(Candidate{tslots, 0, es3, arr});
    };

    if (g_tex_caps.is_es3) {
        push_tex_tier(top_tex, true, g_tex_caps.has_array_sampler);
        if (top_tex > 14) push_tex_tier(14, true, g_tex_caps.has_array_sampler);
    }
    if (top_tex > 14) push_tex_tier(top_tex, false, false);
    if (top_tex >= 14) push_tex_tier(14, false, false);
    push_tex_tier(10, false, false);
    push_tex_tier(8, false, false);

    for (const Candidate& c : cands) {
        std::string batch_fs;
        const bool ok_rw = c.es3
            ? RewriteFragmentShaderForBatchES3(orig_fs, c.tex_slots, c.mat_slots, c.arr, batch_fs)
            : RewriteFragmentShaderForBatch(orig_fs, c.tex_slots, c.mat_slots, batch_fs);
        if (ok_rw) {
            GLuint prog = try_compile(c.es3, c.mat_slots > 0, batch_fs);
            if (prog != 0) {
                if (out_multi_tex_slots) *out_multi_tex_slots = c.tex_slots;
                if (out_multi_mat_slots) *out_multi_mat_slots = c.mat_slots;
                if (out_uses_array_sampler) *out_uses_array_sampler = c.arr;
                if (out_gpu_prog && c.es3 &&
                    (kind == ShaderKind::Anim || kind == ShaderKind::AnimBloom)) {
                    *out_gpu_prog = try_compile_gpu_xform(batch_fs);
                }
                return prog;
            }
        }
    }

    if (out_multi_tex_slots) *out_multi_tex_slots = 0;
    if (out_multi_mat_slots) *out_multi_mat_slots = 0;
    if (out_uses_array_sampler) *out_uses_array_sampler = false;
    return try_compile(false, false, orig_fs);
}

static void MapProgramUniforms(ProgramState* ps) {
    GLuint p = ps->orig_prog;
    ps->orig_pos2d_uv_loc = real_glGetAttribLocation(p, "POS2D_UV");

    auto reg = [&](const char* name, ProgramState::UTag tag, GLint& out_loc) {
        out_loc = real_glGetUniformLocation(p, name);
        if (out_loc >= 0) {
            if (out_loc < ProgramState::kFastLocSlots) {
                ps->loc_table[out_loc] = tag;
            } else {
                ps->loc_map[out_loc] = tag;
            }
        }
    };

    reg("MatrixP", ProgramState::UTag::MatrixP, ps->u_matrix_p);
    reg("MatrixV", ProgramState::UTag::MatrixV, ps->u_matrix_v);
    reg("MatrixW", ProgramState::UTag::MatrixW, ps->u_matrix_w);
    reg("pv", ProgramState::UTag::PV, ps->u_pv);
    reg("fastanim_xform", ProgramState::UTag::FastAnimXform, ps->u_fastanim_xform);
    reg("COLOUR_XFORM", ProgramState::UTag::ColourXform, ps->u_colour_xform);
    reg("PARAMS", ProgramState::UTag::Params, ps->u_params);
    reg("FLOAT_PARAMS", ProgramState::UTag::FloatParams, ps->u_float_params);
    reg("LIGHTMAP_WORLD_EXTENTS", ProgramState::UTag::LightmapExtents, ps->u_lightmap_extents);
    reg("OCEAN_WORLD_EXTENTS", ProgramState::UTag::OceanExtents, ps->u_ocean_extents);
    reg("OCEAN_BLEND_PARAMS", ProgramState::UTag::OceanBlend, ps->u_ocean_blend);
    reg("TIMEPARAMS", ProgramState::UTag::TimeParams, ps->u_timeparams);
    reg("CAMERARIGHT", ProgramState::UTag::CameraRight, ps->u_cameraright);

    for (int i = 0; i < 64; ++i) {
        char buf[32];
        snprintf(buf, sizeof(buf), "fastanim_bones[%d]", i);
        reg(buf, static_cast<ProgramState::UTag>(static_cast<int>(ProgramState::UTag::FastAnimBone0) + i), ps->u_fastanim_bones[i]);
    }
    if (ps->u_fastanim_bones[0] < 0) {
        GLint base_b = real_glGetUniformLocation(p, "fastanim_bones");
        if (base_b >= 0) {
            ps->u_fastanim_bones[0] = base_b;
            if (base_b < ProgramState::kFastLocSlots) ps->loc_table[base_b] = ProgramState::UTag::FastAnimBone0;
            else ps->loc_map[base_b] = ProgramState::UTag::FastAnimBone0;
        }
    }

    for (int i = 0; i < 6; ++i) {
        char buf[32];
        snprintf(buf, sizeof(buf), "SAMPLER[%d]", i);
        reg(buf, static_cast<ProgramState::UTag>(static_cast<int>(ProgramState::UTag::Sampler0) + i), ps->u_sampler[i]);
    }
    if (ps->u_sampler[0] < 0) {
        GLint base_s = real_glGetUniformLocation(p, "SAMPLER");
        if (base_s >= 0) {
            ps->u_sampler[0] = base_s;
            if (base_s < ProgramState::kFastLocSlots) ps->loc_table[base_s] = ProgramState::UTag::Sampler0;
            else ps->loc_map[base_s] = ProgramState::UTag::Sampler0;
        }
    }

    GLuint bp = ps->batch_prog;
    if (bp) {
        ps->b_batch_pv = real_glGetUniformLocation(bp, "BatchPV");
        ps->b_colour_xform = real_glGetUniformLocation(bp, "COLOUR_XFORM");
        ps->b_params = real_glGetUniformLocation(bp, "PARAMS");
        ps->b_float_params = real_glGetUniformLocation(bp, "FLOAT_PARAMS");
        ps->b_lightmap_extents = real_glGetUniformLocation(bp, "LIGHTMAP_WORLD_EXTENTS");
        ps->b_ocean_extents = real_glGetUniformLocation(bp, "OCEAN_WORLD_EXTENTS");
        ps->b_ocean_blend = real_glGetUniformLocation(bp, "OCEAN_BLEND_PARAMS");
        ps->b_timeparams = real_glGetUniformLocation(bp, "TIMEPARAMS");
        ps->b_cameraright = real_glGetUniformLocation(bp, "CAMERARIGHT");
        for (int i = 0; i < 6; ++i) {
            char buf[32];
            snprintf(buf, sizeof(buf), "SAMPLER[%d]", i);
            ps->b_sampler[i] = real_glGetUniformLocation(bp, buf);
        }
        if (ps->b_sampler[0] < 0) {
            ps->b_sampler[0] = real_glGetUniformLocation(bp, "SAMPLER");
        }
        if (ps->b_sampler[3] < 0) {
            ps->b_sampler[3] = real_glGetUniformLocation(bp, "BATCH_LIGHTMAP_TEX");
        }
        if (ps->b_sampler[4] < 0) {
            ps->b_sampler[4] = real_glGetUniformLocation(bp, "BATCH_OCEAN_TEX");
        }
        for (int i = 0; i < kMaxBatchTexSlots; ++i) {
            if (i < ps->multi_tex_slots) {
                char buf[32];
                snprintf(buf, sizeof(buf), "BATCH_TEX%d", i);
                ps->b_batch_tex[i] = real_glGetUniformLocation(bp, buf);
            } else {
                ps->b_batch_tex[i] = -1;
            }
        }
        ps->b_atlas_arr = ps->uses_es3_array_sampler ? real_glGetUniformLocation(bp, "BATCH_ATLAS_ARR") : -1;
        if (ps->multi_mat_slots > 0) {
            ps->b_batch_params = real_glGetUniformLocation(bp, "BATCH_PARAMS");
            if (ps->b_batch_params < 0) ps->b_batch_params = real_glGetUniformLocation(bp, "BATCH_PARAMS[0]");
            ps->b_batch_colour_xform = real_glGetUniformLocation(bp, "BATCH_COLOUR_XFORM");
            if (ps->b_batch_colour_xform < 0) ps->b_batch_colour_xform = real_glGetUniformLocation(bp, "BATCH_COLOUR_XFORM[0]");
            if (ps->b_batch_params < 0 || ps->b_batch_colour_xform < 0) {
                ps->multi_mat_slots = 0;
                ps->b_batch_params = -1;
                ps->b_batch_colour_xform = -1;
            }
        } else {
            ps->b_batch_params = -1;
            ps->b_batch_colour_xform = -1;
        }
    }

    GLuint gp = ps->gpu_prog.prog;
    if (gp) {
        auto& g = ps->gpu_prog;
        g.b_batch_pv = real_glGetUniformLocation(gp, "BatchPV");
        g.b_colour_xform = real_glGetUniformLocation(gp, "COLOUR_XFORM");
        g.b_params = real_glGetUniformLocation(gp, "PARAMS");
        g.b_float_params = real_glGetUniformLocation(gp, "FLOAT_PARAMS");
        g.b_lightmap_extents = real_glGetUniformLocation(gp, "LIGHTMAP_WORLD_EXTENTS");
        g.b_ocean_extents = real_glGetUniformLocation(gp, "OCEAN_WORLD_EXTENTS");
        g.b_ocean_blend = real_glGetUniformLocation(gp, "OCEAN_BLEND_PARAMS");
        g.b_timeparams = real_glGetUniformLocation(gp, "TIMEPARAMS");
        g.b_cameraright = real_glGetUniformLocation(gp, "CAMERARIGHT");
        for (int i = 0; i < 6; ++i) {
            char buf[32];
            snprintf(buf, sizeof(buf), "SAMPLER[%d]", i);
            g.b_sampler[i] = real_glGetUniformLocation(gp, buf);
        }
        if (g.b_sampler[0] < 0) g.b_sampler[0] = real_glGetUniformLocation(gp, "SAMPLER");
        if (g.b_sampler[3] < 0) g.b_sampler[3] = real_glGetUniformLocation(gp, "BATCH_LIGHTMAP_TEX");
        if (g.b_sampler[4] < 0) g.b_sampler[4] = real_glGetUniformLocation(gp, "BATCH_OCEAN_TEX");
        for (int i = 0; i < kMaxBatchTexSlots; ++i) {
            if (i < ps->multi_tex_slots) {
                char buf[32];
                snprintf(buf, sizeof(buf), "BATCH_TEX%d", i);
                g.b_batch_tex[i] = real_glGetUniformLocation(gp, buf);
            } else {
                g.b_batch_tex[i] = -1;
            }
        }
        g.b_atlas_arr = ps->uses_es3_array_sampler ? real_glGetUniformLocation(gp, "BATCH_ATLAS_ARR") : -1;
        if (ps->multi_mat_slots > 0) {
            g.b_batch_params = real_glGetUniformLocation(gp, "BATCH_PARAMS");
            if (g.b_batch_params < 0) g.b_batch_params = real_glGetUniformLocation(gp, "BATCH_PARAMS[0]");
            g.b_batch_colour_xform = real_glGetUniformLocation(gp, "BATCH_COLOUR_XFORM");
            if (g.b_batch_colour_xform < 0) g.b_batch_colour_xform = real_glGetUniformLocation(gp, "BATCH_COLOUR_XFORM[0]");
            if (g.b_batch_params < 0 || g.b_batch_colour_xform < 0) {
                real_glDeleteProgram(gp);
                g.prog = 0;
            }
        } else {
            g.b_batch_params = -1;
            g.b_batch_colour_xform = -1;
        }
    }
}

static ProgramState* GetOrCreateProgramStateLocked(GLuint prog) {
    auto it = g_programs.find(prog);
    if (it != g_programs.end()) return it->second;
    ProgramState* ps = new ProgramState();
    ps->orig_prog = prog;
    g_programs[prog] = ps;
    if (prog < kFastProgSlots) {
        g_prog_table[prog].store(ps, std::memory_order_release);
    }
    return ps;
}

static inline ProgramState* FindProgramState(GLuint prog) {
    if (prog == 0) return nullptr;
    if (prog < kFastProgSlots) {
        return g_prog_table[prog].load(std::memory_order_acquire);
    }
    std::lock_guard<std::mutex> lk(g_prog_mutex);
    auto it = g_programs.find(prog);
    return (it != g_programs.end()) ? it->second : nullptr;
}

// -----------------------------------------------------------------------------
// Lock-Free Read Shadow Buffers
// -----------------------------------------------------------------------------

struct RawByteBuffer {
    uint8_t* ptr = nullptr;
    size_t sz = 0;
    size_t cap = 0;

    RawByteBuffer() = default;
    ~RawByteBuffer() { std::free(ptr); }
    RawByteBuffer(const RawByteBuffer&) = delete;
    RawByteBuffer& operator=(const RawByteBuffer&) = delete;

    inline uint8_t* data() { return ptr; }
    inline const uint8_t* data() const { return ptr; }
    inline size_t size() const { return sz; }
    inline bool empty() const { return sz == 0; }

    // Resizes without zero-filling or copying discarded old contents (for glBufferData).
    void ResetSizeNoInit(size_t new_sz) {
        if (new_sz > cap) {
            size_t new_cap = std::max(new_sz, cap + (cap >> 1));
            if (new_cap < 256u) new_cap = 256u;
            void* np = std::malloc(new_cap);
            if (!np) {
                sz = 0;
                return;
            }
            std::free(ptr);
            ptr = static_cast<uint8_t*>(np);
            cap = new_cap;
        }
        sz = new_sz;
    }

    // Grows preserving existing [0..sz) prefix without zero-filling [sz..new_sz) (for glBufferSubData).
    void GrowPreserveNoInit(size_t new_sz) {
        if (new_sz > cap) {
            size_t new_cap = std::max(new_sz, cap + (cap >> 1));
            if (new_cap < 256u) new_cap = 256u;
            void* np = std::realloc(ptr, new_cap);
            if (!np) return;
            ptr = static_cast<uint8_t*>(np);
            cap = new_cap;
        }
        if (new_sz > sz) sz = new_sz;
    }
};

struct ShadowBuffer {
    RawByteBuffer data;
    void* mapped_ptr = nullptr;
    GLenum mapped_target = 0;
    GLenum mapped_access = 0;
    uint32_t data_gen = 0;
    uint32_t mega_gen = 0;
    uint32_t mega_epoch = 0;
    uint32_t mega_base_vert = 0;
    uint32_t mega_vert_count = 0;
    uint8_t mega_os_mask = 0;
    bool mega_dynamic = false;
    std::vector<uint8_t> mega_chunk_os_mask;
    uint32_t ground_mega_gen = 0;
    uint32_t ground_mega_epoch = 0;
    uint32_t ground_mega_base_vert = 0;
    uint32_t ground_mega_vert_count = 0;
    uint32_t ground_mega_src_stride = 0;
    uint32_t ground_mega_uv_off = 0;
};

static constexpr size_t kFastBufSlots = 65536;
static std::array<std::atomic<ShadowBuffer*>, kFastBufSlots> g_buf_table{};
static std::mutex g_buf_mutex;
static std::unordered_map<GLuint, ShadowBuffer*> g_extra_buffers;
static std::vector<ShadowBuffer*> g_retired_buffers;
static std::vector<ShadowBuffer*> g_retired_buffers_prev;
static std::vector<ShadowBuffer*> g_pooled_buffers;
static constexpr size_t kMaxPooledShadowBuffers = 256;
static constexpr size_t kMaxPooledShadowBytes = 65536;

static void DrainRetiredBuffers(bool drain_all) {
    std::vector<ShadowBuffer*> to_delete;
    {
        std::lock_guard<std::mutex> lk(g_buf_mutex);
        std::vector<ShadowBuffer*> ready;
        ready.swap(g_retired_buffers_prev);
        if (drain_all) {
            if (!g_retired_buffers.empty()) {
                ready.insert(ready.end(), g_retired_buffers.begin(), g_retired_buffers.end());
                g_retired_buffers.clear();
            }
            if (!g_pooled_buffers.empty()) {
                to_delete.insert(to_delete.end(), g_pooled_buffers.begin(), g_pooled_buffers.end());
                g_pooled_buffers.clear();
            }
            to_delete.insert(to_delete.end(), ready.begin(), ready.end());
        } else {
            g_retired_buffers_prev.swap(g_retired_buffers);
            for (ShadowBuffer* sb : ready) {
                if (g_pooled_buffers.size() < kMaxPooledShadowBuffers && sb->data.cap <= kMaxPooledShadowBytes) {
                    sb->data.sz = 0;
                    sb->mapped_ptr = nullptr;
                    sb->mapped_target = 0;
                    sb->mapped_access = 0;
                    sb->data_gen = 0;
                    sb->mega_gen = 0;
                    sb->mega_epoch = 0;
                    sb->mega_base_vert = 0;
                    sb->mega_vert_count = 0;
                    sb->mega_os_mask = 0;
                    sb->mega_dynamic = false;
                    sb->mega_chunk_os_mask.clear();
                    sb->ground_mega_gen = 0;
                    sb->ground_mega_epoch = 0;
                    sb->ground_mega_base_vert = 0;
                    sb->ground_mega_vert_count = 0;
                    sb->ground_mega_src_stride = 0;
                    sb->ground_mega_uv_off = 0;
                    g_pooled_buffers.push_back(sb);
                } else {
                    to_delete.push_back(sb);
                }
            }
        }
    }
    for (ShadowBuffer* sb : to_delete) {
        delete sb;
    }
}

static inline ShadowBuffer* AllocShadowBufferLocked() {
    if (!g_pooled_buffers.empty()) {
        ShadowBuffer* sb = g_pooled_buffers.back();
        g_pooled_buffers.pop_back();
        return sb;
    }
    return new ShadowBuffer();
}

static ShadowBuffer* GetOrCreateShadowBuffer(GLuint id) {
    if (id == 0) return nullptr;
    if (id < kFastBufSlots) {
        ShadowBuffer* sb = g_buf_table[id].load(std::memory_order_acquire);
        if (sb) return sb;
    }
    std::lock_guard<std::mutex> lk(g_buf_mutex);
    if (id < kFastBufSlots) {
        ShadowBuffer* sb = g_buf_table[id].load(std::memory_order_relaxed);
        if (!sb) {
            sb = AllocShadowBufferLocked();
            g_buf_table[id].store(sb, std::memory_order_release);
        }
        return sb;
    }
    auto it = g_extra_buffers.find(id);
    if (it == g_extra_buffers.end()) {
        ShadowBuffer* sb = AllocShadowBufferLocked();
        g_extra_buffers[id] = sb;
        return sb;
    }
    return it->second;
}

static inline ShadowBuffer* FindShadowBufferFast(GLuint id) {
    if (id == 0) return nullptr;
    if (id < kFastBufSlots) {
        return g_buf_table[id].load(std::memory_order_acquire);
    }
    std::lock_guard<std::mutex> lk(g_buf_mutex);
    auto it = g_extra_buffers.find(id);
    return (it != g_extra_buffers.end()) ? it->second : nullptr;
}

// -----------------------------------------------------------------------------
// Per-Thread GL State & Dynamic Batcher
// -----------------------------------------------------------------------------

struct AttribDesc {
    bool enabled_known = false;
    bool enabled = false;
    bool ptr_synced = false;
    GLint size = 4;
    GLenum type = GL_FLOAT;
    GLboolean normalized = GL_FALSE;
    GLsizei stride = 0;
    const void* ptr = nullptr;
    GLuint vbo = 0;
};

struct VAOState {
    AttribDesc attribs[16];
    GLuint elem_buffer = 0;
    bool elem_synced = false;
    uint16_t dirty_ptr_mask = 0;
    uint16_t dirty_en_mask = 0;
};

struct PackedSM {
    uint8_t s;
    uint8_t m;
    uint8_t layer;
    uint8_t pad;
};
static_assert(sizeof(PackedSM) == 4, "PackedSM must be 4 bytes");

struct BatchVertex {
    float wx, wy, wz;
    float u, v;
    PackedSM sm;
};
static_assert(sizeof(BatchVertex) == 24, "BatchVertex must be tightly packed (24 bytes)");

struct DrawArraysIndirectCmd {
    GLuint count;
    GLuint instanceCount;
    GLuint first;
    GLuint baseInstance;
};
static_assert(sizeof(DrawArraysIndirectCmd) == 16, "DrawArraysIndirectCmd must be 16 bytes");

struct GpuDrawInstance {
    float mw0, mw4, mw12;
    float mw1, mw5, mw13;
    float mw2, mw6, mw14;
    uint8_t s0, s1, s2, m;
};
static_assert(sizeof(GpuDrawInstance) == 40, "GpuDrawInstance must be 40 bytes");

static constexpr size_t MAX_GPU_BATCH_DRAWS = 16384;
static constexpr uint32_t MEGA_VBO_INIT_VERTS = 524288;  // 8 MB initial
static constexpr uint32_t MEGA_VBO_MAX_VERTS = 4194304;  // 64 MB ceiling
static constexpr uint8_t kBloomMaskMatSlot = 255u;       // Sentinel in GpuDrawInstance.m for anim_bloom inside anim batch

enum class FlushReason : int {
    KeyProg = 0,
    KeyTex = 1,
    KeyPV = 2,
    KeyColour = 3,
    KeyParams = 4,
    Capacity = 5,
    StateChange = 6,
    NonPigOrOther = 7,
    EndOfFrame = 8,
    Count = 9,
};

struct FrameStats {
    uint64_t frames = 0;
    uint64_t window_frames = 0;
    uint64_t profile_sampled_frames = 0;
    uint64_t total_gl_draws = 0;
    uint64_t anim_draws_in = 0;
    uint64_t pig_draws_in = 0;
    uint64_t batched_draws_in = 0;
    uint64_t pig_batches_out = 0;
    uint64_t pig_verts_out = 0;
    uint64_t total_batch_tex_slots = 0;
    uint64_t total_batch_mat_slots = 0;
    uint64_t atlas_hits = 0;
    uint64_t atlas_misses = 0;
    uint64_t suppressed_gl_calls = 0;
    uint64_t batch_cpu_ns = 0;
    uint64_t flush_cpu_ns = 0;
    uint64_t path_quad_draws = 0;
    uint64_t path_lin_draws = 0;
    uint64_t path_idx_draws = 0;
    uint64_t path_gpu_draws = 0;
    uint64_t path_eng_fast_draws = 0;
    uint64_t path_ground_draws = 0;
    uint64_t linear_batches_out = 0;
    uint64_t gpu_batches_out = 0;
    uint64_t ground_batches_out = 0;
    uint64_t unbatched_da = 0;
    uint64_t unbatched_de = 0;
    uint64_t buf_data_calls = 0;
    uint64_t buf_del_calls = 0;
    uint64_t kind_in[5] = {0};
    uint64_t flush_reasons[static_cast<int>(FlushReason::Count)] = {0};
    std::chrono::steady_clock::time_point window_start = std::chrono::steady_clock::now();
};

struct RemapSlot {
    uint32_t gen = 0;
    uint32_t dst = 0;
};

static constexpr size_t MAX_BATCH_VERTS_U32 = 131072;
static constexpr size_t MAX_BATCH_INDICES_U32 = 393216;
static constexpr size_t MAX_BATCH_VERTS_U16 = 65000;
static constexpr size_t MAX_BATCH_INDICES_U16 = 195000;

enum StateDirtyBits : uint32_t {
    ST_BLEND      = 1u << 0,
    ST_DEPTH_MASK = 1u << 1,
    ST_DEPTH_FUNC = 1u << 2,
    ST_COLOR_MASK = 1u << 3,
    ST_CAP_BASE   = 1u << 4, // bits 4..10 for 7 inline caps
};

static constexpr int kNumInlineCaps = 7;
static constexpr GLenum kInlineCapEnums[kNumInlineCaps] = {
    GL_BLEND, GL_DEPTH_TEST, GL_CULL_FACE, GL_SCISSOR_TEST,
    GL_STENCIL_TEST, GL_ALPHA_TEST, GL_TEXTURE_2D
};

static inline int InlineCapIndex(GLenum cap) {
    switch (cap) {
        case GL_BLEND: return 0;
        case GL_DEPTH_TEST: return 1;
        case GL_CULL_FACE: return 2;
        case GL_SCISSOR_TEST: return 3;
        case GL_STENCIL_TEST: return 4;
        case GL_ALPHA_TEST: return 5;
        case GL_TEXTURE_2D: return 6;
        default: return -1;
    }
}

struct RenderState {
    bool has_blend = false;
    GLenum blend_srgb = GL_ONE, blend_drgb = GL_ZERO, blend_sa = GL_ONE, blend_da = GL_ZERO;
    bool has_depth_mask = false;
    GLboolean depth_mask = GL_TRUE;
    bool has_depth_func = false;
    GLenum depth_func = GL_LESS;
    bool has_color_mask = false;
    GLboolean cm_r = GL_TRUE, cm_g = GL_TRUE, cm_b = GL_TRUE, cm_a = GL_TRUE;
    int8_t caps[kNumInlineCaps] = {-1, -1, -1, -1, -1, -1, -1};
};

struct ThreadGLState {
    bool active_tex_synced = false;
    int active_tex_unit = 0;

    bool tex_synced[kMaxTrackedTexUnits] = {false};
    GLuint bound_tex_2d[kMaxTrackedTexUnits] = {0};

    bool prog_synced = false;
    GLuint bound_program = 0;
    ProgramState* bound_ps = nullptr;
    bool gl_prog_synced = false;
    GLuint gl_program = 0;

    bool vbo_synced = false;
    GLuint bound_vbo = 0;
    bool gl_vbo_known = false;
    GLuint gl_array_buffer = 0;

    bool ibo_synced = false;
    GLuint bound_ibo = 0;

    bool vao_synced = false;
    GLuint bound_vao = 0;
    bool gl_batch_vao_bound = false;
    GLuint gl_bound_internal_vao = 0;

    bool fbo_known = false;
    GLuint bound_fbo = 0;
    bool vp_known = false;
    GLint viewport[4] = {0, 0, 0, 0};
    bool sc_known = false;
    GLint scissor[4] = {0, 0, 0, 0};

    VAOState vao0;
    std::unordered_map<GLuint, VAOState> vaos;

    // Tracked render state: desired_state (logical app state) vs gl_state (actual GL state)
    RenderState gl_state;
    RenderState desired_state;
    uint32_t deferred_state_mask = 0;
    std::unordered_map<GLenum, bool> extra_caps;

    // Batch accumulation
    bool batch_active = false;
    bool batch_all_linear_tris = true;
    bool batch_is_gpu = false;
    bool batch_is_ground = false;
    bool profile_this_frame = false;
    ProgramState* batch_ps = nullptr;
    uint64_t batch_key_version = 0;
    BatchKey batch_key;
    BatchKey scratch_key;
    BatchKey scratch_bloom_key;
    GLuint batch_tex_slots[kMaxBatchTexSlots] = {0};
    int batch_tex_count = 0;
    GLuint batch_unit_tex[kMaxDedicatedTexSlots] = {0};
    std::vector<uint32_t> tex_slot_stamp;
    uint32_t batch_tex_gen = 1;
    float batch_mat_params[kMaxBatchMatSlots * 3] = {0};
    float batch_mat_colour_xform[kMaxBatchMatSlots * 16] = {0};
    int batch_mat_count = 0;
    uint64_t last_mat_version = 0;
    int last_mat_slot = -1;
    std::vector<BatchVertex> verts;
    std::vector<uint32_t> indices;
    std::vector<uint16_t> indices16_fallback;
    size_t verts_count = 0;
    size_t indices_count = 0;
    std::vector<RemapSlot> remap;
    uint32_t remap_gen = 0;

    bool gl_res_initialized = false;
    bool use_dynamic_subdata = false;
    bool use_uint32_indices = true;
    size_t max_batch_verts = MAX_BATCH_VERTS_U32;
    size_t max_batch_indices = MAX_BATCH_INDICES_U32;
    GLuint batch_vao = 0;
    PFN_glBindVertexArray batch_bind_vao_fn = nullptr;
    GLuint batch_vbo = 0;
    GLuint batch_ibo = 0;
    size_t batch_vbo_cap = 0;
    size_t batch_ibo_cap = 0;

    // GPU-transform path (ES3.1 Mega-VBO + instanced MatrixW + ANGLE_multi_draw / glMultiDrawArraysIndirectEXT)
    bool gpu_xform_ready = false;
    bool use_angle_multi_draw_anim = false;
    bool use_angle_multi_draw_ground = false;
    bool ground_batch_enabled = true;
    GLuint gpu_vao = 0;
    GLuint mega_vbo = 0;
    uint32_t mega_vbo_cap_verts = 0;
    uint32_t mega_vbo_used_verts = 0;
    uint32_t mega_vbo_epoch = 1;
    GLuint gpu_inst_vbo = 0;
    GLuint gpu_cmd_vbo = 0;
    std::vector<GpuDrawInstance> gpu_insts;
    std::vector<DrawArraysIndirectCmd> gpu_cmds;
    std::vector<GLint> gpu_firsts;
    std::vector<GLsizei> gpu_counts;
    std::vector<GLsizei> gpu_inst_counts;
    std::vector<GLuint> gpu_base_insts;
    size_t gpu_draws_count = 0;
    size_t gpu_verts_count = 0;

    // Ground GPU Mega-VBO path (tight-packed 20B/vert: vec3 POSITION + vec2 TEXCOORD0, original ground shader + MDI)
    GLuint ground_vao = 0;
    GLuint ground_mega_vbo = 0;
    GLint ground_vao_pos_loc = -1;
    GLint ground_vao_uv_loc = -1;
    uint32_t ground_mega_cap_verts = 0;
    uint32_t ground_mega_used_verts = 0;
    uint32_t ground_mega_epoch = 1;
    GLsizei last_ground_draw_count = 0;
    std::vector<uint8_t> ground_compact_scratch;
    static constexpr uint32_t GROUND_MEGA_INIT_VERTS = 262144u;  // ~5 MB (20B/vert)
    static constexpr uint32_t GROUND_MEGA_MAX_VERTS = 8388608u;  // ~160 MB ceiling (grows lazily)

    BatchMode active_atlas_mode = BatchMode::All;
    v4::Dxt5DynamicAtlas dxt5_atlas;
    v4::DynamicRTAtlas rt_atlas;

    FrameStats stats;

    void EnsureScratchBuffers() {
        if (verts.size() < max_batch_verts) verts.resize(max_batch_verts);
        if (indices.size() < max_batch_indices) indices.resize(max_batch_indices);
        if (remap.empty()) remap.resize(4096);
        if (tex_slot_stamp.empty()) tex_slot_stamp.resize(kFastTexSlots, 0);
        if (gpu_xform_ready && gpu_insts.size() < MAX_GPU_BATCH_DRAWS) {
            gpu_insts.resize(MAX_GPU_BATCH_DRAWS);
            gpu_cmds.resize(MAX_GPU_BATCH_DRAWS);
            gpu_firsts.resize(MAX_GPU_BATCH_DRAWS);
            gpu_counts.resize(MAX_GPU_BATCH_DRAWS);
            gpu_inst_counts.assign(MAX_GPU_BATCH_DRAWS, 1);
            gpu_base_insts.resize(MAX_GPU_BATCH_DRAWS);
            for (size_t i = 0; i < MAX_GPU_BATCH_DRAWS; ++i) {
                gpu_base_insts[i] = static_cast<GLuint>(i);
            }
        }
    }

    inline void BumpBatchTexGen() {
        if (++batch_tex_gen >= 0x00FFFFFFu) {
            if (!tex_slot_stamp.empty()) {
                std::memset(tex_slot_stamp.data(), 0, tex_slot_stamp.size() * sizeof(uint32_t));
            }
            batch_tex_gen = 1;
        }
    }
};

static v4::SharedTexTracking g_tex_tracking;

// Context-owned GL state (DST uses a single active GL context; with Threaded Renderer enabled
// on Windows, the context is created on the main thread and handed off to the render thread
// via eglMakeCurrent, so this state must stay attached to the context rather than thread_local).
static ThreadGLState tl;

static inline VAOState& CurrentVAO() {
    if (tl.bound_vao == 0) return tl.vao0;
    return tl.vaos[tl.bound_vao];
}

// Column-major 4x4 matrix multiply: out = a * b
static void Mat4Mul(const float* a, const float* b, float* out) {
    for (int col = 0; col < 4; ++col) {
        const float b0 = b[col * 4 + 0];
        const float b1 = b[col * 4 + 1];
        const float b2 = b[col * 4 + 2];
        const float b3 = b[col * 4 + 3];
        out[col * 4 + 0] = a[0] * b0 + a[4] * b1 + a[8]  * b2 + a[12] * b3;
        out[col * 4 + 1] = a[1] * b0 + a[5] * b1 + a[9]  * b2 + a[13] * b3;
        out[col * 4 + 2] = a[2] * b0 + a[6] * b1 + a[10] * b2 + a[14] * b3;
        out[col * 4 + 3] = a[3] * b0 + a[7] * b1 + a[11] * b2 + a[15] * b3;
    }
}

static void SyncDirtyUniformsToOrig(ProgramState* ps) {
    if (!ps || ps->dirty_mask == 0) return;
    uint32_t m = ps->dirty_mask;
    if ((m & DIRTY_MATRIX_P) && ps->u_matrix_p >= 0) real_glUniformMatrix4fv(ps->u_matrix_p, 1, GL_FALSE, ps->matrix_p);
    if ((m & DIRTY_MATRIX_V) && ps->u_matrix_v >= 0) real_glUniformMatrix4fv(ps->u_matrix_v, 1, GL_FALSE, ps->matrix_v);
    if ((m & DIRTY_MATRIX_W) && ps->u_matrix_w >= 0) real_glUniformMatrix4fv(ps->u_matrix_w, 1, GL_FALSE, ps->matrix_w);
    if ((m & DIRTY_PV) && ps->u_pv >= 0) real_glUniformMatrix4fv(ps->u_pv, 1, GL_FALSE, ps->pv);
    if ((m & DIRTY_FASTANIM_XFORM) && ps->u_fastanim_xform >= 0) real_glUniformMatrix4fv(ps->u_fastanim_xform, 1, GL_FALSE, ps->fastanim_xform);
    if (m & DIRTY_FASTANIM_BONES) {
        for (int i = 0; i < 64; ++i) {
            if ((ps->dirty_bones_mask & (1ULL << i)) && ps->u_fastanim_bones[i] >= 0) {
                real_glUniform4fv(ps->u_fastanim_bones[i], 1, &ps->fastanim_bones[i * 4]);
            }
        }
        ps->dirty_bones_mask = 0;
    }
    if (m & DIRTY_SAMPLER) {
        for (int i = 0; i < 6; ++i) {
            if ((ps->dirty_sampler_mask & (1u << i)) && ps->u_sampler[i] >= 0) {
                real_glUniform1i(ps->u_sampler[i], ps->sampler_unit[i]);
            }
        }
        ps->dirty_sampler_mask = 0;
    }
    if ((m & DIRTY_COLOUR_XFORM) && ps->u_colour_xform >= 0) real_glUniformMatrix4fv(ps->u_colour_xform, 1, GL_FALSE, ps->colour_xform);
    if ((m & DIRTY_PARAMS) && ps->u_params >= 0) real_glUniform3fv(ps->u_params, 1, ps->params);
    if ((m & DIRTY_FLOAT_PARAMS) && ps->u_float_params >= 0) real_glUniform3fv(ps->u_float_params, 1, ps->float_params);
    if ((m & DIRTY_LIGHTMAP) && ps->u_lightmap_extents >= 0) real_glUniform4fv(ps->u_lightmap_extents, 1, ps->lightmap_extents);
    if ((m & DIRTY_OCEAN_EXT) && ps->u_ocean_extents >= 0) real_glUniform4fv(ps->u_ocean_extents, 1, ps->ocean_extents);
    if ((m & DIRTY_OCEAN_BLEND) && ps->u_ocean_blend >= 0) real_glUniform4fv(ps->u_ocean_blend, 1, ps->ocean_blend);
    if ((m & DIRTY_TIMEPARAMS) && ps->u_timeparams >= 0) real_glUniform4fv(ps->u_timeparams, 1, ps->timeparams);
    if ((m & DIRTY_CAMERARIGHT) && ps->u_cameraright >= 0) real_glUniform3fv(ps->u_cameraright, 1, ps->cameraright);
    ps->dirty_mask = 0;
}

static inline void SyncProgramToGL() {
    if (!tl.gl_prog_synced || tl.gl_program != tl.bound_program) {
        real_glUseProgram(tl.bound_program);
        tl.gl_program = tl.bound_program;
        tl.gl_prog_synced = true;
    }
}

static void ApplyDeferredStatesToGL() {
    const uint32_t m = tl.deferred_state_mask;
    if (m == 0) return;

    if (m & ST_BLEND) {
        if (tl.desired_state.blend_srgb == tl.desired_state.blend_sa &&
            tl.desired_state.blend_drgb == tl.desired_state.blend_da) {
            real_glBlendFunc(tl.desired_state.blend_srgb, tl.desired_state.blend_drgb);
        } else if (real_glBlendFuncSeparate) {
            real_glBlendFuncSeparate(tl.desired_state.blend_srgb, tl.desired_state.blend_drgb,
                                     tl.desired_state.blend_sa, tl.desired_state.blend_da);
        }
        tl.gl_state.has_blend = true;
        tl.gl_state.blend_srgb = tl.desired_state.blend_srgb;
        tl.gl_state.blend_drgb = tl.desired_state.blend_drgb;
        tl.gl_state.blend_sa = tl.desired_state.blend_sa;
        tl.gl_state.blend_da = tl.desired_state.blend_da;
    }
    if (m & ST_DEPTH_MASK) {
        real_glDepthMask(tl.desired_state.depth_mask);
        tl.gl_state.has_depth_mask = true;
        tl.gl_state.depth_mask = tl.desired_state.depth_mask;
    }
    if (m & ST_DEPTH_FUNC) {
        real_glDepthFunc(tl.desired_state.depth_func);
        tl.gl_state.has_depth_func = true;
        tl.gl_state.depth_func = tl.desired_state.depth_func;
    }
    if (m & ST_COLOR_MASK) {
        real_glColorMask(tl.desired_state.cm_r, tl.desired_state.cm_g,
                         tl.desired_state.cm_b, tl.desired_state.cm_a);
        tl.gl_state.has_color_mask = true;
        tl.gl_state.cm_r = tl.desired_state.cm_r;
        tl.gl_state.cm_g = tl.desired_state.cm_g;
        tl.gl_state.cm_b = tl.desired_state.cm_b;
        tl.gl_state.cm_a = tl.desired_state.cm_a;
    }
    for (int i = 0; i < kNumInlineCaps; ++i) {
        if (m & (ST_CAP_BASE << i)) {
            if (tl.desired_state.caps[i] == 1) real_glEnable(kInlineCapEnums[i]);
            else real_glDisable(kInlineCapEnums[i]);
            tl.gl_state.caps[i] = tl.desired_state.caps[i];
        }
    }
    tl.deferred_state_mask = 0;
}

static bool ContainsIgnoreCase(const char* haystack, const char* needle) {
    if (!haystack || !needle || !*needle) return false;
    const size_t nlen = std::strlen(needle);
    for (const char* p = haystack; *p; ++p) {
        size_t i = 0;
        while (i < nlen && p[i] != '\0' &&
               std::tolower(static_cast<unsigned char>(p[i])) ==
                   std::tolower(static_cast<unsigned char>(needle[i]))) {
            ++i;
        }
        if (i == nlen) return true;
    }
    return false;
}

static inline void EnsureGameArrayBufferOnGL() {
    if (tl.vbo_synced && (!tl.gl_vbo_known || tl.gl_array_buffer != tl.bound_vbo)) {
        real_glBindBuffer(GL_ARRAY_BUFFER, tl.bound_vbo);
        tl.gl_array_buffer = tl.bound_vbo;
        tl.gl_vbo_known = true;
    }
}

static inline void SyncGameVAOAttribsToGL() {
    VAOState& vao = CurrentVAO();
    const uint16_t en_mask = vao.dirty_en_mask;
    const uint16_t ptr_mask = vao.dirty_ptr_mask;
    if ((en_mask | ptr_mask) == 0) {
        return;
    }
    vao.dirty_en_mask = 0;
    vao.dirty_ptr_mask = 0;

    if (en_mask != 0) {
        for (int k = 0; k < 16; ++k) {
            if (en_mask & (1u << k)) {
                const AttribDesc& a = vao.attribs[k];
                if (a.enabled_known) {
                    if (a.enabled) real_glEnableVertexAttribArray(static_cast<GLuint>(k));
                    else real_glDisableVertexAttribArray(static_cast<GLuint>(k));
                }
            }
        }
    }
    if (ptr_mask != 0) {
        for (int k = 0; k < 16; ++k) {
            if (ptr_mask & (1u << k)) {
                const AttribDesc& a = vao.attribs[k];
                if (a.ptr_synced) {
                    if (!tl.gl_vbo_known || tl.gl_array_buffer != a.vbo) {
                        real_glBindBuffer(GL_ARRAY_BUFFER, a.vbo);
                        tl.gl_array_buffer = a.vbo;
                        tl.gl_vbo_known = true;
                    }
                    real_glVertexAttribPointer(
                        static_cast<GLuint>(k), a.size, a.type, a.normalized, a.stride, a.ptr);
                }
            }
        }
    }
}

static inline void RestoreGameVAOIfNeeded() {
    if (tl.gl_batch_vao_bound) {
        tl.gl_batch_vao_bound = false;
        tl.gl_bound_internal_vao = 0;
        if (tl.batch_vao != 0 && tl.batch_bind_vao_fn) {
            tl.batch_bind_vao_fn(tl.bound_vao);
            tl.vao_synced = true;
            const GLuint restore_ibo = (tl.bound_vao == 0) ? tl.bound_ibo : CurrentVAO().elem_buffer;
            real_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, restore_ibo);
            if (tl.bound_vao == 0) {
                tl.ibo_synced = true;
            }
        }
    }
    SyncGameVAOAttribsToGL();
    EnsureGameArrayBufferOnGL();
}

static void EnsureBatchGLResources() {
    if (tl.gl_res_initialized) return;
    tl.gl_res_initialized = true;

    EnsureTexCapsDetected(tl.active_tex_unit);

    if (tl.batch_vbo == 0) real_glGenBuffers(1, &tl.batch_vbo);
    if (tl.batch_ibo == 0) real_glGenBuffers(1, &tl.batch_ibo);

    const char* ver = reinterpret_cast<const char*>(real_glGetString(GL_VERSION));
    const char* ren = reinterpret_cast<const char*>(real_glGetString(GL_RENDERER));
    const bool is_gl2 = (ver != nullptr && ver[0] == '2');
    const bool is_es2 = v4::IsGlEs2Version(ver);

    bool has_u32_idx = !is_es2;
    if (is_es2) {
        const char* ext = real_glGetString ? reinterpret_cast<const char*>(real_glGetString(GL_EXTENSIONS)) : nullptr;
        if (ext && std::strstr(ext, "GL_OES_element_index_uint") != nullptr) {
            has_u32_idx = true;
        }
    }
    tl.use_uint32_indices = has_u32_idx;
    tl.max_batch_verts = has_u32_idx ? MAX_BATCH_VERTS_U32 : MAX_BATCH_VERTS_U16;
    tl.max_batch_indices = has_u32_idx ? MAX_BATCH_INDICES_U32 : MAX_BATCH_INDICES_U16;

    const char* vao_flavor = "none";
    auto try_create_vao = [&](PFN_glGenVertexArrays gen_fn, PFN_glBindVertexArray bind_fn, const char* flavor) -> bool {
        if (!gen_fn || !bind_fn) return false;
        GLuint v = 0;
        gen_fn(1, &v);
        if (v == 0) return false;
        tl.batch_vao = v;
        tl.batch_bind_vao_fn = bind_fn;
        vao_flavor = flavor;
        return true;
    };

    if (is_gl2) {
        if (!try_create_vao(real_glGenVertexArraysAPPLE, real_glBindVertexArrayAPPLE, "APPLE")) {
            try_create_vao(real_glGenVertexArrays, real_glBindVertexArray, "core");
        }
    } else {
        if (!try_create_vao(real_glGenVertexArrays, real_glBindVertexArray, "core")) {
            try_create_vao(real_glGenVertexArraysAPPLE, real_glBindVertexArrayAPPLE, "APPLE");
        }
    }

    if (tl.batch_vao != 0) {
        const GLuint prev_vao = tl.bound_vao;
        tl.batch_bind_vao_fn(tl.batch_vao);
        real_glBindBuffer(GL_ARRAY_BUFFER, tl.batch_vbo);
        tl.gl_array_buffer = tl.batch_vbo;
        tl.gl_vbo_known = true;
        real_glEnableVertexAttribArray(0);
        real_glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(BatchVertex), reinterpret_cast<const void*>(0));
        real_glEnableVertexAttribArray(1);
        real_glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(BatchVertex), reinterpret_cast<const void*>(sizeof(float) * 3));
        real_glEnableVertexAttribArray(2);
        real_glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_FALSE, sizeof(BatchVertex), reinterpret_cast<const void*>(sizeof(float) * 5));
        real_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, tl.batch_ibo);
        tl.batch_bind_vao_fn(prev_vao);
        tl.gl_batch_vao_bound = false;
        EnsureGameArrayBufferOnGL();
    }

#if defined(_WIN32)
    // Legacy ANGLE D3D9 suffers severe buffer churn and memory growth on per-batch
    // glBufferData(GL_STREAM_DRAW), so keep grow-only GL_DYNAMIC_DRAW + glBufferSubData there.
    // Modern ANGLE Vulkan / D3D11 / OpenGL suballocate GL_STREAM_DRAW cleanly without
    // breaking Vulkan render passes via in-use offset-0 glBufferSubData copies.
    const bool modern_stream_backend =
        ContainsIgnoreCase(ren, "Vulkan") ||
        ContainsIgnoreCase(ren, "Direct3D11") ||
        ContainsIgnoreCase(ren, "OpenGL");
    tl.use_dynamic_subdata = !modern_stream_backend;
#else
    tl.use_dynamic_subdata = false;
#endif
    const char* upload_mode = tl.use_dynamic_subdata ? "dynamic_subdata" : "stream_orphan";

    // Probe ES3.1 GPU-transform path (Mega-VBO + instanced GpuDrawInstance + ANGLE_multi_draw / MDI).
    bool gpu_xform_allowed = true;
    {
        const std::string env_gx = dst::host::GetEnv("DST_BATCH_GPU_XFORM");
        bool parsed_gx = true;
        if (!env_gx.empty() && dst::config::ParseToggleString(env_gx, parsed_gx)) {
            gpu_xform_allowed = parsed_gx;
        }
    }
    tl.ground_batch_enabled = true;
    {
        const std::string env_gnd = dst::host::GetEnv("DST_BATCH_GROUND");
        bool parsed_gnd = true;
        if (!env_gnd.empty() && dst::config::ParseToggleString(env_gnd, parsed_gnd)) {
            tl.ground_batch_enabled = parsed_gnd;
        }
    }
    auto has_ext_token = [](const char* exts, const char* tok) -> bool {
        if (!exts || !tok) return false;
        const size_t tlen = std::strlen(tok);
        const char* p = exts;
        while ((p = std::strstr(p, tok)) != nullptr) {
            const bool left_ok = (p == exts || p[-1] == ' ');
            const bool right_ok = (p[tlen] == '\0' || p[tlen] == ' ');
            if (left_ok && right_ok) return true;
            p += tlen;
        }
        return false;
    };
    const char* ext_all = real_glGetString ? reinterpret_cast<const char*>(real_glGetString(GL_EXTENSIONS)) : nullptr;
    const bool has_mdi = has_ext_token(ext_all, "GL_EXT_multi_draw_indirect");
    const bool has_bi = has_ext_token(ext_all, "GL_EXT_base_instance") ||
                        has_ext_token(ext_all, "GL_ANGLE_base_vertex_base_instance");
    const bool has_angle_md = has_ext_token(ext_all, "GL_ANGLE_multi_draw");
    tl.use_angle_multi_draw_ground = (has_angle_md && real_glMultiDrawArraysANGLE != nullptr);
    // Keep Anim on glMultiDrawArraysIndirectEXT (uses instanced baseInstance cleanly on ANGLE Vulkan);
    // Ground uses GL_ANGLE_multi_draw (glMultiDrawArraysANGLE) with zero GL_DRAW_INDIRECT_BUFFER upload.
    tl.use_angle_multi_draw_anim = false;
    const bool has_anim_draw_api = (has_mdi && has_bi && real_glMultiDrawArraysIndirectEXT != nullptr);
    if (gpu_xform_allowed && g_tex_caps.is_es3 && tl.batch_vao != 0 && tl.batch_bind_vao_fn &&
        has_anim_draw_api &&
        real_glGenVertexArrays && real_glVertexAttribDivisor && real_glCopyBufferSubData) {
        GLuint gvao = 0;
        real_glGenVertexArrays(1, &gvao);
        if (gvao != 0) {
            tl.gpu_vao = gvao;
            if (tl.mega_vbo == 0) real_glGenBuffers(1, &tl.mega_vbo);
            if (tl.gpu_inst_vbo == 0) real_glGenBuffers(1, &tl.gpu_inst_vbo);
            if (tl.gpu_cmd_vbo == 0) real_glGenBuffers(1, &tl.gpu_cmd_vbo);

            const GLuint prev_vao = tl.bound_vao;
            tl.batch_bind_vao_fn(tl.gpu_vao);

            real_glBindBuffer(GL_ARRAY_BUFFER, tl.mega_vbo);
            tl.mega_vbo_cap_verts = MEGA_VBO_INIT_VERTS;
            tl.mega_vbo_used_verts = 0;
            real_glBufferData(GL_ARRAY_BUFFER,
                              static_cast<GLsizeiptr>(tl.mega_vbo_cap_verts) * 16,
                              nullptr, GL_STATIC_DRAW);
            real_glEnableVertexAttribArray(0);
            real_glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 16, reinterpret_cast<const void*>(0));
            real_glVertexAttribDivisor(0, 0);

            real_glBindBuffer(GL_ARRAY_BUFFER, tl.gpu_inst_vbo);
            real_glEnableVertexAttribArray(1);
            real_glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(GpuDrawInstance), reinterpret_cast<const void*>(0));
            real_glVertexAttribDivisor(1, 1);
            real_glEnableVertexAttribArray(2);
            real_glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, sizeof(GpuDrawInstance), reinterpret_cast<const void*>(12));
            real_glVertexAttribDivisor(2, 1);
            real_glEnableVertexAttribArray(3);
            real_glVertexAttribPointer(3, 3, GL_FLOAT, GL_FALSE, sizeof(GpuDrawInstance), reinterpret_cast<const void*>(24));
            real_glVertexAttribDivisor(3, 1);
            real_glEnableVertexAttribArray(4);
            real_glVertexAttribPointer(4, 4, GL_UNSIGNED_BYTE, GL_FALSE, sizeof(GpuDrawInstance), reinterpret_cast<const void*>(36));
            real_glVertexAttribDivisor(4, 1);

            tl.gl_array_buffer = tl.gpu_inst_vbo;
            tl.gl_vbo_known = true;

            // Ground GPU Mega-VBO (20B/vert: vec3 POSITION + vec2 TEXCOORD0)
            GLuint gnd_vao = 0;
            real_glGenVertexArrays(1, &gnd_vao);
            if (gnd_vao != 0) {
                tl.ground_vao = gnd_vao;
                tl.ground_vao_pos_loc = -1;
                tl.ground_vao_uv_loc = -1;
                if (tl.ground_mega_vbo == 0) real_glGenBuffers(1, &tl.ground_mega_vbo);
                real_glBindBuffer(GL_ARRAY_BUFFER, tl.ground_mega_vbo);
                tl.ground_mega_cap_verts = ThreadGLState::GROUND_MEGA_INIT_VERTS;
                tl.ground_mega_used_verts = 0;
                real_glBufferData(GL_ARRAY_BUFFER,
                                  static_cast<GLsizeiptr>(tl.ground_mega_cap_verts) * 20,
                                  nullptr, GL_STATIC_DRAW);
                tl.gl_array_buffer = tl.ground_mega_vbo;
                tl.gl_vbo_known = true;
            }

            tl.batch_bind_vao_fn(prev_vao);
            tl.gl_batch_vao_bound = false;
            tl.gl_bound_internal_vao = 0;
            EnsureGameArrayBufferOnGL();

            tl.gpu_xform_ready = true;
        }
    }

    LogMsg("[DSTBatch] GL resources ready (GL_VERSION=%s, GL_RENDERER=%s, batch_vao=%u[%s], upload=%s, idx32=%d, max_verts=%zu, gpu_xform=%d, angle_md=%d/%d, gnd_en=%d)",
           ver ? ver : "null", ren ? ren : "null", tl.batch_vao, vao_flavor, upload_mode,
           tl.use_uint32_indices ? 1 : 0, tl.max_batch_verts, tl.gpu_xform_ready ? 1 : 0,
           tl.use_angle_multi_draw_anim ? 1 : 0, tl.use_angle_multi_draw_ground ? 1 : 0,
           tl.ground_batch_enabled ? 1 : 0);
}

static void FlushBatch(FlushReason reason);

static bool EnsureMegaVboResident(ShadowBuffer* sb) {
    if (!sb || !tl.gpu_xform_ready || sb->mega_dynamic) return false;
    const size_t total_bytes = sb->data.size();
    if (total_bytes < 16u || (total_bytes & 15u) != 0u) return false;
    const uint32_t n_verts = static_cast<uint32_t>(total_bytes >> 4);
    if (n_verts == 0u || n_verts > MEGA_VBO_MAX_VERTS) return false;

    if (tl.mega_vbo_used_verts + n_verts > tl.mega_vbo_cap_verts) {
        if (tl.mega_vbo_cap_verts < MEGA_VBO_MAX_VERTS) {
            uint32_t new_cap = tl.mega_vbo_cap_verts;
            while (new_cap < tl.mega_vbo_used_verts + n_verts && new_cap < MEGA_VBO_MAX_VERTS) {
                new_cap = std::min(new_cap * 2u, MEGA_VBO_MAX_VERTS);
            }
            if (new_cap >= tl.mega_vbo_used_verts + n_verts) {
                GLuint new_vbo = 0;
                real_glGenBuffers(1, &new_vbo);
                if (new_vbo != 0) {
                    real_glBindBuffer(GL_COPY_WRITE_BUFFER, new_vbo);
                    real_glBufferData(GL_COPY_WRITE_BUFFER,
                                      static_cast<GLsizeiptr>(new_cap) * 16,
                                      nullptr, GL_STATIC_DRAW);
                    if (tl.mega_vbo_used_verts > 0) {
                        real_glBindBuffer(GL_COPY_READ_BUFFER, tl.mega_vbo);
                        real_glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER,
                                                 0, 0, static_cast<GLsizeiptr>(tl.mega_vbo_used_verts) * 16);
                        real_glBindBuffer(GL_COPY_READ_BUFFER, 0);
                    }
                    real_glBindBuffer(GL_COPY_WRITE_BUFFER, 0);

                    const GLuint prev_internal = tl.gl_bound_internal_vao;
                    tl.batch_bind_vao_fn(tl.gpu_vao);
                    real_glBindBuffer(GL_ARRAY_BUFFER, new_vbo);
                    real_glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 16, reinterpret_cast<const void*>(0));
                    tl.gl_array_buffer = new_vbo;
                    tl.gl_vbo_known = true;
                    if (prev_internal == tl.gpu_vao) {
                        tl.gl_batch_vao_bound = true;
                        tl.gl_bound_internal_vao = tl.gpu_vao;
                    } else if (prev_internal == tl.batch_vao) {
                        tl.batch_bind_vao_fn(tl.batch_vao);
                        tl.gl_batch_vao_bound = true;
                        tl.gl_bound_internal_vao = tl.batch_vao;
                    } else {
                        tl.batch_bind_vao_fn(tl.bound_vao);
                        tl.gl_batch_vao_bound = false;
                        tl.gl_bound_internal_vao = 0;
                    }

                    real_glDeleteBuffers(1, &tl.mega_vbo);
                    tl.mega_vbo = new_vbo;
                    tl.mega_vbo_cap_verts = new_cap;
                }
            }
        }
        if (tl.mega_vbo_used_verts + n_verts > tl.mega_vbo_cap_verts) {
            // Ceiling hit after long session: flush any active GPU batch referencing old slots and reset epoch.
            if (tl.batch_active && tl.batch_is_gpu) {
                FlushBatch(FlushReason::Capacity);
            }
            tl.mega_vbo_used_verts = 0;
            if (++tl.mega_vbo_epoch == 0) tl.mega_vbo_epoch = 1;
            if (n_verts > tl.mega_vbo_cap_verts) return false;
        }
    }

    const uint32_t base_v = tl.mega_vbo_used_verts;
    real_glBindBuffer(GL_ARRAY_BUFFER, tl.mega_vbo);
    tl.gl_array_buffer = tl.mega_vbo;
    tl.gl_vbo_known = true;
    real_glBufferSubData(GL_ARRAY_BUFFER,
                         static_cast<GLintptr>(base_v) * 16,
                         static_cast<GLsizeiptr>(n_verts) * 16,
                         sb->data.data());
    tl.mega_vbo_used_verts = base_v + n_verts;

    // Scan raw_u ONCE to record per-VBO and per-32-vertex-chunk sampler bitmask.
    const float* fdata = reinterpret_cast<const float*>(sb->data.data());
    uint8_t whole_mask = 0;
    const uint32_t num_chunks = (n_verts + 31u) >> 5;
    sb->mega_chunk_os_mask.assign(num_chunks, 0u);
    for (uint32_t i = 0; i < n_verts; ++i) {
        const float raw_u = fdata[i * 4 + 2];
        const float sidx = FastSamplerIdx(raw_u);
        const uint8_t bit = (sidx < 0.5f) ? 1u : ((sidx >= 1.5f) ? 4u : 2u);
        whole_mask |= bit;
        sb->mega_chunk_os_mask[i >> 5] |= bit;
    }
    if (whole_mask <= 1u) {
        sb->mega_chunk_os_mask.clear();
    }
    sb->mega_os_mask = whole_mask;
    sb->mega_base_vert = base_v;
    sb->mega_vert_count = n_verts;
    sb->mega_gen = sb->data_gen;
    sb->mega_epoch = tl.mega_vbo_epoch;
    return true;
}

static bool EnsureGroundMegaVboResident(ShadowBuffer* sb, uint32_t src_stride = 0u, uint32_t src_uv_off = 0u,
                                        uint32_t needed_verts = 0u) {
    if (!sb || !tl.gpu_xform_ready || tl.ground_vao == 0 || tl.ground_mega_vbo == 0 || sb->mega_dynamic) {
        return false;
    }
    if (src_stride == 0u) {
        src_stride = sb->ground_mega_src_stride;
        src_uv_off = sb->ground_mega_uv_off;
    }
    if (src_stride < 20u || src_stride > 64u || (src_stride & 3u) != 0u ||
        src_uv_off < 12u || src_uv_off + 8u > src_stride || (src_uv_off & 3u) != 0u) {
        return false;
    }
    const size_t total_bytes = sb->data.size();
    if (total_bytes < src_stride) return false;
    const uint32_t cap_verts = static_cast<uint32_t>(total_bytes / src_stride);
    uint32_t n_verts = (needed_verts > 0u && needed_verts < cap_verts) ? needed_verts : cap_verts;
    if (n_verts == 0u || n_verts > ThreadGLState::GROUND_MEGA_MAX_VERTS) return false;

    if (tl.ground_mega_used_verts + n_verts > tl.ground_mega_cap_verts) {
        if (tl.ground_mega_cap_verts < ThreadGLState::GROUND_MEGA_MAX_VERTS) {
            uint32_t new_cap = tl.ground_mega_cap_verts;
            while (new_cap < tl.ground_mega_used_verts + n_verts && new_cap < ThreadGLState::GROUND_MEGA_MAX_VERTS) {
                new_cap = std::min(new_cap * 2u, ThreadGLState::GROUND_MEGA_MAX_VERTS);
            }
            if (new_cap >= tl.ground_mega_used_verts + n_verts) {
                GLuint new_vbo = 0;
                real_glGenBuffers(1, &new_vbo);
                if (new_vbo != 0) {
                    real_glBindBuffer(GL_COPY_WRITE_BUFFER, new_vbo);
                    real_glBufferData(GL_COPY_WRITE_BUFFER,
                                      static_cast<GLsizeiptr>(new_cap) * 20,
                                      nullptr, GL_STATIC_DRAW);
                    if (tl.ground_mega_used_verts > 0) {
                        real_glBindBuffer(GL_COPY_READ_BUFFER, tl.ground_mega_vbo);
                        real_glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER,
                                                 0, 0, static_cast<GLsizeiptr>(tl.ground_mega_used_verts) * 20);
                        real_glBindBuffer(GL_COPY_READ_BUFFER, 0);
                    }
                    real_glBindBuffer(GL_COPY_WRITE_BUFFER, 0);

                    if (tl.ground_vao_pos_loc >= 0 && tl.ground_vao_uv_loc >= 0) {
                        const GLuint prev_internal = tl.gl_bound_internal_vao;
                        tl.batch_bind_vao_fn(tl.ground_vao);
                        real_glBindBuffer(GL_ARRAY_BUFFER, new_vbo);
                        real_glVertexAttribPointer(static_cast<GLuint>(tl.ground_vao_pos_loc), 3, GL_FLOAT, GL_FALSE, 20, reinterpret_cast<const void*>(0));
                        real_glVertexAttribPointer(static_cast<GLuint>(tl.ground_vao_uv_loc), 2, GL_FLOAT, GL_FALSE, 20, reinterpret_cast<const void*>(12));
                        tl.gl_array_buffer = new_vbo;
                        tl.gl_vbo_known = true;
                        if (prev_internal == tl.ground_vao) {
                            tl.gl_batch_vao_bound = true;
                            tl.gl_bound_internal_vao = tl.ground_vao;
                        } else if (prev_internal == tl.gpu_vao) {
                            tl.batch_bind_vao_fn(tl.gpu_vao);
                            tl.gl_batch_vao_bound = true;
                            tl.gl_bound_internal_vao = tl.gpu_vao;
                        } else if (prev_internal == tl.batch_vao) {
                            tl.batch_bind_vao_fn(tl.batch_vao);
                            tl.gl_batch_vao_bound = true;
                            tl.gl_bound_internal_vao = tl.batch_vao;
                        } else {
                            tl.batch_bind_vao_fn(tl.bound_vao);
                            tl.gl_batch_vao_bound = false;
                            tl.gl_bound_internal_vao = 0;
                        }
                    }

                    real_glDeleteBuffers(1, &tl.ground_mega_vbo);
                    tl.ground_mega_vbo = new_vbo;
                    tl.ground_mega_cap_verts = new_cap;
                }
            }
        }
        if (tl.ground_mega_used_verts + n_verts > tl.ground_mega_cap_verts) {
            if (tl.batch_active && tl.batch_is_ground) {
                FlushBatch(FlushReason::Capacity);
            }
            // Orphan the VBO before resetting offset to 0 so ANGLE/Vulkan never stalls on in-flight GPU reads.
            real_glBindBuffer(GL_ARRAY_BUFFER, tl.ground_mega_vbo);
            tl.gl_array_buffer = tl.ground_mega_vbo;
            tl.gl_vbo_known = true;
            real_glBufferData(GL_ARRAY_BUFFER,
                              static_cast<GLsizeiptr>(tl.ground_mega_cap_verts) * 20,
                              nullptr, GL_STATIC_DRAW);
            tl.ground_mega_used_verts = 0;
            if (++tl.ground_mega_epoch == 0) tl.ground_mega_epoch = 1;
            if (n_verts > tl.ground_mega_cap_verts) return false;
        }
    }

    const uint32_t base_v = tl.ground_mega_used_verts;
    const uint8_t* upload_ptr = sb->data.data();
    const size_t dst_bytes = static_cast<size_t>(n_verts) * 20u;
    if (src_stride != 20u || src_uv_off != 12u) {
        if (tl.ground_compact_scratch.size() < dst_bytes) {
            tl.ground_compact_scratch.resize(dst_bytes);
        }
        const uint8_t* src_p = sb->data.data();
        uint8_t* dst_p = tl.ground_compact_scratch.data();
        if (src_uv_off == 12u) {
            for (uint32_t i = 0; i < n_verts; ++i) {
                std::memcpy(dst_p + static_cast<size_t>(i) * 20u,
                            src_p + static_cast<size_t>(i) * src_stride, 20u);
            }
        } else {
            for (uint32_t i = 0; i < n_verts; ++i) {
                const uint8_t* sv = src_p + static_cast<size_t>(i) * src_stride;
                uint8_t* dv = dst_p + static_cast<size_t>(i) * 20u;
                std::memcpy(dv, sv, 12u);
                std::memcpy(dv + 12u, sv + src_uv_off, 8u);
            }
        }
        upload_ptr = dst_p;
    }
    real_glBindBuffer(GL_ARRAY_BUFFER, tl.ground_mega_vbo);
    tl.gl_array_buffer = tl.ground_mega_vbo;
    tl.gl_vbo_known = true;
    real_glBufferSubData(GL_ARRAY_BUFFER,
                         static_cast<GLintptr>(base_v) * 20,
                         static_cast<GLsizeiptr>(dst_bytes),
                         upload_ptr);
    tl.ground_mega_used_verts = base_v + n_verts;

    sb->ground_mega_base_vert = base_v;
    sb->ground_mega_vert_count = n_verts;
    sb->ground_mega_gen = sb->data_gen;
    sb->ground_mega_epoch = tl.ground_mega_epoch;
    sb->ground_mega_src_stride = src_stride;
    sb->ground_mega_uv_off = src_uv_off;
    return true;
}

static void FlushBatch(FlushReason reason) {
    if (!tl.batch_active) {
        RestoreGameVAOIfNeeded();
        ApplyDeferredStatesToGL();
        SyncProgramToGL();
        return;
    }

    const bool profile_now = tl.profile_this_frame;
    std::chrono::steady_clock::time_point t0;
    if (profile_now) {
        t0 = std::chrono::steady_clock::now();
    }

    const bool is_gpu = tl.batch_is_gpu;
    const bool is_ground = tl.batch_is_ground;
    const size_t n_gpu_draws = tl.gpu_draws_count;
    const size_t n_verts = (is_gpu || is_ground) ? tl.gpu_verts_count : tl.verts_count;
    const size_t n_idx = tl.indices_count;
    const bool all_linear = tl.batch_all_linear_tris;
    const int n_tex = tl.batch_tex_count;
    const int n_mat = tl.batch_mat_count;
    ProgramState* ps = tl.batch_ps;

    tl.batch_active = false;
    tl.batch_all_linear_tris = true;
    tl.batch_is_gpu = false;
    tl.batch_is_ground = false;
    tl.gpu_draws_count = 0;
    tl.gpu_verts_count = 0;
    tl.batch_tex_count = 0;
    tl.batch_mat_count = 0;
    tl.last_mat_version = 0;
    tl.last_mat_slot = -1;
    tl.stats.flush_reasons[static_cast<int>(reason)]++;

    if (is_ground) {
        if (n_gpu_draws == 0 || !ps || ps->orig_prog == 0 || !tl.gpu_xform_ready || tl.ground_vao == 0) {
            RestoreGameVAOIfNeeded();
            ApplyDeferredStatesToGL();
            SyncProgramToGL();
            return;
        }
        EnsureBatchGLResources();
        if (tl.gl_bound_internal_vao != tl.ground_vao) {
            tl.batch_bind_vao_fn(tl.ground_vao);
            tl.gl_batch_vao_bound = true;
            tl.gl_bound_internal_vao = tl.ground_vao;
        }
        if (tl.ground_vao_pos_loc != ps->ground_pos_loc || tl.ground_vao_uv_loc != ps->ground_uv_loc) {
            if (tl.ground_vao_pos_loc >= 0) real_glDisableVertexAttribArray(static_cast<GLuint>(tl.ground_vao_pos_loc));
            if (tl.ground_vao_uv_loc >= 0) real_glDisableVertexAttribArray(static_cast<GLuint>(tl.ground_vao_uv_loc));
            real_glBindBuffer(GL_ARRAY_BUFFER, tl.ground_mega_vbo);
            tl.gl_array_buffer = tl.ground_mega_vbo;
            tl.gl_vbo_known = true;
            real_glEnableVertexAttribArray(static_cast<GLuint>(ps->ground_pos_loc));
            real_glVertexAttribPointer(static_cast<GLuint>(ps->ground_pos_loc), 3, GL_FLOAT, GL_FALSE, 20, reinterpret_cast<const void*>(0));
            real_glVertexAttribDivisor(static_cast<GLuint>(ps->ground_pos_loc), 0);
            real_glEnableVertexAttribArray(static_cast<GLuint>(ps->ground_uv_loc));
            real_glVertexAttribPointer(static_cast<GLuint>(ps->ground_uv_loc), 2, GL_FLOAT, GL_FALSE, 20, reinterpret_cast<const void*>(12));
            real_glVertexAttribDivisor(static_cast<GLuint>(ps->ground_uv_loc), 0);
            tl.ground_vao_pos_loc = ps->ground_pos_loc;
            tl.ground_vao_uv_loc = ps->ground_uv_loc;
        }
        if (!tl.gl_prog_synced || tl.gl_program != ps->orig_prog) {
            real_glUseProgram(ps->orig_prog);
            tl.gl_program = ps->orig_prog;
            tl.gl_prog_synced = true;
        }
        if (tl.use_angle_multi_draw_ground) {
            real_glMultiDrawArraysANGLE(GL_TRIANGLES,
                                        tl.gpu_firsts.data(),
                                        tl.gpu_counts.data(),
                                        static_cast<GLsizei>(n_gpu_draws));
        } else {
            real_glBindBuffer(GL_DRAW_INDIRECT_BUFFER, tl.gpu_cmd_vbo);
            real_glBufferData(GL_DRAW_INDIRECT_BUFFER,
                              static_cast<GLsizeiptr>(n_gpu_draws * sizeof(DrawArraysIndirectCmd)),
                              tl.gpu_cmds.data(), GL_STREAM_DRAW);
            real_glMultiDrawArraysIndirectEXT(GL_TRIANGLES, nullptr, static_cast<GLsizei>(n_gpu_draws), 0);
            real_glBindBuffer(GL_DRAW_INDIRECT_BUFFER, 0);
        }
        tl.stats.ground_batches_out++;
        if (reason != FlushReason::KeyTex && reason != FlushReason::Capacity) {
            RestoreGameVAOIfNeeded();
        }
        ApplyDeferredStatesToGL();
        SyncProgramToGL();
        if (profile_now) {
            auto t1 = std::chrono::steady_clock::now();
            tl.stats.flush_cpu_ns += static_cast<uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count());
        }
        return;
    }

    const GLuint active_prog = (ps != nullptr) ? (is_gpu ? ps->gpu_prog.prog : ps->batch_prog) : 0;
    if ((is_gpu ? (n_gpu_draws == 0) : (n_verts == 0 || (!all_linear && n_idx == 0))) || !ps || active_prog == 0) {
        tl.verts_count = 0;
        tl.indices_count = 0;
        RestoreGameVAOIfNeeded();
        ApplyDeferredStatesToGL();
        SyncProgramToGL();
        return;
    }

    GLuint orig_vao = tl.bound_vao;
    GLuint orig_vbo = tl.bound_vbo;
    if (!tl.vbo_synced && real_glGetIntegerv) {
        GLint cur_vbo = 0;
        real_glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &cur_vbo);
        if (cur_vbo >= 0) {
            orig_vbo = static_cast<GLuint>(cur_vbo);
            tl.bound_vbo = orig_vbo;
            tl.vbo_synced = true;
            tl.gl_array_buffer = orig_vbo;
            tl.gl_vbo_known = true;
        }
    }
    GLuint orig_ibo = tl.bound_ibo;
    if (!tl.ibo_synced && orig_vao == 0 && real_glGetIntegerv) {
        GLint cur_ibo = 0;
        real_glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING, &cur_ibo);
        if (cur_ibo >= 0) {
            orig_ibo = static_cast<GLuint>(cur_ibo);
            tl.bound_ibo = orig_ibo;
            tl.ibo_synced = true;
            tl.vao0.elem_buffer = orig_ibo;
            tl.vao0.elem_synced = true;
        }
    }

    EnsureBatchGLResources();

    const GLuint target_internal_vao = is_gpu ? tl.gpu_vao : tl.batch_vao;
    const bool was_target_vao_bound = (target_internal_vao != 0 && tl.gl_bound_internal_vao == target_internal_vao);
    if (target_internal_vao != 0) {
        if (!was_target_vao_bound) {
            tl.batch_bind_vao_fn(target_internal_vao);
            tl.gl_batch_vao_bound = true;
            tl.gl_bound_internal_vao = target_internal_vao;
        }
    } else if (orig_vao != 0 && real_glBindVertexArray) {
        real_glBindVertexArray(0);
    }

    if (is_gpu) {
        if (!tl.gl_vbo_known || tl.gl_array_buffer != tl.gpu_inst_vbo) {
            real_glBindBuffer(GL_ARRAY_BUFFER, tl.gpu_inst_vbo);
            tl.gl_array_buffer = tl.gpu_inst_vbo;
            tl.gl_vbo_known = true;
        }
        real_glBufferData(GL_ARRAY_BUFFER,
                          static_cast<GLsizeiptr>(n_gpu_draws * sizeof(GpuDrawInstance)),
                          tl.gpu_insts.data(), GL_STREAM_DRAW);
        if (!tl.use_angle_multi_draw_anim) {
            real_glBindBuffer(GL_DRAW_INDIRECT_BUFFER, tl.gpu_cmd_vbo);
            real_glBufferData(GL_DRAW_INDIRECT_BUFFER,
                              static_cast<GLsizeiptr>(n_gpu_draws * sizeof(DrawArraysIndirectCmd)),
                              tl.gpu_cmds.data(), GL_STREAM_DRAW);
        }
    } else {
        const size_t vbytes = n_verts * sizeof(BatchVertex);
        const size_t elem_bytes = tl.use_uint32_indices ? sizeof(uint32_t) : sizeof(uint16_t);
        const size_t ibytes = all_linear ? 0u : (n_idx * elem_bytes);
        const void* idx_upload_ptr = nullptr;
        if (!all_linear) {
            if (tl.use_uint32_indices) {
                idx_upload_ptr = tl.indices.data();
            } else {
                if (tl.indices16_fallback.size() < n_idx) {
                    tl.indices16_fallback.resize(tl.max_batch_indices);
                }
                const uint32_t* src32 = tl.indices.data();
                uint16_t* dst16 = tl.indices16_fallback.data();
                for (size_t i = 0; i < n_idx; ++i) {
                    dst16[i] = static_cast<uint16_t>(src32[i]);
                }
                idx_upload_ptr = dst16;
            }
        }

        if (!tl.gl_vbo_known || tl.gl_array_buffer != tl.batch_vbo) {
            real_glBindBuffer(GL_ARRAY_BUFFER, tl.batch_vbo);
            tl.gl_array_buffer = tl.batch_vbo;
            tl.gl_vbo_known = true;
        }
        if (!all_linear && (tl.batch_vao == 0 || !was_target_vao_bound)) {
            real_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, tl.batch_ibo);
        }

        if (tl.use_dynamic_subdata) {
            if (vbytes > tl.batch_vbo_cap) {
                const size_t new_cap = std::min(
                    tl.max_batch_verts * sizeof(BatchVertex),
                    std::max(vbytes, std::max<size_t>(tl.batch_vbo_cap * 2u, 256u * 1024u)));
                real_glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(new_cap), nullptr, GL_DYNAMIC_DRAW);
                tl.batch_vbo_cap = new_cap;
            }
            real_glBufferSubData(GL_ARRAY_BUFFER, 0, static_cast<GLsizeiptr>(vbytes), tl.verts.data());

            if (!all_linear) {
                if (ibytes > tl.batch_ibo_cap) {
                    const size_t new_cap = std::min(
                        tl.max_batch_indices * elem_bytes,
                        std::max(ibytes, std::max<size_t>(tl.batch_ibo_cap * 2u, 64u * 1024u)));
                    real_glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(new_cap), nullptr, GL_DYNAMIC_DRAW);
                    tl.batch_ibo_cap = new_cap;
                }
                real_glBufferSubData(GL_ELEMENT_ARRAY_BUFFER, 0, static_cast<GLsizeiptr>(ibytes), idx_upload_ptr);
            }
        } else {
            real_glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(vbytes), tl.verts.data(), GL_STREAM_DRAW);
            if (!all_linear) {
                real_glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(ibytes), idx_upload_ptr, GL_STREAM_DRAW);
            }
        }
    }

    if (!tl.gl_prog_synced || tl.gl_program != active_prog) {
        real_glUseProgram(active_prog);
        tl.gl_program = active_prog;
        tl.gl_prog_synced = true;
    }

    const GLint u_batch_pv = is_gpu ? ps->gpu_prog.b_batch_pv : ps->b_batch_pv;
    const GLint* u_sampler = is_gpu ? ps->gpu_prog.b_sampler : ps->b_sampler;
    const GLint* u_batch_tex = is_gpu ? ps->gpu_prog.b_batch_tex : ps->b_batch_tex;
    const GLint u_atlas_arr = is_gpu ? ps->gpu_prog.b_atlas_arr : ps->b_atlas_arr;
    const GLint u_colour_xform = is_gpu ? ps->gpu_prog.b_colour_xform : ps->b_colour_xform;
    const GLint u_params = is_gpu ? ps->gpu_prog.b_params : ps->b_params;
    const GLint u_batch_params = is_gpu ? ps->gpu_prog.b_batch_params : ps->b_batch_params;
    const GLint u_batch_colour_xform = is_gpu ? ps->gpu_prog.b_batch_colour_xform : ps->b_batch_colour_xform;
    const GLint u_float_params = is_gpu ? ps->gpu_prog.b_float_params : ps->b_float_params;
    const GLint u_lightmap_extents = is_gpu ? ps->gpu_prog.b_lightmap_extents : ps->b_lightmap_extents;
    const GLint u_ocean_extents = is_gpu ? ps->gpu_prog.b_ocean_extents : ps->b_ocean_extents;
    const GLint u_ocean_blend = is_gpu ? ps->gpu_prog.b_ocean_blend : ps->b_ocean_blend;
    const GLint u_timeparams = is_gpu ? ps->gpu_prog.b_timeparams : ps->b_timeparams;
    const GLint u_cameraright = is_gpu ? ps->gpu_prog.b_cameraright : ps->b_cameraright;

    bool& tex_uniforms_bound = is_gpu ? ps->gpu_prog.tex_uniforms_bound : ps->batch_tex_uniforms_bound;
    bool& uniforms_synced = is_gpu ? ps->gpu_prog.uniforms_synced : ps->batch_uniforms_synced;
    BatchKey& last = is_gpu ? ps->gpu_prog.last_batch_key : ps->last_batch_key;
    int& last_mat_params_cnt = is_gpu ? ps->gpu_prog.last_mat_params_cnt : ps->last_batch_mat_params_cnt;
    int& last_mat_cxform_cnt = is_gpu ? ps->gpu_prog.last_mat_cxform_cnt : ps->last_batch_mat_cxform_cnt;
    float* last_mat_params = is_gpu ? ps->gpu_prog.last_mat_params : ps->last_batch_mat_params;
    float* last_mat_cxform = is_gpu ? ps->gpu_prog.last_mat_colour_xform : ps->last_batch_mat_colour_xform;

    const bool force_u = !uniforms_synced;
    const BatchKey& cur = tl.batch_key;

    if (u_batch_pv >= 0 && (force_u || memcmp(last.batch_pv, cur.batch_pv, sizeof(cur.batch_pv)) != 0)) {
        real_glUniformMatrix4fv(u_batch_pv, 1, GL_FALSE, cur.batch_pv);
        memcpy(last.batch_pv, cur.batch_pv, sizeof(cur.batch_pv));
    }

    struct SavedTexRestore {
        int unit;
        GLuint prev_tex;
    };
    SavedTexRestore tex_restores[12];
    int num_tex_restores = 0;
    bool changed_active = false;

    auto bind_unit_tmp = [&](int unit, GLuint desired_tex) {
        if (unit < 0 || unit >= kMaxTrackedTexUnits) return;
        if (tl.bound_tex_2d[unit] != desired_tex) {
            if (num_tex_restores < 12) {
                tex_restores[num_tex_restores++] = SavedTexRestore{unit, tl.bound_tex_2d[unit]};
            }
            real_glActiveTexture(GL_TEXTURE0 + unit);
            real_glBindTexture(GL_TEXTURE_2D, desired_tex);
            changed_active = true;
        }
    };

    if (ps->multi_tex_slots > 0) {
        if (!tex_uniforms_bound) {
            for (int i = 0; i < ps->multi_tex_slots; ++i) {
                if (u_batch_tex[i] >= 0) {
                    real_glUniform1i(u_batch_tex[i], g_tex_caps.unit_order[i]);
                }
            }
            if (u_atlas_arr >= 0 && g_tex_caps.dedicated_array_unit >= 6) {
                real_glUniform1i(u_atlas_arr, g_tex_caps.dedicated_array_unit);
            }
            tex_uniforms_bound = true;
        }
        if (u_sampler[3] >= 0) {
            if (force_u || last.sampler_units[3] != cur.sampler_units[3]) {
                real_glUniform1i(u_sampler[3], cur.sampler_units[3]);
                last.sampler_units[3] = cur.sampler_units[3];
            }
            bind_unit_tmp(cur.sampler_units[3], cur.textures[3]);
        }
        if (u_sampler[4] >= 0) {
            if (force_u || last.sampler_units[4] != cur.sampler_units[4]) {
                real_glUniform1i(u_sampler[4], cur.sampler_units[4]);
                last.sampler_units[4] = cur.sampler_units[4];
            }
            bind_unit_tmp(cur.sampler_units[4], cur.textures[4]);
        }
        for (int i = 0; i < n_tex; ++i) {
            const int unit = g_tex_caps.unit_order[i];
            if (unit >= 6) {
                const int d = unit - 6;
                if (tl.batch_unit_tex[d] != tl.batch_tex_slots[i]) {
                    real_glActiveTexture(GL_TEXTURE0 + unit);
                    real_glBindTexture(GL_TEXTURE_2D, tl.batch_tex_slots[i]);
                    tl.batch_unit_tex[d] = tl.batch_tex_slots[i];
                    changed_active = true;
                }
            } else {
                bind_unit_tmp(unit, tl.batch_tex_slots[i]);
            }
        }
        const GLuint dummy_2d = (n_tex > 0) ? tl.batch_tex_slots[0] : tl.bound_tex_2d[0];
        if (dummy_2d != 0) {
            for (int i = n_tex; i < ps->multi_tex_slots; ++i) {
                const int unit = g_tex_caps.unit_order[i];
                if (unit >= 6) {
                    const int d = unit - 6;
                    if (tl.batch_unit_tex[d] == 0) {
                        real_glActiveTexture(GL_TEXTURE0 + unit);
                        real_glBindTexture(GL_TEXTURE_2D, dummy_2d);
                        tl.batch_unit_tex[d] = dummy_2d;
                        changed_active = true;
                    }
                } else if (tl.bound_tex_2d[unit] == 0) {
                    bind_unit_tmp(unit, dummy_2d);
                }
            }
        }
        tl.stats.total_batch_tex_slots += static_cast<uint64_t>(n_tex);
    } else {
        for (int i = 0; i < 6; ++i) {
            if (u_sampler[i] >= 0) {
                if (force_u || last.sampler_units[i] != cur.sampler_units[i]) {
                    real_glUniform1i(u_sampler[i], cur.sampler_units[i]);
                    last.sampler_units[i] = cur.sampler_units[i];
                }
                bind_unit_tmp(cur.sampler_units[i], cur.textures[i]);
            }
        }
    }

    if (ps->multi_mat_slots > 0) {
        if (n_mat > 0) {
            const size_t pbytes = static_cast<size_t>(n_mat) * 3 * sizeof(float);
            if (u_batch_params >= 0 &&
                (force_u || last_mat_params_cnt < n_mat ||
                 memcmp(last_mat_params, tl.batch_mat_params, pbytes) != 0)) {
                real_glUniform3fv(u_batch_params, n_mat, tl.batch_mat_params);
                memcpy(last_mat_params, tl.batch_mat_params, pbytes);
                last_mat_params_cnt = n_mat;
            }
            const size_t cbytes = static_cast<size_t>(n_mat) * 16 * sizeof(float);
            if (u_batch_colour_xform >= 0 &&
                (force_u || last_mat_cxform_cnt < n_mat ||
                 memcmp(last_mat_cxform, tl.batch_mat_colour_xform, cbytes) != 0)) {
                real_glUniformMatrix4fv(u_batch_colour_xform, n_mat, GL_FALSE, tl.batch_mat_colour_xform);
                memcpy(last_mat_cxform, tl.batch_mat_colour_xform, cbytes);
                last_mat_cxform_cnt = n_mat;
            }
            tl.stats.total_batch_mat_slots += static_cast<uint64_t>(n_mat);
        }
    } else {
        if (u_colour_xform >= 0 && (force_u || memcmp(last.colour_xform, cur.colour_xform, sizeof(cur.colour_xform)) != 0)) {
            real_glUniformMatrix4fv(u_colour_xform, 1, GL_FALSE, cur.colour_xform);
            memcpy(last.colour_xform, cur.colour_xform, sizeof(cur.colour_xform));
        }
        if (u_params >= 0 && (force_u || memcmp(last.params, cur.params, sizeof(cur.params)) != 0)) {
            real_glUniform3fv(u_params, 1, cur.params);
            memcpy(last.params, cur.params, sizeof(cur.params));
        }
    }
    if (u_float_params >= 0 && (force_u || memcmp(last.float_params, cur.float_params, sizeof(cur.float_params)) != 0)) {
        real_glUniform3fv(u_float_params, 1, cur.float_params);
        memcpy(last.float_params, cur.float_params, sizeof(cur.float_params));
    }
    if (u_lightmap_extents >= 0 && (force_u || memcmp(last.lightmap_extents, cur.lightmap_extents, sizeof(cur.lightmap_extents)) != 0)) {
        real_glUniform4fv(u_lightmap_extents, 1, cur.lightmap_extents);
        memcpy(last.lightmap_extents, cur.lightmap_extents, sizeof(cur.lightmap_extents));
    }
    if (u_ocean_extents >= 0 && (force_u || memcmp(last.ocean_extents, cur.ocean_extents, sizeof(cur.ocean_extents)) != 0)) {
        real_glUniform4fv(u_ocean_extents, 1, cur.ocean_extents);
        memcpy(last.ocean_extents, cur.ocean_extents, sizeof(cur.ocean_extents));
    }
    if (u_ocean_blend >= 0 && (force_u || memcmp(last.ocean_blend, cur.ocean_blend, sizeof(cur.ocean_blend)) != 0)) {
        real_glUniform4fv(u_ocean_blend, 1, cur.ocean_blend);
        memcpy(last.ocean_blend, cur.ocean_blend, sizeof(cur.ocean_blend));
    }
    if (u_timeparams >= 0 && (force_u || memcmp(last.timeparams, cur.timeparams, sizeof(cur.timeparams)) != 0)) {
        real_glUniform4fv(u_timeparams, 1, cur.timeparams);
        memcpy(last.timeparams, cur.timeparams, sizeof(cur.timeparams));
    }
    if (u_cameraright >= 0 && (force_u || memcmp(last.cameraright, cur.cameraright, sizeof(cur.cameraright)) != 0)) {
        real_glUniform3fv(u_cameraright, 1, cur.cameraright);
        memcpy(last.cameraright, cur.cameraright, sizeof(cur.cameraright));
    }
    uniforms_synced = true;

    if (is_gpu) {
        if (tl.use_angle_multi_draw_anim) {
            real_glMultiDrawArraysInstancedBaseInstanceANGLE(
                GL_TRIANGLES,
                tl.gpu_firsts.data(),
                tl.gpu_counts.data(),
                tl.gpu_inst_counts.data(),
                tl.gpu_base_insts.data(),
                static_cast<GLsizei>(n_gpu_draws));
        } else {
            real_glMultiDrawArraysIndirectEXT(GL_TRIANGLES, nullptr, static_cast<GLsizei>(n_gpu_draws), 0);
            real_glBindBuffer(GL_DRAW_INDIRECT_BUFFER, 0);
        }
        tl.stats.gpu_batches_out++;
    } else {
        const GLenum draw_idx_type = tl.use_uint32_indices ? GL_UNSIGNED_INT : GL_UNSIGNED_SHORT;
        if (tl.batch_vao != 0) {
            if (all_linear) {
                real_glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(n_verts));
            } else {
                real_glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(n_idx), draw_idx_type, nullptr);
            }
        } else {
            real_glEnableVertexAttribArray(0);
            real_glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(BatchVertex), reinterpret_cast<const void*>(0));
            real_glEnableVertexAttribArray(1);
            real_glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(BatchVertex), reinterpret_cast<const void*>(sizeof(float) * 3));
            real_glEnableVertexAttribArray(2);
            real_glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_FALSE, sizeof(BatchVertex), reinterpret_cast<const void*>(sizeof(float) * 5));
            if (all_linear) {
                real_glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(n_verts));
            } else {
                real_glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(n_idx), draw_idx_type, nullptr);
            }
        }
        if (all_linear) {
            tl.stats.linear_batches_out++;
        }
    }

    tl.stats.pig_batches_out++;
    tl.stats.pig_verts_out += n_verts;

    for (int r = num_tex_restores - 1; r >= 0; --r) {
        real_glActiveTexture(GL_TEXTURE0 + tex_restores[r].unit);
        real_glBindTexture(GL_TEXTURE_2D, tex_restores[r].prev_tex);
        changed_active = true;
    }
    if (changed_active) {
        real_glActiveTexture(GL_TEXTURE0 + tl.active_tex_unit);
    }

    const bool stay_in_batch_mode =
        (tl.batch_vao != 0) &&
        (reason == FlushReason::KeyProg ||
         reason == FlushReason::KeyTex ||
         reason == FlushReason::KeyPV ||
         reason == FlushReason::KeyColour ||
         reason == FlushReason::KeyParams ||
         reason == FlushReason::Capacity);

    if (!stay_in_batch_mode) {
        if (tl.batch_vao != 0) {
            RestoreGameVAOIfNeeded();
        } else {
            VAOState& vao0 = tl.vao0;
            for (GLuint idx = 0; idx < 3; ++idx) {
                AttribDesc& a = vao0.attribs[idx];
                if (a.enabled && a.ptr_synced && a.size > 0) {
                    real_glEnableVertexAttribArray(idx);
                    real_glBindBuffer(GL_ARRAY_BUFFER, a.vbo);
                    real_glVertexAttribPointer(idx, a.size, a.type, a.normalized, a.stride, a.ptr);
                } else {
                    if (a.enabled) {
                        real_glEnableVertexAttribArray(idx);
                    } else {
                        real_glDisableVertexAttribArray(idx);
                    }
                    a.ptr_synced = false;
                }
            }
            real_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, vao0.elem_buffer);

            if (orig_vao != 0 && real_glBindVertexArray) {
                real_glBindVertexArray(orig_vao);
            }
            tl.vao_synced = true;
            tl.bound_vao = orig_vao;

            real_glBindBuffer(GL_ARRAY_BUFFER, orig_vbo);
            tl.vbo_synced = true;
            tl.bound_vbo = orig_vbo;
            tl.gl_array_buffer = orig_vbo;
            tl.gl_vbo_known = true;

            if (orig_vao == 0) {
                real_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, orig_ibo);
                tl.ibo_synced = true;
                tl.bound_ibo = orig_ibo;
            }
        }
        ApplyDeferredStatesToGL();
        SyncProgramToGL();
    } else {
        ApplyDeferredStatesToGL();
    }

    tl.verts_count = 0;
    tl.indices_count = 0;

    if (profile_now) {
        auto t1 = std::chrono::steady_clock::now();
        tl.stats.flush_cpu_ns += static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count());
    }
}

static inline const uint8_t* GetBufferReadPtr(GLuint buf_id, const void* ptr_or_off, size_t min_bytes) {
    if (buf_id == 0) {
        return static_cast<const uint8_t*>(ptr_or_off);
    }
    ShadowBuffer* sb = FindShadowBufferFast(buf_id);
    if (!sb) return nullptr;
    uintptr_t off = reinterpret_cast<uintptr_t>(ptr_or_off);
    if (off + min_bytes > sb->data.size()) return nullptr;
    return sb->data.data() + off;
}

static FlushReason ClassifyKeyDiff(const BatchKey& a, const BatchKey& b) {
    if (a.orig_prog != b.orig_prog) return FlushReason::KeyProg;
    if (memcmp(a.sampler_units, b.sampler_units, sizeof(a.sampler_units)) != 0) return FlushReason::KeyTex;
    if (memcmp(a.textures, b.textures, sizeof(a.textures)) != 0) return FlushReason::KeyTex;
    if (memcmp(a.batch_pv, b.batch_pv, sizeof(a.batch_pv)) != 0) return FlushReason::KeyPV;
    if (memcmp(a.colour_xform, b.colour_xform, sizeof(a.colour_xform)) != 0) return FlushReason::KeyColour;
    return FlushReason::KeyParams;
}

static inline const float* EnsureCachedPV(ProgramState* ps) {
    if (!ps->pv_cache_valid) {
        Mat4Mul(ps->matrix_p, ps->matrix_v, ps->cached_mul_pv);
        ps->pv_cache_valid = true;
    }
    return ps->cached_mul_pv;
}

static inline int ComputeEffectiveMaxTexSlots(const ProgramState* ps) {
    int max_slots = ps->multi_tex_slots;
    if (max_slots > g_tex_caps.dedicated_slots) {
        const int u3 = ps->sampler_unit[3];
        const int u4 = ps->sampler_unit[4];
        const bool u3_conflict = (ps->b_sampler[3] >= 0) && (u3 == 0 || u3 == 1 || u3 == 2 || u3 == 5);
        const bool u4_conflict = (ps->b_sampler[4] >= 0) && (u4 == 0 || u4 == 1 || u4 == 2 || u4 == 5);
        if (u3_conflict || u4_conflict) {
            max_slots = g_tex_caps.dedicated_slots;
        }
    }
    return max_slots;
}

static inline void FillBatchKey(BatchKey& key, ProgramState* ps, bool is_skinned) {
    key = BatchKey{};
    key.orig_prog = ps->orig_prog;
    memcpy(key.sampler_units, ps->sampler_unit, sizeof(key.sampler_units));
    if (ps->multi_tex_slots > 0) {
        if (ps->b_sampler[3] >= 0) {
            const int u = ps->sampler_unit[3];
            key.textures[3] = (u >= 0 && u < kMaxTrackedTexUnits) ? tl.bound_tex_2d[u] : 0;
        }
        if (ps->b_sampler[4] >= 0) {
            const int u = ps->sampler_unit[4];
            key.textures[4] = (u >= 0 && u < kMaxTrackedTexUnits) ? tl.bound_tex_2d[u] : 0;
        }
    } else {
        for (int i = 0; i < 6; ++i) {
            const int u = ps->sampler_unit[i];
            key.textures[i] = (u >= 0 && u < kMaxTrackedTexUnits) ? tl.bound_tex_2d[u] : 0;
        }
    }
    if (is_skinned) {
        memcpy(key.batch_pv, ps->pv, sizeof(key.batch_pv));
    } else {
        if (!ps->pv_cache_valid) {
            Mat4Mul(ps->matrix_p, ps->matrix_v, ps->cached_mul_pv);
            ps->pv_cache_valid = true;
        }
        memcpy(key.batch_pv, ps->cached_mul_pv, sizeof(key.batch_pv));
    }
    if (ps->multi_mat_slots == 0) {
        memcpy(key.colour_xform, ps->colour_xform, sizeof(key.colour_xform));
        memcpy(key.params, ps->params, sizeof(key.params));
    }
    memcpy(key.float_params, ps->float_params, sizeof(key.float_params));
    memcpy(key.lightmap_extents, ps->lightmap_extents, sizeof(key.lightmap_extents));
    memcpy(key.ocean_extents, ps->ocean_extents, sizeof(key.ocean_extents));
    memcpy(key.ocean_blend, ps->ocean_blend, sizeof(key.ocean_blend));
    memcpy(key.timeparams, ps->timeparams, sizeof(key.timeparams));
    memcpy(key.cameraright, ps->cameraright, sizeof(key.cameraright));
}

static inline uint32_t ReadSrcIdx(bool is_indexed, GLint first, size_t elem_size, const uint8_t* raw_idx, GLsizei i) {
    if (!is_indexed) return static_cast<uint32_t>(first + i);
    if (elem_size == 2) {
        uint16_t s;
        memcpy(&s, raw_idx + i * 2, 2);
        return s;
    }
    if (elem_size == 4) {
        uint32_t v;
        memcpy(&v, raw_idx + i * 4, 4);
        return v;
    }
    return raw_idx[i];
}

#if defined(_MSC_VER)
#define DST_FORCEINLINE __forceinline
#define DST_NOINLINE __declspec(noinline)
#elif defined(__GNUC__) || defined(__clang__)
#define DST_FORCEINLINE inline __attribute__((always_inline))
#define DST_NOINLINE __attribute__((noinline))
#else
#define DST_FORCEINLINE inline
#define DST_NOINLINE
#endif

struct DrawAtlasSlot {
    const AtlasUvRemap* uv = nullptr;
    GLuint eff_tex = 0;
    uint8_t layer = 0;
    bool use_array = false;
};

static DST_NOINLINE int ResolveTexSlotDirectSlow(GLuint tex, int max_slots, bool& tex_overflow) {
    if (tex < kFastTexSlots) {
        const uint32_t stamp = tl.tex_slot_stamp[tex];
        if ((stamp >> 8) == tl.batch_tex_gen) {
            return static_cast<int>(stamp & 0xFFu);
        }
    } else {
        for (int k = 0; k < tl.batch_tex_count; ++k) {
            if (tl.batch_tex_slots[k] == tex) {
                return k;
            }
        }
    }
    if (tl.batch_tex_count < max_slots) {
        const int slot_idx = tl.batch_tex_count++;
        tl.batch_tex_slots[slot_idx] = tex;
        if (tex < kFastTexSlots) {
            tl.tex_slot_stamp[tex] = (tl.batch_tex_gen << 8) | static_cast<uint32_t>(slot_idx);
        }
        return slot_idx;
    }
    tex_overflow = true;
    return 0;
}

static DST_NOINLINE void NoteAtlasMissSlow(BatchMode bmode, GLuint t) {
    if (t == 0) return;
    if (bmode == BatchMode::Dxt5Atlas) {
        tl.dxt5_atlas.NoteCandidate(t);
    } else if (bmode == BatchMode::RtAtlas) {
        tl.rt_atlas.NoteCandidate(t, tl.stats.frames);
    }
}

static DST_FORCEINLINE int ResolveTexSlot(const GLuint draw_tex[3], int os, int max_slots, int local_slot[3], bool& tex_overflow) {
    int slot_idx = local_slot[os];
    if (slot_idx >= 0) return slot_idx;
    slot_idx = ResolveTexSlotDirectSlow(draw_tex[os], max_slots, tex_overflow);
    if (!tex_overflow) {
        local_slot[os] = slot_idx;
    }
    return slot_idx;
}

template <bool UseAtlas>
static DST_FORCEINLINE uint8_t ResolveTexAndUVT(const GLuint draw_tex[3], const DrawAtlasSlot atlas_slots[3],
                                                BatchMode bmode, int os, int max_slots,
                                                int local_slot[3], int local_atlas_slot[3], bool noted_os[3],
                                                float& io_u, float& io_v, uint8_t& out_layer,
                                                uint64_t& draw_hits, uint64_t& draw_misses,
                                                bool& tex_overflow) {
    out_layer = 0;
    if (!UseAtlas) {
        return static_cast<uint8_t>(ResolveTexSlot(draw_tex, os, max_slots, local_slot, tex_overflow));
    }

    const DrawAtlasSlot& as = atlas_slots[os];
    if (as.uv != nullptr) {
        if (io_u >= -0.001f && io_u <= 1.001f && io_v >= -0.001f && io_v <= 1.001f) {
            const AtlasUvRemap& ar = *as.uv;
            const float cu = (io_u < ar.min_u) ? ar.min_u : ((io_u > ar.max_u) ? ar.max_u : io_u);
            const float cv = (io_v < ar.min_v) ? ar.min_v : ((io_v > ar.max_v) ? ar.max_v : io_v);
            io_u = ar.u0 + cu * ar.du;
            io_v = ar.v0 + cv * ar.dv;
            draw_hits++;
            if (as.use_array) {
                out_layer = as.layer;
                return kArrayAtlasSlotSentinel;
            }
            int slot_idx = local_atlas_slot[os];
            if (slot_idx >= 0) return static_cast<uint8_t>(slot_idx);
            slot_idx = ResolveTexSlotDirectSlow(as.eff_tex, max_slots, tex_overflow);
            if (!tex_overflow) {
                local_atlas_slot[os] = slot_idx;
            }
            return static_cast<uint8_t>(slot_idx);
        }
    } else if (!noted_os[os]) {
        noted_os[os] = true;
        NoteAtlasMissSlow(bmode, draw_tex[os]);
    }

    draw_misses++;
    return static_cast<uint8_t>(ResolveTexSlot(draw_tex, os, max_slots, local_slot, tex_overflow));
}

static DST_FORCEINLINE uint8_t ResolveTexAndUV(const GLuint draw_tex[3], const DrawAtlasSlot atlas_slots[3],
                                               bool use_atlas, BatchMode bmode, int os, int max_slots,
                                               int local_slot[3], int local_atlas_slot[3], bool noted_os[3],
                                               float& io_u, float& io_v, uint8_t& out_layer,
                                               uint64_t& draw_hits, uint64_t& draw_misses,
                                               bool& tex_overflow) {
    if (use_atlas) {
        return ResolveTexAndUVT<true>(draw_tex, atlas_slots, bmode, os, max_slots,
                                      local_slot, local_atlas_slot, noted_os, io_u, io_v, out_layer,
                                      draw_hits, draw_misses, tex_overflow);
    }
    return ResolveTexAndUVT<false>(draw_tex, atlas_slots, bmode, os, max_slots,
                                   local_slot, local_atlas_slot, noted_os, io_u, io_v, out_layer,
                                   draw_hits, draw_misses, tex_overflow);
}

static DST_NOINLINE RemapSlot* GrowRemapTableSlow(uint32_t src_v, size_t& out_sz) {
    size_t new_sz = tl.remap.size() * 2;
    if (new_sz == 0) new_sz = 1024;
    while (new_sz <= src_v) new_sz *= 2;
    tl.remap.resize(new_sz);
    out_sz = new_sz;
    return tl.remap.data();
}

template <bool UseAtlas, bool IsTriStrip>
static void PackIndexed16NonSkinned(
    const uint16_t* idx16, GLsizei count,
    const uint8_t* raw_verts_base, size_t vbo_avail_bytes, size_t stride,
    const float* mw, bool triple, int max_slots, BatchMode bmode, uint8_t out_m_u8,
    const GLuint draw_tex[3], const DrawAtlasSlot atlas_slots[3],
    int local_slot[3], int local_atlas_slot[3], bool noted_os[3],
    uint32_t cur_gen, BatchVertex* v_base, uint32_t* i_base,
    size_t& v_cnt, size_t& i_cnt,
    uint64_t& draw_atlas_hits, uint64_t& draw_atlas_misses, bool& tex_overflow) {

#if DST_BATCH_SSE2
    const __m128 col0 = _mm_setr_ps(mw[0], mw[1], mw[2], 0.0f);
    const __m128 col1 = _mm_setr_ps(mw[4], mw[5], mw[6], 0.0f);
    const __m128 col3 = _mm_setr_ps(mw[12], mw[13], mw[14], 0.0f);
#else
    const float mw0 = mw[0], mw1 = mw[1], mw2 = mw[2];
    const float mw4 = mw[4], mw5 = mw[5], mw6 = mw[6];
    const float mw12 = mw[12], mw13 = mw[13], mw14 = mw[14];
#endif
    const bool fast_stride16 = (stride == 16u && vbo_avail_bytes >= 16u);
    const uint32_t max_fast_v = fast_stride16
        ? static_cast<uint32_t>(std::min<size_t>((vbo_avail_bytes - 16u) >> 4, UINT32_MAX))
        : 0u;

    RemapSlot* remap_ptr = tl.remap.data();
    size_t remap_sz = tl.remap.size();
    size_t vc = v_cnt;
    size_t ic = i_cnt;
    uint64_t hits = draw_atlas_hits;
    uint64_t misses = draw_atlas_misses;

    uint32_t prev0 = 0, prev1 = 0;
    for (GLsizei i = 0; i < count; ++i) {
        const uint32_t src_v = idx16[i];
        if (src_v >= remap_sz) {
            remap_ptr = GrowRemapTableSlow(src_v, remap_sz);
        }
        RemapSlot& slot = remap_ptr[src_v];
        uint32_t dst_idx;
        if (slot.gen == cur_gen) {
            dst_idx = slot.dst;
        } else {
            float raw_u = 0.0f;
            float v = 0.0f;
#if DST_BATCH_SSE2
            __m128 xyuv;
            if (fast_stride16 && src_v <= max_fast_v) {
                xyuv = _mm_loadu_ps(reinterpret_cast<const float*>(raw_verts_base + (static_cast<size_t>(src_v) << 4)));
            } else {
                const size_t byte_off = static_cast<size_t>(src_v) * stride;
                if (byte_off + 16u <= vbo_avail_bytes) {
                    xyuv = _mm_loadu_ps(reinterpret_cast<const float*>(raw_verts_base + byte_off));
                } else {
                    xyuv = _mm_setzero_ps();
                }
            }
            alignas(16) float uv_tmp[4];
            _mm_store_ps(uv_tmp, xyuv);
            raw_u = uv_tmp[2];
            v = uv_tmp[3];
#else
            float px = 0.0f, py = 0.0f;
            const size_t byte_off = static_cast<size_t>(src_v) * stride;
            if (byte_off + 16u <= vbo_avail_bytes) {
                float xyuv[4];
                memcpy(xyuv, raw_verts_base + byte_off, 16u);
                px = xyuv[0];
                py = xyuv[1];
                raw_u = xyuv[2];
                v = xyuv[3];
            }
#endif
            const float sampler_idx = FastSamplerIdx(raw_u);
            float u = raw_u - 2.0f * sampler_idx;
            const int os = (sampler_idx < 0.5f) ? 0
                                                : ((triple && sampler_idx >= 1.5f) ? 2 : 1);
            uint8_t layer = 0;
            const uint8_t s_idx = ResolveTexAndUVT<UseAtlas>(
                draw_tex, atlas_slots, bmode, os, max_slots,
                local_slot, local_atlas_slot, noted_os, u, v, layer,
                hits, misses, tex_overflow);
            if (tex_overflow) break;

            dst_idx = static_cast<uint32_t>(vc);
            BatchVertex& out_v = v_base[vc++];
#if DST_BATCH_SSE2
            const __m128 p_x = _mm_shuffle_ps(xyuv, xyuv, _MM_SHUFFLE(0, 0, 0, 0));
            const __m128 p_y = _mm_shuffle_ps(xyuv, xyuv, _MM_SHUFFLE(1, 1, 1, 1));
            const __m128 wpos = _mm_add_ps(_mm_add_ps(_mm_mul_ps(col0, p_x), _mm_mul_ps(col1, p_y)), col3);
            _mm_storeu_ps(&out_v.wx, wpos);
            out_v.u = u;
            out_v.v = v;
            out_v.sm = PackedSM{s_idx, out_m_u8, layer, 0};
#else
            out_v = BatchVertex{
                mw0 * px + mw4 * py + mw12,
                mw1 * px + mw5 * py + mw13,
                mw2 * px + mw6 * py + mw14,
                u, v, PackedSM{s_idx, out_m_u8, layer, 0}
            };
#endif
            slot.gen = cur_gen;
            slot.dst = dst_idx;
        }

        if (!IsTriStrip) {
            i_base[ic++] = dst_idx;
        } else {
            if (i >= 2) {
                if ((i - 2) & 1) {
                    i_base[ic++] = prev0;
                    i_base[ic++] = dst_idx;
                    i_base[ic++] = prev1;
                } else {
                    i_base[ic++] = prev0;
                    i_base[ic++] = prev1;
                    i_base[ic++] = dst_idx;
                }
            }
            prev0 = prev1;
            prev1 = dst_idx;
        }
    }

    v_cnt = vc;
    i_cnt = ic;
    draw_atlas_hits = hits;
    draw_atlas_misses = misses;
}

static inline void MaterializeLinearIndices(uint32_t* i_base, size_t n_verts) {
    for (size_t i = 0; i < n_verts; ++i) {
        i_base[i] = static_cast<uint32_t>(i);
    }
}

template <bool UseAtlas>
static void PackLinearNonSkinned(
    GLint first, GLsizei count,
    const uint8_t* raw_verts_base, size_t vbo_avail_bytes, size_t stride,
    const float* mw, bool triple, bool use_multi_tex, int max_slots, BatchMode bmode, uint8_t out_m_u8,
    const GLuint draw_tex[3], const DrawAtlasSlot atlas_slots[3],
    int local_slot[3], int local_atlas_slot[3], bool noted_os[3],
    BatchVertex* dst_v,
    uint64_t& draw_atlas_hits, uint64_t& draw_atlas_misses, bool& tex_overflow) {

#if DST_BATCH_SSE2
    const __m128 col0 = _mm_setr_ps(mw[0], mw[1], mw[2], 0.0f);
    const __m128 col1 = _mm_setr_ps(mw[4], mw[5], mw[6], 0.0f);
    const __m128 col3 = _mm_setr_ps(mw[12], mw[13], mw[14], 0.0f);
#else
    const float mw0 = mw[0], mw1 = mw[1], mw2 = mw[2];
    const float mw4 = mw[4], mw5 = mw[5], mw6 = mw[6];
    const float mw12 = mw[12], mw13 = mw[13], mw14 = mw[14];
#endif

    const size_t last_byte_end =
        (static_cast<size_t>(first) + static_cast<size_t>(count - 1)) * stride + 16u;
    const bool all_in_bounds = (last_byte_end <= vbo_avail_bytes);
    const bool fast_stride16 = (stride == 16u && all_in_bounds);

    uint64_t hits = draw_atlas_hits;
    uint64_t misses = draw_atlas_misses;

#if DST_BATCH_SSE2
    if (!UseAtlas && use_multi_tex && fast_stride16) {
        const uint8_t* src_ptr = raw_verts_base + (static_cast<size_t>(first) << 4);
        int os0_slot = local_slot[0];
        PackedSM sm0{static_cast<uint8_t>(os0_slot >= 0 ? os0_slot : 0), out_m_u8, 0, 0};

        GLsizei i = 0;
        for (; i + 4 <= count; i += 4) {
            const float* fptr = reinterpret_cast<const float*>(src_ptr);
            const float u0 = fptr[2];
            const float u1 = fptr[6];
            const float u2 = fptr[10];
            const float u3 = fptr[14];

            if (u0 >= 0.0f && u0 < 2.0f && u1 >= 0.0f && u1 < 2.0f &&
                u2 >= 0.0f && u2 < 2.0f && u3 >= 0.0f && u3 < 2.0f) {
                if (os0_slot < 0) {
                    os0_slot = ResolveTexSlot(draw_tex, 0, max_slots, local_slot, tex_overflow);
                    if (tex_overflow) break;
                    sm0 = PackedSM{static_cast<uint8_t>(os0_slot), out_m_u8, 0, 0};
                }
                const __m128 v0 = _mm_loadu_ps(fptr + 0);
                const __m128 v1 = _mm_loadu_ps(fptr + 4);
                const __m128 v2 = _mm_loadu_ps(fptr + 8);
                const __m128 v3 = _mm_loadu_ps(fptr + 12);

                const __m128 w0 = _mm_add_ps(_mm_add_ps(_mm_mul_ps(col0, _mm_shuffle_ps(v0, v0, 0x00)),
                                                        _mm_mul_ps(col1, _mm_shuffle_ps(v0, v0, 0x55))), col3);
                const __m128 w1 = _mm_add_ps(_mm_add_ps(_mm_mul_ps(col0, _mm_shuffle_ps(v1, v1, 0x00)),
                                                        _mm_mul_ps(col1, _mm_shuffle_ps(v1, v1, 0x55))), col3);
                const __m128 w2 = _mm_add_ps(_mm_add_ps(_mm_mul_ps(col0, _mm_shuffle_ps(v2, v2, 0x00)),
                                                        _mm_mul_ps(col1, _mm_shuffle_ps(v2, v2, 0x55))), col3);
                const __m128 w3 = _mm_add_ps(_mm_add_ps(_mm_mul_ps(col0, _mm_shuffle_ps(v3, v3, 0x00)),
                                                        _mm_mul_ps(col1, _mm_shuffle_ps(v3, v3, 0x55))), col3);

                _mm_storeu_ps(&dst_v[i + 0].wx, w0);
                _mm_storel_pi(reinterpret_cast<__m64*>(&dst_v[i + 0].u), _mm_movehl_ps(v0, v0));
                dst_v[i + 0].sm = sm0;

                _mm_storeu_ps(&dst_v[i + 1].wx, w1);
                _mm_storel_pi(reinterpret_cast<__m64*>(&dst_v[i + 1].u), _mm_movehl_ps(v1, v1));
                dst_v[i + 1].sm = sm0;

                _mm_storeu_ps(&dst_v[i + 2].wx, w2);
                _mm_storel_pi(reinterpret_cast<__m64*>(&dst_v[i + 2].u), _mm_movehl_ps(v2, v2));
                dst_v[i + 2].sm = sm0;

                _mm_storeu_ps(&dst_v[i + 3].wx, w3);
                _mm_storel_pi(reinterpret_cast<__m64*>(&dst_v[i + 3].u), _mm_movehl_ps(v3, v3));
                dst_v[i + 3].sm = sm0;

                src_ptr += 64;
                continue;
            }

            // Mixed sampler_idx among the 4 vertices
            for (int k = 0; k < 4; ++k) {
                const float* vp = fptr + k * 4;
                const __m128 vk = _mm_loadu_ps(vp);
                const float raw_u = vp[2];
                const float v = vp[3];
                const float sampler_idx = FastSamplerIdx(raw_u);
                const float u = raw_u - 2.0f * sampler_idx;
                const int os = (sampler_idx < 0.5f) ? 0
                                                    : ((triple && sampler_idx >= 1.5f) ? 2 : 1);
                const int s_idx = ResolveTexSlot(draw_tex, os, max_slots, local_slot, tex_overflow);
                if (tex_overflow) break;
                if (os == 0 && os0_slot < 0) {
                    os0_slot = s_idx;
                    sm0 = PackedSM{static_cast<uint8_t>(os0_slot), out_m_u8, 0, 0};
                }
                const __m128 wk = _mm_add_ps(_mm_add_ps(_mm_mul_ps(col0, _mm_shuffle_ps(vk, vk, 0x00)),
                                                        _mm_mul_ps(col1, _mm_shuffle_ps(vk, vk, 0x55))), col3);
                BatchVertex& out_v = dst_v[i + k];
                _mm_storeu_ps(&out_v.wx, wk);
                out_v.u = u;
                out_v.v = v;
                out_v.sm = PackedSM{static_cast<uint8_t>(s_idx), out_m_u8, 0, 0};
            }
            if (tex_overflow) break;
            src_ptr += 64;
        }

        if (!tex_overflow) {
            for (; i < count; ++i) {
                const float* vp = reinterpret_cast<const float*>(src_ptr);
                const __m128 vk = _mm_loadu_ps(vp);
                const float raw_u = vp[2];
                const float v = vp[3];
                const float sampler_idx = FastSamplerIdx(raw_u);
                const float u = raw_u - 2.0f * sampler_idx;
                const int os = (sampler_idx < 0.5f) ? 0
                                                    : ((triple && sampler_idx >= 1.5f) ? 2 : 1);
                const int s_idx = ResolveTexSlot(draw_tex, os, max_slots, local_slot, tex_overflow);
                if (tex_overflow) break;
                const __m128 wk = _mm_add_ps(_mm_add_ps(_mm_mul_ps(col0, _mm_shuffle_ps(vk, vk, 0x00)),
                                                        _mm_mul_ps(col1, _mm_shuffle_ps(vk, vk, 0x55))), col3);
                BatchVertex& out_v = dst_v[i];
                _mm_storeu_ps(&out_v.wx, wk);
                out_v.u = u;
                out_v.v = v;
                out_v.sm = PackedSM{static_cast<uint8_t>(s_idx), out_m_u8, 0, 0};
                src_ptr += 16;
            }
        }
        draw_atlas_hits = hits;
        draw_atlas_misses = misses;
        return;
    }
#endif

    for (GLsizei i = 0; i < count; ++i) {
        const uint32_t src_v = static_cast<uint32_t>(first + i);
        const size_t byte_off = static_cast<size_t>(src_v) * stride;
#if DST_BATCH_SSE2
        __m128 xyuv;
        if (all_in_bounds || byte_off + 16u <= vbo_avail_bytes) {
            xyuv = _mm_loadu_ps(reinterpret_cast<const float*>(raw_verts_base + byte_off));
        } else {
            xyuv = _mm_setzero_ps();
        }
        alignas(16) float uv_tmp[4];
        _mm_store_ps(uv_tmp, xyuv);
        const float raw_u = uv_tmp[2];
        float v = uv_tmp[3];
#else
        float xyuv[4] = {0, 0, 0, 0};
        if (all_in_bounds || byte_off + sizeof(xyuv) <= vbo_avail_bytes) {
            memcpy(xyuv, raw_verts_base + byte_off, sizeof(xyuv));
        }
        const float px = xyuv[0];
        const float py = xyuv[1];
        const float raw_u = xyuv[2];
        float v = xyuv[3];
#endif
        const float sampler_idx = FastSamplerIdx(raw_u);
        float u = raw_u - 2.0f * sampler_idx;
        uint8_t out_s = static_cast<uint8_t>(sampler_idx >= 0.0f ? sampler_idx : 0.0f);
        uint8_t out_layer = 0;
        if (use_multi_tex) {
            const int os = (sampler_idx < 0.5f) ? 0
                                                : ((triple && sampler_idx >= 1.5f) ? 2 : 1);
            out_s = ResolveTexAndUVT<UseAtlas>(
                draw_tex, atlas_slots, bmode, os, max_slots,
                local_slot, local_atlas_slot, noted_os, u, v, out_layer,
                hits, misses, tex_overflow);
            if (tex_overflow) break;
        }
#if DST_BATCH_SSE2
        const __m128 wpos = _mm_add_ps(_mm_add_ps(_mm_mul_ps(col0, _mm_shuffle_ps(xyuv, xyuv, 0x00)),
                                                  _mm_mul_ps(col1, _mm_shuffle_ps(xyuv, xyuv, 0x55))), col3);
        BatchVertex& out_v = dst_v[i];
        _mm_storeu_ps(&out_v.wx, wpos);
        out_v.u = u;
        out_v.v = v;
        out_v.sm = PackedSM{out_s, out_m_u8, out_layer, 0};
#else
        dst_v[i] = BatchVertex{
            mw0 * px + mw4 * py + mw12,
            mw1 * px + mw5 * py + mw13,
            mw2 * px + mw6 * py + mw14,
            u, v, PackedSM{out_s, out_m_u8, out_layer, 0}
        };
#endif
    }

    draw_atlas_hits = hits;
    draw_atlas_misses = misses;
}

static inline bool TryDecodeIndexedQuad16(const uint8_t* raw_idx, uint32_t out_sv[4], uint32_t out_qi[6]) {
    uint16_t s6[6];
    std::memcpy(s6, raw_idx, 12);
    if (s6[3] == s6[1] && s6[5] == s6[2]) {
        out_sv[0] = s6[0]; out_sv[1] = s6[1]; out_sv[2] = s6[2]; out_sv[3] = s6[4];
        out_qi[0] = 0; out_qi[1] = 1; out_qi[2] = 2; out_qi[3] = 1; out_qi[4] = 3; out_qi[5] = 2;
        return true;
    }
    if (s6[3] == s6[2] && s6[4] == s6[1]) {
        out_sv[0] = s6[0]; out_sv[1] = s6[1]; out_sv[2] = s6[2]; out_sv[3] = s6[5];
        out_qi[0] = 0; out_qi[1] = 1; out_qi[2] = 2; out_qi[3] = 2; out_qi[4] = 1; out_qi[5] = 3;
        return true;
    }
    if (s6[3] == s6[0] && s6[4] == s6[2]) {
        out_sv[0] = s6[0]; out_sv[1] = s6[1]; out_sv[2] = s6[2]; out_sv[3] = s6[5];
        out_qi[0] = 0; out_qi[1] = 1; out_qi[2] = 2; out_qi[3] = 0; out_qi[4] = 2; out_qi[5] = 3;
        return true;
    }
    if (s6[3] == s6[2] && s6[5] == s6[0]) {
        out_sv[0] = s6[0]; out_sv[1] = s6[1]; out_sv[2] = s6[2]; out_sv[3] = s6[4];
        out_qi[0] = 0; out_qi[1] = 1; out_qi[2] = 2; out_qi[3] = 2; out_qi[4] = 3; out_qi[5] = 0;
        return true;
    }
    return false;
}

static bool TryBatchDraw(bool is_indexed, GLenum mode, GLint first, GLsizei count, GLenum idx_type, const void* idx_ptr) {
    tl.stats.total_gl_draws++;

    if (tl.batch_active && tl.deferred_state_mask != 0) {
        FlushBatch(FlushReason::StateChange);
    }

    auto fallback_return = [&]() -> bool {
        RestoreGameVAOIfNeeded();
        ApplyDeferredStatesToGL();
        SyncProgramToGL();
        return false;
    };

    auto fallback_with_orig_uniforms = [&](ProgramState* p) -> bool {
        RestoreGameVAOIfNeeded();
        ApplyDeferredStatesToGL();
        SyncProgramToGL();
        SyncDirtyUniformsToOrig(p);
        return false;
    };

    if (mode != GL_TRIANGLES && mode != GL_TRIANGLE_STRIP) {
        FlushBatch(FlushReason::NonPigOrOther);
        return fallback_return();
    }

    ProgramState* ps = tl.bound_ps;
    if (!ps && tl.bound_program != 0) {
        ps = FindProgramState(tl.bound_program);
        tl.bound_ps = ps;
    }
    if (!ps || ps->kind == ShaderKind::Unknown) {
        FlushBatch(FlushReason::NonPigOrOther);
        return fallback_return();
    }

    if (ps->kind == ShaderKind::Ground) {
        static int s_gnd_reject_logs = 0;
        const BatchMode gmode = static_cast<BatchMode>(g_batch_mode.load(std::memory_order_relaxed));
        if (gmode == BatchMode::Off || gmode == BatchMode::Telemetry ||
            is_indexed || mode != GL_TRIANGLES || count <= 0 || first < 0 ||
            tl.bound_vao != 0 || ps->ground_pos_loc < 0 || ps->ground_uv_loc < 0 ||
            ps->ground_pos_loc >= 16 || ps->ground_uv_loc >= 16) {
            if (gmode != BatchMode::Off && gmode != BatchMode::Telemetry && s_gnd_reject_logs < 3) {
                ++s_gnd_reject_logs;
                LogMsg("[DSTBatch] Ground reject(1): prog=%u idx=%d mode=0x%x first=%d cnt=%d vao=%u pos_loc=%d uv_loc=%d",
                       ps->orig_prog, is_indexed ? 1 : 0, mode, first, count, tl.bound_vao,
                       ps->ground_pos_loc, ps->ground_uv_loc);
            }
            FlushBatch(FlushReason::NonPigOrOther);
            return fallback_return();
        }
        if (!tl.gl_res_initialized) {
            EnsureBatchGLResources();
        }
        if (!tl.gpu_xform_ready || tl.ground_vao == 0 || !tl.ground_batch_enabled) {
            FlushBatch(FlushReason::NonPigOrOther);
            return fallback_return();
        }
        const AttribDesc& pos_a = tl.vao0.attribs[ps->ground_pos_loc];
        const AttribDesc& uv_a = tl.vao0.attribs[ps->ground_uv_loc];
        const uint32_t g_stride = static_cast<uint32_t>(pos_a.stride);
        const uintptr_t uv_off_raw = reinterpret_cast<uintptr_t>(uv_a.ptr);
        const uint32_t g_uv_off = (uv_off_raw <= 64u) ? static_cast<uint32_t>(uv_off_raw) : 0u;
        if (!pos_a.enabled || !uv_a.enabled || pos_a.vbo == 0 || pos_a.vbo != uv_a.vbo ||
            pos_a.size != 3 || pos_a.type != GL_FLOAT || pos_a.normalized != GL_FALSE ||
            g_stride < 20u || g_stride > 64u || (g_stride & 3u) != 0u || pos_a.ptr != nullptr ||
            uv_a.size != 2 || uv_a.type != GL_FLOAT || uv_a.normalized != GL_FALSE ||
            static_cast<uint32_t>(uv_a.stride) != g_stride ||
            g_uv_off < 12u || g_uv_off + 8u > g_stride || (g_uv_off & 3u) != 0u) {
            if (s_gnd_reject_logs < 3) {
                ++s_gnd_reject_logs;
                LogMsg("[DSTBatch] Ground reject(2): prog=%u pos(en=%d vbo=%u sz=%d ty=0x%x st=%d ptr=%zu) uv(en=%d vbo=%u sz=%d ty=0x%x st=%d ptr=%zu)",
                       ps->orig_prog, pos_a.enabled ? 1 : 0, pos_a.vbo, pos_a.size, pos_a.type, pos_a.stride,
                       static_cast<size_t>(reinterpret_cast<uintptr_t>(pos_a.ptr)),
                       uv_a.enabled ? 1 : 0, uv_a.vbo, uv_a.size, uv_a.type, uv_a.stride,
                       static_cast<size_t>(reinterpret_cast<uintptr_t>(uv_a.ptr)));
            }
            FlushBatch(FlushReason::NonPigOrOther);
            return fallback_return();
        }
        ShadowBuffer* sb = FindShadowBufferFast(pos_a.vbo);
        if (!sb || sb->mega_dynamic) {
            if (s_gnd_reject_logs < 3) {
                ++s_gnd_reject_logs;
                LogMsg("[DSTBatch] Ground reject(3): prog=%u vbo=%u sb=%p dyn=%d bytes=%zu",
                       ps->orig_prog, pos_a.vbo, static_cast<void*>(sb),
                       sb ? (sb->mega_dynamic ? 1 : 0) : -1, sb ? sb->data.size() : 0u);
            }
            FlushBatch(FlushReason::NonPigOrOther);
            return fallback_return();
        }
        const uint32_t req_verts = static_cast<uint32_t>(first) + static_cast<uint32_t>(count);
        if (sb->ground_mega_gen != sb->data_gen || sb->ground_mega_epoch != tl.ground_mega_epoch ||
            sb->ground_mega_src_stride != g_stride || sb->ground_mega_uv_off != g_uv_off ||
            req_verts > sb->ground_mega_vert_count) {
            EnsureGroundMegaVboResident(sb, g_stride, g_uv_off, req_verts);
        }
        if (sb->ground_mega_gen != sb->data_gen || sb->ground_mega_epoch != tl.ground_mega_epoch ||
            sb->ground_mega_src_stride != g_stride || sb->ground_mega_uv_off != g_uv_off ||
            req_verts > sb->ground_mega_vert_count) {
            if (s_gnd_reject_logs < 3) {
                ++s_gnd_reject_logs;
                LogMsg("[DSTBatch] Ground reject(4): prog=%u vbo=%u bytes=%zu stride=%u first=%d cnt=%d res_v=%u",
                       ps->orig_prog, pos_a.vbo, sb->data.size(), g_stride, first, count, sb->ground_mega_vert_count);
            }
            FlushBatch(FlushReason::NonPigOrOther);
            return fallback_return();
        }
        if (tl.batch_active && (!tl.batch_is_ground || tl.batch_ps != ps)) {
            FlushBatch(FlushReason::KeyProg);
        }
        if (tl.batch_active && tl.gpu_draws_count + 1u > MAX_GPU_BATCH_DRAWS) {
            FlushBatch(FlushReason::Capacity);
        }
        if (tl.gpu_cmds.size() < MAX_GPU_BATCH_DRAWS) {
            tl.EnsureScratchBuffers();
        }
        if (!tl.batch_active) {
            if (tl.deferred_state_mask != 0) {
                ApplyDeferredStatesToGL();
            }
            tl.batch_active = true;
            tl.batch_is_ground = true;
            tl.batch_is_gpu = false;
            tl.batch_ps = ps;
            tl.gpu_draws_count = 0;
            tl.gpu_verts_count = 0;
        }
        const size_t d_idx = tl.gpu_draws_count++;
        const uint32_t g_first = sb->ground_mega_base_vert + static_cast<uint32_t>(first);
        if (tl.use_angle_multi_draw_ground) {
            tl.gpu_firsts[d_idx] = static_cast<GLint>(g_first);
            tl.gpu_counts[d_idx] = count;
        } else {
            tl.gpu_cmds[d_idx] = DrawArraysIndirectCmd{
                static_cast<GLuint>(count),
                1u,
                g_first,
                0u
            };
        }
        tl.gpu_verts_count += static_cast<size_t>(count);
        tl.last_ground_draw_count = count;
        tl.stats.path_ground_draws++;
        return true;
    }

    if (tl.batch_active && tl.batch_is_ground) {
        FlushBatch(FlushReason::KeyProg);
    }

    tl.stats.anim_draws_in++;
    tl.stats.kind_in[static_cast<int>(ps->kind)]++;

    const BatchMode bmode = static_cast<BatchMode>(g_batch_mode.load(std::memory_order_relaxed));
    if (bmode == BatchMode::Off || bmode == BatchMode::Telemetry) {
        return fallback_with_orig_uniforms(ps);
    }
    if (bmode == BatchMode::Pigman) {
        const int unit0 = ps->sampler_unit[0];
        const GLuint tex0 = (unit0 >= 0 && unit0 < kMaxTrackedTexUnits) ? tl.bound_tex_2d[unit0] : 0;
        const bool is_pig = IsPigmanTex(tex0);
        if (is_pig) {
            tl.stats.pig_draws_in++;
        } else {
            FlushBatch(FlushReason::NonPigOrOther);
            return fallback_with_orig_uniforms(ps);
        }
    }

    if (ps->batch_prog == 0 || ps->orig_pos2d_uv_loc < 0 || ps->orig_pos2d_uv_loc >= 16) {
        FlushBatch(FlushReason::NonPigOrOther);
        return fallback_with_orig_uniforms(ps);
    }
    if (ps->float_params[2] > 0.0f) {
        FlushBatch(FlushReason::NonPigOrOther);
        return fallback_with_orig_uniforms(ps);
    }

    VAOState& vao = CurrentVAO();
    const AttribDesc& attr = vao.attribs[ps->orig_pos2d_uv_loc];
    if (!attr.enabled || attr.type != GL_FLOAT || attr.size < 4) {
        FlushBatch(FlushReason::NonPigOrOther);
        return fallback_with_orig_uniforms(ps);
    }

    if (count <= 0) return true;
    const size_t out_tri_indices = (mode == GL_TRIANGLES) ? static_cast<size_t>(count)
                                                          : (count >= 3 ? static_cast<size_t>(count - 2) * 3 : 0);
    if (out_tri_indices == 0) return true;

    if (!tl.gl_res_initialized) {
        EnsureBatchGLResources();
    }

    std::chrono::steady_clock::time_point t0;
    uint64_t flush_ns_before = 0;
    const bool profile_now = tl.profile_this_frame;
    if (profile_now) {
        t0 = std::chrono::steady_clock::now();
        flush_ns_before = tl.stats.flush_cpu_ns;
    }

    size_t elem_size = 0;
    const uint8_t* raw_idx = nullptr;
    if (is_indexed) {
        if (idx_type == GL_UNSIGNED_SHORT) elem_size = 2;
        else if (idx_type == GL_UNSIGNED_INT) elem_size = 4;
        else if (idx_type == GL_UNSIGNED_BYTE) elem_size = 1;
        else {
            FlushBatch(FlushReason::NonPigOrOther);
            return fallback_with_orig_uniforms(ps);
        }
        const GLuint ibo_id = (tl.bound_vao != 0) ? vao.elem_buffer : tl.bound_ibo;
        raw_idx = GetBufferReadPtr(ibo_id, idx_ptr, static_cast<size_t>(count) * elem_size);
        if (!raw_idx) {
            FlushBatch(FlushReason::NonPigOrOther);
            return fallback_with_orig_uniforms(ps);
        }
    } else if (first < 0) {
        FlushBatch(FlushReason::NonPigOrOther);
        return fallback_with_orig_uniforms(ps);
    }

    const size_t stride = (attr.stride == 0) ? (sizeof(float) * static_cast<size_t>(attr.size)) : static_cast<size_t>(attr.stride);
    ShadowBuffer* vbo_sb = (attr.vbo != 0) ? FindShadowBufferFast(attr.vbo) : nullptr;
    const uint8_t* raw_verts_base = nullptr;
    size_t vbo_avail_bytes = 0;
    uintptr_t vbo_byte_off = 0;
    if (attr.vbo == 0) {
        raw_verts_base = static_cast<const uint8_t*>(attr.ptr);
        vbo_avail_bytes = SIZE_MAX;
    } else {
        if (!vbo_sb) {
            FlushBatch(FlushReason::NonPigOrOther);
            return fallback_with_orig_uniforms(ps);
        }
        vbo_byte_off = reinterpret_cast<uintptr_t>(attr.ptr);
        if (vbo_byte_off > vbo_sb->data.size()) {
            FlushBatch(FlushReason::NonPigOrOther);
            return fallback_with_orig_uniforms(ps);
        }
        raw_verts_base = vbo_sb->data.data() + vbo_byte_off;
        vbo_avail_bytes = vbo_sb->data.size() - vbo_byte_off;
    }
    if (!raw_verts_base) {
        FlushBatch(FlushReason::NonPigOrOther);
        return fallback_with_orig_uniforms(ps);
    }

    const size_t max_possible_new_verts = static_cast<size_t>(count);
    if (max_possible_new_verts > tl.max_batch_verts || out_tri_indices > tl.max_batch_indices) {
        FlushBatch(FlushReason::Capacity);
        return fallback_with_orig_uniforms(ps);
    }

    const bool is_skinned = (ps->kind == ShaderKind::AnimSkinned || ps->kind == ShaderKind::AnimBloomSkinned);

    // O(1) state_version check avoids building/comparing ~280B BatchKey when uniforms haven't changed
    bool key_unchanged = false;
    if (tl.batch_active && tl.batch_ps == ps && tl.batch_key_version == ps->batch_key_version) {
        if (ps->multi_tex_slots > 0) {
            const int u3 = ps->sampler_unit[3];
            const int u4 = ps->sampler_unit[4];
            const GLuint t3 = (ps->b_sampler[3] >= 0 && u3 >= 0 && u3 < kMaxTrackedTexUnits) ? tl.bound_tex_2d[u3] : 0;
            const GLuint t4 = (ps->b_sampler[4] >= 0 && u4 >= 0 && u4 < kMaxTrackedTexUnits) ? tl.bound_tex_2d[u4] : 0;
            key_unchanged = (t3 == tl.batch_key.textures[3] && t4 == tl.batch_key.textures[4]);
        } else {
            key_unchanged = true;
            for (int i = 0; i < 6; ++i) {
                const int u = ps->sampler_unit[i];
                const GLuint t = (u >= 0 && u < kMaxTrackedTexUnits) ? tl.bound_tex_2d[u] : 0;
                if (t != tl.batch_key.textures[i]) {
                    key_unchanged = false;
                    break;
                }
            }
        }
    }

    BatchKey& key = tl.scratch_key;
    if (!key_unchanged) {
        FillBatchKey(key, ps, is_skinned);
        if (tl.batch_active) {
            if (!(tl.batch_key == key)) {
                FlushBatch(ClassifyKeyDiff(tl.batch_key, key));
            } else {
                tl.batch_key_version = ps->batch_key_version;
            }
        }
    }

    if (tl.batch_active &&
        (tl.verts_count + max_possible_new_verts > tl.max_batch_verts ||
         tl.indices_count + out_tri_indices > tl.max_batch_indices)) {
        FlushBatch(FlushReason::Capacity);
    }

    const int su0 = ps->sampler_unit[0];
    const int su1 = ps->sampler_unit[1];
    const int su5 = ps->sampler_unit[5];
    const GLuint draw_tex[3] = {
        (su0 >= 0 && su0 < kMaxTrackedTexUnits) ? tl.bound_tex_2d[su0] : 0,
        (su1 >= 0 && su1 < kMaxTrackedTexUnits) ? tl.bound_tex_2d[su1] : 0,
        (ps->is_triple_atlas && su5 >= 0 && su5 < kMaxTrackedTexUnits) ? tl.bound_tex_2d[su5]
                                                                       : ((su1 >= 0 && su1 < kMaxTrackedTexUnits) ? tl.bound_tex_2d[su1] : 0)
    };

    if (tl.verts.size() < tl.max_batch_verts || tl.tex_slot_stamp.empty()) {
        tl.EnsureScratchBuffers();
    }
    BatchVertex* const v_base = tl.verts.data();
    uint32_t* const i_base = tl.indices.data();
    const bool use_multi_tex = (ps->multi_tex_slots > 0);
    const bool use_multi_mat = (ps->multi_mat_slots > 0);
    const bool triple = ps->is_triple_atlas;
    int max_slots = ps->multi_tex_slots;
    if (max_slots > g_tex_caps.dedicated_slots) {
        const int u3 = ps->sampler_unit[3];
        const int u4 = ps->sampler_unit[4];
        const bool u3_conflict = (ps->b_sampler[3] >= 0) && (u3 == 0 || u3 == 1 || u3 == 2 || u3 == 5);
        const bool u4_conflict = (ps->b_sampler[4] >= 0) && (u4 == 0 || u4 == 1 || u4 == 2 || u4 == 5);
        if (u3_conflict || u4_conflict) {
            max_slots = g_tex_caps.dedicated_slots;
        }
    }

    const bool use_atlas = use_multi_tex && (bmode == BatchMode::Dxt5Atlas || bmode == BatchMode::RtAtlas);

    if (!tl.gl_res_initialized) {
        EnsureBatchGLResources();
    }

    // Zero-vertex-loop GPU-transform fast-path (ES3.1 Mega-VBO + instanced MatrixW + glMultiDrawArraysIndirectEXT).
    bool can_gpu = false;
    uint32_t gpu_v_first = 0;
    if (tl.gpu_xform_ready && !use_atlas && use_multi_tex && !is_skinned && !is_indexed &&
        mode == GL_TRIANGLES && ps->gpu_prog.prog != 0 && attr.vbo != 0 &&
        stride == 16u && (vbo_byte_off & 15u) == 0u && vbo_sb != nullptr && !vbo_sb->mega_dynamic) {
        if (vbo_sb->mega_gen != vbo_sb->data_gen || vbo_sb->mega_epoch != tl.mega_vbo_epoch) {
            EnsureMegaVboResident(vbo_sb);
        }
        if (vbo_sb->mega_gen == vbo_sb->data_gen && vbo_sb->mega_epoch == tl.mega_vbo_epoch) {
            gpu_v_first = static_cast<uint32_t>(vbo_byte_off >> 4) + static_cast<uint32_t>(first);
            if (gpu_v_first + static_cast<uint32_t>(count) <= vbo_sb->mega_vert_count) {
                can_gpu = true;
            }
        }
    }

    if (can_gpu) {
        if (tl.batch_active && !tl.batch_is_gpu) {
            FlushBatch(FlushReason::StateChange);
        }
        if (tl.batch_active && tl.gpu_draws_count + 1u > MAX_GPU_BATCH_DRAWS) {
            FlushBatch(FlushReason::Capacity);
        }
        if (tl.gpu_insts.size() < MAX_GPU_BATCH_DRAWS || tl.tex_slot_stamp.empty()) {
            tl.EnsureScratchBuffers();
        }

        uint8_t os_mask = vbo_sb->mega_os_mask;
        if (os_mask > 1u && !vbo_sb->mega_chunk_os_mask.empty()) {
            const uint32_t c0 = gpu_v_first >> 5;
            const uint32_t c1 = (gpu_v_first + static_cast<uint32_t>(count) - 1u) >> 5;
            const uint32_t max_c = static_cast<uint32_t>(vbo_sb->mega_chunk_os_mask.size()) - 1u;
            const uint32_t ec = (c1 <= max_c) ? c1 : max_c;
            uint8_t m = 0;
            for (uint32_t ci = c0; ci <= ec; ++ci) {
                m |= vbo_sb->mega_chunk_os_mask[ci];
            }
            os_mask = (m != 0u) ? m : 1u;
        }
        if (os_mask == 0u) os_mask = 1u;

        for (int attempt = 0; attempt < 2; ++attempt) {
            if (!tl.batch_active) {
                tl.batch_active = true;
                tl.batch_is_gpu = true;
                tl.batch_ps = ps;
                if (!key_unchanged) {
                    tl.batch_key = key;
                    tl.batch_key_version = ps->batch_key_version;
                }
                tl.gpu_draws_count = 0;
                tl.gpu_verts_count = 0;
                tl.batch_tex_count = 0;
                tl.batch_mat_count = 0;
                tl.last_mat_version = 0;
                tl.last_mat_slot = -1;
                tl.BumpBatchTexGen();
            }

            const int saved_tex_count = tl.batch_tex_count;
            const int saved_mat_count = tl.batch_mat_count;
            const int saved_last_mat_slot = tl.last_mat_slot;
            const uint64_t saved_last_mat_version = tl.last_mat_version;

            uint8_t out_m_u8 = (ps->kind == ShaderKind::AnimBloom) ? kBloomMaskMatSlot : 0u;
            if (use_multi_mat) {
                int mat_slot = -1;
                if (tl.last_mat_slot >= 0 && tl.last_mat_version == ps->mat_version) {
                    mat_slot = tl.last_mat_slot;
                } else {
                    for (int k = 0; k < tl.batch_mat_count; ++k) {
                        if (memcmp(&tl.batch_mat_params[k * 3], ps->params, sizeof(ps->params)) == 0 &&
                            memcmp(&tl.batch_mat_colour_xform[k * 16], ps->colour_xform, sizeof(ps->colour_xform)) == 0) {
                            mat_slot = k;
                            break;
                        }
                    }
                    if (mat_slot < 0) {
                        if (tl.batch_mat_count < ps->multi_mat_slots) {
                            mat_slot = tl.batch_mat_count++;
                            memcpy(&tl.batch_mat_params[mat_slot * 3], ps->params, sizeof(ps->params));
                            memcpy(&tl.batch_mat_colour_xform[mat_slot * 16], ps->colour_xform, sizeof(ps->colour_xform));
                        } else {
                            const FlushReason mr =
                                (memcmp(&tl.batch_mat_colour_xform[0], ps->colour_xform, sizeof(ps->colour_xform)) != 0)
                                    ? FlushReason::KeyColour
                                    : FlushReason::KeyParams;
                            FlushBatch(mr);
                            continue;
                        }
                    }
                    tl.last_mat_slot = mat_slot;
                    tl.last_mat_version = ps->mat_version;
                }
                out_m_u8 = static_cast<uint8_t>(mat_slot);
            }

            int local_slot[3] = {-1, -1, -1};
            bool tex_overflow = false;
            uint8_t s0 = 0, s1 = 0, s2 = 0;
            if (os_mask & 1u) {
                s0 = static_cast<uint8_t>(ResolveTexSlot(draw_tex, 0, max_slots, local_slot, tex_overflow));
            }
            if (!tex_overflow && ((os_mask & 2u) || (!triple && (os_mask & 4u)))) {
                s1 = static_cast<uint8_t>(ResolveTexSlot(draw_tex, 1, max_slots, local_slot, tex_overflow));
            }
            if (!tex_overflow) {
                if (triple && (os_mask & 4u)) {
                    s2 = static_cast<uint8_t>(ResolveTexSlot(draw_tex, 2, max_slots, local_slot, tex_overflow));
                } else {
                    s2 = s1;
                }
            }

            if (tex_overflow) {
                tl.batch_tex_count = saved_tex_count;
                tl.batch_mat_count = saved_mat_count;
                tl.last_mat_slot = saved_last_mat_slot;
                tl.last_mat_version = saved_last_mat_version;
                FlushBatch(FlushReason::KeyTex);
                continue;
            }

            const size_t d_idx = tl.gpu_draws_count++;
            const float* mw = ps->matrix_w;
            const uint32_t a_first = vbo_sb->mega_base_vert + gpu_v_first;
            if (tl.use_angle_multi_draw_anim) {
                tl.gpu_firsts[d_idx] = static_cast<GLint>(a_first);
                tl.gpu_counts[d_idx] = count;
            } else {
                tl.gpu_cmds[d_idx] = DrawArraysIndirectCmd{
                    static_cast<GLuint>(count),
                    1u,
                    a_first,
                    static_cast<GLuint>(d_idx)
                };
            }
            tl.gpu_insts[d_idx] = GpuDrawInstance{
                mw[0], mw[4], mw[12],
                mw[1], mw[5], mw[13],
                mw[2], mw[6], mw[14],
                s0, s1, s2, out_m_u8
            };
            tl.gpu_verts_count += static_cast<size_t>(count);
            tl.stats.batched_draws_in++;
            tl.stats.path_gpu_draws++;
            break;
        }

        if (profile_now) {
            auto t1 = std::chrono::steady_clock::now();
            const uint64_t total_ns = static_cast<uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count());
            const uint64_t flush_delta = tl.stats.flush_cpu_ns - flush_ns_before;
            tl.stats.batch_cpu_ns += (total_ns > flush_delta) ? (total_ns - flush_delta) : 0;
        }
        return true;
    }

    if (tl.batch_active && tl.batch_is_gpu) {
        FlushBatch(FlushReason::StateChange);
    }
    DrawAtlasSlot atlas_slots[3];
    if (use_atlas) {
        const int num_check_slots = triple ? 3 : 2;
        const uint64_t cur_frame = tl.stats.frames;
        if (bmode == BatchMode::Dxt5Atlas) {
            if (!tl.dxt5_atlas.ready && !tl.dxt5_atlas.disabled) {
                EnsureTexCapsDetected(tl.active_tex_unit);
                tl.dxt5_atlas.EnsureInit(tl.active_tex_unit, tl.bound_tex_2d,
                                         ps->uses_es3_array_sampler && g_tex_caps.has_array_sampler,
                                         g_tex_caps.dedicated_array_unit,
                                         g_tex_caps.dummy_array_tex);
            }
            if (tl.dxt5_atlas.ready) {
                const bool arr_active = tl.dxt5_atlas.use_array_tex && ps->uses_es3_array_sampler;
                for (int i = 0; i < num_check_slots; ++i) {
                    const GLuint t = draw_tex[i];
                    if (i > 0 && t == draw_tex[0]) {
                        atlas_slots[i] = atlas_slots[0];
                        continue;
                    }
                    atlas_slots[i].eff_tex = t;
                    if (t != 0 && !tl.dxt5_atlas.IsAtlasTex(t)) {
                        v4::Dxt5AtlasEntry* ae = tl.dxt5_atlas.FindResident(t);
                        if (ae != nullptr) {
                            if (ae->generation == g_tex_tracking.GetTexGenLockFree(t)) {
                                if (ae->last_used_frame != cur_frame) ae->last_used_frame = cur_frame;
                                atlas_slots[i].uv = &ae->uv;
                                if (arr_active) {
                                    atlas_slots[i].use_array = true;
                                    atlas_slots[i].layer = static_cast<uint8_t>(ae->page);
                                } else {
                                    atlas_slots[i].eff_tex = tl.dxt5_atlas.pages[ae->page].gl_tex;
                                }
                            } else {
                                tl.dxt5_atlas.InvalidateTexture(t);
                            }
                        }
                    }
                }
            }
        } else if (bmode == BatchMode::RtAtlas) {
            if (tl.rt_atlas.ready) {
                for (int i = 0; i < num_check_slots; ++i) {
                    const GLuint t = draw_tex[i];
                    if (i > 0 && t == draw_tex[0]) {
                        atlas_slots[i] = atlas_slots[0];
                        continue;
                    }
                    atlas_slots[i].eff_tex = t;
                    if (t != 0 && t != tl.rt_atlas.rt_tex) {
                        v4::RtAtlasEntry* ae = tl.rt_atlas.FindResident(t);
                        if (ae != nullptr) {
                            if (ae->generation == g_tex_tracking.GetTexGenLockFree(t)) {
                                if (ae->last_used_frame != cur_frame) ae->last_used_frame = cur_frame;
                                atlas_slots[i].uv = &ae->uv;
                                atlas_slots[i].eff_tex = tl.rt_atlas.rt_tex;
                            } else {
                                tl.rt_atlas.InvalidateTexture(t);
                            }
                        }
                    }
                }
            }
        }
    }
    bool noted_os[3] = {false, false, false};

    uint32_t quad_sv[4];
    uint32_t quad_qi[6] = {0, 1, 2, 1, 3, 2};
    bool is_fast_quad = false;
    if (!is_skinned) {
        if (mode == GL_TRIANGLE_STRIP && count == 4) {
            is_fast_quad = true;
            if (!is_indexed) {
                const uint32_t f0 = static_cast<uint32_t>(first);
                quad_sv[0] = f0;
                quad_sv[1] = f0 + 1;
                quad_sv[2] = f0 + 2;
                quad_sv[3] = f0 + 3;
            } else if (elem_size == 2) {
                uint16_t s4[4];
                memcpy(s4, raw_idx, 8);
                quad_sv[0] = s4[0];
                quad_sv[1] = s4[1];
                quad_sv[2] = s4[2];
                quad_sv[3] = s4[3];
            } else {
                quad_sv[0] = ReadSrcIdx(true, 0, elem_size, raw_idx, 0);
                quad_sv[1] = ReadSrcIdx(true, 0, elem_size, raw_idx, 1);
                quad_sv[2] = ReadSrcIdx(true, 0, elem_size, raw_idx, 2);
                quad_sv[3] = ReadSrcIdx(true, 0, elem_size, raw_idx, 3);
            }
        } else if (is_indexed && elem_size == 2 && mode == GL_TRIANGLES && count == 6) {
            is_fast_quad = TryDecodeIndexedQuad16(raw_idx, quad_sv, quad_qi);
        }
    }

    for (int attempt = 0; attempt < 2; ++attempt) {
        if (!tl.batch_active) {
            tl.batch_active = true;
            tl.batch_all_linear_tris = true;
            tl.batch_ps = ps;
            if (!key_unchanged) {
                tl.batch_key = key;
                tl.batch_key_version = ps->batch_key_version;
            }
            tl.verts_count = 0;
            tl.indices_count = 0;
            tl.batch_tex_count = 0;
            tl.batch_mat_count = 0;
            tl.last_mat_version = 0;
            tl.last_mat_slot = -1;
            tl.BumpBatchTexGen();
        }

        const size_t saved_verts = tl.verts_count;
        const size_t saved_indices = tl.indices_count;
        const bool saved_all_linear = tl.batch_all_linear_tris;
        const int saved_tex_count = tl.batch_tex_count;
        const int saved_mat_count = tl.batch_mat_count;
        const int saved_last_mat_slot = tl.last_mat_slot;
        const uint64_t saved_last_mat_version = tl.last_mat_version;

        uint8_t out_m_u8 = 0;
        if (use_multi_mat) {
            int mat_slot = -1;
            if (tl.last_mat_slot >= 0 && tl.last_mat_version == ps->mat_version) {
                mat_slot = tl.last_mat_slot;
            } else {
                for (int k = 0; k < tl.batch_mat_count; ++k) {
                    if (memcmp(&tl.batch_mat_params[k * 3], ps->params, sizeof(ps->params)) == 0 &&
                        memcmp(&tl.batch_mat_colour_xform[k * 16], ps->colour_xform, sizeof(ps->colour_xform)) == 0) {
                        mat_slot = k;
                        break;
                    }
                }
                if (mat_slot < 0) {
                    if (tl.batch_mat_count < ps->multi_mat_slots) {
                        mat_slot = tl.batch_mat_count++;
                        memcpy(&tl.batch_mat_params[mat_slot * 3], ps->params, sizeof(ps->params));
                        memcpy(&tl.batch_mat_colour_xform[mat_slot * 16], ps->colour_xform, sizeof(ps->colour_xform));
                    } else {
                        const FlushReason mr =
                            (memcmp(&tl.batch_mat_colour_xform[0], ps->colour_xform, sizeof(ps->colour_xform)) != 0)
                                ? FlushReason::KeyColour
                                : FlushReason::KeyParams;
                        FlushBatch(mr);
                        continue;
                    }
                }
                tl.last_mat_slot = mat_slot;
                tl.last_mat_version = ps->mat_version;
            }
            out_m_u8 = static_cast<uint8_t>(mat_slot);
        }

        int local_slot[3] = {-1, -1, -1};
        int local_atlas_slot[3] = {-1, -1, -1};
        uint64_t draw_atlas_hits = 0;
        uint64_t draw_atlas_misses = 0;
        bool tex_overflow = false;

        if (is_fast_quad) {
            if (tl.batch_all_linear_tris) {
                if (saved_verts > 0) MaterializeLinearIndices(i_base, saved_verts);
                tl.batch_all_linear_tris = false;
            }
            // Fast-Path 1: 4-vertex non-skinned Quad (both GL_TRIANGLE_STRIP count=4 and indexed GL_TRIANGLES count=6)
            const float* mw = ps->matrix_w;
            const float mw0 = mw[0], mw1 = mw[1], mw2 = mw[2];
            const float mw4 = mw[4], mw5 = mw[5], mw6 = mw[6];
            const float mw12 = mw[12], mw13 = mw[13], mw14 = mw[14];

            BatchVertex* dst_v = v_base + saved_verts;
            const size_t max_sv = static_cast<size_t>(
                std::max(std::max(quad_sv[0], quad_sv[1]), std::max(quad_sv[2], quad_sv[3])));
            const bool all_in_bounds = (max_sv * stride + 16u <= vbo_avail_bytes);
            bool simd_quad_done = false;

#if DST_BATCH_SSE2
            if (all_in_bounds) {
                __m128 r0 = _mm_loadu_ps(reinterpret_cast<const float*>(raw_verts_base + static_cast<size_t>(quad_sv[0]) * stride));
                __m128 r1 = _mm_loadu_ps(reinterpret_cast<const float*>(raw_verts_base + static_cast<size_t>(quad_sv[1]) * stride));
                __m128 r2 = _mm_loadu_ps(reinterpret_cast<const float*>(raw_verts_base + static_cast<size_t>(quad_sv[2]) * stride));
                __m128 r3 = _mm_loadu_ps(reinterpret_cast<const float*>(raw_verts_base + static_cast<size_t>(quad_sv[3]) * stride));
                _MM_TRANSPOSE4_PS(r0, r1, r2, r3);
                // r0 = px, r1 = py, r2 = raw_u, r3 = v
                const int m_ge0 = _mm_movemask_ps(_mm_cmpge_ps(r2, _mm_setzero_ps()));
                int uniform_os = -1;
                uint8_t uniform_sidx = 0;
                __m128 vu = r2;
                if (m_ge0 == 0xF) {
                    const int m_lt2 = _mm_movemask_ps(_mm_cmplt_ps(r2, _mm_set1_ps(2.0f)));
                    if (m_lt2 == 0xF) {
                        uniform_os = 0;
                        uniform_sidx = 0;
                    } else if (m_lt2 == 0) {
                        const int m_lt4 = _mm_movemask_ps(_mm_cmplt_ps(r2, _mm_set1_ps(4.0f)));
                        if (m_lt4 == 0xF) {
                            uniform_os = 1;
                            uniform_sidx = 1;
                            vu = _mm_sub_ps(r2, _mm_set1_ps(2.0f));
                        } else if (m_lt4 == 0 &&
                                   _mm_movemask_ps(_mm_cmplt_ps(r2, _mm_set1_ps(6.0f))) == 0xF) {
                            uniform_os = triple ? 2 : 1;
                            uniform_sidx = 2;
                            vu = _mm_sub_ps(r2, _mm_set1_ps(4.0f));
                        }
                    }
                }

                if (uniform_os >= 0) {
                    PackedSM shared_sm{uniform_sidx, out_m_u8, 0, 0};
                    __m128 vv = r3;
                    bool can_use_uniform = true;

                    if (use_multi_tex) {
                        if (use_atlas && atlas_slots[uniform_os].uv != nullptr) {
                            const __m128 vmin_chk = _mm_set1_ps(-0.001f);
                            const __m128 vmax_chk = _mm_set1_ps(1.001f);
                            const __m128 ok_uv = _mm_and_ps(
                                _mm_and_ps(_mm_cmpge_ps(vu, vmin_chk), _mm_cmple_ps(vu, vmax_chk)),
                                _mm_and_ps(_mm_cmpge_ps(vv, vmin_chk), _mm_cmple_ps(vv, vmax_chk)));
                            if (_mm_movemask_ps(ok_uv) == 0xF) {
                                const AtlasUvRemap& ar = *atlas_slots[uniform_os].uv;
                                const __m128 cu = _mm_min_ps(_mm_max_ps(vu, _mm_set1_ps(ar.min_u)), _mm_set1_ps(ar.max_u));
                                const __m128 cv = _mm_min_ps(_mm_max_ps(vv, _mm_set1_ps(ar.min_v)), _mm_set1_ps(ar.max_v));
                                vu = _mm_add_ps(_mm_set1_ps(ar.u0), _mm_mul_ps(cu, _mm_set1_ps(ar.du)));
                                vv = _mm_add_ps(_mm_set1_ps(ar.v0), _mm_mul_ps(cv, _mm_set1_ps(ar.dv)));
                                draw_atlas_hits += 4;
                                if (atlas_slots[uniform_os].use_array) {
                                    shared_sm = PackedSM{kArrayAtlasSlotSentinel, out_m_u8, atlas_slots[uniform_os].layer, 0};
                                } else {
                                    int s_idx = local_atlas_slot[uniform_os];
                                    if (s_idx < 0) {
                                        s_idx = ResolveTexSlotDirectSlow(atlas_slots[uniform_os].eff_tex, max_slots, tex_overflow);
                                        if (!tex_overflow) local_atlas_slot[uniform_os] = s_idx;
                                    }
                                    shared_sm = PackedSM{static_cast<uint8_t>(s_idx), out_m_u8, 0, 0};
                                }
                            } else {
                                can_use_uniform = false;
                            }
                        } else {
                            if (use_atlas) {
                                if (!noted_os[uniform_os]) {
                                    noted_os[uniform_os] = true;
                                    NoteAtlasMissSlow(bmode, draw_tex[uniform_os]);
                                }
                                draw_atlas_misses += 4;
                            }
                            const int s_idx = ResolveTexSlot(draw_tex, uniform_os, max_slots, local_slot, tex_overflow);
                            shared_sm = PackedSM{static_cast<uint8_t>(s_idx), out_m_u8, 0, 0};
                        }
                    }

                    if (can_use_uniform) {
                        simd_quad_done = true;
                        if (!tex_overflow) {
                            const __m128 vwx = _mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_set1_ps(mw0), r0),
                                                                     _mm_mul_ps(_mm_set1_ps(mw4), r1)),
                                                          _mm_set1_ps(mw12));
                            const __m128 vwy = _mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_set1_ps(mw1), r0),
                                                                     _mm_mul_ps(_mm_set1_ps(mw5), r1)),
                                                          _mm_set1_ps(mw13));
                            const __m128 vwz = _mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_set1_ps(mw2), r0),
                                                                     _mm_mul_ps(_mm_set1_ps(mw6), r1)),
                                                          _mm_set1_ps(mw14));
                            alignas(16) float wx4[4], wy4[4], wz4[4], u4[4], v4[4];
                            _mm_store_ps(wx4, vwx);
                            _mm_store_ps(wy4, vwy);
                            _mm_store_ps(wz4, vwz);
                            _mm_store_ps(u4, vu);
                            _mm_store_ps(v4, vv);
                            for (int k = 0; k < 4; ++k) {
                                dst_v[k] = BatchVertex{wx4[k], wy4[k], wz4[k], u4[k], v4[k], shared_sm};
                            }
                            const uint32_t b = static_cast<uint32_t>(saved_verts);
                            uint32_t* dst_i = i_base + saved_indices;
                            dst_i[0] = b + quad_qi[0];
                            dst_i[1] = b + quad_qi[1];
                            dst_i[2] = b + quad_qi[2];
                            dst_i[3] = b + quad_qi[3];
                            dst_i[4] = b + quad_qi[4];
                            dst_i[5] = b + quad_qi[5];
                            tl.verts_count = saved_verts + 4;
                            tl.indices_count = saved_indices + 6;
                        }
                    }
                }
            }
#endif

            if (!simd_quad_done) {
                float px4[4], py4[4], u4[4], v4[4];
                PackedSM sm4[4];
                for (int k = 0; k < 4; ++k) {
                    const size_t byte_off = static_cast<size_t>(quad_sv[k]) * stride;
                    float xyuv[4] = {0, 0, 0, 0};
                    if (all_in_bounds || byte_off + sizeof(xyuv) <= vbo_avail_bytes) {
                        memcpy(xyuv, raw_verts_base + byte_off, sizeof(xyuv));
                    }
                    px4[k] = xyuv[0];
                    py4[k] = xyuv[1];
                    const float raw_u = xyuv[2];
                    v4[k] = xyuv[3];

                    const float sampler_idx = FastSamplerIdx(raw_u);
                    u4[k] = raw_u - 2.0f * sampler_idx;
                    uint8_t out_s = static_cast<uint8_t>(sampler_idx >= 0.0f ? sampler_idx : 0.0f);
                    uint8_t out_layer = 0;
                    if (use_multi_tex) {
                        const int os = (sampler_idx < 0.5f) ? 0
                                                            : ((triple && sampler_idx >= 1.5f) ? 2 : 1);
                        out_s = ResolveTexAndUV(
                            draw_tex, atlas_slots, use_atlas, bmode, os, max_slots,
                            local_slot, local_atlas_slot, noted_os, u4[k], v4[k], out_layer,
                            draw_atlas_hits, draw_atlas_misses, tex_overflow);
                        if (tex_overflow) break;
                    }
                    sm4[k] = PackedSM{out_s, out_m_u8, out_layer, 0};
                }

                if (!tex_overflow) {
                    for (int k = 0; k < 4; ++k) {
                        dst_v[k] = BatchVertex{
                            mw0 * px4[k] + mw4 * py4[k] + mw12,
                            mw1 * px4[k] + mw5 * py4[k] + mw13,
                            mw2 * px4[k] + mw6 * py4[k] + mw14,
                            u4[k], v4[k], sm4[k]
                        };
                    }
                    const uint32_t b = static_cast<uint32_t>(saved_verts);
                    uint32_t* dst_i = i_base + saved_indices;
                    dst_i[0] = b + quad_qi[0];
                    dst_i[1] = b + quad_qi[1];
                    dst_i[2] = b + quad_qi[2];
                    dst_i[3] = b + quad_qi[3];
                    dst_i[4] = b + quad_qi[4];
                    dst_i[5] = b + quad_qi[5];
                    tl.verts_count = saved_verts + 4;
                    tl.indices_count = saved_indices + 6;
                }
            }
        } else if (!is_indexed) {
            // Fast-Path 2: Non-indexed linear vertices (no remap needed)
            BatchVertex* dst_v = v_base + saved_verts;
            if (!is_skinned) {
                if (use_atlas) {
                    PackLinearNonSkinned<true>(
                        first, count, raw_verts_base, vbo_avail_bytes, stride,
                        ps->matrix_w, triple, use_multi_tex, max_slots, bmode, out_m_u8,
                        draw_tex, atlas_slots, local_slot, local_atlas_slot, noted_os,
                        dst_v, draw_atlas_hits, draw_atlas_misses, tex_overflow);
                } else {
                    PackLinearNonSkinned<false>(
                        first, count, raw_verts_base, vbo_avail_bytes, stride,
                        ps->matrix_w, triple, use_multi_tex, max_slots, bmode, out_m_u8,
                        draw_tex, atlas_slots, local_slot, local_atlas_slot, noted_os,
                        dst_v, draw_atlas_hits, draw_atlas_misses, tex_overflow);
                }
            } else {
                const float* xf = ps->fastanim_xform;
                const float xf0 = xf[0], xf1 = xf[1], xf2 = xf[2];
                const float xf4 = xf[4], xf5 = xf[5], xf6 = xf[6];
                const float xf12 = xf[12], xf13 = xf[13], xf14 = xf[14];
                const size_t last_byte_end =
                    (static_cast<size_t>(first) + static_cast<size_t>(count - 1)) * stride + 16u;
                const bool all_in_bounds = (last_byte_end <= vbo_avail_bytes);
                for (GLsizei i = 0; i < count; ++i) {
                    const uint32_t src_v = static_cast<uint32_t>(first + i);
                    const size_t byte_off = static_cast<size_t>(src_v) * stride;
                    float xyuv[4] = {0, 0, 0, 0};
                    if (all_in_bounds || byte_off + sizeof(xyuv) <= vbo_avail_bytes) {
                        memcpy(xyuv, raw_verts_base + byte_off, sizeof(xyuv));
                    }
                    const float px = xyuv[0];
                    const float py = xyuv[1];
                    const float raw_u = xyuv[2];
                    const float raw_v = xyuv[3];

                    const float sampler_idx = FastSamplerIdx(raw_u);
                    float u = raw_u - 2.0f * sampler_idx;
                    const float bone_idx_f = std::floor((raw_v + 0.5f) * 0.5f);
                    float v = raw_v - 2.0f * bone_idx_f;
                    uint8_t out_s = static_cast<uint8_t>(sampler_idx >= 0.0f ? sampler_idx : 0.0f);
                    uint8_t out_layer = 0;
                    if (use_multi_tex) {
                        const int os = (sampler_idx < 0.5f) ? 0
                                                            : ((triple && sampler_idx >= 1.5f) ? 2 : 1);
                        out_s = ResolveTexAndUV(
                            draw_tex, atlas_slots, use_atlas, bmode, os, max_slots,
                            local_slot, local_atlas_slot, noted_os, u, v, out_layer,
                            draw_atlas_hits, draw_atlas_misses, tex_overflow);
                        if (tex_overflow) break;
                    }
                    int bi = static_cast<int>(bone_idx_f);
                    if (bi < 0) bi = 0;
                    if (bi > 31) bi = 31;

                    const float* b0 = &ps->fastanim_bones[(bi * 2) * 4];
                    const float* b1 = &ps->fastanim_bones[(bi * 2 + 1) * 4];
                    const float lx = b0[0] * px + b0[2] * py + b1[0];
                    const float ly = b0[1] * px + b0[3] * py + b1[1];

                    dst_v[i] = BatchVertex{
                        xf0 * lx + xf4 * ly + xf12,
                        xf1 * lx + xf5 * ly + xf13,
                        xf2 * lx + xf6 * ly + xf14,
                        u, v, PackedSM{out_s, out_m_u8, out_layer, 0}
                    };
                }
            }

            if (!tex_overflow) {
                if (mode == GL_TRIANGLES) {
                    if (!tl.batch_all_linear_tris) {
                        const uint32_t b = static_cast<uint32_t>(saved_verts);
                        uint32_t* dst_i = i_base + saved_indices;
                        for (GLsizei i = 0; i < count; ++i) {
                            dst_i[i] = b + static_cast<uint32_t>(i);
                        }
                    }
                } else {
                    if (tl.batch_all_linear_tris) {
                        if (saved_verts > 0) MaterializeLinearIndices(i_base, saved_verts);
                        tl.batch_all_linear_tris = false;
                    }
                    const uint32_t b = static_cast<uint32_t>(saved_verts);
                    uint32_t* dst_i = i_base + saved_indices;
                    size_t oi = 0;
                    for (GLsizei i = 0; i + 2 < count; ++i) {
                        const uint32_t i0 = b + static_cast<uint32_t>(i);
                        const uint32_t i1 = b + static_cast<uint32_t>(i + 1);
                        const uint32_t i2 = b + static_cast<uint32_t>(i + 2);
                        if (i & 1) {
                            dst_i[oi++] = i0;
                            dst_i[oi++] = i2;
                            dst_i[oi++] = i1;
                        } else {
                            dst_i[oi++] = i0;
                            dst_i[oi++] = i1;
                            dst_i[oi++] = i2;
                        }
                    }
                }
                tl.verts_count = saved_verts + static_cast<size_t>(count);
                tl.indices_count = saved_indices + out_tri_indices;
            }
        } else {
            if (tl.batch_all_linear_tris) {
                if (saved_verts > 0) MaterializeLinearIndices(i_base, saved_verts);
                tl.batch_all_linear_tris = false;
            }
            // General indexed path with generation-stamped vertex dedup & raw pointer writes
            if (++tl.remap_gen == 0) {
                std::fill(tl.remap.begin(), tl.remap.end(), RemapSlot{0, 0});
                tl.remap_gen = 1;
            }
            const uint32_t cur_gen = tl.remap_gen;

            size_t v_cnt = saved_verts;
            size_t i_cnt = saved_indices;

            if (elem_size == 2 && !is_skinned && use_multi_tex) {
                const uint16_t* idx16 = reinterpret_cast<const uint16_t*>(raw_idx);
                if (mode == GL_TRIANGLES) {
                    if (use_atlas) {
                        PackIndexed16NonSkinned<true, false>(
                            idx16, count, raw_verts_base, vbo_avail_bytes, stride,
                            ps->matrix_w, triple, max_slots, bmode, out_m_u8,
                            draw_tex, atlas_slots, local_slot, local_atlas_slot, noted_os,
                            cur_gen, v_base, i_base, v_cnt, i_cnt,
                            draw_atlas_hits, draw_atlas_misses, tex_overflow);
                    } else {
                        PackIndexed16NonSkinned<false, false>(
                            idx16, count, raw_verts_base, vbo_avail_bytes, stride,
                            ps->matrix_w, triple, max_slots, bmode, out_m_u8,
                            draw_tex, atlas_slots, local_slot, local_atlas_slot, noted_os,
                            cur_gen, v_base, i_base, v_cnt, i_cnt,
                            draw_atlas_hits, draw_atlas_misses, tex_overflow);
                    }
                } else {
                    if (use_atlas) {
                        PackIndexed16NonSkinned<true, true>(
                            idx16, count, raw_verts_base, vbo_avail_bytes, stride,
                            ps->matrix_w, triple, max_slots, bmode, out_m_u8,
                            draw_tex, atlas_slots, local_slot, local_atlas_slot, noted_os,
                            cur_gen, v_base, i_base, v_cnt, i_cnt,
                            draw_atlas_hits, draw_atlas_misses, tex_overflow);
                    } else {
                        PackIndexed16NonSkinned<false, true>(
                            idx16, count, raw_verts_base, vbo_avail_bytes, stride,
                            ps->matrix_w, triple, max_slots, bmode, out_m_u8,
                            draw_tex, atlas_slots, local_slot, local_atlas_slot, noted_os,
                            cur_gen, v_base, i_base, v_cnt, i_cnt,
                            draw_atlas_hits, draw_atlas_misses, tex_overflow);
                    }
                }
            } else {
                const float* mw = ps->matrix_w;
                const float mw0 = mw[0], mw1 = mw[1], mw2 = mw[2];
                const float mw4 = mw[4], mw5 = mw[5], mw6 = mw[6];
                const float mw12 = mw[12], mw13 = mw[13], mw14 = mw[14];
                const float* xf = ps->fastanim_xform;
                const float xf0 = xf[0], xf1 = xf[1], xf2 = xf[2];
                const float xf4 = xf[4], xf5 = xf[5], xf6 = xf[6];
                const float xf12 = xf[12], xf13 = xf[13], xf14 = xf[14];

                auto emit_vertex = [&](uint32_t src_v) -> uint32_t {
                    if (tex_overflow) return 0;
                    if (src_v >= tl.remap.size()) {
                        size_t new_sz = tl.remap.size() * 2;
                        while (new_sz <= src_v) new_sz *= 2;
                        tl.remap.resize(new_sz);
                    }
                    RemapSlot& slot = tl.remap[src_v];
                    if (slot.gen == cur_gen) {
                        return slot.dst;
                    }
                    const size_t byte_off = static_cast<size_t>(src_v) * stride;
                    float xyuv[4] = {0, 0, 0, 0};
                    if (byte_off + sizeof(xyuv) <= vbo_avail_bytes) {
                        memcpy(xyuv, raw_verts_base + byte_off, sizeof(xyuv));
                    }
                    const float px = xyuv[0];
                    const float py = xyuv[1];
                    const float raw_u = xyuv[2];
                    const float raw_v = xyuv[3];

                    const float sampler_idx = FastSamplerIdx(raw_u);
                    float u = raw_u - 2.0f * sampler_idx;
                    float v = raw_v;

                    float wx = 0.0f, wy = 0.0f, wz = 0.0f;
                    if (is_skinned) {
                        const float bone_idx_f = std::floor((raw_v + 0.5f) * 0.5f);
                        v = raw_v - 2.0f * bone_idx_f;
                        int bi = static_cast<int>(bone_idx_f);
                        if (bi < 0) bi = 0;
                        if (bi > 31) bi = 31;

                        const float* b0 = &ps->fastanim_bones[(bi * 2) * 4];
                        const float* b1 = &ps->fastanim_bones[(bi * 2 + 1) * 4];
                        const float lx = b0[0] * px + b0[2] * py + b1[0];
                        const float ly = b0[1] * px + b0[3] * py + b1[1];

                        wx = xf0 * lx + xf4 * ly + xf12;
                        wy = xf1 * lx + xf5 * ly + xf13;
                        wz = xf2 * lx + xf6 * ly + xf14;
                    } else {
                        wx = mw0 * px + mw4 * py + mw12;
                        wy = mw1 * px + mw5 * py + mw13;
                        wz = mw2 * px + mw6 * py + mw14;
                    }

                    uint8_t out_s = static_cast<uint8_t>(sampler_idx >= 0.0f ? sampler_idx : 0.0f);
                    uint8_t out_layer = 0;
                    if (use_multi_tex) {
                        const int os = (sampler_idx < 0.5f) ? 0
                                                            : ((triple && sampler_idx >= 1.5f) ? 2 : 1);
                        out_s = ResolveTexAndUV(
                            draw_tex, atlas_slots, use_atlas, bmode, os, max_slots,
                            local_slot, local_atlas_slot, noted_os, u, v, out_layer,
                            draw_atlas_hits, draw_atlas_misses, tex_overflow);
                        if (tex_overflow) return 0;
                    }

                    const uint32_t dst_idx = static_cast<uint32_t>(v_cnt);
                    v_base[v_cnt++] = BatchVertex{wx, wy, wz, u, v, PackedSM{out_s, out_m_u8, out_layer, 0}};
                    slot.gen = cur_gen;
                    slot.dst = dst_idx;
                    return dst_idx;
                };

                if (elem_size == 2) {
                    const uint16_t* idx16 = reinterpret_cast<const uint16_t*>(raw_idx);
                    if (mode == GL_TRIANGLES) {
                        for (GLsizei i = 0; i < count; ++i) {
                            uint16_t s;
                            memcpy(&s, idx16 + i, 2);
                            const uint32_t idx = emit_vertex(s);
                            if (tex_overflow) break;
                            i_base[i_cnt++] = idx;
                        }
                    } else {
                        for (GLsizei i = 0; i + 2 < count; ++i) {
                            uint16_t s0, s1, s2;
                            memcpy(&s0, idx16 + i, 2);
                            memcpy(&s1, idx16 + i + 1, 2);
                            memcpy(&s2, idx16 + i + 2, 2);
                            const uint32_t i0 = emit_vertex(s0);
                            if (tex_overflow) break;
                            const uint32_t i1 = emit_vertex(s1);
                            if (tex_overflow) break;
                            const uint32_t i2 = emit_vertex(s2);
                            if (tex_overflow) break;
                            if (i & 1) {
                                i_base[i_cnt++] = i0;
                                i_base[i_cnt++] = i2;
                                i_base[i_cnt++] = i1;
                            } else {
                                i_base[i_cnt++] = i0;
                                i_base[i_cnt++] = i1;
                                i_base[i_cnt++] = i2;
                            }
                        }
                    }
                } else {
                    if (mode == GL_TRIANGLES) {
                        for (GLsizei i = 0; i < count; ++i) {
                            const uint32_t idx = emit_vertex(ReadSrcIdx(true, 0, elem_size, raw_idx, i));
                            if (tex_overflow) break;
                            i_base[i_cnt++] = idx;
                        }
                    } else {
                        for (GLsizei i = 0; i + 2 < count; ++i) {
                            const uint32_t i0 = emit_vertex(ReadSrcIdx(true, 0, elem_size, raw_idx, i));
                            if (tex_overflow) break;
                            const uint32_t i1 = emit_vertex(ReadSrcIdx(true, 0, elem_size, raw_idx, i + 1));
                            if (tex_overflow) break;
                            const uint32_t i2 = emit_vertex(ReadSrcIdx(true, 0, elem_size, raw_idx, i + 2));
                            if (tex_overflow) break;
                            if (i & 1) {
                                i_base[i_cnt++] = i0;
                                i_base[i_cnt++] = i2;
                                i_base[i_cnt++] = i1;
                            } else {
                                i_base[i_cnt++] = i0;
                                i_base[i_cnt++] = i1;
                                i_base[i_cnt++] = i2;
                            }
                        }
                    }
                }
            } // end fallback indexed path

            if (!tex_overflow) {
                tl.verts_count = v_cnt;
                tl.indices_count = i_cnt;
            }
        }

        if (tex_overflow) {
            tl.verts_count = saved_verts;
            tl.indices_count = saved_indices;
            tl.batch_all_linear_tris = saved_all_linear;
            tl.batch_tex_count = saved_tex_count;
            tl.batch_mat_count = saved_mat_count;
            tl.last_mat_slot = saved_last_mat_slot;
            tl.last_mat_version = saved_last_mat_version;
            FlushBatch(FlushReason::KeyTex);
            continue;
        }

        tl.stats.batched_draws_in++;
        if (is_fast_quad) tl.stats.path_quad_draws++;
        else if (!is_indexed) tl.stats.path_lin_draws++;
        else tl.stats.path_idx_draws++;
        tl.stats.atlas_hits += draw_atlas_hits;
        tl.stats.atlas_misses += draw_atlas_misses;
        break;
    }

    if (profile_now) {
        auto t1 = std::chrono::steady_clock::now();
        const uint64_t total_ns = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count());
        const uint64_t flush_delta = tl.stats.flush_cpu_ns - flush_ns_before;
        tl.stats.batch_cpu_ns += (total_ns > flush_delta) ? (total_ns - flush_delta) : 0;
    }

    return true;
}

} // namespace

void Init() {
    std::string env_prof = dst::host::GetEnv("DST_BATCH_PROFILE");
    bool parsed_prof = false;
    if (!env_prof.empty() && dst::config::ParseToggleString(env_prof, parsed_prof)) {
        g_profile_env_override = true;
        g_profile_cpu.store(parsed_prof, std::memory_order_relaxed);
    } else {
        RefreshProfileFromFile();
    }
    RefreshModeFromEnvOrFile();
    tl.active_atlas_mode = static_cast<BatchMode>(g_batch_mode.load(std::memory_order_relaxed));
    tl.profile_this_frame = g_profile_cpu.load(std::memory_order_relaxed);
    LogMsg("[DSTBatch] V3/V4 Unified Initialized (mode=%s, dynamic multi-texture up to %d-slot + %d-mat + hot-switch dxt5_atlas/rt_atlas, profile=%s[1/%llu])",
           ModeName(tl.active_atlas_mode), kMaxBatchTexSlots, kMaxBatchMatSlots,
           tl.profile_this_frame ? "on" : "off",
           static_cast<unsigned long long>(kProfileSampleMask + 1ULL));
}

void OnContextReset() {
    tl.batch_active = false;
    tl.batch_all_linear_tris = true;
    tl.batch_is_gpu = false;
    tl.profile_this_frame = false;
    tl.batch_ps = nullptr;
    tl.batch_key_version = 0;
    tl.batch_tex_count = 0;
    tl.batch_mat_count = 0;
    tl.last_mat_version = 0;
    tl.last_mat_slot = -1;
    tl.verts_count = 0;
    tl.indices_count = 0;
    tl.gpu_draws_count = 0;
    tl.gpu_verts_count = 0;

    tl.gl_res_initialized = false;
    tl.gpu_xform_ready = false;
    tl.use_angle_multi_draw_anim = false;
    tl.use_angle_multi_draw_ground = false;
    tl.batch_is_ground = false;
    tl.use_dynamic_subdata = false;
    tl.use_uint32_indices = true;
    tl.max_batch_verts = MAX_BATCH_VERTS_U32;
    tl.max_batch_indices = MAX_BATCH_INDICES_U32;
    tl.batch_vao = 0;
    tl.batch_bind_vao_fn = nullptr;
    tl.batch_vbo = 0;
    tl.batch_ibo = 0;
    tl.batch_vbo_cap = 0;
    tl.batch_ibo_cap = 0;
    tl.gpu_vao = 0;
    tl.mega_vbo = 0;
    tl.gpu_inst_vbo = 0;
    tl.gpu_cmd_vbo = 0;
    tl.mega_vbo_cap_verts = 0;
    tl.mega_vbo_used_verts = 0;
    if (++tl.mega_vbo_epoch == 0) tl.mega_vbo_epoch = 1;
    tl.ground_vao = 0;
    tl.ground_mega_vbo = 0;
    tl.ground_vao_pos_loc = -1;
    tl.ground_vao_uv_loc = -1;
    tl.ground_mega_cap_verts = 0;
    tl.ground_mega_used_verts = 0;
    if (++tl.ground_mega_epoch == 0) tl.ground_mega_epoch = 1;
    tl.last_ground_draw_count = 0;
    g_tex_caps.ResetWithoutGL();
    tl.dxt5_atlas.ResetWithoutGL();
    tl.rt_atlas.ResetWithoutGL();
    DrainRetiredBuffers(true);

    tl.active_tex_synced = false;
    tl.active_tex_unit = 0;
    memset(tl.tex_synced, 0, sizeof(tl.tex_synced));
    memset(tl.bound_tex_2d, 0, sizeof(tl.bound_tex_2d));
    memset(tl.batch_unit_tex, 0, sizeof(tl.batch_unit_tex));
    if (!tl.tex_slot_stamp.empty()) {
        memset(tl.tex_slot_stamp.data(), 0, tl.tex_slot_stamp.size() * sizeof(uint32_t));
    }
    tl.batch_tex_gen = 1;

    tl.prog_synced = false;
    tl.bound_program = 0;
    tl.bound_ps = nullptr;
    tl.gl_prog_synced = false;
    tl.gl_program = 0;
    tl.vbo_synced = false;
    tl.bound_vbo = 0;
    tl.gl_vbo_known = false;
    tl.gl_array_buffer = 0;
    tl.ibo_synced = false;
    tl.bound_ibo = 0;
    tl.vao_synced = false;
    tl.bound_vao = 0;
    tl.gl_batch_vao_bound = false;
    tl.gl_bound_internal_vao = 0;
    tl.fbo_known = false;
    tl.bound_fbo = 0;
    tl.vp_known = false;
    tl.sc_known = false;
    tl.vao0 = VAOState{};
    tl.vaos.clear();
    tl.gl_state = RenderState{};
    tl.desired_state = RenderState{};
    tl.deferred_state_mask = 0;
    tl.extra_caps.clear();
}

const char* GetCurrentModeName() {
    return ModeName(static_cast<BatchMode>(g_batch_mode.load(std::memory_order_relaxed)));
}

GLuint GetTrackedBoundVbo() {
    return tl.vbo_synced ? tl.bound_vbo : 0;
}

GLuint GetTrackedBoundProgram() {
    return tl.prog_synced ? tl.bound_program : 0;
}

bool IsStandardAnimVao0State() {
    if (tl.bound_vao != 0) return false;
    const AttribDesc& a = tl.vao0.attribs[0];
    return a.enabled && a.ptr_synced && a.size == 4 && a.type == GL_FLOAT &&
           a.normalized == GL_FALSE && a.stride == 16 && a.ptr == nullptr;
}

bool IsGroundBatchActive(GLuint gl_prog) {
    return tl.batch_active && tl.batch_is_ground && tl.batch_ps && tl.batch_ps->orig_prog == gl_prog;
}

GLsizei GetLastGroundDrawCount() {
    return tl.last_ground_draw_count;
}

bool TryFastGroundGpuDraw(GLuint gl_prog, GLuint gl_vbo, GLint first, GLsizei count) {
    if (!tl.batch_active || !tl.batch_is_ground || !tl.batch_ps ||
        tl.batch_ps->orig_prog != gl_prog || gl_vbo == 0 || count <= 0 || first < 0 ||
        tl.bound_vao != 0 || tl.deferred_state_mask != 0) {
        return false;
    }
    ShadowBuffer* sb = FindShadowBufferFast(gl_vbo);
    if (!sb || sb->mega_dynamic) {
        return false;
    }
    const uint32_t req_verts = static_cast<uint32_t>(first) + static_cast<uint32_t>(count);
    if (sb->ground_mega_gen != sb->data_gen || sb->ground_mega_epoch != tl.ground_mega_epoch ||
        req_verts > sb->ground_mega_vert_count) {
        EnsureGroundMegaVboResident(sb, 0u, 0u, req_verts);
    }
    if (sb->ground_mega_gen != sb->data_gen || sb->ground_mega_epoch != tl.ground_mega_epoch ||
        req_verts > sb->ground_mega_vert_count) {
        return false;
    }
    if (!tl.batch_active || !tl.batch_is_ground) {
        return false; // epoch reset flushed the active ground batch
    }
    if (tl.gpu_draws_count + 1u > MAX_GPU_BATCH_DRAWS) {
        FlushBatch(FlushReason::Capacity);
        if (!tl.batch_active) {
            tl.batch_active = true;
            tl.batch_is_ground = true;
            tl.batch_is_gpu = false;
            tl.batch_ps = FindProgramState(gl_prog);
            tl.gpu_draws_count = 0;
            tl.gpu_verts_count = 0;
        }
    }
    if (tl.gpu_cmds.size() < MAX_GPU_BATCH_DRAWS) {
        tl.EnsureScratchBuffers();
    }

    // Keep deferred VBO / VAO0 shadow state consistent for any later unbatched draw.
    if (!tl.vbo_synced || tl.bound_vbo != gl_vbo) {
        tl.bound_vbo = gl_vbo;
        tl.vbo_synced = true;
        tl.stats.suppressed_gl_calls++;
    }
    const GLint pos_loc = tl.batch_ps->ground_pos_loc;
    const GLint uv_loc = tl.batch_ps->ground_uv_loc;
    if (pos_loc >= 0 && pos_loc < 16 && tl.vao0.attribs[pos_loc].vbo != gl_vbo) {
        tl.vao0.attribs[pos_loc].vbo = gl_vbo;
        tl.vao0.dirty_ptr_mask |= static_cast<uint16_t>(1u << pos_loc);
        tl.stats.suppressed_gl_calls++;
    }
    if (uv_loc >= 0 && uv_loc < 16 && tl.vao0.attribs[uv_loc].vbo != gl_vbo) {
        tl.vao0.attribs[uv_loc].vbo = gl_vbo;
        tl.vao0.dirty_ptr_mask |= static_cast<uint16_t>(1u << uv_loc);
        tl.stats.suppressed_gl_calls++;
    }

    const size_t d_idx = tl.gpu_draws_count++;
    const uint32_t g_first = sb->ground_mega_base_vert + static_cast<uint32_t>(first);
    if (tl.use_angle_multi_draw_ground) {
        tl.gpu_firsts[d_idx] = static_cast<GLint>(g_first);
        tl.gpu_counts[d_idx] = count;
    } else {
        tl.gpu_cmds[d_idx] = DrawArraysIndirectCmd{
            static_cast<GLuint>(count),
            1u,
            g_first,
            0u
        };
    }
    tl.gpu_verts_count += static_cast<size_t>(count);
    tl.last_ground_draw_count = count;
    tl.stats.total_gl_draws++;
    tl.stats.path_ground_draws++;
    return true;
}

bool TryFastAnimGpuDraw(GLuint gl_prog, GLuint gl_vbo, const float* mw_rowmajor, GLint first, GLsizei count) {
    if (count <= 0 || first < 0 || !mw_rowmajor || gl_prog == 0 || gl_vbo == 0) return false;
    if (tl.bound_vao != 0) return false;

    const BatchMode bmode = tl.active_atlas_mode;
    if (bmode == BatchMode::Off || bmode == BatchMode::Dxt5Atlas || bmode == BatchMode::RtAtlas) {
        return false;
    }

    if (!tl.prog_synced || tl.bound_program != gl_prog) {
        return false;
    }
    ProgramState* ps = tl.bound_ps;
    if (!ps) {
        ps = FindProgramState(gl_prog);
        tl.bound_ps = ps;
    }
    if (!ps || (ps->kind != ShaderKind::Anim && ps->kind != ShaderKind::AnimBloom) ||
        ps->gpu_prog.prog == 0 || ps->multi_tex_slots <= 0 || ps->orig_pos2d_uv_loc != 0 ||
        ps->float_params[2] > 0.0f) {
        return false;
    }

    if (!IsStandardAnimVao0State()) {
        return false;
    }

    if (!tl.gl_res_initialized) {
        EnsureBatchGLResources();
    }
    if (!tl.gpu_xform_ready) {
        return false;
    }

    ShadowBuffer* vbo_sb = FindShadowBufferFast(gl_vbo);
    if (!vbo_sb || vbo_sb->mega_dynamic) {
        return false;
    }
    if (vbo_sb->mega_gen != vbo_sb->data_gen || vbo_sb->mega_epoch != tl.mega_vbo_epoch) {
        EnsureMegaVboResident(vbo_sb);
    }
    if (vbo_sb->mega_gen != vbo_sb->data_gen || vbo_sb->mega_epoch != tl.mega_vbo_epoch) {
        return false;
    }
    const uint32_t gpu_v_first = static_cast<uint32_t>(first);
    if (gpu_v_first + static_cast<uint32_t>(count) > vbo_sb->mega_vert_count) {
        return false;
    }

    // Committed to direct zero-transpose GPU batch submit!
    const bool profile_now = tl.profile_this_frame;
    std::chrono::steady_clock::time_point t0;
    uint64_t flush_ns_before = 0;
    if (profile_now) {
        t0 = std::chrono::steady_clock::now();
        flush_ns_before = tl.stats.flush_cpu_ns;
    }

    tl.stats.total_gl_draws++;
    tl.stats.anim_draws_in++;
    tl.stats.kind_in[static_cast<int>(ps->kind)]++;

    // Keep deferred VBO / VAO0 shadow state consistent for any later unbatched draw.
    if (!tl.vbo_synced || tl.bound_vbo != gl_vbo) {
        tl.bound_vbo = gl_vbo;
        tl.vbo_synced = true;
        tl.stats.suppressed_gl_calls++;
    }
    if (tl.vao0.attribs[0].vbo != gl_vbo) {
        tl.vao0.attribs[0].vbo = gl_vbo;
        tl.vao0.dirty_ptr_mask |= 1u;
        tl.stats.suppressed_gl_calls++;
    }

    if (tl.deferred_state_mask != 0) {
        FlushBatch(FlushReason::StateChange);
    }
    if (tl.batch_active && !tl.batch_is_gpu) {
        FlushBatch(tl.batch_is_ground ? FlushReason::KeyProg : FlushReason::StateChange);
    }

    bool key_unchanged = false;
    bool key_filled = false;
    bool merged_bloom_into_anim = false;
    ProgramState* upgraded_from_bloom_ps = nullptr;
    BatchKey& upgraded_from_bloom_key = tl.scratch_bloom_key;
    uint64_t upgraded_from_bloom_key_ver = 0;
    BatchKey& key = tl.scratch_key;

    if (tl.batch_active && tl.batch_ps == ps) {
        if (tl.batch_key_version == ps->batch_key_version) {
            const int u3 = ps->sampler_unit[3];
            const int u4 = ps->sampler_unit[4];
            const GLuint t3 = (ps->b_sampler[3] >= 0 && u3 >= 0 && u3 < kMaxTrackedTexUnits) ? tl.bound_tex_2d[u3] : 0;
            const GLuint t4 = (ps->b_sampler[4] >= 0 && u4 >= 0 && u4 < kMaxTrackedTexUnits) ? tl.bound_tex_2d[u4] : 0;
            key_unchanged = (t3 == tl.batch_key.textures[3] && t4 == tl.batch_key.textures[4]);
        }
        if (!key_unchanged) {
            FillBatchKey(key, ps, false);
            key_filled = true;
            if (!(tl.batch_key == key)) {
                FlushBatch(ClassifyKeyDiff(tl.batch_key, key));
            } else {
                tl.batch_key_version = ps->batch_key_version;
                key_unchanged = true;
            }
        }
    } else if (tl.batch_active && tl.batch_ps != nullptr) {
        // Cross-program merge for bloom pass: anim (prog 28) <-> anim_bloom (prog 58) with matching PV.
        if (tl.batch_ps->kind == ShaderKind::Anim && ps->kind == ShaderKind::AnimBloom &&
            tl.batch_ps->multi_mat_slots > 0 &&
            ps->is_triple_atlas == tl.batch_ps->is_triple_atlas &&
            memcmp(EnsureCachedPV(ps), tl.batch_key.batch_pv, sizeof(tl.batch_key.batch_pv)) == 0) {
            merged_bloom_into_anim = true;
        } else if (tl.batch_ps->kind == ShaderKind::AnimBloom && ps->kind == ShaderKind::Anim &&
                   ps->multi_mat_slots > 0 &&
                   ps->is_triple_atlas == tl.batch_ps->is_triple_atlas &&
                   tl.batch_tex_count <= ComputeEffectiveMaxTexSlots(ps) &&
                   memcmp(EnsureCachedPV(ps), tl.batch_key.batch_pv, sizeof(tl.batch_key.batch_pv)) == 0) {
            // Upgrade active AnimBloom batch in-place to Anim (prior bloom draws already carry m = kBloomMaskMatSlot).
            upgraded_from_bloom_ps = tl.batch_ps;
            upgraded_from_bloom_key = tl.batch_key;
            upgraded_from_bloom_key_ver = tl.batch_key_version;
            FillBatchKey(key, ps, false);
            key_filled = true;
            tl.batch_ps = ps;
            tl.batch_key = key;
            tl.batch_key_version = ps->batch_key_version;
            tl.batch_mat_count = 0;
            tl.last_mat_slot = -1;
            tl.last_mat_version = 0;
        } else {
            FillBatchKey(key, ps, false);
            key_filled = true;
            FlushBatch(ClassifyKeyDiff(tl.batch_key, key));
        }
    }

    if (tl.batch_active && tl.gpu_draws_count + 1u > MAX_GPU_BATCH_DRAWS) {
        if (upgraded_from_bloom_ps != nullptr) {
            tl.batch_ps = upgraded_from_bloom_ps;
            tl.batch_key = upgraded_from_bloom_key;
            tl.batch_key_version = upgraded_from_bloom_key_ver;
            upgraded_from_bloom_ps = nullptr;
        }
        merged_bloom_into_anim = false;
        FlushBatch(FlushReason::Capacity);
    }
    if (tl.gpu_insts.size() < MAX_GPU_BATCH_DRAWS || tl.tex_slot_stamp.empty()) {
        tl.EnsureScratchBuffers();
    }

    const int su0 = ps->sampler_unit[0];
    const int su1 = ps->sampler_unit[1];
    const int su5 = ps->sampler_unit[5];
    const bool triple = ps->is_triple_atlas;
    const GLuint draw_tex[3] = {
        (su0 >= 0 && su0 < kMaxTrackedTexUnits) ? tl.bound_tex_2d[su0] : 0,
        (su1 >= 0 && su1 < kMaxTrackedTexUnits) ? tl.bound_tex_2d[su1] : 0,
        (triple && su5 >= 0 && su5 < kMaxTrackedTexUnits) ? tl.bound_tex_2d[su5]
                                                          : ((su1 >= 0 && su1 < kMaxTrackedTexUnits) ? tl.bound_tex_2d[su1] : 0)
    };

    const bool use_multi_mat = (ps->multi_mat_slots > 0);
    int max_slots = ComputeEffectiveMaxTexSlots(merged_bloom_into_anim ? tl.batch_ps : ps);

    uint8_t os_mask = vbo_sb->mega_os_mask;
    if (os_mask > 1u && !vbo_sb->mega_chunk_os_mask.empty()) {
        const uint32_t c0 = gpu_v_first >> 5;
        const uint32_t c1 = (gpu_v_first + static_cast<uint32_t>(count) - 1u) >> 5;
        const uint32_t max_c = static_cast<uint32_t>(vbo_sb->mega_chunk_os_mask.size()) - 1u;
        const uint32_t ec = (c1 <= max_c) ? c1 : max_c;
        uint8_t m = 0;
        for (uint32_t ci = c0; ci <= ec; ++ci) {
            m |= vbo_sb->mega_chunk_os_mask[ci];
        }
        os_mask = (m != 0u) ? m : 1u;
    }
    if (os_mask == 0u) os_mask = 1u;

    for (int attempt = 0; attempt < 2; ++attempt) {
        if (!tl.batch_active) {
            if (!key_filled) {
                FillBatchKey(key, ps, false);
                key_filled = true;
            }
            merged_bloom_into_anim = false;
            upgraded_from_bloom_ps = nullptr;
            max_slots = ComputeEffectiveMaxTexSlots(ps);
            tl.batch_active = true;
            tl.batch_is_gpu = true;
            tl.batch_ps = ps;
            tl.batch_key = key;
            tl.batch_key_version = ps->batch_key_version;
            tl.gpu_draws_count = 0;
            tl.gpu_verts_count = 0;
            tl.batch_tex_count = 0;
            tl.batch_mat_count = 0;
            tl.last_mat_version = 0;
            tl.last_mat_slot = -1;
            tl.BumpBatchTexGen();
        }

        const int saved_tex_count = tl.batch_tex_count;
        const int saved_mat_count = tl.batch_mat_count;
        const int saved_last_mat_slot = tl.last_mat_slot;
        const uint64_t saved_last_mat_version = tl.last_mat_version;

        uint8_t out_m_u8 = (ps->kind == ShaderKind::AnimBloom) ? kBloomMaskMatSlot : 0u;
        if (use_multi_mat) {
            int mat_slot = -1;
            if (tl.last_mat_slot >= 0 && tl.last_mat_version == ps->mat_version) {
                mat_slot = tl.last_mat_slot;
            } else {
                for (int k = 0; k < tl.batch_mat_count; ++k) {
                    if (memcmp(&tl.batch_mat_params[k * 3], ps->params, sizeof(ps->params)) == 0 &&
                        memcmp(&tl.batch_mat_colour_xform[k * 16], ps->colour_xform, sizeof(ps->colour_xform)) == 0) {
                        mat_slot = k;
                        break;
                    }
                }
                if (mat_slot < 0) {
                    if (tl.batch_mat_count < ps->multi_mat_slots) {
                        mat_slot = tl.batch_mat_count++;
                        memcpy(&tl.batch_mat_params[mat_slot * 3], ps->params, sizeof(ps->params));
                        memcpy(&tl.batch_mat_colour_xform[mat_slot * 16], ps->colour_xform, sizeof(ps->colour_xform));
                    } else {
                        const FlushReason mr =
                            (memcmp(&tl.batch_mat_colour_xform[0], ps->colour_xform, sizeof(ps->colour_xform)) != 0)
                                ? FlushReason::KeyColour
                                : FlushReason::KeyParams;
                        FlushBatch(mr);
                        continue;
                    }
                }
                tl.last_mat_slot = mat_slot;
                tl.last_mat_version = ps->mat_version;
            }
            out_m_u8 = static_cast<uint8_t>(mat_slot);
        }

        int local_slot[3] = {-1, -1, -1};
        bool tex_overflow = false;
        uint8_t s0 = 0, s1 = 0, s2 = 0;
        if (os_mask & 1u) {
            s0 = static_cast<uint8_t>(ResolveTexSlot(draw_tex, 0, max_slots, local_slot, tex_overflow));
        }
        if (!tex_overflow && ((os_mask & 2u) || (!triple && (os_mask & 4u)))) {
            s1 = static_cast<uint8_t>(ResolveTexSlot(draw_tex, 1, max_slots, local_slot, tex_overflow));
        }
        if (!tex_overflow) {
            if (triple && (os_mask & 4u)) {
                s2 = static_cast<uint8_t>(ResolveTexSlot(draw_tex, 2, max_slots, local_slot, tex_overflow));
            } else {
                s2 = s1;
            }
        }

        if (tex_overflow) {
            if (upgraded_from_bloom_ps != nullptr) {
                tl.batch_ps = upgraded_from_bloom_ps;
                tl.batch_key = upgraded_from_bloom_key;
                tl.batch_key_version = upgraded_from_bloom_key_ver;
                upgraded_from_bloom_ps = nullptr;
            }
            tl.batch_tex_count = saved_tex_count;
            tl.batch_mat_count = saved_mat_count;
            tl.last_mat_slot = saved_last_mat_slot;
            tl.last_mat_version = saved_last_mat_version;
            FlushBatch(FlushReason::KeyTex);
            continue;
        }

        const size_t d_idx = tl.gpu_draws_count++;
        const uint32_t a_first = vbo_sb->mega_base_vert + gpu_v_first;
        if (tl.use_angle_multi_draw_anim) {
            tl.gpu_firsts[d_idx] = static_cast<GLint>(a_first);
            tl.gpu_counts[d_idx] = count;
        } else {
            tl.gpu_cmds[d_idx] = DrawArraysIndirectCmd{
                static_cast<GLuint>(count),
                1u,
                a_first,
                static_cast<GLuint>(d_idx)
            };
        }
        // Row-major MatrixW maps directly to the 3 affine rows without a 4x4 transpose!
        tl.gpu_insts[d_idx] = GpuDrawInstance{
            mw_rowmajor[0], mw_rowmajor[1], mw_rowmajor[3],
            mw_rowmajor[4], mw_rowmajor[5], mw_rowmajor[7],
            mw_rowmajor[8], mw_rowmajor[9], mw_rowmajor[11],
            s0, s1, s2, out_m_u8
        };
        tl.gpu_verts_count += static_cast<size_t>(count);
        tl.stats.batched_draws_in++;
        tl.stats.path_gpu_draws++;
        tl.stats.path_eng_fast_draws++;
        break;
    }

    if (profile_now) {
        auto t1 = std::chrono::steady_clock::now();
        const uint64_t total_ns = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count());
        const uint64_t flush_delta = tl.stats.flush_cpu_ns - flush_ns_before;
        tl.stats.batch_cpu_ns += (total_ns > flush_delta) ? (total_ns - flush_delta) : 0;
    }

    return true;
}

void OnEndOfFrame() {
    FlushBatch(FlushReason::EndOfFrame);
    DrainRetiredBuffers(false);
    if (tl.profile_this_frame) {
        tl.stats.profile_sampled_frames++;
    }
    tl.stats.frames++;
    tl.stats.window_frames++;
    if (tl.stats.frames % 60 == 0) {
        static thread_local auto s_last_cfg_poll = std::chrono::steady_clock::now();
        const auto cfg_now = std::chrono::steady_clock::now();
        if (std::chrono::duration<double>(cfg_now - s_last_cfg_poll).count() >= 1.0) {
            s_last_cfg_poll = cfg_now;
            RefreshModeFromEnvOrFile();
            RefreshProfileFromFile();
        }
    }
    const bool prof_on = g_profile_cpu.load(std::memory_order_relaxed);
    tl.profile_this_frame = prof_on && ((tl.stats.frames & kProfileSampleMask) == 0ULL);

    const BatchMode cur_mode = static_cast<BatchMode>(g_batch_mode.load(std::memory_order_relaxed));
    if (cur_mode != tl.active_atlas_mode) {
        LogMsg("[DSTBatch] Hot switch: %s -> %s", ModeName(tl.active_atlas_mode), ModeName(cur_mode));
        if (tl.active_atlas_mode == BatchMode::Dxt5Atlas) {
            tl.dxt5_atlas.DestroyGL(tl.batch_unit_tex, g_tex_caps.dedicated_slots,
                                    tl.active_tex_unit, g_tex_caps.dummy_array_tex);
        } else if (tl.active_atlas_mode == BatchMode::RtAtlas) {
            tl.rt_atlas.DestroyGL(tl.batch_unit_tex, g_tex_caps.dedicated_slots);
        }
        tl.active_atlas_mode = cur_mode;
    }

    if (cur_mode == BatchMode::Dxt5Atlas) {
        tl.dxt5_atlas.EndOfFrameMaintain(tl.stats.frames, g_tex_tracking, tl.active_tex_unit, tl.bound_tex_2d);
    } else if (cur_mode == BatchMode::RtAtlas) {
        RestoreGameVAOIfNeeded();
        ApplyDeferredStatesToGL();
        SyncProgramToGL();
        v4::RtSavedGLState saved_gl;
        saved_gl.fbo_known = tl.fbo_known;
        saved_gl.bound_fbo = tl.bound_fbo;
        saved_gl.vp_known = tl.vp_known;
        std::memcpy(saved_gl.viewport, tl.viewport, sizeof(saved_gl.viewport));
        saved_gl.sc_known = tl.sc_known;
        std::memcpy(saved_gl.scissor, tl.scissor, sizeof(saved_gl.scissor));
        saved_gl.has_color_mask = tl.gl_state.has_color_mask;
        saved_gl.cm[0] = tl.gl_state.cm_r;
        saved_gl.cm[1] = tl.gl_state.cm_g;
        saved_gl.cm[2] = tl.gl_state.cm_b;
        saved_gl.cm[3] = tl.gl_state.cm_a;
        saved_gl.has_depth_mask = tl.gl_state.has_depth_mask;
        saved_gl.depth_mask = tl.gl_state.depth_mask;
        saved_gl.blend = tl.gl_state.caps[0];
        saved_gl.depth_test = tl.gl_state.caps[1];
        saved_gl.cull_face = tl.gl_state.caps[2];
        saved_gl.scissor_test = tl.gl_state.caps[3];
        saved_gl.stencil_test = tl.gl_state.caps[4];

        auto restore_vao0 = [&]() {
            for (GLuint idx = 0; idx < 2; ++idx) {
                const AttribDesc& a = tl.vao0.attribs[idx];
                if (a.enabled) {
                    real_glEnableVertexAttribArray(idx);
                    real_glBindBuffer(GL_ARRAY_BUFFER, a.vbo);
                    real_glVertexAttribPointer(idx, a.size, a.type, a.normalized, a.stride, a.ptr);
                } else {
                    real_glDisableVertexAttribArray(idx);
                }
            }
            real_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, tl.vao0.elem_buffer);
            tl.gl_array_buffer = tl.bound_vbo;
            tl.gl_vbo_known = true;
        };
        tl.rt_atlas.TickEndOfFrame(
            tl.stats.frames, g_tex_tracking,
            tl.batch_unit_tex, g_tex_caps.dedicated_slots,
            tl.active_tex_unit, tl.bound_tex_2d,
            tl.bound_vao, tl.bound_vbo, tl.bound_ibo, tl.gl_program,
            saved_gl,
            restore_vao0);
    }

    if (tl.stats.frames % 60 == 0) {
        auto now = std::chrono::steady_clock::now();
        double sec = std::chrono::duration<double>(now - tl.stats.window_start).count();
        if (!prof_on) {
            if (sec >= 2.0) {
                tl.stats.window_frames = 0;
                tl.stats.profile_sampled_frames = 0;
                tl.stats.total_gl_draws = 0;
                tl.stats.anim_draws_in = 0;
                tl.stats.pig_draws_in = 0;
                tl.stats.batched_draws_in = 0;
                tl.stats.pig_batches_out = 0;
                tl.stats.pig_verts_out = 0;
                tl.stats.total_batch_tex_slots = 0;
                tl.stats.total_batch_mat_slots = 0;
                tl.stats.atlas_hits = 0;
                tl.stats.atlas_misses = 0;
                tl.stats.suppressed_gl_calls = 0;
                tl.stats.batch_cpu_ns = 0;
                tl.stats.flush_cpu_ns = 0;
                tl.stats.path_quad_draws = 0;
                tl.stats.path_lin_draws = 0;
                tl.stats.path_idx_draws = 0;
                tl.stats.path_gpu_draws = 0;
                tl.stats.path_eng_fast_draws = 0;
                tl.stats.path_ground_draws = 0;
                tl.stats.linear_batches_out = 0;
                tl.stats.gpu_batches_out = 0;
                tl.stats.ground_batches_out = 0;
                tl.stats.unbatched_da = 0;
                tl.stats.unbatched_de = 0;
                tl.stats.buf_data_calls = 0;
                tl.stats.buf_del_calls = 0;
                memset(tl.stats.kind_in, 0, sizeof(tl.stats.kind_in));
                memset(tl.stats.flush_reasons, 0, sizeof(tl.stats.flush_reasons));
                tl.stats.window_start = now;
            }
            return;
        }
        if (sec < 2.0) {
            return;
        }
        const double f = (tl.stats.window_frames > 0) ? static_cast<double>(tl.stats.window_frames) : 1.0;
        const double pf = (tl.stats.profile_sampled_frames > 0)
                              ? static_cast<double>(tl.stats.profile_sampled_frames)
                              : f;
        const double fps = (sec > 0.0) ? (f / sec) : 0.0;
        const uint64_t saved = (tl.stats.batched_draws_in >= tl.stats.pig_batches_out)
                                   ? (tl.stats.batched_draws_in - tl.stats.pig_batches_out)
                                   : 0;
        const double avg_v = (tl.stats.pig_batches_out > 0)
                                 ? (static_cast<double>(tl.stats.pig_verts_out) / tl.stats.pig_batches_out)
                                 : 0.0;
        const double avg_tex = (tl.stats.pig_batches_out > 0)
                                   ? (static_cast<double>(tl.stats.total_batch_tex_slots) / tl.stats.pig_batches_out)
                                   : 0.0;
        const double avg_mat = (tl.stats.pig_batches_out > 0)
                                   ? (static_cast<double>(tl.stats.total_batch_mat_slots) / tl.stats.pig_batches_out)
                                   : 0.0;
        const uint64_t total_cpu_ns = tl.stats.flush_cpu_ns + tl.stats.batch_cpu_ns;
        const auto* fr = tl.stats.flush_reasons;

        char atlas_buf[160] = {};
        const uint64_t atlas_total = tl.stats.atlas_hits + tl.stats.atlas_misses;
        const double hit_pct = (atlas_total > 0)
                                   ? (100.0 * static_cast<double>(tl.stats.atlas_hits) / static_cast<double>(atlas_total))
                                   : 0.0;
        if (cur_mode == BatchMode::Dxt5Atlas) {
            std::snprintf(atlas_buf, sizeof(atlas_buf),
                          " | dxt5(res=%zu,hit=%.1f%%,up=%llu,ev=%llu)",
                          tl.dxt5_atlas.residents.size(), hit_pct,
                          static_cast<unsigned long long>(tl.dxt5_atlas.total_uploads),
                          static_cast<unsigned long long>(tl.dxt5_atlas.total_evictions));
        } else if (cur_mode == BatchMode::RtAtlas) {
            std::snprintf(atlas_buf, sizeof(atlas_buf),
                          " | rt(res=%zu,%d/%dt,hit=%.1f%%,blits=%llu,ev=%llu)",
                          tl.rt_atlas.residents.size(),
                          tl.rt_atlas.TilesUsedEquiv(),
                          tl.rt_atlas.TotalTilesEquiv(),
                          hit_pct,
                          static_cast<unsigned long long>(tl.rt_atlas.total_blits),
                          static_cast<unsigned long long>(tl.rt_atlas.total_evicts));
        }

        LogMsg("[DSTBatch] mode=%s | FPS=%.1f | total_draws/f=%.1f | anim_in/f=%.1f "
               "(anim=%.0f, skin=%.0f, bloom=%.0f, bloom_skin=%.0f) | batched_in/f=%.1f -> batches_out/f=%.1f (gpu_b=%.0f,gnd_b=%.0f,lin_b=%.0f) | saved/f=%.1f | avg_tex/b=%.2f | avg_mat/b=%.2f%s | "
               "suppressed_gl/f=%.1f | batch_cpu_ms/f=%.3f | flush_ms/f=%.3f | avg_verts=%.1f | "
               "paths(gpu=%.0f,eng=%.0f,gnd=%.0f,q=%.0f,lin=%.0f,idx=%.0f,unb_da=%.0f,unb_de=%.0f) | buf(data=%.0f,del=%.0f) | "
               "flushes(prog=%.0f,tex=%.0f,pv=%.0f,col=%.0f,par=%.0f,cap=%.0f,st=%.0f,oth=%.0f,eof=%.0f)",
               ModeName(cur_mode),
               fps,
               tl.stats.total_gl_draws / f,
               tl.stats.anim_draws_in / f,
               tl.stats.kind_in[1] / f,
               tl.stats.kind_in[2] / f,
               tl.stats.kind_in[3] / f,
               tl.stats.kind_in[4] / f,
               tl.stats.batched_draws_in / f,
               tl.stats.pig_batches_out / f,
               tl.stats.gpu_batches_out / f,
               tl.stats.ground_batches_out / f,
               tl.stats.linear_batches_out / f,
               saved / f,
               avg_tex,
               avg_mat,
               atlas_buf,
               tl.stats.suppressed_gl_calls / f,
               (total_cpu_ns / 1000000.0) / pf,
               (tl.stats.flush_cpu_ns / 1000000.0) / pf,
               avg_v,
               tl.stats.path_gpu_draws / f,
               tl.stats.path_eng_fast_draws / f,
               tl.stats.path_ground_draws / f,
               tl.stats.path_quad_draws / f,
               tl.stats.path_lin_draws / f,
               tl.stats.path_idx_draws / f,
               tl.stats.unbatched_da / f,
               tl.stats.unbatched_de / f,
               tl.stats.buf_data_calls / f,
               tl.stats.buf_del_calls / f,
               fr[0] / f, fr[1] / f, fr[2] / f, fr[3] / f, fr[4] / f,
               fr[5] / f, fr[6] / f, fr[7] / f, fr[8] / f);

        tl.stats.window_frames = 0;
        tl.stats.profile_sampled_frames = 0;
        tl.stats.total_gl_draws = 0;
        tl.stats.anim_draws_in = 0;
        tl.stats.pig_draws_in = 0;
        tl.stats.batched_draws_in = 0;
        tl.stats.pig_batches_out = 0;
        tl.stats.pig_verts_out = 0;
        tl.stats.total_batch_tex_slots = 0;
        tl.stats.total_batch_mat_slots = 0;
        tl.stats.atlas_hits = 0;
        tl.stats.atlas_misses = 0;
        tl.stats.suppressed_gl_calls = 0;
        tl.stats.batch_cpu_ns = 0;
        tl.stats.flush_cpu_ns = 0;
        tl.stats.path_quad_draws = 0;
        tl.stats.path_lin_draws = 0;
        tl.stats.path_idx_draws = 0;
        tl.stats.path_gpu_draws = 0;
        tl.stats.path_eng_fast_draws = 0;
        tl.stats.path_ground_draws = 0;
        tl.stats.linear_batches_out = 0;
        tl.stats.gpu_batches_out = 0;
        tl.stats.ground_batches_out = 0;
        tl.stats.unbatched_da = 0;
        tl.stats.unbatched_de = 0;
        tl.stats.buf_data_calls = 0;
        tl.stats.buf_del_calls = 0;
        memset(tl.stats.kind_in, 0, sizeof(tl.stats.kind_in));
        memset(tl.stats.flush_reasons, 0, sizeof(tl.stats.flush_reasons));
        tl.stats.window_start = now;
    }
}

// -----------------------------------------------------------------------------
// Hooked OpenGL Entry Points
// -----------------------------------------------------------------------------

void DST_GL_APIENTRY Hook_glActiveTexture(GLenum texture) {
    dst::host::EnsureInitFast();
    const int unit = static_cast<int>(texture - GL_TEXTURE0);
    if (unit >= 0 && unit < kMaxTrackedTexUnits) {
        if (tl.active_tex_synced && tl.active_tex_unit == unit) {
            tl.stats.suppressed_gl_calls++;
            return;
        }
        tl.active_tex_unit = unit;
        tl.active_tex_synced = true;
    }
    if (real_glActiveTexture) real_glActiveTexture(texture);
}

void DST_GL_APIENTRY Hook_glBindTexture(GLenum target, GLuint texture) {
    dst::host::EnsureInitFast();
    if (target == GL_TEXTURE_2D && tl.active_tex_unit >= 0 && tl.active_tex_unit < kMaxTrackedTexUnits) {
        if (tl.tex_synced[tl.active_tex_unit] && tl.bound_tex_2d[tl.active_tex_unit] == texture) {
            tl.stats.suppressed_gl_calls++;
            return;
        }
        if (tl.batch_active && tl.batch_is_ground) {
            FlushBatch(FlushReason::KeyTex);
        }
        tl.bound_tex_2d[tl.active_tex_unit] = texture;
        tl.tex_synced[tl.active_tex_unit] = true;
        if (tl.active_tex_unit >= 6 && tl.active_tex_unit < 6 + kMaxDedicatedTexSlots) {
            tl.batch_unit_tex[tl.active_tex_unit - 6] = texture;
        }
    }
    real_glBindTexture(target, texture);
}

void DST_GL_APIENTRY Hook_glDeleteTextures(GLsizei n, const GLuint* textures) {
    dst::host::EnsureInitFast();
    FlushBatch(FlushReason::StateChange);
    if (textures && n > 0) {
        for (GLsizei i = 0; i < n; ++i) {
            const GLuint t = textures[i];
            MarkPigmanTex(t, false);
            tl.dxt5_atlas.InvalidateTexture(t);
            tl.rt_atlas.InvalidateTexture(t);
            g_tex_tracking.OnDeleteTexture(t);
            for (int u = 0; u < kMaxTrackedTexUnits; ++u) {
                if (tl.bound_tex_2d[u] == t) {
                    tl.bound_tex_2d[u] = 0;
                    tl.tex_synced[u] = false;
                }
            }
            for (int s = 0; s < kMaxDedicatedTexSlots; ++s) {
                if (tl.batch_unit_tex[s] == t) {
                    tl.batch_unit_tex[s] = 0;
                }
            }
        }
    }
    real_glDeleteTextures(n, textures);
}

void DST_GL_APIENTRY Hook_glTexImage2D(GLenum target, GLint level, GLint internalformat, GLsizei width, GLsizei height, GLint border, GLenum format, GLenum type, const GLvoid* pixels) {
    dst::host::EnsureInitFast();
    FlushBatch(FlushReason::StateChange);
    if (target == GL_TEXTURE_2D && tl.active_tex_unit >= 0 && tl.active_tex_unit < kMaxTrackedTexUnits) {
        const GLuint tex = tl.bound_tex_2d[tl.active_tex_unit];
        if (tex != 0) {
            tl.dxt5_atlas.InvalidateTexture(tex);
            tl.rt_atlas.InvalidateTexture(tex);
            g_tex_tracking.OnTexImage2D(tex, level, width, height, pixels != nullptr);
        }
    }
    real_glTexImage2D(target, level, internalformat, width, height, border, format, type, pixels);
}

void DST_GL_APIENTRY Hook_glCompressedTexImage2D(GLenum target, GLint level, GLenum internalformat, GLsizei width, GLsizei height, GLint border, GLsizei imageSize, const GLvoid* data) {
    dst::host::EnsureInitFast();
    FlushBatch(FlushReason::StateChange);
    if (target == GL_TEXTURE_2D && tl.active_tex_unit >= 0 && tl.active_tex_unit < kMaxTrackedTexUnits) {
        const GLuint tex = tl.bound_tex_2d[tl.active_tex_unit];
        CheckAndTagPigmanMip(tex, width, height, imageSize, data);
        if (tex != 0) {
            const bool was_dxt5_res = (tl.dxt5_atlas.FindResident(tex) != nullptr);
            if (level == 0 || was_dxt5_res) {
                tl.dxt5_atlas.InvalidateTexture(tex);
            }
            tl.rt_atlas.InvalidateTexture(tex);
            g_tex_tracking.OnCompressedTexImage2D(tex, level, internalformat, width, height, imageSize, data, was_dxt5_res);
        }
    }
    if (real_glCompressedTexImage2D) {
        real_glCompressedTexImage2D(target, level, internalformat, width, height, border, imageSize, data);
    }
}

void DST_GL_APIENTRY Hook_glCompressedTexSubImage2D(GLenum target, GLint level, GLint xoffset, GLint yoffset, GLsizei width, GLsizei height, GLenum format, GLsizei imageSize, const GLvoid* data) {
    dst::host::EnsureInitFast();
    FlushBatch(FlushReason::StateChange);
    if (target == GL_TEXTURE_2D && tl.active_tex_unit >= 0 && tl.active_tex_unit < kMaxTrackedTexUnits) {
        const GLuint tex = tl.bound_tex_2d[tl.active_tex_unit];
        if (xoffset == 0 && yoffset == 0) {
            CheckAndTagPigmanMip(tex, width, height, imageSize, data);
        }
        if (tex != 0 && !tl.dxt5_atlas.IsAtlasTex(tex)) {
            const bool was_dxt5_res = (tl.dxt5_atlas.FindResident(tex) != nullptr);
            g_tex_tracking.OnCompressedTexSubImage2D(
                tex, level, xoffset, yoffset, width, height, format, imageSize, data, was_dxt5_res);
            if (level == 0 || was_dxt5_res || xoffset != 0 || yoffset != 0) {
                tl.dxt5_atlas.InvalidateTexture(tex);
            }
            tl.rt_atlas.InvalidateTexture(tex);
        }
    }
    if (real_glCompressedTexSubImage2D) {
        real_glCompressedTexSubImage2D(target, level, xoffset, yoffset, width, height, format, imageSize, data);
    }
}

void DST_GL_APIENTRY Hook_glTexSubImage2D(GLenum target, GLint level, GLint xoffset, GLint yoffset, GLsizei width, GLsizei height, GLenum format, GLenum type, const GLvoid* pixels) {
    dst::host::EnsureInitFast();
    FlushBatch(FlushReason::StateChange);
    if (target == GL_TEXTURE_2D && tl.active_tex_unit >= 0 && tl.active_tex_unit < kMaxTrackedTexUnits) {
        const GLuint tex = tl.bound_tex_2d[tl.active_tex_unit];
        if (tex != 0) {
            tl.dxt5_atlas.InvalidateTexture(tex);
            tl.rt_atlas.InvalidateTexture(tex);
            g_tex_tracking.OnTexSubImage2D(tex, level, width, height);
        }
    }
    real_glTexSubImage2D(target, level, xoffset, yoffset, width, height, format, type, pixels);
}

GLuint DST_GL_APIENTRY Hook_glCreateShader(GLenum shaderType) {
    dst::host::EnsureInitFast();
    GLuint s = real_glCreateShader(shaderType);
    if (s) {
        std::lock_guard<std::mutex> lk(g_prog_mutex);
        g_shaders[s] = ShaderInfo{shaderType, ""};
    }
    return s;
}

void DST_GL_APIENTRY Hook_glShaderSource(GLuint shader, GLsizei count, const GLchar* const* string, const GLint* length) {
    dst::host::EnsureInitFast();
    if (string && count > 0) {
        std::string combined;
        for (GLsizei i = 0; i < count; ++i) {
            if (!string[i]) continue;
            if (length && length[i] >= 0) combined.append(string[i], static_cast<size_t>(length[i]));
            else combined.append(string[i]);
        }
        std::lock_guard<std::mutex> lk(g_prog_mutex);
        g_shaders[shader].source = std::move(combined);
    }
    real_glShaderSource(shader, count, string, length);
}

void DST_GL_APIENTRY Hook_glDeleteShader(GLuint shader) {
    dst::host::EnsureInitFast();
    {
        std::lock_guard<std::mutex> lk(g_prog_mutex);
        g_shaders.erase(shader);
    }
    real_glDeleteShader(shader);
}

GLuint DST_GL_APIENTRY Hook_glCreateProgram(void) {
    dst::host::EnsureInitFast();
    GLuint p = real_glCreateProgram();
    if (p) {
        std::lock_guard<std::mutex> lk(g_prog_mutex);
        GetOrCreateProgramStateLocked(p);
    }
    return p;
}

void DST_GL_APIENTRY Hook_glAttachShader(GLuint program, GLuint shader) {
    dst::host::EnsureInitFast();
    {
        std::lock_guard<std::mutex> lk(g_prog_mutex);
        ProgramState* ps = GetOrCreateProgramStateLocked(program);
        auto it = g_shaders.find(shader);
        if (it != g_shaders.end()) {
            if (it->second.type == GL_VERTEX_SHADER) ps->vs_shader = shader;
            else if (it->second.type == GL_FRAGMENT_SHADER) ps->fs_shader = shader;
        }
    }
    real_glAttachShader(program, shader);
}

void DST_GL_APIENTRY Hook_glLinkProgram(GLuint program) {
    dst::host::EnsureInitFast();
    if (tl.batch_active && tl.batch_ps && tl.batch_ps->orig_prog == program) {
        FlushBatch(FlushReason::StateChange);
    }
    dst::engine_opt::OnLinkProgram(program);
    real_glLinkProgram(program);

    GLint ok_link = 0;
    real_glGetProgramiv(program, GL_LINK_STATUS, &ok_link);
    if (!ok_link) return;

    std::lock_guard<std::mutex> lk(g_prog_mutex);
    ProgramState* ps = GetOrCreateProgramStateLocked(program);
    auto it_vs = g_shaders.find(ps->vs_shader);
    auto it_fs = g_shaders.find(ps->fs_shader);
    if (it_vs != g_shaders.end() && it_fs != g_shaders.end()) {
        ShaderKind k = ClassifyProgram(it_vs->second.source, it_fs->second.source);
        ps->kind = k;
        ps->dirty_mask = 0;
        ps->dirty_sampler_mask = 0;
        ps->dirty_bones_mask = 0;
        ps->init_mask = 0;
        ps->init_sampler_mask = 0;
        ps->init_bones_mask = 0;
        ps->pv_cache_valid = false;
        ps->batch_uniforms_synced = false;
        ps->batch_tex_uniforms_bound = false;
        ps->last_batch_mat_params_cnt = 0;
        ps->last_batch_mat_cxform_cnt = 0;
        ps->gpu_prog.uniforms_synced = false;
        ps->gpu_prog.tex_uniforms_bound = false;
        ps->gpu_prog.last_mat_params_cnt = 0;
        ps->gpu_prog.last_mat_cxform_cnt = 0;
        ++ps->batch_key_version;
        ++ps->mat_version;
        ps->ground_pos_loc = -1;
        ps->ground_uv_loc = -1;
        ps->ground_mw_loc = -1;
        ps->ground_mpvw_loc = -1;
        ps->ground_mw_valid = false;
        ps->ground_mpvw_valid = false;
        if (k == ShaderKind::Ground) {
            ps->ground_pos_loc = real_glGetAttribLocation(program, "POSITION");
            ps->ground_uv_loc = real_glGetAttribLocation(program, "TEXCOORD0");
            ps->ground_mw_loc = real_glGetUniformLocation(program, "MatrixW");
            ps->ground_mpvw_loc = real_glGetUniformLocation(program, "MatrixPVW");
            LogMsg("[DSTBatch] Recognized program %u as ground (POS=%d, UV=%d, MW=%d, MPVW=%d)",
                   program, ps->ground_pos_loc, ps->ground_uv_loc, ps->ground_mw_loc, ps->ground_mpvw_loc);
        } else if (IsAnimKind(k)) {
            if (ps->batch_prog) {
                if (tl.gl_program == ps->batch_prog) {
                    tl.gl_program = 0;
                    tl.gl_prog_synced = false;
                }
                real_glDeleteProgram(ps->batch_prog);
                ps->batch_prog = 0;
            }
            if (ps->gpu_prog.prog) {
                if (tl.gl_program == ps->gpu_prog.prog) {
                    tl.gl_program = 0;
                    tl.gl_prog_synced = false;
                }
                real_glDeleteProgram(ps->gpu_prog.prog);
                ps->gpu_prog.prog = 0;
            }
            ps->is_triple_atlas = HasDefine(it_fs->second.source, "TRIPLE_ATLAS");
            ps->multi_tex_slots = 0;
            ps->multi_mat_slots = 0;
            ps->uses_es3_array_sampler = false;
            ps->batch_prog = CompileBatchProgram(k, it_vs->second.source, it_fs->second.source,
                                                 tl.active_tex_unit,
                                                 &ps->multi_tex_slots, &ps->multi_mat_slots,
                                                 &ps->uses_es3_array_sampler,
                                                 &ps->gpu_prog.prog);
            MapProgramUniforms(ps);
            LogMsg("[DSTBatch] Recognized program %u as %s (batch_prog=%u, gpu_prog=%u, POS2D_UV=%d, multi_tex=%d, multi_mat=%d, triple=%d, es3_arr=%d)",
                   program, ShaderKindName(k), ps->batch_prog, ps->gpu_prog.prog, ps->orig_pos2d_uv_loc,
                   ps->multi_tex_slots, ps->multi_mat_slots, ps->is_triple_atlas ? 1 : 0,
                   ps->uses_es3_array_sampler ? 1 : 0);
        }
        if (tl.bound_program == program) {
            tl.bound_ps = ps;
        }
    }
}

void DST_GL_APIENTRY Hook_glDeleteProgram(GLuint program) {
    dst::host::EnsureInitFast();
    FlushBatch(FlushReason::StateChange);
    if (tl.batch_ps && tl.batch_ps->orig_prog == program) {
        tl.batch_ps = nullptr;
        tl.batch_key_version = 0;
    }
    if (tl.bound_program == program) {
        tl.bound_program = 0;
        tl.bound_ps = nullptr;
        tl.prog_synced = false;
    }
    if (tl.gl_program == program) {
        tl.gl_program = 0;
        tl.gl_prog_synced = false;
    }
    {
        std::lock_guard<std::mutex> lk(g_prog_mutex);
        if (program < kFastProgSlots) {
            g_prog_table[program].store(nullptr, std::memory_order_release);
        }
        auto it = g_programs.find(program);
        if (it != g_programs.end()) {
            if (it->second->batch_prog) {
                if (tl.gl_program == it->second->batch_prog) {
                    tl.gl_program = 0;
                    tl.gl_prog_synced = false;
                }
                real_glDeleteProgram(it->second->batch_prog);
            }
            if (it->second->gpu_prog.prog) {
                if (tl.gl_program == it->second->gpu_prog.prog) {
                    tl.gl_program = 0;
                    tl.gl_prog_synced = false;
                }
                real_glDeleteProgram(it->second->gpu_prog.prog);
            }
            delete it->second;
            g_programs.erase(it);
        }
    }
    dst::engine_opt::OnDeleteProgram(program);
    real_glDeleteProgram(program);
}

void DST_GL_APIENTRY Hook_glUseProgram(GLuint program) {
    dst::host::EnsureInitFast();
    if (tl.prog_synced && tl.bound_program == program) {
        tl.stats.suppressed_gl_calls++;
        return;
    }
    if (tl.batch_active && tl.batch_is_ground) {
        FlushBatch(FlushReason::KeyProg);
    }
    tl.bound_program = program;
    tl.bound_ps = FindProgramState(program);
    tl.prog_synced = true;
    const bool is_non_anim = (!tl.bound_ps || !IsAnimKind(tl.bound_ps->kind));
    if (!tl.batch_active) {
        if (is_non_anim) {
            RestoreGameVAOIfNeeded();
        }
        SyncProgramToGL();
    } else if (is_non_anim) {
        // Switching to a non-Anim program means no more Anim draws can append to the active batch;
        // flush and restore GL program/VAO immediately so any unhooked uniform calls target `program`.
        FlushBatch(FlushReason::NonPigOrOther);
    }
}

GLint DST_GL_APIENTRY Hook_glGetUniformLocation(GLuint program, const GLchar* name) {
    dst::host::EnsureInitFast();
    return real_glGetUniformLocation(program, name);
}

GLint DST_GL_APIENTRY Hook_glGetAttribLocation(GLuint program, const GLchar* name) {
    dst::host::EnsureInitFast();
    return real_glGetAttribLocation(program, name);
}

// Returns true if handled/deferred (caller should skip calling real_glUniform*)
static bool DeferUniformInt(GLint loc, GLsizei count, const GLint* v) {
    ProgramState* ps = tl.bound_ps;
    if (!ps && tl.bound_program != 0) {
        ps = FindProgramState(tl.bound_program);
        tl.bound_ps = ps;
    }
    if (!ps || !IsAnimKind(ps->kind) || loc < 0 || !v || count <= 0) return false;
    ProgramState::UTag tag = ps->LookupLoc(loc);
    int t = static_cast<int>(tag);
    int s0 = static_cast<int>(ProgramState::UTag::Sampler0);
    if (t >= s0 && t < s0 + 6) {
        int base = t - s0;
        for (GLsizei i = 0; i < count && (base + i) < 6; ++i) {
            uint8_t sbit = static_cast<uint8_t>(1u << (base + i));
            if ((ps->init_sampler_mask & sbit) == 0 || ps->sampler_unit[base + i] != v[i]) {
                ps->sampler_unit[base + i] = v[i];
                ps->init_sampler_mask |= sbit;
                ps->dirty_mask |= DIRTY_SAMPLER;
                ps->dirty_sampler_mask |= sbit;
                ++ps->batch_key_version;
            }
        }
        tl.stats.suppressed_gl_calls++;
        return true;
    }
    return false;
}

static bool DeferUniformFloat(GLint loc, int vec_size, GLsizei count, const GLfloat* v) {
    ProgramState* ps = tl.bound_ps;
    if (!ps && tl.bound_program != 0) {
        ps = FindProgramState(tl.bound_program);
        tl.bound_ps = ps;
    }
    if (!ps || !IsAnimKind(ps->kind) || loc < 0 || !v || count <= 0) return false;
    ProgramState::UTag tag = ps->LookupLoc(loc);
    if (tag == ProgramState::UTag::None) return false;

    const int ti = static_cast<int>(tag);
    const int b0 = static_cast<int>(ProgramState::UTag::FastAnimBone0);
    if (ti >= b0 && ti < b0 + 64 && vec_size == 4) {
        const int base = ti - b0;
        GLsizei copy_cnt = count;
        if (base + copy_cnt > 64) copy_cnt = 64 - base;
        if (copy_cnt > 0) {
            float* dst = &ps->fastanim_bones[base * 4];
            bool any_changed = false;
            for (GLsizei i = 0; i < copy_cnt; ++i) {
                uint64_t bbit = (1ULL << (base + i));
                const float* src_bone = v + i * 4;
                float* dst_bone = dst + i * 4;
                if ((ps->init_bones_mask & bbit) == 0 || memcmp(dst_bone, src_bone, 4 * sizeof(float)) != 0) {
                    memcpy(dst_bone, src_bone, 4 * sizeof(float));
                    ps->init_bones_mask |= bbit;
                    ps->dirty_bones_mask |= bbit;
                    any_changed = true;
                }
            }
            if (any_changed) {
                ps->dirty_mask |= DIRTY_FASTANIM_BONES;
            }
        }
        tl.stats.suppressed_gl_calls++;
        return true;
    }

    auto cache_vec = [&](float* dst, size_t bytes, uint32_t bit, bool bump_key) -> bool {
        if ((ps->init_mask & bit) == 0 || memcmp(dst, v, bytes) != 0) {
            memcpy(dst, v, bytes);
            ps->init_mask |= bit;
            ps->dirty_mask |= bit;
            if (bump_key) ++ps->batch_key_version;
            if (bit == DIRTY_PARAMS) ++ps->mat_version;
        }
        tl.stats.suppressed_gl_calls++;
        return true;
    };

    switch (tag) {
        case ProgramState::UTag::Params:
            if (vec_size == 3) return cache_vec(ps->params, sizeof(ps->params), DIRTY_PARAMS, ps->multi_mat_slots == 0);
            break;
        case ProgramState::UTag::FloatParams:
            if (vec_size == 3) return cache_vec(ps->float_params, sizeof(ps->float_params), DIRTY_FLOAT_PARAMS, true);
            break;
        case ProgramState::UTag::LightmapExtents:
            if (vec_size == 4) return cache_vec(ps->lightmap_extents, sizeof(ps->lightmap_extents), DIRTY_LIGHTMAP, true);
            break;
        case ProgramState::UTag::OceanExtents:
            if (vec_size == 4) return cache_vec(ps->ocean_extents, sizeof(ps->ocean_extents), DIRTY_OCEAN_EXT, true);
            break;
        case ProgramState::UTag::OceanBlend:
            if (vec_size == 4) return cache_vec(ps->ocean_blend, sizeof(ps->ocean_blend), DIRTY_OCEAN_BLEND, true);
            break;
        case ProgramState::UTag::TimeParams:
            if (vec_size == 4) return cache_vec(ps->timeparams, sizeof(ps->timeparams), DIRTY_TIMEPARAMS, true);
            break;
        case ProgramState::UTag::CameraRight:
            if (vec_size == 3) return cache_vec(ps->cameraright, sizeof(ps->cameraright), DIRTY_CAMERARIGHT, true);
            break;
        default:
            break;
    }
    return false;
}

void DST_GL_APIENTRY Hook_glUniform1i(GLint location, GLint v0) {
    dst::host::EnsureInitFast();
    if (DeferUniformInt(location, 1, &v0)) return;
    if (tl.batch_active && tl.batch_is_ground) FlushBatch(FlushReason::StateChange);
    SyncProgramToGL();
    real_glUniform1i(location, v0);
}

void DST_GL_APIENTRY Hook_glUniform1iv(GLint location, GLsizei count, const GLint* value) {
    dst::host::EnsureInitFast();
    if (DeferUniformInt(location, count, value)) return;
    if (tl.batch_active && tl.batch_is_ground) FlushBatch(FlushReason::StateChange);
    SyncProgramToGL();
    real_glUniform1iv(location, count, value);
}

void DST_GL_APIENTRY Hook_glUniform1f(GLint location, GLfloat v0) {
    dst::host::EnsureInitFast();
    if (tl.batch_active && tl.batch_is_ground) FlushBatch(FlushReason::StateChange);
    SyncProgramToGL();
    if (real_glUniform1f) real_glUniform1f(location, v0);
}

void DST_GL_APIENTRY Hook_glUniform1fv(GLint location, GLsizei count, const GLfloat* value) {
    dst::host::EnsureInitFast();
    if (tl.batch_active && tl.batch_is_ground) FlushBatch(FlushReason::StateChange);
    SyncProgramToGL();
    if (real_glUniform1fv) real_glUniform1fv(location, count, value);
}

void DST_GL_APIENTRY Hook_glUniform2fv(GLint location, GLsizei count, const GLfloat* value) {
    dst::host::EnsureInitFast();
    if (tl.batch_active && tl.batch_is_ground) FlushBatch(FlushReason::StateChange);
    SyncProgramToGL();
    if (real_glUniform2fv) real_glUniform2fv(location, count, value);
}

void DST_GL_APIENTRY Hook_glUniform3f(GLint location, GLfloat v0, GLfloat v1, GLfloat v2) {
    dst::host::EnsureInitFast();
    float arr[3] = {v0, v1, v2};
    if (DeferUniformFloat(location, 3, 1, arr)) return;
    if (tl.batch_active && tl.batch_is_ground) FlushBatch(FlushReason::StateChange);
    SyncProgramToGL();
    if (real_glUniform3f) real_glUniform3f(location, v0, v1, v2);
}

void DST_GL_APIENTRY Hook_glUniform3fv(GLint location, GLsizei count, const GLfloat* value) {
    dst::host::EnsureInitFast();
    if (DeferUniformFloat(location, 3, count, value)) return;
    if (tl.batch_active && tl.batch_is_ground) FlushBatch(FlushReason::StateChange);
    SyncProgramToGL();
    real_glUniform3fv(location, count, value);
}

void DST_GL_APIENTRY Hook_glUniform4f(GLint location, GLfloat v0, GLfloat v1, GLfloat v2, GLfloat v3) {
    dst::host::EnsureInitFast();
    float arr[4] = {v0, v1, v2, v3};
    if (DeferUniformFloat(location, 4, 1, arr)) return;
    if (tl.batch_active && tl.batch_is_ground) FlushBatch(FlushReason::StateChange);
    SyncProgramToGL();
    if (real_glUniform4f) real_glUniform4f(location, v0, v1, v2, v3);
}

void DST_GL_APIENTRY Hook_glUniform4fv(GLint location, GLsizei count, const GLfloat* value) {
    dst::host::EnsureInitFast();
    if (DeferUniformFloat(location, 4, count, value)) return;
    if (tl.batch_active && tl.batch_is_ground) FlushBatch(FlushReason::StateChange);
    SyncProgramToGL();
    real_glUniform4fv(location, count, value);
}

void DST_GL_APIENTRY Hook_glUniformMatrix4fv(GLint location, GLsizei count, GLboolean transpose, const GLfloat* value) {
    dst::host::EnsureInitFast();
    ProgramState* ps = tl.bound_ps;
    if (!ps && tl.bound_program != 0) {
        ps = FindProgramState(tl.bound_program);
        tl.bound_ps = ps;
    }
    if (ps && location >= 0 && value && count == 1 && transpose == GL_FALSE) {
        if (ps->kind == ShaderKind::Ground) {
            if (location == ps->ground_mw_loc) {
                if (ps->ground_mw_valid && memcmp(ps->ground_last_mw, value, 16 * sizeof(float)) == 0) {
                    tl.stats.suppressed_gl_calls++;
                    return;
                }
                if (tl.batch_active && tl.batch_is_ground) FlushBatch(FlushReason::StateChange);
                memcpy(ps->ground_last_mw, value, 16 * sizeof(float));
                ps->ground_mw_valid = true;
                SyncProgramToGL();
                real_glUniformMatrix4fv(location, count, transpose, value);
                return;
            }
            if (location == ps->ground_mpvw_loc) {
                if (ps->ground_mpvw_valid && memcmp(ps->ground_last_mpvw, value, 16 * sizeof(float)) == 0) {
                    tl.stats.suppressed_gl_calls++;
                    return;
                }
                if (tl.batch_active && tl.batch_is_ground) FlushBatch(FlushReason::StateChange);
                memcpy(ps->ground_last_mpvw, value, 16 * sizeof(float));
                ps->ground_mpvw_valid = true;
                SyncProgramToGL();
                real_glUniformMatrix4fv(location, count, transpose, value);
                return;
            }
        } else if (IsAnimKind(ps->kind)) {
            ProgramState::UTag tag = ps->LookupLoc(location);
            if (tag != ProgramState::UTag::None) {
                auto cache_mat = [&](float* dst, uint32_t bit, bool invalidate_pv, bool bump_key) {
                    if ((ps->init_mask & bit) == 0 || memcmp(dst, value, 16 * sizeof(float)) != 0) {
                        memcpy(dst, value, 16 * sizeof(float));
                        ps->init_mask |= bit;
                        ps->dirty_mask |= bit;
                        if (invalidate_pv) ps->pv_cache_valid = false;
                        if (bump_key) ++ps->batch_key_version;
                        if (bit == DIRTY_COLOUR_XFORM) ++ps->mat_version;
                    }
                    tl.stats.suppressed_gl_calls++;
                };
                switch (tag) {
                    case ProgramState::UTag::MatrixP: cache_mat(ps->matrix_p, DIRTY_MATRIX_P, true, true); return;
                    case ProgramState::UTag::MatrixV: cache_mat(ps->matrix_v, DIRTY_MATRIX_V, true, true); return;
                    case ProgramState::UTag::MatrixW: cache_mat(ps->matrix_w, DIRTY_MATRIX_W, false, false); return;
                    case ProgramState::UTag::PV: cache_mat(ps->pv, DIRTY_PV, false, true); return;
                    case ProgramState::UTag::FastAnimXform: cache_mat(ps->fastanim_xform, DIRTY_FASTANIM_XFORM, false, false); return;
                    case ProgramState::UTag::ColourXform: cache_mat(ps->colour_xform, DIRTY_COLOUR_XFORM, false, ps->multi_mat_slots == 0); return;
                    default: break;
                }
            }
        }
    }
    if (tl.batch_active && tl.batch_is_ground) FlushBatch(FlushReason::StateChange);
    SyncProgramToGL();
    real_glUniformMatrix4fv(location, count, transpose, value);
}

void DST_GL_APIENTRY Hook_glBindBuffer(GLenum target, GLuint buffer) {
    dst::host::EnsureInitFast();
    if (target == GL_ARRAY_BUFFER) {
        if (tl.vbo_synced && tl.bound_vbo == buffer) {
            tl.stats.suppressed_gl_calls++;
            return;
        }
        // Always defer GL_ARRAY_BUFFER binding until EnsureGameArrayBufferOnGL() or SyncGameVAOAttribsToGL().
        // Batched anim draws read from ShadowBuffer on CPU and bind batch_vbo in FlushBatch.
        tl.bound_vbo = buffer;
        tl.vbo_synced = true;
        tl.stats.suppressed_gl_calls++;
        return;
    } else if (target == GL_ELEMENT_ARRAY_BUFFER) {
        if (tl.bound_vao == 0) {
            if (!tl.gl_batch_vao_bound && tl.ibo_synced && tl.bound_ibo == buffer) {
                tl.stats.suppressed_gl_calls++;
                return;
            }
            tl.bound_ibo = buffer;
            tl.ibo_synced = true;
            tl.vao0.elem_buffer = buffer;
            tl.vao0.elem_synced = true;
        } else {
            VAOState& v = CurrentVAO();
            if (!tl.gl_batch_vao_bound && v.elem_synced && v.elem_buffer == buffer) {
                tl.stats.suppressed_gl_calls++;
                return;
            }
            tl.bound_ibo = buffer;
            v.elem_buffer = buffer;
            v.elem_synced = true;
        }
        if (tl.gl_batch_vao_bound) {
            RestoreGameVAOIfNeeded();
            return;
        }
    }
    real_glBindBuffer(target, buffer);
}

void DST_GL_APIENTRY Hook_glBufferData(GLenum target, GLsizeiptr size, const GLvoid* data, GLenum usage) {
    dst::host::EnsureInitFast();
    tl.stats.buf_data_calls++;
    if (target == GL_ARRAY_BUFFER) {
        EnsureGameArrayBufferOnGL();
    } else if (target == GL_ELEMENT_ARRAY_BUFFER && tl.gl_batch_vao_bound) {
        RestoreGameVAOIfNeeded();
    }
    const GLuint id = (target == GL_ARRAY_BUFFER) ? tl.bound_vbo
                    : (target == GL_ELEMENT_ARRAY_BUFFER ? ((tl.bound_vao != 0) ? CurrentVAO().elem_buffer : tl.bound_ibo) : 0);
    if (id != 0 && size >= 0) {
        ShadowBuffer* sb = GetOrCreateShadowBuffer(id);
        sb->data.ResetSizeNoInit(static_cast<size_t>(size));
        if (data && size > 0) memcpy(sb->data.data(), data, static_cast<size_t>(size));
        if (++sb->data_gen == 0u) sb->data_gen = 1u;
        if (sb->data_gen > 2u) sb->mega_dynamic = true;
    }
    real_glBufferData(target, size, data, usage);
}

void DST_GL_APIENTRY Hook_glBufferSubData(GLenum target, GLintptr offset, GLsizeiptr size, const GLvoid* data) {
    dst::host::EnsureInitFast();
    if (target == GL_ARRAY_BUFFER) {
        EnsureGameArrayBufferOnGL();
    } else if (target == GL_ELEMENT_ARRAY_BUFFER && tl.gl_batch_vao_bound) {
        RestoreGameVAOIfNeeded();
    }
    const GLuint id = (target == GL_ARRAY_BUFFER) ? tl.bound_vbo
                    : (target == GL_ELEMENT_ARRAY_BUFFER ? ((tl.bound_vao != 0) ? CurrentVAO().elem_buffer : tl.bound_ibo) : 0);
    if (id != 0 && data && offset >= 0 && size > 0) {
        ShadowBuffer* sb = GetOrCreateShadowBuffer(id);
        if (sb->data.size() < static_cast<size_t>(offset + size)) {
            sb->data.GrowPreserveNoInit(static_cast<size_t>(offset + size));
        }
        memcpy(sb->data.data() + offset, data, static_cast<size_t>(size));
        if (++sb->data_gen == 0u) sb->data_gen = 1u;
        if (sb->data_gen > 2u) sb->mega_dynamic = true;
    }
    real_glBufferSubData(target, offset, size, data);
}

void* DST_GL_APIENTRY Hook_glMapBuffer(GLenum target, GLenum access) {
    dst::host::EnsureInitFast();
    if (target == GL_ARRAY_BUFFER) {
        EnsureGameArrayBufferOnGL();
    } else if (target == GL_ELEMENT_ARRAY_BUFFER && tl.gl_batch_vao_bound) {
        RestoreGameVAOIfNeeded();
    }
    void* p = real_glMapBuffer(target, access);
    const GLuint id = (target == GL_ARRAY_BUFFER) ? tl.bound_vbo
                    : (target == GL_ELEMENT_ARRAY_BUFFER ? ((tl.bound_vao != 0) ? CurrentVAO().elem_buffer : tl.bound_ibo) : 0);
    if (p && id != 0) {
        ShadowBuffer* sb = GetOrCreateShadowBuffer(id);
        sb->mapped_ptr = p;
        sb->mapped_target = target;
        sb->mapped_access = access;
    }
    return p;
}

GLboolean DST_GL_APIENTRY Hook_glUnmapBuffer(GLenum target) {
    dst::host::EnsureInitFast();
    if (target == GL_ARRAY_BUFFER) {
        EnsureGameArrayBufferOnGL();
    } else if (target == GL_ELEMENT_ARRAY_BUFFER && tl.gl_batch_vao_bound) {
        RestoreGameVAOIfNeeded();
    }
    const GLuint id = (target == GL_ARRAY_BUFFER) ? tl.bound_vbo
                    : (target == GL_ELEMENT_ARRAY_BUFFER ? ((tl.bound_vao != 0) ? CurrentVAO().elem_buffer : tl.bound_ibo) : 0);
    if (id != 0) {
        ShadowBuffer* sb = FindShadowBufferFast(id);
        if (sb && sb->mapped_ptr && sb->mapped_access != GL_READ_ONLY && !sb->data.empty()) {
            memcpy(sb->data.data(), sb->mapped_ptr, sb->data.size());
            if (++sb->data_gen == 0u) sb->data_gen = 1u;
            if (sb->data_gen > 2u) sb->mega_dynamic = true;
        }
        if (sb) sb->mapped_ptr = nullptr;
    }
    return real_glUnmapBuffer(target);
}

void DST_GL_APIENTRY Hook_glDeleteBuffers(GLsizei n, const GLuint* buffers) {
    dst::host::EnsureInitFast();
    tl.stats.buf_del_calls++;
    // No FlushBatch needed: already-batched vertices live in tl.verts and flush via tl.batch_vbo/ibo.
    if (buffers && n > 0) {
        std::lock_guard<std::mutex> lk(g_buf_mutex);
        for (GLsizei i = 0; i < n; ++i) {
            GLuint id = buffers[i];
            if (id < kFastBufSlots) {
                ShadowBuffer* old = g_buf_table[id].exchange(nullptr, std::memory_order_acq_rel);
                if (old) g_retired_buffers.push_back(old);
            } else {
                auto it = g_extra_buffers.find(id);
                if (it != g_extra_buffers.end()) {
                    g_retired_buffers.push_back(it->second);
                    g_extra_buffers.erase(it);
                }
            }
            if (tl.bound_vbo == id) { tl.bound_vbo = 0; tl.vbo_synced = false; }
            if (tl.gl_array_buffer == id) { tl.gl_array_buffer = 0; tl.gl_vbo_known = false; }
            if (tl.bound_ibo == id) { tl.bound_ibo = 0; tl.ibo_synced = false; }
            auto invalidate_vao = [id](VAOState& vs) {
                if (vs.elem_buffer == id) {
                    vs.elem_buffer = 0;
                    vs.elem_synced = false;
                }
                for (int k = 0; k < 16; ++k) {
                    if (vs.attribs[k].vbo == id) {
                        vs.attribs[k].vbo = 0;
                        vs.attribs[k].ptr_synced = false;
                        vs.dirty_ptr_mask &= static_cast<uint16_t>(~(1u << k));
                    }
                }
            };
            invalidate_vao(tl.vao0);
            if (!tl.vaos.empty()) {
                for (auto& kv : tl.vaos) {
                    invalidate_vao(kv.second);
                }
            }
        }
    }
    dst::engine_opt::OnDeleteBuffers(n, buffers);
    if (real_glDeleteBuffers) real_glDeleteBuffers(n, buffers);
}

void DST_GL_APIENTRY Hook_glBindVertexArray(GLuint array) {
    dst::host::EnsureInitFast();
    if (!tl.gl_batch_vao_bound && tl.vao_synced && tl.bound_vao == array) {
        tl.stats.suppressed_gl_calls++;
        return;
    }
    FlushBatch(FlushReason::StateChange);
    // Flush any deferred attrib changes belonging to the outgoing VAO before switching.
    if (CurrentVAO().dirty_ptr_mask != 0 || CurrentVAO().dirty_en_mask != 0) {
        RestoreGameVAOIfNeeded();
    }
    tl.gl_batch_vao_bound = false;
    tl.gl_bound_internal_vao = 0;
    tl.bound_vao = array;
    tl.vao_synced = true;
    if (real_glBindVertexArray) real_glBindVertexArray(array);
}

void DST_GL_APIENTRY Hook_glVertexAttribPointer(GLuint index, GLint size, GLenum type, GLboolean normalized, GLsizei stride, const GLvoid* pointer) {
    dst::host::EnsureInitFast();
    if (index < 16) {
        VAOState& vao = CurrentVAO();
        AttribDesc& a = vao.attribs[index];
        if (a.ptr_synced && a.size == size && a.type == type &&
            a.normalized == normalized && a.stride == stride &&
            a.ptr == pointer && a.vbo == tl.bound_vbo) {
            tl.stats.suppressed_gl_calls++;
            return;
        }
        a.size = size;
        a.type = type;
        a.normalized = normalized;
        a.stride = stride;
        a.ptr = pointer;
        a.vbo = tl.bound_vbo;
        a.ptr_synced = true;

        const bool defer_attrib =
            tl.batch_active || tl.gl_batch_vao_bound ||
            (tl.bound_ps && tl.bound_ps->kind != ShaderKind::Unknown);
        if (defer_attrib) {
            vao.dirty_ptr_mask |= static_cast<uint16_t>(1u << index);
            tl.stats.suppressed_gl_calls++;
            return;
        }
        vao.dirty_ptr_mask &= static_cast<uint16_t>(~(1u << index));
    }
    RestoreGameVAOIfNeeded();
    real_glVertexAttribPointer(index, size, type, normalized, stride, pointer);
}

void DST_GL_APIENTRY Hook_glEnableVertexAttribArray(GLuint index) {
    dst::host::EnsureInitFast();
    if (index < 16) {
        VAOState& vao = CurrentVAO();
        AttribDesc& a = vao.attribs[index];
        if (a.enabled_known && a.enabled) {
            tl.stats.suppressed_gl_calls++;
            return;
        }
        a.enabled = true;
        a.enabled_known = true;

        const bool defer_attrib =
            tl.batch_active || tl.gl_batch_vao_bound ||
            (tl.bound_ps && tl.bound_ps->kind != ShaderKind::Unknown);
        if (defer_attrib) {
            vao.dirty_en_mask |= static_cast<uint16_t>(1u << index);
            tl.stats.suppressed_gl_calls++;
            return;
        }
        vao.dirty_en_mask &= static_cast<uint16_t>(~(1u << index));
    }
    RestoreGameVAOIfNeeded();
    real_glEnableVertexAttribArray(index);
}

void DST_GL_APIENTRY Hook_glDisableVertexAttribArray(GLuint index) {
    dst::host::EnsureInitFast();
    if (index < 16) {
        VAOState& vao = CurrentVAO();
        AttribDesc& a = vao.attribs[index];
        if (a.enabled_known && !a.enabled) {
            tl.stats.suppressed_gl_calls++;
            return;
        }
        a.enabled = false;
        a.enabled_known = true;

        const bool defer_attrib =
            tl.batch_active || tl.gl_batch_vao_bound ||
            (tl.bound_ps && tl.bound_ps->kind != ShaderKind::Unknown);
        if (defer_attrib) {
            vao.dirty_en_mask |= static_cast<uint16_t>(1u << index);
            tl.stats.suppressed_gl_calls++;
            return;
        }
        vao.dirty_en_mask &= static_cast<uint16_t>(~(1u << index));
    }
    RestoreGameVAOIfNeeded();
    real_glDisableVertexAttribArray(index);
}

void DST_GL_APIENTRY Hook_glBlendFunc(GLenum sfactor, GLenum dfactor) {
    dst::host::EnsureInitFast();
    if (tl.desired_state.has_blend && tl.desired_state.blend_srgb == sfactor &&
        tl.desired_state.blend_drgb == dfactor && tl.desired_state.blend_sa == sfactor &&
        tl.desired_state.blend_da == dfactor) {
        tl.stats.suppressed_gl_calls++;
        return;
    }
    tl.desired_state.has_blend = true;
    tl.desired_state.blend_srgb = tl.desired_state.blend_sa = sfactor;
    tl.desired_state.blend_drgb = tl.desired_state.blend_da = dfactor;

    if (!tl.batch_active) {
        tl.gl_state.has_blend = true;
        tl.gl_state.blend_srgb = tl.gl_state.blend_sa = sfactor;
        tl.gl_state.blend_drgb = tl.gl_state.blend_da = dfactor;
        real_glBlendFunc(sfactor, dfactor);
        return;
    }

    const bool matches_gl = tl.gl_state.has_blend &&
                            tl.gl_state.blend_srgb == sfactor &&
                            tl.gl_state.blend_drgb == dfactor &&
                            tl.gl_state.blend_sa == sfactor &&
                            tl.gl_state.blend_da == dfactor;
    if (matches_gl) tl.deferred_state_mask &= ~ST_BLEND;
    else tl.deferred_state_mask |= ST_BLEND;
}

void DST_GL_APIENTRY Hook_glBlendFuncSeparate(GLenum sfactorRGB, GLenum dfactorRGB, GLenum sfactorAlpha, GLenum dfactorAlpha) {
    dst::host::EnsureInitFast();
    if (tl.desired_state.has_blend && tl.desired_state.blend_srgb == sfactorRGB &&
        tl.desired_state.blend_drgb == dfactorRGB && tl.desired_state.blend_sa == sfactorAlpha &&
        tl.desired_state.blend_da == dfactorAlpha) {
        tl.stats.suppressed_gl_calls++;
        return;
    }
    tl.desired_state.has_blend = true;
    tl.desired_state.blend_srgb = sfactorRGB;
    tl.desired_state.blend_drgb = dfactorRGB;
    tl.desired_state.blend_sa = sfactorAlpha;
    tl.desired_state.blend_da = dfactorAlpha;

    if (!tl.batch_active) {
        tl.gl_state.has_blend = true;
        tl.gl_state.blend_srgb = sfactorRGB;
        tl.gl_state.blend_drgb = dfactorRGB;
        tl.gl_state.blend_sa = sfactorAlpha;
        tl.gl_state.blend_da = dfactorAlpha;
        if (real_glBlendFuncSeparate) real_glBlendFuncSeparate(sfactorRGB, dfactorRGB, sfactorAlpha, dfactorAlpha);
        return;
    }

    const bool matches_gl = tl.gl_state.has_blend &&
                            tl.gl_state.blend_srgb == sfactorRGB &&
                            tl.gl_state.blend_drgb == dfactorRGB &&
                            tl.gl_state.blend_sa == sfactorAlpha &&
                            tl.gl_state.blend_da == dfactorAlpha;
    if (matches_gl) tl.deferred_state_mask &= ~ST_BLEND;
    else tl.deferred_state_mask |= ST_BLEND;
}

static void SetInlineCap(GLenum cap, int8_t val) {
    const int idx = InlineCapIndex(cap);
    if (idx >= 0) {
        if (tl.desired_state.caps[idx] == val) {
            tl.stats.suppressed_gl_calls++;
            return;
        }
        tl.desired_state.caps[idx] = val;
        if (!tl.batch_active) {
            tl.gl_state.caps[idx] = val;
            if (val == 1) real_glEnable(cap);
            else real_glDisable(cap);
            return;
        }
        if (tl.gl_state.caps[idx] == val) {
            tl.deferred_state_mask &= ~(ST_CAP_BASE << idx);
        } else {
            tl.deferred_state_mask |= (ST_CAP_BASE << idx);
        }
        return;
    }

    const bool want = (val == 1);
    auto it = tl.extra_caps.find(cap);
    if (it != tl.extra_caps.end() && it->second == want) {
        tl.stats.suppressed_gl_calls++;
        return;
    }
    FlushBatch(FlushReason::StateChange);
    tl.extra_caps[cap] = want;
    if (want) real_glEnable(cap);
    else real_glDisable(cap);
}

void DST_GL_APIENTRY Hook_glEnable(GLenum cap) {
    dst::host::EnsureInitFast();
    SetInlineCap(cap, 1);
}

void DST_GL_APIENTRY Hook_glDisable(GLenum cap) {
    dst::host::EnsureInitFast();
    SetInlineCap(cap, 0);
}

void DST_GL_APIENTRY Hook_glDepthMask(GLboolean flag) {
    dst::host::EnsureInitFast();
    if (tl.desired_state.has_depth_mask && tl.desired_state.depth_mask == flag) {
        tl.stats.suppressed_gl_calls++;
        return;
    }
    tl.desired_state.has_depth_mask = true;
    tl.desired_state.depth_mask = flag;

    if (!tl.batch_active) {
        tl.gl_state.has_depth_mask = true;
        tl.gl_state.depth_mask = flag;
        real_glDepthMask(flag);
        return;
    }

    if (tl.gl_state.has_depth_mask && tl.gl_state.depth_mask == flag) {
        tl.deferred_state_mask &= ~ST_DEPTH_MASK;
    } else {
        tl.deferred_state_mask |= ST_DEPTH_MASK;
    }
}

void DST_GL_APIENTRY Hook_glDepthFunc(GLenum func) {
    dst::host::EnsureInitFast();
    if (tl.desired_state.has_depth_func && tl.desired_state.depth_func == func) {
        tl.stats.suppressed_gl_calls++;
        return;
    }
    tl.desired_state.has_depth_func = true;
    tl.desired_state.depth_func = func;

    if (!tl.batch_active) {
        tl.gl_state.has_depth_func = true;
        tl.gl_state.depth_func = func;
        real_glDepthFunc(func);
        return;
    }

    if (tl.gl_state.has_depth_func && tl.gl_state.depth_func == func) {
        tl.deferred_state_mask &= ~ST_DEPTH_FUNC;
    } else {
        tl.deferred_state_mask |= ST_DEPTH_FUNC;
    }
}

void DST_GL_APIENTRY Hook_glColorMask(GLboolean r, GLboolean g, GLboolean b, GLboolean a) {
    dst::host::EnsureInitFast();
    if (tl.desired_state.has_color_mask && tl.desired_state.cm_r == r &&
        tl.desired_state.cm_g == g && tl.desired_state.cm_b == b &&
        tl.desired_state.cm_a == a) {
        tl.stats.suppressed_gl_calls++;
        return;
    }
    tl.desired_state.has_color_mask = true;
    tl.desired_state.cm_r = r;
    tl.desired_state.cm_g = g;
    tl.desired_state.cm_b = b;
    tl.desired_state.cm_a = a;

    if (!tl.batch_active) {
        tl.gl_state.has_color_mask = true;
        tl.gl_state.cm_r = r;
        tl.gl_state.cm_g = g;
        tl.gl_state.cm_b = b;
        tl.gl_state.cm_a = a;
        real_glColorMask(r, g, b, a);
        return;
    }

    const bool matches_gl = tl.gl_state.has_color_mask &&
                            tl.gl_state.cm_r == r &&
                            tl.gl_state.cm_g == g &&
                            tl.gl_state.cm_b == b &&
                            tl.gl_state.cm_a == a;
    if (matches_gl) tl.deferred_state_mask &= ~ST_COLOR_MASK;
    else tl.deferred_state_mask |= ST_COLOR_MASK;
}

void DST_GL_APIENTRY Hook_glClear(GLbitfield mask) {
    dst::host::EnsureInitFast();
    FlushBatch(FlushReason::StateChange);
    real_glClear(mask);
}

void DST_GL_APIENTRY Hook_glScissor(GLint x, GLint y, GLsizei width, GLsizei height) {
    dst::host::EnsureInitFast();
    if (tl.sc_known && tl.scissor[0] == x && tl.scissor[1] == y &&
        tl.scissor[2] == width && tl.scissor[3] == height) {
        tl.stats.suppressed_gl_calls++;
        return;
    }
    FlushBatch(FlushReason::StateChange);
    tl.scissor[0] = x;
    tl.scissor[1] = y;
    tl.scissor[2] = width;
    tl.scissor[3] = height;
    tl.sc_known = true;
    real_glScissor(x, y, width, height);
}

void DST_GL_APIENTRY Hook_glViewport(GLint x, GLint y, GLsizei width, GLsizei height) {
    dst::host::EnsureInitFast();
    if (tl.vp_known && tl.viewport[0] == x && tl.viewport[1] == y &&
        tl.viewport[2] == width && tl.viewport[3] == height) {
        tl.stats.suppressed_gl_calls++;
        return;
    }
    FlushBatch(FlushReason::StateChange);
    tl.viewport[0] = x;
    tl.viewport[1] = y;
    tl.viewport[2] = width;
    tl.viewport[3] = height;
    tl.vp_known = true;
    real_glViewport(x, y, width, height);
}

void DST_GL_APIENTRY Hook_glBindFramebuffer(GLenum target, GLuint framebuffer) {
    dst::host::EnsureInitFast();
    FlushBatch(FlushReason::StateChange);
    if (target == GL_FRAMEBUFFER || target == 0x8CA9 /*GL_DRAW_FRAMEBUFFER*/) {
        tl.bound_fbo = framebuffer;
        tl.fbo_known = true;
    }
    if (real_glBindFramebuffer) real_glBindFramebuffer(target, framebuffer);
}

void DST_GL_APIENTRY Hook_glFramebufferTexture2D(GLenum target, GLenum attachment, GLenum textarget, GLuint texture, GLint level) {
    dst::host::EnsureInitFast();
    FlushBatch(FlushReason::StateChange);
    if (textarget == GL_TEXTURE_2D && texture != 0) {
        tl.dxt5_atlas.InvalidateTexture(texture);
        tl.rt_atlas.InvalidateTexture(texture);
        g_tex_tracking.OnFramebufferTexture2D(texture);
    }
    if (real_glFramebufferTexture2D) {
        real_glFramebufferTexture2D(target, attachment, textarget, texture, level);
    }
}

void DST_GL_APIENTRY Hook_glFinish(void) {
    dst::host::EnsureInitFast();
    FlushBatch(FlushReason::StateChange);
    real_glFinish();
}

void DST_GL_APIENTRY Hook_glFlush(void) {
    dst::host::EnsureInitFast();
    FlushBatch(FlushReason::StateChange);
    real_glFlush();
}

void DST_GL_APIENTRY Hook_glDrawElements(GLenum mode, GLsizei count, GLenum type, const GLvoid* indices) {
    dst::host::EnsureInitFast();
    if (!TryBatchDraw(true, mode, 0, count, type, indices)) {
        tl.stats.unbatched_de++;
        real_glDrawElements(mode, count, type, indices);
    }
}

void DST_GL_APIENTRY Hook_glDrawArrays(GLenum mode, GLint first, GLsizei count) {
    dst::host::EnsureInitFast();
    if (!TryBatchDraw(false, mode, first, count, 0, nullptr)) {
        tl.stats.unbatched_da++;
        real_glDrawArrays(mode, first, count);
    }
}

} // namespace dst::batch
