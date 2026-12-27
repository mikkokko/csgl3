#include "common.glsl"
#include "brush_common.glsl"

// note: lightmap width is stored in a_position.w (temp test)
layout(location = 0) in vec4 a_position;
layout(location = 1) in vec2 a_texCoord;
layout(location = 2) in vec2 a_lightmapTexCoord;
layout(location = 3) in vec4 a_styles;

out vec3 fragPosition;
out vec4 texCoord;

out vec4 f_lightmapWeights;
out float f_lightmapWidth;

out float f_fogFactor;

uint GetStyleWord(int idx)
{
    bool b4 = (idx & 16) != 0;

    uvec4 q01 = b4 ? lightstylesPacked[1] : lightstylesPacked[0];
    uvec4 q23 = b4 ? lightstylesPacked[3] : lightstylesPacked[2];
    uvec4 q = ((idx & 32) != 0) ? q23 : q01;

    uvec2 p = ((idx & 8) != 0) ? q.zw : q.xy;

    return ((idx & 4) != 0) ? p.y : p.x;
}

// FIXME: check what this compiles to...
vec4 GetLightmapWeights(ivec4 idx)
{
    uvec4 words = uvec4(
        GetStyleWord(idx.x),
        GetStyleWord(idx.y),
        GetStyleWord(idx.z),
        GetStyleWord(idx.w)
	);

    uvec4 shifts = (uvec4(idx) & 3u) << 3u;
    uvec4 values = (words >> shifts) & 255u;

    return vec4(values) * (1.0 / 118.0);
}

void main()
{
    texCoord = vec4(a_texCoord, a_lightmapTexCoord);
    texCoord.x += scroll;

    ivec4 styles = ivec4(a_styles);
    f_lightmapWeights = GetLightmapWeights(styles);
    f_lightmapWidth = a_position.w;

    vec3 position = vec4(a_position.xyz, 1.0) * modelMatrix;
    fragPosition = position;

    gl_Position = viewProjectionMatrix * vec4(position, 1.0);

    f_fogFactor = FogFactor(gl_Position.w);
}
