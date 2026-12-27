#include "stdafx.h"
#include "immediate.h"
#include "commandbuffer.h"
#include "dynamicbuffer.h"
#include "memory.h"

namespace Render
{

static const VertexFormat s_vertexFormat = MakeVertexFormat<ImmediateVertex>({
    { &ImmediateVertex::position },
    { &ImmediateVertex::texCoord },
    { &ImmediateVertex::color, true }
});

static constexpr const char *s_shaderDefines[] = {
    "ALPHA_TEST"
};

// must match s_shaderDefines
struct SpriteShaderOptions
{
    unsigned alphaTest;
};

static ShaderHandle s_shader;
static ShaderHandle s_program;

struct ImmediateState
{
    GLuint texture{};
    uint16_t blendSrc{ GL_SRC_ALPHA };
    uint16_t blendDst{ GL_ONE_MINUS_SRC_ALPHA };
    GLboolean blendEnable{ GL_FALSE };
    GLboolean cullFace{ GL_TRUE };
    GLboolean depthTest{ GL_TRUE };
    GLboolean depthMask{ GL_TRUE };
    bool fogEnable{ false };
};

static ImmediateState s_pendingState;
static ImmediateState s_batchState;

struct ImmediatePrimitive
{
    uint16_t mode; // GLenum
    uint16_t vertexCount;
};

static bool ImmediateStateEqual(const ImmediateState &a, const ImmediateState &b)
{
    return a.texture == b.texture
        && a.blendEnable == b.blendEnable
        && a.cullFace == b.cullFace
        && a.depthTest == b.depthTest
        && a.depthMask == b.depthMask
        && a.fogEnable == b.fogEnable
        && (!a.blendEnable || (a.blendSrc == b.blendSrc && a.blendDst == b.blendDst));
}

// worst case is all triangles
constexpr int MaxImmediatePrimitives = MaxImmediateVertices / 3;

bool g_immediateActive;

ImmediateVertexState g_immediateVertexState;

static BufferSpanT<ImmediateVertex> s_vertexSpan;

static ImmediatePrimitive *s_stagePrimitives;
static int s_stagePrimitiveCount;

// number of indices the staged primitives are going to generate
static int s_stageIndexCount;

static GLenum s_currentMode;
static ImmediateVertex *s_primitiveStart;

static uint16_t *EmitTRIANGLES(uint16_t *dst, int first, int vertexCount)
{
    GL3_ASSERT((vertexCount % 3) == 0);
    int count = vertexCount;
    uint16_t b = static_cast<uint16_t>(first);

    if (count >= 8)
    {
        __m128i v = _mm_add_epi16(
            _mm_set1_epi16(static_cast<short>(b)),
            _mm_setr_epi16(0, 1, 2, 3, 4, 5, 6, 7));
        const __m128i step8 = _mm_set1_epi16(8);

        do
        {
            _mm_storeu_si128(reinterpret_cast<__m128i *>(dst), v);
            v = _mm_add_epi16(v, step8);
            dst += 8;
            b = static_cast<uint16_t>(b + 8);
            count -= 8;
        } while (count >= 8);
    }

    while (count-- > 0)
    {
        *dst++ = b++;
    }

    return dst;
}

static uint16_t *EmitQUADS(uint16_t *dst, int first, int vertexCount)
{
    GL3_ASSERT((vertexCount % 4) == 0);
    int quadCount = vertexCount / 4;
    uint16_t b = static_cast<uint16_t>(first);

    if (quadCount >= 4)
    {
        const __m128i base = _mm_set1_epi16(static_cast<short>(b));
        const __m128i step16 = _mm_set1_epi16(16);
        __m128i v0 = _mm_add_epi16(base, _mm_setr_epi16(0, 1, 2, 0, 2, 3, 4, 5));
        __m128i v1 = _mm_add_epi16(base, _mm_setr_epi16(6, 4, 6, 7, 8, 9, 10, 8));
        __m128i v2 = _mm_add_epi16(base, _mm_setr_epi16(10, 11, 12, 13, 14, 12, 14, 15));

        do
        {
            _mm_storeu_si128(reinterpret_cast<__m128i *>(dst + 0), v0);
            _mm_storeu_si128(reinterpret_cast<__m128i *>(dst + 8), v1);
            _mm_storeu_si128(reinterpret_cast<__m128i *>(dst + 16), v2);
            v0 = _mm_add_epi16(v0, step16);
            v1 = _mm_add_epi16(v1, step16);
            v2 = _mm_add_epi16(v2, step16);
            dst += 24;
            b = static_cast<uint16_t>(b + 16);
            quadCount -= 4;
        } while (quadCount >= 4);
    }

    while (quadCount-- > 0)
    {
        dst[0] = b;
        dst[1] = static_cast<uint16_t>(b + 1);
        dst[2] = static_cast<uint16_t>(b + 2);
        dst[3] = b;
        dst[4] = static_cast<uint16_t>(b + 2);
        dst[5] = static_cast<uint16_t>(b + 3);
        dst += 6;
        b = static_cast<uint16_t>(b + 4);
    }

    return dst;
}

static uint16_t *EmitQUAD_STRIP(uint16_t *dst, int first, int vertexCount)
{
    GL3_ASSERT(vertexCount >= 4);

    int quadCount = (vertexCount - 2) / 2;
    uint16_t b = static_cast<uint16_t>(first);

    if (quadCount >= 4)
    {
        const __m128i base = _mm_set1_epi16(static_cast<short>(b));
        const __m128i step8 = _mm_set1_epi16(8);
        __m128i v0 = _mm_add_epi16(base, _mm_setr_epi16(0, 1, 3, 0, 3, 2, 2, 3));
        __m128i v1 = _mm_add_epi16(base, _mm_setr_epi16(5, 2, 5, 4, 4, 5, 7, 4));
        __m128i v2 = _mm_add_epi16(base, _mm_setr_epi16(7, 6, 6, 7, 9, 6, 9, 8));

        do
        {
            _mm_storeu_si128(reinterpret_cast<__m128i *>(dst + 0), v0);
            _mm_storeu_si128(reinterpret_cast<__m128i *>(dst + 8), v1);
            _mm_storeu_si128(reinterpret_cast<__m128i *>(dst + 16), v2);
            v0 = _mm_add_epi16(v0, step8);
            v1 = _mm_add_epi16(v1, step8);
            v2 = _mm_add_epi16(v2, step8);
            dst += 24;
            b = static_cast<uint16_t>(b + 8);
            quadCount -= 4;
        } while (quadCount >= 4);
    }

    while (quadCount-- > 0)
    {
        dst[0] = b;
        dst[1] = static_cast<uint16_t>(b + 1);
        dst[2] = static_cast<uint16_t>(b + 3);
        dst[3] = b;
        dst[4] = static_cast<uint16_t>(b + 3);
        dst[5] = static_cast<uint16_t>(b + 2);
        dst += 6;
        b = static_cast<uint16_t>(b + 2);
    }

    return dst;
}

static void EmitIndices(uint16_t *spanData, int indexBias)
{
    uint16_t *dst = spanData;
    int first = indexBias;

    for (int i = 0; i < s_stagePrimitiveCount; i++)
    {
        ImmediatePrimitive primitive = s_stagePrimitives[i];

        switch (primitive.mode)
        {
        case GL_TRIANGLES:
            dst = EmitTRIANGLES(dst, first, primitive.vertexCount);
            break;

        case GL_QUADS:
            dst = EmitQUADS(dst, first, primitive.vertexCount);
            break;

        case GL_QUAD_STRIP:
            dst = EmitQUAD_STRIP(dst, first, primitive.vertexCount);
            break;

        default:
            // already validated by immediateEnd
            GL3_ASSERT(false);
            break;
        }

        first += primitive.vertexCount;
    }

    GL3_ASSERT(dst - spanData == s_stageIndexCount);
}

static void Flush()
{
    GL3_ASSERT(s_stagePrimitiveCount > 0);
    GL3_ASSERT(s_stageIndexCount > 0);
    GL3_ASSERT(s_vertexSpan.data);

    int vertexCount = static_cast<int>(g_immediateVertexState.vertexCur - s_vertexSpan.data);
    GL3_ASSERT(vertexCount > 0);

    BufferSpanT<ImmediateVertex> vertexSpan = s_vertexSpan;
    dynamicVertexDataEnd<ImmediateVertex>(vertexCount);
    s_vertexSpan = {};
    g_immediateVertexState.vertexCur = nullptr;
    g_immediateVertexState.vertexEnd = nullptr;

    GL3_ASSERT((vertexSpan.byteOffset % sizeof(ImmediateVertex)) == 0);
    int baseVertex = vertexSpan.byteOffset / sizeof(ImmediateVertex);

    // avoid using a non zero base vertex by any means necessary
    int indexBias = 0;
    if (baseVertex + vertexCount <= MaxImmediateVertices)
    {
        indexBias = baseVertex;
        baseVertex = 0;
    }

    auto indexSpan = dynamicIndexDataBegin<uint16_t>(s_stageIndexCount);
    EmitIndices(indexSpan.data, indexBias);
    dynamicIndexDataEnd<uint16_t>(s_stageIndexCount);

    commandUseProgram(s_program);

    commandBlendEnable(s_batchState.blendEnable);

    if (s_batchState.blendEnable)
    {
        commandBlendFunc(s_batchState.blendSrc, s_batchState.blendDst);
    }

    commandCullFace(s_batchState.cullFace);
    commandDepthTest(s_batchState.depthTest);
    commandDepthMask(s_batchState.depthMask);
    renderFogEnable(s_batchState.fogEnable);

    commandBindTexture(0, GL_TEXTURE_2D, s_batchState.texture);

    commandBindVertexBuffer(vertexSpan.buffer, s_vertexFormat, baseVertex);

    commandBindIndexBuffer(indexSpan.buffer);

    commandDrawElements(
        GL_TRIANGLES,
        s_stageIndexCount,
        GL_UNSIGNED_SHORT,
        indexSpan.byteOffset);

    s_stagePrimitiveCount = 0;
    s_stageIndexCount = 0;
}

void immediateInit()
{
    s_stagePrimitives = memoryStaticAlloc<ImmediatePrimitive>(MaxImmediatePrimitives);
    s_shader = shaderRegister<SpriteShaderOptions>("sprite", s_shaderDefines);
}

void immediateDrawStart(bool alphaTest)
{
    GL3_ASSERT(!g_immediateActive);
    GL3_ASSERT(!s_vertexSpan.data);
    GL3_ASSERT(s_stagePrimitiveCount == 0);
    GL3_ASSERT(s_stageIndexCount == 0);
    g_immediateActive = true;

    SpriteShaderOptions options{};
    options.alphaTest = alphaTest;
    s_program = shaderSelect(s_shader, options);

    s_pendingState = {};
    s_pendingState.fogEnable = renderIsFogEnabled();
}

void immediateDrawEnd()
{
    GL3_ASSERT(g_immediateActive);

    if (s_stagePrimitiveCount > 0)
    {
        Flush();
    }
    else if (s_vertexSpan.data)
    {
        // wtf? can this happen
        GL3_ASSERT(g_immediateVertexState.vertexCur == s_vertexSpan.data);
        dynamicVertexDataEnd<ImmediateVertex>(0);
        s_vertexSpan = {};
        g_immediateVertexState.vertexCur = nullptr;
        g_immediateVertexState.vertexEnd = nullptr;
    }

    // restore state... this is dumb but no other way currently
    commandBlendEnable(GL_FALSE);
    commandDepthTest(GL_TRUE);
    commandDepthMask(GL_TRUE);
    commandCullFace(GL_TRUE);

    g_immediateActive = false;
}

void immediateBlendEnable(GLboolean enable)
{
    GL3_ASSERT(g_immediateActive);

    s_pendingState.blendEnable = enable ? GL_TRUE : GL_FALSE;
}

void immediateBlendFunc(GLenum sfactor, GLenum dfactor)
{
    GL3_ASSERT(g_immediateActive);

    s_pendingState.blendSrc = static_cast<uint16_t>(sfactor);
    s_pendingState.blendDst = static_cast<uint16_t>(dfactor);
}

void immediateCullFace(GLboolean enable)
{
    GL3_ASSERT(g_immediateActive);

    s_pendingState.cullFace = enable;
}

void immediateDepthTest(GLboolean enable)
{
    GL3_ASSERT(g_immediateActive);

    s_pendingState.depthTest = enable;
}

void immediateDepthMask(GLboolean flag)
{
    GL3_ASSERT(g_immediateActive);

    s_pendingState.depthMask = flag;
}

void immediateFogEnable(bool enable)
{
    GL3_ASSERT(g_immediateActive);

    s_pendingState.fogEnable = (enable && g_state.sceneHasFog);
}

void immediateBindTexture(GLuint texture)
{
    GL3_ASSERT(g_immediateActive);

    s_pendingState.texture = texture;
}

void immediateBegin(GLenum mode)
{
    GL3_ASSERT(g_immediateActive);

    if (s_stagePrimitiveCount > 0 && !ImmediateStateEqual(s_pendingState, s_batchState))
    {
        Flush();
    }

    if (s_stagePrimitiveCount == 0)
    {
        s_batchState = s_pendingState;
    }

    if (!s_vertexSpan.data)
    {
        // FIXME: this is an overkill... too bad? the staging buffer method was way too slow...
        s_vertexSpan = dynamicVertexDataBegin<ImmediateVertex>(MaxImmediateVertices);
        g_immediateVertexState.vertexCur = s_vertexSpan.data;
        g_immediateVertexState.vertexEnd = s_vertexSpan.data + MaxImmediateVertices;
    }

    s_currentMode = mode;
    s_primitiveStart = g_immediateVertexState.vertexCur;
}

void immediateEnd()
{
    GL3_ASSERT(g_immediateActive);
    GL3_ASSERT(g_immediateVertexState.vertexCur >= s_primitiveStart);

    int vertexCount = static_cast<int>(g_immediateVertexState.vertexCur - s_primitiveStart);
    int indexCount;

    switch (s_currentMode)
    {
    case GL_TRIANGLES:
        vertexCount = (vertexCount / 3) * 3;
        indexCount = vertexCount;
        break;

    case GL_QUADS:
    {
        int quadCount = vertexCount / 4;
        vertexCount = quadCount * 4;
        indexCount = quadCount * 6;
        break;
    }

    case GL_QUAD_STRIP:
        indexCount = vertexCount >= 4 ? ((vertexCount - 2) / 2) * 6 : 0;
        break;

    default:
        // don't sweep these under the rug
        platformError("Unsupported primitive type 0x%04x", s_currentMode);
    }

    if (indexCount == 0)
    {
        g_immediateVertexState.vertexCur = s_primitiveStart;
        return;
    }

    GL3_ASSERT(vertexCount <= UINT16_MAX);

    g_immediateVertexState.vertexCur = s_primitiveStart + vertexCount;
    s_stageIndexCount += indexCount;

    // try to merge primitives so we have less Emit* calls...
    if (s_currentMode != GL_QUAD_STRIP && s_stagePrimitiveCount > 0)
    {
        ImmediatePrimitive &prev = s_stagePrimitives[s_stagePrimitiveCount - 1];
        if (prev.mode == s_currentMode)
        {
            GL3_ASSERT(prev.vertexCount + vertexCount <= UINT16_MAX);
            prev.vertexCount = static_cast<uint16_t>(prev.vertexCount + vertexCount);
            return;
        }
    }

    GL3_ASSERT(s_stagePrimitiveCount < MaxImmediatePrimitives);

    s_stagePrimitives[s_stagePrimitiveCount++] = {
        static_cast<uint16_t>(s_currentMode),
        static_cast<uint16_t>(vertexCount)
    };
}

}
