#include "stdafx.h"
#include "texture.h"
#include "gamma.h"
#include "stb_image.h"

namespace Render
{

constexpr int MaxTextures = 256;

struct Texture
{
    char name[64];
    GLenum target;
    GLuint texture;
    bool mipmapped;
};

struct TextureMode
{
    const char *name;
    int min, mag;
};

static cvar_t *gl_texturemode;
static char s_texturemodeString[32];

// anisotropic filtering support. who the fuck implemented this? they misspelt the cvar name,
// don't check if EXT_texture_filter_anisotropic is supported, and don't clamp the value
static cvar_t *gl_ansio;

// EXT_texture_filter_anisotropic
static float s_maxAnisotropy = 0;

// defaults not used but set just in case
// actually defaults are used with old enough engines...
static int s_minFilter = GL_LINEAR_MIPMAP_LINEAR;
static int s_magFilter = GL_LINEAR;

static int s_textureCount;
static Texture s_textures[MaxTextures];

static const TextureMode s_textureModes[] = {
    { "GL_NEAREST", GL_NEAREST, GL_NEAREST },
    { "GL_LINEAR", GL_LINEAR, GL_LINEAR },
    { "GL_NEAREST_MIPMAP_NEAREST", GL_NEAREST_MIPMAP_NEAREST, GL_NEAREST },
    { "GL_LINEAR_MIPMAP_NEAREST", GL_LINEAR_MIPMAP_NEAREST, GL_LINEAR },
    { "GL_NEAREST_MIPMAP_LINEAR", GL_NEAREST_MIPMAP_LINEAR, GL_NEAREST },
    { "GL_LINEAR_MIPMAP_LINEAR", GL_LINEAR_MIPMAP_LINEAR, GL_LINEAR }
};

static int MiplessFilter(int filter)
{
    switch (filter)
    {
    case GL_NEAREST_MIPMAP_NEAREST:
    case GL_NEAREST_MIPMAP_LINEAR:
        return GL_NEAREST;

    case GL_LINEAR_MIPMAP_NEAREST:
    case GL_LINEAR_MIPMAP_LINEAR:
        return GL_LINEAR;
    }

    return filter;
}

static bool UpdateTextureFilters()
{
    for (const TextureMode &mode : s_textureModes)
    {
        if (!Q_strcasecmp(mode.name, s_texturemodeString))
        {
            s_minFilter = mode.min;
            s_magFilter = mode.mag;
            return true;
        }
    }

    return false;
}

void textureInit()
{
    gl_texturemode = g_engfuncs.pfnGetCvarPointer("gl_texturemode");

    if (GLAD_GL_EXT_texture_filter_anisotropic)
    {
        gl_ansio = g_engfuncs.pfnGetCvarPointer("gl_ansio");
        glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &s_maxAnisotropy);
    }
}

static void BindAndSetFilter(Texture &texture)
{
    // bind it and set the texture mode
    glBindTexture(texture.target, texture.texture);

    // FIXME: this sucks
    if (texture.mipmapped)
    {
        glTexParameteri(texture.target, GL_TEXTURE_MIN_FILTER, s_minFilter);
        glTexParameteri(texture.target, GL_TEXTURE_MAG_FILTER, s_magFilter);

        if (gl_ansio)
        {
            float anisotropy = Q_clamp(gl_ansio->value, 1.0f, s_maxAnisotropy);
            glTexParameterf(texture.target, GL_TEXTURE_MAX_ANISOTROPY_EXT, anisotropy);
        }
    }
    else
    {
        glTexParameteri(texture.target, GL_TEXTURE_MIN_FILTER, MiplessFilter(s_minFilter));
        glTexParameteri(texture.target, GL_TEXTURE_MAG_FILTER, MiplessFilter(s_magFilter));
    }
}

void textureUpdate()
{
    if (!gl_texturemode)
    {
        // can't know this
        return;
    }

    if (!strcmp(s_texturemodeString, gl_texturemode->string))
    {
        return;
    }

    Q_strcpy_truncate(s_texturemodeString, gl_texturemode->string);

    if (!UpdateTextureFilters())
    {
        // bad cvar value i guess
        GL3_ASSERT(false);
        return;
    }

    // update all of the textures
    for (int i = 0; i < s_textureCount; i++)
    {
        Texture &texture = s_textures[i];
        BindAndSetFilter(texture);
    }
}

void textureGenTextures(GLsizei n, GLuint *textures)
{
    static GLuint current = 55555;

    for (GLsizei i = 0; i < n; i++)
    {
        GL3_ASSERT(!glIsTexture(current));
        textures[i] = current++;
    }
}

GLuint textureFind(GLenum target, const char *name)
{
    for (int i = 0; i < s_textureCount; i++)
    {
        const Texture &texture = s_textures[i];
        if (texture.target == target && !strcmp(texture.name, name))
        {
            return texture.texture;
        }
    }

    return 0;
}

GLuint textureAllocateAndBind(GLenum target, const char *name, bool mipmapped)
{
    GL3_ASSERT(textureFind(target, name) == 0);

    if (s_textureCount >= Q_countof(s_textures))
    {
        platformError("Texture cache full");
    }

    Texture &texture = s_textures[s_textureCount++];
    if (!Q_strcpy_truncate(texture.name, name))
    {
        GL3_ASSERT(false);
        return 0;
    }

    texture.target = target;
    textureGenTextures(1, &texture.texture);
    texture.mipmapped = mipmapped;

    BindAndSetFilter(texture);

    return texture.texture;
}

GLuint textureLoad2D(const char *path, bool mipmapped, bool gamma)
{
    int fileSize;
    byte *file = g_engfuncs.COM_LoadFile(const_cast<char *>(path), 5, &fileSize);
    if (!file)
    {
        return 0;
    }

    int width, height, comp;
    byte *data = stbi_load_from_memory(file, fileSize, &width, &height, &comp, 4);
    g_engfuncs.COM_FreeFile(file);

    if (!data)
    {
        return 0;
    }

    GLuint texture = textureAllocateAndBind(GL_TEXTURE_2D, path, mipmapped);
    if (!texture)
    {
        stbi_image_free(data);
        return 0;
    }

    if (gamma)
    {
        int s = width * height * 4;

        for (int i = 0; i < s; i += 4)
        {
            data[i + 0] = g_gammaTextureTable[data[i + 0]];
            data[i + 1] = g_gammaTextureTable[data[i + 1]];
            data[i + 2] = g_gammaTextureTable[data[i + 2]];
        }
    }

    glTexParameteri(GL_TEXTURE_2D, GL_GENERATE_MIPMAP, mipmapped ? GL_TRUE : GL_FALSE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, data);
    glTexParameteri(GL_TEXTURE_2D, GL_GENERATE_MIPMAP, GL_FALSE);

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);

    stbi_image_free(data);
    return texture;
}

}
