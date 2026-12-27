#include "stdafx.h"
#include "studio_render.h"
#include "studio_cache.h"
#include "studio_misc.h"
#include "studio_proxy.h"
#include "gamma.h"
#include "commandbuffer.h"
#include "brush.h"

namespace Render
{

// must match shader
struct StudioConstants
{
    Vector4 renderColor; // linear when HAS_ELIGHTS is defined
    Vector4 lightDirAndAmbient;
    Vector4 chromeOriginAndShade; // w is shell scale for glowshell, shadelight otherwise
    int viewmodel;
    int additive;
    int boneTexelBase;
    int padding; // !!! needed
    Matrix3x4 modelMatrix;

    // room for 4 lights, but only 3 used
    Vector4 elights[3]; // x,y,z
    Vector4 elightColors[3]; // r,g,b
};

struct StudioTextureConstants
{
    Vector2 uvScale;

    // not used for glowshell
    // separate bools for GLSL 1.20
    int fullbright;
    int flatshade;
    int chrome;
    int padding;
};

// FIXME: remove this crap... temporary until we have global sort
struct StudioDrawCall
{
    UniformSpan model;
    GLuint boneTexture;

    GLuint vertexBuffer;
    GLuint indexBuffer;
    int baseVertex;
    GLsizei indexCount;
    GLsizei indexOffset;

    ShaderHandle shader;
    bool blend;
    bool additive;
    GLuint texture;
    StudioTextureConstants material;

    int sequence;
};

static StudioPass s_pass;
static StudioDrawCall s_drawCall;
static std::vector<StudioDrawCall> s_drawCalls;
static GLuint s_glowShellTexture;

const VertexFormat g_studioVertexFormat = MakeVertexFormat<StudioVertex>({
    { &StudioVertex::position },
    { &StudioVertex::texCoord },
    { &StudioVertex::normalAndBone },
    { &StudioVertex::smoothNormal }
});

static constexpr const char *s_shaderDefines[] = {
    "ALPHA_TEST",
    "HAS_ELIGHTS",
    "SINGLE_BONE",
};

// must match s_shaderDefines
struct StudioShaderOptions
{
    unsigned alphaTest;
    unsigned hasElights;
    unsigned singleBone;
};

static constexpr const char* s_shaderDefinesGlowShell[] = {
    "SINGLE_BONE",
};

static ShaderHandle s_shader;
static ShaderHandle s_shaderGlowShell;

static cvar_t *r_glowshellfreq;
static cvar_t *cl_righthand;

void studioRenderInit()
{
    s_shader = shaderRegister<StudioShaderOptions>("studio", s_shaderDefines);
    s_shaderGlowShell = shaderRegister<unsigned>("studio_glowshell", s_shaderDefinesGlowShell);

    r_glowshellfreq = g_engfuncs.pfnGetCvarPointer("r_glowshellfreq");
    cl_righthand = g_engfuncs.pfnGetCvarPointer("cl_righthand");

    s_drawCalls.reserve(512);
}

template<typename T>
T *StudioGet(void *base, int offset)
{
    return (T *)((byte *)base + offset);
}

void studioSetupModel(StudioContext &context, int bodypartIndex, mstudiobodyparts_t **ppbodypart, mstudiomodel_t **ppsubmodel)
{
    if (bodypartIndex > context.header->numbodyparts)
        bodypartIndex = 0;

    mstudiobodyparts_t *bodyparts = StudioGet<mstudiobodyparts_t>(context.header, context.header->bodypartindex);
    mstudiobodyparts_t *bodypart = &bodyparts[bodypartIndex];
    mstudiomodel_t *submodels = StudioGet<mstudiomodel_t>(context.header, bodypart->modelindex);

    StudioBodypart *rendererBodypart = &context.cache->bodyparts[bodypartIndex];

    int model_index = (context.entity->curstate.body / bodypart->base) % bodypart->nummodels;

    context.rendererSubModel = &rendererBodypart->models[model_index];

    // set these for the game (most likely not used but just in case)
    *ppbodypart = bodypart;
    *ppsubmodel = &submodels[model_index];
}

void studioEntityLight(StudioContext &context)
{
    context.elightCount = 0;
    memset(context.elightColors, 0, sizeof(context.elightColors));
    memset(context.elightPositions, 0, sizeof(context.elightPositions));

    float strengths[STUDIO_MAX_ELIGHTS]{};

    float max_radius = 1000000;
    float min_radius = 0;

    cl_entity_t *entity = context.entity;

    for (int i = 0; i < MAX_ELIGHTS; i++)
    {
        dlight_t *elight = &g_elights[i];

        if (elight->die <= g_engfuncs.GetClientTime())
        {
            continue;
        }

        if (elight->radius <= min_radius)
        {
            continue;
        }

        if ((elight->key & 0xFFF) == entity->index)
        {
            int attachment = (elight->key >> 12) & 0xF;
            GL3_ASSERT(attachment >= 0 && attachment < 4);

            if (attachment)
            {
                elight->origin = entity->attachment[attachment];
            }
            else
            {
                elight->origin = entity->origin;
            }
        }

        Vector3 direction = entity->origin - elight->origin;
        float distanceSquared = Dot(direction, direction);

        float radiusSquared = elight->radius * elight->radius;

        float strength;

        if (distanceSquared <= radiusSquared)
        {
            strength = 1;
        }
        else
        {
            strength = radiusSquared / distanceSquared;
            if (strength <= 0.004f)
            {
                continue;
            }
        }

        int index = context.elightCount;

        if (context.elightCount >= STUDIO_MAX_ELIGHTS)
        {
            index = -1;

            for (int j = 0; j < context.elightCount; j++)
            {
                if (strengths[j] < max_radius && strengths[j] < strength)
                {
                    index = j;
                    max_radius = strengths[j];
                }
            }
        }

        if (index == -1)
        {
            continue;
        }

        strengths[index] = strength;

        context.elightPositions[index] = elight->origin;

        context.elightColors[index].x = g_gammaLinearTable[elight->color.r] * (1.0f / 255.0f) * radiusSquared;
        context.elightColors[index].y = g_gammaLinearTable[elight->color.g] * (1.0f / 255.0f) * radiusSquared;
        context.elightColors[index].z = g_gammaLinearTable[elight->color.b] * (1.0f / 255.0f) * radiusSquared;

        if (index >= context.elightCount)
        {
            context.elightCount = index + 1;
        }
    }
}

void studioSetupLighting(StudioContext &context, const alight_t *lighting)
{
    // store in context, will get copied to the constant buffer in studioSetupRenderer
    context.ambientlight = static_cast<float>(lighting->ambientlight) * (1.0f / 255.0f);
    context.shadelight = static_cast<float>(lighting->shadelight) * (1.0f / 255.0f);
    context.lightcolor = lighting->color;
    context.lightvec = { lighting->plightvec[0], lighting->plightvec[1], lighting->plightvec[2] };
}

// FIXME: bullshit!!!
static bool StudioHasElights(const StudioContext &context)
{
    return context.elightCount > 0
        && context.rendermode != kRenderTransAdd
        && context.entity->curstate.renderfx != kRenderFxGlowShell;
}

static void CopyBones(const StudioBonePalette &palette, Matrix3x4 *dest)
{
    const auto *bones = reinterpret_cast<const Matrix3x4 *>(g_engineStudio.StudioGetBoneTransform());
    for (int i = 0; i < palette.boneCount; i++)
    {
        dest[i] = bones[palette.bones[i]];
    }
}

static void StudioSetConstants(StudioContext &context)
{
    GL3_ASSERT(context.header->numbones <= MAXSTUDIOBONES);

    StudioConstants constants{};

    GL3_ASSERT(context.cache->paletteCount == 1);
    const StudioBonePalette &palette = context.cache->palettes[0];

    if (palette.boneCount == 1)
    {
        CopyBones(palette, &constants.modelMatrix);
    }
    else
    {
        TexelSpan span = dynamicTextureData(3 * palette.boneCount);
        CopyBones(palette, static_cast<Matrix3x4 *>(span.data));
        constants.boneTexelBase = span.texelOffset;
        s_drawCall.boneTexture = span.texture;
    }

    constants.viewmodel = (s_pass == StudioPass::Viewmodel);
    constants.additive = (context.rendermode == kRenderTransAdd);
    constants.lightDirAndAmbient = { context.lightvec, context.ambientlight };

    entity_state_t &state = context.entity->curstate;
    if (state.renderfx == kRenderFxGlowShell)
    {
        // glowshell specific
        float offset = r_glowshellfreq->value * g_engfuncs.GetClientTime();
        constants.chromeOriginAndShade.x = cosf(offset) * 4000.0f;
        constants.chromeOriginAndShade.y = sinf(offset) * 4000.0f;
        constants.chromeOriginAndShade.z = cosf(offset * 0.33f) * 4000.0f;
        constants.chromeOriginAndShade.w = static_cast<float>(state.renderamt) * 0.05f;

        constants.renderColor.x = state.rendercolor.r * (1.0f / 255);
        constants.renderColor.y = state.rendercolor.g * (1.0f / 255);
        constants.renderColor.z = state.rendercolor.b * (1.0f / 255);
        constants.renderColor.w = 1.0f;
    }
    else
    {
        if (constants.additive)
        {
            constants.renderColor = { context.blend, context.blend, context.blend, 1 };
        }
        else
        {
            constants.renderColor = { context.lightcolor, context.blend };
        }

        constants.chromeOriginAndShade = { g_state.viewOrigin, context.shadelight };
    }

    if (StudioHasElights(context))
    {
        // convert rendercolor to linear rgb for elights...
        constants.renderColor.x = powf(constants.renderColor.x, g_gamma);
        constants.renderColor.y = powf(constants.renderColor.y, g_gamma);
        constants.renderColor.z = powf(constants.renderColor.z, g_gamma);

        // the shader assumes this
        static_assert(STUDIO_MAX_ELIGHTS == 3, "bruh");

        Vector3 *pos = context.elightPositions;
        constants.elights[0] = { pos[0].x, pos[1].x, pos[2].x, 0 };
        constants.elights[1] = { pos[0].y, pos[1].y, pos[2].y, 0 };
        constants.elights[2] = { pos[0].z, pos[1].z, pos[2].z, 0 };

        Vector3 *rgb = context.elightColors;
        constants.elightColors[0] = { rgb[0].x, rgb[1].x, rgb[2].x, 0 };
        constants.elightColors[1] = { rgb[0].y, rgb[1].y, rgb[2].y, 0 };
        constants.elightColors[2] = { rgb[0].z, rgb[1].z, rgb[2].z, 0 };
    }

    s_drawCall.model = dynamicUniformData(UniformBlock::Model, &constants, sizeof(constants));
}

void studioSetupRenderer(StudioContext &context, int rendermode)
{
    context.rendermode = rendermode;

    s_drawCall = {};
    s_drawCall.vertexBuffer = context.cache->vertexBuffer;
    s_drawCall.indexBuffer = context.cache->indexBuffer;

    StudioSetConstants(context);

    if (s_pass == StudioPass::Viewmodel && cl_righthand && cl_righthand->value)
    {
        // disable culling for flipped viewmodels
        commandCullFace(GL_FALSE);
    }
}

void studioRestoreRenderer(StudioContext &context)
{
    if (s_pass != StudioPass::Solid)
    {
        commandBlendEnable(GL_FALSE);
        commandDepthMask(GL_TRUE);
    }

    if (s_pass == StudioPass::Viewmodel && cl_righthand && cl_righthand->value)
    {
        commandCullFace(GL_TRUE);
    }
}

// selects and uses the correct shader program, sets uniforms on the default block
static void StudioUseProgram(StudioDrawCall &draw, StudioContext &context, mstudiotexture_t *texture, int textureFlags)
{
    bool glowShell = (context.entity->curstate.renderfx == kRenderFxGlowShell);
    unsigned singleBone = (context.cache->palettes[0].boneCount == 1);

    if (glowShell)
    {
        draw.shader = shaderSelect(s_shaderGlowShell, singleBone);
    }
    else
    {
        StudioShaderOptions options{};
        options.alphaTest = (textureFlags & STUDIO_NF_MASKED) ? 1 : 0;
        options.hasElights = StudioHasElights(context);
        options.singleBone = singleBone;
        draw.shader = shaderSelect(s_shader, options);
    }

    StudioTextureConstants &constants = draw.material;

    // FIXME: pulll 64 from chrome texture... also, use this for all chrome?
    float scale = glowShell ? 64.0f : 1.0f;
    constants.uvScale = { scale / texture->width, scale / texture->height };

    if (!glowShell)
    {
        constants.fullbright = (textureFlags & STUDIO_NF_FULLBRIGHT) != 0;
        constants.flatshade = (textureFlags & STUDIO_NF_FLATSHADE) != 0;
        constants.chrome = (textureFlags & STUDIO_NF_CHROME) != 0;
    }
}

static bool IsRemapSkin(const char *texture)
{
    if (!Q_strcasecmp(texture, "DM_Base.bmp"))
    {
        // old system
        return true;
    }

    if (Q_strcasecmp(texture, "Remap", 5))
    {
        // not remapped
        return false;
    }

    size_t length = strlen(texture);
    if (length == 18)
    {
        // short form REMAPC_???_???.BMP
        return (texture[5] == 'c' || texture[5] == 'C');
    }

    // long form REMAP?_???_???_???.BMP
    return (length == 22);
}

static GLuint SetupSkin(cl_entity_t *entity, studiohdr_t *textureheader, mstudiotexture_t *texture, int textureIndex)
{
    // avoid calling StudioSetupSkin by any means necessary
    if (entity->index <= 0 || !IsRemapSkin(texture->name))
    {
        return texture->index;
    }

    // this will do all of the fucked up stuff and eventually call glBindTexture
    g_engineStudio.StudioSetupSkin(textureheader, textureIndex);

#ifdef SCHIZO_DEBUG
    GLint activeTexture;
    glGetIntegerv(GL_ACTIVE_TEXTURE, &activeTexture);
    GL3_ASSERT(activeTexture == GL_TEXTURE0);
#endif

    // get the right texture from the driver shadow state
    // common sense would suggest that this wouldn't cause any issues, but i guess we'll see...
    GLint textureName;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &textureName);
    return textureName;
}

static void SubmitStudioDraw(const StudioDrawCall &draw)
{
    commandBlendEnable(draw.blend);

    if (draw.additive)
    {
        commandBlendFunc(GL_ONE, GL_ONE);
    }
    else if (draw.blend)
    {
        commandBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    }

    commandDepthMask(!draw.additive);

    commandUseProgram(draw.shader);
    commandBindUniformBuffer(UniformBlock::Model, draw.model.buffer, draw.model.byteOffset, draw.model.size);

    if (draw.boneTexture)
    {
        commandBindTexture(1, GL_TEXTURE_BUFFER, draw.boneTexture);
    }

    commandSetUniformData(UniformBlock::Texture, &draw.material, sizeof(draw.material));
    commandBindTexture(0, GL_TEXTURE_2D, draw.texture);
    commandBindIndexBuffer(draw.indexBuffer);
    commandBindVertexBuffer(draw.vertexBuffer, g_studioVertexFormat, draw.baseVertex);
    commandDrawElements(GL_TRIANGLES, draw.indexCount, GL_UNSIGNED_SHORT, draw.indexOffset);
}

void studioDrawPoints(StudioContext &context)
{
    studiohdr_t *header = context.header;
    studiohdr_t *textureheader = studioTextureHeader(context.model, header);

    StudioSubModel *mem_submodel = context.rendererSubModel;

    mstudiotexture_t *textures = (mstudiotexture_t *)((byte *)textureheader + textureheader->textureindex);

    short *skins = (short *)((byte *)textureheader + textureheader->skinindex);
    int skin = context.entity->curstate.skin;

    if (skin && skin < textureheader->numskinfamilies)
    {
        skins = &skins[skin * textureheader->numskinref];
    }

    int forced = g_engineStudio.GetForceFaceFlags();

    for (int i = 0; i < mem_submodel->subMeshCount; i++)
    {
        StudioSubMesh *mem_mesh = &mem_submodel->subMeshes[i];
        int textureIndex = skins[mem_mesh->skinref];
        mstudiotexture_t *texture = &textures[textureIndex];

        StudioDrawCall draw = s_drawCall;
        draw.baseVertex = static_cast<int>(mem_mesh->baseVertex);
        draw.indexCount = static_cast<GLsizei>(mem_mesh->indexCount);
        draw.indexOffset = static_cast<GLsizei>(mem_mesh->indexOffsetInBytes);
        draw.additive = context.rendermode == kRenderTransAdd
            || ((texture->flags & STUDIO_NF_ADDITIVE) && context.entity->curstate.rendermode == kRenderNormal);
        draw.blend = draw.additive || context.rendermode != kRenderNormal;

        StudioUseProgram(draw, context, texture, texture->flags | forced);

        if (forced & STUDIO_NF_CHROME)
        {
            // glowshell texture comes from triapi
            draw.texture = s_glowShellTexture;
        }
        else
        {
            draw.texture = SetupSkin(context.entity, textureheader, texture, textureIndex);
        }

        if (s_pass == StudioPass::Solid)
        {
            draw.sequence = static_cast<int>(s_drawCalls.size());
            s_drawCalls.push_back(draw);
        }
        else
        {
            SubmitStudioDraw(draw);
        }
    }
}

void studioBeginModels(StudioPass pass)
{
    GL3_ASSERT(s_drawCalls.empty());
    s_pass = pass;
}

static bool CompareOpaque(const StudioDrawCall &a, const StudioDrawCall &b)
{
    if (a.blend != b.blend)
    {
        return !a.blend;
    }

    if (!a.blend)
    {
        if (a.shader != b.shader)
        {
            return a.shader < b.shader;
        }

        if (a.texture != b.texture)
        {
            return a.texture < b.texture;
        }
    }

    // i guess...
    return a.sequence < b.sequence;
}

void studioEndModels()
{
    if (s_pass != StudioPass::Solid)
    {
        return;
    }

    std::sort(s_drawCalls.begin(), s_drawCalls.end(), CompareOpaque);

    for (const StudioDrawCall &draw : s_drawCalls)
    {
        SubmitStudioDraw(draw);
    }

    s_drawCalls.clear();

    commandBlendEnable(GL_FALSE);
    commandDepthMask(GL_TRUE);
}

void studioSetGlowShellTexture(GLuint texture)
{
    s_glowShellTexture = texture;
}

}
