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
    Matrix3x4 modelMatrix;

    // room for 4 lights, but only 3 used
    Vector4 elights[3]; // x,y,z
    Vector4 elightColors[3]; // r,g,b

    int modelFlags;
    int boneTexelBase;
    int padding[2];
};

struct StudioTextureConstants
{
    Vector2 uvScale;
    int textureFlags;
    int padding;
};

static StudioPass s_passSubmit;

static int s_drawCallStart = -1;

static GLuint s_glowShellTexture;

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
            GL3_ASSERT(attachment >= 0 && attachment <= 4);

            if (attachment)
            {
                elight->origin = entity->attachment[attachment - 1];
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

static void StudioSetConstants(StudioContext &context)
{
    GL3_ASSERT(context.header->numbones <= MAXSTUDIOBONES);

    StudioConstants constants{};

    const StudioCache &cache = *context.cache;
    const auto *bones = reinterpret_cast<const Matrix3x4 *>(g_engineStudio.StudioGetBoneTransform());

    if (cache.skinnedBoneCount == 1)
    {
        constants.modelMatrix = bones[cache.skinnedBones[0]];
    }
    else
    {
        TexelSpan span = dynamicTextureData(3 * cache.skinnedBoneCount);

        Matrix3x4 *dest = static_cast<Matrix3x4 *>(span.data);
        for (int i = 0; i < cache.skinnedBoneCount; i++)
        {
            dest[i] = bones[cache.skinnedBones[i]];
        }

        constants.boneTexelBase = span.texelOffset;
        commandBindTexture(T_VERTEX, GL_TEXTURE_BUFFER, span.texture);
    }

    constants.modelFlags |= ((s_passSubmit == StudioPass::Viewmodel) ? STUDIO_MDL_VIEWMODEL : 0);
    constants.modelFlags |= ((context.rendermode == kRenderTransAdd) ? STUDIO_MDL_ADDITIVE : 0);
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
        if (context.rendermode == kRenderTransAdd)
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

    commandSetUniformData(CB_MODEL, &constants, sizeof(constants));
}

void studioSetupRenderer(StudioContext &context, int rendermode)
{
    context.rendermode = rendermode;

    // set the model to be rendered (vertex buffer set in studioDrawPoints)
    commandBindIndexBuffer(context.cache->indexBuffer);

    StudioSetConstants(context);

    // set the rendermode here too
    if (rendermode != kRenderNormal)
    {
        if (rendermode == kRenderTransAdd)
        {
            commandBlendMode(BlendMode::One_One);
            commandDepthMask(GL_FALSE);
        }
        else
        {
            commandBlendMode(BlendMode::SrcAlpha_InvSrcAlpha);
        }
    }

    if (s_passSubmit == StudioPass::Viewmodel && cl_righthand && cl_righthand->value)
    {
        // disable culling for flipped viewmodels
        commandCullFace(GL_FALSE);
    }
}

void studioRestoreRenderer(StudioContext &context)
{
    // restore blending and depth mask i guess
    if (context.rendermode != kRenderNormal)
    {
        commandBlendMode(BlendMode::Disable);

        if (context.rendermode == kRenderTransAdd)
        {
            commandDepthMask(GL_TRUE);
        }
    }

    if (s_passSubmit == StudioPass::Viewmodel && cl_righthand && cl_righthand->value)
    {
        commandCullFace(GL_TRUE);
    }
}

// selects and uses the correct shader program, sets uniforms on the default block
static void StudioUseProgram(StudioContext &context, mstudiotexture_t *texture, int textureFlags)
{
    bool glowShell = (context.entity->curstate.renderfx == kRenderFxGlowShell);
    unsigned singleBone = (context.cache->skinnedBoneCount == 1);

    if (glowShell)
    {
        commandUseProgram(shaderSelect(s_shaderGlowShell, singleBone));
    }
    else
    {
        StudioShaderOptions options{};
        options.alphaTest = (textureFlags & STUDIO_NF_MASKED) ? 1 : 0;
        options.hasElights = StudioHasElights(context);
        options.singleBone = singleBone;
        commandUseProgram(shaderSelect(s_shader, options));
    }

    StudioTextureConstants constants{};

    // FIXME: pulll 64 from chrome texture... also, use this for all chrome?
    float scale = glowShell ? 64.0f : 1.0f;
    constants.uvScale = { scale / texture->width, scale / texture->height };

    if (!glowShell)
    {
        constants.textureFlags |= ((textureFlags & STUDIO_NF_FULLBRIGHT) ? STUDIO_TEX_FULLBRIGHT : 0);
        constants.textureFlags |= ((textureFlags & STUDIO_NF_FLATSHADE) ? STUDIO_TEX_FLATSHADE : 0);
        constants.textureFlags |= ((textureFlags & STUDIO_NF_CHROME)  ? STUDIO_TEX_CHROME : 0);
    }

    // FIXME: this is going to blow our head off later, ideally these would be deduped but not currently possible
    commandSetUniformData(CB_TEXTURE, &constants, sizeof(constants));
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

    int forceFlags = g_engineStudio.GetForceFaceFlags();

    for (int i = 0; i < mem_submodel->subMeshCount; i++)
    {
        StudioSubMesh *mem_mesh = &mem_submodel->subMeshes[i];
        int textureIndex = skins[mem_mesh->skinref];
        mstudiotexture_t *texture = &textures[textureIndex];

        bool additive = ((texture->flags & STUDIO_NF_ADDITIVE)  && context.rendermode == kRenderNormal);
        if (additive)
        {
            commandBlendMode(BlendMode::One_One);
            commandDepthMask(GL_FALSE);

            // motherfuckers love their additive chrome
            // layers, make sure we render them correctly
            // FIXME: do lequal everywhere??? might have other such cases
            commandDepthTest(DepthTest::LessEqual);
        }

        StudioUseProgram(context, texture, texture->flags | forceFlags);

        if (forceFlags & STUDIO_NF_CHROME)
        {
            // glowshell texture comes from triapi
           commandBindTexture(T_DIFFUSE, GL_TEXTURE_2D, s_glowShellTexture);
        }
        else
        {
            GLuint textureName = SetupSkin(context.entity, textureheader, texture, textureIndex);
            commandBindTexture(T_DIFFUSE, GL_TEXTURE_2D, textureName);
        }

        commandBindVertexBuffer(context.cache->vertexBuffer, VertexFormatStudio, mem_mesh->baseVertex);

        commandDrawElements(GL_TRIANGLES,
            mem_mesh->indexCount,
            GL_UNSIGNED_SHORT,
            mem_mesh->indexOffsetInBytes);

        if (additive)
        {
            commandBlendMode(BlendMode::Disable);
            commandDepthMask(GL_TRUE);
            commandDepthTest(DepthTest::Less);
        }
    }
}

void studioBeginModels(StudioPass pass)
{
    s_passSubmit = pass;

    GL3_ASSERT(s_drawCallStart == -1);
    s_drawCallStart = commandDrawCallCount();
}

static bool CompareOpaque(const DrawCall &a, const DrawCall &b)
{
    bool opaqueA = (a.pipeline.blendMode == BlendMode::Disable);
    bool opaqueB = (b.pipeline.blendMode == BlendMode::Disable);

    if (opaqueA != opaqueB)
    {
        return opaqueA;
    }

    if (opaqueA)
    {
        if (a.pipeline.shader != b.pipeline.shader)
        {
            return a.pipeline.shader < b.pipeline.shader;
        }

        if (a.texture.names[0] != b.texture.names[0])
        {
            return a.texture.names[0] < b.texture.names[0];
        }
    }

    // i guess...
    return a.uniform.slots[CB_MODEL] < b.uniform.slots[CB_MODEL];
}

void studioEndModels()
{
    GL3_ASSERT(s_drawCallStart != -1);
    int beginIndex = s_drawCallStart;
    int endIndex = commandDrawCallCount();
    s_drawCallStart = -1;

    if (s_passSubmit == StudioPass::Solid)
    {
        std::sort(
            commandDrawCallBase() + beginIndex,
            commandDrawCallBase() + endIndex,
            CompareOpaque);
    }
}

void studioSetGlowShellTexture(GLuint texture)
{
    s_glowShellTexture = texture;
}

}
