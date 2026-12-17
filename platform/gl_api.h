#pragma once

#include <cstddef>

#if defined(_WIN32)
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #include <windows.h>
    #include <GL/gl.h>
    #define DST_GL_APIENTRY APIENTRY

    using GLchar = char;
    using GLintptr = std::ptrdiff_t;
    using GLsizeiptr = std::ptrdiff_t;

    #ifndef GL_ARRAY_BUFFER
        #define GL_ARRAY_BUFFER 0x8892
    #endif
    #ifndef GL_ELEMENT_ARRAY_BUFFER
        #define GL_ELEMENT_ARRAY_BUFFER 0x8893
    #endif
    #ifndef GL_READ_ONLY
        #define GL_READ_ONLY 0x88B8
    #endif
    #ifndef GL_STATIC_DRAW
        #define GL_STATIC_DRAW 0x88E4
    #endif
    #ifndef GL_STREAM_DRAW
        #define GL_STREAM_DRAW 0x88E0
    #endif
    #ifndef GL_DYNAMIC_DRAW
        #define GL_DYNAMIC_DRAW 0x88E8
    #endif
    #ifndef GL_CLAMP_TO_EDGE
        #define GL_CLAMP_TO_EDGE 0x812F
    #endif
    #ifndef GL_TEXTURE_BASE_LEVEL
        #define GL_TEXTURE_BASE_LEVEL 0x813C
    #endif
    #ifndef GL_TEXTURE_MAX_LEVEL
        #define GL_TEXTURE_MAX_LEVEL 0x813D
    #endif
    #ifndef GL_COMPRESSED_RGBA_S3TC_DXT5_EXT
        #define GL_COMPRESSED_RGBA_S3TC_DXT5_EXT 0x83F3
    #endif
    #ifndef GL_FRAMEBUFFER
        #define GL_FRAMEBUFFER 0x8D40
    #endif
    #ifndef GL_FRAMEBUFFER_BINDING
        #define GL_FRAMEBUFFER_BINDING 0x8CA6
    #endif
    #ifndef GL_COLOR_ATTACHMENT0
        #define GL_COLOR_ATTACHMENT0 0x8CE0
    #endif
    #ifndef GL_FRAMEBUFFER_COMPLETE
        #define GL_FRAMEBUFFER_COMPLETE 0x8CD5
    #endif
    #ifndef GL_RGBA8
        #define GL_RGBA8 0x8058
    #endif
    #ifndef GL_TEXTURE0
        #define GL_TEXTURE0 0x84C0
    #endif
    #ifndef GL_TEXTURE6
        #define GL_TEXTURE6 0x84C6
    #endif
    #ifndef GL_TEXTURE15
        #define GL_TEXTURE15 0x84CF
    #endif
    #ifndef GL_VERTEX_SHADER
        #define GL_VERTEX_SHADER 0x8B31
    #endif
    #ifndef GL_FRAGMENT_SHADER
        #define GL_FRAGMENT_SHADER 0x8B30
    #endif
    #ifndef GL_COMPILE_STATUS
        #define GL_COMPILE_STATUS 0x8B81
    #endif
    #ifndef GL_LINK_STATUS
        #define GL_LINK_STATUS 0x8B82
    #endif
    #ifndef GL_ARRAY_BUFFER_BINDING
        #define GL_ARRAY_BUFFER_BINDING 0x8894
    #endif
    #ifndef GL_ELEMENT_ARRAY_BUFFER_BINDING
        #define GL_ELEMENT_ARRAY_BUFFER_BINDING 0x8895
    #endif
#elif defined(__APPLE__)
    #ifndef GL_SILENCE_DEPRECATION
        #define GL_SILENCE_DEPRECATION 1
    #endif
    #include <OpenGL/OpenGL.h>
    #include <OpenGL/gl.h>
    #include <OpenGL/glext.h>
    #define DST_GL_APIENTRY
#else
    #include <GL/gl.h>
    #include <GL/glext.h>
    #define DST_GL_APIENTRY
#endif

#ifndef GL_MAX_TEXTURE_IMAGE_UNITS
    #define GL_MAX_TEXTURE_IMAGE_UNITS 0x8872
#endif
#ifndef GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS
    #define GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS 0x8B4D
#endif
#ifndef GL_MAX_ARRAY_TEXTURE_LAYERS
    #define GL_MAX_ARRAY_TEXTURE_LAYERS 0x88FF
#endif
#ifndef GL_TEXTURE_2D_ARRAY
    #define GL_TEXTURE_2D_ARRAY 0x8C1A
#endif
#ifndef GL_MAP_WRITE_BIT
    #define GL_MAP_WRITE_BIT 0x0002
#endif
#ifndef GL_MAP_INVALIDATE_RANGE_BIT
    #define GL_MAP_INVALIDATE_RANGE_BIT 0x0004
#endif
#ifndef GL_MAP_INVALIDATE_BUFFER_BIT
    #define GL_MAP_INVALIDATE_BUFFER_BIT 0x0008
#endif
#ifndef GL_MAP_UNSYNCHRONIZED_BIT
    #define GL_MAP_UNSYNCHRONIZED_BIT 0x0020
#endif
#ifndef GL_DRAW_INDIRECT_BUFFER
    #define GL_DRAW_INDIRECT_BUFFER 0x8F3F
#endif
#ifndef GL_COPY_READ_BUFFER
    #define GL_COPY_READ_BUFFER 0x8F36
#endif
#ifndef GL_COPY_WRITE_BUFFER
    #define GL_COPY_WRITE_BUFFER 0x8F37
#endif

namespace dst::gl {

// -----------------------------------------------------------------------------
// GL 1.2+ / ARB / EXT Function Pointer Types & Declarations (45 functions)
// -----------------------------------------------------------------------------

using PFN_glMapBuffer = void* (DST_GL_APIENTRY*)(GLenum, GLenum);
using PFN_glUnmapBuffer = GLboolean (DST_GL_APIENTRY*)(GLenum);
using PFN_glBindBuffer = void (DST_GL_APIENTRY*)(GLenum, GLuint);
using PFN_glBufferData = void (DST_GL_APIENTRY*)(GLenum, GLsizeiptr, const GLvoid*, GLenum);
using PFN_glBufferSubData = void (DST_GL_APIENTRY*)(GLenum, GLintptr, GLsizeiptr, const GLvoid*);
using PFN_glGenBuffers = void (DST_GL_APIENTRY*)(GLsizei, GLuint*);
using PFN_glDeleteBuffers = void (DST_GL_APIENTRY*)(GLsizei, const GLuint*);
using PFN_glVertexAttribPointer = void (DST_GL_APIENTRY*)(GLuint, GLint, GLenum, GLboolean, GLsizei, const GLvoid*);
using PFN_glEnableVertexAttribArray = void (DST_GL_APIENTRY*)(GLuint);
using PFN_glDisableVertexAttribArray = void (DST_GL_APIENTRY*)(GLuint);
using PFN_glBindVertexArray = void (DST_GL_APIENTRY*)(GLuint);
using PFN_glGenVertexArrays = void (DST_GL_APIENTRY*)(GLsizei, GLuint*);
using PFN_glDeleteVertexArrays = void (DST_GL_APIENTRY*)(GLsizei, const GLuint*);
using PFN_glGenVertexArraysAPPLE = void (DST_GL_APIENTRY*)(GLsizei, GLuint*);
using PFN_glBindVertexArrayAPPLE = void (DST_GL_APIENTRY*)(GLuint);
using PFN_glUseProgram = void (DST_GL_APIENTRY*)(GLuint);
using PFN_glCreateShader = GLuint (DST_GL_APIENTRY*)(GLenum);
using PFN_glShaderSource = void (DST_GL_APIENTRY*)(GLuint, GLsizei, const GLchar* const*, const GLint*);
using PFN_glCompileShader = void (DST_GL_APIENTRY*)(GLuint);
using PFN_glGetShaderiv = void (DST_GL_APIENTRY*)(GLuint, GLenum, GLint*);
using PFN_glGetShaderInfoLog = void (DST_GL_APIENTRY*)(GLuint, GLsizei, GLsizei*, GLchar*);
using PFN_glCreateProgram = GLuint (DST_GL_APIENTRY*)(void);
using PFN_glAttachShader = void (DST_GL_APIENTRY*)(GLuint, GLuint);
using PFN_glLinkProgram = void (DST_GL_APIENTRY*)(GLuint);
using PFN_glGetProgramiv = void (DST_GL_APIENTRY*)(GLuint, GLenum, GLint*);
using PFN_glGetProgramInfoLog = void (DST_GL_APIENTRY*)(GLuint, GLsizei, GLsizei*, GLchar*);
using PFN_glDeleteProgram = void (DST_GL_APIENTRY*)(GLuint);
using PFN_glDeleteShader = void (DST_GL_APIENTRY*)(GLuint);
using PFN_glBindAttribLocation = void (DST_GL_APIENTRY*)(GLuint, GLuint, const GLchar*);
using PFN_glGetUniformLocation = GLint (DST_GL_APIENTRY*)(GLuint, const GLchar*);
using PFN_glGetAttribLocation = GLint (DST_GL_APIENTRY*)(GLuint, const GLchar*);
using PFN_glUniform1i = void (DST_GL_APIENTRY*)(GLint, GLint);
using PFN_glUniform1iv = void (DST_GL_APIENTRY*)(GLint, GLsizei, const GLint*);
using PFN_glUniform1f = void (DST_GL_APIENTRY*)(GLint, GLfloat);
using PFN_glUniform1fv = void (DST_GL_APIENTRY*)(GLint, GLsizei, const GLfloat*);
using PFN_glUniform2fv = void (DST_GL_APIENTRY*)(GLint, GLsizei, const GLfloat*);
using PFN_glUniform3f = void (DST_GL_APIENTRY*)(GLint, GLfloat, GLfloat, GLfloat);
using PFN_glUniform3fv = void (DST_GL_APIENTRY*)(GLint, GLsizei, const GLfloat*);
using PFN_glUniform4f = void (DST_GL_APIENTRY*)(GLint, GLfloat, GLfloat, GLfloat, GLfloat);
using PFN_glUniform4fv = void (DST_GL_APIENTRY*)(GLint, GLsizei, const GLfloat*);
using PFN_glUniformMatrix4fv = void (DST_GL_APIENTRY*)(GLint, GLsizei, GLboolean, const GLfloat*);
using PFN_glActiveTexture = void (DST_GL_APIENTRY*)(GLenum);
using PFN_glCompressedTexImage2D = void (DST_GL_APIENTRY*)(GLenum, GLint, GLenum, GLsizei, GLsizei, GLint, GLsizei, const GLvoid*);
using PFN_glCompressedTexSubImage2D = void (DST_GL_APIENTRY*)(GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLsizei, const GLvoid*);
using PFN_glBindFramebuffer = void (DST_GL_APIENTRY*)(GLenum, GLuint);
using PFN_glGenFramebuffers = void (DST_GL_APIENTRY*)(GLsizei, GLuint*);
using PFN_glDeleteFramebuffers = void (DST_GL_APIENTRY*)(GLsizei, const GLuint*);
using PFN_glFramebufferTexture2D = void (DST_GL_APIENTRY*)(GLenum, GLenum, GLenum, GLuint, GLint);
using PFN_glCheckFramebufferStatus = GLenum (DST_GL_APIENTRY*)(GLenum);
using PFN_glGenerateMipmap = void (DST_GL_APIENTRY*)(GLenum);
using PFN_glBlendFuncSeparate = void (DST_GL_APIENTRY*)(GLenum, GLenum, GLenum, GLenum);
using PFN_glMapBufferRange = void* (DST_GL_APIENTRY*)(GLenum, GLintptr, GLsizeiptr, GLbitfield);
using PFN_glGenSamplers = void (DST_GL_APIENTRY*)(GLsizei, GLuint*);
using PFN_glDeleteSamplers = void (DST_GL_APIENTRY*)(GLsizei, const GLuint*);
using PFN_glBindSampler = void (DST_GL_APIENTRY*)(GLuint, GLuint);
using PFN_glSamplerParameteri = void (DST_GL_APIENTRY*)(GLuint, GLenum, GLint);
using PFN_glCompressedTexImage3D = void (DST_GL_APIENTRY*)(GLenum, GLint, GLenum, GLsizei, GLsizei, GLsizei, GLint, GLsizei, const GLvoid*);
using PFN_glCompressedTexSubImage3D = void (DST_GL_APIENTRY*)(GLenum, GLint, GLint, GLint, GLint, GLsizei, GLsizei, GLsizei, GLenum, GLsizei, const GLvoid*);
using PFN_glVertexAttribDivisor = void (DST_GL_APIENTRY*)(GLuint, GLuint);
using PFN_glMultiDrawArraysIndirectEXT = void (DST_GL_APIENTRY*)(GLenum, const void*, GLsizei, GLsizei);
using PFN_glMultiDrawArraysANGLE = void (DST_GL_APIENTRY*)(GLenum, const GLint*, const GLsizei*, GLsizei);
using PFN_glMultiDrawArraysInstancedBaseInstanceANGLE = void (DST_GL_APIENTRY*)(GLenum, const GLint*, const GLsizei*, const GLsizei*, const GLuint*, GLsizei);
using PFN_glCopyBufferSubData = void (DST_GL_APIENTRY*)(GLenum, GLenum, GLintptr, GLintptr, GLsizeiptr);

extern PFN_glMapBuffer real_glMapBuffer;
extern PFN_glUnmapBuffer real_glUnmapBuffer;
extern PFN_glBindBuffer real_glBindBuffer;
extern PFN_glBufferData real_glBufferData;
extern PFN_glBufferSubData real_glBufferSubData;
extern PFN_glGenBuffers real_glGenBuffers;
extern PFN_glDeleteBuffers real_glDeleteBuffers;
extern PFN_glVertexAttribPointer real_glVertexAttribPointer;
extern PFN_glEnableVertexAttribArray real_glEnableVertexAttribArray;
extern PFN_glDisableVertexAttribArray real_glDisableVertexAttribArray;
extern PFN_glBindVertexArray real_glBindVertexArray;
extern PFN_glGenVertexArrays real_glGenVertexArrays;
extern PFN_glDeleteVertexArrays real_glDeleteVertexArrays;
extern PFN_glGenVertexArraysAPPLE real_glGenVertexArraysAPPLE;
extern PFN_glBindVertexArrayAPPLE real_glBindVertexArrayAPPLE;
extern PFN_glUseProgram real_glUseProgram;
extern PFN_glCreateShader real_glCreateShader;
extern PFN_glShaderSource real_glShaderSource;
extern PFN_glCompileShader real_glCompileShader;
extern PFN_glGetShaderiv real_glGetShaderiv;
extern PFN_glGetShaderInfoLog real_glGetShaderInfoLog;
extern PFN_glCreateProgram real_glCreateProgram;
extern PFN_glAttachShader real_glAttachShader;
extern PFN_glLinkProgram real_glLinkProgram;
extern PFN_glGetProgramiv real_glGetProgramiv;
extern PFN_glGetProgramInfoLog real_glGetProgramInfoLog;
extern PFN_glDeleteProgram real_glDeleteProgram;
extern PFN_glDeleteShader real_glDeleteShader;
extern PFN_glBindAttribLocation real_glBindAttribLocation;
extern PFN_glGetUniformLocation real_glGetUniformLocation;
extern PFN_glGetAttribLocation real_glGetAttribLocation;
extern PFN_glUniform1i real_glUniform1i;
extern PFN_glUniform1iv real_glUniform1iv;
extern PFN_glUniform1f real_glUniform1f;
extern PFN_glUniform1fv real_glUniform1fv;
extern PFN_glUniform2fv real_glUniform2fv;
extern PFN_glUniform3f real_glUniform3f;
extern PFN_glUniform3fv real_glUniform3fv;
extern PFN_glUniform4f real_glUniform4f;
extern PFN_glUniform4fv real_glUniform4fv;
extern PFN_glUniformMatrix4fv real_glUniformMatrix4fv;
extern PFN_glActiveTexture real_glActiveTexture;
extern PFN_glCompressedTexImage2D real_glCompressedTexImage2D;
extern PFN_glCompressedTexSubImage2D real_glCompressedTexSubImage2D;
extern PFN_glBindFramebuffer real_glBindFramebuffer;
extern PFN_glGenFramebuffers real_glGenFramebuffers;
extern PFN_glDeleteFramebuffers real_glDeleteFramebuffers;
extern PFN_glFramebufferTexture2D real_glFramebufferTexture2D;
extern PFN_glCheckFramebufferStatus real_glCheckFramebufferStatus;
extern PFN_glGenerateMipmap real_glGenerateMipmap;
extern PFN_glBlendFuncSeparate real_glBlendFuncSeparate;
extern PFN_glMapBufferRange real_glMapBufferRange;
extern PFN_glGenSamplers real_glGenSamplers;
extern PFN_glDeleteSamplers real_glDeleteSamplers;
extern PFN_glBindSampler real_glBindSampler;
extern PFN_glSamplerParameteri real_glSamplerParameteri;
extern PFN_glCompressedTexImage3D real_glCompressedTexImage3D;
extern PFN_glCompressedTexSubImage3D real_glCompressedTexSubImage3D;
extern PFN_glVertexAttribDivisor real_glVertexAttribDivisor;
extern PFN_glMultiDrawArraysIndirectEXT real_glMultiDrawArraysIndirectEXT;
extern PFN_glMultiDrawArraysANGLE real_glMultiDrawArraysANGLE;
extern PFN_glMultiDrawArraysInstancedBaseInstanceANGLE real_glMultiDrawArraysInstancedBaseInstanceANGLE;
extern PFN_glCopyBufferSubData real_glCopyBufferSubData;

// -----------------------------------------------------------------------------
// GL 1.1 Entry Points (18 functions)
// On Windows: function pointers resolved from System32\opengl32.dll
// On macOS/POSIX: zero-overhead inline wrappers calling global GL symbols
// -----------------------------------------------------------------------------

using PFN_glBindTexture = void (DST_GL_APIENTRY*)(GLenum, GLuint);
using PFN_glDeleteTextures = void (DST_GL_APIENTRY*)(GLsizei, const GLuint*);
using PFN_glTexImage2D = void (DST_GL_APIENTRY*)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const GLvoid*);
using PFN_glTexSubImage2D = void (DST_GL_APIENTRY*)(GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const GLvoid*);
using PFN_glBlendFunc = void (DST_GL_APIENTRY*)(GLenum, GLenum);
using PFN_glEnable = void (DST_GL_APIENTRY*)(GLenum);
using PFN_glDisable = void (DST_GL_APIENTRY*)(GLenum);
using PFN_glDepthMask = void (DST_GL_APIENTRY*)(GLboolean);
using PFN_glDepthFunc = void (DST_GL_APIENTRY*)(GLenum);
using PFN_glColorMask = void (DST_GL_APIENTRY*)(GLboolean, GLboolean, GLboolean, GLboolean);
using PFN_glClear = void (DST_GL_APIENTRY*)(GLbitfield);
using PFN_glScissor = void (DST_GL_APIENTRY*)(GLint, GLint, GLsizei, GLsizei);
using PFN_glViewport = void (DST_GL_APIENTRY*)(GLint, GLint, GLsizei, GLsizei);
using PFN_glFinish = void (DST_GL_APIENTRY*)(void);
using PFN_glFlush = void (DST_GL_APIENTRY*)(void);
using PFN_glDrawElements = void (DST_GL_APIENTRY*)(GLenum, GLsizei, GLenum, const GLvoid*);
using PFN_glDrawArrays = void (DST_GL_APIENTRY*)(GLenum, GLint, GLsizei);
using PFN_glGetString = const GLubyte* (DST_GL_APIENTRY*)(GLenum);
using PFN_glGetIntegerv = void (DST_GL_APIENTRY*)(GLenum, GLint*);
using PFN_glGenTextures = void (DST_GL_APIENTRY*)(GLsizei, GLuint*);
using PFN_glTexParameteri = void (DST_GL_APIENTRY*)(GLenum, GLenum, GLint);
using PFN_glGetTexParameteriv = void (DST_GL_APIENTRY*)(GLenum, GLenum, GLint*);
using PFN_glGetError = GLenum (DST_GL_APIENTRY*)(void);
using PFN_glGetFloatv = void (DST_GL_APIENTRY*)(GLenum, GLfloat*);
using PFN_glGetBooleanv = void (DST_GL_APIENTRY*)(GLenum, GLboolean*);
using PFN_glIsEnabled = GLboolean (DST_GL_APIENTRY*)(GLenum);
using PFN_glClearColor = void (DST_GL_APIENTRY*)(GLfloat, GLfloat, GLfloat, GLfloat);

#if defined(_WIN32)
extern PFN_glBindTexture real_glBindTexture;
extern PFN_glDeleteTextures real_glDeleteTextures;
extern PFN_glTexImage2D real_glTexImage2D;
extern PFN_glTexSubImage2D real_glTexSubImage2D;
extern PFN_glBlendFunc real_glBlendFunc;
extern PFN_glEnable real_glEnable;
extern PFN_glDisable real_glDisable;
extern PFN_glDepthMask real_glDepthMask;
extern PFN_glDepthFunc real_glDepthFunc;
extern PFN_glColorMask real_glColorMask;
extern PFN_glClear real_glClear;
extern PFN_glScissor real_glScissor;
extern PFN_glViewport real_glViewport;
extern PFN_glFinish real_glFinish;
extern PFN_glFlush real_glFlush;
extern PFN_glDrawElements real_glDrawElements;
extern PFN_glDrawArrays real_glDrawArrays;
extern PFN_glGetString real_glGetString;
extern PFN_glGetIntegerv real_glGetIntegerv;
extern PFN_glGenTextures real_glGenTextures;
extern PFN_glTexParameteri real_glTexParameteri;
extern PFN_glGetTexParameteriv real_glGetTexParameteriv;
extern PFN_glGetError real_glGetError;
extern PFN_glGetFloatv real_glGetFloatv;
extern PFN_glGetBooleanv real_glGetBooleanv;
extern PFN_glIsEnabled real_glIsEnabled;
extern PFN_glClearColor real_glClearColor;
#else
inline void real_glBindTexture(GLenum target, GLuint texture) { ::glBindTexture(target, texture); }
inline void real_glDeleteTextures(GLsizei n, const GLuint* textures) { ::glDeleteTextures(n, textures); }
inline void real_glTexImage2D(GLenum target, GLint level, GLint internalformat, GLsizei width, GLsizei height, GLint border, GLenum format, GLenum type, const GLvoid* pixels) {
    ::glTexImage2D(target, level, internalformat, width, height, border, format, type, pixels);
}
inline void real_glTexSubImage2D(GLenum target, GLint level, GLint xoffset, GLint yoffset, GLsizei width, GLsizei height, GLenum format, GLenum type, const GLvoid* pixels) {
    ::glTexSubImage2D(target, level, xoffset, yoffset, width, height, format, type, pixels);
}
inline void real_glBlendFunc(GLenum sfactor, GLenum dfactor) { ::glBlendFunc(sfactor, dfactor); }
inline void real_glEnable(GLenum cap) { ::glEnable(cap); }
inline void real_glDisable(GLenum cap) { ::glDisable(cap); }
inline void real_glDepthMask(GLboolean flag) { ::glDepthMask(flag); }
inline void real_glDepthFunc(GLenum func) { ::glDepthFunc(func); }
inline void real_glColorMask(GLboolean r, GLboolean g, GLboolean b, GLboolean a) { ::glColorMask(r, g, b, a); }
inline void real_glClear(GLbitfield mask) { ::glClear(mask); }
inline void real_glScissor(GLint x, GLint y, GLsizei width, GLsizei height) { ::glScissor(x, y, width, height); }
inline void real_glViewport(GLint x, GLint y, GLsizei width, GLsizei height) { ::glViewport(x, y, width, height); }
inline void real_glFinish(void) { ::glFinish(); }
inline void real_glFlush(void) { ::glFlush(); }
inline void real_glDrawElements(GLenum mode, GLsizei count, GLenum type, const GLvoid* indices) {
    ::glDrawElements(mode, count, type, indices);
}
inline void real_glDrawArrays(GLenum mode, GLint first, GLsizei count) { ::glDrawArrays(mode, first, count); }
inline const GLubyte* real_glGetString(GLenum name) { return ::glGetString(name); }
inline void real_glGetIntegerv(GLenum pname, GLint* params) { ::glGetIntegerv(pname, params); }
inline void real_glGenTextures(GLsizei n, GLuint* textures) { ::glGenTextures(n, textures); }
inline void real_glTexParameteri(GLenum target, GLenum pname, GLint param) { ::glTexParameteri(target, pname, param); }
inline void real_glGetTexParameteriv(GLenum target, GLenum pname, GLint* params) { ::glGetTexParameteriv(target, pname, params); }
inline GLenum real_glGetError(void) { return ::glGetError(); }
inline void real_glGetFloatv(GLenum pname, GLfloat* params) { ::glGetFloatv(pname, params); }
inline void real_glGetBooleanv(GLenum pname, GLboolean* params) { ::glGetBooleanv(pname, params); }
inline GLboolean real_glIsEnabled(GLenum cap) { return ::glIsEnabled(cap); }
inline void real_glClearColor(GLfloat r, GLfloat g, GLfloat b, GLfloat a) { ::glClearColor(r, g, b, a); }
#endif

// Ensures GL 1.2+ / ARB / EXT pointers requiring an active GL context (wglGetProcAddress on Windows)
// have been resolved. Safe to call repeatedly; no-op on macOS once initialized.
void EnsureContextFunctionsLoaded();

} // namespace dst::gl
