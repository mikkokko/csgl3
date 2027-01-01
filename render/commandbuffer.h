#ifndef COMMANDBUFFER_H
#define COMMANDBUFFER_H

#include "dynamicbuffer.h"

namespace Render
{

// FIXME: get rid of this
constexpr int MaxTextureUnits = T_COUNT;

enum class BlendMode : uint8_t
{
    Disable,
    SrcAlpha_InvSrcAlpha,
    One_One
};

enum class DepthTest : uint8_t
{
    Less,
    LessEqual,
    Disable
};

// FIXME: revisit...
// need to keep sync with GLTextureTargets
enum TextureTarget : uint8_t
{
    TextureTarget2D,
    TextureTargetCube,
    TextureTargetBuffer,
    TextureTargetCount
};

struct PipelineState
{
    BlendMode blendMode{};
    DepthTest depthTest{};
    bool depthMask{ true };
    bool cullFace{ true };

    bool polygonOffset{ false };
    ShaderHandle shader{};
    VertexFormat vertexFormat{};

    // space for one uint8 field
    uint8_t padding{};
};

struct Geometry
{
    GLuint vertexBuffer{};
    GLuint indexBuffer{};

    int baseVertex{};
    int indexCount{};
    int indexOffset{};
};

struct TextureState
{
    GLuint names[MaxTextureUnits]{};
    TextureTarget targets[MaxTextureUnits]{};
};

struct UniformState
{
    UniformHandle slots[CB_COUNT]{};
};

struct DrawCall
{
    PipelineState pipeline;
    Geometry geometry;
    TextureState texture;
    UniformState uniform;
};

void commandInit();

void commandRecord();
void commandExecute();

// blend state
void commandBlendMode(BlendMode value);

// depth stencil state
void commandDepthTest(DepthTest value);
void commandDepthMask(GLboolean flag);

// rasterizer state
void commandCullFace(GLboolean enable);
void commandPolygonOffset(GLboolean enable);

// shader programs
void commandUseProgram(ShaderHandle shader);

// buffer bindings, vertex attributes and vertex buffer set together for convenience (latched state)
void commandBindVertexBuffer(GLuint buffer, VertexFormat format, int baseVertex);
void commandBindIndexBuffer(GLuint buffer);

void commandBindUniformBuffer(int index, UniformHandle handle);

// convenience wrapper for above...
inline void commandSetUniformData(int index, const void *data, int size)
{
    UniformHandle handle = dynamicUniformData(index, data, size);
    commandBindUniformBuffer(index, handle);
}

// ActiveTexture and BindTexture combined for your convenience
void commandBindTexture(GLuint unit, GLenum target, GLuint texture);

// the the draw calls
void commandDrawElements(GLsizei count, GLsizei offset);

inline void commandDrawElements(int, GLsizei count, int, GLsizei offset)
{
    commandDrawElements(count, offset);
}

// FIXME: remove... stupid hole punch for studio models
int commandDrawCallCount();
DrawCall *commandDrawCallBase();

}

#endif // COMMANDBUFFER_H
