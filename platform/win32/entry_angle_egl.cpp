#ifdef _WIN32

#ifndef NOMINMAX
    #define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <atomic>
#include <cwchar>
#include <mutex>

namespace {

using EGLBoolean = unsigned int;
using EGLint = int;
using EGLDisplay = void*;
using EGLSurface = void*;
using EGLContext = void*;
using EGLProc = void (APIENTRY*)(void);

using PFN_eglSwapBuffers = EGLBoolean (APIENTRY*)(EGLDisplay, EGLSurface);
using PFN_eglSwapInterval = EGLBoolean (APIENTRY*)(EGLDisplay, EGLint);
using PFN_eglMakeCurrent = EGLBoolean (APIENTRY*)(EGLDisplay, EGLSurface, EGLSurface, EGLContext);
using PFN_eglDestroyContext = EGLBoolean (APIENTRY*)(EGLDisplay, EGLContext);
using PFN_eglGetProcAddress = EGLProc (APIENTRY*)(const char*);

using PFN_dst_angle_ensure_init = void (APIENTRY*)(void);
using PFN_dst_angle_on_swap_buffers = void (APIENTRY*)(void);
using PFN_dst_angle_on_context_reset = void (APIENTRY*)(void);
using PFN_dst_angle_lookup_proc = void* (APIENTRY*)(const char*);
using PFN_dst_angle_get_desired_swap_interval = int (APIENTRY*)(void);

HINSTANCE g_self_module = nullptr;
HMODULE g_real_egl = nullptr;
HMODULE g_gles_proxy = nullptr;
std::mutex g_load_mutex;
std::atomic<bool> g_loaded{false};

PFN_eglSwapBuffers real_eglSwapBuffers = nullptr;
PFN_eglSwapInterval real_eglSwapInterval = nullptr;
PFN_eglMakeCurrent real_eglMakeCurrent = nullptr;
PFN_eglDestroyContext real_eglDestroyContext = nullptr;
PFN_eglGetProcAddress real_eglGetProcAddress = nullptr;

PFN_dst_angle_ensure_init g_gles_ensure_init = nullptr;
PFN_dst_angle_on_swap_buffers g_gles_on_swap_buffers = nullptr;
PFN_dst_angle_on_context_reset g_gles_on_context_reset = nullptr;
PFN_dst_angle_lookup_proc g_gles_lookup_proc = nullptr;
PFN_dst_angle_get_desired_swap_interval g_gles_get_desired_swap_interval = nullptr;

thread_local EGLContext tl_current_ctx = nullptr;
std::atomic<int> g_game_requested_interval{1};
thread_local EGLDisplay tl_last_interval_dpy = nullptr;
thread_local int tl_last_applied_interval = -1;

HMODULE LoadSiblingDll(const wchar_t* filename) {
    wchar_t path[MAX_PATH * 2] = {};
    DWORD len = GetModuleFileNameW(g_self_module, path, static_cast<DWORD>((sizeof(path) / sizeof(path[0])) - 32));
    if (len > 0) {
        wchar_t* slash = std::wcsrchr(path, L'\\');
        if (!slash) slash = std::wcsrchr(path, L'/');
        if (slash) {
            std::wcscpy(slash + 1, filename);
            if (HMODULE mod = LoadLibraryW(path)) {
                return mod;
            }
        }
    }
    return LoadLibraryW(filename);
}

void EnsureLoaded() {
    if (g_loaded.load(std::memory_order_acquire)) return;
    std::lock_guard<std::mutex> lk(g_load_mutex);
    if (g_loaded.load(std::memory_order_relaxed)) return;

    g_real_egl = LoadSiblingDll(L"libEGL_orig.dll");
    if (g_real_egl) {
        real_eglSwapBuffers = reinterpret_cast<PFN_eglSwapBuffers>(
            reinterpret_cast<void*>(GetProcAddress(g_real_egl, "eglSwapBuffers")));
        real_eglSwapInterval = reinterpret_cast<PFN_eglSwapInterval>(
            reinterpret_cast<void*>(GetProcAddress(g_real_egl, "eglSwapInterval")));
        real_eglMakeCurrent = reinterpret_cast<PFN_eglMakeCurrent>(
            reinterpret_cast<void*>(GetProcAddress(g_real_egl, "eglMakeCurrent")));
        real_eglDestroyContext = reinterpret_cast<PFN_eglDestroyContext>(
            reinterpret_cast<void*>(GetProcAddress(g_real_egl, "eglDestroyContext")));
        real_eglGetProcAddress = reinterpret_cast<PFN_eglGetProcAddress>(
            reinterpret_cast<void*>(GetProcAddress(g_real_egl, "eglGetProcAddress")));
    }

    g_gles_proxy = GetModuleHandleW(L"libGLESv2.dll");
    if (!g_gles_proxy) {
        g_gles_proxy = LoadSiblingDll(L"libGLESv2.dll");
    }
    if (g_gles_proxy) {
        g_gles_ensure_init = reinterpret_cast<PFN_dst_angle_ensure_init>(
            reinterpret_cast<void*>(GetProcAddress(g_gles_proxy, "dst_angle_ensure_init")));
        g_gles_on_swap_buffers = reinterpret_cast<PFN_dst_angle_on_swap_buffers>(
            reinterpret_cast<void*>(GetProcAddress(g_gles_proxy, "dst_angle_on_swap_buffers")));
        g_gles_on_context_reset = reinterpret_cast<PFN_dst_angle_on_context_reset>(
            reinterpret_cast<void*>(GetProcAddress(g_gles_proxy, "dst_angle_on_context_reset")));
        g_gles_lookup_proc = reinterpret_cast<PFN_dst_angle_lookup_proc>(
            reinterpret_cast<void*>(GetProcAddress(g_gles_proxy, "dst_angle_lookup_proc")));
        g_gles_get_desired_swap_interval = reinterpret_cast<PFN_dst_angle_get_desired_swap_interval>(
            reinterpret_cast<void*>(GetProcAddress(g_gles_proxy, "dst_angle_get_desired_swap_interval")));
    }

    g_loaded.store(true, std::memory_order_release);
}

} // namespace

extern "C" {

BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID /*reserved*/) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self_module = hinst;
        DisableThreadLibraryCalls(hinst);
    }
    return TRUE;
}

EGLBoolean APIENTRY proxy_eglSwapBuffers(EGLDisplay dpy, EGLSurface surface) {
    EnsureLoaded();
    if (g_gles_on_swap_buffers) {
        g_gles_on_swap_buffers();
    }
    if (real_eglSwapInterval) {
        const int desired = g_gles_get_desired_swap_interval ? g_gles_get_desired_swap_interval() : -1;
        const int effective = (desired >= 0) ? desired : g_game_requested_interval.load(std::memory_order_relaxed);
        if (dpy != tl_last_interval_dpy || effective != tl_last_applied_interval) {
            if (real_eglSwapInterval(dpy, effective)) {
                tl_last_interval_dpy = dpy;
                tl_last_applied_interval = effective;
            }
        }
    }
    return real_eglSwapBuffers ? real_eglSwapBuffers(dpy, surface) : 0;
}

EGLBoolean APIENTRY proxy_eglSwapInterval(EGLDisplay dpy, EGLint interval) {
    EnsureLoaded();
    g_game_requested_interval.store(interval, std::memory_order_relaxed);
    const int desired = g_gles_get_desired_swap_interval ? g_gles_get_desired_swap_interval() : -1;
    const int effective = (desired >= 0) ? desired : interval;
    if (!real_eglSwapInterval) return 0;
    EGLBoolean ok = real_eglSwapInterval(dpy, effective);
    if (ok) {
        tl_last_interval_dpy = dpy;
        tl_last_applied_interval = effective;
    }
    return ok;
}

EGLBoolean APIENTRY proxy_eglMakeCurrent(EGLDisplay dpy, EGLSurface draw, EGLSurface read, EGLContext ctx) {
    EnsureLoaded();
    if (tl_current_ctx != nullptr && tl_current_ctx != ctx) {
        if (g_gles_on_context_reset) {
            g_gles_on_context_reset();
        }
    }
    EGLBoolean ok = real_eglMakeCurrent ? real_eglMakeCurrent(dpy, draw, read, ctx) : 0;
    if (ok) {
        tl_current_ctx = ctx;
        tl_last_interval_dpy = nullptr;
        tl_last_applied_interval = -1;
        if (ctx != nullptr && g_gles_ensure_init) {
            g_gles_ensure_init();
        }
    }
    return ok;
}

EGLBoolean APIENTRY proxy_eglDestroyContext(EGLDisplay dpy, EGLContext ctx) {
    EnsureLoaded();
    if (ctx != nullptr && ctx == tl_current_ctx) {
        if (g_gles_on_context_reset) {
            g_gles_on_context_reset();
        }
        tl_current_ctx = nullptr;
    }
    return real_eglDestroyContext ? real_eglDestroyContext(dpy, ctx) : 0;
}

EGLProc APIENTRY proxy_eglGetProcAddress(const char* procname) {
    EnsureLoaded();
    EGLProc real_p = real_eglGetProcAddress ? real_eglGetProcAddress(procname) : nullptr;
    if (!real_p) {
        return nullptr;
    }
    if (g_gles_lookup_proc) {
        if (void* hooked = g_gles_lookup_proc(procname)) {
            return reinterpret_cast<EGLProc>(hooked);
        }
    }
    return real_p;
}

} // extern "C"

#endif // _WIN32
