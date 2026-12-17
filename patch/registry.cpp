#include "registry.h"
#include "engine_opt/engine_opt_patch.h"
#include "../platform/host.h"
#if !defined(DST_DISABLE_FPS_UNLOCK) && !defined(DST_BATCH_ONLY)
#include "fps_unlock/fps_unlock_patch.h"
#endif
#if !defined(DST_DISABLE_ANIM_INTERP) && !defined(DST_BATCH_ONLY)
#include "../platform/sidecar_loader.h"
#endif

#include <chrono>
#include <cstdint>
#include <cstring>
#include <string>

namespace dst::patches {

namespace {

uint64_t g_status_frame = 0;
std::string g_last_batch_mode;
bool g_last_anim_requested = false;
bool g_last_anim_loaded = false;
bool g_last_anim_failed = false;
std::string g_last_anim_reason;
int g_last_fps_limit = -999;
bool g_last_fps_active = false;
std::string g_last_fps_reason;
bool g_status_initialized = false;
std::chrono::steady_clock::time_point g_last_status_write{};

void SyncNativeStatus(bool force) {
    const char* batch_mode = dst::batch::GetCurrentModeName();
#if !defined(DST_DISABLE_ANIM_INTERP) && !defined(DST_BATCH_ONLY)
    const dst::sidecar::AnimInterpStatus anim = dst::sidecar::GetAnimInterpStatus();
    const bool anim_requested = anim.requested;
    const bool anim_loaded = anim.loaded;
    const bool anim_failed = anim.failed;
    const char* anim_reason = anim.reason;
#else
    const bool anim_requested = false;
    const bool anim_loaded = false;
    const bool anim_failed = false;
    const char* anim_reason = "disabled";
#endif
#if !defined(DST_DISABLE_FPS_UNLOCK) && !defined(DST_BATCH_ONLY)
    const dst::fps::FpsUnlockStatus fps = dst::fps::GetStatus();
    const int fps_limit = fps.limit;
    const bool fps_active = fps.active;
    const char* fps_reason = fps.reason;
#else
    const int fps_limit = 60;
    const bool fps_active = false;
    const char* fps_reason = "disabled";
#endif
    const std::string mode_str = batch_mode ? batch_mode : "";
    const std::string reason_str = anim_reason ? anim_reason : "";
    const std::string fps_reason_str = fps_reason ? fps_reason : "";

    const bool changed =
        !g_status_initialized ||
        mode_str != g_last_batch_mode ||
        anim_requested != g_last_anim_requested ||
        anim_loaded != g_last_anim_loaded ||
        anim_failed != g_last_anim_failed ||
        reason_str != g_last_anim_reason ||
        fps_limit != g_last_fps_limit ||
        fps_active != g_last_fps_active ||
        fps_reason_str != g_last_fps_reason;

    if (!force && !changed) return;

    g_status_initialized = true;
    g_last_batch_mode = mode_str;
    g_last_anim_requested = anim_requested;
    g_last_anim_loaded = anim_loaded;
    g_last_anim_failed = anim_failed;
    g_last_anim_reason = reason_str;
    g_last_fps_limit = fps_limit;
    g_last_fps_active = fps_active;
    g_last_fps_reason = fps_reason_str;
    g_last_status_write = std::chrono::steady_clock::now();

    dst::host::WriteNativeStatus(
        batch_mode,
        anim_requested, anim_loaded, anim_failed, anim_reason,
        fps_limit, fps_active, fps_reason);
}

} // namespace

void OnInit() {
    dst::batch::Init();
    dst::engine_opt::Init();
#if !defined(DST_DISABLE_ANIM_INTERP) && !defined(DST_BATCH_ONLY)
    dst::sidecar::Init();
#endif
#if !defined(DST_DISABLE_FPS_UNLOCK) && !defined(DST_BATCH_ONLY)
    dst::fps::Init();
#endif
    SyncNativeStatus(true);
}

void OnEndOfFrame() {
    dst::batch::OnEndOfFrame();
#if !defined(DST_DISABLE_ANIM_INTERP) && !defined(DST_BATCH_ONLY)
    dst::sidecar::OnEndOfFrame();
#endif
#if !defined(DST_DISABLE_FPS_UNLOCK) && !defined(DST_BATCH_ONLY)
    dst::fps::OnEndOfFrame();
#endif
    const uint64_t frame = ++g_status_frame;
    if (frame % 30u == 0u) {
        const auto now = std::chrono::steady_clock::now();
        const bool heartbeat_due = !g_status_initialized ||
            std::chrono::duration<double>(now - g_last_status_write).count() >= 2.0;
        SyncNativeStatus(heartbeat_due);
    }
}

void OnContextReset() {
    dst::engine_opt::OnContextReset();
    dst::batch::OnContextReset();
}

void* LookupHookedGLProc(const char* symbol) {
    if (!symbol) return nullptr;

    struct HookEntry {
        const char* name;
        void* fn;
    };
    static const HookEntry kHooks[] = {
        { "glActiveTexture", reinterpret_cast<void*>(&Hook_glActiveTexture) },
        { "glActiveTextureARB", reinterpret_cast<void*>(&Hook_glActiveTexture) },
        { "glBindTexture", reinterpret_cast<void*>(&Hook_glBindTexture) },
        { "glDeleteTextures", reinterpret_cast<void*>(&Hook_glDeleteTextures) },
        { "glTexImage2D", reinterpret_cast<void*>(&Hook_glTexImage2D) },
        { "glTexSubImage2D", reinterpret_cast<void*>(&Hook_glTexSubImage2D) },
        { "glCompressedTexImage2D", reinterpret_cast<void*>(&Hook_glCompressedTexImage2D) },
        { "glCompressedTexImage2DARB", reinterpret_cast<void*>(&Hook_glCompressedTexImage2D) },
        { "glCompressedTexSubImage2D", reinterpret_cast<void*>(&Hook_glCompressedTexSubImage2D) },
        { "glCompressedTexSubImage2DARB", reinterpret_cast<void*>(&Hook_glCompressedTexSubImage2D) },
        { "glCreateShader", reinterpret_cast<void*>(&Hook_glCreateShader) },
        { "glCreateShaderObjectARB", reinterpret_cast<void*>(&Hook_glCreateShader) },
        { "glShaderSource", reinterpret_cast<void*>(&Hook_glShaderSource) },
        { "glShaderSourceARB", reinterpret_cast<void*>(&Hook_glShaderSource) },
        { "glDeleteShader", reinterpret_cast<void*>(&Hook_glDeleteShader) },
        { "glCreateProgram", reinterpret_cast<void*>(&Hook_glCreateProgram) },
        { "glCreateProgramObjectARB", reinterpret_cast<void*>(&Hook_glCreateProgram) },
        { "glAttachShader", reinterpret_cast<void*>(&Hook_glAttachShader) },
        { "glAttachObjectARB", reinterpret_cast<void*>(&Hook_glAttachShader) },
        { "glLinkProgram", reinterpret_cast<void*>(&Hook_glLinkProgram) },
        { "glLinkProgramARB", reinterpret_cast<void*>(&Hook_glLinkProgram) },
        { "glDeleteProgram", reinterpret_cast<void*>(&Hook_glDeleteProgram) },
        { "glUseProgram", reinterpret_cast<void*>(&Hook_glUseProgram) },
        { "glUseProgramObjectARB", reinterpret_cast<void*>(&Hook_glUseProgram) },
        { "glGetUniformLocation", reinterpret_cast<void*>(&Hook_glGetUniformLocation) },
        { "glGetUniformLocationARB", reinterpret_cast<void*>(&Hook_glGetUniformLocation) },
        { "glGetAttribLocation", reinterpret_cast<void*>(&Hook_glGetAttribLocation) },
        { "glGetAttribLocationARB", reinterpret_cast<void*>(&Hook_glGetAttribLocation) },
        { "glUniform1i", reinterpret_cast<void*>(&Hook_glUniform1i) },
        { "glUniform1iARB", reinterpret_cast<void*>(&Hook_glUniform1i) },
        { "glUniform1iv", reinterpret_cast<void*>(&Hook_glUniform1iv) },
        { "glUniform1ivARB", reinterpret_cast<void*>(&Hook_glUniform1iv) },
        { "glUniform1f", reinterpret_cast<void*>(&Hook_glUniform1f) },
        { "glUniform1fARB", reinterpret_cast<void*>(&Hook_glUniform1f) },
        { "glUniform1fv", reinterpret_cast<void*>(&Hook_glUniform1fv) },
        { "glUniform1fvARB", reinterpret_cast<void*>(&Hook_glUniform1fv) },
        { "glUniform2fv", reinterpret_cast<void*>(&Hook_glUniform2fv) },
        { "glUniform2fvARB", reinterpret_cast<void*>(&Hook_glUniform2fv) },
        { "glUniform3f", reinterpret_cast<void*>(&Hook_glUniform3f) },
        { "glUniform3fARB", reinterpret_cast<void*>(&Hook_glUniform3f) },
        { "glUniform3fv", reinterpret_cast<void*>(&Hook_glUniform3fv) },
        { "glUniform3fvARB", reinterpret_cast<void*>(&Hook_glUniform3fv) },
        { "glUniform4f", reinterpret_cast<void*>(&Hook_glUniform4f) },
        { "glUniform4fARB", reinterpret_cast<void*>(&Hook_glUniform4f) },
        { "glUniform4fv", reinterpret_cast<void*>(&Hook_glUniform4fv) },
        { "glUniform4fvARB", reinterpret_cast<void*>(&Hook_glUniform4fv) },
        { "glUniformMatrix4fv", reinterpret_cast<void*>(&Hook_glUniformMatrix4fv) },
        { "glUniformMatrix4fvARB", reinterpret_cast<void*>(&Hook_glUniformMatrix4fv) },
        { "glBindBuffer", reinterpret_cast<void*>(&Hook_glBindBuffer) },
        { "glBindBufferARB", reinterpret_cast<void*>(&Hook_glBindBuffer) },
        { "glBufferData", reinterpret_cast<void*>(&Hook_glBufferData) },
        { "glBufferDataARB", reinterpret_cast<void*>(&Hook_glBufferData) },
        { "glBufferSubData", reinterpret_cast<void*>(&Hook_glBufferSubData) },
        { "glBufferSubDataARB", reinterpret_cast<void*>(&Hook_glBufferSubData) },
        { "glMapBuffer", reinterpret_cast<void*>(&Hook_glMapBuffer) },
        { "glMapBufferARB", reinterpret_cast<void*>(&Hook_glMapBuffer) },
        { "glMapBufferOES", reinterpret_cast<void*>(&Hook_glMapBuffer) },
        { "glUnmapBuffer", reinterpret_cast<void*>(&Hook_glUnmapBuffer) },
        { "glUnmapBufferARB", reinterpret_cast<void*>(&Hook_glUnmapBuffer) },
        { "glUnmapBufferOES", reinterpret_cast<void*>(&Hook_glUnmapBuffer) },
        { "glDeleteBuffers", reinterpret_cast<void*>(&Hook_glDeleteBuffers) },
        { "glDeleteBuffersARB", reinterpret_cast<void*>(&Hook_glDeleteBuffers) },
        { "glBindVertexArray", reinterpret_cast<void*>(&Hook_glBindVertexArray) },
        { "glBindVertexArrayARB", reinterpret_cast<void*>(&Hook_glBindVertexArray) },
        { "glBindVertexArrayAPPLE", reinterpret_cast<void*>(&Hook_glBindVertexArray) },
        { "glBindVertexArrayOES", reinterpret_cast<void*>(&Hook_glBindVertexArray) },
        { "glVertexAttribPointer", reinterpret_cast<void*>(&Hook_glVertexAttribPointer) },
        { "glVertexAttribPointerARB", reinterpret_cast<void*>(&Hook_glVertexAttribPointer) },
        { "glEnableVertexAttribArray", reinterpret_cast<void*>(&Hook_glEnableVertexAttribArray) },
        { "glEnableVertexAttribArrayARB", reinterpret_cast<void*>(&Hook_glEnableVertexAttribArray) },
        { "glDisableVertexAttribArray", reinterpret_cast<void*>(&Hook_glDisableVertexAttribArray) },
        { "glDisableVertexAttribArrayARB", reinterpret_cast<void*>(&Hook_glDisableVertexAttribArray) },
        { "glBlendFunc", reinterpret_cast<void*>(&Hook_glBlendFunc) },
        { "glBlendFuncSeparate", reinterpret_cast<void*>(&Hook_glBlendFuncSeparate) },
        { "glBlendFuncSeparateEXT", reinterpret_cast<void*>(&Hook_glBlendFuncSeparate) },
        { "glEnable", reinterpret_cast<void*>(&Hook_glEnable) },
        { "glDisable", reinterpret_cast<void*>(&Hook_glDisable) },
        { "glDepthMask", reinterpret_cast<void*>(&Hook_glDepthMask) },
        { "glDepthFunc", reinterpret_cast<void*>(&Hook_glDepthFunc) },
        { "glColorMask", reinterpret_cast<void*>(&Hook_glColorMask) },
        { "glClear", reinterpret_cast<void*>(&Hook_glClear) },
        { "glScissor", reinterpret_cast<void*>(&Hook_glScissor) },
        { "glViewport", reinterpret_cast<void*>(&Hook_glViewport) },
        { "glBindFramebuffer", reinterpret_cast<void*>(&Hook_glBindFramebuffer) },
        { "glBindFramebufferEXT", reinterpret_cast<void*>(&Hook_glBindFramebuffer) },
        { "glBindFramebufferOES", reinterpret_cast<void*>(&Hook_glBindFramebuffer) },
        { "glFramebufferTexture2D", reinterpret_cast<void*>(&Hook_glFramebufferTexture2D) },
        { "glFramebufferTexture2DEXT", reinterpret_cast<void*>(&Hook_glFramebufferTexture2D) },
        { "glFramebufferTexture2DOES", reinterpret_cast<void*>(&Hook_glFramebufferTexture2D) },
        { "glFinish", reinterpret_cast<void*>(&Hook_glFinish) },
        { "glFlush", reinterpret_cast<void*>(&Hook_glFlush) },
        { "glDrawElements", reinterpret_cast<void*>(&Hook_glDrawElements) },
        { "glDrawArrays", reinterpret_cast<void*>(&Hook_glDrawArrays) },
    };

    for (const auto& h : kHooks) {
        if (std::strcmp(symbol, h.name) == 0) {
            return h.fn;
        }
    }
    return nullptr;
}

} // namespace dst::patches
