#include "stdafx.h"
#include "shader.h"
#include "lightgamma.h"

// enable this if you want to reload shaders at runtime
// note that shaders won't go through the crippled processor, so UBOs,
// GL_ARB_explicit_attrib_location, and GL_ARB_shading_language_420pack
// are required if this is enabled
//#define SHADER_RELOAD

#ifdef SHADER_RELOAD
#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#define STB_INCLUDE_IMPLEMENTATION
#define STB_INCLUDE_LINE_GLSL
#include "stb_include.h"
#ifdef _MSC_VER
#pragma warning(pop)
#endif
#endif

namespace Render
{

#ifndef SHADER_RELOAD
struct ShaderBinding
{
    const char *name;
    uint8_t slot;
};

struct ShaderData
{
    const char *name;

    const void *data140;
    int size140;

    const void *data120;
    int size120;

    const ShaderBinding *attribs;
    int attribCount;

    const ShaderBinding *samplers;
    int samplerCount;

    const UboLayout *const *ubos;
    int uboCount;
};

#include SHADER_SOURCES_FILE
#endif

GLuint g_shaderPrograms[MaxShaderPrograms];
FlatBlock g_shaderFlatBlocks[MaxShaderPrograms][MaxUniformBlocks];
const GLint *g_flatUniformLocations;

constexpr int MaxRegisteredShaders = 16;

struct ShaderInfo
{
    const char *name;
    ShaderHandle baseHandle;
    Span<const char *const> defines;
};

struct CachedShader
{
    GLuint handle{};
    int lastUsedGeneration{};
};

struct ShaderManagerState
{
    // FIXME: set sane defaults instead?
    float brightness = -1.0f;
    float gamma = -1.0f;
    float lightgamma = -1.0f;
    bool overbright = false;

    bool recompileQueued{ true };

    int cacheGeneration{};
    std::unordered_map<std::string, CachedShader> shaderCache;

    int registeredCount{};
    ShaderInfo registeredShaders[MaxRegisteredShaders]{};

    // slot 0 reserved for unbinding
    int programCount{ 1 };

#ifndef SHADER_RELOAD
    // FIXME: bruh
    std::vector<GLint> flatLocations;
#endif
};

static ShaderManagerState s_state;

static const char *GetShaderTypeString(GLenum type)
{
    switch (type)
    {
    case GL_FRAGMENT_SHADER:
        return "fragment";
    case GL_VERTEX_SHADER:
        return "vertex";
    default:
        return "unknown";
    }
}

#ifdef SHADER_RELOAD
static void LoadRawSource(const char *name, std::string &outSource)
{
    char error[256];
    char *data = stb_include_file((char *)name, nullptr, SHADER_PATH, error);
    if (!data)
    {
        platformError("%s", error);
        return;
    }

    outSource.assign(data);
    free(data);
}

static void LoadShaderPairSource(const char *shaderName, std::string &outVert, std::string &outFrag)
{
    char vertName[256];
    char fragName[256];

    snprintf(vertName, sizeof(vertName), SHADER_PATH "/%s.vert", shaderName);
    snprintf(fragName, sizeof(fragName), SHADER_PATH "/%s.frag", shaderName);

    LoadRawSource(vertName, outVert);
    LoadRawSource(fragName, outFrag);
}
#else
static const ShaderData &FindShaderData(const char *name)
{
    for (const ShaderData &entry : s_shaderData)
    {
        if (!strcmp(entry.name, name))
        {
            return entry;
        }
    }

    platformError("No such shader embedded: %s", name);
}
#endif

static GLuint CompileShader(const char *shaderName, const std::string &sourceString, GLenum type)
{
    const char *sourcePtr = sourceString.c_str();
    int length = static_cast<int>(sourceString.size());

    GLuint shaderHandle = glCreateShader(type);
    glShaderSource(shaderHandle, 1, &sourcePtr, &length);
    glCompileShader(shaderHandle);

    GLint status = 0;
    glGetShaderiv(shaderHandle, GL_COMPILE_STATUS, &status);

    if (!status)
    {
        char log[1024];
        glGetShaderInfoLog(shaderHandle, sizeof(log), nullptr, log);
        platformError("Compiling %s %s shader failed:\n%s",
            shaderName, GetShaderTypeString(type), log);
    }
#ifdef SCHIZO_DEBUG
    else
    {
        char log[1024];
        glGetShaderInfoLog(shaderHandle, sizeof(log), nullptr, log);
        if (log[0])
        {
            g_engfuncs.Con_Printf("%s %s shader log:\n%s",
                shaderName, GetShaderTypeString(type), log);
        }
    }
#endif

    return shaderHandle;
}

static GLuint GetOrCompileShader(const char *name, const std::string &fullSource, GLenum type)
{
    CachedShader &entry = s_state.shaderCache[fullSource];

    entry.lastUsedGeneration = s_state.cacheGeneration;

    if (!entry.handle)
    {
        entry.handle = CompileShader(name, fullSource, type);
    }

    return entry.handle;
}

static void AddMacro(std::string &buffer, const std::string &baseSource, const char *macroName, int value)
{
    if (value == 0)
    {
        // if the value is 0, might as well not define it
        return;
    }

    // if you remove this, the shader cache won't work
    if (baseSource.find(macroName) == std::string::npos)
    {
        // macro not used, so don't define it
        return;
    }

    buffer.append("#define ");
    buffer.append(macroName);
    buffer.append(" ");
    buffer.append(std::to_string(value));
    buffer.append("\n");
}

static void AddMacro(std::string &buffer, const std::string &baseSource, const char *macroName, float value)
{
    // if you remove this, the shader cache won't work
    if (baseSource.find(macroName) == std::string::npos)
    {
        // macro not used, so don't define it
        return;
    }

    buffer.append("#define ");
    buffer.append(macroName);
    buffer.append(" ");
    buffer.append(std::to_string(value));
    buffer.append("\n");
}

static std::string GenerateVariantSource(const std::string &baseSource, Span<const char *const> defines, int variantIndex)
{
    std::string source;
    source.reserve(baseSource.size() + 256);

#ifdef SHADER_RELOAD
    // loading our glsl 4.20-oid shaders directly
    source.append("#version 140\n");
    source.append("#extension GL_ARB_explicit_attrib_location : require\n");
    source.append("#extension GL_ARB_shading_language_420pack : require\n");
#else
    // if ubos are not available, we need to use the glsl 1.20
    // shaders that have them converted to plain uniforms
    if (!GLAD_GL_ARB_uniform_buffer_object)
    {
        source.append("#version 120\n");
    }
    else
    {
        source.append("#version 140\n");
    }
#endif

    AddMacro(source, baseSource, "V_BRIGHTNESS", s_state.brightness);
    AddMacro(source, baseSource, "V_GAMMA", s_state.gamma);
    AddMacro(source, baseSource, "V_LIGHTGAMMA", s_state.lightgamma);

    AddMacro(source, baseSource, "OVERBRIGHT", s_state.overbright ? 1 : 0);

    // kludge for brush.frag
    AddMacro(source, baseSource, "V_LIGHTGAMMA_2X", powf(2.0f, 1.0f / s_state.lightgamma));

    for (int i = 0; i < defines.size(); i++)
    {
        if (variantIndex & (1 << i))
        {
            AddMacro(source, baseSource, defines[i], 1);
        }
    }

    source.append(baseSource);
    return source;
}

#ifndef SHADER_RELOAD
static void SetupSamplers(GLuint program, const ShaderData &vertData, const ShaderData &fragData)
{
    if (!vertData.samplerCount && !fragData.samplerCount)
    {
        return;
    }

    glUseProgram(program);

    for (const ShaderData *data : { &vertData, &fragData })
    {
        for (int i = 0; i < data->samplerCount; i++)
        {
            const ShaderBinding &sampler = data->samplers[i];
            GLint location = glGetUniformLocation(program, sampler.name);
            if (location != -1)
            {
                glUniform1i(location, sampler.slot);
            }
        }
    }

    glUseProgram(0);
}
static void BindUniformBlocks(GLuint program, const ShaderData &vertData, const ShaderData &fragData)
{
    const UboLayout *seen[MaxUniformBlocks]{};

    for (const ShaderData *data : { &vertData, &fragData })
    {
        for (int i = 0; i < data->uboCount; i++)
        {
            const UboLayout *layout = data->ubos[i];
            int binding = layout->binding;
            GL3_ASSERT(binding < MaxUniformBlocks);

            if (seen[binding])
            {
                GL3_ASSERT(seen[binding] == layout);
                continue;
            }

            seen[binding] = layout;

            GLuint index = glGetUniformBlockIndex(program, layout->blockName);
            if (index != GL_INVALID_INDEX)
            {
                glUniformBlockBinding(program, index, binding);
            }
        }
    }
}
#endif

#ifndef SHADER_RELOAD
static GLuint LinkShaderProgram(const char *name, GLuint vs, GLuint fs, const ShaderBinding *attribs, int attribCount)
#else
static GLuint LinkShaderProgram(const char *name, GLuint vs, GLuint fs)
#endif
{
    GLuint program = glCreateProgram();
    glAttachShader(program, vs);
    glAttachShader(program, fs);

#ifndef SHADER_RELOAD
    for (int i = 0; i < attribCount; i++)
    {
        glBindAttribLocation(program, attribs[i].slot, attribs[i].name);
    }
#endif

    glLinkProgram(program);

    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked)
    {
        char log[1024];
        glGetProgramInfoLog(program, sizeof(log), nullptr, log);
        platformError("Linking failed for %s:\n%s", name, log);
    }

    glDetachShader(program, vs);
    glDetachShader(program, fs);

    return program;
}

#ifndef SHADER_RELOAD
static void BuildFlatBlocks(ShaderHandle handle, GLuint program, const ShaderData &vertData, const ShaderData &fragData)
{
    const UboLayout *layouts[MaxUniformBlocks]{};

    for (const ShaderData *data : { &vertData, &fragData })
    {
        for (int i = 0; i < data->uboCount; i++)
        {
            const UboLayout *layout = data->ubos[i];
            int binding = layout->binding;
            GL3_ASSERT(binding < MaxUniformBlocks);

            if (layouts[binding])
            {
                GL3_ASSERT(layouts[binding] == layout);
                continue;
            }

            layouts[binding] = layout;
        }
    }

    for (int binding = 0; binding < MaxUniformBlocks; binding++)
    {
        const UboLayout *layout = layouts[binding];
        if (!layout)
        {
            continue;
        }

        FlatBlock &block = g_shaderFlatBlocks[handle][binding];
        block.layout = layout;
        block.locationOffset = static_cast<int>(s_state.flatLocations.size());

        for (int i = 0; i < layout->memberCount; i++)
        {
            s_state.flatLocations.push_back(glGetUniformLocation(program, layout->members[i].name));
        }
    }
}
#endif

#ifndef SHADER_RELOAD
static void BuildShaderVariant(
    const ShaderInfo &info,
    const ShaderData &vertData,
    const ShaderData &fragData,
    const std::string &baseVertSrc,
    const std::string &baseFragSrc,
    const std::string &prologue,
    int variantIndex)
#else
static void BuildShaderVariant(
    const ShaderInfo &info,
    const std::string &baseVertSrc,
    const std::string &baseFragSrc,
    const std::string &prologue,
    int variantIndex)
#endif
{
    ShaderHandle handle = static_cast<ShaderHandle>(info.baseHandle + variantIndex);

    if (g_shaderPrograms[handle])
    {
        glDeleteProgram(g_shaderPrograms[handle]);
        g_shaderPrograms[handle] = 0;
    }

    std::string fullVertSrc = GenerateVariantSource(prologue + baseVertSrc, info.defines, variantIndex);
    std::string fullFragSrc = GenerateVariantSource(prologue + baseFragSrc, info.defines, variantIndex);

    GLuint vertShader = GetOrCompileShader(info.name, fullVertSrc, GL_VERTEX_SHADER);
    GLuint fragShader = GetOrCompileShader(info.name, fullFragSrc, GL_FRAGMENT_SHADER);

#ifndef SHADER_RELOAD
    GLuint program = LinkShaderProgram(info.name, vertShader, fragShader, vertData.attribs, vertData.attribCount);
#else
    GLuint program = LinkShaderProgram(info.name, vertShader, fragShader);
#endif
    g_shaderPrograms[handle] = program;

#ifndef SHADER_RELOAD
    if (GLAD_GL_ARB_uniform_buffer_object)
    {
        BindUniformBlocks(program, vertData, fragData);
    }
    else
    {
        BuildFlatBlocks(handle, program, vertData, fragData);
    }

    SetupSamplers(program, vertData, fragData);
#endif
}

#ifdef SHADER_RELOAD
static void ShaderReload()
{
    shaderUpdate(true);
}
#endif

void shaderInit()
{
#ifdef SHADER_RELOAD
    g_engfuncs.pfnAddCommand("gl3_shader_reload", ShaderReload);
#endif
}

void shaderUpdate(bool forceRecompile)
{
    if (!s_state.recompileQueued && !forceRecompile)
    {
        return;
    }

    s_state.recompileQueued = false;

    g_engfuncs.Con_Printf("Shader recompile triggered\n");

    s_state.cacheGeneration++;

#ifndef SHADER_RELOAD
    memset(g_shaderFlatBlocks, 0, sizeof(g_shaderFlatBlocks));
    s_state.flatLocations.clear();
#endif

    // fit the lightgamma curve (FIXME)
    std::string lightgammaSource = LightGammaGLSL(s_state.gamma, s_state.lightgamma, s_state.brightness);

    for (int i = 0; i < s_state.registeredCount; i++)
    {
        const ShaderInfo &info = s_state.registeredShaders[i];
        int variantCount = static_cast<int>(1 << info.defines.size());

        std::string baseVert, baseFrag;
#ifdef SHADER_RELOAD
        LoadShaderPairSource(info.name, baseVert, baseFrag);

        for (int v = 0; v < variantCount; v++)
        {
            BuildShaderVariant(info, baseVert, baseFrag, lightgammaSource, v);
        }
#else
        char vertName[256];
        char fragName[256];

        snprintf(vertName, sizeof(vertName), "%s.vert", info.name);
        snprintf(fragName, sizeof(fragName), "%s.frag", info.name);

        const ShaderData &vertData = FindShaderData(vertName);
        const ShaderData &fragData = FindShaderData(fragName);

        if (GLAD_GL_ARB_uniform_buffer_object)
        {
            baseVert.assign(reinterpret_cast<const char *>(vertData.data140), vertData.size140);
            baseFrag.assign(reinterpret_cast<const char *>(fragData.data140), fragData.size140);
        }
        else
        {
            baseVert.assign(reinterpret_cast<const char *>(vertData.data120), vertData.size120);
            baseFrag.assign(reinterpret_cast<const char *>(fragData.data120), fragData.size120);
        }

        for (int v = 0; v < variantCount; v++)
        {
            BuildShaderVariant(info, vertData, fragData, baseVert, baseFrag, lightgammaSource, v);
        }
#endif
    }

#ifndef SHADER_RELOAD
    g_flatUniformLocations = s_state.flatLocations.data();
#endif

    // delete shaders that are not used by the current programs (probably won't be used by future programs either)
    for (auto it = s_state.shaderCache.begin(); it != s_state.shaderCache.end();)
    {
        const CachedShader &entry = it->second;
        if (entry.lastUsedGeneration != s_state.cacheGeneration)
        {
            glDeleteShader(entry.handle);
            it = s_state.shaderCache.erase(it);
        }
        else
        {
            it++;
        }
    }
}

void shaderUpdateGamma(float brightness, float gamma, float lightgamma, bool overbright)
{
    if (s_state.brightness != brightness || s_state.gamma != gamma || s_state.lightgamma != lightgamma || s_state.overbright != overbright)
    {
        s_state.brightness = brightness;
        s_state.gamma = gamma;
        s_state.lightgamma = lightgamma;
        s_state.overbright = overbright;
        s_state.recompileQueued = true;
    }
}

ShaderHandle shaderRegister(const char *name, Span<const char *const> defines)
{
    GL3_ASSERT(s_state.registeredCount < MaxRegisteredShaders);
    GL3_ASSERT(defines.size() < 8);

    int variantCount = 1 << defines.size();
    GL3_ASSERT(s_state.programCount + variantCount <= MaxShaderPrograms);

    ShaderHandle base = static_cast<ShaderHandle>(s_state.programCount);
    s_state.programCount += variantCount;

    ShaderInfo &info = s_state.registeredShaders[s_state.registeredCount++];
    info.name = name;
    info.baseHandle = base;
    info.defines = defines;

    return base;
}

}
