#ifndef GL_SILENCE_DEPRECATION
#define GL_SILENCE_DEPRECATION 1
#endif

#include <OpenGL/OpenGL.h>
#include <OpenGL/gl.h>
#include <OpenGL/glext.h>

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

static constexpr int kDedicatedTexSlots = 10; // GL_TEXTURE6..GL_TEXTURE15 (dedicated, zero restore)
static constexpr int kMaxBatchTexSlots = 14;  // 10 dedicated + 4 borrowed (GL_TEXTURE0/1/2/5)
static constexpr int kBatchTexUnits[kMaxBatchTexSlots] = {
    6, 7, 8, 9, 10, 11, 12, 13, 14, 15,
    0, 1, 2, 5
};
static constexpr int kMaxBatchMatSlots = 16;  // PARAMS + COLOUR_XFORM slots per batch
static bool g_profile_cpu = false;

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
static void (*real_glGenVertexArrays)(GLsizei, GLuint*) = nullptr;
static void (*real_glGenVertexArraysAPPLE)(GLsizei, GLuint*) = nullptr;
static void (*real_glBindVertexArrayAPPLE)(GLuint) = nullptr;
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
        ResolveGLSym(real_glGenVertexArrays, "glGenVertexArrays");
        ResolveGLSym(real_glGenVertexArraysAPPLE, "glGenVertexArraysAPPLE");
        ResolveGLSym(real_glBindVertexArrayAPPLE, "glBindVertexArrayAPPLE");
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
        ResolveGLSym(real_glBlendFuncSeparate, "glBlendFuncSeparate", "glBlendFuncSeparateEXT");

        const char* env_prof = getenv("DST_BATCH_PROFILE");
        if (env_prof && (strcmp(env_prof, "1") == 0 || strcmp(env_prof, "true") == 0)) {
            g_profile_cpu = true;
        }
        RefreshModeFromEnvOrFile();
        InstallFlushBufferHook();
        LogMsg("[DSTBatch] V3-polish Initialized (mode=%s, multi-texture %d-slot + %d-mat batcher + deferred state, profile=%s)",
               ModeName(static_cast<BatchMode>(g_batch_mode.load())), kMaxBatchTexSlots, kMaxBatchMatSlots,
               g_profile_cpu ? "on" : "off");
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
    uint64_t total_gl_draws = 0;
    uint64_t anim_draws_in = 0;
    uint64_t pig_draws_in = 0;
    uint64_t batched_draws_in = 0;
    uint64_t pig_batches_out = 0;
    uint64_t pig_verts_out = 0;
    uint64_t total_batch_tex_slots = 0;
    uint64_t total_batch_mat_slots = 0;
    uint64_t suppressed_gl_calls = 0;
    uint64_t batch_cpu_us = 0;
    uint64_t flush_cpu_us = 0;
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
    GLuint batch_vao = 0;
    void (*batch_bind_vao_fn)(GLuint) = nullptr;
    GLuint batch_vbo = 0;
    GLuint batch_ibo = 0;

    FrameStats stats;

    ThreadGLState() {
        verts.resize(MAX_BATCH_VERTS);
        indices.resize(MAX_BATCH_INDICES);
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
            glBlendFunc(tl.desired_state.blend_srgb, tl.desired_state.blend_drgb);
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
        glDepthMask(tl.desired_state.depth_mask);
        tl.gl_state.has_depth_mask = true;
        tl.gl_state.depth_mask = tl.desired_state.depth_mask;
    }
    if (m & ST_DEPTH_FUNC) {
        glDepthFunc(tl.desired_state.depth_func);
        tl.gl_state.has_depth_func = true;
        tl.gl_state.depth_func = tl.desired_state.depth_func;
    }
    if (m & ST_COLOR_MASK) {
        glColorMask(tl.desired_state.cm_r, tl.desired_state.cm_g,
                    tl.desired_state.cm_b, tl.desired_state.cm_a);
        tl.gl_state.has_color_mask = true;
        tl.gl_state.cm_r = tl.desired_state.cm_r;
        tl.gl_state.cm_g = tl.desired_state.cm_g;
        tl.gl_state.cm_b = tl.desired_state.cm_b;
        tl.gl_state.cm_a = tl.desired_state.cm_a;
    }
    for (int i = 0; i < kNumInlineCaps; ++i) {
        if (m & (ST_CAP_BASE << i)) {
            if (tl.desired_state.caps[i] == 1) glEnable(kInlineCapEnums[i]);
            else glDisable(kInlineCapEnums[i]);
            tl.gl_state.caps[i] = tl.desired_state.caps[i];
        }
    }
    tl.deferred_state_mask = 0;
}

static void EnsureBatchGLResources() {
    if (tl.gl_res_initialized) return;
    tl.gl_res_initialized = true;

    if (tl.batch_vbo == 0) real_glGenBuffers(1, &tl.batch_vbo);
    if (tl.batch_ibo == 0) real_glGenBuffers(1, &tl.batch_ibo);

    const char* ver = reinterpret_cast<const char*>(glGetString(GL_VERSION));
    const bool is_gl2 = (ver != nullptr && ver[0] == '2');

    const char* vao_flavor = "none";
    auto try_create_vao = [&](void (*gen_fn)(GLsizei, GLuint*), void (*bind_fn)(GLuint), const char* flavor) -> bool {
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

    LogMsg("[DSTBatch] GL resources ready (GL_VERSION=%s, batch_vao=%u[%s], upload=stream_orphan)",
           ver ? ver : "null", tl.batch_vao, vao_flavor);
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
    GLuint orig_ibo = tl.bound_ibo;
    GLuint orig_prog = tl.bound_program;

    EnsureBatchGLResources();

    if (tl.batch_vao != 0) {
        tl.batch_bind_vao_fn(tl.batch_vao);
    } else if (orig_vao != 0 && real_glBindVertexArray) {
        real_glBindVertexArray(0);
    }

    // Upload exact batch size via GL_STREAM_DRAW (zero Copy-on-Write in Metal driver)
    real_glBindBuffer(GL_ARRAY_BUFFER, tl.batch_vbo);
    real_glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(n_verts * sizeof(BatchVertex)), tl.verts.data(), GL_STREAM_DRAW);

    real_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, tl.batch_ibo);
    real_glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(n_idx * sizeof(uint16_t)), tl.indices.data(), GL_STREAM_DRAW);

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
            glBindTexture(GL_TEXTURE_2D, desired_tex);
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
                    glBindTexture(GL_TEXTURE_2D, tl.batch_tex_slots[i]);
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
                        glBindTexture(GL_TEXTURE_2D, tl.batch_tex_slots[0]);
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
        glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(n_idx), GL_UNSIGNED_SHORT, nullptr);
    } else {
        real_glEnableVertexAttribArray(0);
        real_glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(BatchVertex), reinterpret_cast<const void*>(0));
        real_glEnableVertexAttribArray(1);
        real_glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(BatchVertex), reinterpret_cast<const void*>(sizeof(float) * 3));
        glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(n_idx), GL_UNSIGNED_SHORT, nullptr);
    }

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
    tl.stats.flush_cpu_us += static_cast<uint64_t>(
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

static inline int ResolveTexSlot(const GLuint draw_tex[3], int os, int max_slots, int local_slot[3], bool& tex_overflow) {
    int slot_idx = local_slot[os];
    if (slot_idx >= 0) return slot_idx;
    const GLuint t = draw_tex[os];
    for (int k = 0; k < tl.batch_tex_count; ++k) {
        if (tl.batch_tex_slots[k] == t) {
            local_slot[os] = k;
            return k;
        }
    }
    if (tl.batch_tex_count < max_slots) {
        slot_idx = tl.batch_tex_count++;
        tl.batch_tex_slots[slot_idx] = t;
        local_slot[os] = slot_idx;
        return slot_idx;
    }
    tex_overflow = true;
    return 0;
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

    ProgramState* ps = FindProgramState(tl.bound_program);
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
    uint64_t flush_us_before = 0;
    if (g_profile_cpu) {
        t0 = std::chrono::steady_clock::now();
        flush_us_before = tl.stats.flush_cpu_us;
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
            for (int k = 0; k < 4; ++k) {
                const size_t byte_off = static_cast<size_t>(sv[k]) * stride;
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
                float out_s = sampler_idx;
                if (use_multi_tex) {
                    const int os = (sampler_idx < 0.5f) ? 0
                                                        : ((triple && sampler_idx >= 1.5f) ? 2 : 1);
                    out_s = static_cast<float>(ResolveTexSlot(draw_tex, os, max_slots, local_slot, tex_overflow));
                    if (tex_overflow) break;
                }

                dst_v[k] = BatchVertex{
                    mw0 * px + mw4 * py + mw12,
                    mw1 * px + mw5 * py + mw13,
                    mw2 * px + mw6 * py + mw14,
                    u, raw_v, out_s, out_m
                };
            }

            if (!tex_overflow) {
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
                for (GLsizei i = 0; i < count; ++i) {
                    const uint32_t src_v = static_cast<uint32_t>(first + i);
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
                    float out_s = sampler_idx;
                    if (use_multi_tex) {
                        const int os = (sampler_idx < 0.5f) ? 0
                                                            : ((triple && sampler_idx >= 1.5f) ? 2 : 1);
                        out_s = static_cast<float>(ResolveTexSlot(draw_tex, os, max_slots, local_slot, tex_overflow));
                        if (tex_overflow) break;
                    }
                    dst_v[i] = BatchVertex{
                        mw0 * px + mw4 * py + mw12,
                        mw1 * px + mw5 * py + mw13,
                        mw2 * px + mw6 * py + mw14,
                        u, raw_v, out_s, out_m
                    };
                }
            } else {
                const float* xf = ps->fastanim_xform;
                const float xf0 = xf[0], xf1 = xf[1], xf2 = xf[2];
                const float xf4 = xf[4], xf5 = xf[5], xf6 = xf[6];
                const float xf12 = xf[12], xf13 = xf[13], xf14 = xf[14];
                for (GLsizei i = 0; i < count; ++i) {
                    const uint32_t src_v = static_cast<uint32_t>(first + i);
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
                    float out_s = sampler_idx;
                    if (use_multi_tex) {
                        const int os = (sampler_idx < 0.5f) ? 0
                                                            : ((triple && sampler_idx >= 1.5f) ? 2 : 1);
                        out_s = static_cast<float>(ResolveTexSlot(draw_tex, os, max_slots, local_slot, tex_overflow));
                        if (tex_overflow) break;
                    }

                    const float bone_idx_f = std::floor((raw_v + 0.5f) * 0.5f);
                    const float v = raw_v - 2.0f * bone_idx_f;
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

                const float sampler_idx = std::floor(raw_u * 0.5f);
                const float u = raw_u - 2.0f * sampler_idx;
                float v = raw_v;

                float out_s = sampler_idx;
                if (use_multi_tex) {
                    const int os = (sampler_idx < 0.5f) ? 0
                                                        : ((triple && sampler_idx >= 1.5f) ? 2 : 1);
                    out_s = static_cast<float>(ResolveTexSlot(draw_tex, os, max_slots, local_slot, tex_overflow));
                    if (tex_overflow) return 0;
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

                    wx = xf0 * lx + xf4 * ly + xf12;
                    wy = xf1 * lx + xf5 * ly + xf13;
                    wz = xf2 * lx + xf6 * ly + xf14;
                } else {
                    wx = mw0 * px + mw4 * py + mw12;
                    wy = mw1 * px + mw5 * py + mw13;
                    wz = mw2 * px + mw6 * py + mw14;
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
        break;
    }

    if (g_profile_cpu) {
        auto t1 = std::chrono::steady_clock::now();
        const uint64_t total_us = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count());
        const uint64_t flush_delta = tl.stats.flush_cpu_us - flush_us_before;
        tl.stats.batch_cpu_us += (total_us > flush_delta) ? (total_us - flush_delta) : 0;
    }

    return true;
}

static void OnEndOfFrame() {
    FlushBatch(FlushReason::EndOfFrame);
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
        const double avg_mat = (tl.stats.pig_batches_out > 0)
                                   ? (static_cast<double>(tl.stats.total_batch_mat_slots) / tl.stats.pig_batches_out)
                                   : 0.0;
        const uint64_t total_cpu_us = tl.stats.flush_cpu_us + (g_profile_cpu ? tl.stats.batch_cpu_us : 0);
        const auto* fr = tl.stats.flush_reasons;
        LogMsg("[DSTBatch] mode=%s | FPS=%.1f | total_draws/f=%.1f | anim_in/f=%.1f "
               "(anim=%.0f, skin=%.0f, bloom=%.0f, bloom_skin=%.0f) | batched_in/f=%.1f -> batches_out/f=%.1f | saved/f=%.1f | avg_tex/b=%.2f | avg_mat/b=%.2f | "
               "suppressed_gl/f=%.1f | batch_cpu_ms/f=%.3f | flush_ms/f=%.3f | avg_verts=%.1f | "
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
               avg_mat,
               tl.stats.suppressed_gl_calls / f,
               (total_cpu_us / 1000.0) / f,
               (tl.stats.flush_cpu_us / 1000.0) / f,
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
        tl.stats.total_batch_mat_slots = 0;
        tl.stats.suppressed_gl_calls = 0;
        tl.stats.batch_cpu_us = 0;
        tl.stats.flush_cpu_us = 0;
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
        if (tl.active_tex_unit >= 6 && tl.active_tex_unit < 16) {
            tl.batch_unit_tex[tl.active_tex_unit - 6] = texture;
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
            for (int u = 0; u < 16; ++u) {
                if (tl.bound_tex_2d[u] == textures[i]) {
                    tl.bound_tex_2d[u] = 0;
                    tl.tex_synced[u] = false;
                }
            }
            for (int s = 0; s < kDedicatedTexSlots; ++s) {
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
    glTexImage2D(target, level, internalformat, width, height, border, format, type, pixels);
}

static void my_glCompressedTexImage2D(GLenum target, GLint level, GLenum internalformat, GLsizei width, GLsizei height, GLint border, GLsizei imageSize, const GLvoid* data) {
    EnsureInit();
    FlushBatch(FlushReason::StateChange);
    if (target == GL_TEXTURE_2D && tl.active_tex_unit >= 0 && tl.active_tex_unit < 16) {
        CheckAndTagPigmanMip(tl.bound_tex_2d[tl.active_tex_unit], width, height, imageSize, data);
    }
    if (real_glCompressedTexImage2D) {
        real_glCompressedTexImage2D(target, level, internalformat, width, height, border, imageSize, data);
    }
}

static void my_glCompressedTexSubImage2D(GLenum target, GLint level, GLint xoffset, GLint yoffset, GLsizei width, GLsizei height, GLenum format, GLsizei imageSize, const GLvoid* data) {
    EnsureInit();
    FlushBatch(FlushReason::StateChange);
    if (target == GL_TEXTURE_2D && xoffset == 0 && yoffset == 0 && tl.active_tex_unit >= 0 && tl.active_tex_unit < 16) {
        CheckAndTagPigmanMip(tl.bound_tex_2d[tl.active_tex_unit], width, height, imageSize, data);
    }
    if (real_glCompressedTexSubImage2D) {
        real_glCompressedTexSubImage2D(target, level, xoffset, yoffset, width, height, format, imageSize, data);
    }
}

static void my_glTexSubImage2D(GLenum target, GLint level, GLint xoffset, GLint yoffset, GLsizei width, GLsizei height, GLenum format, GLenum type, const GLvoid* pixels) {
    EnsureInit();
    FlushBatch(FlushReason::StateChange);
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
    }
}

static void my_glDeleteProgram(GLuint program) {
    EnsureInit();
    FlushBatch(FlushReason::StateChange);
    if (tl.batch_ps && tl.batch_ps->orig_prog == program) {
        tl.batch_ps = nullptr;
        tl.batch_key_version = 0;
    }
    if (tl.bound_program == program) {
        tl.bound_program = 0;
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

static void my_glUseProgram(GLuint program) {
    EnsureInit();
    if (tl.prog_synced && tl.bound_program == program) {
        tl.stats.suppressed_gl_calls++;
        return;
    }
    tl.bound_program = program;
    tl.prog_synced = true;
    if (!tl.batch_active) {
        SyncProgramToGL();
    }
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
                ++ps->batch_key_version;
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

static void my_glUniform1i(GLint location, GLint v0) {
    EnsureInit();
    if (DeferUniformInt(location, 1, &v0)) return;
    SyncProgramToGL();
    real_glUniform1i(location, v0);
}

static void my_glUniform1iv(GLint location, GLsizei count, const GLint* value) {
    EnsureInit();
    if (DeferUniformInt(location, count, value)) return;
    SyncProgramToGL();
    real_glUniform1iv(location, count, value);
}

static void my_glUniform1f(GLint location, GLfloat v0) {
    EnsureInit();
    SyncProgramToGL();
    if (real_glUniform1f) real_glUniform1f(location, v0);
}

static void my_glUniform1fv(GLint location, GLsizei count, const GLfloat* value) {
    EnsureInit();
    SyncProgramToGL();
    if (real_glUniform1fv) real_glUniform1fv(location, count, value);
}

static void my_glUniform2fv(GLint location, GLsizei count, const GLfloat* value) {
    EnsureInit();
    SyncProgramToGL();
    if (real_glUniform2fv) real_glUniform2fv(location, count, value);
}

static void my_glUniform3f(GLint location, GLfloat v0, GLfloat v1, GLfloat v2) {
    EnsureInit();
    float arr[3] = {v0, v1, v2};
    if (DeferUniformFloat(location, 3, 1, arr)) return;
    SyncProgramToGL();
    if (real_glUniform3f) real_glUniform3f(location, v0, v1, v2);
}

static void my_glUniform3fv(GLint location, GLsizei count, const GLfloat* value) {
    EnsureInit();
    if (DeferUniformFloat(location, 3, count, value)) return;
    SyncProgramToGL();
    real_glUniform3fv(location, count, value);
}

static void my_glUniform4f(GLint location, GLfloat v0, GLfloat v1, GLfloat v2, GLfloat v3) {
    EnsureInit();
    float arr[4] = {v0, v1, v2, v3};
    if (DeferUniformFloat(location, 4, 1, arr)) return;
    SyncProgramToGL();
    if (real_glUniform4f) real_glUniform4f(location, v0, v1, v2, v3);
}

static void my_glUniform4fv(GLint location, GLsizei count, const GLfloat* value) {
    EnsureInit();
    if (DeferUniformFloat(location, 4, count, value)) return;
    SyncProgramToGL();
    real_glUniform4fv(location, count, value);
}

static void my_glUniformMatrix4fv(GLint location, GLsizei count, GLboolean transpose, const GLfloat* value) {
    EnsureInit();
    ProgramState* ps = FindProgramState(tl.bound_program);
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
        glBlendFunc(sfactor, dfactor);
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

static void my_glBlendFuncSeparate(GLenum sfactorRGB, GLenum dfactorRGB, GLenum sfactorAlpha, GLenum dfactorAlpha) {
    EnsureInit();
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
            if (val == 1) glEnable(cap);
            else glDisable(cap);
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
    if (want) glEnable(cap);
    else glDisable(cap);
}

static void my_glEnable(GLenum cap) {
    EnsureInit();
    SetInlineCap(cap, 1);
}

static void my_glDisable(GLenum cap) {
    EnsureInit();
    SetInlineCap(cap, 0);
}

static void my_glDepthMask(GLboolean flag) {
    EnsureInit();
    if (tl.desired_state.has_depth_mask && tl.desired_state.depth_mask == flag) {
        tl.stats.suppressed_gl_calls++;
        return;
    }
    tl.desired_state.has_depth_mask = true;
    tl.desired_state.depth_mask = flag;

    if (!tl.batch_active) {
        tl.gl_state.has_depth_mask = true;
        tl.gl_state.depth_mask = flag;
        glDepthMask(flag);
        return;
    }

    if (tl.gl_state.has_depth_mask && tl.gl_state.depth_mask == flag) {
        tl.deferred_state_mask &= ~ST_DEPTH_MASK;
    } else {
        tl.deferred_state_mask |= ST_DEPTH_MASK;
    }
}

static void my_glDepthFunc(GLenum func) {
    EnsureInit();
    if (tl.desired_state.has_depth_func && tl.desired_state.depth_func == func) {
        tl.stats.suppressed_gl_calls++;
        return;
    }
    tl.desired_state.has_depth_func = true;
    tl.desired_state.depth_func = func;

    if (!tl.batch_active) {
        tl.gl_state.has_depth_func = true;
        tl.gl_state.depth_func = func;
        glDepthFunc(func);
        return;
    }

    if (tl.gl_state.has_depth_func && tl.gl_state.depth_func == func) {
        tl.deferred_state_mask &= ~ST_DEPTH_FUNC;
    } else {
        tl.deferred_state_mask |= ST_DEPTH_FUNC;
    }
}

static void my_glColorMask(GLboolean r, GLboolean g, GLboolean b, GLboolean a) {
    EnsureInit();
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
        glColorMask(r, g, b, a);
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
