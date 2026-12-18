#pragma once

#include "../platform/gl_api.h"

namespace dst::batch {

void Init();
void OnEndOfFrame();
void OnContextReset();
const char* GetCurrentModeName();

// Fast direct GPU-transform anim draw entry point used by engine_opt_patch (bypasses PushParam/MatrixW transpose/PopParam/glDrawArrays).
bool IsFastAnimGpuPathEligible();
bool TryFastAnimGpuDraw(GLuint gl_prog, GLuint gl_vbo, const float* mw_rowmajor, GLint first, GLsizei count);
// Fast direct GPU Mega-VBO ground chunk draw entry point used by engine_opt_patch (bypasses PushParam/BindActiveVB/ShaderApply/PopParam/glDrawArrays).
bool TryFastGroundGpuDraw(GLuint gl_prog, GLuint gl_vbo, GLint first, GLsizei count);
bool IsGroundBatchActive(GLuint gl_prog);
GLsizei GetLastGroundDrawCount();
GLuint GetTrackedBoundVbo();
GLuint GetTrackedBoundProgram();
bool IsStandardAnimVao0State();

// Hooked OpenGL entry points (52 functions)
void DST_GL_APIENTRY Hook_glActiveTexture(GLenum texture);
void DST_GL_APIENTRY Hook_glBindTexture(GLenum target, GLuint texture);
void DST_GL_APIENTRY Hook_glDeleteTextures(GLsizei n, const GLuint* textures);
void DST_GL_APIENTRY Hook_glTexImage2D(GLenum target, GLint level, GLint internalformat, GLsizei width, GLsizei height, GLint border, GLenum format, GLenum type, const GLvoid* pixels);
void DST_GL_APIENTRY Hook_glCompressedTexImage2D(GLenum target, GLint level, GLenum internalformat, GLsizei width, GLsizei height, GLint border, GLsizei imageSize, const GLvoid* data);
void DST_GL_APIENTRY Hook_glCompressedTexSubImage2D(GLenum target, GLint level, GLint xoffset, GLint yoffset, GLsizei width, GLsizei height, GLenum format, GLsizei imageSize, const GLvoid* data);
void DST_GL_APIENTRY Hook_glTexSubImage2D(GLenum target, GLint level, GLint xoffset, GLint yoffset, GLsizei width, GLsizei height, GLenum format, GLenum type, const GLvoid* pixels);

GLuint DST_GL_APIENTRY Hook_glCreateShader(GLenum shaderType);
void DST_GL_APIENTRY Hook_glShaderSource(GLuint shader, GLsizei count, const GLchar* const* string, const GLint* length);
void DST_GL_APIENTRY Hook_glDeleteShader(GLuint shader);
GLuint DST_GL_APIENTRY Hook_glCreateProgram(void);
void DST_GL_APIENTRY Hook_glAttachShader(GLuint program, GLuint shader);
void DST_GL_APIENTRY Hook_glLinkProgram(GLuint program);
void DST_GL_APIENTRY Hook_glDeleteProgram(GLuint program);
void DST_GL_APIENTRY Hook_glUseProgram(GLuint program);
GLint DST_GL_APIENTRY Hook_glGetUniformLocation(GLuint program, const GLchar* name);
GLint DST_GL_APIENTRY Hook_glGetAttribLocation(GLuint program, const GLchar* name);

void DST_GL_APIENTRY Hook_glUniform1i(GLint location, GLint v0);
void DST_GL_APIENTRY Hook_glUniform1iv(GLint location, GLsizei count, const GLint* value);
void DST_GL_APIENTRY Hook_glUniform1f(GLint location, GLfloat v0);
void DST_GL_APIENTRY Hook_glUniform1fv(GLint location, GLsizei count, const GLfloat* value);
void DST_GL_APIENTRY Hook_glUniform2fv(GLint location, GLsizei count, const GLfloat* value);
void DST_GL_APIENTRY Hook_glUniform3f(GLint location, GLfloat v0, GLfloat v1, GLfloat v2);
void DST_GL_APIENTRY Hook_glUniform3fv(GLint location, GLsizei count, const GLfloat* value);
void DST_GL_APIENTRY Hook_glUniform4f(GLint location, GLfloat v0, GLfloat v1, GLfloat v2, GLfloat v3);
void DST_GL_APIENTRY Hook_glUniform4fv(GLint location, GLsizei count, const GLfloat* value);
void DST_GL_APIENTRY Hook_glUniformMatrix4fv(GLint location, GLsizei count, GLboolean transpose, const GLfloat* value);

void DST_GL_APIENTRY Hook_glBindBuffer(GLenum target, GLuint buffer);
void DST_GL_APIENTRY Hook_glBufferData(GLenum target, GLsizeiptr size, const GLvoid* data, GLenum usage);
void DST_GL_APIENTRY Hook_glBufferSubData(GLenum target, GLintptr offset, GLsizeiptr size, const GLvoid* data);
void* DST_GL_APIENTRY Hook_glMapBuffer(GLenum target, GLenum access);
GLboolean DST_GL_APIENTRY Hook_glUnmapBuffer(GLenum target);
void DST_GL_APIENTRY Hook_glDeleteBuffers(GLsizei n, const GLuint* buffers);
void DST_GL_APIENTRY Hook_glBindVertexArray(GLuint array);
void DST_GL_APIENTRY Hook_glVertexAttribPointer(GLuint index, GLint size, GLenum type, GLboolean normalized, GLsizei stride, const GLvoid* pointer);
void DST_GL_APIENTRY Hook_glEnableVertexAttribArray(GLuint index);
void DST_GL_APIENTRY Hook_glDisableVertexAttribArray(GLuint index);

void DST_GL_APIENTRY Hook_glBlendFunc(GLenum sfactor, GLenum dfactor);
void DST_GL_APIENTRY Hook_glBlendFuncSeparate(GLenum sfactorRGB, GLenum dfactorRGB, GLenum sfactorAlpha, GLenum dfactorAlpha);
void DST_GL_APIENTRY Hook_glEnable(GLenum cap);
void DST_GL_APIENTRY Hook_glDisable(GLenum cap);
void DST_GL_APIENTRY Hook_glDepthMask(GLboolean flag);
void DST_GL_APIENTRY Hook_glDepthFunc(GLenum func);
void DST_GL_APIENTRY Hook_glColorMask(GLboolean r, GLboolean g, GLboolean b, GLboolean a);
void DST_GL_APIENTRY Hook_glClear(GLbitfield mask);
void DST_GL_APIENTRY Hook_glScissor(GLint x, GLint y, GLsizei width, GLsizei height);
void DST_GL_APIENTRY Hook_glViewport(GLint x, GLint y, GLsizei width, GLsizei height);
void DST_GL_APIENTRY Hook_glBindFramebuffer(GLenum target, GLuint framebuffer);
void DST_GL_APIENTRY Hook_glFramebufferTexture2D(GLenum target, GLenum attachment, GLenum textarget, GLuint texture, GLint level);
void DST_GL_APIENTRY Hook_glFinish(void);
void DST_GL_APIENTRY Hook_glFlush(void);
void DST_GL_APIENTRY Hook_glDrawElements(GLenum mode, GLsizei count, GLenum type, const GLvoid* indices);
void DST_GL_APIENTRY Hook_glDrawArrays(GLenum mode, GLint first, GLsizei count);

} // namespace dst::batch
