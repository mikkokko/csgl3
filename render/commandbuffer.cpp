#include "stdafx.h"
#include "commandbuffer.h"
#include "dynamicbuffer.h"

namespace Render
{

// should be enough for anything except the torture maps
constexpr int InitialDrawCallCapacity = 512;

constexpr GLenum GLTextureTargets[] =
{
    GL_TEXTURE_2D,
    GL_TEXTURE_CUBE_MAP,
    GL_TEXTURE_BUFFER
};

static_assert(Q_countof(GLTextureTargets) == TextureTargetCount, "yikes");

static bool s_recording;

static DrawCall s_drawCall;
static std::vector<DrawCall> s_drawCalls;

constexpr int VertexFormatStrides[] =
{
    sizeof(gl3_brushvert_t),
    sizeof(StudioVertex),
    sizeof(ImmediateVertex)
};

struct VertexAttribute
{
    int offset;
    GLenum type;
    int size;
    GLboolean normalized;
};

#define VERTEX_ATTRIBUTE(vertex, field, type, size, normalized) \
    { static_cast<int>(offsetof(vertex, field)), type, size, normalized }

constexpr VertexAttribute BrushVertexAttributes[] =
{
    VERTEX_ATTRIBUTE(gl3_brushvert_t, position, GL_FLOAT, 4, false),
    VERTEX_ATTRIBUTE(gl3_brushvert_t, texCoord, GL_FLOAT, 2, false),
    VERTEX_ATTRIBUTE(gl3_brushvert_t, lightmapTexCoord, GL_UNSIGNED_SHORT, 2, true),
    VERTEX_ATTRIBUTE(gl3_brushvert_t, lightstyleGroup, GL_FLOAT, 1, false),
};

constexpr VertexAttribute StudioVertexAttributes[] =
{
    VERTEX_ATTRIBUTE(StudioVertex, position, GL_FLOAT, 3, false),
    VERTEX_ATTRIBUTE(StudioVertex, texCoord, GL_SHORT, 2, false),
    VERTEX_ATTRIBUTE(StudioVertex, normalAndBone, GL_BYTE, 4, false),
    VERTEX_ATTRIBUTE(StudioVertex, smoothNormal, GL_BYTE, 4, false),
};

constexpr VertexAttribute ImmediateVertexAttributes[] =
{
    VERTEX_ATTRIBUTE(ImmediateVertex, position, GL_FLOAT, 3, false),
    VERTEX_ATTRIBUTE(ImmediateVertex, texCoord, GL_FLOAT, 2, false),
    VERTEX_ATTRIBUTE(ImmediateVertex, color, GL_UNSIGNED_BYTE, 4, true),
};

constexpr Span<const VertexAttribute> VertexFormatAttributes[] =
{
    BrushVertexAttributes,
    StudioVertexAttributes,
    ImmediateVertexAttributes
};

static cvar_t *gl_polyoffset;

void commandInit()
{
    s_drawCalls.reserve(InitialDrawCallCapacity);

    // ugly, but the correct place for now...
    gl_polyoffset = g_engfuncs.pfnGetCvarPointer("gl_polyoffset");
}

void commandRecord()
{
    GL3_ASSERT(!s_recording);
    s_recording = true;

    GL3_ASSERT(s_drawCalls.empty());

#ifdef SCHIZO_DEBUG
    g_state.drawcallCount = 0;
    g_state.uniformUploadCount = 0;
    g_state.uniformUploadSkipCount = 0;
#endif

    // state reset
    s_drawCall = DrawCall{};
}

static void SetUniform(const FlatUniform &uniform, const uint8_t *base)
{
    const void *ptr = base + uniform.offset;
    GLint location = uniform.location;
    int count = uniform.count;

    switch (uniform.type)
    {
    case UboType::Float:
        glUniform1fv(location, count, static_cast<const GLfloat *>(ptr));
        break;
    case UboType::Int:
    case UboType::Bool:
        glUniform1iv(location, count, static_cast<const GLint *>(ptr));
        break;
    case UboType::Vec2:
        glUniform2fv(location, count, static_cast<const GLfloat *>(ptr));
        break;
    case UboType::Vec3:
        glUniform3fv(location, count, static_cast<const GLfloat *>(ptr));
        break;
    case UboType::Vec4:
        glUniform4fv(location, count, static_cast<const GLfloat *>(ptr));
        break;
    case UboType::Uvec4:
        glUniform4uiv(location, count, static_cast<const GLuint *>(ptr));
        break;
    case UboType::Mat4:
        glUniformMatrix4fv(location, count, GL_FALSE, static_cast<const GLfloat *>(ptr));
        break;
    case UboType::Mat3x4:
        glUniformMatrix3x4fv(location, count, GL_FALSE, static_cast<const GLfloat *>(ptr));
        break;
    }
}

static void ApplyBlendMode(BlendMode blendMode)
{
    switch (blendMode)
    {
    case BlendMode::Disable:
        glDisable(GL_BLEND);
        break;

    case BlendMode::SrcAlpha_InvSrcAlpha:
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        break;

    case BlendMode::One_One:
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE);
        break;

    default:
        GL3_ASSERT(false);
        break;
    }
}

static void ApplyDepthTest(DepthTest depthTest)
{
    switch (depthTest)
    {
    case DepthTest::Disable:
        glDisable(GL_DEPTH_TEST);
        break;

    case DepthTest::Less:
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LESS);
        break;

    case DepthTest::LessEqual:
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LEQUAL);
        break;

    default:
        GL3_ASSERT(false);
        break;
    }
}

static void ApplyDepthMask(bool depthMask)
{
    glDepthMask(depthMask ? GL_TRUE : GL_FALSE);
}

static void ApplyCullFace(bool cullFace)
{
    if (cullFace)
    {
        glEnable(GL_CULL_FACE);
    }
    else
    {
        glDisable(GL_CULL_FACE);
    }
}

static void ApplyPolygonOffset(bool polygonOffset)
{
    if (polygonOffset)
    {
        glEnable(GL_POLYGON_OFFSET_FILL);
        glPolygonOffset(-1.0f, -gl_polyoffset->value);
    }
    else
    {
        glDisable(GL_POLYGON_OFFSET_FILL);
    }
}

static void ApplyVertexBufferAndFormat(GLuint buffer, VertexFormat format, int baseVertexValue)
{
    int i;

    int baseVertex = GLAD_GL_ARB_draw_elements_base_vertex ? 0 : baseVertexValue;

    int vertexStride = VertexFormatStrides[format];
    intptr_t baseOffset = baseVertex * vertexStride;

    Span<const VertexAttribute> attributes = VertexFormatAttributes[format];
    GL3_ASSERT(attributes.size() <= MaxVertexAttribs);

    glBindBuffer(GL_ARRAY_BUFFER, buffer);

    for (i = 0; i < attributes.size(); i++)
    {
        const VertexAttribute &attrib = attributes[i];

        glEnableVertexAttribArray(i);

        glVertexAttribPointer(i,
            attrib.size,
            attrib.type,
            attrib.normalized,
            vertexStride,
            reinterpret_cast<void *>(baseOffset + attrib.offset));
    }

    for (; i < MaxVertexAttribs; i++)
    {
        glDisableVertexAttribArray(i);
    }
}

static void ApplyUniformBuffers(const DrawCall &draw, UniformState &state)
{
    for (int i = 0; i < CB_COUNT; i++)
    {
        UniformHandle handle = draw.uniform.slots[i];
        if (state.slots[i] == handle)
        {
            continue;
        }

        GL3_ASSERT(handle > 0);
        state.slots[i] = handle;

        UniformSpan span = g_uboSpans[handle - 1];
        glBindBufferRange(GL_UNIFORM_BUFFER, i, span.buffer, span.byteOffset, span.size);
    }
}

static void ApplyFlatUniforms(const DrawCall &draw, UniformState &state)
{
    const FlatBlock *blocks = g_shaderFlatBlocks[draw.pipeline.shader];

    for (int i = 0; i < CB_COUNT; i++)
    {
        const FlatBlock &block = blocks[i];
        UniformHandle handle = draw.uniform.slots[i];
        if (!block.uniformCount || state.slots[i] == handle)
        {
            continue;
        }

        GL3_ASSERT(handle);
        state.slots[i] = handle;

        const uint8_t *data = g_flatUboData + handle;

        for (int j = 0; j < block.uniformCount; j++)
        {
            SetUniform(g_flatUniforms[block.firstUniform + j], data);
        }
    }
}

void commandExecute()
{
    GL3_ASSERT(s_recording);
    s_recording = false;

    // ugh, need to store some state for the flattened ubos
    // FIXME: jank as fuck for the ubo path, needed for flattened though
    UniformState uniformStates[MaxShaderPrograms]{};

    static const DrawCall empty{};
    const DrawCall *previous = &empty;

    GL_ERRORS();

    for (const DrawCall &draw  : s_drawCalls)
    {
        if (draw.pipeline.blendMode != previous->pipeline.blendMode)
        {
            ApplyBlendMode(draw.pipeline.blendMode);
        }

        if (draw.pipeline.depthTest != previous->pipeline.depthTest)
        {
            ApplyDepthTest(draw.pipeline.depthTest);
        }

        if (draw.pipeline.depthMask != previous->pipeline.depthMask)
        {
            ApplyDepthMask(draw.pipeline.depthMask);
        }

        if (draw.pipeline.cullFace != previous->pipeline.cullFace)
        {
            ApplyCullFace(draw.pipeline.cullFace);
        }

        if (draw.pipeline.polygonOffset != previous->pipeline.polygonOffset)
        {
            ApplyPolygonOffset(draw.pipeline.polygonOffset);
        }

        if (draw.pipeline.shader != previous->pipeline.shader)
        {
            glUseProgram(g_shaderPrograms[draw.pipeline.shader]);
        }

        if (draw.pipeline.vertexFormat != previous->pipeline.vertexFormat
            || draw.geometry.vertexBuffer != previous->geometry.vertexBuffer
            || (!GLAD_GL_ARB_draw_elements_base_vertex && (draw.geometry.baseVertex != previous->geometry.baseVertex)))
        {
            ApplyVertexBufferAndFormat(
                draw.geometry.vertexBuffer,
                draw.pipeline.vertexFormat,
                draw.geometry.baseVertex);
        }

        if (draw.geometry.indexBuffer != previous->geometry.indexBuffer)
        {
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, draw.geometry.indexBuffer);
        }

        for (int i = 0; i < MaxTextureUnits; i++)
        {
            // FIXME: check texture 0 bindings???
            if (draw.texture.names[i] == previous->texture.names[i]
                && draw.texture.targets[i] == previous->texture.targets[i])
            {
                continue;
            }

            // this won't restore the active texture... should be fine
            glActiveTexture(GL_TEXTURE0 + i);
            glBindTexture(GLTextureTargets[draw.texture.targets[i]], draw.texture.names[i]);
        }

        if (g_useUbos)
        {
            ApplyUniformBuffers(draw, uniformStates[0]);
        }
        else
        {
            ApplyFlatUniforms(draw, uniformStates[draw.pipeline.shader]);
        }

        intptr_t indexOffset = draw.geometry.indexOffset;

        if (GLAD_GL_ARB_draw_elements_base_vertex)
        {
            glDrawElementsBaseVertex(GL_TRIANGLES,
                draw.geometry.indexCount,
                GL_UNSIGNED_SHORT,
                reinterpret_cast<const void *>(indexOffset),
                draw.geometry.baseVertex);
        }
        else
        {
            // base vertex applied with vertex attribs
            glDrawElements(GL_TRIANGLES,
                draw.geometry.indexCount,
                GL_UNSIGNED_SHORT,
                reinterpret_cast<const void *>(indexOffset));
        }

        previous = &draw;
    }

    GL_ERRORS();

    // FIXME: most shouldn't be needed
    {
        glDisable(GL_BLEND);

        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LESS);

        glDepthMask(GL_TRUE);

        glEnable(GL_CULL_FACE);

        glDisable(GL_POLYGON_OFFSET_FILL);
    }

#ifdef SCHIZO_DEBUG
    g_state.drawcallCount = static_cast<int>(s_drawCalls.size());
#endif

    s_drawCalls.clear();
}

void commandBindUniformBuffer(int index, UniformHandle handle)
{
    GL3_ASSERT(s_recording);
    GL3_ASSERT(index < CB_COUNT);
    GL3_ASSERT(handle > 0);

    s_drawCall.uniform.slots[static_cast<int>(index)] = handle;
}

void commandBindTexture(GLuint unit, GLenum target, GLuint texture)
{
    GL3_ASSERT(s_recording);
    GL3_ASSERT(unit < MaxTextureUnits);

    s_drawCall.texture.names[unit] = texture;

    switch (target)
    {
    case GL_TEXTURE_2D:
        s_drawCall.texture.targets[unit] = TextureTarget2D;
        break;

    case GL_TEXTURE_CUBE_MAP:
        s_drawCall.texture.targets[unit] = TextureTargetCube;
        break;

    case GL_TEXTURE_BUFFER:
        s_drawCall.texture.targets[unit] = TextureTargetBuffer;
        break;

    default:
        GL3_ASSERT(false);
        break;
    }
}

void commandBlendMode(BlendMode value)
{
    GL3_ASSERT(s_recording);
    s_drawCall.pipeline.blendMode = value;
}

void commandDepthTest(DepthTest value)
{
    GL3_ASSERT(s_recording);
    s_drawCall.pipeline.depthTest = value;
}

void commandDepthMask(GLboolean flag)
{
    GL3_ASSERT(s_recording);
    s_drawCall.pipeline.depthMask = flag;
}

void commandCullFace(GLboolean enable)
{
    GL3_ASSERT(s_recording);
    s_drawCall.pipeline.cullFace = enable;
}

void commandDrawElements(GLsizei count, GLsizei offset)
{
    GL3_ASSERT(s_recording);
    GL3_ASSERT(s_drawCall.geometry.baseVertex >= 0);

    s_drawCall.geometry.indexCount = count;
    s_drawCall.geometry.indexOffset = offset;
    s_drawCalls.push_back(s_drawCall);
}

void commandPolygonOffset(GLboolean enable)
{
    GL3_ASSERT(s_recording);
    s_drawCall.pipeline.polygonOffset = enable;
}

void commandUseProgram(ShaderHandle shader)
{
    GL3_ASSERT(s_recording);
    GL3_ASSERT(shader);
    s_drawCall.pipeline.shader = shader;
}

void commandBindIndexBuffer(GLuint buffer)
{
    s_drawCall.geometry.indexBuffer = buffer;
}

void commandBindVertexBuffer(GLuint buffer, VertexFormat format, int baseVertex)
{
    s_drawCall.geometry.vertexBuffer = buffer;
    s_drawCall.pipeline.vertexFormat = format;
    s_drawCall.geometry.baseVertex = baseVertex;
}

int commandDrawCallCount()
{
    return static_cast<int>(s_drawCalls.size());
}

DrawCall *commandDrawCallBase()
{
    return s_drawCalls.data();
}

}
