#include "batch_patch.h"
#include "v4_atlases.h"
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

static constexpr int kDedicatedTexSlots = 10; // GL_TEXTURE6..GL_TEXTURE15 (dedicated, zero restore)
static constexpr int kMaxBatchTexSlots = 14;  // 10 dedicated + 4 borrowed (GL_TEXTURE0/1/2/5)
static constexpr int kBatchTexUnits[kMaxBatchTexSlots] = {
    6, 7, 8, 9, 10, 11, 12, 13, 14, 15,
    0, 1, 2, 5
};
static constexpr int kMaxBatchMatSlots = 16;  // PARAMS + COLOUR_XFORM slots per batch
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
};

static const char* ShaderKindName(ShaderKind k) {
    switch (k) {
        case ShaderKind::Unknown: return "unknown";
        case ShaderKind::Anim: return "anim";
        case ShaderKind::AnimSkinned: return "anim_skinned";
        case ShaderKind::AnimBloom: return "anim_bloom";
        case ShaderKind::AnimBloomSkinned: return "anim_bloom_skinned";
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
    int multi_tex_slots = 0;
    int multi_mat_slots = 0;
    bool is_triple_atlas = false;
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
    if (vs.find("POS2D_UV") == std::string::npos) return ShaderKind::Unknown;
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

static bool RewriteFragmentShaderForBatch(const std::string& orig_fs, int num_tex_slots, int num_mat_slots, std::string& out_fs) {
    if (num_tex_slots != 14 && num_tex_slots != 10 && num_tex_slots != 8) return false;
    if (num_mat_slots != 0 && num_mat_slots != 8 && num_mat_slots != 16) return false;

    size_t main_pos = orig_fs.find("void main(");
    if (main_pos == std::string::npos) main_pos = orig_fs.find("void main (");
    if (main_pos == std::string::npos) return false;

    size_t if_pos = orig_fs.find("#if defined( TRIPLE_ATLAS )", main_pos);
    if (if_pos == std::string::npos) if_pos = orig_fs.find("#if defined(TRIPLE_ATLAS)", main_pos);
    if (if_pos == std::string::npos) return false;

    // Match the corresponding #endif (handling any nested #if/#endif safely)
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

    if (num_mat_slots > 0) {
        size_t cx_decl = orig_fs.find("uniform mat4 COLOUR_XFORM;");
        size_t pr_decl = orig_fs.find("uniform vec3 PARAMS;");
        if (cx_decl == std::string::npos || cx_decl >= main_pos ||
            pr_decl == std::string::npos || pr_decl >= main_pos) {
            return false;
        }
    }

    std::string decls;
    decls.reserve(2048);
    for (int i = 0; i < num_tex_slots; ++i) {
        char buf[48];
        snprintf(buf, sizeof(buf), "uniform sampler2D BATCH_TEX%d;\n", i);
        decls += buf;
    }

    const bool has_sampler3 = (orig_fs.find("SAMPLER[3]") != std::string::npos);
    const bool has_sampler4 = (orig_fs.find("SAMPLER[4]") != std::string::npos);

    if (num_tex_slots == 14) {
        decls +=
            "vec4 DstBatchSampleTex(vec2 uv, float s) {\n"
            "    if (s < 6.5) {\n"
            "        if (s < 3.5) {\n"
            "            if (s < 1.5) {\n"
            "                return (s < 0.5) ? texture2D(BATCH_TEX0, uv) : texture2D(BATCH_TEX1, uv);\n"
            "            } else {\n"
            "                return (s < 2.5) ? texture2D(BATCH_TEX2, uv) : texture2D(BATCH_TEX3, uv);\n"
            "            }\n"
            "        } else {\n"
            "            if (s < 4.5) {\n"
            "                return texture2D(BATCH_TEX4, uv);\n"
            "            } else {\n"
            "                return (s < 5.5) ? texture2D(BATCH_TEX5, uv) : texture2D(BATCH_TEX6, uv);\n"
            "            }\n"
            "        }\n"
            "    } else {\n"
            "        if (s < 10.5) {\n"
            "            if (s < 8.5) {\n"
            "                return (s < 7.5) ? texture2D(BATCH_TEX7, uv) : texture2D(BATCH_TEX8, uv);\n"
            "            } else {\n"
            "                return (s < 9.5) ? texture2D(BATCH_TEX9, uv) : texture2D(BATCH_TEX10, uv);\n"
            "            }\n"
            "        } else {\n"
            "            if (s < 11.5) {\n"
            "                return texture2D(BATCH_TEX11, uv);\n"
            "            } else {\n"
            "                return (s < 12.5) ? texture2D(BATCH_TEX12, uv) : texture2D(BATCH_TEX13, uv);\n"
            "            }\n"
            "        }\n"
            "    }\n"
            "}\n";
    } else if (num_tex_slots == 10) {
        decls +=
            "vec4 DstBatchSampleTex(vec2 uv, float s) {\n"
            "    if (s < 4.5) {\n"
            "        if (s < 1.5) {\n"
            "            return (s < 0.5) ? texture2D(BATCH_TEX0, uv) : texture2D(BATCH_TEX1, uv);\n"
            "        } else if (s < 2.5) {\n"
            "            return texture2D(BATCH_TEX2, uv);\n"
            "        } else {\n"
            "            return (s < 3.5) ? texture2D(BATCH_TEX3, uv) : texture2D(BATCH_TEX4, uv);\n"
            "        }\n"
            "    } else {\n"
            "        if (s < 6.5) {\n"
            "            return (s < 5.5) ? texture2D(BATCH_TEX5, uv) : texture2D(BATCH_TEX6, uv);\n"
            "        } else if (s < 7.5) {\n"
            "            return texture2D(BATCH_TEX7, uv);\n"
            "        } else {\n"
            "            return (s < 8.5) ? texture2D(BATCH_TEX8, uv) : texture2D(BATCH_TEX9, uv);\n"
            "        }\n"
            "    }\n"
            "}\n";
    } else {
        decls +=
            "vec4 DstBatchSampleTex(vec2 uv, float s) {\n"
            "    if (s < 3.5) {\n"
            "        if (s < 1.5) {\n"
            "            return (s < 0.5) ? texture2D(BATCH_TEX0, uv) : texture2D(BATCH_TEX1, uv);\n"
            "        } else {\n"
            "            return (s < 2.5) ? texture2D(BATCH_TEX2, uv) : texture2D(BATCH_TEX3, uv);\n"
            "        }\n"
            "    } else {\n"
            "        if (s < 5.5) {\n"
            "            return (s < 4.5) ? texture2D(BATCH_TEX4, uv) : texture2D(BATCH_TEX5, uv);\n"
            "        } else {\n"
            "            return (s < 6.5) ? texture2D(BATCH_TEX6, uv) : texture2D(BATCH_TEX7, uv);\n"
            "        }\n"
            "    }\n"
            "}\n";
    }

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
                                  int* out_multi_tex_slots, int* out_multi_mat_slots) {
    bool needs_ps_pos = (kind == ShaderKind::Anim || kind == ShaderKind::AnimSkinned);
    const std::string vs_header = ExtractVersionHeader(orig_vs);

    auto try_compile = [&](bool with_mat_idx, const std::string& fs_src) -> GLuint {
        std::string vs_src = vs_header;
        vs_src +=
            "uniform mat4 BatchPV;\n"
            "attribute vec3 BATCH_POS;\n"
            "attribute vec4 BATCH_UV_SM;\n"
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
            "    PS_TEXCOORD = BATCH_UV_SM.xyz;\n";
        if (needs_ps_pos) {
            vs_src += "    PS_POS = BATCH_POS;\n";
        }
        if (with_mat_idx) {
            vs_src += "    PS_MAT_IDX = BATCH_UV_SM.w;\n";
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
                LogMsg("[DSTBatch] Companion VS compile failed (%s): %s", ShaderKindName(kind), log_buf);
            }
            if (!ok_fs) {
                real_glGetShaderInfoLog(fs, sizeof(log_buf), nullptr, log_buf);
                LogMsg("[DSTBatch] Companion FS compile failed (%s): %s", ShaderKindName(kind), log_buf);
            }
            real_glDeleteShader(vs);
            real_glDeleteShader(fs);
            return 0;
        }

        GLuint prog = real_glCreateProgram();
        real_glAttachShader(prog, vs);
        real_glAttachShader(prog, fs);
        real_glBindAttribLocation(prog, 0, "BATCH_POS");
        real_glBindAttribLocation(prog, 1, "BATCH_UV_SM");
        real_glLinkProgram(prog);

        GLint ok_link = 0;
        real_glGetProgramiv(prog, GL_LINK_STATUS, &ok_link);
        if (!ok_link) {
            char log_buf[1024] = {0};
            real_glGetProgramInfoLog(prog, sizeof(log_buf), nullptr, log_buf);
            LogMsg("[DSTBatch] Companion link failed (%s): %s", ShaderKindName(kind), log_buf);
            real_glDeleteProgram(prog);
            real_glDeleteShader(vs);
            real_glDeleteShader(fs);
            return 0;
        }

        real_glDeleteShader(vs);
        real_glDeleteShader(fs);
        return prog;
    };

    struct Candidate { int tex_slots; int mat_slots; };
    static constexpr Candidate kAnimCandidates[] = {
        {14, 16}, {14, 8}, {14, 0}, {10, 16}, {10, 0}, {8, 0}
    };
    static constexpr Candidate kBloomCandidates[] = {
        {14, 0}, {10, 0}, {8, 0}
    };
    const bool allow_mat = (kind == ShaderKind::Anim || kind == ShaderKind::AnimSkinned);
    const Candidate* cands = allow_mat ? kAnimCandidates : kBloomCandidates;
    const size_t n_cands = allow_mat ? (sizeof(kAnimCandidates) / sizeof(Candidate))
                                     : (sizeof(kBloomCandidates) / sizeof(Candidate));

    for (size_t i = 0; i < n_cands; ++i) {
        std::string batch_fs;
        if (RewriteFragmentShaderForBatch(orig_fs, cands[i].tex_slots, cands[i].mat_slots, batch_fs)) {
            GLuint prog = try_compile(cands[i].mat_slots > 0, batch_fs);
            if (prog != 0) {
                if (out_multi_tex_slots) *out_multi_tex_slots = cands[i].tex_slots;
                if (out_multi_mat_slots) *out_multi_mat_slots = cands[i].mat_slots;
                return prog;
            }
        }
    }

    if (out_multi_tex_slots) *out_multi_tex_slots = 0;
    if (out_multi_mat_slots) *out_multi_mat_slots = 0;
    return try_compile(false, orig_fs);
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

struct ShadowBuffer {
    std::vector<uint8_t> data;
    void* mapped_ptr = nullptr;
    GLenum mapped_target = 0;
    GLenum mapped_access = 0;
};

static constexpr size_t kFastBufSlots = 65536;
static std::array<std::atomic<ShadowBuffer*>, kFastBufSlots> g_buf_table{};
static std::mutex g_buf_mutex;
static std::unordered_map<GLuint, ShadowBuffer*> g_extra_buffers;
static std::vector<ShadowBuffer*> g_retired_buffers;
static std::vector<ShadowBuffer*> g_retired_buffers_prev;

static void DrainRetiredBuffers(bool drain_all) {
    std::vector<ShadowBuffer*> to_delete;
    {
        std::lock_guard<std::mutex> lk(g_buf_mutex);
        to_delete.swap(g_retired_buffers_prev);
        if (drain_all) {
            if (!g_retired_buffers.empty()) {
                to_delete.insert(to_delete.end(), g_retired_buffers.begin(), g_retired_buffers.end());
                g_retired_buffers.clear();
            }
        } else {
            g_retired_buffers_prev.swap(g_retired_buffers);
        }
    }
    for (ShadowBuffer* sb : to_delete) {
        delete sb;
    }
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
            sb = new ShadowBuffer();
            g_buf_table[id].store(sb, std::memory_order_release);
        }
        return sb;
    }
    auto it = g_extra_buffers.find(id);
    if (it == g_extra_buffers.end()) {
        ShadowBuffer* sb = new ShadowBuffer();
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
};

struct BatchVertex {
    float wx, wy, wz;
    float u, v, s, m;
};
static_assert(sizeof(BatchVertex) == 28, "BatchVertex must be tightly packed");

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
    uint64_t kind_in[5] = {0};
    uint64_t flush_reasons[static_cast<int>(FlushReason::Count)] = {0};
    std::chrono::steady_clock::time_point window_start = std::chrono::steady_clock::now();
};

struct RemapSlot {
    uint32_t gen = 0;
    uint16_t dst = 0;
};

static constexpr size_t MAX_BATCH_VERTS = 65000;
static constexpr size_t MAX_BATCH_INDICES = 195000;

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

    bool tex_synced[16] = {false};
    GLuint bound_tex_2d[16] = {0};

    bool prog_synced = false;
    GLuint bound_program = 0;
    ProgramState* bound_ps = nullptr;
    bool gl_prog_synced = false;
    GLuint gl_program = 0;

    bool vbo_synced = false;
    GLuint bound_vbo = 0;

    bool ibo_synced = false;
    GLuint bound_ibo = 0;

    bool vao_synced = false;
    GLuint bound_vao = 0;

    VAOState vao0;
    std::unordered_map<GLuint, VAOState> vaos;

    // Tracked render state: desired_state (logical app state) vs gl_state (actual GL state)
    RenderState gl_state;
    RenderState desired_state;
    uint32_t deferred_state_mask = 0;
    std::unordered_map<GLenum, bool> extra_caps;

    // Batch accumulation
    bool batch_active = false;
    ProgramState* batch_ps = nullptr;
    uint64_t batch_key_version = 0;
    BatchKey batch_key;
    GLuint batch_tex_slots[kMaxBatchTexSlots] = {0};
    int batch_tex_count = 0;
    GLuint batch_unit_tex[kDedicatedTexSlots] = {0};
    float batch_mat_params[kMaxBatchMatSlots * 3] = {0};
    float batch_mat_colour_xform[kMaxBatchMatSlots * 16] = {0};
    int batch_mat_count = 0;
    uint64_t last_mat_version = 0;
    int last_mat_slot = -1;
    std::vector<BatchVertex> verts;
    std::vector<uint16_t> indices;
    size_t verts_count = 0;
    size_t indices_count = 0;
    std::vector<RemapSlot> remap;
    uint32_t remap_gen = 0;

    bool gl_res_initialized = false;
    bool use_dynamic_subdata = false;
    GLuint batch_vao = 0;
    PFN_glBindVertexArray batch_bind_vao_fn = nullptr;
    GLuint batch_vbo = 0;
    GLuint batch_ibo = 0;
    size_t batch_vbo_cap = 0;
    size_t batch_ibo_cap = 0;

    BatchMode active_atlas_mode = BatchMode::All;
    v4::Dxt5DynamicAtlas dxt5_atlas;
    v4::DynamicRTAtlas rt_atlas;

    FrameStats stats;

    void EnsureScratchBuffers() {
        if (verts.empty()) verts.resize(MAX_BATCH_VERTS);
        if (indices.empty()) indices.resize(MAX_BATCH_INDICES);
        if (remap.empty()) remap.resize(4096);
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

static void EnsureBatchGLResources() {
    if (tl.gl_res_initialized) return;
    tl.gl_res_initialized = true;

    dst::gl::EnsureContextFunctionsLoaded();

    if (tl.batch_vbo == 0) real_glGenBuffers(1, &tl.batch_vbo);
    if (tl.batch_ibo == 0) real_glGenBuffers(1, &tl.batch_ibo);

    const char* ver = reinterpret_cast<const char*>(real_glGetString(GL_VERSION));
    const char* ren = reinterpret_cast<const char*>(real_glGetString(GL_RENDERER));
    const bool is_gl2 = (ver != nullptr && ver[0] == '2');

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
        tl.batch_bind_vao_fn(tl.batch_vao);
        real_glBindBuffer(GL_ARRAY_BUFFER, tl.batch_vbo);
        real_glEnableVertexAttribArray(0);
        real_glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(BatchVertex), reinterpret_cast<const void*>(0));
        real_glEnableVertexAttribArray(1);
        real_glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(BatchVertex), reinterpret_cast<const void*>(sizeof(float) * 3));
        real_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, tl.batch_ibo);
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
    LogMsg("[DSTBatch] GL resources ready (GL_VERSION=%s, GL_RENDERER=%s, batch_vao=%u[%s], upload=%s)",
           ver ? ver : "null", ren ? ren : "null", tl.batch_vao, vao_flavor, upload_mode);
}

static void FlushBatch(FlushReason reason) {
    if (!tl.batch_active) {
        ApplyDeferredStatesToGL();
        SyncProgramToGL();
        return;
    }

    auto t0 = std::chrono::steady_clock::now();
    const size_t n_verts = tl.verts_count;
    const size_t n_idx = tl.indices_count;
    const int n_tex = tl.batch_tex_count;
    const int n_mat = tl.batch_mat_count;
    ProgramState* ps = tl.batch_ps;

    tl.batch_active = false;
    tl.batch_tex_count = 0;
    tl.batch_mat_count = 0;
    tl.last_mat_version = 0;
    tl.last_mat_slot = -1;
    tl.stats.flush_reasons[static_cast<int>(reason)]++;

    if (n_verts == 0 || n_idx == 0 || !ps || ps->batch_prog == 0) {
        tl.verts_count = 0;
        tl.indices_count = 0;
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
    GLuint orig_prog = tl.bound_program;

    EnsureBatchGLResources();

    if (tl.batch_vao != 0) {
        tl.batch_bind_vao_fn(tl.batch_vao);
    } else if (orig_vao != 0 && real_glBindVertexArray) {
        real_glBindVertexArray(0);
    }

    if (tl.use_dynamic_subdata) {
        // On legacy Windows ANGLE (GLES2 -> D3D9), repeated glBufferData(GL_STREAM_DRAW) per batch
        // causes severe driver/ANGLE buffer churn and memory growth. Use a grow-only GL_DYNAMIC_DRAW
        // buffer updated in place via glBufferSubData.
        const size_t vbytes = n_verts * sizeof(BatchVertex);
        real_glBindBuffer(GL_ARRAY_BUFFER, tl.batch_vbo);
        if (vbytes > tl.batch_vbo_cap) {
            const size_t new_cap = std::min(
                MAX_BATCH_VERTS * sizeof(BatchVertex),
                std::max(vbytes, std::max<size_t>(tl.batch_vbo_cap * 2u, 256u * 1024u)));
            real_glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(new_cap), nullptr, GL_DYNAMIC_DRAW);
            tl.batch_vbo_cap = new_cap;
        }
        real_glBufferSubData(GL_ARRAY_BUFFER, 0, static_cast<GLsizeiptr>(vbytes), tl.verts.data());

        const size_t ibytes = n_idx * sizeof(uint16_t);
        real_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, tl.batch_ibo);
        if (ibytes > tl.batch_ibo_cap) {
            const size_t new_cap = std::min(
                MAX_BATCH_INDICES * sizeof(uint16_t),
                std::max(ibytes, std::max<size_t>(tl.batch_ibo_cap * 2u, 64u * 1024u)));
            real_glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(new_cap), nullptr, GL_DYNAMIC_DRAW);
            tl.batch_ibo_cap = new_cap;
        }
        real_glBufferSubData(GL_ELEMENT_ARRAY_BUFFER, 0, static_cast<GLsizeiptr>(ibytes), tl.indices.data());
    } else {
        // Upload exact batch size via GL_STREAM_DRAW (zero Copy-on-Write in Metal driver,
        // and clean BufferPool suballocation without render-pass breaks in ANGLE Vulkan/D3D11).
        real_glBindBuffer(GL_ARRAY_BUFFER, tl.batch_vbo);
        real_glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(n_verts * sizeof(BatchVertex)), tl.verts.data(), GL_STREAM_DRAW);

        real_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, tl.batch_ibo);
        real_glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(n_idx * sizeof(uint16_t)), tl.indices.data(), GL_STREAM_DRAW);
    }

    real_glUseProgram(ps->batch_prog);

    const bool force_u = !ps->batch_uniforms_synced;
    BatchKey& last = ps->last_batch_key;
    const BatchKey& cur = tl.batch_key;

    if (ps->b_batch_pv >= 0 && (force_u || memcmp(last.batch_pv, cur.batch_pv, sizeof(cur.batch_pv)) != 0)) {
        real_glUniformMatrix4fv(ps->b_batch_pv, 1, GL_FALSE, cur.batch_pv);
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
        if (unit < 0 || unit >= 16) return;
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
        if (!ps->batch_tex_uniforms_bound) {
            for (int i = 0; i < ps->multi_tex_slots; ++i) {
                if (ps->b_batch_tex[i] >= 0) {
                    real_glUniform1i(ps->b_batch_tex[i], kBatchTexUnits[i]);
                }
            }
            ps->batch_tex_uniforms_bound = true;
        }
        if (ps->b_sampler[3] >= 0) {
            if (force_u || last.sampler_units[3] != cur.sampler_units[3]) {
                real_glUniform1i(ps->b_sampler[3], cur.sampler_units[3]);
                last.sampler_units[3] = cur.sampler_units[3];
            }
            bind_unit_tmp(cur.sampler_units[3], cur.textures[3]);
        }
        if (ps->b_sampler[4] >= 0) {
            if (force_u || last.sampler_units[4] != cur.sampler_units[4]) {
                real_glUniform1i(ps->b_sampler[4], cur.sampler_units[4]);
                last.sampler_units[4] = cur.sampler_units[4];
            }
            bind_unit_tmp(cur.sampler_units[4], cur.textures[4]);
        }
        for (int i = 0; i < n_tex; ++i) {
            const int unit = kBatchTexUnits[i];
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
        if (n_tex > 0) {
            for (int i = n_tex; i < ps->multi_tex_slots; ++i) {
                const int unit = kBatchTexUnits[i];
                if (unit >= 6) {
                    const int d = unit - 6;
                    if (tl.batch_unit_tex[d] == 0) {
                        real_glActiveTexture(GL_TEXTURE0 + unit);
                        real_glBindTexture(GL_TEXTURE_2D, tl.batch_tex_slots[0]);
                        tl.batch_unit_tex[d] = tl.batch_tex_slots[0];
                        changed_active = true;
                    }
                } else if (tl.bound_tex_2d[unit] == 0) {
                    bind_unit_tmp(unit, tl.batch_tex_slots[0]);
                }
            }
        }
        tl.stats.total_batch_tex_slots += static_cast<uint64_t>(n_tex);
    } else {
        for (int i = 0; i < 6; ++i) {
            if (ps->b_sampler[i] >= 0) {
                if (force_u || last.sampler_units[i] != cur.sampler_units[i]) {
                    real_glUniform1i(ps->b_sampler[i], cur.sampler_units[i]);
                    last.sampler_units[i] = cur.sampler_units[i];
                }
                bind_unit_tmp(cur.sampler_units[i], cur.textures[i]);
            }
        }
    }

    if (ps->multi_mat_slots > 0) {
        if (n_mat > 0) {
            const size_t pbytes = static_cast<size_t>(n_mat) * 3 * sizeof(float);
            if (ps->b_batch_params >= 0 &&
                (force_u || ps->last_batch_mat_params_cnt < n_mat ||
                 memcmp(ps->last_batch_mat_params, tl.batch_mat_params, pbytes) != 0)) {
                real_glUniform3fv(ps->b_batch_params, n_mat, tl.batch_mat_params);
                memcpy(ps->last_batch_mat_params, tl.batch_mat_params, pbytes);
                ps->last_batch_mat_params_cnt = n_mat;
            }
            const size_t cbytes = static_cast<size_t>(n_mat) * 16 * sizeof(float);
            if (ps->b_batch_colour_xform >= 0 &&
                (force_u || ps->last_batch_mat_cxform_cnt < n_mat ||
                 memcmp(ps->last_batch_mat_colour_xform, tl.batch_mat_colour_xform, cbytes) != 0)) {
                real_glUniformMatrix4fv(ps->b_batch_colour_xform, n_mat, GL_FALSE, tl.batch_mat_colour_xform);
                memcpy(ps->last_batch_mat_colour_xform, tl.batch_mat_colour_xform, cbytes);
                ps->last_batch_mat_cxform_cnt = n_mat;
            }
            tl.stats.total_batch_mat_slots += static_cast<uint64_t>(n_mat);
        }
    } else {
        if (ps->b_colour_xform >= 0 && (force_u || memcmp(last.colour_xform, cur.colour_xform, sizeof(cur.colour_xform)) != 0)) {
            real_glUniformMatrix4fv(ps->b_colour_xform, 1, GL_FALSE, cur.colour_xform);
            memcpy(last.colour_xform, cur.colour_xform, sizeof(cur.colour_xform));
        }
        if (ps->b_params >= 0 && (force_u || memcmp(last.params, cur.params, sizeof(cur.params)) != 0)) {
            real_glUniform3fv(ps->b_params, 1, cur.params);
            memcpy(last.params, cur.params, sizeof(cur.params));
        }
    }
    if (ps->b_float_params >= 0 && (force_u || memcmp(last.float_params, cur.float_params, sizeof(cur.float_params)) != 0)) {
        real_glUniform3fv(ps->b_float_params, 1, cur.float_params);
        memcpy(last.float_params, cur.float_params, sizeof(cur.float_params));
    }
    if (ps->b_lightmap_extents >= 0 && (force_u || memcmp(last.lightmap_extents, cur.lightmap_extents, sizeof(cur.lightmap_extents)) != 0)) {
        real_glUniform4fv(ps->b_lightmap_extents, 1, cur.lightmap_extents);
        memcpy(last.lightmap_extents, cur.lightmap_extents, sizeof(cur.lightmap_extents));
    }
    if (ps->b_ocean_extents >= 0 && (force_u || memcmp(last.ocean_extents, cur.ocean_extents, sizeof(cur.ocean_extents)) != 0)) {
        real_glUniform4fv(ps->b_ocean_extents, 1, cur.ocean_extents);
        memcpy(last.ocean_extents, cur.ocean_extents, sizeof(cur.ocean_extents));
    }
    if (ps->b_ocean_blend >= 0 && (force_u || memcmp(last.ocean_blend, cur.ocean_blend, sizeof(cur.ocean_blend)) != 0)) {
        real_glUniform4fv(ps->b_ocean_blend, 1, cur.ocean_blend);
        memcpy(last.ocean_blend, cur.ocean_blend, sizeof(cur.ocean_blend));
    }
    if (ps->b_timeparams >= 0 && (force_u || memcmp(last.timeparams, cur.timeparams, sizeof(cur.timeparams)) != 0)) {
        real_glUniform4fv(ps->b_timeparams, 1, cur.timeparams);
        memcpy(last.timeparams, cur.timeparams, sizeof(cur.timeparams));
    }
    if (ps->b_cameraright >= 0 && (force_u || memcmp(last.cameraright, cur.cameraright, sizeof(cur.cameraright)) != 0)) {
        real_glUniform3fv(ps->b_cameraright, 1, cur.cameraright);
        memcpy(last.cameraright, cur.cameraright, sizeof(cur.cameraright));
    }
    ps->batch_uniforms_synced = true;

    if (tl.batch_vao != 0) {
        real_glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(n_idx), GL_UNSIGNED_SHORT, nullptr);
    } else {
        real_glEnableVertexAttribArray(0);
        real_glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(BatchVertex), reinterpret_cast<const void*>(0));
        real_glEnableVertexAttribArray(1);
        real_glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(BatchVertex), reinterpret_cast<const void*>(sizeof(float) * 3));
        real_glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(n_idx), GL_UNSIGNED_SHORT, nullptr);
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

    real_glUseProgram(orig_prog);
    tl.gl_program = orig_prog;
    tl.gl_prog_synced = true;
    tl.prog_synced = true;
    tl.bound_program = orig_prog;

    if (tl.batch_vao != 0) {
        tl.batch_bind_vao_fn(orig_vao);
        tl.vao_synced = true;
        tl.bound_vao = orig_vao;

        real_glBindBuffer(GL_ARRAY_BUFFER, orig_vbo);
        tl.vbo_synced = true;
        tl.bound_vbo = orig_vbo;

        const GLuint restore_ibo = (orig_vao == 0) ? orig_ibo : CurrentVAO().elem_buffer;
        real_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, restore_ibo);
        if (orig_vao == 0) {
            tl.ibo_synced = true;
            tl.bound_ibo = orig_ibo;
        }
    } else {
        // Restore VAO 0 attribs 0 & 1 and element buffer cleanly
        VAOState& vao0 = tl.vao0;
        for (GLuint idx = 0; idx < 2; ++idx) {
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
                // FlushBatch overwrote GL's attrib pointer with tl.batch_vbo; ensure next game
                // glVertexAttribPointer call on this slot is not suppressed by cache.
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

        if (orig_vao == 0) {
            real_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, orig_ibo);
            tl.ibo_synced = true;
            tl.bound_ibo = orig_ibo;
        }
    }

    ApplyDeferredStatesToGL();

    tl.verts_count = 0;
    tl.indices_count = 0;

    auto t1 = std::chrono::steady_clock::now();
    tl.stats.flush_cpu_ns += static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count());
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

static inline void FillBatchKey(BatchKey& key, ProgramState* ps, bool is_skinned) {
    key.orig_prog = ps->orig_prog;
    memcpy(key.sampler_units, ps->sampler_unit, sizeof(key.sampler_units));
    if (ps->multi_tex_slots > 0) {
        if (ps->b_sampler[3] >= 0) {
            const int u = ps->sampler_unit[3];
            key.textures[3] = (u >= 0 && u < 16) ? tl.bound_tex_2d[u] : 0;
        }
        if (ps->b_sampler[4] >= 0) {
            const int u = ps->sampler_unit[4];
            key.textures[4] = (u >= 0 && u < 16) ? tl.bound_tex_2d[u] : 0;
        }
    } else {
        for (int i = 0; i < 6; ++i) {
            const int u = ps->sampler_unit[i];
            key.textures[i] = (u >= 0 && u < 16) ? tl.bound_tex_2d[u] : 0;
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
    GLuint eff_tex = 0;
    bool remap_uv = false;
    bool is_hit = false;
    float u0 = 0.0f;
    float v0 = 0.0f;
    float du = 0.0f;
    float dv = 0.0f;
    float min_u = 0.0f;
    float max_u = 1.0f;
    float min_v = 0.0f;
    float max_v = 1.0f;
};

static DST_NOINLINE int ResolveTexSlotDirectSlow(GLuint tex, int max_slots, bool& tex_overflow) {
    for (int k = 0; k < tl.batch_tex_count; ++k) {
        if (tl.batch_tex_slots[k] == tex) {
            return k;
        }
    }
    if (tl.batch_tex_count < max_slots) {
        const int slot_idx = tl.batch_tex_count++;
        tl.batch_tex_slots[slot_idx] = tex;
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
static DST_FORCEINLINE int ResolveTexAndUVT(const GLuint draw_tex[3], const DrawAtlasSlot atlas_slots[3],
                                            BatchMode bmode, int os, int max_slots,
                                            int local_slot[3], int local_atlas_slot[3], bool noted_os[3],
                                            float& io_u, float& io_v,
                                            uint64_t& draw_hits, uint64_t& draw_misses,
                                            bool& tex_overflow) {
    if (!UseAtlas) {
        return ResolveTexSlot(draw_tex, os, max_slots, local_slot, tex_overflow);
    }

    const DrawAtlasSlot& as = atlas_slots[os];
    if (as.remap_uv) {
        if (io_u >= -0.001f && io_u <= 1.001f && io_v >= -0.001f && io_v <= 1.001f) {
            const float cu = (io_u < as.min_u) ? as.min_u : ((io_u > as.max_u) ? as.max_u : io_u);
            const float cv = (io_v < as.min_v) ? as.min_v : ((io_v > as.max_v) ? as.max_v : io_v);
            io_u = as.u0 + cu * as.du;
            io_v = as.v0 + cv * as.dv;
            draw_hits++;
            int slot_idx = local_atlas_slot[os];
            if (slot_idx >= 0) return slot_idx;
            slot_idx = ResolveTexSlotDirectSlow(as.eff_tex, max_slots, tex_overflow);
            if (!tex_overflow) {
                local_atlas_slot[os] = slot_idx;
            }
            return slot_idx;
        }
    } else if (!noted_os[os]) {
        noted_os[os] = true;
        NoteAtlasMissSlow(bmode, draw_tex[os]);
    }

    draw_misses++;
    return ResolveTexSlot(draw_tex, os, max_slots, local_slot, tex_overflow);
}

static DST_FORCEINLINE int ResolveTexAndUV(const GLuint draw_tex[3], const DrawAtlasSlot atlas_slots[3],
                                           bool use_atlas, BatchMode bmode, int os, int max_slots,
                                           int local_slot[3], int local_atlas_slot[3], bool noted_os[3],
                                           float& io_u, float& io_v,
                                           uint64_t& draw_hits, uint64_t& draw_misses,
                                           bool& tex_overflow) {
    if (use_atlas) {
        return ResolveTexAndUVT<true>(draw_tex, atlas_slots, bmode, os, max_slots,
                                      local_slot, local_atlas_slot, noted_os, io_u, io_v,
                                      draw_hits, draw_misses, tex_overflow);
    }
    return ResolveTexAndUVT<false>(draw_tex, atlas_slots, bmode, os, max_slots,
                                   local_slot, local_atlas_slot, noted_os, io_u, io_v,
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
    const float* mw, bool triple, int max_slots, BatchMode bmode, float out_m,
    const GLuint draw_tex[3], const DrawAtlasSlot atlas_slots[3],
    int local_slot[3], int local_atlas_slot[3], bool noted_os[3],
    uint32_t cur_gen, BatchVertex* v_base, uint16_t* i_base,
    size_t& v_cnt, size_t& i_cnt,
    uint64_t& draw_atlas_hits, uint64_t& draw_atlas_misses, bool& tex_overflow) {

    const float mw0 = mw[0], mw1 = mw[1], mw2 = mw[2];
    const float mw4 = mw[4], mw5 = mw[5], mw6 = mw[6];
    const float mw12 = mw[12], mw13 = mw[13], mw14 = mw[14];
    RemapSlot* remap_ptr = tl.remap.data();
    size_t remap_sz = tl.remap.size();
    size_t vc = v_cnt;
    size_t ic = i_cnt;
    uint64_t hits = draw_atlas_hits;
    uint64_t misses = draw_atlas_misses;

    uint16_t prev0 = 0, prev1 = 0;
    for (GLsizei i = 0; i < count; ++i) {
        const uint32_t src_v = idx16[i];
        if (src_v >= remap_sz) {
            remap_ptr = GrowRemapTableSlow(src_v, remap_sz);
        }
        RemapSlot& slot = remap_ptr[src_v];
        uint16_t dst_idx;
        if (slot.gen == cur_gen) {
            dst_idx = slot.dst;
        } else {
            const size_t byte_off = static_cast<size_t>(src_v) * stride;
            float xyuv[4] = {0, 0, 0, 0};
            if (byte_off + sizeof(xyuv) <= vbo_avail_bytes) {
                memcpy(xyuv, raw_verts_base + byte_off, sizeof(xyuv));
            }
            const float px = xyuv[0];
            const float py = xyuv[1];
            const float raw_u = xyuv[2];
            float v = xyuv[3];

            const float sampler_idx = FastSamplerIdx(raw_u);
            float u = raw_u - 2.0f * sampler_idx;
            const int os = (sampler_idx < 0.5f) ? 0
                                                : ((triple && sampler_idx >= 1.5f) ? 2 : 1);
            const int s_idx = ResolveTexAndUVT<UseAtlas>(
                draw_tex, atlas_slots, bmode, os, max_slots,
                local_slot, local_atlas_slot, noted_os, u, v,
                hits, misses, tex_overflow);
            if (tex_overflow) break;

            const float wx = mw0 * px + mw4 * py + mw12;
            const float wy = mw1 * px + mw5 * py + mw13;
            const float wz = mw2 * px + mw6 * py + mw14;
            dst_idx = static_cast<uint16_t>(vc);
            v_base[vc++] = BatchVertex{wx, wy, wz, u, v, static_cast<float>(s_idx), out_m};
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

static bool TryBatchDraw(bool is_indexed, GLenum mode, GLint first, GLsizei count, GLenum idx_type, const void* idx_ptr) {
    tl.stats.total_gl_draws++;

    if (tl.batch_active && tl.deferred_state_mask != 0) {
        FlushBatch(FlushReason::StateChange);
    }

    auto fallback_return = [&]() -> bool {
        ApplyDeferredStatesToGL();
        SyncProgramToGL();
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

    tl.stats.anim_draws_in++;
    tl.stats.kind_in[static_cast<int>(ps->kind)]++;

    const int unit0 = ps->sampler_unit[0];
    const GLuint tex0 = (unit0 >= 0 && unit0 < 16) ? tl.bound_tex_2d[unit0] : 0;
    const bool is_pig = IsPigmanTex(tex0);
    if (is_pig) {
        tl.stats.pig_draws_in++;
    }

    const BatchMode bmode = static_cast<BatchMode>(g_batch_mode.load(std::memory_order_relaxed));
    if (bmode == BatchMode::Off || bmode == BatchMode::Telemetry) {
        ApplyDeferredStatesToGL();
        SyncProgramToGL();
        SyncDirtyUniformsToOrig(ps);
        return false;
    }
    if (bmode == BatchMode::Pigman && !is_pig) {
        FlushBatch(FlushReason::NonPigOrOther);
        SyncProgramToGL();
        SyncDirtyUniformsToOrig(ps);
        return false;
    }

    if (ps->batch_prog == 0 || ps->orig_pos2d_uv_loc < 0 || ps->orig_pos2d_uv_loc >= 16) {
        FlushBatch(FlushReason::NonPigOrOther);
        SyncProgramToGL();
        SyncDirtyUniformsToOrig(ps);
        return false;
    }
    if (ps->float_params[2] > 0.0f) {
        FlushBatch(FlushReason::NonPigOrOther);
        SyncProgramToGL();
        SyncDirtyUniformsToOrig(ps);
        return false;
    }

    VAOState& vao = CurrentVAO();
    const AttribDesc& attr = vao.attribs[ps->orig_pos2d_uv_loc];
    if (!attr.enabled || attr.type != GL_FLOAT || attr.size < 4) {
        FlushBatch(FlushReason::NonPigOrOther);
        SyncProgramToGL();
        SyncDirtyUniformsToOrig(ps);
        return false;
    }

    if (count <= 0) return true;
    const size_t out_tri_indices = (mode == GL_TRIANGLES) ? static_cast<size_t>(count)
                                                          : (count >= 3 ? static_cast<size_t>(count - 2) * 3 : 0);
    if (out_tri_indices == 0) return true;

    std::chrono::steady_clock::time_point t0;
    uint64_t flush_ns_before = 0;
    const bool profile_now = g_profile_cpu.load(std::memory_order_relaxed);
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
            SyncProgramToGL();
            SyncDirtyUniformsToOrig(ps);
            return false;
        }
        const GLuint ibo_id = (tl.bound_vao != 0) ? vao.elem_buffer : tl.bound_ibo;
        raw_idx = GetBufferReadPtr(ibo_id, idx_ptr, static_cast<size_t>(count) * elem_size);
        if (!raw_idx) {
            FlushBatch(FlushReason::NonPigOrOther);
            SyncProgramToGL();
            SyncDirtyUniformsToOrig(ps);
            return false;
        }
    } else if (first < 0) {
        FlushBatch(FlushReason::NonPigOrOther);
        SyncProgramToGL();
        SyncDirtyUniformsToOrig(ps);
        return false;
    }

    const size_t stride = (attr.stride == 0) ? (sizeof(float) * static_cast<size_t>(attr.size)) : static_cast<size_t>(attr.stride);
    const ShadowBuffer* vbo_sb = (attr.vbo != 0) ? FindShadowBufferFast(attr.vbo) : nullptr;
    const uint8_t* raw_verts_base = nullptr;
    size_t vbo_avail_bytes = 0;
    if (attr.vbo == 0) {
        raw_verts_base = static_cast<const uint8_t*>(attr.ptr);
        vbo_avail_bytes = SIZE_MAX;
    } else {
        if (!vbo_sb) {
            FlushBatch(FlushReason::NonPigOrOther);
            SyncProgramToGL();
            SyncDirtyUniformsToOrig(ps);
            return false;
        }
        const uintptr_t voff = reinterpret_cast<uintptr_t>(attr.ptr);
        if (voff > vbo_sb->data.size()) {
            FlushBatch(FlushReason::NonPigOrOther);
            SyncProgramToGL();
            SyncDirtyUniformsToOrig(ps);
            return false;
        }
        raw_verts_base = vbo_sb->data.data() + voff;
        vbo_avail_bytes = vbo_sb->data.size() - voff;
    }
    if (!raw_verts_base) {
        FlushBatch(FlushReason::NonPigOrOther);
        SyncProgramToGL();
        SyncDirtyUniformsToOrig(ps);
        return false;
    }

    // Upper-bound capacity check before touching batch state
    const size_t max_possible_new_verts = static_cast<size_t>(count);
    if (max_possible_new_verts > MAX_BATCH_VERTS || out_tri_indices > MAX_BATCH_INDICES) {
        FlushBatch(FlushReason::Capacity);
        SyncProgramToGL();
        SyncDirtyUniformsToOrig(ps);
        return false;
    }

    const bool is_skinned = (ps->kind == ShaderKind::AnimSkinned || ps->kind == ShaderKind::AnimBloomSkinned);

    // O(1) state_version check avoids building/comparing ~280B BatchKey when uniforms haven't changed
    bool key_unchanged = false;
    if (tl.batch_active && tl.batch_ps == ps && tl.batch_key_version == ps->batch_key_version) {
        if (ps->multi_tex_slots > 0) {
            const int u3 = ps->sampler_unit[3];
            const int u4 = ps->sampler_unit[4];
            const GLuint t3 = (ps->b_sampler[3] >= 0 && u3 >= 0 && u3 < 16) ? tl.bound_tex_2d[u3] : 0;
            const GLuint t4 = (ps->b_sampler[4] >= 0 && u4 >= 0 && u4 < 16) ? tl.bound_tex_2d[u4] : 0;
            key_unchanged = (t3 == tl.batch_key.textures[3] && t4 == tl.batch_key.textures[4]);
        } else {
            key_unchanged = true;
            for (int i = 0; i < 6; ++i) {
                const int u = ps->sampler_unit[i];
                const GLuint t = (u >= 0 && u < 16) ? tl.bound_tex_2d[u] : 0;
                if (t != tl.batch_key.textures[i]) {
                    key_unchanged = false;
                    break;
                }
            }
        }
    }

    BatchKey key;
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
        (tl.verts_count + max_possible_new_verts > MAX_BATCH_VERTS ||
         tl.indices_count + out_tri_indices > MAX_BATCH_INDICES)) {
        FlushBatch(FlushReason::Capacity);
    }

    const int su0 = ps->sampler_unit[0];
    const int su1 = ps->sampler_unit[1];
    const int su5 = ps->sampler_unit[5];
    const GLuint draw_tex[3] = {
        (su0 >= 0 && su0 < 16) ? tl.bound_tex_2d[su0] : 0,
        (su1 >= 0 && su1 < 16) ? tl.bound_tex_2d[su1] : 0,
        (ps->is_triple_atlas && su5 >= 0 && su5 < 16) ? tl.bound_tex_2d[su5]
                                                      : ((su1 >= 0 && su1 < 16) ? tl.bound_tex_2d[su1] : 0)
    };

    if (tl.verts.empty()) {
        tl.EnsureScratchBuffers();
    }
    BatchVertex* const v_base = tl.verts.data();
    uint16_t* const i_base = tl.indices.data();
    const bool use_multi_tex = (ps->multi_tex_slots > 0);
    const bool use_multi_mat = (ps->multi_mat_slots > 0);
    const bool triple = ps->is_triple_atlas;
    int max_slots = ps->multi_tex_slots;
    if (max_slots > kDedicatedTexSlots) {
        const int u3 = ps->sampler_unit[3];
        const int u4 = ps->sampler_unit[4];
        const bool u3_conflict = (ps->b_sampler[3] >= 0) && (u3 == 0 || u3 == 1 || u3 == 2 || u3 == 5);
        const bool u4_conflict = (ps->b_sampler[4] >= 0) && (u4 == 0 || u4 == 1 || u4 == 2 || u4 == 5);
        if (u3_conflict || u4_conflict) {
            max_slots = kDedicatedTexSlots;
        }
    }

    const bool use_atlas = use_multi_tex && (bmode == BatchMode::Dxt5Atlas || bmode == BatchMode::RtAtlas);
    DrawAtlasSlot atlas_slots[3];
    if (use_atlas) {
        const int num_check_slots = triple ? 3 : 2;
        const uint64_t cur_frame = tl.stats.frames;
        if (bmode == BatchMode::Dxt5Atlas) {
            if (!tl.dxt5_atlas.ready && !tl.dxt5_atlas.disabled) {
                tl.dxt5_atlas.EnsureInit(tl.active_tex_unit, tl.bound_tex_2d);
            }
            if (tl.dxt5_atlas.ready) {
                for (int i = 0; i < num_check_slots; ++i) {
                    const GLuint t = draw_tex[i];
                    atlas_slots[i].eff_tex = t;
                    if (t != 0 && !tl.dxt5_atlas.IsAtlasTex(t)) {
                        v4::Dxt5AtlasEntry* ae = tl.dxt5_atlas.FindResident(t);
                        if (ae != nullptr) {
                            if (ae->generation == g_tex_tracking.GetTexGenLockFree(t)) {
                                if (ae->last_used_frame != cur_frame) ae->last_used_frame = cur_frame;
                                atlas_slots[i].eff_tex = tl.dxt5_atlas.pages[ae->page].gl_tex;
                                atlas_slots[i].remap_uv = true;
                                atlas_slots[i].is_hit = true;
                                atlas_slots[i].u0 = ae->u0;
                                atlas_slots[i].v0 = ae->v0;
                                atlas_slots[i].du = ae->du;
                                atlas_slots[i].dv = ae->dv;
                                atlas_slots[i].min_u = ae->min_u;
                                atlas_slots[i].max_u = ae->max_u;
                                atlas_slots[i].min_v = ae->min_v;
                                atlas_slots[i].max_v = ae->max_v;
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
                    atlas_slots[i].eff_tex = t;
                    if (t != 0 && t != tl.rt_atlas.rt_tex) {
                        v4::RtAtlasEntry* ae = tl.rt_atlas.FindResident(t);
                        if (ae != nullptr) {
                            if (ae->generation == g_tex_tracking.GetTexGenLockFree(t)) {
                                if (ae->last_used_frame != cur_frame) ae->last_used_frame = cur_frame;
                                atlas_slots[i].eff_tex = tl.rt_atlas.rt_tex;
                                atlas_slots[i].remap_uv = true;
                                atlas_slots[i].is_hit = true;
                                atlas_slots[i].u0 = ae->u0;
                                atlas_slots[i].v0 = ae->v0;
                                atlas_slots[i].du = ae->du;
                                atlas_slots[i].dv = ae->dv;
                                atlas_slots[i].min_u = ae->min_u;
                                atlas_slots[i].max_u = ae->max_u;
                                atlas_slots[i].min_v = ae->min_v;
                                atlas_slots[i].max_v = ae->max_v;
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

    for (int attempt = 0; attempt < 2; ++attempt) {
        if (!tl.batch_active) {
            tl.batch_active = true;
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
        }

        const size_t saved_verts = tl.verts_count;
        const size_t saved_indices = tl.indices_count;
        const int saved_tex_count = tl.batch_tex_count;
        const int saved_mat_count = tl.batch_mat_count;
        const int saved_last_mat_slot = tl.last_mat_slot;
        const uint64_t saved_last_mat_version = tl.last_mat_version;

        float out_m = 0.0f;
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
            out_m = static_cast<float>(mat_slot);
        }

        int local_slot[3] = {-1, -1, -1};
        int local_atlas_slot[3] = {-1, -1, -1};
        uint64_t draw_atlas_hits = 0;
        uint64_t draw_atlas_misses = 0;
        bool tex_overflow = false;

        if (!is_skinned && mode == GL_TRIANGLE_STRIP && count == 4) {
            // Fast-Path 1: 4-vertex non-skinned Quad (majority of DST anim parts)
            const float* mw = ps->matrix_w;
            const float mw0 = mw[0], mw1 = mw[1], mw2 = mw[2];
            const float mw4 = mw[4], mw5 = mw[5], mw6 = mw[6];
            const float mw12 = mw[12], mw13 = mw[13], mw14 = mw[14];

            uint32_t sv[4];
            if (!is_indexed) {
                const uint32_t f0 = static_cast<uint32_t>(first);
                sv[0] = f0;
                sv[1] = f0 + 1;
                sv[2] = f0 + 2;
                sv[3] = f0 + 3;
            } else if (elem_size == 2) {
                uint16_t s4[4];
                memcpy(s4, raw_idx, 8);
                sv[0] = s4[0];
                sv[1] = s4[1];
                sv[2] = s4[2];
                sv[3] = s4[3];
            } else {
                sv[0] = ReadSrcIdx(true, 0, elem_size, raw_idx, 0);
                sv[1] = ReadSrcIdx(true, 0, elem_size, raw_idx, 1);
                sv[2] = ReadSrcIdx(true, 0, elem_size, raw_idx, 2);
                sv[3] = ReadSrcIdx(true, 0, elem_size, raw_idx, 3);
            }

            BatchVertex* dst_v = v_base + saved_verts;
            float px4[4], py4[4], u4[4], v4[4], s4_out[4];
            const size_t max_sv = static_cast<size_t>(
                std::max(std::max(sv[0], sv[1]), std::max(sv[2], sv[3])));
            const bool all_in_bounds = (max_sv * stride + 16u <= vbo_avail_bytes);
            for (int k = 0; k < 4; ++k) {
                const size_t byte_off = static_cast<size_t>(sv[k]) * stride;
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
                float out_s = sampler_idx;
                if (use_multi_tex) {
                    const int os = (sampler_idx < 0.5f) ? 0
                                                        : ((triple && sampler_idx >= 1.5f) ? 2 : 1);
                    out_s = static_cast<float>(ResolveTexAndUV(
                        draw_tex, atlas_slots, use_atlas, bmode, os, max_slots,
                        local_slot, local_atlas_slot, noted_os, u4[k], v4[k],
                        draw_atlas_hits, draw_atlas_misses, tex_overflow));
                    if (tex_overflow) break;
                }
                s4_out[k] = out_s;
            }

            if (!tex_overflow) {
#if DST_BATCH_SSE2
                const __m128 vpx = _mm_loadu_ps(px4);
                const __m128 vpy = _mm_loadu_ps(py4);
                const __m128 vwx = _mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_set1_ps(mw0), vpx),
                                                         _mm_mul_ps(_mm_set1_ps(mw4), vpy)),
                                              _mm_set1_ps(mw12));
                const __m128 vwy = _mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_set1_ps(mw1), vpx),
                                                         _mm_mul_ps(_mm_set1_ps(mw5), vpy)),
                                              _mm_set1_ps(mw13));
                const __m128 vwz = _mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_set1_ps(mw2), vpx),
                                                         _mm_mul_ps(_mm_set1_ps(mw6), vpy)),
                                              _mm_set1_ps(mw14));
                alignas(16) float wx4[4], wy4[4], wz4[4];
                _mm_store_ps(wx4, vwx);
                _mm_store_ps(wy4, vwy);
                _mm_store_ps(wz4, vwz);
                for (int k = 0; k < 4; ++k) {
                    dst_v[k] = BatchVertex{wx4[k], wy4[k], wz4[k], u4[k], v4[k], s4_out[k], out_m};
                }
#else
                for (int k = 0; k < 4; ++k) {
                    dst_v[k] = BatchVertex{
                        mw0 * px4[k] + mw4 * py4[k] + mw12,
                        mw1 * px4[k] + mw5 * py4[k] + mw13,
                        mw2 * px4[k] + mw6 * py4[k] + mw14,
                        u4[k], v4[k], s4_out[k], out_m
                    };
                }
#endif
                const uint16_t b = static_cast<uint16_t>(saved_verts);
                uint16_t* dst_i = i_base + saved_indices;
                dst_i[0] = b;
                dst_i[1] = static_cast<uint16_t>(b + 1);
                dst_i[2] = static_cast<uint16_t>(b + 2);
                dst_i[3] = static_cast<uint16_t>(b + 1);
                dst_i[4] = static_cast<uint16_t>(b + 3);
                dst_i[5] = static_cast<uint16_t>(b + 2);
                tl.verts_count = saved_verts + 4;
                tl.indices_count = saved_indices + 6;
            }
        } else if (!is_indexed) {
            // Fast-Path 2: Non-indexed linear vertices (no remap needed)
            BatchVertex* dst_v = v_base + saved_verts;
            if (!is_skinned) {
                const float* mw = ps->matrix_w;
                const float mw0 = mw[0], mw1 = mw[1], mw2 = mw[2];
                const float mw4 = mw[4], mw5 = mw[5], mw6 = mw[6];
                const float mw12 = mw[12], mw13 = mw[13], mw14 = mw[14];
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
                    float v = raw_v;
                    float out_s = sampler_idx;
                    if (use_multi_tex) {
                        const int os = (sampler_idx < 0.5f) ? 0
                                                            : ((triple && sampler_idx >= 1.5f) ? 2 : 1);
                        out_s = static_cast<float>(ResolveTexAndUV(
                            draw_tex, atlas_slots, use_atlas, bmode, os, max_slots,
                            local_slot, local_atlas_slot, noted_os, u, v,
                            draw_atlas_hits, draw_atlas_misses, tex_overflow));
                        if (tex_overflow) break;
                    }
                    dst_v[i] = BatchVertex{
                        mw0 * px + mw4 * py + mw12,
                        mw1 * px + mw5 * py + mw13,
                        mw2 * px + mw6 * py + mw14,
                        u, v, out_s, out_m
                    };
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
                    float out_s = sampler_idx;
                    if (use_multi_tex) {
                        const int os = (sampler_idx < 0.5f) ? 0
                                                            : ((triple && sampler_idx >= 1.5f) ? 2 : 1);
                        out_s = static_cast<float>(ResolveTexAndUV(
                            draw_tex, atlas_slots, use_atlas, bmode, os, max_slots,
                            local_slot, local_atlas_slot, noted_os, u, v,
                            draw_atlas_hits, draw_atlas_misses, tex_overflow));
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
                        u, v, out_s, out_m
                    };
                }
            }

            if (!tex_overflow) {
                const uint16_t b = static_cast<uint16_t>(saved_verts);
                uint16_t* dst_i = i_base + saved_indices;
                if (mode == GL_TRIANGLES) {
                    for (GLsizei i = 0; i < count; ++i) {
                        dst_i[i] = static_cast<uint16_t>(b + i);
                    }
                } else {
                    size_t oi = 0;
                    for (GLsizei i = 0; i + 2 < count; ++i) {
                        const uint16_t i0 = static_cast<uint16_t>(b + i);
                        const uint16_t i1 = static_cast<uint16_t>(b + i + 1);
                        const uint16_t i2 = static_cast<uint16_t>(b + i + 2);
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
                            ps->matrix_w, triple, max_slots, bmode, out_m,
                            draw_tex, atlas_slots, local_slot, local_atlas_slot, noted_os,
                            cur_gen, v_base, i_base, v_cnt, i_cnt,
                            draw_atlas_hits, draw_atlas_misses, tex_overflow);
                    } else {
                        PackIndexed16NonSkinned<false, false>(
                            idx16, count, raw_verts_base, vbo_avail_bytes, stride,
                            ps->matrix_w, triple, max_slots, bmode, out_m,
                            draw_tex, atlas_slots, local_slot, local_atlas_slot, noted_os,
                            cur_gen, v_base, i_base, v_cnt, i_cnt,
                            draw_atlas_hits, draw_atlas_misses, tex_overflow);
                    }
                } else {
                    if (use_atlas) {
                        PackIndexed16NonSkinned<true, true>(
                            idx16, count, raw_verts_base, vbo_avail_bytes, stride,
                            ps->matrix_w, triple, max_slots, bmode, out_m,
                            draw_tex, atlas_slots, local_slot, local_atlas_slot, noted_os,
                            cur_gen, v_base, i_base, v_cnt, i_cnt,
                            draw_atlas_hits, draw_atlas_misses, tex_overflow);
                    } else {
                        PackIndexed16NonSkinned<false, true>(
                            idx16, count, raw_verts_base, vbo_avail_bytes, stride,
                            ps->matrix_w, triple, max_slots, bmode, out_m,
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

            auto emit_vertex = [&](uint32_t src_v) -> uint16_t {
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

                float out_s = sampler_idx;
                if (use_multi_tex) {
                    const int os = (sampler_idx < 0.5f) ? 0
                                                        : ((triple && sampler_idx >= 1.5f) ? 2 : 1);
                    out_s = static_cast<float>(ResolveTexAndUV(
                        draw_tex, atlas_slots, use_atlas, bmode, os, max_slots,
                        local_slot, local_atlas_slot, noted_os, u, v,
                        draw_atlas_hits, draw_atlas_misses, tex_overflow));
                    if (tex_overflow) return 0;
                }

                const uint16_t dst_idx = static_cast<uint16_t>(v_cnt);
                v_base[v_cnt++] = BatchVertex{wx, wy, wz, u, v, out_s, out_m};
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
                        const uint16_t idx = emit_vertex(s);
                        if (tex_overflow) break;
                        i_base[i_cnt++] = idx;
                    }
                } else {
                    for (GLsizei i = 0; i + 2 < count; ++i) {
                        uint16_t s0, s1, s2;
                        memcpy(&s0, idx16 + i, 2);
                        memcpy(&s1, idx16 + i + 1, 2);
                        memcpy(&s2, idx16 + i + 2, 2);
                        const uint16_t i0 = emit_vertex(s0);
                        if (tex_overflow) break;
                        const uint16_t i1 = emit_vertex(s1);
                        if (tex_overflow) break;
                        const uint16_t i2 = emit_vertex(s2);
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
                        const uint16_t idx = emit_vertex(ReadSrcIdx(true, 0, elem_size, raw_idx, i));
                        if (tex_overflow) break;
                        i_base[i_cnt++] = idx;
                    }
                } else {
                    for (GLsizei i = 0; i + 2 < count; ++i) {
                        const uint16_t i0 = emit_vertex(ReadSrcIdx(true, 0, elem_size, raw_idx, i));
                        if (tex_overflow) break;
                        const uint16_t i1 = emit_vertex(ReadSrcIdx(true, 0, elem_size, raw_idx, i + 1));
                        if (tex_overflow) break;
                        const uint16_t i2 = emit_vertex(ReadSrcIdx(true, 0, elem_size, raw_idx, i + 2));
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
            tl.batch_tex_count = saved_tex_count;
            tl.batch_mat_count = saved_mat_count;
            tl.last_mat_slot = saved_last_mat_slot;
            tl.last_mat_version = saved_last_mat_version;
            FlushBatch(FlushReason::KeyTex);
            continue;
        }

        tl.stats.batched_draws_in++;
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
    LogMsg("[DSTBatch] V3/V4 Unified Initialized (mode=%s, multi-texture %d-slot + %d-mat + hot-switch dxt5_atlas/rt_atlas, profile=%s)",
           ModeName(tl.active_atlas_mode), kMaxBatchTexSlots, kMaxBatchMatSlots,
           g_profile_cpu.load(std::memory_order_relaxed) ? "on" : "off");
}

void OnContextReset() {
    tl.batch_active = false;
    tl.batch_ps = nullptr;
    tl.batch_key_version = 0;
    tl.batch_tex_count = 0;
    tl.batch_mat_count = 0;
    tl.last_mat_version = 0;
    tl.last_mat_slot = -1;
    tl.verts_count = 0;
    tl.indices_count = 0;

    tl.gl_res_initialized = false;
    tl.use_dynamic_subdata = false;
    tl.batch_vao = 0;
    tl.batch_bind_vao_fn = nullptr;
    tl.batch_vbo = 0;
    tl.batch_ibo = 0;
    tl.batch_vbo_cap = 0;
    tl.batch_ibo_cap = 0;
    tl.dxt5_atlas.ResetWithoutGL();
    tl.rt_atlas.ResetWithoutGL();
    DrainRetiredBuffers(true);

    tl.active_tex_synced = false;
    tl.active_tex_unit = 0;
    memset(tl.tex_synced, 0, sizeof(tl.tex_synced));
    memset(tl.bound_tex_2d, 0, sizeof(tl.bound_tex_2d));
    memset(tl.batch_unit_tex, 0, sizeof(tl.batch_unit_tex));

    tl.prog_synced = false;
    tl.bound_program = 0;
    tl.bound_ps = nullptr;
    tl.gl_prog_synced = false;
    tl.gl_program = 0;
    tl.vbo_synced = false;
    tl.bound_vbo = 0;
    tl.ibo_synced = false;
    tl.bound_ibo = 0;
    tl.vao_synced = false;
    tl.bound_vao = 0;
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

void OnEndOfFrame() {
    FlushBatch(FlushReason::EndOfFrame);
    DrainRetiredBuffers(false);
    tl.stats.frames++;
    tl.stats.window_frames++;
    if (tl.stats.frames % 30 == 0) {
        RefreshModeFromEnvOrFile();
        RefreshProfileFromFile();
    }

    const BatchMode cur_mode = static_cast<BatchMode>(g_batch_mode.load(std::memory_order_relaxed));
    if (cur_mode != tl.active_atlas_mode) {
        LogMsg("[DSTBatch] Hot switch: %s -> %s", ModeName(tl.active_atlas_mode), ModeName(cur_mode));
        if (tl.active_atlas_mode == BatchMode::Dxt5Atlas) {
            tl.dxt5_atlas.DestroyGL(tl.batch_unit_tex, kDedicatedTexSlots);
        } else if (tl.active_atlas_mode == BatchMode::RtAtlas) {
            tl.rt_atlas.DestroyGL(tl.batch_unit_tex, kDedicatedTexSlots);
        }
        tl.active_atlas_mode = cur_mode;
    }

    if (cur_mode == BatchMode::Dxt5Atlas) {
        tl.dxt5_atlas.EndOfFrameMaintain(tl.stats.frames, g_tex_tracking, tl.active_tex_unit, tl.bound_tex_2d);
    } else if (cur_mode == BatchMode::RtAtlas) {
        ApplyDeferredStatesToGL();
        SyncProgramToGL();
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
        };
        tl.rt_atlas.TickEndOfFrame(
            tl.stats.frames, g_tex_tracking,
            tl.batch_unit_tex, kDedicatedTexSlots,
            tl.active_tex_unit, tl.bound_tex_2d,
            tl.bound_vao, tl.bound_vbo, tl.bound_ibo, tl.gl_program,
            restore_vao0);
    }

    if (tl.stats.frames % 60 == 0) {
        auto now = std::chrono::steady_clock::now();
        double sec = std::chrono::duration<double>(now - tl.stats.window_start).count();
        const bool prof_on = g_profile_cpu.load(std::memory_order_relaxed);
        if (!prof_on) {
            if (sec >= 2.0) {
                tl.stats.window_frames = 0;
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
                          tl.rt_atlas.residents.size(), tl.rt_atlas.tiles_used,
                          tl.rt_atlas.grid_dim * tl.rt_atlas.grid_dim, hit_pct,
                          static_cast<unsigned long long>(tl.rt_atlas.total_blits),
                          static_cast<unsigned long long>(tl.rt_atlas.total_evicts));
        }

        LogMsg("[DSTBatch] mode=%s | FPS=%.1f | total_draws/f=%.1f | anim_in/f=%.1f "
               "(anim=%.0f, skin=%.0f, bloom=%.0f, bloom_skin=%.0f) | batched_in/f=%.1f -> batches_out/f=%.1f | saved/f=%.1f | avg_tex/b=%.2f | avg_mat/b=%.2f%s | "
               "suppressed_gl/f=%.1f | batch_cpu_ms/f=%.3f | flush_ms/f=%.3f | avg_verts=%.1f | "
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
               saved / f,
               avg_tex,
               avg_mat,
               atlas_buf,
               tl.stats.suppressed_gl_calls / f,
               (total_cpu_ns / 1000000.0) / f,
               (tl.stats.flush_cpu_ns / 1000000.0) / f,
               avg_v,
               fr[0] / f, fr[1] / f, fr[2] / f, fr[3] / f, fr[4] / f,
               fr[5] / f, fr[6] / f, fr[7] / f, fr[8] / f);

        tl.stats.window_frames = 0;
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
    if (unit >= 0 && unit < 16) {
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
    if (target == GL_TEXTURE_2D && tl.active_tex_unit >= 0 && tl.active_tex_unit < 16) {
        if (tl.tex_synced[tl.active_tex_unit] && tl.bound_tex_2d[tl.active_tex_unit] == texture) {
            tl.stats.suppressed_gl_calls++;
            return;
        }
        tl.bound_tex_2d[tl.active_tex_unit] = texture;
        tl.tex_synced[tl.active_tex_unit] = true;
        if (tl.active_tex_unit >= 6 && tl.active_tex_unit < 16) {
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
            for (int u = 0; u < 16; ++u) {
                if (tl.bound_tex_2d[u] == t) {
                    tl.bound_tex_2d[u] = 0;
                    tl.tex_synced[u] = false;
                }
            }
            for (int s = 0; s < kDedicatedTexSlots; ++s) {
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
    if (target == GL_TEXTURE_2D && tl.active_tex_unit >= 0 && tl.active_tex_unit < 16) {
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
    if (target == GL_TEXTURE_2D && tl.active_tex_unit >= 0 && tl.active_tex_unit < 16) {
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
    if (target == GL_TEXTURE_2D && tl.active_tex_unit >= 0 && tl.active_tex_unit < 16) {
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
    if (target == GL_TEXTURE_2D && tl.active_tex_unit >= 0 && tl.active_tex_unit < 16) {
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
        ++ps->batch_key_version;
        ++ps->mat_version;
        if (k != ShaderKind::Unknown) {
            if (ps->batch_prog) {
                real_glDeleteProgram(ps->batch_prog);
                ps->batch_prog = 0;
            }
            ps->is_triple_atlas = HasDefine(it_fs->second.source, "TRIPLE_ATLAS");
            ps->multi_tex_slots = 0;
            ps->multi_mat_slots = 0;
            ps->batch_prog = CompileBatchProgram(k, it_vs->second.source, it_fs->second.source,
                                                 &ps->multi_tex_slots, &ps->multi_mat_slots);
            MapProgramUniforms(ps);
            LogMsg("[DSTBatch] Recognized program %u as %s (batch_prog=%u, POS2D_UV=%d, multi_tex=%d, multi_mat=%d, triple=%d)",
                   program, ShaderKindName(k), ps->batch_prog, ps->orig_pos2d_uv_loc,
                   ps->multi_tex_slots, ps->multi_mat_slots, ps->is_triple_atlas ? 1 : 0);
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
            if (it->second->batch_prog) real_glDeleteProgram(it->second->batch_prog);
            delete it->second;
            g_programs.erase(it);
        }
    }
    real_glDeleteProgram(program);
}

void DST_GL_APIENTRY Hook_glUseProgram(GLuint program) {
    dst::host::EnsureInitFast();
    if (tl.prog_synced && tl.bound_program == program) {
        tl.stats.suppressed_gl_calls++;
        return;
    }
    tl.bound_program = program;
    tl.bound_ps = FindProgramState(program);
    tl.prog_synced = true;
    if (!tl.batch_active) {
        SyncProgramToGL();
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
    if (!ps || ps->kind == ShaderKind::Unknown || loc < 0 || !v || count <= 0) return false;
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
    if (!ps || ps->kind == ShaderKind::Unknown || loc < 0 || !v || count <= 0) return false;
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
    SyncProgramToGL();
    real_glUniform1i(location, v0);
}

void DST_GL_APIENTRY Hook_glUniform1iv(GLint location, GLsizei count, const GLint* value) {
    dst::host::EnsureInitFast();
    if (DeferUniformInt(location, count, value)) return;
    SyncProgramToGL();
    real_glUniform1iv(location, count, value);
}

void DST_GL_APIENTRY Hook_glUniform1f(GLint location, GLfloat v0) {
    dst::host::EnsureInitFast();
    SyncProgramToGL();
    if (real_glUniform1f) real_glUniform1f(location, v0);
}

void DST_GL_APIENTRY Hook_glUniform1fv(GLint location, GLsizei count, const GLfloat* value) {
    dst::host::EnsureInitFast();
    SyncProgramToGL();
    if (real_glUniform1fv) real_glUniform1fv(location, count, value);
}

void DST_GL_APIENTRY Hook_glUniform2fv(GLint location, GLsizei count, const GLfloat* value) {
    dst::host::EnsureInitFast();
    SyncProgramToGL();
    if (real_glUniform2fv) real_glUniform2fv(location, count, value);
}

void DST_GL_APIENTRY Hook_glUniform3f(GLint location, GLfloat v0, GLfloat v1, GLfloat v2) {
    dst::host::EnsureInitFast();
    float arr[3] = {v0, v1, v2};
    if (DeferUniformFloat(location, 3, 1, arr)) return;
    SyncProgramToGL();
    if (real_glUniform3f) real_glUniform3f(location, v0, v1, v2);
}

void DST_GL_APIENTRY Hook_glUniform3fv(GLint location, GLsizei count, const GLfloat* value) {
    dst::host::EnsureInitFast();
    if (DeferUniformFloat(location, 3, count, value)) return;
    SyncProgramToGL();
    real_glUniform3fv(location, count, value);
}

void DST_GL_APIENTRY Hook_glUniform4f(GLint location, GLfloat v0, GLfloat v1, GLfloat v2, GLfloat v3) {
    dst::host::EnsureInitFast();
    float arr[4] = {v0, v1, v2, v3};
    if (DeferUniformFloat(location, 4, 1, arr)) return;
    SyncProgramToGL();
    if (real_glUniform4f) real_glUniform4f(location, v0, v1, v2, v3);
}

void DST_GL_APIENTRY Hook_glUniform4fv(GLint location, GLsizei count, const GLfloat* value) {
    dst::host::EnsureInitFast();
    if (DeferUniformFloat(location, 4, count, value)) return;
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
    if (ps && ps->kind != ShaderKind::Unknown && location >= 0 && value && count >= 1 && transpose == GL_FALSE) {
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
        tl.bound_vbo = buffer;
        tl.vbo_synced = true;
    } else if (target == GL_ELEMENT_ARRAY_BUFFER) {
        if (tl.bound_vao == 0) {
            if (tl.ibo_synced && tl.bound_ibo == buffer) {
                tl.stats.suppressed_gl_calls++;
                return;
            }
            tl.bound_ibo = buffer;
            tl.ibo_synced = true;
            tl.vao0.elem_buffer = buffer;
            tl.vao0.elem_synced = true;
        } else {
            VAOState& v = CurrentVAO();
            if (v.elem_synced && v.elem_buffer == buffer) {
                tl.stats.suppressed_gl_calls++;
                return;
            }
            tl.bound_ibo = buffer;
            v.elem_buffer = buffer;
            v.elem_synced = true;
        }
    }
    real_glBindBuffer(target, buffer);
}

void DST_GL_APIENTRY Hook_glBufferData(GLenum target, GLsizeiptr size, const GLvoid* data, GLenum usage) {
    dst::host::EnsureInitFast();
    const GLuint id = (target == GL_ARRAY_BUFFER) ? tl.bound_vbo
                    : (target == GL_ELEMENT_ARRAY_BUFFER ? ((tl.bound_vao != 0) ? CurrentVAO().elem_buffer : tl.bound_ibo) : 0);
    if (id != 0 && size >= 0) {
        ShadowBuffer* sb = GetOrCreateShadowBuffer(id);
        sb->data.resize(static_cast<size_t>(size));
        if (data && size > 0) memcpy(sb->data.data(), data, static_cast<size_t>(size));
    }
    real_glBufferData(target, size, data, usage);
}

void DST_GL_APIENTRY Hook_glBufferSubData(GLenum target, GLintptr offset, GLsizeiptr size, const GLvoid* data) {
    dst::host::EnsureInitFast();
    const GLuint id = (target == GL_ARRAY_BUFFER) ? tl.bound_vbo
                    : (target == GL_ELEMENT_ARRAY_BUFFER ? ((tl.bound_vao != 0) ? CurrentVAO().elem_buffer : tl.bound_ibo) : 0);
    if (id != 0 && data && offset >= 0 && size > 0) {
        ShadowBuffer* sb = GetOrCreateShadowBuffer(id);
        if (sb->data.size() < static_cast<size_t>(offset + size)) {
            sb->data.resize(static_cast<size_t>(offset + size));
        }
        memcpy(sb->data.data() + offset, data, static_cast<size_t>(size));
    }
    real_glBufferSubData(target, offset, size, data);
}

void* DST_GL_APIENTRY Hook_glMapBuffer(GLenum target, GLenum access) {
    dst::host::EnsureInitFast();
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
    const GLuint id = (target == GL_ARRAY_BUFFER) ? tl.bound_vbo
                    : (target == GL_ELEMENT_ARRAY_BUFFER ? ((tl.bound_vao != 0) ? CurrentVAO().elem_buffer : tl.bound_ibo) : 0);
    if (id != 0) {
        ShadowBuffer* sb = FindShadowBufferFast(id);
        if (sb && sb->mapped_ptr && sb->mapped_access != GL_READ_ONLY && !sb->data.empty()) {
            memcpy(sb->data.data(), sb->mapped_ptr, sb->data.size());
        }
        if (sb) sb->mapped_ptr = nullptr;
    }
    return real_glUnmapBuffer(target);
}

void DST_GL_APIENTRY Hook_glDeleteBuffers(GLsizei n, const GLuint* buffers) {
    dst::host::EnsureInitFast();
    FlushBatch(FlushReason::StateChange);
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
                    }
                }
            };
            invalidate_vao(tl.vao0);
            for (auto& kv : tl.vaos) {
                invalidate_vao(kv.second);
            }
        }
    }
    if (real_glDeleteBuffers) real_glDeleteBuffers(n, buffers);
}

void DST_GL_APIENTRY Hook_glBindVertexArray(GLuint array) {
    dst::host::EnsureInitFast();
    if (tl.vao_synced && tl.bound_vao == array) {
        tl.stats.suppressed_gl_calls++;
        return;
    }
    FlushBatch(FlushReason::StateChange);
    tl.bound_vao = array;
    tl.vao_synced = true;
    if (real_glBindVertexArray) real_glBindVertexArray(array);
}

void DST_GL_APIENTRY Hook_glVertexAttribPointer(GLuint index, GLint size, GLenum type, GLboolean normalized, GLsizei stride, const GLvoid* pointer) {
    dst::host::EnsureInitFast();
    if (index < 16) {
        AttribDesc& a = CurrentVAO().attribs[index];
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
    }
    real_glVertexAttribPointer(index, size, type, normalized, stride, pointer);
}

void DST_GL_APIENTRY Hook_glEnableVertexAttribArray(GLuint index) {
    dst::host::EnsureInitFast();
    if (index < 16) {
        AttribDesc& a = CurrentVAO().attribs[index];
        if (a.enabled_known && a.enabled) {
            tl.stats.suppressed_gl_calls++;
            return;
        }
        a.enabled = true;
        a.enabled_known = true;
    }
    real_glEnableVertexAttribArray(index);
}

void DST_GL_APIENTRY Hook_glDisableVertexAttribArray(GLuint index) {
    dst::host::EnsureInitFast();
    if (index < 16) {
        AttribDesc& a = CurrentVAO().attribs[index];
        if (a.enabled_known && !a.enabled) {
            tl.stats.suppressed_gl_calls++;
            return;
        }
        a.enabled = false;
        a.enabled_known = true;
    }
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
    FlushBatch(FlushReason::StateChange);
    real_glScissor(x, y, width, height);
}

void DST_GL_APIENTRY Hook_glViewport(GLint x, GLint y, GLsizei width, GLsizei height) {
    dst::host::EnsureInitFast();
    FlushBatch(FlushReason::StateChange);
    real_glViewport(x, y, width, height);
}

void DST_GL_APIENTRY Hook_glBindFramebuffer(GLenum target, GLuint framebuffer) {
    dst::host::EnsureInitFast();
    FlushBatch(FlushReason::StateChange);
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
        real_glDrawElements(mode, count, type, indices);
    }
}

void DST_GL_APIENTRY Hook_glDrawArrays(GLenum mode, GLint first, GLsizei count) {
    dst::host::EnsureInitFast();
    if (!TryBatchDraw(false, mode, first, count, 0, nullptr)) {
        real_glDrawArrays(mode, first, count);
    }
}

} // namespace dst::batch
