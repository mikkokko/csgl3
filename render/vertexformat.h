#ifndef VERTEXFORMAT_H
#define VERTEXFORMAT_H

namespace Render
{

// FIXME: quite arbitrary at this point...
constexpr int MaxVertexAttribs = 4;

// FIXME: use this instead
#if 0
struct gl3_brushvert_t
{
    Vector3 position;
    Vector2 texCoord;
    uint16_t lightmapTexCoord[2]; // normalized
    uint16_t lightInfo[2]; // lightstyle group and lightmap width
};
#else
struct gl3_brushvert_t
{
    // lightmap width is stored in a_position.w
    Vector4 position;
    Vector2 texCoord;
    uint16_t lightmapTexCoord[2]; // normalized
    float lightstyleGroup;
};
#endif

struct StudioVertex
{
    Vector3 position;
    int16_t texCoord[2]; // in pixels

    // not normalized in shader
    int8_t normalAndBone[4];

    // not normalized, only used for glowshell
    int8_t smoothNormal[4];
};

struct ImmediateVertex
{
    Vector3 position;
    Vector2 texCoord;
    uint8_t color[4]; // normalized
};

enum VertexFormat : uint8_t
{
    VertexFormatBrush,
    VertexFormatStudio,
    VertexFormatImmediate
};

}

#endif
