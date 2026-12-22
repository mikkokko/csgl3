#include "common.glsl"
#include "brush_common.glsl"

layout(location = 0) in vec4 a_position;
layout(location = 1) in vec2 a_texCoord;

out vec2 texCoord;
out float f_fogFactor;

void main()
{
    texCoord = a_texCoord;
    texCoord.x += scroll;

    vec3 position = vec4(a_position.xyz, 1.0) * modelMatrix;
    gl_Position = viewProjectionMatrix * vec4(position, 1.0);

    f_fogFactor = FogFactor(gl_Position.w);
}
