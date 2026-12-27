// constant buffer for brush and water shaders

// needs to match the c++ code
layout(std140, binding = 2) uniform ModelConstants
{
    mat3x4 modelMatrix;
    vec4 renderColor;
};

layout(std140, binding = 3) uniform TextureConstants
{
    vec2 detailScale;
	float scroll;
};
