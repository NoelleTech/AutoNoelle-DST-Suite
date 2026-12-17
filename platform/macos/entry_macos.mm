#include "../gl_api.h"
#include "../host.h"
#include "../../patch/registry.h"

#include <dlfcn.h>
#include <objc/message.h>
#include <objc/runtime.h>

#define DYLD_INTERPOSE(_replacement, _replacee) \
    __attribute__((used)) static struct { \
        const void* replacement; \
        const void* replacee; \
    } _interpose_##_replacee __attribute__((section("__DATA,__interpose"))) = { \
        (const void*)(unsigned long)&_replacement, \
        (const void*)(unsigned long)&_replacee \
    };

namespace dst::gl {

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

void EnsureContextFunctionsLoaded() {
    // Resolved once in PlatformInit() via OpenGL.framework on macOS.
}

} // namespace dst::gl

namespace {

using PFN_dlsym = void* (*)(void*, const char*);
PFN_dlsym real_dlsym = nullptr;
void* g_gl_lib = nullptr;
IMP orig_NSOpenGL_flushBuffer = nullptr;

template <typename Fn>
void ResolveGLSym(Fn& out, const char* name, const char* fallback = nullptr) {
    if (out) return;
    void* p = real_dlsym(g_gl_lib, name);
    if (!p && fallback) p = real_dlsym(g_gl_lib, fallback);
    if (!p) p = real_dlsym(RTLD_NEXT, name);
    if (!p && fallback) p = real_dlsym(RTLD_NEXT, fallback);
    out = reinterpret_cast<Fn>(p);
}

void swizzled_NSOpenGL_flushBuffer(id self, SEL _cmd) {
    dst::patches::OnEndOfFrame();
    if (orig_NSOpenGL_flushBuffer) {
        reinterpret_cast<void (*)(id, SEL)>(orig_NSOpenGL_flushBuffer)(self, _cmd);
    }
}

void InstallFlushBufferHook() {
    Class cls = objc_getClass("NSOpenGLContext");
    if (!cls) return;
    SEL sel = sel_registerName("flushBuffer");
    Method m = class_getInstanceMethod(cls, sel);
    if (m) {
        orig_NSOpenGL_flushBuffer = method_setImplementation(m, reinterpret_cast<IMP>(swizzled_NSOpenGL_flushBuffer));
        dst::host::LogMsg("[DSTBatch] Hooked -[NSOpenGLContext flushBuffer]");
    }
}

void* my_dlsym(void* handle, const char* symbol) {
    dst::host::EnsureInit();
    if (!symbol) return real_dlsym(handle, symbol);
    if (void* hooked = dst::patches::LookupHookedGLProc(symbol)) {
        return hooked;
    }
    return real_dlsym(handle, symbol);
}

} // namespace

namespace dst::host {

void PlatformInit() {
    real_dlsym = dlsym;
    g_gl_lib = dlopen("/System/Library/Frameworks/OpenGL.framework/Versions/Current/OpenGL", RTLD_LAZY | RTLD_LOCAL);
    if (!g_gl_lib) {
        g_gl_lib = dlopen("/System/Library/Frameworks/OpenGL.framework/Libraries/libGL.dylib", RTLD_LAZY | RTLD_LOCAL);
    }

    using namespace dst::gl;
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
    ResolveGLSym(real_glDeleteVertexArrays, "glDeleteVertexArrays", "glDeleteVertexArraysAPPLE");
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
    ResolveGLSym(real_glBindFramebuffer, "glBindFramebuffer", "glBindFramebufferEXT");
    ResolveGLSym(real_glGenFramebuffers, "glGenFramebuffers", "glGenFramebuffersEXT");
    ResolveGLSym(real_glDeleteFramebuffers, "glDeleteFramebuffers", "glDeleteFramebuffersEXT");
    ResolveGLSym(real_glFramebufferTexture2D, "glFramebufferTexture2D", "glFramebufferTexture2DEXT");
    ResolveGLSym(real_glCheckFramebufferStatus, "glCheckFramebufferStatus", "glCheckFramebufferStatusEXT");
    ResolveGLSym(real_glGenerateMipmap, "glGenerateMipmap", "glGenerateMipmapEXT");
    ResolveGLSym(real_glBlendFuncSeparate, "glBlendFuncSeparate", "glBlendFuncSeparateEXT");
    ResolveGLSym(real_glMapBufferRange, "glMapBufferRange");
    ResolveGLSym(real_glGenSamplers, "glGenSamplers");
    ResolveGLSym(real_glDeleteSamplers, "glDeleteSamplers");
    ResolveGLSym(real_glBindSampler, "glBindSampler");
    ResolveGLSym(real_glSamplerParameteri, "glSamplerParameteri");
    ResolveGLSym(real_glCompressedTexImage3D, "glCompressedTexImage3D", "glCompressedTexImage3DARB");
    ResolveGLSym(real_glCompressedTexSubImage3D, "glCompressedTexSubImage3D", "glCompressedTexSubImage3DARB");
    ResolveGLSym(real_glVertexAttribDivisor, "glVertexAttribDivisor", "glVertexAttribDivisorARB");
    ResolveGLSym(real_glMultiDrawArraysIndirectEXT, "glMultiDrawArraysIndirect", "glMultiDrawArraysIndirectEXT");
    ResolveGLSym(real_glMultiDrawArraysANGLE, "glMultiDrawArraysANGLE", "glMultiDrawArraysEXT");
    ResolveGLSym(real_glMultiDrawArraysInstancedBaseInstanceANGLE, "glMultiDrawArraysInstancedBaseInstanceANGLE");
    ResolveGLSym(real_glCopyBufferSubData, "glCopyBufferSubData");

    InstallFlushBufferHook();
}

} // namespace dst::host

using namespace dst::patches;
DYLD_INTERPOSE(my_dlsym, dlsym)
DYLD_INTERPOSE(Hook_glDrawElements, glDrawElements)
DYLD_INTERPOSE(Hook_glDrawArrays, glDrawArrays)
DYLD_INTERPOSE(Hook_glBindTexture, glBindTexture)
DYLD_INTERPOSE(Hook_glDeleteTextures, glDeleteTextures)
DYLD_INTERPOSE(Hook_glTexImage2D, glTexImage2D)
DYLD_INTERPOSE(Hook_glTexSubImage2D, glTexSubImage2D)
DYLD_INTERPOSE(Hook_glBlendFunc, glBlendFunc)
DYLD_INTERPOSE(Hook_glEnable, glEnable)
DYLD_INTERPOSE(Hook_glDisable, glDisable)
DYLD_INTERPOSE(Hook_glDepthMask, glDepthMask)
DYLD_INTERPOSE(Hook_glDepthFunc, glDepthFunc)
DYLD_INTERPOSE(Hook_glColorMask, glColorMask)
DYLD_INTERPOSE(Hook_glClear, glClear)
DYLD_INTERPOSE(Hook_glScissor, glScissor)
DYLD_INTERPOSE(Hook_glViewport, glViewport)
DYLD_INTERPOSE(Hook_glFinish, glFinish)
DYLD_INTERPOSE(Hook_glFlush, glFlush)
