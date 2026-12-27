#ifndef SHADER_H
#define SHADER_H

namespace Render
{

// FIXME: get rid of this? probably not
enum class UniformBlock
{
    Frame,
    Fog,
    Model,
    Texture,
    Count
};

constexpr int MaxUniformBlocks = static_cast<int>(UniformBlock::Count);

// FIXME: unfuck
// NOTE: used by shaderembed
enum class UboType
{
    Float,
    Int,
    Bool,
    Vec2,
    Vec3,
    Vec4,
    Uvec4,
    Mat4,
    Mat3x4,
};

// NOTE: used by shaderembed
struct UboMember
{
    const char *name;
    UboType type;
    unsigned short count;
    unsigned short offset;
};

// NOTE: used by shaderembed
struct UboLayout
{
    const char *blockName;
    const UboMember *members;
    unsigned short memberCount;
    unsigned short binding;
};

constexpr int MaxShaderPrograms = 64;

using ShaderHandle = uint8_t;
static_assert(MaxShaderPrograms <= 256, "bruh");

// for mapping UBO locations to plain uniforms, only
// used when ARB_uniform_buffer_object is not available
struct FlatBlock
{
    const UboLayout *layout; // null if not present
    int locationOffset; // index into g_flatUniformLocations
    unsigned sequence; // draw time dirtiness checks
};

extern GLuint g_shaderPrograms[MaxShaderPrograms];
extern FlatBlock g_shaderFlatBlocks[MaxShaderPrograms][MaxUniformBlocks];
extern const GLint *g_flatUniformLocations;

void shaderInit();
void shaderUpdate(bool forceRecompile = false);
void shaderUpdateGamma(float brightness, float gamma, float lightgamma, bool overbright);

ShaderHandle shaderRegister(const char *name, Span<const char *const> defines = {});

template<typename T, int N>
ShaderHandle shaderRegister(const char *name, const char *const (&defines)[N])
{
    static_assert(sizeof(T) == sizeof(unsigned) * N, "Option structure size mismatch");
    static_assert(N < 8, "Too many shader defines");
    return shaderRegister(name, Span<const char *const>(defines));
}

template<typename T>
ShaderHandle shaderSelect(ShaderHandle shader, const T &options)
{
    static_assert(sizeof(T) % sizeof(unsigned) == 0, "Option structure size mismatch");

    constexpr int count = static_cast<int>(sizeof(T) / sizeof(unsigned));
    static_assert(count < 8, "Too many shader options");

    GL3_ASSERT(shader);

    const unsigned *values = reinterpret_cast<const unsigned *>(&options);
    int variant = 0;

    for (int i = 0; i < count; i++)
    {
        GL3_ASSERT(values[i] <= 1);
        variant |= static_cast<int>(values[i]) << i;
    }

    GL3_ASSERT(shader + variant < MaxShaderPrograms);
    return static_cast<ShaderHandle>(shader + variant);
}

}

#endif
