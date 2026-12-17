#ifndef GL_SILENCE_DEPRECATION
#define GL_SILENCE_DEPRECATION 1
#endif

#include <OpenGL/OpenGL.h>
#include <OpenGL/gl.h>
#include <OpenGL/glext.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <mutex>
#include <objc/message.h>
#include <objc/runtime.h>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#define DYLD_INTERPOSE(_replacement, _replacee) \
    __attribute__((used)) static struct { \
        const void* replacement; \
        const void* replacee; \
    } _interpose_##_replacee __attribute__((section("__DATA,__interpose"))) = { \
        (const void*)(unsigned long)&_replacement, \
        (const void*)(unsigned long)&_replacee \
    };

namespace {

// -----------------------------------------------------------------------------
// Mode & Logging
// -----------------------------------------------------------------------------

enum class BatchMode : int {
    Off = 0,
    Telemetry = 1,
    Pigman = 2,
    All = 3,
};

static std::atomic<int> g_batch_mode{static_cast<int>(BatchMode::Pigman)};
static std::once_flag g_init_once;
static std::mutex g_log_mutex;
static FILE* g_log_file = nullptr;

static const char* ModeName(BatchMode m) {
    switch (m) {
        case BatchMode::Off: return "off";
        case BatchMode::Telemetry: return "telemetry";
        case BatchMode::Pigman: return "pigman";
        case BatchMode::All: return "all";
    }
    return "pigman";
}

static BatchMode ParseModeString(const char* s) {
    if (!s) return BatchMode::Pigman;
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') ++s;
    if (strncmp(s, "off", 3) == 0) return BatchMode::Off;
    if (strncmp(s, "telemetry", 9) == 0) return BatchMode::Telemetry;
    if (strncmp(s, "all", 3) == 0) return BatchMode::All;
    if (strncmp(s, "pigman", 6) == 0) return BatchMode::Pigman;
    return BatchMode::Pigman;
}

static constexpr int kBatchTexUnitBase = 6;
static constexpr int kMaxBatchTexSlots = 10; // Dedicated GL_TEXTURE6..GL_TEXTURE15 (DST uses SAMPLER[0..5])

static std::string GetLogPath() {
    const char* home = getenv("HOME");
    if (!home) home = "/tmp";
    return std::string(home) + "/Documents/Klei/DoNotStarveTogether/dst_batch_stats.log";
}

static std::string GetModeFilePath() {
    const char* home = getenv("HOME");
    if (!home) home = "/tmp";
    return std::string(home) + "/Documents/Klei/DoNotStarveTogether/dst_batch_mode.txt";
}

static void LogMsg(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
static void LogMsg(const char* fmt, ...) {
    std::lock_guard<std::mutex> lk(g_log_mutex);
    if (!g_log_file) {
        g_log_file = fopen(GetLogPath().c_str(), "w");
        if (!g_log_file) return;
    }
    va_list ap;
    va_start(ap, fmt);
    vfprintf(g_log_file, fmt, ap);
    va_end(ap);
    fputc('\n', g_log_file);
    fflush(g_log_file);
}

static void RefreshModeFromEnvOrFile() {
    static std::atomic<bool> env_checked{false};
    if (!env_checked.exchange(true)) {
        const char* env_mode = getenv("DST_BATCH_MODE");
        if (env_mode && *env_mode) {
            g_batch_mode.store(static_cast<int>(ParseModeString(env_mode)), std::memory_order_relaxed);
        }
    }
    FILE* f = fopen(GetModeFilePath().c_str(), "r");
    if (f) {
        char buf[64] = {0};
        if (fgets(buf, sizeof(buf), f)) {
            g_batch_mode.store(static_cast<int>(ParseModeString(buf)), std::memory_order_relaxed);
        }
        fclose(f);
    }
}

// -----------------------------------------------------------------------------
// Real OpenGL Function Pointers
// -----------------------------------------------------------------------------

static void* g_gl_lib = nullptr;

using PFN_dlsym = void* (*)(void*, const char*);
static PFN_dlsym real_dlsym = nullptr;

static void* (*real_glMapBuffer)(GLenum, GLenum) = nullptr;
static GLboolean (*real_glUnmapBuffer)(GLenum) = nullptr;
static void (*real_glBindBuffer)(GLenum, GLuint) = nullptr;
static void (*real_glBufferData)(GLenum, GLsizeiptr, const GLvoid*, GLenum) = nullptr;
static void (*real_glBufferSubData)(GLenum, GLintptr, GLsizeiptr, const GLvoid*) = nullptr;
static void (*real_glGenBuffers)(GLsizei, GLuint*) = nullptr;
static void (*real_glDeleteBuffers)(GLsizei, const GLuint*) = nullptr;
static void (*real_glVertexAttribPointer)(GLuint, GLint, GLenum, GLboolean, GLsizei, const GLvoid*) = nullptr;
static void (*real_glEnableVertexAttribArray)(GLuint) = nullptr;
static void (*real_glDisableVertexAttribArray)(GLuint) = nullptr;
static void (*real_glBindVertexArray)(GLuint) = nullptr;
static void (*real_glUseProgram)(GLuint) = nullptr;
static GLuint (*real_glCreateShader)(GLenum) = nullptr;
static void (*real_glShaderSource)(GLuint, GLsizei, const GLchar* const*, const GLint*) = nullptr;
static void (*real_glCompileShader)(GLuint) = nullptr;
static void (*real_glGetShaderiv)(GLuint, GLenum, GLint*) = nullptr;
static void (*real_glGetShaderInfoLog)(GLuint, GLsizei, GLsizei*, GLchar*) = nullptr;
static GLuint (*real_glCreateProgram)(void) = nullptr;
static void (*real_glAttachShader)(GLuint, GLuint) = nullptr;
static void (*real_glLinkProgram)(GLuint) = nullptr;
static void (*real_glGetProgramiv)(GLuint, GLenum, GLint*) = nullptr;
static void (*real_glGetProgramInfoLog)(GLuint, GLsizei, GLsizei*, GLchar*) = nullptr;
static void (*real_glDeleteProgram)(GLuint) = nullptr;
static void (*real_glDeleteShader)(GLuint) = nullptr;
static void (*real_glBindAttribLocation)(GLuint, GLuint, const GLchar*) = nullptr;
static GLint (*real_glGetUniformLocation)(GLuint, const GLchar*) = nullptr;
static GLint (*real_glGetAttribLocation)(GLuint, const GLchar*) = nullptr;
static void (*real_glUniform1i)(GLint, GLint) = nullptr;
static void (*real_glUniform1iv)(GLint, GLsizei, const GLint*) = nullptr;
static void (*real_glUniform1f)(GLint, GLfloat) = nullptr;
static void (*real_glUniform1fv)(GLint, GLsizei, const GLfloat*) = nullptr;
static void (*real_glUniform2fv)(GLint, GLsizei, const GLfloat*) = nullptr;
static void (*real_glUniform3f)(GLint, GLfloat, GLfloat, GLfloat) = nullptr;
static void (*real_glUniform3fv)(GLint, GLsizei, const GLfloat*) = nullptr;
static void (*real_glUniform4f)(GLint, GLfloat, GLfloat, GLfloat, GLfloat) = nullptr;
static void (*real_glUniform4fv)(GLint, GLsizei, const GLfloat*) = nullptr;
static void (*real_glUniformMatrix4fv)(GLint, GLsizei, GLboolean, const GLfloat*) = nullptr;
static void (*real_glActiveTexture)(GLenum) = nullptr;
static void (*real_glCompressedTexImage2D)(GLenum, GLint, GLenum, GLsizei, GLsizei, GLint, GLsizei, const GLvoid*) = nullptr;
static void (*real_glCompressedTexSubImage2D)(GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLsizei, const GLvoid*) = nullptr;
static void (*real_glTexSubImage2D)(GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const GLvoid*) = nullptr;
static void (*real_glBindFramebuffer)(GLenum, GLuint) = nullptr;
static void (*real_glGenFramebuffers)(GLsizei, GLuint*) = nullptr;
static void (*real_glDeleteFramebuffers)(GLsizei, const GLuint*) = nullptr;
static void (*real_glFramebufferTexture2D)(GLenum, GLenum, GLenum, GLuint, GLint) = nullptr;
static GLenum (*real_glCheckFramebufferStatus)(GLenum) = nullptr;
static void (*real_glBlendFuncSeparate)(GLenum, GLenum, GLenum, GLenum) = nullptr;

static void InstallFlushBufferHook();

template <typename Fn>
static void ResolveGLSym(Fn& out, const char* name, const char* fallback = nullptr) {
    if (out) return;
    void* p = real_dlsym(g_gl_lib, name);
    if (!p && fallback) p = real_dlsym(g_gl_lib, fallback);
    if (!p) p = real_dlsym(RTLD_NEXT, name);
    if (!p && fallback) p = real_dlsym(RTLD_NEXT, fallback);
    out = reinterpret_cast<Fn>(p);
}

static void EnsureInit() {
    std::call_once(g_init_once, []() {
        real_dlsym = dlsym;
        g_gl_lib = dlopen("/System/Library/Frameworks/OpenGL.framework/Versions/Current/OpenGL", RTLD_LAZY | RTLD_LOCAL);
        if (!g_gl_lib) {
            g_gl_lib = dlopen("/System/Library/Frameworks/OpenGL.framework/Libraries/libGL.dylib", RTLD_LAZY | RTLD_LOCAL);
        }

        ResolveGLSym(real_glMapBuffer, "glMapBuffer", "glMapBufferARB");
        ResolveGLSym(real_glUnmapBuffer, "glUnmapBuffer", "glUnmapBufferARB");
        ResolveGLSym(real_glBindBuffer, "glBindBuffer", "glBindBufferARB");
        ResolveGLSym(real_glBufferData, "glBufferData", "glBufferDataARB");
        ResolveGLSym(real_glBufferSubData, "glBufferSubData", "glBufferSubDataARB");
        ResolveGLSym(real_glGenBuffers, "glGenBuffers", "glGenBuffersARB");
        ResolveGLSym(real_glDeleteBuffers, "glDeleteBuffers", "glDeleteBuffersARB");
        ResolveGLSym(real_glVertexAttribPointer, "glVertexAttribPointer", "glVertexAttribPointerARB");
        ResolveGLSym(real_glEnableVertexAttribArray, "glEnableVertexAttribArray", "glEnableVertexAttribArrayARB");
        ResolveGLSym(real_glDisableVertexAttribArray, "glDisableVertexAttribArray", "glDisableVertexAttribArrayARB");
        ResolveGLSym(real_glBindVertexArray, "glBindVertexArray", "glBindVertexArrayAPPLE");
        ResolveGLSym(real_glUseProgram, "glUseProgram", "glUseProgramObjectARB");
        ResolveGLSym(real_glCreateShader, "glCreateShader", "glCreateShaderObjectARB");
        ResolveGLSym(real_glShaderSource, "glShaderSource", "glShaderSourceARB");
        ResolveGLSym(real_glCompileShader, "glCompileShader", "glCompileShaderARB");
        ResolveGLSym(real_glGetShaderiv, "glGetShaderiv", "glGetObjectParameterivARB");
        ResolveGLSym(real_glGetShaderInfoLog, "glGetShaderInfoLog", "glGetInfoLogARB");
        ResolveGLSym(real_glCreateProgram, "glCreateProgram", "glCreateProgramObjectARB");
        ResolveGLSym(real_glAttachShader, "glAttachShader", "glAttachObjectARB");
        ResolveGLSym(real_glLinkProgram, "glLinkProgram", "glLinkProgramARB");
        ResolveGLSym(real_glGetProgramiv, "glGetProgramiv", "glGetObjectParameterivARB");
        ResolveGLSym(real_glGetProgramInfoLog, "glGetProgramInfoLog", "glGetInfoLogARB");
        ResolveGLSym(real_glDeleteProgram, "glDeleteProgram", "glDeleteObjectARB");
        ResolveGLSym(real_glDeleteShader, "glDeleteShader", "glDeleteObjectARB");
        ResolveGLSym(real_glBindAttribLocation, "glBindAttribLocation", "glBindAttribLocationARB");
        ResolveGLSym(real_glGetUniformLocation, "glGetUniformLocation", "glGetUniformLocationARB");
        ResolveGLSym(real_glGetAttribLocation, "glGetAttribLocation", "glGetAttribLocationARB");
        ResolveGLSym(real_glUniform1i, "glUniform1i", "glUniform1iARB");
        ResolveGLSym(real_glUniform1iv, "glUniform1iv", "glUniform1ivARB");
        ResolveGLSym(real_glUniform1f, "glUniform1f", "glUniform1fARB");
        ResolveGLSym(real_glUniform1fv, "glUniform1fv", "glUniform1fvARB");
        ResolveGLSym(real_glUniform2fv, "glUniform2fv", "glUniform2fvARB");
        ResolveGLSym(real_glUniform3f, "glUniform3f", "glUniform3fARB");
        ResolveGLSym(real_glUniform3fv, "glUniform3fv", "glUniform3fvARB");
        ResolveGLSym(real_glUniform4f, "glUniform4f", "glUniform4fARB");
        ResolveGLSym(real_glUniform4fv, "glUniform4fv", "glUniform4fvARB");
        ResolveGLSym(real_glUniformMatrix4fv, "glUniformMatrix4fv", "glUniformMatrix4fvARB");
        ResolveGLSym(real_glActiveTexture, "glActiveTexture", "glActiveTextureARB");
        ResolveGLSym(real_glCompressedTexImage2D, "glCompressedTexImage2D", "glCompressedTexImage2DARB");
        ResolveGLSym(real_glCompressedTexSubImage2D, "glCompressedTexSubImage2D", "glCompressedTexSubImage2DARB");
        ResolveGLSym(real_glTexSubImage2D, "glTexSubImage2D");
        ResolveGLSym(real_glBindFramebuffer, "glBindFramebuffer", "glBindFramebufferEXT");
        ResolveGLSym(real_glGenFramebuffers, "glGenFramebuffers", "glGenFramebuffersEXT");
        ResolveGLSym(real_glDeleteFramebuffers, "glDeleteFramebuffers", "glDeleteFramebuffersEXT");
        ResolveGLSym(real_glFramebufferTexture2D, "glFramebufferTexture2D", "glFramebufferTexture2DEXT");
        ResolveGLSym(real_glCheckFramebufferStatus, "glCheckFramebufferStatus", "glCheckFramebufferStatusEXT");
        ResolveGLSym(real_glBlendFuncSeparate, "glBlendFuncSeparate", "glBlendFuncSeparateEXT");

        RefreshModeFromEnvOrFile();
        InstallFlushBufferHook();
        LogMsg("[DSTBatch] V4 Initialized (mode=%s, GPU RT dynamic atlas + %d-slot hybrid batcher)",
               ModeName(static_cast<BatchMode>(g_batch_mode.load())), kMaxBatchTexSlots);
    });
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

static bool RewriteFragmentShaderForMultiTex(const std::string& orig_fs, int num_slots, std::string& out_fs) {
    if (num_slots != 10 && num_slots != 8) return false;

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

    std::string decls;
    decls.reserve(1024);
    for (int i = 0; i < num_slots; ++i) {
        char buf[48];
        snprintf(buf, sizeof(buf), "uniform sampler2D BATCH_TEX%d;\n", i);
        decls += buf;
    }
    if (num_slots == 10) {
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

    out_fs.clear();
    out_fs.reserve(orig_fs.size() + decls.size());
    out_fs.append(orig_fs, 0, main_pos);
    out_fs.append(decls);
    out_fs.append(orig_fs, main_pos, if_pos - main_pos);
    out_fs.append("    colour.rgba = DstBatchSampleTex( PS_TEXCOORD.xy, PS_TEXCOORD.z );\n");
    out_fs.append(orig_fs, endif_pos, orig_fs.size() - endif_pos);
    return true;
}

static GLuint CompileBatchProgram(ShaderKind kind, const std::string& orig_vs, const std::string& orig_fs, int* out_multi_tex_slots) {
    bool needs_ps_pos = (kind == ShaderKind::Anim || kind == ShaderKind::AnimSkinned);
    std::string vs_src = ExtractVersionHeader(orig_vs);
    vs_src +=
        "uniform mat4 BatchPV;\n"
        "attribute vec3 BATCH_POS;\n"
        "attribute vec3 BATCH_UV_S;\n"
        "varying vec3 PS_TEXCOORD;\n";
    if (needs_ps_pos) {
        vs_src += "varying vec3 PS_POS;\n";
    }
    vs_src +=
        "void main()\n"
        "{\n"
        "    gl_Position = BatchPV * vec4(BATCH_POS, 1.0);\n"
        "    PS_TEXCOORD = BATCH_UV_S;\n";
    if (needs_ps_pos) {
        vs_src += "    PS_POS = BATCH_POS;\n";
    }
    vs_src += "}\n";

    auto try_compile_fs = [&](const std::string& fs_src) -> GLuint {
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
        real_glBindAttribLocation(prog, 1, "BATCH_UV_S");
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

    const int slot_candidates[] = {10, 8};
    for (int slots : slot_candidates) {
        std::string mt_fs;
        if (RewriteFragmentShaderForMultiTex(orig_fs, slots, mt_fs)) {
            GLuint prog = try_compile_fs(mt_fs);
            if (prog != 0) {
                if (out_multi_tex_slots) *out_multi_tex_slots = slots;
                return prog;
            }
        }
    }

    if (out_multi_tex_slots) *out_multi_tex_slots = 0;
    return try_compile_fs(orig_fs);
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
        for (int i = 0; i < kMaxBatchTexSlots; ++i) {
            if (i < ps->multi_tex_slots) {
                char buf[32];
                snprintf(buf, sizeof(buf), "BATCH_TEX%d", i);
                ps->b_batch_tex[i] = real_glGetUniformLocation(bp, buf);
            } else {
                ps->b_batch_tex[i] = -1;
            }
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
    float u, v, s;
};
static_assert(sizeof(BatchVertex) == 24, "BatchVertex must be tightly packed");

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
    uint64_t total_gl_draws = 0;
    uint64_t anim_draws_in = 0;
    uint64_t pig_draws_in = 0;
    uint64_t batched_draws_in = 0;
    uint64_t pig_batches_out = 0;
    uint64_t pig_verts_out = 0;
    uint64_t total_batch_tex_slots = 0;
    uint64_t rt_hits = 0;
    uint64_t rt_misses = 0;
    uint64_t suppressed_gl_calls = 0;
    uint64_t batch_cpu_us = 0;
    uint64_t kind_in[5] = {0};
    uint64_t flush_reasons[static_cast<int>(FlushReason::Count)] = {0};
    std::chrono::steady_clock::time_point window_start = std::chrono::steady_clock::now();
};

// -----------------------------------------------------------------------------
// Texture Metadata & V4 Route B GPU FBO RT Dynamic Atlas
// -----------------------------------------------------------------------------

struct TextureMeta {
    int width = 0;
    int height = 0;
    int max_mip_seen = 0;
    uint32_t generation = 0;
    bool level0_seen = false;
    bool is_fbo_target = false;
};

static std::mutex g_tex_meta_mutex;
static std::array<TextureMeta, kFastTexSlots> g_tex_meta_fast{};
static std::unordered_map<GLuint, TextureMeta> g_tex_meta_overflow;

static inline TextureMeta LookupTexMeta(GLuint tex) {
    if (tex == 0) return TextureMeta{};
    std::lock_guard<std::mutex> lk(g_tex_meta_mutex);
    if (tex < kFastTexSlots) return g_tex_meta_fast[tex];
    auto it = g_tex_meta_overflow.find(tex);
    return (it != g_tex_meta_overflow.end()) ? it->second : TextureMeta{};
}

static inline TextureMeta* GetTexMetaMutableLocked(GLuint tex) {
    if (tex < kFastTexSlots) return &g_tex_meta_fast[tex];
    return &g_tex_meta_overflow[tex];
}

static void RecordTexUploadMeta(GLuint tex, GLint level, GLsizei w, GLsizei h, bool has_data) {
    if (tex == 0) return;
    std::lock_guard<std::mutex> lk(g_tex_meta_mutex);
    TextureMeta* m = GetTexMetaMutableLocked(tex);
    if (level == 0) {
        m->width = static_cast<int>(w);
        m->height = static_cast<int>(h);
        m->max_mip_seen = 0;
        m->level0_seen = (has_data && w > 0 && h > 0);
    } else if (level > m->max_mip_seen) {
        m->max_mip_seen = static_cast<int>(level);
    }
    m->generation++;
}

static void RecordTexSubUploadMeta(GLuint tex, GLint level, GLsizei w, GLsizei h) {
    if (tex == 0) return;
    std::lock_guard<std::mutex> lk(g_tex_meta_mutex);
    TextureMeta* m = GetTexMetaMutableLocked(tex);
    if (level == 0 && w > 0 && h > 0) {
        m->level0_seen = true;
    }
    m->generation++;
}

static void RecordTexFboTarget(GLuint tex) {
    if (tex == 0) return;
    std::lock_guard<std::mutex> lk(g_tex_meta_mutex);
    TextureMeta* m = GetTexMetaMutableLocked(tex);
    m->is_fbo_target = true;
    m->generation++;
}

static void ClearTexMeta(GLuint tex) {
    if (tex == 0) return;
    std::lock_guard<std::mutex> lk(g_tex_meta_mutex);
    if (tex < kFastTexSlots) {
        g_tex_meta_fast[tex] = TextureMeta{};
    } else {
        g_tex_meta_overflow.erase(tex);
    }
}

static constexpr int kAtlasTileSize = 256;
static constexpr int kAtlasMipLevels = 5; // Levels 0..4 => 1 tile (256px) -> 16px at mip 4
static constexpr int kMaxAtlasTilesPerSide = 64; // 16384 / 256 = 64
static constexpr int kMaxBlitsPerFrame = 12;

struct AtlasEntry {
    GLuint src_tex = 0;
    int tx = 0, ty = 0, tw = 0, th = 0;
    int pw = 0, ph = 0;
    float u0 = 0.0f, v0 = 0.0f, du = 0.0f, dv = 0.0f;
    uint32_t generation = 0;
    uint64_t last_used_frame = 0;
    bool active = false;
};

struct HotCandidate {
    uint64_t last_frame = 0;
    uint32_t seen_frames = 0;
    uint32_t draws_in_frame = 0;
};

struct DynamicRTAtlas {
    bool init_attempted = false;
    bool ready = false;
    bool disabled = false;

    int atlas_size = 16384;
    int grid_dim = 64;
    uint64_t tile_rows[kMaxAtlasTilesPerSide] = {0};
    int tiles_used = 0;

    GLuint rt_tex = 0;
    GLuint atlas_fbo = 0;
    GLuint blit_prog = 0;
    GLuint blit_vbo = 0;
    GLint u_blit_src = -1;

    std::unordered_map<GLuint, AtlasEntry> residents;
    std::array<AtlasEntry*, kFastTexSlots> resident_fast{};
    std::unordered_map<GLuint, HotCandidate> hot_map;
    std::vector<GLuint> frame_candidates;

    uint64_t total_blits = 0;
    uint64_t total_evicts = 0;

    DynamicRTAtlas() {
        resident_fast.fill(nullptr);
    }

    inline AtlasEntry* FindResident(GLuint tex) {
        if (tex == 0 || !ready) return nullptr;
        if (tex < kFastTexSlots) return resident_fast[tex];
        auto it = residents.find(tex);
        return (it != residents.end()) ? &it->second : nullptr;
    }

    inline void NoteCandidate(GLuint tex, uint64_t cur_frame) {
        if (tex == 0 || disabled) return;
        HotCandidate& hc = hot_map[tex];
        if (hc.last_frame != cur_frame) {
            hc.last_frame = cur_frame;
            hc.seen_frames++;
            hc.draws_in_frame = 1;
            frame_candidates.push_back(tex);
        } else {
            hc.draws_in_frame++;
        }
    }

    bool AllocateRect(int tw, int th, int& out_tx, int& out_ty) {
        if (tw <= 0 || th <= 0 || tw > grid_dim || th > grid_dim) return false;
        const uint64_t mask = (tw >= 64) ? ~0ULL : ((1ULL << tw) - 1ULL);
        for (int y = 0; y <= grid_dim - th; ++y) {
            uint64_t row_union = 0;
            for (int dy = 0; dy < th; ++dy) {
                row_union |= tile_rows[y + dy];
            }
            for (int x = 0; x <= grid_dim - tw; ++x) {
                if (((row_union >> x) & mask) == 0) {
                    const uint64_t placed = mask << x;
                    for (int dy = 0; dy < th; ++dy) {
                        tile_rows[y + dy] |= placed;
                    }
                    tiles_used += tw * th;
                    out_tx = x;
                    out_ty = y;
                    return true;
                }
            }
        }
        return false;
    }

    void FreeRect(int tx, int ty, int tw, int th) {
        if (tx < 0 || ty < 0 || tw <= 0 || th <= 0 || tx + tw > grid_dim || ty + th > grid_dim) return;
        const uint64_t mask = (tw >= 64) ? ~0ULL : ((1ULL << tw) - 1ULL);
        const uint64_t placed = mask << tx;
        for (int dy = 0; dy < th; ++dy) {
            tile_rows[ty + dy] &= ~placed;
        }
        tiles_used -= tw * th;
        if (tiles_used < 0) tiles_used = 0;
    }

    void InvalidateTexture(GLuint tex) {
        if (tex == 0 || tex == rt_tex) return;
        auto it = residents.find(tex);
        if (it == residents.end()) return;
        if (it->second.active) {
            FreeRect(it->second.tx, it->second.ty, it->second.tw, it->second.th);
        }
        if (tex < kFastTexSlots) {
            resident_fast[tex] = nullptr;
        }
        residents.erase(it);
    }

    bool EvictOldest(uint64_t cur_frame) {
        GLuint victim = 0;
        uint64_t oldest_frame = cur_frame;
        for (const auto& kv : residents) {
            if (!kv.second.active) continue;
            if (kv.second.last_used_frame < oldest_frame) {
                oldest_frame = kv.second.last_used_frame;
                victim = kv.first;
            }
        }
        if (victim == 0) return false;
        InvalidateTexture(victim);
        total_evicts++;
        return true;
    }

    bool EnsureInitGL(int active_tex_unit, const GLuint* bound_tex_2d) {
        if (ready) return true;
        if (init_attempted || disabled) return false;
        init_attempted = true;

        int requested_size = 16384;
        if (const char* env = getenv("DST_RT_ATLAS_SIZE")) {
            int val = atoi(env);
            if (val == 0) {
                disabled = true;
                LogMsg("[DSTBatch] V4 RT Dynamic Atlas disabled via DST_RT_ATLAS_SIZE=0");
                return false;
            }
            if (val == 8192 || val == 16384) {
                requested_size = val;
            }
        }

        if (!real_glGenFramebuffers || !real_glDeleteFramebuffers ||
            !real_glFramebufferTexture2D || !real_glCheckFramebufferStatus ||
            !real_glBindFramebuffer) {
            disabled = true;
            LogMsg("[DSTBatch] V4 RT Dynamic Atlas unavailable: missing FBO entry points");
            return false;
        }

        static const char* kBlitVS =
            "attribute vec2 a_pos;\n"
            "attribute vec2 a_uv;\n"
            "varying vec2 v_uv;\n"
            "void main() {\n"
            "    gl_Position = vec4(a_pos, 0.0, 1.0);\n"
            "    v_uv = a_uv;\n"
            "}\n";
        static const char* kBlitFS =
            "uniform sampler2D u_src;\n"
            "varying vec2 v_uv;\n"
            "void main() {\n"
            "    gl_FragColor = texture2D(u_src, v_uv);\n"
            "}\n";

        GLuint vs = real_glCreateShader(GL_VERTEX_SHADER);
        GLuint fs = real_glCreateShader(GL_FRAGMENT_SHADER);
        real_glShaderSource(vs, 1, &kBlitVS, nullptr);
        real_glShaderSource(fs, 1, &kBlitFS, nullptr);
        real_glCompileShader(vs);
        real_glCompileShader(fs);
        GLint ok_vs = 0, ok_fs = 0;
        real_glGetShaderiv(vs, GL_COMPILE_STATUS, &ok_vs);
        real_glGetShaderiv(fs, GL_COMPILE_STATUS, &ok_fs);
        if (!ok_vs || !ok_fs) {
            real_glDeleteShader(vs);
            real_glDeleteShader(fs);
            disabled = true;
            LogMsg("[DSTBatch] V4 RT Dynamic Atlas blit shader compile failed");
            return false;
        }
        blit_prog = real_glCreateProgram();
        real_glAttachShader(blit_prog, vs);
        real_glAttachShader(blit_prog, fs);
        real_glBindAttribLocation(blit_prog, 0, "a_pos");
        real_glBindAttribLocation(blit_prog, 1, "a_uv");
        real_glLinkProgram(blit_prog);
        real_glDeleteShader(vs);
        real_glDeleteShader(fs);

        GLint ok_link = 0;
        real_glGetProgramiv(blit_prog, GL_LINK_STATUS, &ok_link);
        if (!ok_link) {
            real_glDeleteProgram(blit_prog);
            blit_prog = 0;
            disabled = true;
            LogMsg("[DSTBatch] V4 RT Dynamic Atlas blit shader link failed");
            return false;
        }
        u_blit_src = real_glGetUniformLocation(blit_prog, "u_src");

        static const float kQuad[16] = {
            -1.0f, -1.0f, 0.0f, 0.0f,
             1.0f, -1.0f, 1.0f, 0.0f,
            -1.0f,  1.0f, 0.0f, 1.0f,
             1.0f,  1.0f, 1.0f, 1.0f,
        };
        GLint prev_fbo = 0;
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prev_fbo);
        GLint prev_ab = 0;
        glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &prev_ab);
        real_glGenBuffers(1, &blit_vbo);
        real_glBindBuffer(GL_ARRAY_BUFFER, blit_vbo);
        real_glBufferData(GL_ARRAY_BUFFER, sizeof(kQuad), kQuad, GL_STATIC_DRAW);
        real_glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(prev_ab));

        real_glGenFramebuffers(1, &atlas_fbo);

        const int candidates[2] = { requested_size, (requested_size == 16384) ? 8192 : 0 };
        const GLuint prev_tex = (active_tex_unit >= 0 && active_tex_unit < 16) ? bound_tex_2d[active_tex_unit] : 0;

        for (int cand : candidates) {
            if (cand <= 0) continue;
            while (glGetError() != GL_NO_ERROR) {}

            GLuint tex = 0;
            glGenTextures(1, &tex);
            glBindTexture(GL_TEXTURE_2D, tex);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, kAtlasMipLevels - 1);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

            bool alloc_ok = (glGetError() == GL_NO_ERROR);
            for (int L = 0; L < kAtlasMipLevels && alloc_ok; ++L) {
                int msz = cand >> L;
                glTexImage2D(GL_TEXTURE_2D, L, GL_RGBA8, msz, msz, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
                if (glGetError() != GL_NO_ERROR) {
                    alloc_ok = false;
                }
            }

            if (alloc_ok) {
                real_glBindFramebuffer(GL_FRAMEBUFFER, atlas_fbo);
                real_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
                GLenum status = real_glCheckFramebufferStatus(GL_FRAMEBUFFER);
                real_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
                real_glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(prev_fbo));
                if (status == GL_FRAMEBUFFER_COMPLETE && glGetError() == GL_NO_ERROR) {
                    rt_tex = tex;
                    atlas_size = cand;
                    grid_dim = cand / kAtlasTileSize;
                    ready = true;
                    break;
                }
                LogMsg("[DSTBatch] V4 RT candidate %dx%d FBO incomplete (status=0x%x)", cand, cand, status);
            } else {
                LogMsg("[DSTBatch] V4 RT candidate %dx%d allocation failed", cand, cand);
            }
            glBindTexture(GL_TEXTURE_2D, prev_tex);
            glDeleteTextures(1, &tex);
        }

        glBindTexture(GL_TEXTURE_2D, prev_tex);
        real_glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(prev_fbo));

        if (!ready) {
            if (atlas_fbo) { real_glDeleteFramebuffers(1, &atlas_fbo); atlas_fbo = 0; }
            if (blit_vbo) { real_glDeleteBuffers(1, &blit_vbo); blit_vbo = 0; }
            if (blit_prog) { real_glDeleteProgram(blit_prog); blit_prog = 0; }
            disabled = true;
            LogMsg("[DSTBatch] V4 RT Dynamic Atlas init failed; staying on V3 multi-texture");
            return false;
        }

        LogMsg("[DSTBatch] V4 RT Dynamic Atlas ready: %dx%d (%d mips, %dx%d tiles, rt_tex=%u)",
               atlas_size, atlas_size, kAtlasMipLevels, grid_dim, grid_dim, rt_tex);
        return true;
    }

    void BlitTextureToAtlas(GLuint src_tex, const AtlasEntry& e, int src_max_mip,
                            GLuint* batch_unit_tex, int active_tex_unit,
                            GLuint orig_vao, GLuint orig_vbo, GLuint orig_ibo, GLuint orig_prog,
                            const VAOState& vao0) {
        if (!ready || rt_tex == 0 || src_tex == 0) return;

        // Avoid FBO read/write feedback loop if rt_tex is bound on any batch texture unit
        for (int i = 0; i < kMaxBatchTexSlots; ++i) {
            if (batch_unit_tex[i] == rt_tex) {
                real_glActiveTexture(GL_TEXTURE0 + kBatchTexUnitBase + i);
                glBindTexture(GL_TEXTURE_2D, 0);
                batch_unit_tex[i] = 0;
            }
        }

        GLint prev_fbo = 0;
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prev_fbo);
        GLint prev_vp[4] = {0, 0, 0, 0};
        glGetIntegerv(GL_VIEWPORT, prev_vp);
        GLint prev_sc[4] = {0, 0, 0, 0};
        glGetIntegerv(GL_SCISSOR_BOX, prev_sc);
        GLfloat prev_cc[4] = {0, 0, 0, 0};
        glGetFloatv(GL_COLOR_CLEAR_VALUE, prev_cc);
        GLboolean prev_cm[4] = {1, 1, 1, 1};
        glGetBooleanv(GL_COLOR_WRITEMASK, prev_cm);
        GLboolean prev_dm = 1;
        glGetBooleanv(GL_DEPTH_WRITEMASK, &prev_dm);

        const GLboolean prev_blend = glIsEnabled(GL_BLEND);
        const GLboolean prev_depth = glIsEnabled(GL_DEPTH_TEST);
        const GLboolean prev_cull = glIsEnabled(GL_CULL_FACE);
        const GLboolean prev_scissor = glIsEnabled(GL_SCISSOR_TEST);
        const GLboolean prev_stencil = glIsEnabled(GL_STENCIL_TEST);

        glDisable(GL_BLEND);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_CULL_FACE);
        glDisable(GL_STENCIL_TEST);
        glEnable(GL_SCISSOR_TEST);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glDepthMask(GL_FALSE);
        glClearColor(0.0f, 0.0f, 0.0f, 0.0f);

        if (orig_vao != 0 && real_glBindVertexArray) {
            real_glBindVertexArray(0);
        }

        const int temp_slot = kMaxBatchTexSlots - 1;
        real_glActiveTexture(GL_TEXTURE0 + kBatchTexUnitBase + temp_slot);
        glBindTexture(GL_TEXTURE_2D, src_tex);
        batch_unit_tex[temp_slot] = src_tex;

        GLint src_base = 0, src_max = 1000, src_minf = GL_LINEAR, src_magf = GL_LINEAR;
        GLint src_wraps = GL_CLAMP_TO_EDGE, src_wrapt = GL_CLAMP_TO_EDGE;
        glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, &src_base);
        glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, &src_max);
        glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, &src_minf);
        glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, &src_magf);
        glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, &src_wraps);
        glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, &src_wrapt);

        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

        real_glBindFramebuffer(GL_FRAMEBUFFER, atlas_fbo);
        real_glUseProgram(blit_prog);
        if (u_blit_src >= 0) {
            real_glUniform1i(u_blit_src, kBatchTexUnitBase + temp_slot);
        }

        real_glBindBuffer(GL_ARRAY_BUFFER, blit_vbo);
        real_glEnableVertexAttribArray(0);
        real_glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 16, reinterpret_cast<const void*>(0));
        real_glEnableVertexAttribArray(1);
        real_glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 16, reinterpret_cast<const void*>(8));

        const int px = e.tx * kAtlasTileSize;
        const int py = e.ty * kAtlasTileSize;
        const int tile_px_w = e.tw * kAtlasTileSize;
        const int tile_px_h = e.th * kAtlasTileSize;

        for (int L = 0; L < kAtlasMipLevels; ++L) {
            const int mx = px >> L;
            const int my = py >> L;
            const int mw = std::max(1, e.pw >> L);
            const int mh = std::max(1, e.ph >> L);
            const int clear_w = std::max(1, tile_px_w >> L);
            const int clear_h = std::max(1, tile_px_h >> L);

            real_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, rt_tex, L);
            if (mw < clear_w || mh < clear_h) {
                glScissor(mx, my, clear_w, clear_h);
                glClear(GL_COLOR_BUFFER_BIT);
            }
            glScissor(mx, my, mw, mh);
            glViewport(mx, my, mw, mh);

            const int src_L = std::min(L, src_max_mip);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, src_L);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, src_L);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        }

        // Restore src_tex parameters
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, src_base);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, src_max);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, src_minf);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, src_magf);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, src_wraps);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, src_wrapt);

        real_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
        real_glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(prev_fbo));

        // Restore VAO 0 attribs 0 & 1 and element buffer
        for (GLuint idx = 0; idx < 2; ++idx) {
            const AttribDesc& a = vao0.attribs[idx];
            if (a.enabled) {
                real_glEnableVertexAttribArray(idx);
                real_glBindBuffer(GL_ARRAY_BUFFER, a.vbo);
                real_glVertexAttribPointer(idx, a.size, a.type, a.normalized, a.stride, a.ptr);
            } else {
                real_glDisableVertexAttribArray(idx);
            }
        }
        real_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, vao0.elem_buffer);

        real_glUseProgram(orig_prog);
        if (orig_vao != 0 && real_glBindVertexArray) {
            real_glBindVertexArray(orig_vao);
        }
        real_glBindBuffer(GL_ARRAY_BUFFER, orig_vbo);
        if (orig_vao == 0) {
            real_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, orig_ibo);
        }

        glClearColor(prev_cc[0], prev_cc[1], prev_cc[2], prev_cc[3]);
        glColorMask(prev_cm[0], prev_cm[1], prev_cm[2], prev_cm[3]);
        glDepthMask(prev_dm);
        glViewport(prev_vp[0], prev_vp[1], prev_vp[2], prev_vp[3]);
        glScissor(prev_sc[0], prev_sc[1], prev_sc[2], prev_sc[3]);
        if (prev_blend) glEnable(GL_BLEND); else glDisable(GL_BLEND);
        if (prev_depth) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
        if (prev_cull) glEnable(GL_CULL_FACE); else glDisable(GL_CULL_FACE);
        if (prev_scissor) glEnable(GL_SCISSOR_TEST); else glDisable(GL_SCISSOR_TEST);
        if (prev_stencil) glEnable(GL_STENCIL_TEST); else glDisable(GL_STENCIL_TEST);

        real_glActiveTexture(GL_TEXTURE0 + active_tex_unit);
    }

    void TickEndOfFrame(uint64_t cur_frame, BatchMode mode,
                        GLuint* batch_unit_tex, int active_tex_unit, const GLuint* bound_tex_2d,
                        GLuint orig_vao, GLuint orig_vbo, GLuint orig_ibo, GLuint orig_prog,
                        const VAOState& vao0) {
        const bool active_mode = (mode == BatchMode::All || mode == BatchMode::Pigman);
        if (active_mode && !frame_candidates.empty() && EnsureInitGL(active_tex_unit, bound_tex_2d)) {
            int blits_this_frame = 0;
            for (GLuint tex : frame_candidates) {
                auto it_hc = hot_map.find(tex);
                if (it_hc == hot_map.end()) continue;
                const bool is_hot = (it_hc->second.seen_frames >= 2 || it_hc->second.draws_in_frame >= 4);
                it_hc->second.draws_in_frame = 0;
                if (!is_hot) continue;
                if (blits_this_frame >= kMaxBlitsPerFrame) continue;

                const TextureMeta meta = LookupTexMeta(tex);
                if (!meta.level0_seen || meta.is_fbo_target ||
                    meta.width < 32 || meta.height < 32 ||
                    meta.width > 2048 || meta.height > 2048) {
                    continue;
                }

                AtlasEntry* cur = FindResident(tex);
                if (cur != nullptr && cur->generation == meta.generation) {
                    continue;
                }
                if (cur != nullptr) {
                    InvalidateTexture(tex);
                }

                const int tw = std::max(1, (meta.width + kAtlasTileSize - 1) / kAtlasTileSize);
                const int th = std::max(1, (meta.height + kAtlasTileSize - 1) / kAtlasTileSize);
                int tx = 0, ty = 0;
                bool placed = false;
                while (!(placed = AllocateRect(tw, th, tx, ty))) {
                    if (!EvictOldest(cur_frame)) break;
                }
                if (!placed) continue;

                AtlasEntry e;
                e.src_tex = tex;
                e.tx = tx;
                e.ty = ty;
                e.tw = tw;
                e.th = th;
                e.pw = meta.width;
                e.ph = meta.height;
                e.u0 = static_cast<float>(tx * kAtlasTileSize) / static_cast<float>(atlas_size);
                e.v0 = static_cast<float>(ty * kAtlasTileSize) / static_cast<float>(atlas_size);
                e.du = static_cast<float>(meta.width) / static_cast<float>(atlas_size);
                e.dv = static_cast<float>(meta.height) / static_cast<float>(atlas_size);
                e.generation = meta.generation;
                e.last_used_frame = cur_frame;
                e.active = true;

                BlitTextureToAtlas(tex, e, meta.max_mip_seen, batch_unit_tex,
                                   active_tex_unit, orig_vao, orig_vbo, orig_ibo, orig_prog, vao0);

                AtlasEntry& stored = residents[tex];
                stored = e;
                if (tex < kFastTexSlots) {
                    resident_fast[tex] = &stored;
                }
                total_blits++;
                blits_this_frame++;
            }
        }
        frame_candidates.clear();

        if (cur_frame % 60 == 0 && !hot_map.empty()) {
            for (auto it = hot_map.begin(); it != hot_map.end();) {
                if (cur_frame > it->second.last_frame && (cur_frame - it->second.last_frame) > 300) {
                    it = hot_map.erase(it);
                } else {
                    ++it;
                }
            }
        }
    }
};

struct RemapSlot {
    uint32_t gen = 0;
    uint16_t dst = 0;
};

static constexpr size_t MAX_BATCH_VERTS = 65000;
static constexpr size_t MAX_BATCH_INDICES = 195000;

struct ThreadGLState {
    bool active_tex_synced = false;
    int active_tex_unit = 0;

    bool tex_synced[16] = {false};
    GLuint bound_tex_2d[16] = {0};

    bool prog_synced = false;
    GLuint bound_program = 0;

    bool vbo_synced = false;
    GLuint bound_vbo = 0;

    bool ibo_synced = false;
    GLuint bound_ibo = 0;

    bool vao_synced = false;
    GLuint bound_vao = 0;

    VAOState vao0;
    std::unordered_map<GLuint, VAOState> vaos;

    // Inline tracked render state
    bool has_blend_state = false;
    GLenum blend_srgb = GL_ONE, blend_drgb = GL_ZERO, blend_sa = GL_ONE, blend_da = GL_ZERO;
    bool has_depth_mask = false;
    GLboolean depth_mask = GL_TRUE;
    bool has_depth_func = false;
    GLenum depth_func = GL_LESS;
    bool has_color_mask = false;
    GLboolean cm_r = GL_TRUE, cm_g = GL_TRUE, cm_b = GL_TRUE, cm_a = GL_TRUE;

    int8_t cap_blend = -1;
    int8_t cap_depth_test = -1;
    int8_t cap_cull_face = -1;
    int8_t cap_scissor_test = -1;
    int8_t cap_stencil_test = -1;
    int8_t cap_alpha_test = -1;
    int8_t cap_texture_2d = -1;
    std::unordered_map<GLenum, bool> extra_caps;

    // Batch accumulation
    bool batch_active = false;
    ProgramState* batch_ps = nullptr;
    BatchKey batch_key;
    GLuint batch_tex_slots[kMaxBatchTexSlots] = {0};
    int batch_tex_count = 0;
    GLuint batch_unit_tex[kMaxBatchTexSlots] = {0};
    std::vector<BatchVertex> verts;
    std::vector<uint16_t> indices;
    std::vector<RemapSlot> remap;
    uint32_t remap_gen = 0;

    GLuint batch_vbo = 0;
    GLuint batch_ibo = 0;

    DynamicRTAtlas rt_atlas;
    FrameStats stats;

    ThreadGLState() {
        verts.reserve(MAX_BATCH_VERTS);
        indices.reserve(MAX_BATCH_INDICES);
        remap.resize(4096);
    }
};

static thread_local ThreadGLState tl;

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

static void FlushBatch(FlushReason reason) {
    if (!tl.batch_active) return;

    auto t0 = std::chrono::steady_clock::now();
    const size_t n_verts = tl.verts.size();
    const size_t n_idx = tl.indices.size();
    const int n_tex = tl.batch_tex_count;
    ProgramState* ps = tl.batch_ps;

    tl.batch_active = false;
    tl.batch_tex_count = 0;
    tl.stats.flush_reasons[static_cast<int>(reason)]++;

    if (n_verts == 0 || n_idx == 0 || !ps || ps->batch_prog == 0) {
        tl.verts.clear();
        tl.indices.clear();
        return;
    }

    if (tl.batch_vbo == 0) real_glGenBuffers(1, &tl.batch_vbo);
    if (tl.batch_ibo == 0) real_glGenBuffers(1, &tl.batch_ibo);

    GLuint orig_vao = tl.bound_vao;
    GLuint orig_vbo = tl.bound_vbo;
    GLuint orig_ibo = tl.bound_ibo;
    GLuint orig_prog = tl.bound_program;

    if (orig_vao != 0 && real_glBindVertexArray) {
        real_glBindVertexArray(0);
    }

    // Upload batched vertices and indices cleanly
    real_glBindBuffer(GL_ARRAY_BUFFER, tl.batch_vbo);
    real_glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(n_verts * sizeof(BatchVertex)), tl.verts.data(), GL_STREAM_DRAW);

    real_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, tl.batch_ibo);
    real_glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(n_idx * sizeof(uint16_t)), tl.indices.data(), GL_STREAM_DRAW);

    real_glUseProgram(ps->batch_prog);

    if (ps->b_batch_pv >= 0) real_glUniformMatrix4fv(ps->b_batch_pv, 1, GL_FALSE, tl.batch_key.batch_pv);

    struct SavedTexRestore {
        int unit;
        GLuint prev_tex;
    };
    SavedTexRestore tex_restores[6];
    int num_tex_restores = 0;
    bool changed_active = false;

    auto bind_unit_tmp = [&](int unit, GLuint desired_tex) {
        if (unit < 0 || unit >= 16) return;
        if (tl.bound_tex_2d[unit] != desired_tex) {
            if (num_tex_restores < 6) {
                tex_restores[num_tex_restores++] = SavedTexRestore{unit, tl.bound_tex_2d[unit]};
            }
            real_glActiveTexture(GL_TEXTURE0 + unit);
            glBindTexture(GL_TEXTURE_2D, desired_tex);
            changed_active = true;
        }
    };

    if (ps->multi_tex_slots > 0) {
        if (!ps->batch_tex_uniforms_bound) {
            for (int i = 0; i < ps->multi_tex_slots; ++i) {
                if (ps->b_batch_tex[i] >= 0) {
                    real_glUniform1i(ps->b_batch_tex[i], kBatchTexUnitBase + i);
                }
            }
            ps->batch_tex_uniforms_bound = true;
        }
        if (ps->b_sampler[3] >= 0) {
            real_glUniform1i(ps->b_sampler[3], tl.batch_key.sampler_units[3]);
            bind_unit_tmp(tl.batch_key.sampler_units[3], tl.batch_key.textures[3]);
        }
        if (ps->b_sampler[4] >= 0) {
            real_glUniform1i(ps->b_sampler[4], tl.batch_key.sampler_units[4]);
            bind_unit_tmp(tl.batch_key.sampler_units[4], tl.batch_key.textures[4]);
        }
        for (int i = 0; i < n_tex; ++i) {
            if (tl.batch_unit_tex[i] != tl.batch_tex_slots[i]) {
                real_glActiveTexture(GL_TEXTURE0 + kBatchTexUnitBase + i);
                glBindTexture(GL_TEXTURE_2D, tl.batch_tex_slots[i]);
                tl.batch_unit_tex[i] = tl.batch_tex_slots[i];
                changed_active = true;
            }
        }
        if (n_tex > 0) {
            for (int i = n_tex; i < ps->multi_tex_slots; ++i) {
                if (tl.batch_unit_tex[i] == 0) {
                    real_glActiveTexture(GL_TEXTURE0 + kBatchTexUnitBase + i);
                    glBindTexture(GL_TEXTURE_2D, tl.batch_tex_slots[0]);
                    tl.batch_unit_tex[i] = tl.batch_tex_slots[0];
                    changed_active = true;
                }
            }
        }
        tl.stats.total_batch_tex_slots += static_cast<uint64_t>(n_tex);
    } else {
        for (int i = 0; i < 6; ++i) {
            if (ps->b_sampler[i] >= 0) {
                real_glUniform1i(ps->b_sampler[i], tl.batch_key.sampler_units[i]);
                bind_unit_tmp(tl.batch_key.sampler_units[i], tl.batch_key.textures[i]);
            }
        }
    }

    if (ps->b_colour_xform >= 0) real_glUniformMatrix4fv(ps->b_colour_xform, 1, GL_FALSE, tl.batch_key.colour_xform);
    if (ps->b_params >= 0) real_glUniform3fv(ps->b_params, 1, tl.batch_key.params);
    if (ps->b_float_params >= 0) real_glUniform3fv(ps->b_float_params, 1, tl.batch_key.float_params);
    if (ps->b_lightmap_extents >= 0) real_glUniform4fv(ps->b_lightmap_extents, 1, tl.batch_key.lightmap_extents);
    if (ps->b_ocean_extents >= 0) real_glUniform4fv(ps->b_ocean_extents, 1, tl.batch_key.ocean_extents);
    if (ps->b_ocean_blend >= 0) real_glUniform4fv(ps->b_ocean_blend, 1, tl.batch_key.ocean_blend);
    if (ps->b_timeparams >= 0) real_glUniform4fv(ps->b_timeparams, 1, tl.batch_key.timeparams);
    if (ps->b_cameraright >= 0) real_glUniform3fv(ps->b_cameraright, 1, tl.batch_key.cameraright);

    real_glEnableVertexAttribArray(0);
    real_glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(BatchVertex), reinterpret_cast<const void*>(0));
    real_glEnableVertexAttribArray(1);
    real_glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(BatchVertex), reinterpret_cast<const void*>(sizeof(float) * 3));

    glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(n_idx), GL_UNSIGNED_SHORT, nullptr);
    tl.stats.pig_batches_out++;
    tl.stats.pig_verts_out += n_verts;

    for (int r = num_tex_restores - 1; r >= 0; --r) {
        real_glActiveTexture(GL_TEXTURE0 + tex_restores[r].unit);
        glBindTexture(GL_TEXTURE_2D, tex_restores[r].prev_tex);
        changed_active = true;
    }
    if (changed_active) {
        real_glActiveTexture(GL_TEXTURE0 + tl.active_tex_unit);
    }

    // Restore VAO 0 attribs 0 & 1 and element buffer cleanly
    VAOState& vao0 = tl.vao0;
    for (GLuint idx = 0; idx < 2; ++idx) {
        const AttribDesc& a = vao0.attribs[idx];
        if (a.enabled) {
            real_glEnableVertexAttribArray(idx);
            real_glBindBuffer(GL_ARRAY_BUFFER, a.vbo);
            real_glVertexAttribPointer(idx, a.size, a.type, a.normalized, a.stride, a.ptr);
        } else {
            real_glDisableVertexAttribArray(idx);
        }
    }
    real_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, vao0.elem_buffer);

    real_glUseProgram(orig_prog);
    tl.prog_synced = true;
    tl.bound_program = orig_prog;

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

    tl.verts.clear();
    tl.indices.clear();

    auto t1 = std::chrono::steady_clock::now();
    tl.stats.batch_cpu_us += static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count());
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

static bool TryBatchDraw(bool is_indexed, GLenum mode, GLint first, GLsizei count, GLenum idx_type, const void* idx_ptr) {
    tl.stats.total_gl_draws++;

    if (mode != GL_TRIANGLES && mode != GL_TRIANGLE_STRIP) {
        FlushBatch(FlushReason::NonPigOrOther);
        return false;
    }

    ProgramState* ps = FindProgramState(tl.bound_program);
    if (!ps || ps->kind == ShaderKind::Unknown) {
        FlushBatch(FlushReason::NonPigOrOther);
        return false;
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
        SyncDirtyUniformsToOrig(ps);
        return false;
    }
    if (bmode == BatchMode::Pigman && !is_pig) {
        FlushBatch(FlushReason::NonPigOrOther);
        SyncDirtyUniformsToOrig(ps);
        return false;
    }

    if (ps->batch_prog == 0 || ps->orig_pos2d_uv_loc < 0 || ps->orig_pos2d_uv_loc >= 16) {
        FlushBatch(FlushReason::NonPigOrOther);
        SyncDirtyUniformsToOrig(ps);
        return false;
    }
    if (ps->float_params[2] > 0.0f) {
        FlushBatch(FlushReason::NonPigOrOther);
        SyncDirtyUniformsToOrig(ps);
        return false;
    }

    VAOState& vao = CurrentVAO();
    const AttribDesc& attr = vao.attribs[ps->orig_pos2d_uv_loc];
    if (!attr.enabled || attr.type != GL_FLOAT || attr.size < 4) {
        FlushBatch(FlushReason::NonPigOrOther);
        SyncDirtyUniformsToOrig(ps);
        return false;
    }

    if (count <= 0) return true;
    const size_t out_tri_indices = (mode == GL_TRIANGLES) ? static_cast<size_t>(count)
                                                          : (count >= 3 ? static_cast<size_t>(count - 2) * 3 : 0);
    if (out_tri_indices == 0) return true;

    auto t0 = std::chrono::steady_clock::now();

    size_t elem_size = 0;
    const uint8_t* raw_idx = nullptr;
    if (is_indexed) {
        if (idx_type == GL_UNSIGNED_SHORT) elem_size = 2;
        else if (idx_type == GL_UNSIGNED_INT) elem_size = 4;
        else if (idx_type == GL_UNSIGNED_BYTE) elem_size = 1;
        else {
            FlushBatch(FlushReason::NonPigOrOther);
            SyncDirtyUniformsToOrig(ps);
            return false;
        }
        const GLuint ibo_id = (tl.bound_vao != 0) ? vao.elem_buffer : tl.bound_ibo;
        raw_idx = GetBufferReadPtr(ibo_id, idx_ptr, static_cast<size_t>(count) * elem_size);
        if (!raw_idx) {
            FlushBatch(FlushReason::NonPigOrOther);
            SyncDirtyUniformsToOrig(ps);
            return false;
        }
    } else if (first < 0) {
        FlushBatch(FlushReason::NonPigOrOther);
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
            SyncDirtyUniformsToOrig(ps);
            return false;
        }
        const uintptr_t voff = reinterpret_cast<uintptr_t>(attr.ptr);
        if (voff > vbo_sb->data.size()) {
            FlushBatch(FlushReason::NonPigOrOther);
            SyncDirtyUniformsToOrig(ps);
            return false;
        }
        raw_verts_base = vbo_sb->data.data() + voff;
        vbo_avail_bytes = vbo_sb->data.size() - voff;
    }
    if (!raw_verts_base) {
        FlushBatch(FlushReason::NonPigOrOther);
        SyncDirtyUniformsToOrig(ps);
        return false;
    }

    // Build BatchKey
    BatchKey key;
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
    const bool is_skinned = (ps->kind == ShaderKind::AnimSkinned || ps->kind == ShaderKind::AnimBloomSkinned);
    if (is_skinned) {
        memcpy(key.batch_pv, ps->pv, sizeof(key.batch_pv));
    } else {
        if (!ps->pv_cache_valid) {
            Mat4Mul(ps->matrix_p, ps->matrix_v, ps->cached_mul_pv);
            ps->pv_cache_valid = true;
        }
        memcpy(key.batch_pv, ps->cached_mul_pv, sizeof(key.batch_pv));
    }
    memcpy(key.colour_xform, ps->colour_xform, sizeof(key.colour_xform));
    memcpy(key.params, ps->params, sizeof(key.params));
    memcpy(key.float_params, ps->float_params, sizeof(key.float_params));
    memcpy(key.lightmap_extents, ps->lightmap_extents, sizeof(key.lightmap_extents));
    memcpy(key.ocean_extents, ps->ocean_extents, sizeof(key.ocean_extents));
    memcpy(key.ocean_blend, ps->ocean_blend, sizeof(key.ocean_blend));
    memcpy(key.timeparams, ps->timeparams, sizeof(key.timeparams));
    memcpy(key.cameraright, ps->cameraright, sizeof(key.cameraright));

    // Upper-bound capacity check before touching tl.verts/indices
    const size_t max_possible_new_verts = static_cast<size_t>(count);
    if (max_possible_new_verts > MAX_BATCH_VERTS || out_tri_indices > MAX_BATCH_INDICES) {
        FlushBatch(FlushReason::Capacity);
        SyncDirtyUniformsToOrig(ps);
        return false;
    }

    if (tl.batch_active) {
        if (!(tl.batch_key == key)) {
            FlushBatch(ClassifyKeyDiff(tl.batch_key, key));
        } else if (tl.verts.size() + max_possible_new_verts > MAX_BATCH_VERTS ||
                   tl.indices.size() + out_tri_indices > MAX_BATCH_INDICES) {
            FlushBatch(FlushReason::Capacity);
        }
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

    const AtlasEntry* draw_ae[3] = {nullptr, nullptr, nullptr};
    if (ps->multi_tex_slots > 0 && tl.rt_atlas.ready) {
        for (int i = 0; i < 3; ++i) {
            const GLuint t = draw_tex[i];
            if (t != 0 && t != tl.rt_atlas.rt_tex) {
                AtlasEntry* ae = tl.rt_atlas.FindResident(t);
                if (ae != nullptr) {
                    const TextureMeta meta = LookupTexMeta(t);
                    if (ae->generation == meta.generation) {
                        ae->last_used_frame = tl.stats.frames;
                        draw_ae[i] = ae;
                    } else {
                        tl.rt_atlas.InvalidateTexture(t);
                    }
                }
            }
        }
    }
    bool noted_os[3] = {false, false, false};

    auto get_src_idx = [&](GLsizei i) -> uint32_t {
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
    };

    for (int attempt = 0; attempt < 2; ++attempt) {
        if (!tl.batch_active) {
            tl.batch_active = true;
            tl.batch_ps = ps;
            tl.batch_key = key;
            tl.verts.clear();
            tl.indices.clear();
            tl.batch_tex_count = 0;
        }

        const size_t saved_verts = tl.verts.size();
        const size_t saved_indices = tl.indices.size();
        const int saved_tex_count = tl.batch_tex_count;

        // Increment generation stamp for zero-alloc vertex dedup
        if (++tl.remap_gen == 0) {
            std::fill(tl.remap.begin(), tl.remap.end(), RemapSlot{0, 0});
            tl.remap_gen = 1;
        }
        const uint32_t cur_gen = tl.remap_gen;

        int local_slot_rt = -1;
        int local_slot_raw[3] = {-1, -1, -1};
        uint64_t draw_rt_hits = 0;
        uint64_t draw_rt_misses = 0;
        bool tex_overflow = false;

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

            const float sampler_idx = std::floor(raw_u * 0.5f);
            const float u = raw_u - 2.0f * sampler_idx;
            float v = raw_v;

            float out_u = u;
            float out_s = sampler_idx;
            if (ps->multi_tex_slots > 0) {
                const int os = (sampler_idx < 0.5f) ? 0
                                                    : ((ps->is_triple_atlas && sampler_idx >= 1.5f) ? 2 : 1);
                if (!noted_os[os]) {
                    noted_os[os] = true;
                    if (draw_ae[os] == nullptr && draw_tex[os] != 0 && draw_tex[os] != tl.rt_atlas.rt_tex) {
                        tl.rt_atlas.NoteCandidate(draw_tex[os], tl.stats.frames);
                    }
                }

                bool used_rt = false;
                GLuint eff_tex = draw_tex[os];
                const AtlasEntry* ae = draw_ae[os];
                if (ae != nullptr && u >= -0.001f && u <= 1.001f && v >= -0.001f && v <= 1.001f) {
                    const float cu = (u < 0.0f) ? 0.0f : ((u > 1.0f) ? 1.0f : u);
                    const float cv = (v < 0.0f) ? 0.0f : ((v > 1.0f) ? 1.0f : v);
                    out_u = ae->u0 + cu * ae->du;
                    v = ae->v0 + cv * ae->dv;
                    eff_tex = tl.rt_atlas.rt_tex;
                    used_rt = true;
                    draw_rt_hits++;
                } else {
                    draw_rt_misses++;
                }

                int& slot_idx = used_rt ? local_slot_rt : local_slot_raw[os];
                if (slot_idx < 0) {
                    for (int k = 0; k < tl.batch_tex_count; ++k) {
                        if (tl.batch_tex_slots[k] == eff_tex) {
                            slot_idx = k;
                            break;
                        }
                    }
                    if (slot_idx < 0) {
                        if (tl.batch_tex_count < ps->multi_tex_slots) {
                            slot_idx = tl.batch_tex_count++;
                            tl.batch_tex_slots[slot_idx] = eff_tex;
                        } else {
                            tex_overflow = true;
                            return 0;
                        }
                    }
                }
                out_s = static_cast<float>(slot_idx);
            }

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

                const float* xf = ps->fastanim_xform;
                wx = xf[0] * lx + xf[4] * ly + xf[12];
                wy = xf[1] * lx + xf[5] * ly + xf[13];
                wz = xf[2] * lx + xf[6] * ly + xf[14];
            } else {
                const float* mw = ps->matrix_w;
                wx = mw[0] * px + mw[4] * py + mw[12];
                wy = mw[1] * px + mw[5] * py + mw[13];
                wz = mw[2] * px + mw[6] * py + mw[14];
            }

            const uint16_t dst_idx = static_cast<uint16_t>(tl.verts.size());
            tl.verts.push_back(BatchVertex{wx, wy, wz, out_u, v, out_s});
            slot.gen = cur_gen;
            slot.dst = dst_idx;
            return dst_idx;
        };

        if (mode == GL_TRIANGLES) {
            for (GLsizei i = 0; i < count; ++i) {
                const uint16_t idx = emit_vertex(get_src_idx(i));
                if (tex_overflow) break;
                tl.indices.push_back(idx);
            }
        } else {
            for (GLsizei i = 0; i + 2 < count; ++i) {
                const uint16_t i0 = emit_vertex(get_src_idx(i));
                if (tex_overflow) break;
                const uint16_t i1 = emit_vertex(get_src_idx(i + 1));
                if (tex_overflow) break;
                const uint16_t i2 = emit_vertex(get_src_idx(i + 2));
                if (tex_overflow) break;
                if (i & 1) {
                    tl.indices.push_back(i0);
                    tl.indices.push_back(i2);
                    tl.indices.push_back(i1);
                } else {
                    tl.indices.push_back(i0);
                    tl.indices.push_back(i1);
                    tl.indices.push_back(i2);
                }
            }
        }

        if (tex_overflow) {
            tl.verts.resize(saved_verts);
            tl.indices.resize(saved_indices);
            tl.batch_tex_count = saved_tex_count;
            FlushBatch(FlushReason::KeyTex);
            continue;
        }

        tl.stats.rt_hits += draw_rt_hits;
        tl.stats.rt_misses += draw_rt_misses;
        tl.stats.batched_draws_in++;
        break;
    }

    auto t1 = std::chrono::steady_clock::now();
    tl.stats.batch_cpu_us += static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count());

    return true;
}

static void OnEndOfFrame() {
    FlushBatch(FlushReason::EndOfFrame);
    tl.rt_atlas.TickEndOfFrame(
        tl.stats.frames,
        static_cast<BatchMode>(g_batch_mode.load(std::memory_order_relaxed)),
        tl.batch_unit_tex,
        tl.active_tex_unit,
        tl.bound_tex_2d,
        tl.bound_vao,
        tl.bound_vbo,
        tl.bound_ibo,
        tl.bound_program,
        tl.vao0);
    tl.stats.frames++;
    if (tl.stats.frames % 60 == 0) {
        RefreshModeFromEnvOrFile();
        auto now = std::chrono::steady_clock::now();
        double sec = std::chrono::duration<double>(now - tl.stats.window_start).count();
        double fps = (sec > 0.0) ? (60.0 / sec) : 0.0;
        const double f = 60.0;
        const uint64_t saved = (tl.stats.batched_draws_in >= tl.stats.pig_batches_out)
                                   ? (tl.stats.batched_draws_in - tl.stats.pig_batches_out)
                                   : 0;
        const double avg_v = (tl.stats.pig_batches_out > 0)
                                 ? (static_cast<double>(tl.stats.pig_verts_out) / tl.stats.pig_batches_out)
                                 : 0.0;
        const double avg_tex = (tl.stats.pig_batches_out > 0)
                                   ? (static_cast<double>(tl.stats.total_batch_tex_slots) / tl.stats.pig_batches_out)
                                   : 0.0;
        const uint64_t rt_tot = tl.stats.rt_hits + tl.stats.rt_misses;
        const double rt_hit_pct = (rt_tot > 0) ? (100.0 * static_cast<double>(tl.stats.rt_hits) / rt_tot) : 0.0;
        const auto* fr = tl.stats.flush_reasons;
        LogMsg("[DSTBatch] mode=%s | FPS=%.1f | total_draws/f=%.1f | anim_in/f=%.1f "
               "(anim=%.0f, skin=%.0f, bloom=%.0f, bloom_skin=%.0f) | batched_in/f=%.1f -> batches_out/f=%.1f | saved/f=%.1f | avg_tex/b=%.2f | "
               "rt=%zu(%d/%dt) | rt_hit=%.1f%% | blits=%llu | evicts=%llu | suppressed_gl/f=%.1f | batch_cpu_ms/f=%.3f | avg_verts=%.1f | "
               "flushes(prog=%.0f,tex=%.0f,pv=%.0f,col=%.0f,par=%.0f,cap=%.0f,st=%.0f,oth=%.0f,eof=%.0f)",
               ModeName(static_cast<BatchMode>(g_batch_mode.load())),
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
               tl.rt_atlas.residents.size(),
               tl.rt_atlas.tiles_used,
               tl.rt_atlas.grid_dim * tl.rt_atlas.grid_dim,
               rt_hit_pct,
               static_cast<unsigned long long>(tl.rt_atlas.total_blits),
               static_cast<unsigned long long>(tl.rt_atlas.total_evicts),
               tl.stats.suppressed_gl_calls / f,
               (tl.stats.batch_cpu_us / 1000.0) / f,
               avg_v,
               fr[0] / f, fr[1] / f, fr[2] / f, fr[3] / f, fr[4] / f,
               fr[5] / f, fr[6] / f, fr[7] / f, fr[8] / f);

        tl.stats.total_gl_draws = 0;
        tl.stats.anim_draws_in = 0;
        tl.stats.pig_draws_in = 0;
        tl.stats.batched_draws_in = 0;
        tl.stats.pig_batches_out = 0;
        tl.stats.pig_verts_out = 0;
        tl.stats.total_batch_tex_slots = 0;
        tl.stats.rt_hits = 0;
        tl.stats.rt_misses = 0;
        tl.stats.suppressed_gl_calls = 0;
        tl.stats.batch_cpu_us = 0;
        memset(tl.stats.kind_in, 0, sizeof(tl.stats.kind_in));
        memset(tl.stats.flush_reasons, 0, sizeof(tl.stats.flush_reasons));
        tl.stats.window_start = now;
    }
}

// -----------------------------------------------------------------------------
// Hooked OpenGL Entry Points
// -----------------------------------------------------------------------------

static void my_glActiveTexture(GLenum texture) {
    EnsureInit();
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

static void my_glBindTexture(GLenum target, GLuint texture) {
    EnsureInit();
    if (target == GL_TEXTURE_2D && tl.active_tex_unit >= 0 && tl.active_tex_unit < 16) {
        if (tl.tex_synced[tl.active_tex_unit] && tl.bound_tex_2d[tl.active_tex_unit] == texture) {
            tl.stats.suppressed_gl_calls++;
            return;
        }
        tl.bound_tex_2d[tl.active_tex_unit] = texture;
        tl.tex_synced[tl.active_tex_unit] = true;
        if (tl.active_tex_unit >= kBatchTexUnitBase) {
            tl.batch_unit_tex[tl.active_tex_unit - kBatchTexUnitBase] = texture;
        }
    }
    glBindTexture(target, texture);
}

static void my_glDeleteTextures(GLsizei n, const GLuint* textures) {
    EnsureInit();
    FlushBatch(FlushReason::StateChange);
    if (textures && n > 0) {
        for (GLsizei i = 0; i < n; ++i) {
            MarkPigmanTex(textures[i], false);
            ClearTexMeta(textures[i]);
            tl.rt_atlas.InvalidateTexture(textures[i]);
            for (int u = 0; u < 16; ++u) {
                if (tl.bound_tex_2d[u] == textures[i]) {
                    tl.bound_tex_2d[u] = 0;
                    tl.tex_synced[u] = false;
                }
            }
            for (int s = 0; s < kMaxBatchTexSlots; ++s) {
                if (tl.batch_unit_tex[s] == textures[i]) {
                    tl.batch_unit_tex[s] = 0;
                }
            }
        }
    }
    glDeleteTextures(n, textures);
}

static void my_glTexImage2D(GLenum target, GLint level, GLint internalformat, GLsizei width, GLsizei height, GLint border, GLenum format, GLenum type, const GLvoid* pixels) {
    EnsureInit();
    FlushBatch(FlushReason::StateChange);
    if (target == GL_TEXTURE_2D && tl.active_tex_unit >= 0 && tl.active_tex_unit < 16) {
        const GLuint tex = tl.bound_tex_2d[tl.active_tex_unit];
        if (tex != 0) {
            RecordTexUploadMeta(tex, level, width, height, pixels != nullptr);
            tl.rt_atlas.InvalidateTexture(tex);
        }
    }
    glTexImage2D(target, level, internalformat, width, height, border, format, type, pixels);
}

static void my_glCompressedTexImage2D(GLenum target, GLint level, GLenum internalformat, GLsizei width, GLsizei height, GLint border, GLsizei imageSize, const GLvoid* data) {
    EnsureInit();
    FlushBatch(FlushReason::StateChange);
    if (target == GL_TEXTURE_2D && tl.active_tex_unit >= 0 && tl.active_tex_unit < 16) {
        const GLuint tex = tl.bound_tex_2d[tl.active_tex_unit];
        CheckAndTagPigmanMip(tex, width, height, imageSize, data);
        if (tex != 0) {
            RecordTexUploadMeta(tex, level, width, height, data != nullptr);
            tl.rt_atlas.InvalidateTexture(tex);
        }
    }
    if (real_glCompressedTexImage2D) {
        real_glCompressedTexImage2D(target, level, internalformat, width, height, border, imageSize, data);
    }
}

static void my_glCompressedTexSubImage2D(GLenum target, GLint level, GLint xoffset, GLint yoffset, GLsizei width, GLsizei height, GLenum format, GLsizei imageSize, const GLvoid* data) {
    EnsureInit();
    FlushBatch(FlushReason::StateChange);
    if (target == GL_TEXTURE_2D && tl.active_tex_unit >= 0 && tl.active_tex_unit < 16) {
        const GLuint tex = tl.bound_tex_2d[tl.active_tex_unit];
        if (xoffset == 0 && yoffset == 0) {
            CheckAndTagPigmanMip(tex, width, height, imageSize, data);
        }
        if (tex != 0) {
            RecordTexSubUploadMeta(tex, level, width, height);
            tl.rt_atlas.InvalidateTexture(tex);
        }
    }
    if (real_glCompressedTexSubImage2D) {
        real_glCompressedTexSubImage2D(target, level, xoffset, yoffset, width, height, format, imageSize, data);
    }
}

static void my_glTexSubImage2D(GLenum target, GLint level, GLint xoffset, GLint yoffset, GLsizei width, GLsizei height, GLenum format, GLenum type, const GLvoid* pixels) {
    EnsureInit();
    FlushBatch(FlushReason::StateChange);
    if (target == GL_TEXTURE_2D && tl.active_tex_unit >= 0 && tl.active_tex_unit < 16) {
        const GLuint tex = tl.bound_tex_2d[tl.active_tex_unit];
        if (tex != 0) {
            RecordTexSubUploadMeta(tex, level, width, height);
            tl.rt_atlas.InvalidateTexture(tex);
        }
    }
    if (real_glTexSubImage2D) {
        real_glTexSubImage2D(target, level, xoffset, yoffset, width, height, format, type, pixels);
    }
}

static GLuint my_glCreateShader(GLenum shaderType) {
    EnsureInit();
    GLuint s = real_glCreateShader(shaderType);
    if (s) {
        std::lock_guard<std::mutex> lk(g_prog_mutex);
        g_shaders[s] = ShaderInfo{shaderType, ""};
    }
    return s;
}

static void my_glShaderSource(GLuint shader, GLsizei count, const GLchar* const* string, const GLint* length) {
    EnsureInit();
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

static void my_glDeleteShader(GLuint shader) {
    EnsureInit();
    {
        std::lock_guard<std::mutex> lk(g_prog_mutex);
        g_shaders.erase(shader);
    }
    real_glDeleteShader(shader);
}

static GLuint my_glCreateProgram(void) {
    EnsureInit();
    GLuint p = real_glCreateProgram();
    if (p) {
        std::lock_guard<std::mutex> lk(g_prog_mutex);
        GetOrCreateProgramStateLocked(p);
    }
    return p;
}

static void my_glAttachShader(GLuint program, GLuint shader) {
    EnsureInit();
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

static void my_glLinkProgram(GLuint program) {
    EnsureInit();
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
        if (k != ShaderKind::Unknown) {
            if (ps->batch_prog) {
                real_glDeleteProgram(ps->batch_prog);
                ps->batch_prog = 0;
            }
            ps->is_triple_atlas = HasDefine(it_fs->second.source, "TRIPLE_ATLAS");
            ps->batch_tex_uniforms_bound = false;
            ps->multi_tex_slots = 0;
            ps->batch_prog = CompileBatchProgram(k, it_vs->second.source, it_fs->second.source, &ps->multi_tex_slots);
            MapProgramUniforms(ps);
            LogMsg("[DSTBatch] Recognized program %u as %s (batch_prog=%u, POS2D_UV=%d, multi_tex=%d, triple=%d)",
                   program, ShaderKindName(k), ps->batch_prog, ps->orig_pos2d_uv_loc,
                   ps->multi_tex_slots, ps->is_triple_atlas ? 1 : 0);
        }
    }
}

static void my_glDeleteProgram(GLuint program) {
    EnsureInit();
    FlushBatch(FlushReason::StateChange);
    if (tl.bound_program == program) {
        tl.bound_program = 0;
        tl.prog_synced = false;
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

static void my_glUseProgram(GLuint program) {
    EnsureInit();
    if (tl.prog_synced && tl.bound_program == program) {
        tl.stats.suppressed_gl_calls++;
        return;
    }
    FlushBatch(FlushReason::StateChange);
    tl.bound_program = program;
    tl.prog_synced = true;
    real_glUseProgram(program);
}

static GLint my_glGetUniformLocation(GLuint program, const GLchar* name) {
    EnsureInit();
    return real_glGetUniformLocation(program, name);
}

static GLint my_glGetAttribLocation(GLuint program, const GLchar* name) {
    EnsureInit();
    return real_glGetAttribLocation(program, name);
}

// Returns true if handled/deferred (caller should skip calling real_glUniform*)
static bool DeferUniformInt(GLint loc, GLsizei count, const GLint* v) {
    ProgramState* ps = FindProgramState(tl.bound_program);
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
            }
        }
        tl.stats.suppressed_gl_calls++;
        return true;
    }
    return false;
}

static bool DeferUniformFloat(GLint loc, int vec_size, GLsizei count, const GLfloat* v) {
    ProgramState* ps = FindProgramState(tl.bound_program);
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

    auto cache_vec = [&](float* dst, size_t bytes, uint32_t bit) -> bool {
        if ((ps->init_mask & bit) == 0 || memcmp(dst, v, bytes) != 0) {
            memcpy(dst, v, bytes);
            ps->init_mask |= bit;
            ps->dirty_mask |= bit;
        }
        tl.stats.suppressed_gl_calls++;
        return true;
    };

    switch (tag) {
        case ProgramState::UTag::Params:
            if (vec_size == 3) return cache_vec(ps->params, sizeof(ps->params), DIRTY_PARAMS);
            break;
        case ProgramState::UTag::FloatParams:
            if (vec_size == 3) return cache_vec(ps->float_params, sizeof(ps->float_params), DIRTY_FLOAT_PARAMS);
            break;
        case ProgramState::UTag::LightmapExtents:
            if (vec_size == 4) return cache_vec(ps->lightmap_extents, sizeof(ps->lightmap_extents), DIRTY_LIGHTMAP);
            break;
        case ProgramState::UTag::OceanExtents:
            if (vec_size == 4) return cache_vec(ps->ocean_extents, sizeof(ps->ocean_extents), DIRTY_OCEAN_EXT);
            break;
        case ProgramState::UTag::OceanBlend:
            if (vec_size == 4) return cache_vec(ps->ocean_blend, sizeof(ps->ocean_blend), DIRTY_OCEAN_BLEND);
            break;
        case ProgramState::UTag::TimeParams:
            if (vec_size == 4) return cache_vec(ps->timeparams, sizeof(ps->timeparams), DIRTY_TIMEPARAMS);
            break;
        case ProgramState::UTag::CameraRight:
            if (vec_size == 3) return cache_vec(ps->cameraright, sizeof(ps->cameraright), DIRTY_CAMERARIGHT);
            break;
        default:
            break;
    }
    return false;
}

static void my_glUniform1i(GLint location, GLint v0) {
    EnsureInit();
    if (DeferUniformInt(location, 1, &v0)) return;
    real_glUniform1i(location, v0);
}

static void my_glUniform1iv(GLint location, GLsizei count, const GLint* value) {
    EnsureInit();
    if (DeferUniformInt(location, count, value)) return;
    real_glUniform1iv(location, count, value);
}

static void my_glUniform1f(GLint location, GLfloat v0) {
    EnsureInit();
    if (real_glUniform1f) real_glUniform1f(location, v0);
}

static void my_glUniform1fv(GLint location, GLsizei count, const GLfloat* value) {
    EnsureInit();
    if (real_glUniform1fv) real_glUniform1fv(location, count, value);
}

static void my_glUniform2fv(GLint location, GLsizei count, const GLfloat* value) {
    EnsureInit();
    if (real_glUniform2fv) real_glUniform2fv(location, count, value);
}

static void my_glUniform3f(GLint location, GLfloat v0, GLfloat v1, GLfloat v2) {
    EnsureInit();
    float arr[3] = {v0, v1, v2};
    if (DeferUniformFloat(location, 3, 1, arr)) return;
    if (real_glUniform3f) real_glUniform3f(location, v0, v1, v2);
}

static void my_glUniform3fv(GLint location, GLsizei count, const GLfloat* value) {
    EnsureInit();
    if (DeferUniformFloat(location, 3, count, value)) return;
    real_glUniform3fv(location, count, value);
}

static void my_glUniform4f(GLint location, GLfloat v0, GLfloat v1, GLfloat v2, GLfloat v3) {
    EnsureInit();
    float arr[4] = {v0, v1, v2, v3};
    if (DeferUniformFloat(location, 4, 1, arr)) return;
    if (real_glUniform4f) real_glUniform4f(location, v0, v1, v2, v3);
}

static void my_glUniform4fv(GLint location, GLsizei count, const GLfloat* value) {
    EnsureInit();
    if (DeferUniformFloat(location, 4, count, value)) return;
    real_glUniform4fv(location, count, value);
}

static void my_glUniformMatrix4fv(GLint location, GLsizei count, GLboolean transpose, const GLfloat* value) {
    EnsureInit();
    ProgramState* ps = FindProgramState(tl.bound_program);
    if (ps && ps->kind != ShaderKind::Unknown && location >= 0 && value && count >= 1 && transpose == GL_FALSE) {
        ProgramState::UTag tag = ps->LookupLoc(location);
        if (tag != ProgramState::UTag::None) {
            auto cache_mat = [&](float* dst, uint32_t bit, bool invalidate_pv) {
                if ((ps->init_mask & bit) == 0 || memcmp(dst, value, 16 * sizeof(float)) != 0) {
                    memcpy(dst, value, 16 * sizeof(float));
                    ps->init_mask |= bit;
                    ps->dirty_mask |= bit;
                    if (invalidate_pv) ps->pv_cache_valid = false;
                }
                tl.stats.suppressed_gl_calls++;
            };
            switch (tag) {
                case ProgramState::UTag::MatrixP: cache_mat(ps->matrix_p, DIRTY_MATRIX_P, true); return;
                case ProgramState::UTag::MatrixV: cache_mat(ps->matrix_v, DIRTY_MATRIX_V, true); return;
                case ProgramState::UTag::MatrixW: cache_mat(ps->matrix_w, DIRTY_MATRIX_W, false); return;
                case ProgramState::UTag::PV: cache_mat(ps->pv, DIRTY_PV, false); return;
                case ProgramState::UTag::FastAnimXform: cache_mat(ps->fastanim_xform, DIRTY_FASTANIM_XFORM, false); return;
                case ProgramState::UTag::ColourXform: cache_mat(ps->colour_xform, DIRTY_COLOUR_XFORM, false); return;
                default: break;
            }
        }
    }
    real_glUniformMatrix4fv(location, count, transpose, value);
}

static void my_glBindBuffer(GLenum target, GLuint buffer) {
    EnsureInit();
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

static void my_glBufferData(GLenum target, GLsizeiptr size, const GLvoid* data, GLenum usage) {
    EnsureInit();
    const GLuint id = (target == GL_ARRAY_BUFFER) ? tl.bound_vbo
                    : (target == GL_ELEMENT_ARRAY_BUFFER ? ((tl.bound_vao != 0) ? CurrentVAO().elem_buffer : tl.bound_ibo) : 0);
    if (id != 0 && size >= 0) {
        ShadowBuffer* sb = GetOrCreateShadowBuffer(id);
        sb->data.resize(static_cast<size_t>(size));
        if (data && size > 0) memcpy(sb->data.data(), data, static_cast<size_t>(size));
    }
    real_glBufferData(target, size, data, usage);
}

static void my_glBufferSubData(GLenum target, GLintptr offset, GLsizeiptr size, const GLvoid* data) {
    EnsureInit();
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

static void* my_glMapBuffer(GLenum target, GLenum access) {
    EnsureInit();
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

static GLboolean my_glUnmapBuffer(GLenum target) {
    EnsureInit();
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

static void my_glDeleteBuffers(GLsizei n, const GLuint* buffers) {
    EnsureInit();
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
        }
    }
    if (real_glDeleteBuffers) real_glDeleteBuffers(n, buffers);
}

static void my_glBindVertexArray(GLuint array) {
    EnsureInit();
    if (tl.vao_synced && tl.bound_vao == array) {
        tl.stats.suppressed_gl_calls++;
        return;
    }
    FlushBatch(FlushReason::StateChange);
    tl.bound_vao = array;
    tl.vao_synced = true;
    if (real_glBindVertexArray) real_glBindVertexArray(array);
}

static void my_glVertexAttribPointer(GLuint index, GLint size, GLenum type, GLboolean normalized, GLsizei stride, const GLvoid* pointer) {
    EnsureInit();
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

static void my_glEnableVertexAttribArray(GLuint index) {
    EnsureInit();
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

static void my_glDisableVertexAttribArray(GLuint index) {
    EnsureInit();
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

static void my_glBlendFunc(GLenum sfactor, GLenum dfactor) {
    EnsureInit();
    if (tl.has_blend_state && tl.blend_srgb == sfactor && tl.blend_drgb == dfactor &&
        tl.blend_sa == sfactor && tl.blend_da == dfactor) {
        tl.stats.suppressed_gl_calls++;
        return;
    }
    FlushBatch(FlushReason::StateChange);
    tl.has_blend_state = true;
    tl.blend_srgb = tl.blend_sa = sfactor;
    tl.blend_drgb = tl.blend_da = dfactor;
    glBlendFunc(sfactor, dfactor);
}

static void my_glBlendFuncSeparate(GLenum sfactorRGB, GLenum dfactorRGB, GLenum sfactorAlpha, GLenum dfactorAlpha) {
    EnsureInit();
    if (tl.has_blend_state && tl.blend_srgb == sfactorRGB && tl.blend_drgb == dfactorRGB &&
        tl.blend_sa == sfactorAlpha && tl.blend_da == dfactorAlpha) {
        tl.stats.suppressed_gl_calls++;
        return;
    }
    FlushBatch(FlushReason::StateChange);
    tl.has_blend_state = true;
    tl.blend_srgb = sfactorRGB;
    tl.blend_drgb = dfactorRGB;
    tl.blend_sa = sfactorAlpha;
    tl.blend_da = dfactorAlpha;
    if (real_glBlendFuncSeparate) real_glBlendFuncSeparate(sfactorRGB, dfactorRGB, sfactorAlpha, dfactorAlpha);
}

static inline int8_t* GetInlineCapSlot(GLenum cap) {
    switch (cap) {
        case GL_BLEND: return &tl.cap_blend;
        case GL_DEPTH_TEST: return &tl.cap_depth_test;
        case GL_CULL_FACE: return &tl.cap_cull_face;
        case GL_SCISSOR_TEST: return &tl.cap_scissor_test;
        case GL_STENCIL_TEST: return &tl.cap_stencil_test;
        case GL_ALPHA_TEST: return &tl.cap_alpha_test;
        case GL_TEXTURE_2D: return &tl.cap_texture_2d;
        default: return nullptr;
    }
}

static void my_glEnable(GLenum cap) {
    EnsureInit();
    if (int8_t* slot = GetInlineCapSlot(cap)) {
        if (*slot == 1) {
            tl.stats.suppressed_gl_calls++;
            return;
        }
        FlushBatch(FlushReason::StateChange);
        *slot = 1;
    } else {
        auto it = tl.extra_caps.find(cap);
        if (it != tl.extra_caps.end() && it->second) {
            tl.stats.suppressed_gl_calls++;
            return;
        }
        FlushBatch(FlushReason::StateChange);
        tl.extra_caps[cap] = true;
    }
    glEnable(cap);
}

static void my_glDisable(GLenum cap) {
    EnsureInit();
    if (int8_t* slot = GetInlineCapSlot(cap)) {
        if (*slot == 0) {
            tl.stats.suppressed_gl_calls++;
            return;
        }
        FlushBatch(FlushReason::StateChange);
        *slot = 0;
    } else {
        auto it = tl.extra_caps.find(cap);
        if (it != tl.extra_caps.end() && !it->second) {
            tl.stats.suppressed_gl_calls++;
            return;
        }
        FlushBatch(FlushReason::StateChange);
        tl.extra_caps[cap] = false;
    }
    glDisable(cap);
}

static void my_glDepthMask(GLboolean flag) {
    EnsureInit();
    if (tl.has_depth_mask && tl.depth_mask == flag) {
        tl.stats.suppressed_gl_calls++;
        return;
    }
    FlushBatch(FlushReason::StateChange);
    tl.has_depth_mask = true;
    tl.depth_mask = flag;
    glDepthMask(flag);
}

static void my_glDepthFunc(GLenum func) {
    EnsureInit();
    if (tl.has_depth_func && tl.depth_func == func) {
        tl.stats.suppressed_gl_calls++;
        return;
    }
    FlushBatch(FlushReason::StateChange);
    tl.has_depth_func = true;
    tl.depth_func = func;
    glDepthFunc(func);
}

static void my_glColorMask(GLboolean r, GLboolean g, GLboolean b, GLboolean a) {
    EnsureInit();
    if (tl.has_color_mask && tl.cm_r == r && tl.cm_g == g && tl.cm_b == b && tl.cm_a == a) {
        tl.stats.suppressed_gl_calls++;
        return;
    }
    FlushBatch(FlushReason::StateChange);
    tl.has_color_mask = true;
    tl.cm_r = r; tl.cm_g = g; tl.cm_b = b; tl.cm_a = a;
    glColorMask(r, g, b, a);
}

static void my_glClear(GLbitfield mask) {
    EnsureInit();
    FlushBatch(FlushReason::StateChange);
    glClear(mask);
}

static void my_glScissor(GLint x, GLint y, GLsizei width, GLsizei height) {
    EnsureInit();
    FlushBatch(FlushReason::StateChange);
    glScissor(x, y, width, height);
}

static void my_glViewport(GLint x, GLint y, GLsizei width, GLsizei height) {
    EnsureInit();
    FlushBatch(FlushReason::StateChange);
    glViewport(x, y, width, height);
}

static void my_glBindFramebuffer(GLenum target, GLuint framebuffer) {
    EnsureInit();
    FlushBatch(FlushReason::StateChange);
    if (real_glBindFramebuffer) real_glBindFramebuffer(target, framebuffer);
}

static void my_glFramebufferTexture2D(GLenum target, GLenum attachment, GLenum textarget, GLuint texture, GLint level) {
    EnsureInit();
    FlushBatch(FlushReason::StateChange);
    if (texture != 0) {
        RecordTexFboTarget(texture);
        tl.rt_atlas.InvalidateTexture(texture);
    }
    if (real_glFramebufferTexture2D) real_glFramebufferTexture2D(target, attachment, textarget, texture, level);
}

static void my_glFinish(void) {
    EnsureInit();
    FlushBatch(FlushReason::StateChange);
    glFinish();
}

static void my_glFlush(void) {
    EnsureInit();
    FlushBatch(FlushReason::StateChange);
    glFlush();
}

static IMP orig_NSOpenGL_flushBuffer = nullptr;
static void swizzled_NSOpenGL_flushBuffer(id self, SEL _cmd) {
    OnEndOfFrame();
    if (orig_NSOpenGL_flushBuffer) {
        reinterpret_cast<void (*)(id, SEL)>(orig_NSOpenGL_flushBuffer)(self, _cmd);
    }
}

static void InstallFlushBufferHook() {
    Class cls = objc_getClass("NSOpenGLContext");
    if (!cls) return;
    SEL sel = sel_registerName("flushBuffer");
    Method m = class_getInstanceMethod(cls, sel);
    if (m) {
        orig_NSOpenGL_flushBuffer = method_setImplementation(m, reinterpret_cast<IMP>(swizzled_NSOpenGL_flushBuffer));
        LogMsg("[DSTBatch] Hooked -[NSOpenGLContext flushBuffer]");
    }
}

static void my_glDrawElements(GLenum mode, GLsizei count, GLenum type, const GLvoid* indices) {
    EnsureInit();
    if (!TryBatchDraw(true, mode, 0, count, type, indices)) {
        glDrawElements(mode, count, type, indices);
    }
}

static void my_glDrawArrays(GLenum mode, GLint first, GLsizei count) {
    EnsureInit();
    if (!TryBatchDraw(false, mode, first, count, 0, nullptr)) {
        glDrawArrays(mode, first, count);
    }
}

// -----------------------------------------------------------------------------
// dlsym Interception
// -----------------------------------------------------------------------------

static void* my_dlsym(void* handle, const char* symbol) {
    EnsureInit();
    if (!symbol) return real_dlsym(handle, symbol);

    struct HookEntry { const char* name; void* fn; };
    static const HookEntry kHooks[] = {
        { "glActiveTexture", (void*)&my_glActiveTexture },
        { "glActiveTextureARB", (void*)&my_glActiveTexture },
        { "glBindTexture", (void*)&my_glBindTexture },
        { "glDeleteTextures", (void*)&my_glDeleteTextures },
        { "glTexImage2D", (void*)&my_glTexImage2D },
        { "glTexSubImage2D", (void*)&my_glTexSubImage2D },
        { "glCompressedTexImage2D", (void*)&my_glCompressedTexImage2D },
        { "glCompressedTexImage2DARB", (void*)&my_glCompressedTexImage2D },
        { "glCompressedTexSubImage2D", (void*)&my_glCompressedTexSubImage2D },
        { "glCompressedTexSubImage2DARB", (void*)&my_glCompressedTexSubImage2D },
        { "glCreateShader", (void*)&my_glCreateShader },
        { "glCreateShaderObjectARB", (void*)&my_glCreateShader },
        { "glShaderSource", (void*)&my_glShaderSource },
        { "glShaderSourceARB", (void*)&my_glShaderSource },
        { "glDeleteShader", (void*)&my_glDeleteShader },
        { "glCreateProgram", (void*)&my_glCreateProgram },
        { "glCreateProgramObjectARB", (void*)&my_glCreateProgram },
        { "glAttachShader", (void*)&my_glAttachShader },
        { "glAttachObjectARB", (void*)&my_glAttachShader },
        { "glLinkProgram", (void*)&my_glLinkProgram },
        { "glLinkProgramARB", (void*)&my_glLinkProgram },
        { "glDeleteProgram", (void*)&my_glDeleteProgram },
        { "glUseProgram", (void*)&my_glUseProgram },
        { "glUseProgramObjectARB", (void*)&my_glUseProgram },
        { "glGetUniformLocation", (void*)&my_glGetUniformLocation },
        { "glGetUniformLocationARB", (void*)&my_glGetUniformLocation },
        { "glGetAttribLocation", (void*)&my_glGetAttribLocation },
        { "glGetAttribLocationARB", (void*)&my_glGetAttribLocation },
        { "glUniform1i", (void*)&my_glUniform1i },
        { "glUniform1iARB", (void*)&my_glUniform1i },
        { "glUniform1iv", (void*)&my_glUniform1iv },
        { "glUniform1ivARB", (void*)&my_glUniform1iv },
        { "glUniform1f", (void*)&my_glUniform1f },
        { "glUniform1fARB", (void*)&my_glUniform1f },
        { "glUniform1fv", (void*)&my_glUniform1fv },
        { "glUniform1fvARB", (void*)&my_glUniform1fv },
        { "glUniform2fv", (void*)&my_glUniform2fv },
        { "glUniform2fvARB", (void*)&my_glUniform2fv },
        { "glUniform3f", (void*)&my_glUniform3f },
        { "glUniform3fARB", (void*)&my_glUniform3f },
        { "glUniform3fv", (void*)&my_glUniform3fv },
        { "glUniform3fvARB", (void*)&my_glUniform3fv },
        { "glUniform4f", (void*)&my_glUniform4f },
        { "glUniform4fARB", (void*)&my_glUniform4f },
        { "glUniform4fv", (void*)&my_glUniform4fv },
        { "glUniform4fvARB", (void*)&my_glUniform4fv },
        { "glUniformMatrix4fv", (void*)&my_glUniformMatrix4fv },
        { "glUniformMatrix4fvARB", (void*)&my_glUniformMatrix4fv },
        { "glBindBuffer", (void*)&my_glBindBuffer },
        { "glBindBufferARB", (void*)&my_glBindBuffer },
        { "glBufferData", (void*)&my_glBufferData },
        { "glBufferDataARB", (void*)&my_glBufferData },
        { "glBufferSubData", (void*)&my_glBufferSubData },
        { "glBufferSubDataARB", (void*)&my_glBufferSubData },
        { "glMapBuffer", (void*)&my_glMapBuffer },
        { "glMapBufferARB", (void*)&my_glMapBuffer },
        { "glUnmapBuffer", (void*)&my_glUnmapBuffer },
        { "glUnmapBufferARB", (void*)&my_glUnmapBuffer },
        { "glDeleteBuffers", (void*)&my_glDeleteBuffers },
        { "glDeleteBuffersARB", (void*)&my_glDeleteBuffers },
        { "glBindVertexArray", (void*)&my_glBindVertexArray },
        { "glBindVertexArrayAPPLE", (void*)&my_glBindVertexArray },
        { "glVertexAttribPointer", (void*)&my_glVertexAttribPointer },
        { "glVertexAttribPointerARB", (void*)&my_glVertexAttribPointer },
        { "glEnableVertexAttribArray", (void*)&my_glEnableVertexAttribArray },
        { "glEnableVertexAttribArrayARB", (void*)&my_glEnableVertexAttribArray },
        { "glDisableVertexAttribArray", (void*)&my_glDisableVertexAttribArray },
        { "glDisableVertexAttribArrayARB", (void*)&my_glDisableVertexAttribArray },
        { "glBlendFunc", (void*)&my_glBlendFunc },
        { "glBlendFuncSeparate", (void*)&my_glBlendFuncSeparate },
        { "glBlendFuncSeparateEXT", (void*)&my_glBlendFuncSeparate },
        { "glEnable", (void*)&my_glEnable },
        { "glDisable", (void*)&my_glDisable },
        { "glDepthMask", (void*)&my_glDepthMask },
        { "glDepthFunc", (void*)&my_glDepthFunc },
        { "glColorMask", (void*)&my_glColorMask },
        { "glClear", (void*)&my_glClear },
        { "glScissor", (void*)&my_glScissor },
        { "glViewport", (void*)&my_glViewport },
        { "glBindFramebuffer", (void*)&my_glBindFramebuffer },
        { "glBindFramebufferEXT", (void*)&my_glBindFramebuffer },
        { "glFramebufferTexture2D", (void*)&my_glFramebufferTexture2D },
        { "glFramebufferTexture2DEXT", (void*)&my_glFramebufferTexture2D },
        { "glFinish", (void*)&my_glFinish },
        { "glFlush", (void*)&my_glFlush },
        { "glDrawElements", (void*)&my_glDrawElements },
        { "glDrawArrays", (void*)&my_glDrawArrays },
    };

    for (const auto& h : kHooks) {
        if (strcmp(symbol, h.name) == 0) {
            return h.fn;
        }
    }
    return real_dlsym(handle, symbol);
}

DYLD_INTERPOSE(my_dlsym, dlsym)
DYLD_INTERPOSE(my_glDrawElements, glDrawElements)
DYLD_INTERPOSE(my_glDrawArrays, glDrawArrays)
DYLD_INTERPOSE(my_glBindTexture, glBindTexture)
DYLD_INTERPOSE(my_glDeleteTextures, glDeleteTextures)
DYLD_INTERPOSE(my_glTexImage2D, glTexImage2D)
DYLD_INTERPOSE(my_glBlendFunc, glBlendFunc)
DYLD_INTERPOSE(my_glEnable, glEnable)
DYLD_INTERPOSE(my_glDisable, glDisable)
DYLD_INTERPOSE(my_glDepthMask, glDepthMask)
DYLD_INTERPOSE(my_glDepthFunc, glDepthFunc)
DYLD_INTERPOSE(my_glColorMask, glColorMask)
DYLD_INTERPOSE(my_glClear, glClear)
DYLD_INTERPOSE(my_glScissor, glScissor)
DYLD_INTERPOSE(my_glViewport, glViewport)
DYLD_INTERPOSE(my_glFinish, glFinish)
DYLD_INTERPOSE(my_glFlush, glFlush)

} // namespace
