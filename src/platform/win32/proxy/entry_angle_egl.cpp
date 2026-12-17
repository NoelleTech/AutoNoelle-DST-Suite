#ifdef _WIN32

#ifndef NOMINMAX
    #define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "../pe_iat_util.h"

#include <atomic>
#include <cstring>
#include <cwchar>
#include <mutex>

#if defined(_MSC_VER) && defined(_M_IX86)
    #define DST_X86_STDCALL_ALIAS(sym) __pragma(comment(linker, "/ALTERNATENAME:_" #sym "=" __FUNCDNAME__))
#else
    #define DST_X86_STDCALL_ALIAS(sym)
#endif

extern "C" {
using EGLBoolean = unsigned int;
using EGLenum = unsigned int;
using EGLint = int;
using EGLDisplay = void*;
using EGLConfig = void*;
using EGLSurface = void*;
using EGLContext = void*;
using EGLClientBuffer = void*;
using EGLNativeDisplayType = HDC;
using EGLNativeWindowType = HWND;
using EGLNativePixmapType = HBITMAP;
using EGLProc = void (APIENTRY*)(void);

EGLBoolean APIENTRY proxy_eglSwapBuffers(EGLDisplay dpy, EGLSurface surface);
EGLBoolean APIENTRY proxy_eglSwapInterval(EGLDisplay dpy, EGLint interval);
EGLBoolean APIENTRY proxy_eglMakeCurrent(EGLDisplay dpy, EGLSurface draw, EGLSurface read, EGLContext ctx);
EGLBoolean APIENTRY proxy_eglDestroyContext(EGLDisplay dpy, EGLContext ctx);
EGLProc APIENTRY proxy_eglGetProcAddress(const char* procname);
} // extern "C"

namespace {

using PFN_eglInitialize = EGLBoolean (APIENTRY*)(EGLDisplay, EGLint*, EGLint*);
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
using PFN_dst_angle_switch_backend = void (APIENTRY*)(HMODULE, int);

// Minimal ntdll LdrRegisterDllNotification ABI (no <winternl.h> required).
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
HMODULE g_real_egl = nullptr;
HMODULE g_gles_proxy = nullptr;
std::mutex g_load_mutex;
std::atomic<bool> g_loaded{false};
std::atomic<uint32_t> g_egl_backend_gen{1};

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
PFN_dst_angle_switch_backend g_gles_switch_backend = nullptr;

std::atomic<EGLContext> g_active_ctx{nullptr};
std::atomic<int> g_game_requested_interval{1};
thread_local EGLDisplay tl_last_interval_dpy = nullptr;
thread_local int tl_last_applied_interval = -1;

// Sideloaded ANGLE (e.g. DontStarveLuaJit2 plugin_render_angle -> ds_libEGL.dll + ds_GLESv2.dll)
// detection and one-shot IAT reattach state.
PVOID g_dll_notif_cookie = nullptr;
PFN_LdrUnregisterDllNotification g_unregister_dll_notif = nullptr;
std::atomic<HMODULE> g_sideload_egl_mod{nullptr};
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

HMODULE LoadSiblingDll(const wchar_t* filename) {
    HMODULE self = GetSelfModule();
    wchar_t path[MAX_PATH * 2] = {};
    DWORD len = GetModuleFileNameW(self, path, static_cast<DWORD>((sizeof(path) / sizeof(path[0])) - 32));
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

void ResolveGlesProxyLocked() {
    if (!g_gles_proxy) {
        g_gles_proxy = GetModuleHandleW(L"libGLESv2.dll");
        if (!g_gles_proxy) {
            g_gles_proxy = LoadSiblingDll(L"libGLESv2.dll");
        }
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
        g_gles_switch_backend = reinterpret_cast<PFN_dst_angle_switch_backend>(
            reinterpret_cast<void*>(GetProcAddress(g_gles_proxy, "dst_angle_switch_backend")));
    }
}

void EnsureLoaded() {
    if (g_loaded.load(std::memory_order_acquire)) return;
    std::lock_guard<std::mutex> lk(g_load_mutex);
    if (g_loaded.load(std::memory_order_relaxed)) return;

    if (!g_real_egl) {
        g_real_egl = GetModuleHandleW(L"libEGL_orig.dll");
        if (!g_real_egl) {
            g_real_egl = LoadSiblingDll(L"libEGL_orig.dll");
        }
    }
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

    ResolveGlesProxyLocked();

    if (real_eglMakeCurrent && real_eglSwapBuffers) {
        g_loaded.store(true, std::memory_order_release);
    }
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

void ReattachToSideloadedAngle() {
    if (g_sideload_reattached.exchange(true, std::memory_order_acq_rel)) {
        return;
    }

    HMODULE ds_egl = g_sideload_egl_mod.load(std::memory_order_acquire);
    if (!ds_egl) {
        ds_egl = GetModuleHandleW(L"ds_libEGL.dll");
    }
    HMODULE ds_gles = GetModuleHandleW(L"ds_GLESv2.dll");
    if (!ds_egl || !ds_gles) {
        g_sideload_reattached.store(false, std::memory_order_release);
        return;
    }

    HMODULE self = GetSelfModule();
    HMODULE exe_mod = GetModuleHandleW(nullptr);
    int egl_rebound = 0;

    {
        std::lock_guard<std::mutex> lk(g_load_mutex);

        PFN_eglSwapBuffers next_swap = nullptr;
        PFN_eglSwapInterval next_interval = nullptr;
        PFN_eglMakeCurrent next_mc = nullptr;
        PFN_eglDestroyContext next_destroy = nullptr;
        PFN_eglGetProcAddress next_gpa = nullptr;

        // Re-patch our 5 hooked libEGL.dll IAT slots in the main executable, preserving
        // whatever targets plugin_render_angle installed (including its eglMakeCurrent and
        // eglGetProcAddress wrappers!) as our underlying real_egl* targets.
        if (exe_mod) {
            dst::win32::ForEachIatEntry(exe_mod, "libEGL.dll", self, [&](const char* name, void** slot) {
                void* cur = *slot;
                const bool usable_cur = (cur != nullptr && !dst::win32::IsAddressInModule(self, cur));
                if (std::strcmp(name, "eglSwapBuffers") == 0) {
                    if (usable_cur) next_swap = reinterpret_cast<PFN_eglSwapBuffers>(cur);
                    if (dst::win32::WriteIatSlot(slot, reinterpret_cast<void*>(&proxy_eglSwapBuffers))) {
                        ++egl_rebound;
                    }
                } else if (std::strcmp(name, "eglSwapInterval") == 0) {
                    if (usable_cur) next_interval = reinterpret_cast<PFN_eglSwapInterval>(cur);
                    if (dst::win32::WriteIatSlot(slot, reinterpret_cast<void*>(&proxy_eglSwapInterval))) {
                        ++egl_rebound;
                    }
                } else if (std::strcmp(name, "eglMakeCurrent") == 0) {
                    if (usable_cur) next_mc = reinterpret_cast<PFN_eglMakeCurrent>(cur);
                    if (dst::win32::WriteIatSlot(slot, reinterpret_cast<void*>(&proxy_eglMakeCurrent))) {
                        ++egl_rebound;
                    }
                } else if (std::strcmp(name, "eglDestroyContext") == 0) {
                    if (usable_cur) next_destroy = reinterpret_cast<PFN_eglDestroyContext>(cur);
                    if (dst::win32::WriteIatSlot(slot, reinterpret_cast<void*>(&proxy_eglDestroyContext))) {
                        ++egl_rebound;
                    }
                } else if (std::strcmp(name, "eglGetProcAddress") == 0) {
                    if (usable_cur) next_gpa = reinterpret_cast<PFN_eglGetProcAddress>(cur);
                    if (dst::win32::WriteIatSlot(slot, reinterpret_cast<void*>(&proxy_eglGetProcAddress))) {
                        ++egl_rebound;
                    }
                }
            });
        }

        auto fallback_egl = [&](auto& out, const char* name) {
            if (!out) {
                out = reinterpret_cast<std::remove_reference_t<decltype(out)>>(
                    reinterpret_cast<void*>(GetProcAddress(ds_egl, name)));
            }
        };
        fallback_egl(next_swap, "eglSwapBuffers");
        fallback_egl(next_interval, "eglSwapInterval");
        fallback_egl(next_mc, "eglMakeCurrent");
        fallback_egl(next_destroy, "eglDestroyContext");
        fallback_egl(next_gpa, "eglGetProcAddress");

        g_real_egl = ds_egl;
        g_egl_backend_gen.fetch_add(1u, std::memory_order_acq_rel);
        real_eglSwapBuffers = next_swap;
        real_eglSwapInterval = next_interval;
        real_eglMakeCurrent = next_mc;
        real_eglDestroyContext = next_destroy;
        real_eglGetProcAddress = next_gpa;

        ResolveGlesProxyLocked();

        if (real_eglMakeCurrent && real_eglSwapBuffers) {
            g_loaded.store(true, std::memory_order_release);
        }
    }

    if (g_gles_switch_backend) {
        g_gles_switch_backend(ds_gles, egl_rebound);
    }
}

EGLBoolean APIENTRY Bootstrap_EGL_Initialize(EGLDisplay dpy, EGLint* major, EGLint* minor) {
    PFN_eglInitialize orig = g_sideload_orig_init;
    RestoreSideloadBootstrapHooks();
    EGLBoolean ok = orig ? orig(dpy, major, minor) : 0;
    ReattachToSideloadedAngle();
    return ok;
}

EGLBoolean APIENTRY Bootstrap_EGL_MakeCurrent(EGLDisplay dpy, EGLSurface draw, EGLSurface read, EGLContext ctx) {
    PFN_eglMakeCurrent orig = g_sideload_orig_mc;
    RestoreSideloadBootstrapHooks();
    ReattachToSideloadedAngle();
    EGLBoolean ok = orig ? orig(dpy, draw, read, ctx) : 0;
    if (ok && ctx != nullptr) {
        g_active_ctx.store(ctx, std::memory_order_release);
        if (g_gles_ensure_init) {
            g_gles_ensure_init();
        }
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

// Called synchronously inside LdrDllNotification (under loader lock): pure in-memory IAT patch,
// zero LoadLibrary / heap / I/O / mutex calls.
void ArmSideloadEglHooks(HMODULE ds_egl_mod) {
    if (!ds_egl_mod) return;
    if (g_sideload_armed.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    g_sideload_egl_mod.store(ds_egl_mod, std::memory_order_release);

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
        ArmSideloadEglHooks(static_cast<HMODULE>(data->Loaded.DllBase));
    }
}

void InstallSideloadWatcher() {
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (ntdll) {
        auto reg_fn = reinterpret_cast<PFN_LdrRegisterDllNotification>(
            reinterpret_cast<void*>(GetProcAddress(ntdll, "LdrRegisterDllNotification")));
        g_unregister_dll_notif = reinterpret_cast<PFN_LdrUnregisterDllNotification>(
            reinterpret_cast<void*>(GetProcAddress(ntdll, "LdrUnregisterDllNotification")));
        if (reg_fn) {
            reg_fn(0, &OnDllNotification, nullptr, &g_dll_notif_cookie);
        }
    }
    if (HMODULE existing = GetModuleHandleW(L"ds_libEGL.dll")) {
        ArmSideloadEglHooks(existing);
    }
}

void* LookupHookedEglProc(const char* procname) {
    if (!procname) return nullptr;
    if (std::strcmp(procname, "eglSwapBuffers") == 0) return reinterpret_cast<void*>(&proxy_eglSwapBuffers);
    if (std::strcmp(procname, "eglSwapInterval") == 0) return reinterpret_cast<void*>(&proxy_eglSwapInterval);
    if (std::strcmp(procname, "eglMakeCurrent") == 0) return reinterpret_cast<void*>(&proxy_eglMakeCurrent);
    if (std::strcmp(procname, "eglDestroyContext") == 0) return reinterpret_cast<void*>(&proxy_eglDestroyContext);
    if (std::strcmp(procname, "eglGetProcAddress") == 0) return reinterpret_cast<void*>(&proxy_eglGetProcAddress);
    return nullptr;
}

FARPROC GetRealEglSym(const char* name) {
    EnsureLoaded();
    return g_real_egl ? GetProcAddress(g_real_egl, name) : nullptr;
}

} // namespace

extern "C" {

BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID reserved) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self_module = hinst;
        InstallSideloadWatcher();
    } else if (reason == DLL_PROCESS_DETACH && reserved == nullptr) {
        if (g_dll_notif_cookie && g_unregister_dll_notif) {
            g_unregister_dll_notif(g_dll_notif_cookie);
            g_dll_notif_cookie = nullptr;
        }
    }
    return TRUE;
}

EGLBoolean APIENTRY proxy_eglSwapBuffers(EGLDisplay dpy, EGLSurface surface) {
    DST_X86_STDCALL_ALIAS(proxy_eglSwapBuffers);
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
    DST_X86_STDCALL_ALIAS(proxy_eglSwapInterval);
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
    DST_X86_STDCALL_ALIAS(proxy_eglMakeCurrent);
    EnsureLoaded();
    // Detaching a context (ctx == nullptr) happens during Threaded Renderer handoff from the
    // main thread to the render thread; preserve tracked GL state across thread migration and
    // only reset when switching to a genuinely different non-null EGLContext.
    const EGLContext prev_ctx = g_active_ctx.load(std::memory_order_acquire);
    if (ctx != nullptr && prev_ctx != nullptr && prev_ctx != ctx) {
        if (g_gles_on_context_reset) {
            g_gles_on_context_reset();
        }
    }
    EGLBoolean ok = real_eglMakeCurrent ? real_eglMakeCurrent(dpy, draw, read, ctx) : 0;
    if (ok) {
        tl_last_interval_dpy = nullptr;
        tl_last_applied_interval = -1;
        if (ctx != nullptr) {
            g_active_ctx.store(ctx, std::memory_order_release);
            if (g_gles_ensure_init) {
                g_gles_ensure_init();
            }
        }
    }
    return ok;
}

EGLBoolean APIENTRY proxy_eglDestroyContext(EGLDisplay dpy, EGLContext ctx) {
    DST_X86_STDCALL_ALIAS(proxy_eglDestroyContext);
    EnsureLoaded();
    if (ctx != nullptr && g_active_ctx.load(std::memory_order_acquire) == ctx) {
        if (g_gles_on_context_reset) {
            g_gles_on_context_reset();
        }
        g_active_ctx.store(nullptr, std::memory_order_release);
    }
    return real_eglDestroyContext ? real_eglDestroyContext(dpy, ctx) : 0;
}

EGLProc APIENTRY proxy_eglGetProcAddress(const char* procname) {
    DST_X86_STDCALL_ALIAS(proxy_eglGetProcAddress);
    EnsureLoaded();
    EGLProc real_p = real_eglGetProcAddress ? real_eglGetProcAddress(procname) : nullptr;
    if (!real_p) {
        return nullptr;
    }
    if (void* egl_hooked = LookupHookedEglProc(procname)) {
        return reinterpret_cast<EGLProc>(egl_hooked);
    }
    if (g_gles_lookup_proc) {
        if (void* hooked = g_gles_lookup_proc(procname)) {
            return reinterpret_cast<EGLProc>(hooked);
        }
    }
    return real_p;
}

// -----------------------------------------------------------------------------
// Non-forwarded EGL 1.4 Wrappers (29)
// Real code exports (not PE forwarder strings) so DontStarveLuaJit2's
// module_enumerate_exports sees every ordinal export when rebinding IAT.
// -----------------------------------------------------------------------------

#define EGL_FWD_RET(ret_type, name, params, args, fallback_ret) \
    ret_type APIENTRY fwd_##name params { \
        DST_X86_STDCALL_ALIAS(fwd_##name); \
        using Fn = ret_type (APIENTRY*) params; \
        static std::atomic<uint32_t> cached_gen{0}; \
        static std::atomic<Fn> cached_fn{nullptr}; \
        const uint32_t cur_gen = g_egl_backend_gen.load(std::memory_order_acquire); \
        Fn fn = (cached_gen.load(std::memory_order_acquire) == cur_gen) \
                    ? cached_fn.load(std::memory_order_acquire) \
                    : nullptr; \
        if (!fn) { \
            fn = reinterpret_cast<Fn>(reinterpret_cast<void*>(GetRealEglSym(#name))); \
            if (fn) { \
                cached_fn.store(fn, std::memory_order_release); \
                cached_gen.store(cur_gen, std::memory_order_release); \
            } \
        } \
        return fn ? fn args : static_cast<ret_type>(fallback_ret); \
    }

#include "angle_egl_forwards.inc"

#undef EGL_FWD_RET

} // extern "C"

#endif // _WIN32
