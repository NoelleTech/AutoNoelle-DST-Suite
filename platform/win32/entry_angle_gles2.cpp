#ifdef _WIN32

#include "../gl_api.h"
#include "../host.h"
#include "../../patch/registry.h"
#include "../../patch/fps_unlock/fps_unlock_patch.h"
#include "pe_iat_util.h"

#include <atomic>
#include <cstring>
#include <cwchar>
#include <mutex>
#include <type_traits>

#if defined(_MSC_VER) && defined(_M_IX86)
    #define DST_X86_STDCALL_ALIAS(sym) __pragma(comment(linker, "/ALTERNATENAME:_" #sym "=" __FUNCDNAME__))
#else
    #define DST_X86_STDCALL_ALIAS(sym)
#endif

namespace dst::gl {

// GL 1.2+ / ES 2.0 / ARB / EXT function pointers (45)
PFN_glMapBuffer real_glMapBuffer = nullptr;
PFN_glUnmapBuffer real_glUnmapBuffer = nullptr;
PFN_glBindBuffer real_glBindBuffer = nullptr;
PFN_glBufferData real_glBufferData = nullptr;
PFN_glBufferSubData real_glBufferSubData = nullptr;
PFN_glGenBuffers real_glGenBuffers = nullptr;
PFN_glDeleteBuffers real_glDeleteBuffers = nullptr;
PFN_glVertexAttribPointer real_glVertexAttribPointer = nullptr;
PFN_glEnableVertexAttribArray real_glEnableVertexAttribArray = nullptr;
PFN_glDisableVertexAttribArray real_glDisableVertexAttribArray = nullptr;
PFN_glBindVertexArray real_glBindVertexArray = nullptr;
PFN_glGenVertexArrays real_glGenVertexArrays = nullptr;
PFN_glDeleteVertexArrays real_glDeleteVertexArrays = nullptr;
PFN_glGenVertexArraysAPPLE real_glGenVertexArraysAPPLE = nullptr;
PFN_glBindVertexArrayAPPLE real_glBindVertexArrayAPPLE = nullptr;
PFN_glUseProgram real_glUseProgram = nullptr;
PFN_glCreateShader real_glCreateShader = nullptr;
PFN_glShaderSource real_glShaderSource = nullptr;
PFN_glCompileShader real_glCompileShader = nullptr;
PFN_glGetShaderiv real_glGetShaderiv = nullptr;
PFN_glGetShaderInfoLog real_glGetShaderInfoLog = nullptr;
PFN_glCreateProgram real_glCreateProgram = nullptr;
PFN_glAttachShader real_glAttachShader = nullptr;
PFN_glLinkProgram real_glLinkProgram = nullptr;
PFN_glGetProgramiv real_glGetProgramiv = nullptr;
PFN_glGetProgramInfoLog real_glGetProgramInfoLog = nullptr;
PFN_glDeleteProgram real_glDeleteProgram = nullptr;
PFN_glDeleteShader real_glDeleteShader = nullptr;
PFN_glBindAttribLocation real_glBindAttribLocation = nullptr;
PFN_glGetUniformLocation real_glGetUniformLocation = nullptr;
PFN_glGetAttribLocation real_glGetAttribLocation = nullptr;
PFN_glUniform1i real_glUniform1i = nullptr;
PFN_glUniform1iv real_glUniform1iv = nullptr;
PFN_glUniform1f real_glUniform1f = nullptr;
PFN_glUniform1fv real_glUniform1fv = nullptr;
PFN_glUniform2fv real_glUniform2fv = nullptr;
PFN_glUniform3f real_glUniform3f = nullptr;
PFN_glUniform3fv real_glUniform3fv = nullptr;
PFN_glUniform4f real_glUniform4f = nullptr;
PFN_glUniform4fv real_glUniform4fv = nullptr;
PFN_glUniformMatrix4fv real_glUniformMatrix4fv = nullptr;
PFN_glActiveTexture real_glActiveTexture = nullptr;
PFN_glCompressedTexImage2D real_glCompressedTexImage2D = nullptr;
PFN_glCompressedTexSubImage2D real_glCompressedTexSubImage2D = nullptr;
PFN_glBindFramebuffer real_glBindFramebuffer = nullptr;
PFN_glGenFramebuffers real_glGenFramebuffers = nullptr;
PFN_glDeleteFramebuffers real_glDeleteFramebuffers = nullptr;
PFN_glFramebufferTexture2D real_glFramebufferTexture2D = nullptr;
PFN_glCheckFramebufferStatus real_glCheckFramebufferStatus = nullptr;
PFN_glGenerateMipmap real_glGenerateMipmap = nullptr;
PFN_glBlendFuncSeparate real_glBlendFuncSeparate = nullptr;
PFN_glMapBufferRange real_glMapBufferRange = nullptr;
PFN_glGenSamplers real_glGenSamplers = nullptr;
PFN_glDeleteSamplers real_glDeleteSamplers = nullptr;
PFN_glBindSampler real_glBindSampler = nullptr;
PFN_glSamplerParameteri real_glSamplerParameteri = nullptr;
PFN_glCompressedTexImage3D real_glCompressedTexImage3D = nullptr;
PFN_glCompressedTexSubImage3D real_glCompressedTexSubImage3D = nullptr;
PFN_glVertexAttribDivisor real_glVertexAttribDivisor = nullptr;
PFN_glMultiDrawArraysIndirectEXT real_glMultiDrawArraysIndirectEXT = nullptr;
PFN_glMultiDrawArraysANGLE real_glMultiDrawArraysANGLE = nullptr;
PFN_glMultiDrawArraysInstancedBaseInstanceANGLE real_glMultiDrawArraysInstancedBaseInstanceANGLE = nullptr;
PFN_glCopyBufferSubData real_glCopyBufferSubData = nullptr;

// GL 1.1 / ES 2.0 core function pointers (18)
PFN_glBindTexture real_glBindTexture = nullptr;
PFN_glDeleteTextures real_glDeleteTextures = nullptr;
PFN_glTexImage2D real_glTexImage2D = nullptr;
PFN_glTexSubImage2D real_glTexSubImage2D = nullptr;
PFN_glBlendFunc real_glBlendFunc = nullptr;
PFN_glEnable real_glEnable = nullptr;
PFN_glDisable real_glDisable = nullptr;
PFN_glDepthMask real_glDepthMask = nullptr;
PFN_glDepthFunc real_glDepthFunc = nullptr;
PFN_glColorMask real_glColorMask = nullptr;
PFN_glClear real_glClear = nullptr;
PFN_glScissor real_glScissor = nullptr;
PFN_glViewport real_glViewport = nullptr;
PFN_glFinish real_glFinish = nullptr;
PFN_glFlush real_glFlush = nullptr;
PFN_glDrawElements real_glDrawElements = nullptr;
PFN_glDrawArrays real_glDrawArrays = nullptr;
PFN_glGetString real_glGetString = nullptr;
PFN_glGetIntegerv real_glGetIntegerv = nullptr;
PFN_glGenTextures real_glGenTextures = nullptr;
PFN_glTexParameteri real_glTexParameteri = nullptr;
PFN_glGetTexParameteriv real_glGetTexParameteriv = nullptr;
PFN_glGetError real_glGetError = nullptr;
PFN_glGetFloatv real_glGetFloatv = nullptr;
PFN_glGetBooleanv real_glGetBooleanv = nullptr;
PFN_glIsEnabled real_glIsEnabled = nullptr;
PFN_glClearColor real_glClearColor = nullptr;

} // namespace dst::gl

namespace {

HINSTANCE g_self_module = nullptr;
HMODULE g_real_gles = nullptr;
std::mutex g_load_mutex;
std::atomic<bool> g_gles_loaded{false};
std::atomic<uint32_t> g_gles_backend_gen{1};

void ResolveGlesFunctionsLocked(HMODULE mod) {
    if (!mod) return;

    auto resolve = [&](auto& out, const char* name) {
        out = reinterpret_cast<std::remove_reference_t<decltype(out)>>(
            reinterpret_cast<void*>(GetProcAddress(mod, name)));
    };
    auto resolve_fallback = [&](auto& out, const char* primary, const char* fallback) {
        resolve(out, primary);
        if (!out && fallback) {
            resolve(out, fallback);
        }
    };

    using namespace dst::gl;
    resolve_fallback(real_glMapBuffer, "glMapBufferOES", "glMapBuffer");
    resolve_fallback(real_glUnmapBuffer, "glUnmapBufferOES", "glUnmapBuffer");
    resolve(real_glBindBuffer, "glBindBuffer");
    resolve(real_glBufferData, "glBufferData");
    resolve(real_glBufferSubData, "glBufferSubData");
    resolve(real_glGenBuffers, "glGenBuffers");
    resolve(real_glDeleteBuffers, "glDeleteBuffers");
    resolve(real_glVertexAttribPointer, "glVertexAttribPointer");
    resolve(real_glEnableVertexAttribArray, "glEnableVertexAttribArray");
    resolve(real_glDisableVertexAttribArray, "glDisableVertexAttribArray");
    resolve_fallback(real_glBindVertexArray, "glBindVertexArrayOES", "glBindVertexArray");
    resolve_fallback(real_glGenVertexArrays, "glGenVertexArraysOES", "glGenVertexArrays");
    resolve_fallback(real_glDeleteVertexArrays, "glDeleteVertexArraysOES", "glDeleteVertexArrays");
    resolve(real_glUseProgram, "glUseProgram");
    resolve(real_glCreateShader, "glCreateShader");
    resolve(real_glShaderSource, "glShaderSource");
    resolve(real_glCompileShader, "glCompileShader");
    resolve(real_glGetShaderiv, "glGetShaderiv");
    resolve(real_glGetShaderInfoLog, "glGetShaderInfoLog");
    resolve(real_glCreateProgram, "glCreateProgram");
    resolve(real_glAttachShader, "glAttachShader");
    resolve(real_glLinkProgram, "glLinkProgram");
    resolve(real_glGetProgramiv, "glGetProgramiv");
    resolve(real_glGetProgramInfoLog, "glGetProgramInfoLog");
    resolve(real_glDeleteProgram, "glDeleteProgram");
    resolve(real_glDeleteShader, "glDeleteShader");
    resolve(real_glBindAttribLocation, "glBindAttribLocation");
    resolve(real_glGetUniformLocation, "glGetUniformLocation");
    resolve(real_glGetAttribLocation, "glGetAttribLocation");
    resolve(real_glUniform1i, "glUniform1i");
    resolve(real_glUniform1iv, "glUniform1iv");
    resolve(real_glUniform1f, "glUniform1f");
    resolve(real_glUniform1fv, "glUniform1fv");
    resolve(real_glUniform2fv, "glUniform2fv");
    resolve(real_glUniform3f, "glUniform3f");
    resolve(real_glUniform3fv, "glUniform3fv");
    resolve(real_glUniform4f, "glUniform4f");
    resolve(real_glUniform4fv, "glUniform4fv");
    resolve(real_glUniformMatrix4fv, "glUniformMatrix4fv");
    resolve(real_glActiveTexture, "glActiveTexture");
    resolve(real_glCompressedTexImage2D, "glCompressedTexImage2D");
    resolve(real_glCompressedTexSubImage2D, "glCompressedTexSubImage2D");
    resolve(real_glBindFramebuffer, "glBindFramebuffer");
    resolve(real_glGenFramebuffers, "glGenFramebuffers");
    resolve(real_glDeleteFramebuffers, "glDeleteFramebuffers");
    resolve(real_glFramebufferTexture2D, "glFramebufferTexture2D");
    resolve(real_glCheckFramebufferStatus, "glCheckFramebufferStatus");
    resolve(real_glGenerateMipmap, "glGenerateMipmap");
    resolve(real_glBlendFuncSeparate, "glBlendFuncSeparate");
    resolve_fallback(real_glMapBufferRange, "glMapBufferRange", "glMapBufferRangeEXT");
    resolve(real_glGenSamplers, "glGenSamplers");
    resolve(real_glDeleteSamplers, "glDeleteSamplers");
    resolve(real_glBindSampler, "glBindSampler");
    resolve(real_glSamplerParameteri, "glSamplerParameteri");
    resolve_fallback(real_glCompressedTexImage3D, "glCompressedTexImage3D", "glCompressedTexImage3DOES");
    resolve_fallback(real_glCompressedTexSubImage3D, "glCompressedTexSubImage3D", "glCompressedTexSubImage3DOES");
    resolve_fallback(real_glVertexAttribDivisor, "glVertexAttribDivisor", "glVertexAttribDivisorEXT");
    if (!real_glVertexAttribDivisor) resolve(real_glVertexAttribDivisor, "glVertexAttribDivisorANGLE");
    resolve_fallback(real_glMultiDrawArraysIndirectEXT, "glMultiDrawArraysIndirectEXT", "glMultiDrawArraysIndirect");
    resolve_fallback(real_glMultiDrawArraysANGLE, "glMultiDrawArraysANGLE", "glMultiDrawArraysEXT");
    resolve(real_glMultiDrawArraysInstancedBaseInstanceANGLE, "glMultiDrawArraysInstancedBaseInstanceANGLE");
    resolve(real_glCopyBufferSubData, "glCopyBufferSubData");

    resolve(real_glBindTexture, "glBindTexture");
    resolve(real_glDeleteTextures, "glDeleteTextures");
    resolve(real_glTexImage2D, "glTexImage2D");
    resolve(real_glTexSubImage2D, "glTexSubImage2D");
    resolve(real_glBlendFunc, "glBlendFunc");
    resolve(real_glEnable, "glEnable");
    resolve(real_glDisable, "glDisable");
    resolve(real_glDepthMask, "glDepthMask");
    resolve(real_glDepthFunc, "glDepthFunc");
    resolve(real_glColorMask, "glColorMask");
    resolve(real_glClear, "glClear");
    resolve(real_glScissor, "glScissor");
    resolve(real_glViewport, "glViewport");
    resolve(real_glFinish, "glFinish");
    resolve(real_glFlush, "glFlush");
    resolve(real_glDrawElements, "glDrawElements");
    resolve(real_glDrawArrays, "glDrawArrays");
    resolve(real_glGetString, "glGetString");
    resolve(real_glGetIntegerv, "glGetIntegerv");
    resolve(real_glGenTextures, "glGenTextures");
    resolve(real_glTexParameteri, "glTexParameteri");
    resolve(real_glGetTexParameteriv, "glGetTexParameteriv");
    resolve(real_glGetError, "glGetError");
    resolve(real_glGetFloatv, "glGetFloatv");
    resolve(real_glGetBooleanv, "glGetBooleanv");
    resolve(real_glIsEnabled, "glIsEnabled");
    resolve(real_glClearColor, "glClearColor");
}

void LoadRealGles() {
    if (g_gles_loaded.load(std::memory_order_acquire)) return;
    std::lock_guard<std::mutex> lk(g_load_mutex);
    if (g_gles_loaded.load(std::memory_order_relaxed)) return;

    g_real_gles = GetModuleHandleW(L"libGLESv2_orig.dll");
    if (!g_real_gles) {
        HMODULE self = g_self_module;
        if (!self) {
            GetModuleHandleExW(
                GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                reinterpret_cast<LPCWSTR>(&LoadRealGles),
                &self);
        }
        wchar_t path[MAX_PATH * 2] = {};
        DWORD len = GetModuleFileNameW(self, path, static_cast<DWORD>((sizeof(path) / sizeof(path[0])) - 32));
        if (len > 0) {
            wchar_t* slash = std::wcsrchr(path, L'\\');
            if (!slash) slash = std::wcsrchr(path, L'/');
            if (slash) {
                std::wcscpy(slash + 1, L"libGLESv2_orig.dll");
                g_real_gles = LoadLibraryW(path);
            }
        }
    }
    if (!g_real_gles) {
        g_real_gles = LoadLibraryW(L"libGLESv2_orig.dll");
    }
    if (!g_real_gles) return;

    ResolveGlesFunctionsLocked(g_real_gles);
    g_gles_loaded.store(true, std::memory_order_release);
}

inline void EnsureReadyFast() {
    if (!g_gles_loaded.load(std::memory_order_acquire)) {
        dst::host::EnsureInit();
    }
}

FARPROC GetRealGlesSym(const char* name) {
    LoadRealGles();
    return g_real_gles ? GetProcAddress(g_real_gles, name) : nullptr;
}

} // namespace

namespace dst::gl {

void EnsureContextFunctionsLoaded() {
    LoadRealGles();
}

} // namespace dst::gl

namespace dst::host {

void PlatformInit() {
    LoadRealGles();
}

} // namespace dst::host

extern "C" {

BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID /*reserved*/) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self_module = hinst;
    }
    return TRUE;
}

// -----------------------------------------------------------------------------
// Internal Bridge Entry Points Called by libEGL.dll Proxy
// -----------------------------------------------------------------------------

void APIENTRY dst_angle_ensure_init() {
    DST_X86_STDCALL_ALIAS(dst_angle_ensure_init);
    dst::host::EnsureInit();
    LoadRealGles();
}

void APIENTRY dst_angle_on_swap_buffers() {
    DST_X86_STDCALL_ALIAS(dst_angle_on_swap_buffers);
    dst::host::EnsureInit();
    dst::patches::OnEndOfFrame();
}

void APIENTRY dst_angle_on_context_reset() {
    DST_X86_STDCALL_ALIAS(dst_angle_on_context_reset);
    if (g_gles_loaded.load(std::memory_order_acquire)) {
        dst::patches::OnContextReset();
    }
}

void* APIENTRY dst_angle_lookup_proc(const char* name) {
    DST_X86_STDCALL_ALIAS(dst_angle_lookup_proc);
    dst::host::EnsureInit();
    return dst::patches::LookupHookedGLProc(name);
}

int APIENTRY dst_angle_get_desired_swap_interval() {
    DST_X86_STDCALL_ALIAS(dst_angle_get_desired_swap_interval);
    return dst::fps::GetDesiredSwapInterval();
}

void APIENTRY dst_angle_switch_backend(HMODULE backend_gles, int egl_rebound_count) {
    DST_X86_STDCALL_ALIAS(dst_angle_switch_backend);
    HMODULE self = g_self_module;
    if (!self) {
        GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&dst_angle_switch_backend),
            &self);
    }
    if (!backend_gles || backend_gles == self) {
        return;
    }

    {
        std::lock_guard<std::mutex> lk(g_load_mutex);
        g_real_gles = backend_gles;
        ResolveGlesFunctionsLocked(backend_gles);
        g_gles_backend_gen.fetch_add(1u, std::memory_order_acq_rel);
        g_gles_loaded.store(true, std::memory_order_release);
    }

    int gles_rebound = 0;
    if (HMODULE exe_mod = GetModuleHandleW(nullptr)) {
        dst::win32::ForEachIatEntry(exe_mod, "libGLESv2.dll", self, [&](const char* name, void** slot) {
            // Only re-patch functions we hook; unhooked GLES2 imports stay pointed directly
            // at the sideloaded ds_GLESv2.dll (never falling back to libGLESv2_orig.dll).
            if (void* hooked = dst::patches::LookupHookedGLProc(name)) {
                if (dst::win32::WriteIatSlot(slot, hooked)) {
                    ++gles_rebound;
                }
            }
        });
    }

    dst::host::LogMsg(
        "[DSTAngle] Attached to sideloaded ANGLE backend (ds_GLESv2=%p, rebound %d EGL + %d GLES2 IAT slots)",
        reinterpret_cast<void*>(backend_gles),
        egl_rebound_count,
        gles_rebound);
}

// -----------------------------------------------------------------------------
// Hooked OpenGL ES 2.0 Entry Points (49)
// -----------------------------------------------------------------------------

#define GLES_PROXY_VOID(name, params, args) \
    void APIENTRY proxy_##name params { \
        DST_X86_STDCALL_ALIAS(proxy_##name); \
        EnsureReadyFast(); \
        dst::patches::Hook_##name args; \
    }

#define GLES_PROXY_RET(ret_type, name, params, args) \
    ret_type APIENTRY proxy_##name params { \
        DST_X86_STDCALL_ALIAS(proxy_##name); \
        EnsureReadyFast(); \
        return dst::patches::Hook_##name args; \
    }

GLES_PROXY_VOID(glActiveTexture, (GLenum texture), (texture))
GLES_PROXY_VOID(glAttachShader, (GLuint program, GLuint shader), (program, shader))
GLES_PROXY_VOID(glBindBuffer, (GLenum target, GLuint buffer), (target, buffer))
GLES_PROXY_VOID(glBindFramebuffer, (GLenum target, GLuint framebuffer), (target, framebuffer))
GLES_PROXY_VOID(glBindTexture, (GLenum target, GLuint texture), (target, texture))
GLES_PROXY_VOID(glBlendFunc, (GLenum sfactor, GLenum dfactor), (sfactor, dfactor))
GLES_PROXY_VOID(glBlendFuncSeparate, (GLenum sfactorRGB, GLenum dfactorRGB, GLenum sfactorAlpha, GLenum dfactorAlpha), (sfactorRGB, dfactorRGB, sfactorAlpha, dfactorAlpha))
GLES_PROXY_VOID(glBufferData, (GLenum target, GLsizeiptr size, const GLvoid* data, GLenum usage), (target, size, data, usage))
GLES_PROXY_VOID(glBufferSubData, (GLenum target, GLintptr offset, GLsizeiptr size, const GLvoid* data), (target, offset, size, data))
GLES_PROXY_VOID(glClear, (GLbitfield mask), (mask))
GLES_PROXY_VOID(glColorMask, (GLboolean r, GLboolean g, GLboolean b, GLboolean a), (r, g, b, a))
GLES_PROXY_VOID(glCompressedTexImage2D, (GLenum target, GLint level, GLenum internalformat, GLsizei width, GLsizei height, GLint border, GLsizei imageSize, const GLvoid* data), (target, level, internalformat, width, height, border, imageSize, data))
GLES_PROXY_VOID(glCompressedTexSubImage2D, (GLenum target, GLint level, GLint xoffset, GLint yoffset, GLsizei width, GLsizei height, GLenum format, GLsizei imageSize, const GLvoid* data), (target, level, xoffset, yoffset, width, height, format, imageSize, data))
GLES_PROXY_RET(GLuint, glCreateProgram, (void), ())
GLES_PROXY_RET(GLuint, glCreateShader, (GLenum shaderType), (shaderType))
GLES_PROXY_VOID(glDeleteBuffers, (GLsizei n, const GLuint* buffers), (n, buffers))
GLES_PROXY_VOID(glDeleteProgram, (GLuint program), (program))
GLES_PROXY_VOID(glDeleteShader, (GLuint shader), (shader))
GLES_PROXY_VOID(glDeleteTextures, (GLsizei n, const GLuint* textures), (n, textures))
GLES_PROXY_VOID(glDepthFunc, (GLenum func), (func))
GLES_PROXY_VOID(glDepthMask, (GLboolean flag), (flag))
GLES_PROXY_VOID(glDisable, (GLenum cap), (cap))
GLES_PROXY_VOID(glDisableVertexAttribArray, (GLuint index), (index))
GLES_PROXY_VOID(glDrawArrays, (GLenum mode, GLint first, GLsizei count), (mode, first, count))
GLES_PROXY_VOID(glDrawElements, (GLenum mode, GLsizei count, GLenum type, const GLvoid* indices), (mode, count, type, indices))
GLES_PROXY_VOID(glEnable, (GLenum cap), (cap))
GLES_PROXY_VOID(glEnableVertexAttribArray, (GLuint index), (index))
GLES_PROXY_VOID(glFinish, (void), ())
GLES_PROXY_VOID(glFlush, (void), ())
GLES_PROXY_VOID(glFramebufferTexture2D, (GLenum target, GLenum attachment, GLenum textarget, GLuint texture, GLint level), (target, attachment, textarget, texture, level))
GLES_PROXY_RET(GLint, glGetAttribLocation, (GLuint program, const GLchar* name), (program, name))
GLES_PROXY_RET(GLint, glGetUniformLocation, (GLuint program, const GLchar* name), (program, name))
GLES_PROXY_VOID(glLinkProgram, (GLuint program), (program))
GLES_PROXY_VOID(glScissor, (GLint x, GLint y, GLsizei width, GLsizei height), (x, y, width, height))
GLES_PROXY_VOID(glShaderSource, (GLuint shader, GLsizei count, const GLchar* const* string, const GLint* length), (shader, count, string, length))
GLES_PROXY_VOID(glTexImage2D, (GLenum target, GLint level, GLint internalformat, GLsizei width, GLsizei height, GLint border, GLenum format, GLenum type, const GLvoid* pixels), (target, level, internalformat, width, height, border, format, type, pixels))
GLES_PROXY_VOID(glTexSubImage2D, (GLenum target, GLint level, GLint xoffset, GLint yoffset, GLsizei width, GLsizei height, GLenum format, GLenum type, const GLvoid* pixels), (target, level, xoffset, yoffset, width, height, format, type, pixels))
GLES_PROXY_VOID(glUniform1f, (GLint location, GLfloat v0), (location, v0))
GLES_PROXY_VOID(glUniform1fv, (GLint location, GLsizei count, const GLfloat* value), (location, count, value))
GLES_PROXY_VOID(glUniform1i, (GLint location, GLint v0), (location, v0))
GLES_PROXY_VOID(glUniform1iv, (GLint location, GLsizei count, const GLint* value), (location, count, value))
GLES_PROXY_VOID(glUniform2fv, (GLint location, GLsizei count, const GLfloat* value), (location, count, value))
GLES_PROXY_VOID(glUniform3f, (GLint location, GLfloat v0, GLfloat v1, GLfloat v2), (location, v0, v1, v2))
GLES_PROXY_VOID(glUniform3fv, (GLint location, GLsizei count, const GLfloat* value), (location, count, value))
GLES_PROXY_VOID(glUniform4f, (GLint location, GLfloat v0, GLfloat v1, GLfloat v2, GLfloat v3), (location, v0, v1, v2, v3))
GLES_PROXY_VOID(glUniform4fv, (GLint location, GLsizei count, const GLfloat* value), (location, count, value))
GLES_PROXY_VOID(glUniformMatrix4fv, (GLint location, GLsizei count, GLboolean transpose, const GLfloat* value), (location, count, transpose, value))
GLES_PROXY_VOID(glUseProgram, (GLuint program), (program))
GLES_PROXY_VOID(glVertexAttribPointer, (GLuint index, GLint size, GLenum type, GLboolean normalized, GLsizei stride, const GLvoid* pointer), (index, size, type, normalized, stride, pointer))
GLES_PROXY_VOID(glViewport, (GLint x, GLint y, GLsizei width, GLsizei height), (x, y, width, height))

#undef GLES_PROXY_VOID
#undef GLES_PROXY_RET

// -----------------------------------------------------------------------------
// Non-forwarded GLES2 / ANGLE / EXT / NV / OES Wrappers (121)
// Real code exports (not PE forwarder strings) so DontStarveLuaJit2's
// module_enumerate_exports sees every ordinal export when rebinding IAT.
// -----------------------------------------------------------------------------

#define GLES_FWD_VOID(name, params, args) \
    void APIENTRY fwd_##name params { \
        DST_X86_STDCALL_ALIAS(fwd_##name); \
        using Fn = void (APIENTRY*) params; \
        static std::atomic<uint32_t> cached_gen{0}; \
        static std::atomic<Fn> cached_fn{nullptr}; \
        const uint32_t cur_gen = g_gles_backend_gen.load(std::memory_order_acquire); \
        Fn fn = (cached_gen.load(std::memory_order_acquire) == cur_gen) \
                    ? cached_fn.load(std::memory_order_acquire) \
                    : nullptr; \
        if (!fn) { \
            fn = reinterpret_cast<Fn>(reinterpret_cast<void*>(GetRealGlesSym(#name))); \
            if (fn) { \
                cached_fn.store(fn, std::memory_order_release); \
                cached_gen.store(cur_gen, std::memory_order_release); \
            } \
        } \
        if (fn) fn args; \
    }

#define GLES_FWD_RET(ret_type, name, params, args, fallback_ret) \
    ret_type APIENTRY fwd_##name params { \
        DST_X86_STDCALL_ALIAS(fwd_##name); \
        using Fn = ret_type (APIENTRY*) params; \
        static std::atomic<uint32_t> cached_gen{0}; \
        static std::atomic<Fn> cached_fn{nullptr}; \
        const uint32_t cur_gen = g_gles_backend_gen.load(std::memory_order_acquire); \
        Fn fn = (cached_gen.load(std::memory_order_acquire) == cur_gen) \
                    ? cached_fn.load(std::memory_order_acquire) \
                    : nullptr; \
        if (!fn) { \
            fn = reinterpret_cast<Fn>(reinterpret_cast<void*>(GetRealGlesSym(#name))); \
            if (fn) { \
                cached_fn.store(fn, std::memory_order_release); \
                cached_gen.store(cur_gen, std::memory_order_release); \
            } \
        } \
        return fn ? fn args : static_cast<ret_type>(fallback_ret); \
    }

#include "angle_gles2_forwards.inc"

#undef GLES_FWD_VOID
#undef GLES_FWD_RET

} // extern "C"

#endif // _WIN32
