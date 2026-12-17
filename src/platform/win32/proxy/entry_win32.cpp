#ifdef _WIN32

#include "../../gl_api.h"
#include "../../host.h"
#include "../../../batch/registry.h"

#include <atomic>
#include <cwchar>
#include <mutex>
#include <type_traits>

#if defined(_MSC_VER)
#define DST_EXPORT_PROXY(name) __pragma(comment(linker, "/EXPORT:" #name "=" __FUNCDNAME__))
#else
#define DST_EXPORT_PROXY(name)
#endif

namespace dst::gl {

// GL 1.2+ / ARB / EXT function pointers (45)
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

// GL 1.1 function pointers (18)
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

HMODULE g_real_opengl32 = nullptr;
std::once_flag g_load_once;
std::mutex g_ext_mutex;
std::atomic<bool> g_ext_loaded{false};
thread_local HGLRC tl_current_ctx = nullptr;

using PFN_wglGetProcAddress = PROC (APIENTRY*)(LPCSTR);
using PFN_wglMakeCurrent = BOOL (APIENTRY*)(HDC, HGLRC);
using PFN_wglDeleteContext = BOOL (APIENTRY*)(HGLRC);
using PFN_wglSwapBuffers = BOOL (APIENTRY*)(HDC);

PFN_wglGetProcAddress real_wglGetProcAddress = nullptr;
PFN_wglMakeCurrent real_wglMakeCurrent = nullptr;
PFN_wglDeleteContext real_wglDeleteContext = nullptr;
PFN_wglSwapBuffers real_wglSwapBuffers = nullptr;

inline bool IsValidWglProc(PROC p) {
    if (!p) return false;
    const std::ptrdiff_t v = reinterpret_cast<std::ptrdiff_t>(p);
    return v != 1 && v != 2 && v != 3 && v != -1;
}

void LoadRealOpenGL32() {
    std::call_once(g_load_once, []() {
        wchar_t path[MAX_PATH + 32] = {0};
        UINT len = GetSystemDirectoryW(path, MAX_PATH);
        if (len > 0 && len < MAX_PATH) {
            std::wcscat(path, L"\\opengl32.dll");
            g_real_opengl32 = LoadLibraryW(path);
        }
        if (!g_real_opengl32) return;

        auto load11 = [](auto& out, const char* name) {
            out = reinterpret_cast<std::decay_t<decltype(out)>>(
                reinterpret_cast<void*>(GetProcAddress(g_real_opengl32, name)));
        };

        using namespace dst::gl;
        load11(real_glBindTexture, "glBindTexture");
        load11(real_glDeleteTextures, "glDeleteTextures");
        load11(real_glTexImage2D, "glTexImage2D");
        load11(real_glTexSubImage2D, "glTexSubImage2D");
        load11(real_glBlendFunc, "glBlendFunc");
        load11(real_glEnable, "glEnable");
        load11(real_glDisable, "glDisable");
        load11(real_glDepthMask, "glDepthMask");
        load11(real_glDepthFunc, "glDepthFunc");
        load11(real_glColorMask, "glColorMask");
        load11(real_glClear, "glClear");
        load11(real_glScissor, "glScissor");
        load11(real_glViewport, "glViewport");
        load11(real_glFinish, "glFinish");
        load11(real_glFlush, "glFlush");
        load11(real_glDrawElements, "glDrawElements");
        load11(real_glDrawArrays, "glDrawArrays");
        load11(real_glGetString, "glGetString");
        load11(real_glGetIntegerv, "glGetIntegerv");
        load11(real_glGenTextures, "glGenTextures");
        load11(real_glTexParameteri, "glTexParameteri");
        load11(real_glGetTexParameteriv, "glGetTexParameteriv");
        load11(real_glGetError, "glGetError");
        load11(real_glGetFloatv, "glGetFloatv");
        load11(real_glGetBooleanv, "glGetBooleanv");
        load11(real_glIsEnabled, "glIsEnabled");
        load11(real_glClearColor, "glClearColor");

        load11(real_wglGetProcAddress, "wglGetProcAddress");
        load11(real_wglMakeCurrent, "wglMakeCurrent");
        load11(real_wglDeleteContext, "wglDeleteContext");
        load11(real_wglSwapBuffers, "wglSwapBuffers");
    });
}

FARPROC GetRealGLSym(const char* name) {
    LoadRealOpenGL32();
    return g_real_opengl32 ? GetProcAddress(g_real_opengl32, name) : nullptr;
}

template <typename Fn>
void ResolveExt(Fn& out, const char* name, const char* fallback = nullptr) {
    if (!real_wglGetProcAddress) return;
    PROC p = real_wglGetProcAddress(name);
    if (!IsValidWglProc(p) && fallback) p = real_wglGetProcAddress(fallback);
    if (IsValidWglProc(p)) {
        out = reinterpret_cast<Fn>(reinterpret_cast<void*>(p));
    } else if (!out && g_real_opengl32) {
        FARPROC gp = GetProcAddress(g_real_opengl32, name);
        if (!gp && fallback) gp = GetProcAddress(g_real_opengl32, fallback);
        if (gp) out = reinterpret_cast<Fn>(reinterpret_cast<void*>(gp));
    }
}

} // namespace

namespace dst::gl {

void EnsureContextFunctionsLoaded() {
    if (g_ext_loaded.load(std::memory_order_acquire)) return;
    LoadRealOpenGL32();
    std::lock_guard<std::mutex> lk(g_ext_mutex);
    if (g_ext_loaded.load(std::memory_order_relaxed)) return;
    if (!real_wglGetProcAddress) return;

    ResolveExt(real_glMapBuffer, "glMapBuffer", "glMapBufferARB");
    ResolveExt(real_glUnmapBuffer, "glUnmapBuffer", "glUnmapBufferARB");
    ResolveExt(real_glBindBuffer, "glBindBuffer", "glBindBufferARB");
    ResolveExt(real_glBufferData, "glBufferData", "glBufferDataARB");
    ResolveExt(real_glBufferSubData, "glBufferSubData", "glBufferSubDataARB");
    ResolveExt(real_glGenBuffers, "glGenBuffers", "glGenBuffersARB");
    ResolveExt(real_glDeleteBuffers, "glDeleteBuffers", "glDeleteBuffersARB");
    ResolveExt(real_glVertexAttribPointer, "glVertexAttribPointer", "glVertexAttribPointerARB");
    ResolveExt(real_glEnableVertexAttribArray, "glEnableVertexAttribArray", "glEnableVertexAttribArrayARB");
    ResolveExt(real_glDisableVertexAttribArray, "glDisableVertexAttribArray", "glDisableVertexAttribArrayARB");
    ResolveExt(real_glBindVertexArray, "glBindVertexArray", "glBindVertexArrayARB");
    ResolveExt(real_glGenVertexArrays, "glGenVertexArrays", "glGenVertexArraysARB");
    ResolveExt(real_glDeleteVertexArrays, "glDeleteVertexArrays", "glDeleteVertexArraysARB");
    real_glGenVertexArraysAPPLE = nullptr;
    real_glBindVertexArrayAPPLE = nullptr;
    ResolveExt(real_glUseProgram, "glUseProgram", "glUseProgramObjectARB");
    ResolveExt(real_glCreateShader, "glCreateShader", "glCreateShaderObjectARB");
    ResolveExt(real_glShaderSource, "glShaderSource", "glShaderSourceARB");
    ResolveExt(real_glCompileShader, "glCompileShader", "glCompileShaderARB");
    ResolveExt(real_glGetShaderiv, "glGetShaderiv", "glGetObjectParameterivARB");
    ResolveExt(real_glGetShaderInfoLog, "glGetShaderInfoLog", "glGetInfoLogARB");
    ResolveExt(real_glCreateProgram, "glCreateProgram", "glCreateProgramObjectARB");
    ResolveExt(real_glAttachShader, "glAttachShader", "glAttachObjectARB");
    ResolveExt(real_glLinkProgram, "glLinkProgram", "glLinkProgramARB");
    ResolveExt(real_glGetProgramiv, "glGetProgramiv", "glGetObjectParameterivARB");
    ResolveExt(real_glGetProgramInfoLog, "glGetProgramInfoLog", "glGetInfoLogARB");
    ResolveExt(real_glDeleteProgram, "glDeleteProgram", "glDeleteObjectARB");
    ResolveExt(real_glDeleteShader, "glDeleteShader", "glDeleteObjectARB");
    ResolveExt(real_glBindAttribLocation, "glBindAttribLocation", "glBindAttribLocationARB");
    ResolveExt(real_glGetUniformLocation, "glGetUniformLocation", "glGetUniformLocationARB");
    ResolveExt(real_glGetAttribLocation, "glGetAttribLocation", "glGetAttribLocationARB");
    ResolveExt(real_glUniform1i, "glUniform1i", "glUniform1iARB");
    ResolveExt(real_glUniform1iv, "glUniform1iv", "glUniform1ivARB");
    ResolveExt(real_glUniform1f, "glUniform1f", "glUniform1fARB");
    ResolveExt(real_glUniform1fv, "glUniform1fv", "glUniform1fvARB");
    ResolveExt(real_glUniform2fv, "glUniform2fv", "glUniform2fvARB");
    ResolveExt(real_glUniform3f, "glUniform3f", "glUniform3fARB");
    ResolveExt(real_glUniform3fv, "glUniform3fv", "glUniform3fvARB");
    ResolveExt(real_glUniform4f, "glUniform4f", "glUniform4fARB");
    ResolveExt(real_glUniform4fv, "glUniform4fv", "glUniform4fvARB");
    ResolveExt(real_glUniformMatrix4fv, "glUniformMatrix4fv", "glUniformMatrix4fvARB");
    ResolveExt(real_glActiveTexture, "glActiveTexture", "glActiveTextureARB");
    ResolveExt(real_glCompressedTexImage2D, "glCompressedTexImage2D", "glCompressedTexImage2DARB");
    ResolveExt(real_glCompressedTexSubImage2D, "glCompressedTexSubImage2D", "glCompressedTexSubImage2DARB");
    ResolveExt(real_glBindFramebuffer, "glBindFramebuffer", "glBindFramebufferEXT");
    ResolveExt(real_glGenFramebuffers, "glGenFramebuffers", "glGenFramebuffersEXT");
    ResolveExt(real_glDeleteFramebuffers, "glDeleteFramebuffers", "glDeleteFramebuffersEXT");
    ResolveExt(real_glFramebufferTexture2D, "glFramebufferTexture2D", "glFramebufferTexture2DEXT");
    ResolveExt(real_glCheckFramebufferStatus, "glCheckFramebufferStatus", "glCheckFramebufferStatusEXT");
    ResolveExt(real_glGenerateMipmap, "glGenerateMipmap", "glGenerateMipmapEXT");
    ResolveExt(real_glBlendFuncSeparate, "glBlendFuncSeparate", "glBlendFuncSeparateEXT");
    ResolveExt(real_glMapBufferRange, "glMapBufferRange");
    ResolveExt(real_glGenSamplers, "glGenSamplers");
    ResolveExt(real_glDeleteSamplers, "glDeleteSamplers");
    ResolveExt(real_glBindSampler, "glBindSampler");
    ResolveExt(real_glSamplerParameteri, "glSamplerParameteri");
    ResolveExt(real_glCompressedTexImage3D, "glCompressedTexImage3D", "glCompressedTexImage3DARB");
    ResolveExt(real_glCompressedTexSubImage3D, "glCompressedTexSubImage3D", "glCompressedTexSubImage3DARB");
    ResolveExt(real_glVertexAttribDivisor, "glVertexAttribDivisor", "glVertexAttribDivisorARB");
    ResolveExt(real_glMultiDrawArraysIndirectEXT, "glMultiDrawArraysIndirect", "glMultiDrawArraysIndirectEXT");
    ResolveExt(real_glMultiDrawArraysANGLE, "glMultiDrawArraysANGLE", "glMultiDrawArraysEXT");
    ResolveExt(real_glMultiDrawArraysInstancedBaseInstanceANGLE, "glMultiDrawArraysInstancedBaseInstanceANGLE");
    ResolveExt(real_glCopyBufferSubData, "glCopyBufferSubData");

    if (real_glUseProgram != nullptr && real_glBindBuffer != nullptr) {
        g_ext_loaded.store(true, std::memory_order_release);
    }
}

} // namespace dst::gl

namespace dst::host {

void PlatformInit() {
    LoadRealOpenGL32();
}

} // namespace dst::host

extern "C" {

BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID /*reserved*/) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hinst);
    }
    return TRUE;
}

// -----------------------------------------------------------------------------
// Hooked WGL Entry Points (4)
// -----------------------------------------------------------------------------

PROC APIENTRY proxy_wglGetProcAddress(LPCSTR name) {
    DST_EXPORT_PROXY(wglGetProcAddress);
    dst::host::EnsureInit();
    PROC real_p = real_wglGetProcAddress ? real_wglGetProcAddress(name) : nullptr;
    if (!IsValidWglProc(real_p)) {
        return real_p;
    }
    dst::gl::EnsureContextFunctionsLoaded();
    if (void* hooked = dst::patches::LookupHookedGLProc(name)) {
        return reinterpret_cast<PROC>(hooked);
    }
    return real_p;
}

BOOL APIENTRY proxy_wglMakeCurrent(HDC hdc, HGLRC hglrc) {
    DST_EXPORT_PROXY(wglMakeCurrent);
    LoadRealOpenGL32();
    if (tl_current_ctx != nullptr && tl_current_ctx != hglrc) {
        dst::patches::OnContextReset();
        g_ext_loaded.store(false, std::memory_order_release);
    }
    BOOL ok = real_wglMakeCurrent ? real_wglMakeCurrent(hdc, hglrc) : FALSE;
    if (ok) {
        tl_current_ctx = hglrc;
        if (hglrc != nullptr) {
            dst::host::EnsureInit();
            dst::gl::EnsureContextFunctionsLoaded();
        }
    }
    return ok;
}

BOOL APIENTRY proxy_wglDeleteContext(HGLRC hglrc) {
    DST_EXPORT_PROXY(wglDeleteContext);
    LoadRealOpenGL32();
    if (hglrc != nullptr && hglrc == tl_current_ctx) {
        dst::patches::OnContextReset();
        g_ext_loaded.store(false, std::memory_order_release);
        tl_current_ctx = nullptr;
    }
    return real_wglDeleteContext ? real_wglDeleteContext(hglrc) : FALSE;
}

BOOL APIENTRY proxy_wglSwapBuffers(HDC hdc) {
    DST_EXPORT_PROXY(wglSwapBuffers);
    dst::host::EnsureInit();
    dst::patches::OnEndOfFrame();
    return real_wglSwapBuffers ? real_wglSwapBuffers(hdc) : FALSE;
}

// -----------------------------------------------------------------------------
// Hooked GL 1.1 Entry Points (17)
// -----------------------------------------------------------------------------

void APIENTRY proxy_glBindTexture(GLenum target, GLuint texture) {
    DST_EXPORT_PROXY(glBindTexture);
    dst::patches::Hook_glBindTexture(target, texture);
}

void APIENTRY proxy_glDeleteTextures(GLsizei n, const GLuint* textures) {
    DST_EXPORT_PROXY(glDeleteTextures);
    dst::patches::Hook_glDeleteTextures(n, textures);
}

void APIENTRY proxy_glTexImage2D(GLenum target, GLint level, GLint internalformat, GLsizei width, GLsizei height, GLint border, GLenum format, GLenum type, const GLvoid* pixels) {
    DST_EXPORT_PROXY(glTexImage2D);
    dst::patches::Hook_glTexImage2D(target, level, internalformat, width, height, border, format, type, pixels);
}

void APIENTRY proxy_glTexSubImage2D(GLenum target, GLint level, GLint xoffset, GLint yoffset, GLsizei width, GLsizei height, GLenum format, GLenum type, const GLvoid* pixels) {
    DST_EXPORT_PROXY(glTexSubImage2D);
    dst::patches::Hook_glTexSubImage2D(target, level, xoffset, yoffset, width, height, format, type, pixels);
}

void APIENTRY proxy_glBlendFunc(GLenum sfactor, GLenum dfactor) {
    DST_EXPORT_PROXY(glBlendFunc);
    dst::patches::Hook_glBlendFunc(sfactor, dfactor);
}

void APIENTRY proxy_glEnable(GLenum cap) {
    DST_EXPORT_PROXY(glEnable);
    dst::patches::Hook_glEnable(cap);
}

void APIENTRY proxy_glDisable(GLenum cap) {
    DST_EXPORT_PROXY(glDisable);
    dst::patches::Hook_glDisable(cap);
}

void APIENTRY proxy_glDepthMask(GLboolean flag) {
    DST_EXPORT_PROXY(glDepthMask);
    dst::patches::Hook_glDepthMask(flag);
}

void APIENTRY proxy_glDepthFunc(GLenum func) {
    DST_EXPORT_PROXY(glDepthFunc);
    dst::patches::Hook_glDepthFunc(func);
}

void APIENTRY proxy_glColorMask(GLboolean r, GLboolean g, GLboolean b, GLboolean a) {
    DST_EXPORT_PROXY(glColorMask);
    dst::patches::Hook_glColorMask(r, g, b, a);
}

void APIENTRY proxy_glClear(GLbitfield mask) {
    DST_EXPORT_PROXY(glClear);
    dst::patches::Hook_glClear(mask);
}

void APIENTRY proxy_glScissor(GLint x, GLint y, GLsizei width, GLsizei height) {
    DST_EXPORT_PROXY(glScissor);
    dst::patches::Hook_glScissor(x, y, width, height);
}

void APIENTRY proxy_glViewport(GLint x, GLint y, GLsizei width, GLsizei height) {
    DST_EXPORT_PROXY(glViewport);
    dst::patches::Hook_glViewport(x, y, width, height);
}

void APIENTRY proxy_glFinish(void) {
    DST_EXPORT_PROXY(glFinish);
    dst::patches::Hook_glFinish();
}

void APIENTRY proxy_glFlush(void) {
    DST_EXPORT_PROXY(glFlush);
    dst::patches::Hook_glFlush();
}

void APIENTRY proxy_glDrawElements(GLenum mode, GLsizei count, GLenum type, const GLvoid* indices) {
    DST_EXPORT_PROXY(glDrawElements);
    dst::patches::Hook_glDrawElements(mode, count, type, indices);
}

void APIENTRY proxy_glDrawArrays(GLenum mode, GLint first, GLsizei count) {
    DST_EXPORT_PROXY(glDrawArrays);
    dst::patches::Hook_glDrawArrays(mode, first, count);
}

// -----------------------------------------------------------------------------
// Forwarded WGL Entry Points (21)
// -----------------------------------------------------------------------------

#define DST_FWD_WGL_RET(ret_type, name, params, args, fallback_ret) \
ret_type APIENTRY proxy_##name params { \
    DST_EXPORT_PROXY(name); \
    using PFN = ret_type (APIENTRY*) params; \
    static std::atomic<PFN> s_fn{nullptr}; \
    PFN fn = s_fn.load(std::memory_order_acquire); \
    if (!fn) { \
        fn = reinterpret_cast<PFN>(reinterpret_cast<void*>(GetRealGLSym(#name))); \
        s_fn.store(fn, std::memory_order_release); \
    } \
    return fn ? fn args : (fallback_ret); \
}

DST_FWD_WGL_RET(int, wglChoosePixelFormat, (HDC hdc, const PIXELFORMATDESCRIPTOR* ppfd), (hdc, ppfd), 0)
DST_FWD_WGL_RET(BOOL, wglCopyContext, (HGLRC src, HGLRC dst_ctx, UINT mask), (src, dst_ctx, mask), FALSE)
DST_FWD_WGL_RET(HGLRC, wglCreateContext, (HDC hdc), (hdc), nullptr)
DST_FWD_WGL_RET(HGLRC, wglCreateLayerContext, (HDC hdc, int layer_plane), (hdc, layer_plane), nullptr)
DST_FWD_WGL_RET(BOOL, wglDescribeLayerPlane, (HDC hdc, int iPixelFormat, int iLayerPlane, UINT nBytes, LPLAYERPLANEDESCRIPTOR plpd), (hdc, iPixelFormat, iLayerPlane, nBytes, plpd), FALSE)
DST_FWD_WGL_RET(int, wglDescribePixelFormat, (HDC hdc, int iPixelFormat, UINT nBytes, LPPIXELFORMATDESCRIPTOR ppfd), (hdc, iPixelFormat, nBytes, ppfd), 0)
DST_FWD_WGL_RET(HGLRC, wglGetCurrentContext, (void), (), nullptr)
DST_FWD_WGL_RET(HDC, wglGetCurrentDC, (void), (), nullptr)
DST_FWD_WGL_RET(PROC, wglGetDefaultProcAddress, (LPCSTR name), (name), nullptr)
DST_FWD_WGL_RET(int, wglGetLayerPaletteEntries, (HDC hdc, int iLayerPlane, int iStart, int cEntries, COLORREF* pcr), (hdc, iLayerPlane, iStart, cEntries, pcr), 0)
DST_FWD_WGL_RET(int, wglGetPixelFormat, (HDC hdc), (hdc), 0)
DST_FWD_WGL_RET(BOOL, wglRealizeLayerPalette, (HDC hdc, int iLayerPlane, BOOL bRealize), (hdc, iLayerPlane, bRealize), FALSE)
DST_FWD_WGL_RET(int, wglSetLayerPaletteEntries, (HDC hdc, int iLayerPlane, int iStart, int cEntries, const COLORREF* pcr), (hdc, iLayerPlane, iStart, cEntries, pcr), 0)
DST_FWD_WGL_RET(BOOL, wglSetPixelFormat, (HDC hdc, int format, const PIXELFORMATDESCRIPTOR* ppfd), (hdc, format, ppfd), FALSE)
DST_FWD_WGL_RET(BOOL, wglShareLists, (HGLRC hglrc1, HGLRC hglrc2), (hglrc1, hglrc2), FALSE)
DST_FWD_WGL_RET(BOOL, wglSwapLayerBuffers, (HDC hdc, UINT fuPlanes), (hdc, fuPlanes), FALSE)
DST_FWD_WGL_RET(DWORD, wglSwapMultipleBuffers, (UINT count, const void* swaps), (count, swaps), 0)
DST_FWD_WGL_RET(BOOL, wglUseFontBitmapsA, (HDC hdc, DWORD first, DWORD count, DWORD listBase), (hdc, first, count, listBase), FALSE)
DST_FWD_WGL_RET(BOOL, wglUseFontBitmapsW, (HDC hdc, DWORD first, DWORD count, DWORD listBase), (hdc, first, count, listBase), FALSE)
DST_FWD_WGL_RET(BOOL, wglUseFontOutlinesA, (HDC hdc, DWORD first, DWORD count, DWORD listBase, FLOAT deviation, FLOAT extrusion, int format, LPGLYPHMETRICSFLOAT lpgmf), (hdc, first, count, listBase, deviation, extrusion, format, lpgmf), FALSE)
DST_FWD_WGL_RET(BOOL, wglUseFontOutlinesW, (HDC hdc, DWORD first, DWORD count, DWORD listBase, FLOAT deviation, FLOAT extrusion, int format, LPGLYPHMETRICSFLOAT lpgmf), (hdc, first, count, listBase, deviation, extrusion, format, lpgmf), FALSE)

#undef DST_FWD_WGL_RET

// -----------------------------------------------------------------------------
// Forwarded Standard GL 1.1 Entry Points (~319 functions)
// -----------------------------------------------------------------------------

#define FWD_VOID(name, params, args) \
void APIENTRY proxy_##name params { \
    DST_EXPORT_PROXY(name); \
    using PFN = void (APIENTRY*) params; \
    static std::atomic<PFN> s_fn{nullptr}; \
    PFN fn = s_fn.load(std::memory_order_acquire); \
    if (!fn) { \
        fn = reinterpret_cast<PFN>(reinterpret_cast<void*>(GetRealGLSym(#name))); \
        s_fn.store(fn, std::memory_order_release); \
    } \
    if (fn) fn args; \
}

#define FWD_RET(ret_type, name, params, args) \
ret_type APIENTRY proxy_##name params { \
    DST_EXPORT_PROXY(name); \
    using PFN = ret_type (APIENTRY*) params; \
    static std::atomic<PFN> s_fn{nullptr}; \
    PFN fn = s_fn.load(std::memory_order_acquire); \
    if (!fn) { \
        fn = reinterpret_cast<PFN>(reinterpret_cast<void*>(GetRealGLSym(#name))); \
        s_fn.store(fn, std::memory_order_release); \
    } \
    if (fn) return fn args; \
    return {}; \
}

#include "opengl32_forwards.inc"

#undef FWD_VOID
#undef FWD_RET

} // extern "C"

#endif // _WIN32
