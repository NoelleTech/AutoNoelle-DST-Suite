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
    dst::host::EnsureInit();
    LoadRealGles();
}

void APIENTRY dst_angle_on_swap_buffers() {
    dst::host::EnsureInit();
    dst::patches::OnEndOfFrame();
}

void APIENTRY dst_angle_on_context_reset() {
    if (g_gles_loaded.load(std::memory_order_acquire)) {
        dst::patches::OnContextReset();
    }
}

void* APIENTRY dst_angle_lookup_proc(const char* name) {
    dst::host::EnsureInit();
    return dst::patches::LookupHookedGLProc(name);
}

int APIENTRY dst_angle_get_desired_swap_interval() {
    return dst::fps::GetDesiredSwapInterval();
}

void APIENTRY dst_angle_switch_backend(HMODULE backend_gles, int egl_rebound_count) {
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

void APIENTRY proxy_glActiveTexture(GLenum texture) {
    EnsureReadyFast();
    dst::patches::Hook_glActiveTexture(texture);
}

void APIENTRY proxy_glAttachShader(GLuint program, GLuint shader) {
    EnsureReadyFast();
    dst::patches::Hook_glAttachShader(program, shader);
}

void APIENTRY proxy_glBindBuffer(GLenum target, GLuint buffer) {
    EnsureReadyFast();
    dst::patches::Hook_glBindBuffer(target, buffer);
}

void APIENTRY proxy_glBindFramebuffer(GLenum target, GLuint framebuffer) {
    EnsureReadyFast();
    dst::patches::Hook_glBindFramebuffer(target, framebuffer);
}

void APIENTRY proxy_glBindTexture(GLenum target, GLuint texture) {
    EnsureReadyFast();
    dst::patches::Hook_glBindTexture(target, texture);
}

void APIENTRY proxy_glBlendFunc(GLenum sfactor, GLenum dfactor) {
    EnsureReadyFast();
    dst::patches::Hook_glBlendFunc(sfactor, dfactor);
}

void APIENTRY proxy_glBlendFuncSeparate(GLenum sfactorRGB, GLenum dfactorRGB, GLenum sfactorAlpha, GLenum dfactorAlpha) {
    EnsureReadyFast();
    dst::patches::Hook_glBlendFuncSeparate(sfactorRGB, dfactorRGB, sfactorAlpha, dfactorAlpha);
}

void APIENTRY proxy_glBufferData(GLenum target, GLsizeiptr size, const GLvoid* data, GLenum usage) {
    EnsureReadyFast();
    dst::patches::Hook_glBufferData(target, size, data, usage);
}

void APIENTRY proxy_glBufferSubData(GLenum target, GLintptr offset, GLsizeiptr size, const GLvoid* data) {
    EnsureReadyFast();
    dst::patches::Hook_glBufferSubData(target, offset, size, data);
}

void APIENTRY proxy_glClear(GLbitfield mask) {
    EnsureReadyFast();
    dst::patches::Hook_glClear(mask);
}

void APIENTRY proxy_glColorMask(GLboolean r, GLboolean g, GLboolean b, GLboolean a) {
    EnsureReadyFast();
    dst::patches::Hook_glColorMask(r, g, b, a);
}

void APIENTRY proxy_glCompressedTexImage2D(GLenum target, GLint level, GLenum internalformat, GLsizei width, GLsizei height, GLint border, GLsizei imageSize, const GLvoid* data) {
    EnsureReadyFast();
    dst::patches::Hook_glCompressedTexImage2D(target, level, internalformat, width, height, border, imageSize, data);
}

void APIENTRY proxy_glCompressedTexSubImage2D(GLenum target, GLint level, GLint xoffset, GLint yoffset, GLsizei width, GLsizei height, GLenum format, GLsizei imageSize, const GLvoid* data) {
    EnsureReadyFast();
    dst::patches::Hook_glCompressedTexSubImage2D(target, level, xoffset, yoffset, width, height, format, imageSize, data);
}

GLuint APIENTRY proxy_glCreateProgram(void) {
    EnsureReadyFast();
    return dst::patches::Hook_glCreateProgram();
}

GLuint APIENTRY proxy_glCreateShader(GLenum shaderType) {
    EnsureReadyFast();
    return dst::patches::Hook_glCreateShader(shaderType);
}

void APIENTRY proxy_glDeleteBuffers(GLsizei n, const GLuint* buffers) {
    EnsureReadyFast();
    dst::patches::Hook_glDeleteBuffers(n, buffers);
}

void APIENTRY proxy_glDeleteProgram(GLuint program) {
    EnsureReadyFast();
    dst::patches::Hook_glDeleteProgram(program);
}

void APIENTRY proxy_glDeleteShader(GLuint shader) {
    EnsureReadyFast();
    dst::patches::Hook_glDeleteShader(shader);
}

void APIENTRY proxy_glDeleteTextures(GLsizei n, const GLuint* textures) {
    EnsureReadyFast();
    dst::patches::Hook_glDeleteTextures(n, textures);
}

void APIENTRY proxy_glDepthFunc(GLenum func) {
    EnsureReadyFast();
    dst::patches::Hook_glDepthFunc(func);
}

void APIENTRY proxy_glDepthMask(GLboolean flag) {
    EnsureReadyFast();
    dst::patches::Hook_glDepthMask(flag);
}

void APIENTRY proxy_glDisable(GLenum cap) {
    EnsureReadyFast();
    dst::patches::Hook_glDisable(cap);
}

void APIENTRY proxy_glDisableVertexAttribArray(GLuint index) {
    EnsureReadyFast();
    dst::patches::Hook_glDisableVertexAttribArray(index);
}

void APIENTRY proxy_glDrawArrays(GLenum mode, GLint first, GLsizei count) {
    EnsureReadyFast();
    dst::patches::Hook_glDrawArrays(mode, first, count);
}

void APIENTRY proxy_glDrawElements(GLenum mode, GLsizei count, GLenum type, const GLvoid* indices) {
    EnsureReadyFast();
    dst::patches::Hook_glDrawElements(mode, count, type, indices);
}

void APIENTRY proxy_glEnable(GLenum cap) {
    EnsureReadyFast();
    dst::patches::Hook_glEnable(cap);
}

void APIENTRY proxy_glEnableVertexAttribArray(GLuint index) {
    EnsureReadyFast();
    dst::patches::Hook_glEnableVertexAttribArray(index);
}

void APIENTRY proxy_glFinish(void) {
    EnsureReadyFast();
    dst::patches::Hook_glFinish();
}

void APIENTRY proxy_glFlush(void) {
    EnsureReadyFast();
    dst::patches::Hook_glFlush();
}

void APIENTRY proxy_glFramebufferTexture2D(GLenum target, GLenum attachment, GLenum textarget, GLuint texture, GLint level) {
    EnsureReadyFast();
    dst::patches::Hook_glFramebufferTexture2D(target, attachment, textarget, texture, level);
}

GLint APIENTRY proxy_glGetAttribLocation(GLuint program, const GLchar* name) {
    EnsureReadyFast();
    return dst::patches::Hook_glGetAttribLocation(program, name);
}

GLint APIENTRY proxy_glGetUniformLocation(GLuint program, const GLchar* name) {
    EnsureReadyFast();
    return dst::patches::Hook_glGetUniformLocation(program, name);
}

void APIENTRY proxy_glLinkProgram(GLuint program) {
    EnsureReadyFast();
    dst::patches::Hook_glLinkProgram(program);
}

void APIENTRY proxy_glScissor(GLint x, GLint y, GLsizei width, GLsizei height) {
    EnsureReadyFast();
    dst::patches::Hook_glScissor(x, y, width, height);
}

void APIENTRY proxy_glShaderSource(GLuint shader, GLsizei count, const GLchar* const* string, const GLint* length) {
    EnsureReadyFast();
    dst::patches::Hook_glShaderSource(shader, count, string, length);
}

void APIENTRY proxy_glTexImage2D(GLenum target, GLint level, GLint internalformat, GLsizei width, GLsizei height, GLint border, GLenum format, GLenum type, const GLvoid* pixels) {
    EnsureReadyFast();
    dst::patches::Hook_glTexImage2D(target, level, internalformat, width, height, border, format, type, pixels);
}

void APIENTRY proxy_glTexSubImage2D(GLenum target, GLint level, GLint xoffset, GLint yoffset, GLsizei width, GLsizei height, GLenum format, GLenum type, const GLvoid* pixels) {
    EnsureReadyFast();
    dst::patches::Hook_glTexSubImage2D(target, level, xoffset, yoffset, width, height, format, type, pixels);
}

void APIENTRY proxy_glUniform1f(GLint location, GLfloat v0) {
    EnsureReadyFast();
    dst::patches::Hook_glUniform1f(location, v0);
}

void APIENTRY proxy_glUniform1fv(GLint location, GLsizei count, const GLfloat* value) {
    EnsureReadyFast();
    dst::patches::Hook_glUniform1fv(location, count, value);
}

void APIENTRY proxy_glUniform1i(GLint location, GLint v0) {
    EnsureReadyFast();
    dst::patches::Hook_glUniform1i(location, v0);
}

void APIENTRY proxy_glUniform1iv(GLint location, GLsizei count, const GLint* value) {
    EnsureReadyFast();
    dst::patches::Hook_glUniform1iv(location, count, value);
}

void APIENTRY proxy_glUniform2fv(GLint location, GLsizei count, const GLfloat* value) {
    EnsureReadyFast();
    dst::patches::Hook_glUniform2fv(location, count, value);
}

void APIENTRY proxy_glUniform3f(GLint location, GLfloat v0, GLfloat v1, GLfloat v2) {
    EnsureReadyFast();
    dst::patches::Hook_glUniform3f(location, v0, v1, v2);
}

void APIENTRY proxy_glUniform3fv(GLint location, GLsizei count, const GLfloat* value) {
    EnsureReadyFast();
    dst::patches::Hook_glUniform3fv(location, count, value);
}

void APIENTRY proxy_glUniform4f(GLint location, GLfloat v0, GLfloat v1, GLfloat v2, GLfloat v3) {
    EnsureReadyFast();
    dst::patches::Hook_glUniform4f(location, v0, v1, v2, v3);
}

void APIENTRY proxy_glUniform4fv(GLint location, GLsizei count, const GLfloat* value) {
    EnsureReadyFast();
    dst::patches::Hook_glUniform4fv(location, count, value);
}

void APIENTRY proxy_glUniformMatrix4fv(GLint location, GLsizei count, GLboolean transpose, const GLfloat* value) {
    EnsureReadyFast();
    dst::patches::Hook_glUniformMatrix4fv(location, count, transpose, value);
}

void APIENTRY proxy_glUseProgram(GLuint program) {
    EnsureReadyFast();
    dst::patches::Hook_glUseProgram(program);
}

void APIENTRY proxy_glVertexAttribPointer(GLuint index, GLint size, GLenum type, GLboolean normalized, GLsizei stride, const GLvoid* pointer) {
    EnsureReadyFast();
    dst::patches::Hook_glVertexAttribPointer(index, size, type, normalized, stride, pointer);
}

void APIENTRY proxy_glViewport(GLint x, GLint y, GLsizei width, GLsizei height) {
    EnsureReadyFast();
    dst::patches::Hook_glViewport(x, y, width, height);
}

// -----------------------------------------------------------------------------
// Non-forwarded GLES2 / ANGLE / EXT / NV / OES Wrappers (121)
// Real code exports (not PE forwarder strings) so DontStarveLuaJit2's
// module_enumerate_exports sees every ordinal export when rebinding IAT.
// -----------------------------------------------------------------------------

#define GLES_FWD_VOID(name, params, args) \
    void APIENTRY fwd_##name params { \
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
