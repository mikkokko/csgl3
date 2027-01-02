#include "common.glsl"
#include "brush_common.glsl"

// note: lightmap width is stored in a_position.w (temp test)
layout(location = 0) in vec4 a_position;
layout(location = 1) in vec2 a_texCoord;
layout(location = 2) in vec2 a_lightmapTexCoord;
#if defined(MULTI_STYLE)
layout(location = 3) in float a_lightstyleGroup;
#endif

#if defined(MULTI_STYLE)
layout(binding = T_VERTEX) uniform samplerBuffer u_lightstyleGroups;
#endif

out vec3 fragPosition;
out vec4 texCoord;

#if defined(MULTI_STYLE)
flat out vec4 f_lightmapWeights;
flat out float f_lightmapWidth;
#endif

out float f_fogFactor;

void main()
{
    texCoord = vec4(a_texCoord, a_lightmapTexCoord);
    texCoord.x += scroll;

#if defined(MULTI_STYLE)
    f_lightmapWeights = texelFetch(u_lightstyleGroups, lightstyleTexelBase + int(a_lightstyleGroup));
    f_lightmapWidth = a_position.w;
#endif

    vec3 position = vec4(a_position.xyz, 1.0) * modelMatrix;
    fragPosition = position;

    gl_Position = viewProjectionMatrix * vec4(position, 1.0);

    f_fogFactor = FogFactor(gl_Position.w);
}
