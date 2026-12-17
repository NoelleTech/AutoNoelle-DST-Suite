#pragma once

#include "../../platform/gl_api.h"

namespace dst::engine_opt {

void Init();
void OnContextReset();
void OnDeleteBuffers(GLsizei n, const GLuint* buffers);
void OnDeleteProgram(GLuint program);
void OnLinkProgram(GLuint program);

} // namespace dst::engine_opt
