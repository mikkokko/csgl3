#include "stdafx.h"
#include "commandbuffer.h"
#include "dynamicbuffer.h"

namespace Render
{

// should be enough for anything except the torture maps
constexpr int InitialBufferCapacity = 16834;

// FIXME: this fucking sucks
static_assert(MaxUniformBlocks == 4, "CmdBindUniformBuffer<n> out of date");

enum Command
{
    CmdActiveTexture,

    CmdBindUniformBuffer0,
    CmdBindUniformBuffer1,
    CmdBindUniformBuffer2,
    CmdBindUniformBuffer3,

    CmdBindTexture2D,
    CmdBindTextureCubeMap,
    CmdBindTextureBuffer,
    CmdBlendFunc,
    CmdDepthFunc,
    CmdDepthMask,

    CmdDrawElementsBaseVertex,

    CmdPolygonOffset,
    CmdUseProgram,
    CmdBindVertexBuffer,
    CmdBindIndexBuffer,

    CmdBlendEnable,
    CmdCullFaceEnable,
    CmdDepthTestEnable,

    CmdBlendDisable,
    CmdCullFaceDisable,
    CmdDepthTestDisable,

    CmdCount
};

constexpr unsigned MaxTextureUnits = 4;

struct UniformSlot
{
    GLuint buffer;
    int offset;
    int size;
};

// shadowing state to reduce command buffer sizes, overhead is negligible
struct ShadowState
{
    GLboolean blendEnable{ GL_FALSE };
    GLenum blendSrc{};
    GLenum blendDst{};

    GLboolean depthTest{ GL_TRUE };
    GLenum depthFunc{};
    GLboolean depthMask{ GL_TRUE };

    GLboolean cullFace{ GL_TRUE };

    GLuint vertexBuffer{};
    GLuint indexBuffer{};
    VertexFormat vertexFormat{};
    int baseVertex{};

    GLuint textureUnit{ ~0u };
    GLuint texture2Ds[MaxTextureUnits]{};
    GLuint textureCubeMaps[MaxTextureUnits]{};
    GLuint textureBuffers[MaxTextureUnits]{};

    ShaderHandle shader{};

    UniformSlot uniformSlots[MaxUniformBlocks]{};
};

static ShadowState s_shadowState;

struct FlatUboBinding
{
    const uint8_t *data;
    int size;
    unsigned sequence; // for dirtiness checks
};

static bool s_recording;

static size_t s_readOffset;
static size_t s_size;
static size_t s_capacity;
static uint32_t *s_buffer;

void commandInit()
{
    s_capacity = InitialBufferCapacity;
    s_buffer = static_cast<uint32_t *>(malloc(s_capacity * sizeof(uint32_t)));
    if (!s_buffer)
    {
        platformError("Command buffer allocation failed");
    }
}

static void Resize()
{
    GL3_ASSERT(s_size == s_capacity);
    s_capacity *= 2;
    s_buffer = static_cast<uint32_t *>(realloc(s_buffer, s_capacity * sizeof(uint32_t)));
    if (!s_buffer)
    {
        platformError("Command buffer reallocation failed");
    }
}

void commandRecord()
{
    GL3_ASSERT(!s_recording);
    s_recording = true;

    GL3_ASSERT(!s_size);
    GL3_ASSERT(s_readOffset == 0);

#ifdef SCHIZO_DEBUG
    g_state.drawcallCount = 0;
    g_state.uniformBindCount = 0;
    g_state.uniformBindSkipCount = 0;
#endif

    // state reset
    s_shadowState = ShadowState{};
}

template<class To, class From>
static To BitCast(From value)
{
    union
    {
        From a;
        To b;
    } covert{ value };

    return covert.b;
}

template<typename T>
static void WriteWord(const T &value)
{
    GL3_ASSERT(s_size <= s_capacity);
    if (s_size == s_capacity)
    {
        Resize();
    }

    static_assert(sizeof(T) == 4, "bruh");
    uint32_t value32 = BitCast<uint32_t>(value);
    s_buffer[s_size++] = value32;
}

template<typename T>
static T ReadWord()
{
    GL3_ASSERT(s_readOffset < s_size);

    static_assert(sizeof(T) == 4, "bruh");
    uint32_t value32 = s_buffer[s_readOffset++];
    return BitCast<T>(value32);
}

template<typename T>
static void WriteUint64(const T &value)
{
    static_assert(sizeof(T) == 8, "bruh");

    struct Words
    {
        uint32_t lo;
        uint32_t hi;
    };

    Words words = BitCast<Words>(value);
    WriteWord(words.lo);
    WriteWord(words.hi);
}

template<typename T>
static T ReadUint64()
{
    static_assert(sizeof(T) == 8, "bruh");

    struct Words
    {
        uint32_t lo;
        uint32_t hi;
    };

    Words words;
    words.lo = ReadWord<uint32_t>();
    words.hi = ReadWord<uint32_t>();
    return BitCast<T>(words);
}

static bool IsFinished()
{
    GL3_ASSERT(s_readOffset <= s_size);
    return s_readOffset == s_size;
}

static void SetUniform(GLint location, const UboMember &member, const uint8_t *base, int count)
{
    const void *ptr = base + member.offset;

    switch (member.type)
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
        glUniform4uiv(location, count, static_cast<const GLuint*>(ptr));
        break;
    case UboType::Mat4:
        glUniformMatrix4fv(location, count, GL_FALSE, static_cast<const GLfloat *>(ptr));
        break;
    case UboType::Mat3x4:
        glUniformMatrix3x4fv(location, count, GL_FALSE, static_cast<const GLfloat *>(ptr));
        break;
    }
}

static int UboTypeSize(UboType type)
{
    switch (type)
    {
    case UboType::Float:
    case UboType::Int:
    case UboType::Bool:
        return 4;
    case UboType::Vec2:
        return 8;
    case UboType::Vec3:
        return 12;
    case UboType::Vec4:
    case UboType::Uvec4:
        return 16;
    case UboType::Mat4:
        return 64;
    case UboType::Mat3x4:
        return 48;
    }

    GL3_ASSERT(false);
    return 0;
}

static void FlushFlatUbos(ShaderHandle shader, FlatUboBinding *flatUboBindings)
{
    GL3_ASSERT(shader);
    FlatBlock *blocks = g_shaderFlatBlocks[shader];

    for (int i = 0; i < MaxUniformBlocks; i++)
    {
        FlatBlock &block = blocks[i];
        if (!block.layout)
        {
            // not used by this program
            continue;
        }

        const FlatUboBinding &binding = flatUboBindings[i];
        if (block.sequence == binding.sequence)
        {
            // no change
            continue;
        }

        // yes change... blast the glUniform* calls
        block.sequence = binding.sequence;

        const UboLayout *layout = block.layout;
        const GLint *locations = g_flatUniformLocations + block.locationOffset;

        for (int j = 0; j < layout->memberCount; j++)
        {
            GLint location = locations[j];
            if (location == -1)
            {
                continue;
            }

            const UboMember &member = layout->members[j];

            // clamp for bones
            int count = member.count;
            if (count > 1)
            {
                int maxCount = (binding.size - member.offset) / UboTypeSize(member.type);
                count = Q_min(count, maxCount);
                GL3_ASSERT(count > 0);
            }

            SetUniform(location, member, binding.data, count);
        }
    }
}

void commandExecute()
{
    GL3_ASSERT(s_recording);
    s_recording = false;

    GL3_ASSERT(s_size);
    GL3_ASSERT(s_readOffset == 0);

    // ugh, need to store some state for the flattened ubos
    ShaderHandle shader = 0;
    FlatUboBinding flatUboBindings[MaxUniformBlocks]{};

    while (!IsFinished())
    {
        GL_ERRORS();
        Command cmd = ReadWord<Command>();
        switch (cmd)
        {
        case CmdActiveTexture:
        {
            GLuint unit = ReadWord<GLuint>();
            GLenum texture = GL_TEXTURE0 + unit;
            glActiveTexture(texture);
        }
        break;

        case CmdBindUniformBuffer0:
        case CmdBindUniformBuffer1:
        case CmdBindUniformBuffer2:
        case CmdBindUniformBuffer3:
        {
            int binding = cmd - CmdBindUniformBuffer0;
            //GLenum target = ReadWord<GLenum>();
            //GLuint index = ReadWord<GLuint>();
            GLuint buffer = ReadWord<GLuint>();
            GLintptr offset = ReadWord<GLintptr>();
            GLsizeiptr size = ReadWord<GLsizeiptr>();

#ifdef SCHIZO_DEBUG
            g_state.uniformBindCount++;
#endif

            if (GLAD_GL_ARB_uniform_buffer_object)
            {
                glBindBufferRange(GL_UNIFORM_BUFFER, binding, buffer, offset, size);
            }
            else
            {
                // FIXME: bruh
                static unsigned sequence;
                flatUboBindings[binding].data = &g_flatUboData[offset];
                flatUboBindings[binding].size = static_cast<int>(size);
                flatUboBindings[binding].sequence = ++sequence;
            }
        }
        break;

        case CmdBindTexture2D:
        {
            GLuint texture = ReadWord<GLuint>();
            glBindTexture(GL_TEXTURE_2D, texture);
        }
        break;

        case CmdBindTextureCubeMap:
        {
            GLuint texture = ReadWord<GLuint>();
            glBindTexture(GL_TEXTURE_CUBE_MAP, texture);
        }
        break;

        case CmdBindTextureBuffer:
        {
            GLuint texture = ReadWord<GLuint>();
            glBindTexture(GL_TEXTURE_BUFFER, texture);
        }
        break;

        case CmdBlendFunc:
        {
            GLenum sfactor = ReadWord<GLenum>();
            GLenum dfactor = ReadWord<GLenum>();
            glBlendFunc(sfactor, dfactor);
        }
        break;

        case CmdDepthFunc:
        {
            GLenum func = ReadWord<GLenum>();
            glDepthFunc(func);
        }
        break;

        case CmdDepthMask:
        {
            GLint flag = ReadWord<GLint>();
            glDepthMask((GLboolean)flag);
        }
        break;

        case CmdDrawElementsBaseVertex:
        {
            if (!GLAD_GL_ARB_uniform_buffer_object)
            {
                FlushFlatUbos(shader, flatUboBindings);
            }

            //GLenum mode = ReadWord<GLenum>();
            GLsizei count = ReadWord<GLsizei>();
            //GLenum type = ReadWord<GLenum>();
            GLsizei offset = ReadWord<GLsizei>();

            if (GLAD_GL_ARB_draw_elements_base_vertex)
            {
                GLint basevertex = ReadWord<GLint>();
                glDrawElementsBaseVertex(GL_TRIANGLES, count, GL_UNSIGNED_SHORT, reinterpret_cast<const void *>(offset), basevertex);
            }
            else
            {
                // base vertex applied with vertex attribs
                glDrawElements(GL_TRIANGLES, count, GL_UNSIGNED_SHORT, reinterpret_cast<const void *>(offset));
            }

#ifdef SCHIZO_DEBUG
            g_state.drawcallCount++;
#endif
        }
        break;

        case CmdPolygonOffset:
        {
            GLfloat factor = ReadWord<GLfloat>();
            GLfloat units = ReadWord<GLfloat>();
            if (factor == 0.0f && units == 0.0f)
            {
                glDisable(GL_POLYGON_OFFSET_FILL);
            }
            else
            {
                glEnable(GL_POLYGON_OFFSET_FILL);
                glPolygonOffset(factor, units);
            }
        }
        break;

        case CmdUseProgram:
        {
            shader = static_cast<ShaderHandle>(ReadWord<uint32_t>());
            glUseProgram(g_shaderPrograms[shader]);
        }
        break;

        case CmdBindVertexBuffer:
        {
            int i;

            GLuint buffer = ReadWord<GLuint>();
            VertexFormat format = ReadUint64<VertexFormat>();
            int baseVertex = GLAD_GL_ARB_draw_elements_base_vertex ? 0 : ReadWord<int>();

            int vertexStride = format.stride;
            int baseOffset = baseVertex * vertexStride;

            glBindBuffer(GL_ARRAY_BUFFER, buffer);

            GL3_ASSERT(format.attribCount <= MaxVertexAttribs);

            for (i = 0; i < format.attribCount; i++)
            {
                VertexAttrib attrib = format.attribs[i];
                const VertexAttribTypeInfo &info = GetVertexAttribTypeInfo(attrib.type);
                int attribOffset = attrib.offset * 4;

                glEnableVertexAttribArray(i);
                glVertexAttribPointer(i, info.size, info.type, info.normalized, vertexStride, reinterpret_cast<void *>(static_cast<intptr_t>(baseOffset + attribOffset)));
            }

            for (; i < MaxVertexAttribs; i++)
            {
                glDisableVertexAttribArray(i);
            }
        }
        break;

        case CmdBindIndexBuffer:
        {
            GLuint buffer = ReadWord<GLuint>();
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buffer);
        }
        break;

        case CmdBlendEnable:
        {
            glEnable(GL_BLEND);
        }
        break;

        case CmdCullFaceEnable:
        {
            glEnable(GL_CULL_FACE);
        }
        break;

        case CmdDepthTestEnable:
        {
            glEnable(GL_DEPTH_TEST);
        }
        break;

        case CmdBlendDisable:
        {
            glDisable(GL_BLEND);
        }
        break;

        case CmdCullFaceDisable:
        {
            glDisable(GL_CULL_FACE);
        }
        break;

        case CmdDepthTestDisable:
        {
            glDisable(GL_DEPTH_TEST);
        }
        break;

        default:
        {
            GL3_ASSERT(false);
        }
        break;
        }

        GL_ERRORS();
    }

#ifdef SCHIZO_DEBUG
    g_state.commandBufferSize = s_size;
#endif

    s_size = 0;
    s_readOffset = 0;
}

void commandBindUniformBuffer(UniformBlock index, GLuint buffer, int offset, int size)
{
    GL3_ASSERT(s_recording);
    GL3_ASSERT(index < UniformBlock::Count);
    GL3_ASSERT(size > 0);

    int slotIndex = static_cast<int>(index);
    UniformSlot &slot = s_shadowState.uniformSlots[slotIndex];

    if (slot.buffer == buffer && slot.offset == offset && slot.size == size)
    {
#ifdef SCHIZO_DEBUG
        g_state.uniformBindSkipCount++;
#endif
        return;
    }

    slot.buffer = buffer;
    slot.offset = offset;
    slot.size = size;

    WriteWord(CmdBindUniformBuffer0 + slotIndex);
    //WriteWord(index);
    WriteWord(buffer);
    WriteWord(offset);
    WriteWord(size);
}

void commandBindTexture(GLuint unit, GLenum target, GLuint texture)
{
    GL3_ASSERT(s_recording);
    GL3_ASSERT(unit < MaxTextureUnits);

    GLuint *slot = nullptr;
    Command cmd = CmdCount;

    switch (target)
    {
    case GL_TEXTURE_2D:
        slot = &s_shadowState.texture2Ds[unit];
        cmd = CmdBindTexture2D;
        break;

    case GL_TEXTURE_CUBE_MAP:
        slot = &s_shadowState.textureCubeMaps[unit];
        cmd = CmdBindTextureCubeMap;
        break;

    case GL_TEXTURE_BUFFER:
        slot = &s_shadowState.textureBuffers[unit];
        cmd = CmdBindTextureBuffer;
        break;

    default:
        GL3_ASSERT(false);
        return;
    }

    if (*slot == texture)
    {
        return;
    }

    if (s_shadowState.textureUnit != unit)
    {
        s_shadowState.textureUnit = unit;
        WriteWord(CmdActiveTexture);
        WriteWord(unit);
    }

    *slot = texture;
    WriteWord(cmd);
    WriteWord(texture);
}

void commandBlendFunc(GLenum sfactor, GLenum dfactor)
{
    GL3_ASSERT(s_recording);

    if (s_shadowState.blendSrc != sfactor || s_shadowState.blendDst != dfactor)
    {
        s_shadowState.blendSrc = sfactor;
        s_shadowState.blendDst = dfactor;
        WriteWord(CmdBlendFunc);
        WriteWord(sfactor);
        WriteWord(dfactor);
    }
}

void commandDepthFunc(GLenum func)
{
    GL3_ASSERT(s_recording);

    if (s_shadowState.depthFunc != func)
    {
        s_shadowState.depthFunc = func;
        WriteWord(CmdDepthFunc);
        WriteWord(func);
    }
}

void commandDepthMask(GLboolean flag)
{
    GL3_ASSERT(s_recording);

    if (s_shadowState.depthMask != flag)
    {
        s_shadowState.depthMask = flag;
        WriteWord(CmdDepthMask);
        WriteWord((GLint)flag);
    }
}

void commandBlendEnable(GLboolean enable)
{
    GL3_ASSERT(s_recording);

    if (s_shadowState.blendEnable != enable)
    {
        s_shadowState.blendEnable = enable;
        WriteWord(enable ? CmdBlendEnable : CmdBlendDisable);
    }
}

void commandCullFace(GLboolean enable)
{
    GL3_ASSERT(s_recording);

    if (s_shadowState.cullFace != enable)
    {
        s_shadowState.cullFace = enable;
        WriteWord(enable ? CmdCullFaceEnable : CmdCullFaceDisable);
    }
}

void commandDepthTest(GLboolean enable)
{
    GL3_ASSERT(s_recording);

    if (s_shadowState.depthTest != enable)
    {
        s_shadowState.depthTest = enable;
        WriteWord(enable ? CmdDepthTestEnable : CmdDepthTestDisable);
    }
}

void commandDrawElements(GLenum mode, GLsizei count, GLenum type, GLsizei offset)
{
    GL3_ASSERT(s_recording);
    GL3_ASSERT(mode == GL_TRIANGLES);
    GL3_ASSERT(type == GL_UNSIGNED_SHORT);
    GL3_ASSERT(s_shadowState.baseVertex >= 0);

    WriteWord(CmdDrawElementsBaseVertex);
    //WriteWord(mode);
    WriteWord(count);
    //WriteWord(type);
    WriteWord(offset);

    if (GLAD_GL_ARB_draw_elements_base_vertex)
    {
        // base vertex gets specified with the draw call
        WriteWord(s_shadowState.baseVertex);
    }
}

void commandPolygonOffset(GLfloat factor, GLfloat units)
{
    GL3_ASSERT(s_recording);

    WriteWord(CmdPolygonOffset);
    WriteWord(factor);
    WriteWord(units);
}

void commandUseProgram(ShaderHandle shader)
{
    GL3_ASSERT(s_recording);
    GL3_ASSERT(shader);

    if (s_shadowState.shader != shader)
    {
        s_shadowState.shader = shader;
        WriteWord(CmdUseProgram);
        WriteWord(static_cast<uint32_t>(shader));
    }
}

void commandBindIndexBuffer(GLuint buffer)
{
    if (s_shadowState.indexBuffer != buffer)
    {
        s_shadowState.indexBuffer = buffer;
        WriteWord(CmdBindIndexBuffer);
        WriteWord(buffer);
    }
}

void commandBindVertexBuffer(GLuint buffer, VertexFormat format, int baseVertex)
{
    if (GLAD_GL_ARB_draw_elements_base_vertex)
    {
        if (s_shadowState.vertexBuffer != buffer || s_shadowState.vertexFormat != format)
        {
            s_shadowState.vertexBuffer = buffer;
            s_shadowState.vertexFormat = format;
            WriteWord(CmdBindVertexBuffer);
            WriteWord(buffer);
            WriteUint64(format);
        }

        s_shadowState.baseVertex = baseVertex;
    }
    else
    {
        if (s_shadowState.vertexBuffer != buffer
            || s_shadowState.vertexFormat != format
            || s_shadowState.baseVertex != baseVertex)
        {
            s_shadowState.vertexBuffer = buffer;
            s_shadowState.vertexFormat = format;
            s_shadowState.baseVertex = baseVertex;
            WriteWord(CmdBindVertexBuffer);
            WriteWord(buffer);
            WriteUint64(format);
            WriteWord(baseVertex);
        }
    }
}

}
