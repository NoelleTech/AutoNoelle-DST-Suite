#pragma once

#include "../platform/gl_api.h"
#include "batch/batch_patch.h"

namespace dst::patches {

// Lifecycle callbacks routed from the active platform layer.
void OnInit();
void OnEndOfFrame();
void OnContextReset();

// Shared lookup table for GL 1.2+ / ARB / EXT / GL 1.1 hooked entry points
// used by macOS my_dlsym and Windows wglGetProcAddress.
void* LookupHookedGLProc(const char* symbol);

// Zero-overhead inline GL hook dispatch.
// Future patches can plug in directly here (or be chained inside non-hot functions)
// without virtual-table dispatch overhead on hot Draw / Uniform calls.
inline void DST_GL_APIENTRY Hook_glActiveTexture(GLenum texture) { dst::batch::Hook_glActiveTexture(texture); }
inline void DST_GL_APIENTRY Hook_glBindTexture(GLenum target, GLuint texture) { dst::batch::Hook_glBindTexture(target, texture); }
inline void DST_GL_APIENTRY Hook_glDeleteTextures(GLsizei n, const GLuint* textures) { dst::batch::Hook_glDeleteTextures(n, textures); }
inline void DST_GL_APIENTRY Hook_glTexImage2D(GLenum target, GLint level, GLint internalformat, GLsizei width, GLsizei height, GLint border, GLenum format, GLenum type, const GLvoid* pixels) {
    dst::batch::Hook_glTexImage2D(target, level, internalformat, width, height, border, format, type, pixels);
}
inline void DST_GL_APIENTRY Hook_glCompressedTexImage2D(GLenum target, GLint level, GLenum internalformat, GLsizei width, GLsizei height, GLint border, GLsizei imageSize, const GLvoid* data) {
    dst::batch::Hook_glCompressedTexImage2D(target, level, internalformat, width, height, border, imageSize, data);
}
inline void DST_GL_APIENTRY Hook_glCompressedTexSubImage2D(GLenum target, GLint level, GLint xoffset, GLint yoffset, GLsizei width, GLsizei height, GLenum format, GLsizei imageSize, const GLvoid* data) {
    dst::batch::Hook_glCompressedTexSubImage2D(target, level, xoffset, yoffset, width, height, format, imageSize, data);
}
inline void DST_GL_APIENTRY Hook_glTexSubImage2D(GLenum target, GLint level, GLint xoffset, GLint yoffset, GLsizei width, GLsizei height, GLenum format, GLenum type, const GLvoid* pixels) {
    dst::batch::Hook_glTexSubImage2D(target, level, xoffset, yoffset, width, height, format, type, pixels);
}

inline GLuint DST_GL_APIENTRY Hook_glCreateShader(GLenum shaderType) { return dst::batch::Hook_glCreateShader(shaderType); }
inline void DST_GL_APIENTRY Hook_glShaderSource(GLuint shader, GLsizei count, const GLchar* const* string, const GLint* length) {
    dst::batch::Hook_glShaderSource(shader, count, string, length);
}
inline void DST_GL_APIENTRY Hook_glDeleteShader(GLuint shader) { dst::batch::Hook_glDeleteShader(shader); }
inline GLuint DST_GL_APIENTRY Hook_glCreateProgram(void) { return dst::batch::Hook_glCreateProgram(); }
inline void DST_GL_APIENTRY Hook_glAttachShader(GLuint program, GLuint shader) { dst::batch::Hook_glAttachShader(program, shader); }
inline void DST_GL_APIENTRY Hook_glLinkProgram(GLuint program) { dst::batch::Hook_glLinkProgram(program); }
inline void DST_GL_APIENTRY Hook_glDeleteProgram(GLuint program) { dst::batch::Hook_glDeleteProgram(program); }
inline void DST_GL_APIENTRY Hook_glUseProgram(GLuint program) { dst::batch::Hook_glUseProgram(program); }
inline GLint DST_GL_APIENTRY Hook_glGetUniformLocation(GLuint program, const GLchar* name) { return dst::batch::Hook_glGetUniformLocation(program, name); }
inline GLint DST_GL_APIENTRY Hook_glGetAttribLocation(GLuint program, const GLchar* name) { return dst::batch::Hook_glGetAttribLocation(program, name); }

inline void DST_GL_APIENTRY Hook_glUniform1i(GLint location, GLint v0) { dst::batch::Hook_glUniform1i(location, v0); }
inline void DST_GL_APIENTRY Hook_glUniform1iv(GLint location, GLsizei count, const GLint* value) { dst::batch::Hook_glUniform1iv(location, count, value); }
inline void DST_GL_APIENTRY Hook_glUniform1f(GLint location, GLfloat v0) { dst::batch::Hook_glUniform1f(location, v0); }
inline void DST_GL_APIENTRY Hook_glUniform1fv(GLint location, GLsizei count, const GLfloat* value) { dst::batch::Hook_glUniform1fv(location, count, value); }
inline void DST_GL_APIENTRY Hook_glUniform2fv(GLint location, GLsizei count, const GLfloat* value) { dst::batch::Hook_glUniform2fv(location, count, value); }
inline void DST_GL_APIENTRY Hook_glUniform3f(GLint location, GLfloat v0, GLfloat v1, GLfloat v2) { dst::batch::Hook_glUniform3f(location, v0, v1, v2); }
inline void DST_GL_APIENTRY Hook_glUniform3fv(GLint location, GLsizei count, const GLfloat* value) { dst::batch::Hook_glUniform3fv(location, count, value); }
inline void DST_GL_APIENTRY Hook_glUniform4f(GLint location, GLfloat v0, GLfloat v1, GLfloat v2, GLfloat v3) { dst::batch::Hook_glUniform4f(location, v0, v1, v2, v3); }
inline void DST_GL_APIENTRY Hook_glUniform4fv(GLint location, GLsizei count, const GLfloat* value) { dst::batch::Hook_glUniform4fv(location, count, value); }
inline void DST_GL_APIENTRY Hook_glUniformMatrix4fv(GLint location, GLsizei count, GLboolean transpose, const GLfloat* value) {
    dst::batch::Hook_glUniformMatrix4fv(location, count, transpose, value);
}

inline void DST_GL_APIENTRY Hook_glBindBuffer(GLenum target, GLuint buffer) { dst::batch::Hook_glBindBuffer(target, buffer); }
inline void DST_GL_APIENTRY Hook_glBufferData(GLenum target, GLsizeiptr size, const GLvoid* data, GLenum usage) {
    dst::batch::Hook_glBufferData(target, size, data, usage);
}
inline void DST_GL_APIENTRY Hook_glBufferSubData(GLenum target, GLintptr offset, GLsizeiptr size, const GLvoid* data) {
    dst::batch::Hook_glBufferSubData(target, offset, size, data);
}
inline void* DST_GL_APIENTRY Hook_glMapBuffer(GLenum target, GLenum access) { return dst::batch::Hook_glMapBuffer(target, access); }
inline GLboolean DST_GL_APIENTRY Hook_glUnmapBuffer(GLenum target) { return dst::batch::Hook_glUnmapBuffer(target); }
inline void DST_GL_APIENTRY Hook_glDeleteBuffers(GLsizei n, const GLuint* buffers) { dst::batch::Hook_glDeleteBuffers(n, buffers); }
inline void DST_GL_APIENTRY Hook_glBindVertexArray(GLuint array) { dst::batch::Hook_glBindVertexArray(array); }
inline void DST_GL_APIENTRY Hook_glVertexAttribPointer(GLuint index, GLint size, GLenum type, GLboolean normalized, GLsizei stride, const GLvoid* pointer) {
    dst::batch::Hook_glVertexAttribPointer(index, size, type, normalized, stride, pointer);
}
inline void DST_GL_APIENTRY Hook_glEnableVertexAttribArray(GLuint index) { dst::batch::Hook_glEnableVertexAttribArray(index); }
inline void DST_GL_APIENTRY Hook_glDisableVertexAttribArray(GLuint index) { dst::batch::Hook_glDisableVertexAttribArray(index); }

inline void DST_GL_APIENTRY Hook_glBlendFunc(GLenum sfactor, GLenum dfactor) { dst::batch::Hook_glBlendFunc(sfactor, dfactor); }
inline void DST_GL_APIENTRY Hook_glBlendFuncSeparate(GLenum sfactorRGB, GLenum dfactorRGB, GLenum sfactorAlpha, GLenum dfactorAlpha) {
    dst::batch::Hook_glBlendFuncSeparate(sfactorRGB, dfactorRGB, sfactorAlpha, dfactorAlpha);
}
inline void DST_GL_APIENTRY Hook_glEnable(GLenum cap) { dst::batch::Hook_glEnable(cap); }
inline void DST_GL_APIENTRY Hook_glDisable(GLenum cap) { dst::batch::Hook_glDisable(cap); }
inline void DST_GL_APIENTRY Hook_glDepthMask(GLboolean flag) { dst::batch::Hook_glDepthMask(flag); }
inline void DST_GL_APIENTRY Hook_glDepthFunc(GLenum func) { dst::batch::Hook_glDepthFunc(func); }
inline void DST_GL_APIENTRY Hook_glColorMask(GLboolean r, GLboolean g, GLboolean b, GLboolean a) { dst::batch::Hook_glColorMask(r, g, b, a); }
inline void DST_GL_APIENTRY Hook_glClear(GLbitfield mask) { dst::batch::Hook_glClear(mask); }
inline void DST_GL_APIENTRY Hook_glScissor(GLint x, GLint y, GLsizei width, GLsizei height) { dst::batch::Hook_glScissor(x, y, width, height); }
inline void DST_GL_APIENTRY Hook_glViewport(GLint x, GLint y, GLsizei width, GLsizei height) { dst::batch::Hook_glViewport(x, y, width, height); }
inline void DST_GL_APIENTRY Hook_glBindFramebuffer(GLenum target, GLuint framebuffer) { dst::batch::Hook_glBindFramebuffer(target, framebuffer); }
inline void DST_GL_APIENTRY Hook_glFramebufferTexture2D(GLenum target, GLenum attachment, GLenum textarget, GLuint texture, GLint level) {
    dst::batch::Hook_glFramebufferTexture2D(target, attachment, textarget, texture, level);
}
inline void DST_GL_APIENTRY Hook_glFinish(void) { dst::batch::Hook_glFinish(); }
inline void DST_GL_APIENTRY Hook_glFlush(void) { dst::batch::Hook_glFlush(); }
inline void DST_GL_APIENTRY Hook_glDrawElements(GLenum mode, GLsizei count, GLenum type, const GLvoid* indices) {
    dst::batch::Hook_glDrawElements(mode, count, type, indices);
}
inline void DST_GL_APIENTRY Hook_glDrawArrays(GLenum mode, GLint first, GLsizei count) {
    dst::batch::Hook_glDrawArrays(mode, first, count);
}

} // namespace dst::patches
