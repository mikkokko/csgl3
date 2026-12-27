#ifndef COMMANDBUFFER_H
#define COMMANDBUFFER_H

// This program's dynamic buffer management was written for ARB_buffer_storage, but after
// the downgrade to GL 3.1 that is no longer an option. I don't want to map/unmap between draw calls, so I've
// added a command buffer layer that does the following so we still have the ergonomics of persistent coherent map:
// - Dynamic buffers are mapped at the start of command buffer recording
// - Commands are recorded to a buffer
// - Buffers are unmapped after recording completes
// - The recorded GL calls are executed

#include "dynamicbuffer.h"

namespace Render
{

void commandInit();

void commandRecord();
void commandExecute();

// blend state
void commandBlendEnable(GLboolean enable);
void commandBlendFunc(GLenum sfactor, GLenum dfactor);

// depth stencil state
void commandDepthTest(GLboolean enable);
void commandDepthFunc(GLenum func);
void commandDepthMask(GLboolean flag);

// rasterizer state
void commandCullFace(GLboolean enable);
void commandPolygonOffset(GLfloat factor, GLfloat units);

// shader programs
void commandUseProgram(ShaderHandle shader);

// buffer bindings, vertex attributes and vertex buffer set together for convenience (latched state)
void commandBindVertexBuffer(GLuint buffer, VertexFormat format, int baseVertex);
void commandBindIndexBuffer(GLuint buffer);

void commandBindUniformBuffer(UniformBlock index, GLuint buffer, int offset, int size);

// convenience wrapper for above...
inline void commandSetUniformData(UniformBlock index, const void *data, int size)
{
    UniformSpan span = dynamicUniformData(index, data, size);
    commandBindUniformBuffer(index, span.buffer, span.byteOffset, span.size);
}

// ActiveTexture and BindTexture combined for your convenience
void commandBindTexture(GLuint unit, GLenum target, GLuint texture);

// the the draw calls
void commandDrawElements(GLenum mode, GLsizei count, GLenum type, GLsizei offset);

}

#endif // COMMANDBUFFER_H
