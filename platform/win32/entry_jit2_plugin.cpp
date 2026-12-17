#ifdef _WIN32

#include "../gl_api.h"
#include "../host.h"
#include "../../patch/registry.h"
#if !defined(DST_DISABLE_FPS_UNLOCK) && !defined(DST_BATCH_ONLY)
#include "../../patch/fps_unlock/fps_unlock_patch.h"
#endif
#include "pe_iat_util.h"

#include <atomic>
#include <cstdint>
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

using EGLBoolean = unsigned int;
using EGLint = int;
using EGLDisplay = void*;
using EGLSurface = void*;
using EGLContext = void*;
using EGLProc = void (APIENTRY*)(void);

using PFN_eglInitialize = EGLBoolean (APIENTRY*)(EGLDisplay, EGLint*, EGLint*);
using PFN_eglSwapBuffers = EGLBoolean (APIENTRY*)(EGLDisplay, EGLSurface);
using PFN_eglSwapInterval = EGLBoolean (APIENTRY*)(EGLDisplay, EGLint);
using PFN_eglMakeCurrent = EGLBoolean (APIENTRY*)(EGLDisplay, EGLSurface, EGLSurface, EGLContext);
using PFN_eglDestroyContext = EGLBoolean (APIENTRY*)(EGLDisplay, EGLContext);
using PFN_eglGetProcAddress = EGLProc (APIENTRY*)(const char*);

// Minimal DontStarveLuaJit2 Plugin SDK v1 C ABI.
using PFN_DsPluginStartupCb = int (*)(void* user_data);
struct DsPluginHostV1 {
    void* opaque;
    int (*register_startup_hook)(void* opaque, PFN_DsPluginStartupCb cb, void* user_data);
};

// Minimal ntdll LdrRegisterDllNotification ABI (fallback if ds_libEGL loads after startup).
struct LdrUnicodeString {
    USHORT Length;
    USHORT MaximumLength;
    PWSTR Buffer;
};
struct LdrDllNotificationInfo {
    ULONG Flags;
    const LdrUnicodeString* FullDllName;
    const LdrUnicodeString* BaseDllName;
    PVOID DllBase;
    ULONG SizeOfImage;
};
union LdrDllNotificationData {
    LdrDllNotificationInfo Loaded;
    LdrDllNotificationInfo Unloaded;
};
constexpr ULONG kLdrDllNotificationReasonLoaded = 1;
using PFN_LdrDllNotification = VOID (CALLBACK*)(ULONG, const LdrDllNotificationData*, PVOID);
using PFN_LdrRegisterDllNotification = LONG (NTAPI*)(ULONG, PFN_LdrDllNotification, PVOID, PVOID*);
using PFN_LdrUnregisterDllNotification = LONG (NTAPI*)(PVOID);

HINSTANCE g_self_module = nullptr;
std::mutex g_attach_mutex;
HMODULE g_bound_gles_mod = nullptr;

PFN_eglSwapBuffers real_eglSwapBuffers = nullptr;
PFN_eglSwapInterval real_eglSwapInterval = nullptr;
PFN_eglMakeCurrent real_eglMakeCurrent = nullptr;
PFN_eglDestroyContext real_eglDestroyContext = nullptr;
PFN_eglGetProcAddress real_eglGetProcAddress = nullptr;

std::atomic<EGLContext> g_active_ctx{nullptr};
std::atomic<int> g_game_requested_interval{1};
thread_local EGLDisplay tl_last_interval_dpy = nullptr;
thread_local int tl_last_applied_interval = -1;

// Fallback sideload watcher (only armed if ds_libEGL.dll was not yet loaded at startup).
PVOID g_dll_notif_cookie = nullptr;
PFN_LdrUnregisterDllNotification g_unregister_dll_notif = nullptr;
std::atomic<bool> g_sideload_armed{false};
std::atomic<bool> g_sideload_reattached{false};
void** g_sideload_init_slot = nullptr;
PFN_eglInitialize g_sideload_orig_init = nullptr;
void** g_sideload_mc_slot = nullptr;
PFN_eglMakeCurrent g_sideload_orig_mc = nullptr;

HMODULE GetSelfModule() {
    HMODULE self = g_self_module;
    if (!self) {
        GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&GetSelfModule),
            &self);
    }
    return self;
}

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

EGLBoolean APIENTRY Hook_eglSwapBuffers(EGLDisplay dpy, EGLSurface surface);
#if !defined(DST_DISABLE_FPS_UNLOCK) && !defined(DST_BATCH_ONLY)
EGLBoolean APIENTRY Hook_eglSwapInterval(EGLDisplay dpy, EGLint interval);
#endif
EGLBoolean APIENTRY Hook_eglMakeCurrent(EGLDisplay dpy, EGLSurface draw, EGLSurface read, EGLContext ctx);
EGLBoolean APIENTRY Hook_eglDestroyContext(EGLDisplay dpy, EGLContext ctx);
EGLProc APIENTRY Hook_eglGetProcAddress(const char* procname);

void* LookupHookedEglProc(const char* procname) {
    if (!procname) return nullptr;
    if (std::strcmp(procname, "eglSwapBuffers") == 0) return reinterpret_cast<void*>(&Hook_eglSwapBuffers);
#if !defined(DST_DISABLE_FPS_UNLOCK) && !defined(DST_BATCH_ONLY)
    if (std::strcmp(procname, "eglSwapInterval") == 0) return reinterpret_cast<void*>(&Hook_eglSwapInterval);
#endif
    if (std::strcmp(procname, "eglMakeCurrent") == 0) return reinterpret_cast<void*>(&Hook_eglMakeCurrent);
    if (std::strcmp(procname, "eglDestroyContext") == 0) return reinterpret_cast<void*>(&Hook_eglDestroyContext);
    if (std::strcmp(procname, "eglGetProcAddress") == 0) return reinterpret_cast<void*>(&Hook_eglGetProcAddress);
    return nullptr;
}

EGLBoolean APIENTRY Hook_eglSwapBuffers(EGLDisplay dpy, EGLSurface surface) {
    dst::host::EnsureInit();
    dst::patches::OnEndOfFrame();
#if !defined(DST_DISABLE_FPS_UNLOCK) && !defined(DST_BATCH_ONLY)
    if (real_eglSwapInterval) {
        const int desired = dst::fps::GetDesiredSwapInterval();
        const int effective = (desired >= 0) ? desired : g_game_requested_interval.load(std::memory_order_relaxed);
        if (dpy != tl_last_interval_dpy || effective != tl_last_applied_interval) {
            if (real_eglSwapInterval(dpy, effective)) {
                tl_last_interval_dpy = dpy;
                tl_last_applied_interval = effective;
            }
        }
    }
#endif
    return real_eglSwapBuffers ? real_eglSwapBuffers(dpy, surface) : 0;
}

#if !defined(DST_DISABLE_FPS_UNLOCK) && !defined(DST_BATCH_ONLY)
EGLBoolean APIENTRY Hook_eglSwapInterval(EGLDisplay dpy, EGLint interval) {
    g_game_requested_interval.store(interval, std::memory_order_relaxed);
    const int desired = dst::fps::GetDesiredSwapInterval();
    const int effective = (desired >= 0) ? desired : interval;
    if (!real_eglSwapInterval) return 0;
    EGLBoolean ok = real_eglSwapInterval(dpy, effective);
    if (ok) {
        tl_last_interval_dpy = dpy;
        tl_last_applied_interval = effective;
    }
    return ok;
}
#endif

EGLBoolean APIENTRY Hook_eglMakeCurrent(EGLDisplay dpy, EGLSurface draw, EGLSurface read, EGLContext ctx) {
    const EGLContext prev_ctx = g_active_ctx.load(std::memory_order_acquire);
    if (ctx != nullptr && prev_ctx != nullptr && prev_ctx != ctx) {
        dst::patches::OnContextReset();
    }
    EGLBoolean ok = real_eglMakeCurrent ? real_eglMakeCurrent(dpy, draw, read, ctx) : 0;
    if (ok) {
        tl_last_interval_dpy = nullptr;
        tl_last_applied_interval = -1;
        if (ctx != nullptr) {
            g_active_ctx.store(ctx, std::memory_order_release);
            dst::host::EnsureInit();
        }
    }
    return ok;
}

EGLBoolean APIENTRY Hook_eglDestroyContext(EGLDisplay dpy, EGLContext ctx) {
    if (ctx != nullptr && g_active_ctx.load(std::memory_order_acquire) == ctx) {
        dst::patches::OnContextReset();
        g_active_ctx.store(nullptr, std::memory_order_release);
    }
    return real_eglDestroyContext ? real_eglDestroyContext(dpy, ctx) : 0;
}

EGLProc APIENTRY Hook_eglGetProcAddress(const char* procname) {
    EGLProc real_p = real_eglGetProcAddress ? real_eglGetProcAddress(procname) : nullptr;
    if (!real_p) return nullptr;
    if (void* egl_hooked = LookupHookedEglProc(procname)) {
        return reinterpret_cast<EGLProc>(egl_hooked);
    }
    if (void* gl_hooked = dst::patches::LookupHookedGLProc(procname)) {
        return reinterpret_cast<EGLProc>(gl_hooked);
    }
    return real_p;
}

// Inspects the main executable's live IAT for libEGL.dll and libGLESv2.dll.
// Works uniformly whether plugin_render_angle rebound IAT to sideloaded ANGLE
// (Vulkan / D3D11 / modern D3D9 via ds_libEGL.dll + ds_GLESv2.dll) or left it
// on stock Klei ANGLE D3D9 (bin64\libEGL.dll + bin64\libGLESv2.dll).
bool AttachToActiveAngleBackend(const char* stage) {
    HMODULE exe = GetModuleHandleW(nullptr);
    HMODULE game_egl = GetModuleHandleW(L"libEGL.dll");
    HMODULE game_gles = GetModuleHandleW(L"libGLESv2.dll");
    if (!exe || !game_egl || !game_gles) {
        return false;
    }

    HMODULE self = GetSelfModule();
    HMODULE ds_egl = GetModuleHandleW(L"ds_libEGL.dll");
    HMODULE ds_gles = GetModuleHandleW(L"ds_GLESv2.dll");

    std::lock_guard<std::mutex> lk(g_attach_mutex);

    // Determine whether the exe's GLES2 IAT currently points to sideloaded ds_GLESv2.dll
    // (Vulkan / D3D11 / D3D9) or stock game-resident libGLESv2.dll (D3D9).
    bool using_sideload = false;
    if (ds_gles) {
        dst::win32::ForEachIatEntry(exe, "libGLESv2.dll", game_gles, [&](const char* /*name*/, void** slot) {
            if (!using_sideload && dst::win32::IsAddressInModule(ds_gles, *slot)) {
                using_sideload = true;
            }
        });
    }

    HMODULE active_gles = (using_sideload && ds_gles) ? ds_gles : game_gles;
    HMODULE active_egl = (using_sideload && ds_egl) ? ds_egl : game_egl;

    g_bound_gles_mod = active_gles;
    ResolveGlesFunctionsLocked(active_gles);

    PFN_eglSwapBuffers next_swap = nullptr;
    PFN_eglSwapInterval next_interval = nullptr;
    PFN_eglMakeCurrent next_mc = nullptr;
    PFN_eglDestroyContext next_destroy = nullptr;
    PFN_eglGetProcAddress next_gpa = nullptr;

    int egl_hooked = 0;
    dst::win32::ForEachIatEntry(exe, "libEGL.dll", game_egl, [&](const char* name, void** slot) {
        void* cur = *slot;
        const bool usable_cur = (cur != nullptr && !dst::win32::IsAddressInModule(self, cur));
        if (std::strcmp(name, "eglSwapBuffers") == 0) {
            if (usable_cur) next_swap = reinterpret_cast<PFN_eglSwapBuffers>(cur);
            if (dst::win32::WriteIatSlot(slot, reinterpret_cast<void*>(&Hook_eglSwapBuffers))) ++egl_hooked;
#if !defined(DST_DISABLE_FPS_UNLOCK) && !defined(DST_BATCH_ONLY)
        } else if (std::strcmp(name, "eglSwapInterval") == 0) {
            if (usable_cur) next_interval = reinterpret_cast<PFN_eglSwapInterval>(cur);
            if (dst::win32::WriteIatSlot(slot, reinterpret_cast<void*>(&Hook_eglSwapInterval))) ++egl_hooked;
#endif
        } else if (std::strcmp(name, "eglMakeCurrent") == 0) {
            if (usable_cur) next_mc = reinterpret_cast<PFN_eglMakeCurrent>(cur);
            if (dst::win32::WriteIatSlot(slot, reinterpret_cast<void*>(&Hook_eglMakeCurrent))) ++egl_hooked;
        } else if (std::strcmp(name, "eglDestroyContext") == 0) {
            if (usable_cur) next_destroy = reinterpret_cast<PFN_eglDestroyContext>(cur);
            if (dst::win32::WriteIatSlot(slot, reinterpret_cast<void*>(&Hook_eglDestroyContext))) ++egl_hooked;
        } else if (std::strcmp(name, "eglGetProcAddress") == 0) {
            if (usable_cur) next_gpa = reinterpret_cast<PFN_eglGetProcAddress>(cur);
            if (dst::win32::WriteIatSlot(slot, reinterpret_cast<void*>(&Hook_eglGetProcAddress))) ++egl_hooked;
        }
    });

    auto fallback_egl = [&](auto& out, const char* name) {
        if (!out) {
            out = reinterpret_cast<std::remove_reference_t<decltype(out)>>(
                reinterpret_cast<void*>(GetProcAddress(active_egl, name)));
        }
    };
    fallback_egl(next_swap, "eglSwapBuffers");
    fallback_egl(next_interval, "eglSwapInterval");
    fallback_egl(next_mc, "eglMakeCurrent");
    fallback_egl(next_destroy, "eglDestroyContext");
    fallback_egl(next_gpa, "eglGetProcAddress");

    if (next_swap) real_eglSwapBuffers = next_swap;
    if (next_interval) real_eglSwapInterval = next_interval;
    if (next_mc) real_eglMakeCurrent = next_mc;
    if (next_destroy) real_eglDestroyContext = next_destroy;
    if (next_gpa) real_eglGetProcAddress = next_gpa;

    int gles_hooked = 0;
    dst::win32::ForEachIatEntry(exe, "libGLESv2.dll", game_gles, [&](const char* name, void** slot) {
        if (void* hooked = dst::patches::LookupHookedGLProc(name)) {
            if (dst::win32::WriteIatSlot(slot, hooked)) {
                ++gles_hooked;
            }
        }
    });

    const char* mode_label = using_sideload ? "jit2_sideload(vk/d3d11/d3d9)" : "stock_angle(d3d9)";
    dst::host::LogMsg(
        "[DSTJit2] Attached (%s, %s, egl=%p, gles=%p, hooked %d EGL + %d GLES2 IAT slots)",
        stage ? stage : "init",
        mode_label,
        reinterpret_cast<void*>(active_egl),
        reinterpret_cast<void*>(active_gles),
        egl_hooked,
        gles_hooked);
    return (egl_hooked > 0 || gles_hooked > 0);
}

void RestoreSideloadBootstrapHooks() {
    if (g_sideload_init_slot && g_sideload_orig_init) {
        dst::win32::WriteIatSlot(g_sideload_init_slot, reinterpret_cast<void*>(g_sideload_orig_init));
        g_sideload_init_slot = nullptr;
    }
    if (g_sideload_mc_slot && g_sideload_orig_mc) {
        dst::win32::WriteIatSlot(g_sideload_mc_slot, reinterpret_cast<void*>(g_sideload_orig_mc));
        g_sideload_mc_slot = nullptr;
    }
}

EGLBoolean APIENTRY Bootstrap_EGL_Initialize(EGLDisplay dpy, EGLint* major, EGLint* minor) {
    PFN_eglInitialize orig = g_sideload_orig_init;
    RestoreSideloadBootstrapHooks();
    EGLBoolean ok = orig ? orig(dpy, major, minor) : 0;
    if (!g_sideload_reattached.exchange(true, std::memory_order_acq_rel)) {
        AttachToActiveAngleBackend("late_sideload_init");
    }
    return ok;
}

EGLBoolean APIENTRY Bootstrap_EGL_MakeCurrent(EGLDisplay dpy, EGLSurface draw, EGLSurface read, EGLContext ctx) {
    PFN_eglMakeCurrent orig = g_sideload_orig_mc;
    RestoreSideloadBootstrapHooks();
    if (!g_sideload_reattached.exchange(true, std::memory_order_acq_rel)) {
        AttachToActiveAngleBackend("late_sideload_mc");
    }
    EGLBoolean ok = orig ? orig(dpy, draw, read, ctx) : 0;
    if (ok && ctx != nullptr) {
        g_active_ctx.store(ctx, std::memory_order_release);
        dst::host::EnsureInit();
    }
    return ok;
}

bool UnicodeMatchesAsciiIgnoreCase(const LdrUnicodeString* us, const wchar_t* ascii_target) {
    if (!us || !us->Buffer || !ascii_target) return false;
    const size_t n = us->Length / sizeof(wchar_t);
    const size_t tlen = std::wcslen(ascii_target);
    if (n != tlen) return false;
    for (size_t i = 0; i < n; ++i) {
        wchar_t a = us->Buffer[i];
        wchar_t b = ascii_target[i];
        if (a >= L'A' && a <= L'Z') a = static_cast<wchar_t>(a - L'A' + L'a');
        if (b >= L'A' && b <= L'Z') b = static_cast<wchar_t>(b - L'A' + L'a');
        if (a != b) return false;
    }
    return true;
}

void ArmLateSideloadWatcher(HMODULE ds_egl_mod) {
    if (!ds_egl_mod) return;
    if (g_sideload_armed.exchange(true, std::memory_order_acq_rel)) return;

    void** init_slot = nullptr;
    void* orig_init = nullptr;
    if (dst::win32::PatchModuleIatByName(
            ds_egl_mod, nullptr, "EGL_Initialize",
            reinterpret_cast<void*>(&Bootstrap_EGL_Initialize),
            &init_slot, &orig_init)) {
        g_sideload_init_slot = init_slot;
        g_sideload_orig_init = reinterpret_cast<PFN_eglInitialize>(orig_init);
    }

    void** mc_slot = nullptr;
    void* orig_mc = nullptr;
    if (dst::win32::PatchModuleIatByName(
            ds_egl_mod, nullptr, "EGL_MakeCurrent",
            reinterpret_cast<void*>(&Bootstrap_EGL_MakeCurrent),
            &mc_slot, &orig_mc)) {
        g_sideload_mc_slot = mc_slot;
        g_sideload_orig_mc = reinterpret_cast<PFN_eglMakeCurrent>(orig_mc);
    }
}

VOID CALLBACK OnDllNotification(ULONG reason, const LdrDllNotificationData* data, PVOID /*context*/) {
    if (reason != kLdrDllNotificationReasonLoaded || !data) return;
    if (UnicodeMatchesAsciiIgnoreCase(data->Loaded.BaseDllName, L"ds_libEGL.dll")) {
        ArmLateSideloadWatcher(static_cast<HMODULE>(data->Loaded.DllBase));
    }
}

void InstallLateSideloadWatcherIfNeeded() {
    if (GetModuleHandleW(L"ds_libEGL.dll") != nullptr) {
        return;
    }
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (!ntdll) return;
    auto reg_fn = reinterpret_cast<PFN_LdrRegisterDllNotification>(
        reinterpret_cast<void*>(GetProcAddress(ntdll, "LdrRegisterDllNotification")));
    g_unregister_dll_notif = reinterpret_cast<PFN_LdrUnregisterDllNotification>(
        reinterpret_cast<void*>(GetProcAddress(ntdll, "LdrUnregisterDllNotification")));
    if (reg_fn) {
        reg_fn(0, &OnDllNotification, nullptr, &g_dll_notif_cookie);
    }
}

int OnJit2Startup(void* /*user_data*/) {
    // Dedicated server / nullrenderer has no libEGL.dll or libGLESv2.dll; skip cleanly.
    if (!GetModuleHandleW(L"libEGL.dll") || !GetModuleHandleW(L"libGLESv2.dll")) {
        return 0;
    }
    AttachToActiveAngleBackend("startup");
    InstallLateSideloadWatcherIfNeeded();
    return 0;
}

} // namespace

namespace dst::gl {

void EnsureContextFunctionsLoaded() {
    std::lock_guard<std::mutex> lk(g_attach_mutex);
    if (!real_glDrawElements && g_bound_gles_mod) {
        ResolveGlesFunctionsLocked(g_bound_gles_mod);
    }
}

} // namespace dst::gl

namespace dst::host {

void PlatformInit() {
    // GL function pointers are already bound by OnJit2Startup().
}

} // namespace dst::host

extern "C" {

BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID reserved) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self_module = hinst;
        DisableThreadLibraryCalls(hinst);
    } else if (reason == DLL_PROCESS_DETACH && reserved == nullptr) {
        if (g_dll_notif_cookie && g_unregister_dll_notif) {
            g_unregister_dll_notif(g_dll_notif_cookie);
            g_dll_notif_cookie = nullptr;
        }
    }
    return TRUE;
}

__declspec(dllexport) uint32_t ds_plugin_sdk_version(void) {
    return 1;
}

__declspec(dllexport) int ds_plugin_register_v1(const DsPluginHostV1* host) {
    if (!host || !host->register_startup_hook) {
        return 0;
    }
    return host->register_startup_hook(host->opaque, &OnJit2Startup, nullptr);
}

} // extern "C"

#endif // _WIN32
