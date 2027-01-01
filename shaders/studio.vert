#include "common.glsl"

layout(location = 0) in vec3 a_position;
layout(location = 1) in vec2 a_texCoord;
layout(location = 2) in vec4 a_normalAndBone;
#if defined(GLOWSHELL)
layout(location = 3) in vec3 a_smoothNormal;
#endif

// per studio model, must match c++ code
layout(std140, binding = CB_MODEL) uniform ModelConstants
{
    vec4 renderColor; // linear when HAS_ELIGHTS is defined
    vec4 lightDirAndAmbient;
    vec4 chromeOriginAndShade; // w is shell scale for glowshell, shadelight otherwise
    mat3x4 modelMatrix;

    // room for 4 lights, but only 3 used
    vec4 elights[3]; // x,y,z
    vec4 elightColors[3]; // r,g,b

    int modelFlags;
    int boneTexelBase;
};

#if !defined(SINGLE_BONE)
// use lightmap slot
layout(binding = T_VERTEX) uniform samplerBuffer u_bones;
#endif

layout(std140, binding = CB_TEXTURE) uniform TextureConstants
{
    vec2 uvScale;
    int textureFlags;
};

#define viewmodel ((modelFlags & STUDIO_MDL_VIEWMODEL) != 0)
#define additive ((modelFlags & STUDIO_MDL_ADDITIVE) != 0)

#if defined(GLOWSHELL)
// make these constants for glowshell so we don't
// completely clutter the code with ifdefs
#define fullbright false
#define flatshade false
#define chrome true
#else
#define fullbright ((textureFlags & STUDIO_TEX_FULLBRIGHT) != 0)
#define flatshade ((textureFlags & STUDIO_TEX_FLATSHADE) != 0)
#define chrome ((textureFlags & STUDIO_TEX_CHROME) != 0)
#endif

// awful packing
#define ambientLight lightDirAndAmbient.w
#define shadeLight chromeOriginAndShade.w
#define chromeOrigin chromeOriginAndShade.xyz
#define shellScale chromeOriginAndShade.w

out vec2 f_texCoord;
out float f_fogFactor;
out vec4 f_color;

// engine's v_lambert1, doesn't change
const float k_lambert = 1.4953241;

vec2 ChromeTexCoords(mat3x4 bone, vec3 normal)
{
    vec3 pos = vec3(bone[0].w, bone[1].w, bone[2].w);

    vec3 forward = normalize(pos - chromeOrigin);
    vec3 up = normalize(cross(forward, cameraRight));
    vec3 side = cross(forward, up);

    vec2 texCoords;
    texCoords.x = 0.5 - 0.5 * dot(normal, side);
    texCoords.y = 0.5 + 0.5 * dot(normal, up);

    return texCoords;
}

#if defined(HAS_ELIGHTS)
vec3 AddElights(vec3 position, vec3 normal)
{
    vec3 dx = elights[0].xyz - position.x;
    vec3 dy = elights[1].xyz - position.y;
    vec3 dz = elights[2].xyz - position.z;

    vec3 dist2 = dx * dx;
    dist2 += dy * dy;
    dist2 += dz * dz;

    vec3 r = inversesqrt(dist2);
    vec3 atten = r * r * r;

    vec3 NdotL = dx * normal.x;
    NdotL += dy * normal.y;
    NdotL += dz * normal.z;

    vec3 w = max(NdotL, vec3(0.0)) * atten;

    return vec3(
        dot(w, elightColors[0].rgb),
        dot(w, elightColors[1].rgb),
        dot(w, elightColors[2].rgb));
}

float ApplyBrightnessLinear(float value)
{
    float f = pow(value, k_lightgamma) * max(k_brightness, 1.0);
    float a = (f / k_brighten) * 0.125;
    float b = (f - k_brighten) / (1.0 - k_brighten) * 0.875 + 0.125;
    return min(mix(a, b, step(k_brighten, f)), 1.0);
}
#endif

vec4 ComputeColor(vec3 position, vec3 normal)
{
    vec4 result;

    if (additive)
    {
        // color as-is for additive
        result = renderColor;
    }
    else if (fullbright)
    {
        // no lighting, alpha as-is
        result = vec4(1.0, 1.0, 1.0, renderColor.a);
    }
    else
    {
        float diffuse;
        if (flatshade)
        {
            diffuse = 0.8;
        }
        else
        {
            // assumes that k_lambert >= 1.0
            float NdotL = dot(normal, lightDirAndAmbient.xyz);
            diffuse = (1.0 - NdotL) * (1.0 / k_lambert);
            diffuse = min(diffuse, 1.0);
        }

        diffuse = ambientLight + (shadeLight * diffuse);

#if defined(HAS_ELIGHTS)
        vec3 linear = renderColor.rgb * ApplyBrightnessLinear(diffuse);
        linear += AddElights(position, normal);
        vec3 color = pow(min(linear, vec3(1.0)), vec3(1.0 / k_gamma));
#else
        vec3 color = renderColor.rgb * ApplyBrightness(diffuse);
#endif

#if defined(OVERBRIGHT)
        color *= (255.0 / 192.0);
#endif

        result = vec4(color, renderColor.a);
    }

    return result;
}

void main()
{
#if defined(SINGLE_BONE)
    mat3x4 bone = modelMatrix;
#else
    int base = boneTexelBase + 3 * int(a_normalAndBone.w);
    mat3x4 bone = mat3x4(
        texelFetch(u_bones, base),
        texelFetch(u_bones, base + 1),
        texelFetch(u_bones, base + 2));
#endif
    mat3x3 boneRot = mat3(bone);

    vec3 position = vec4(a_position, 1.0) * bone;
    vec3 normal = normalize(a_normalAndBone.xyz * boneRot);

#if defined(GLOWSHELL)
    f_texCoord = ChromeTexCoords(bone, normal) * uvScale;

    // FIXME: normalize this without NaNs???
    position += normalize(a_smoothNormal * boneRot) * shellScale;
    f_color = renderColor;
#else
    f_texCoord = chrome ? ChromeTexCoords(bone, normal) : a_texCoord * uvScale;
    f_color = ComputeColor(position, normal);
#endif

    mat4 viewProj = viewmodel ? vmViewProjectionMatrix : viewProjectionMatrix;

    gl_Position = viewProj * vec4(position, 1.0);

    f_fogFactor = FogFactor(gl_Position.w);
}
