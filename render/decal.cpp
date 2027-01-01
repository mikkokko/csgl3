#include "stdafx.h"
#include "decal.h"
#include "commandbuffer.h"
#include "dynamicbuffer.h"
#include "brush.h"
#include "internal.h"
#include "detail.h"

namespace Render
{

struct DrawnDecal
{
    GLuint texture;
    int vertexOffset;
    int vertexCount;
};

static int s_decalCount;
static DrawnDecal s_decals[MaxDecals];

static int s_vertexCount;
static BufferSpanT<gl3_brushvert_t> s_vertexSpan;

void decalInit()
{
    // nothing for now... can remove later
}

void decalAdd(GLuint textureName, const gl3_brushvert_t *vertices, int vertexCount)
{
    GL3_ASSERT(vertexCount >= 3);

    if (s_decalCount >= MaxDecals)
    {
        GL3_ASSERT(false);
        return;
    }

    if (s_vertexCount + vertexCount > MaxDecalVertices)
    {
        GL3_ASSERT(false);
        return;
    }

    DrawnDecal *decal = &s_decals[s_decalCount++];
    decal->texture = textureName;
    decal->vertexOffset = s_vertexCount;
    decal->vertexCount = vertexCount;

    // lock on demand
    if (!s_vertexSpan.buffer)
    {
        s_vertexSpan = dynamicVertexDataBegin<gl3_brushvert_t>(MaxDecalVertices);
    }

    memcpy(&s_vertexSpan.data[s_vertexCount], vertices, vertexCount * sizeof(gl3_brushvert_t));
    s_vertexCount += vertexCount;
}

int decalDrawAll(uint16_t *spanData, int spanOffsetBytes, int curIndexCount)
{
    if (!s_decalCount)
    {
        return curIndexCount;
    }

    GL3_ASSERT((s_vertexSpan.byteOffset % sizeof(gl3_brushvert_t)) == 0);
    int baseVertex = s_vertexSpan.byteOffset / sizeof(gl3_brushvert_t);

    dynamicVertexDataEnd<gl3_brushvert_t>(s_vertexCount);
    s_vertexCount = 0;

    commandBindVertexBuffer(s_vertexSpan.buffer, VertexFormatBrush, baseVertex);
    s_vertexSpan.buffer = 0;

    commandBlendMode(BlendMode::SrcAlpha_InvSrcAlpha);
    commandDepthMask(GL_FALSE);
    commandPolygonOffset(GL_TRUE);

    // decals are drawn with the same shader, so make sure detail textures are disabled
    detailClearTexture();

    for (int i = 0; i < s_decalCount; i++)
    {
        const DrawnDecal *decal = &s_decals[i];

        const int indexCount = (decal->vertexCount - 2) * 3;
        const int indexByteOffset = spanOffsetBytes + (curIndexCount * sizeof(uint16_t));

        const int vertexCount = decal->vertexCount;
        const int vertexOffset = decal->vertexOffset;

        for (int j = 1; j < vertexCount - 1; j++)
        {
            spanData[curIndexCount++] = static_cast<GLushort>(vertexOffset);
            spanData[curIndexCount++] = static_cast<GLushort>(vertexOffset + j);
            spanData[curIndexCount++] = static_cast<GLushort>(vertexOffset + j + 1);
        }

        commandBindTexture(T_DIFFUSE, GL_TEXTURE_2D, decal->texture);
        commandDrawElements(GL_TRIANGLES, indexCount, GL_UNSIGNED_SHORT, indexByteOffset);
    }

    // FIXME: this can break water!!!!
    commandPolygonOffset(GL_FALSE);
    commandBlendMode(BlendMode::Disable);
    commandDepthMask(GL_TRUE);

    s_decalCount = 0;

    return curIndexCount;
}

}
