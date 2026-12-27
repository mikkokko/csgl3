// immediate mode style wrapper, used by triapi and sprites
#ifndef IMMEDIATE_H
#define IMMEDIATE_H

namespace Render
{

// 16 bit indices, so this should be 65536, but have it at 65535
// so we can have ImmediatePrimitive::vertexCount as an uint16 without overflow woes
constexpr int MaxImmediateVertices = UINT16_MAX;

struct ImmediateVertex
{
    Vector3 position;
    Vector2 texCoord;
    uint8_t color[4];
};

// exposed here so we can inline the hot functions
struct ImmediateVertexState
{
    ImmediateVertex *vertexCur;
    ImmediateVertex *vertexEnd;

    Vector2 texCoord;
    uint32_t color;
};

extern bool g_immediateActive;
extern ImmediateVertexState g_immediateVertexState;

void immediateInit();

// all drawing must be guarded with these
void immediateDrawStart(bool alphaTest);
void immediateDrawEnd();

void immediateBlendEnable(GLboolean enable);
void immediateBlendFunc(GLenum sfactor, GLenum dfactor);
void immediateCullFace(GLboolean enable);
void immediateDepthTest(GLboolean enable);
void immediateDepthMask(GLboolean flag);
void immediateFogEnable(bool enable);

void immediateBindTexture(GLuint texture);

void immediateBegin(GLenum mode);
void immediateEnd();

inline void immediateColor(uint32_t rgba)
{
    GL3_ASSERT(g_immediateActive);
    g_immediateVertexState.color = rgba;
}

// FIXME: ideally would not use this whenever possible!! instead use immediateColor directly
inline void immediateColor4f(float r, float g, float b, float a)
{
    __m128 rgba = _mm_setr_ps(r, g, b, a);
    rgba = _mm_mul_ps(rgba, _mm_set1_ps(255.0f));

    __m128i i = _mm_cvttps_epi32(rgba);
    i = _mm_packs_epi32(i, i);
    i = _mm_packus_epi16(i, i);

    immediateColor(static_cast<uint32_t>(_mm_cvtsi128_si32(i)));
}

inline void immediateTexCoord2f(float s, float t)
{
    GL3_ASSERT(g_immediateActive);
    g_immediateVertexState.texCoord = { s, t };
}

inline ImmediateVertex *immediateAddVertices(int count)
{
    GL3_ASSERT(g_immediateActive);
    GL3_ASSERT(g_immediateVertexState.vertexCur);
    GL3_ASSERT(count >= 0);

    ImmediateVertex *dest = g_immediateVertexState.vertexCur;
    ImmediateVertex *next = dest + count;
    if (next > g_immediateVertexState.vertexEnd)
    {
        platformError("Immediate mode vertex overflow");
    }

    g_immediateVertexState.vertexCur = next;
    return dest;
}

inline void immediateVertex3f(float x, float y, float z)
{
    Vector2 texCoord = g_immediateVertexState.texCoord;
    uint32_t color = g_immediateVertexState.color;

    ImmediateVertex *dest = immediateAddVertices(1);
    dest->position = { x, y, z };
    dest->texCoord = texCoord;
    memcpy(dest->color, &color, sizeof(color));
}

}

#endif
