// constant buffer for brush and water shaders

// needs to match the c++ code
layout(std140, binding = CB_MODEL) uniform ModelConstants
{
    mat3x4 modelMatrix;
    vec4 renderColor;
};

layout(std140, binding = CB_TEXTURE) uniform TextureConstants
{
    vec2 detailScale;
	float scroll;
};
