#include "stdafx.h"
#include "internal.h"
#include "model_goldsrc.h"
#include "random.h"
#include "texture.h"
#include "memory.h"
#include "brush.h"
#include "decalclip.h"
#include "triapigl3.h"
#include "decal.h"

// warning: this file sucks

namespace Render
{

// tries to validate an msurface_t without dereferencing pointers
template<typename S>
static bool ValidateSurface(const goldsrc::model_t *model, const S *surface)
{
    int planeIndex = surface->plane - model->planes;
    if (planeIndex < 0 || planeIndex >= model->numplanes)
    {
        return false;
    }

    int texInfoIndex = surface->texinfo - model->texinfo;
    if (texInfoIndex < 0 || texInfoIndex >= model->numtexinfo)
    {
        return false;
    }

    // i guess it aight
    return true;
}

template<typename S>
static bool ValidateSurfaces(const goldsrc::model_t *model)
{
    S *surfaces = reinterpret_cast<S *>(model->surfaces);

    for (int i = 0; i < model->numsurfaces; i++)
    {
        if (!ValidateSurface(model, &surfaces[i]))
        {
            return false;
        }
    }

    return true;
}

static int GetSurfaceSize(const goldsrc::model_t *model)
{
    static int surfaceSize;
    if (surfaceSize)
    {
        return surfaceSize;
    }

    if (ValidateSurfaces<goldsrc::msurface_t>(model))
    {
        surfaceSize = sizeof(goldsrc::msurface_t);
        return surfaceSize;
    }

    if (ValidateSurfaces<goldsrc::msurface_new_t>(model))
    {
        surfaceSize = sizeof(goldsrc::msurface_new_t);
        return surfaceSize;
    }

    platformError("Failed to determine msurface_t size\n");
}

static const goldsrc::msurface_t *GetSurface(const goldsrc::model_t *model, int index)
{
    GL3_ASSERT(index >= 0 && index < model->numsurfaces);

    int surfaceSize = GetSurfaceSize(model);
    const byte *surface = reinterpret_cast<const byte *>(model->surfaces) + (index * surfaceSize);

    return reinterpret_cast<const goldsrc::msurface_t *>(surface);
}

// returns -1 on all error cases
static int SurfaceIndex(const goldsrc::model_t *model, goldsrc::msurface_t *surface)
{
    int surfaceSize = GetSurfaceSize(model);
    int offset = reinterpret_cast<intptr_t>(surface) - reinterpret_cast<intptr_t>(model->surfaces);
    int index = offset / surfaceSize;

    if (index < 0 || index >= model->numsurfaces)
    {
        return -1;
    }

    return index;
}

// for diagnostic prints
#ifdef SCHIZO_DEBUG
static int SurfaceIndexUnchecked(const goldsrc::model_t *model, goldsrc::msurface_t *surface)
{
    int surfaceSize = GetSurfaceSize(model);
    int offset = reinterpret_cast<intptr_t>(surface) - reinterpret_cast<intptr_t>(model->surfaces);
    int index = offset / surfaceSize;
    return index;
}
#endif

static int LookupTextureIndex(const goldsrc::model_t &model, const goldsrc::texture_t *texture)
{
    for (int i = 0; i < model.numtextures; i++)
    {
        if (model.textures[i] == texture)
        {
            return i;
        }
    }

    return -1;
}

static void LoadTextures(const goldsrc::model_t &engineModel, gl3_worldmodel_t &model)
{
    model.numtextures = engineModel.numtextures;
    model.textures = memoryLevelAlloc<gl3_texture_t>(model.numtextures);

    for (int i = 0; i < model.numtextures; i++)
    {
        const goldsrc::texture_t *source = engineModel.textures[i];
        if (!source)
        {
            // FIXME: handle this better? currently these faces are not rendered
            continue;
        }

        gl3_texture_t *dest = &model.textures[i];

        Q_strcpy(dest->name, source->name);
        dest->width = source->width;
        dest->height = source->height;
        dest->gl_texturenum = source->gl_texturenum;
        dest->anim_total = source->anim_total;
        dest->anim_min = source->anim_min;
        dest->anim_max = source->anim_max;

        if (source->anim_next)
        {
            int texture_index = LookupTextureIndex(engineModel, source->anim_next);
            if (texture_index != -1)
            {
                dest->anim_next = &model.textures[texture_index];
            }
        }

        if (source->alternate_anims)
        {
            int texture_index = LookupTextureIndex(engineModel, source->alternate_anims);
            if (texture_index != -1)
            {
                dest->alternate_anims = &model.textures[texture_index];
            }
        }
    }
}

static void LoadPlanes(const goldsrc::model_t &engineModel, gl3_worldmodel_t &model)
{
    model.numplanes = engineModel.numplanes;
    model.planes = memoryLevelAlloc<gl3_plane_t>(model.numplanes);

    for (int i = 0; i < model.numplanes; i++)
    {
        model.planes[i].normal = engineModel.planes[i].normal;
        model.planes[i].dist = engineModel.planes[i].dist;
        model.planes[i].type = engineModel.planes[i].type;
    }
}

bool GetLightmapWideTall(const goldsrc::msurface_t *surface, int &width, int &height)
{
    if (surface->flags & SURF_SKY)
    {
        return false;
    }

    if (surface->flags & SURF_WATER)
    {
        return false;
    }

    if ((surface->flags & SURF_SCROLL) && (surface->texinfo->flags & TEX_SPECIAL))
    {
        return false;
    }

    width = (surface->extents[0] >> 4) + 1;
    height = (surface->extents[1] >> 4) + 1;
    return true;
}

static void LoadFaces(const goldsrc::model_t &engineModel, gl3_worldmodel_t &model)
{
    model.numsurfaces = engineModel.numsurfaces;
    model.surfaces = memoryLevelAlloc<gl3_surface_t>(model.numsurfaces);
    model.fatsurfaces = memoryLevelAlloc<gl3_fatsurface_t>(model.numsurfaces);

    for (int i = 0; i < model.numsurfaces; i++)
    {
        const goldsrc::msurface_t *source = GetSurface(&engineModel, i);
        gl3_surface_t *dest = &model.surfaces[i];

        dest->flags = static_cast<uint16_t>(source->flags);

        int texture_index = LookupTextureIndex(engineModel, source->texinfo->texture);
        dest->texture = (texture_index == -1) ? nullptr : &model.textures[texture_index];

        int plane_index = source->plane - engineModel.planes;
        GL3_ASSERT(plane_index >= 0 && plane_index < engineModel.numplanes);
        dest->plane = &model.planes[plane_index];

        // build the fat surface
        gl3_fatsurface_t *full = &model.fatsurfaces[i];

        // vertex offset determined when building the vertex buffer
        full->numverts = source->numedges;
        GL3_ASSERT(full->numverts >= 3);

        // count styles if the surface is lightmapped
        int style_count = 0;

        if (source->samples && GetLightmapWideTall(source, full->lightmap_width, full->lightmap_height))
        {
            for (int j = 0; j < MAXLIGHTMAPS; j++)
            {
                if (source->styles[j] >= NULL_LIGHTSTYLE)
                {
                    break;
                }

                // we use lightstyle 63 as the null lightstyle so make sure we write nothing higher than that
                GL3_ASSERT(source->styles[j] < NULL_LIGHTSTYLE);

                full->styles[j] = Q_min(source->styles[j], (byte)NULL_LIGHTSTYLE);
                style_count++;
            }

            full->lightmap_data = reinterpret_cast<Color24 *>(source->samples);
        }

        // set null values, they're nonzero
        for (int j = style_count; j < MAXLIGHTMAPS; j++)
        {
            full->styles[j] = NULL_LIGHTSTYLE;
        }

        full->style_count = style_count;
    }
}

static void LoadLeafs(const goldsrc::model_t &engineModel, gl3_worldmodel_t &model)
{
    // bruh moment: model->numleafs gets stomped in Mod_LoadBrushModel so we have no way of knowing
    // how many leaves this model actually has. try to guess the amount...
    int approx_numleafs = 0;

    // this looks creepy, but i'm sure it's fine...
    for (int i = engineModel.numleafs - 1;; i++)
    {
        goldsrc::mleaf_t *leaf = &engineModel.leafs[i];

        // check minmaxs as a fallback
        bool valid = true;

        for (int j = 0; j < 3; j++)
        {
            float min = (float)(short)leaf->mins.Get(j);
            float max = (float)(short)leaf->maxs.Get(j);

            if (min != leaf->mins.Get(j) || max != leaf->maxs.Get(j))
            {
                valid = false;
                break;
            }
        }

        if (!valid)
        {
            approx_numleafs = i;
            break;
        }

        // check contents
        if (leaf->contents < -15 || leaf->contents >= 0)
        {
            approx_numleafs = i;
            break;
        }
    }

    model.numleafs = engineModel.numleafs;
    model.numleafs_total = approx_numleafs;
    model.leafs = memoryLevelAlloc<gl3_leaf_t>(model.numleafs_total);

    for (int i = 0; i < model.numleafs_total; i++)
    {
        gl3_leaf_t &dest = model.leafs[i];
        goldsrc::mleaf_t &source = engineModel.leafs[i];

        GL3_ASSERT((source.contents >= -15 && source.contents < 0));

        dest.contents = source.contents;

        dest.center = (source.mins + source.maxs) * 0.5f;
        dest.extents = (source.maxs - source.mins) * 0.5f;

        dest.compressed_vis = source.compressed_vis; // don't make a copy

        if (source.nummarksurfaces)
        {
            dest.nummarksurfaces = source.nummarksurfaces;
            dest.firstmarksurface = memoryLevelAlloc<int>(dest.nummarksurfaces);

            for (int j = 0; j < dest.nummarksurfaces; j++)
            {
                goldsrc::msurface_t *surface = source.firstmarksurface[j];

                // happens in rocket_frenzy due to marksurfaces i16 overflow,
                // shitty half life map compilers don't guard against it?
                // we could technically try to recover from this by treating marksurfaces as u16,
                // but i'm pretty sure the engine doesn't render these properly either, so don't bother
                int surface_index = SurfaceIndex(&engineModel, surface);
                if (surface_index == -1)
                {
#ifdef SCHIZO_DEBUG
                    g_engfuncs.Con_Printf("Truncating leaf %d marksurfaces from %d to %d (out of bounds surface %d/%d)\n",
                        i,
                        dest.nummarksurfaces,
                        j,
                        SurfaceIndexUnchecked(&engineModel, surface),
                        engineModel.numsurfaces);
#endif
                    dest.nummarksurfaces = j;
                    break;
                }

                dest.firstmarksurface[j] = surface_index;

                // needed because of the mess above, would go away if we supported 1<<16 max surfaces
                model.max_marksurface = Q_max(model.max_marksurface, surface_index);
            }

            for (int j = 0; j < dest.nummarksurfaces; j++)
            {
                gl3_fatsurface_t *surface = &model.fatsurfaces[dest.firstmarksurface[j]];
                if (surface->numverts)
                {
                    GL3_ASSERT(dest.contents != CONTENTS_SOLID);
                    dest.has_visible_surfaces = true;
                    break;
                }
            }
        }
    }
}

static void SetParent(gl3_node_t *node, gl3_node_t *parent)
{
    node->parent = parent;

    if (node->contents < 0)
        return;

    SetParent(node->children[0], node);
    SetParent(node->children[1], node);
}

static void LoadNodes(const goldsrc::model_t &engineModel, gl3_worldmodel_t &model)
{
    model.numnodes = engineModel.numnodes;
    model.nodes = memoryLevelAlloc<gl3_node_t>(model.numnodes);

    for (int i = 0; i < model.numnodes; i++)
    {
        gl3_node_t &dest = model.nodes[i];
        goldsrc::mnode_t &source = engineModel.nodes[i];

        GL3_ASSERT(source.contents == 0);
        dest.contents = source.contents;

        dest.center = (source.mins + source.maxs) * 0.5f;
        dest.extents = (source.maxs - source.mins) * 0.5f;

        int plane_index = source.plane - engineModel.planes;
        GL3_ASSERT(plane_index >= 0 && plane_index < engineModel.numplanes);
        dest.plane = &model.planes[plane_index];

        for (int j = 0; j < 2; j++)
        {
            if (!source.children[j])
            {
                GL3_ASSERT(false);
                continue;
            }

            int node_index = source.children[j] - engineModel.nodes;
            int leaf_index = (goldsrc::mleaf_t *)source.children[j] - engineModel.leafs;

            if (node_index >= 0 && node_index < engineModel.numnodes)
            {
                dest.children[j] = &model.nodes[node_index];
            }
            else if (leaf_index >= 0 && leaf_index < model.numleafs_total) // note how we use model.numleafs_total!!! see leaf loading code
            {
                dest.children[j] = (gl3_node_t *)&model.leafs[leaf_index];
            }
            else
            {
                GL3_ASSERT(false);
            }
        }

        dest.firstsurface = source.firstsurface;
        dest.numsurfaces = source.numsurfaces;
    }

    SetParent(model.nodes, nullptr);

    // populate has_visible_surfaces
    for (int i = 0; i < model.numleafs_total; i++)
    {
        gl3_leaf_t &leaf = model.leafs[i];
        if (!leaf.has_visible_surfaces)
        {
            continue;
        }

        gl3_node_t *node = reinterpret_cast<gl3_node_t *>(&leaf);
        node = node->parent;

        while (node && !node->has_visible_surfaces)
        {
            node->has_visible_surfaces = true;
            node = node->parent;
        }
    }
}

bool internalLoadBrushModel(model_t *model, gl3_worldmodel_t *outModel)
{
    outModel->engine_model = model;
    const goldsrc::model_t &src = *reinterpret_cast<const goldsrc::model_t *>(model);

    LoadTextures(src, *outModel);
    LoadPlanes(src, *outModel);
    LoadFaces(src, *outModel);
    LoadLeafs(src, *outModel);
    LoadNodes(src, *outModel);

    // allocate drawsurfaces arrays
    for (int i = 0; i < outModel->numsurfaces; i++)
    {
        gl3_surface_t &surface = outModel->surfaces[i];
        gl3_texture_t *texture = surface.texture;
        if (!texture)
        {
            continue;
        }

        texture->numdrawsurfaces++;

        constexpr uint32_t TexDependentMask = SURF_SKY | SURF_WATER | SURF_SCROLL;
        texture->surfflags |= surface.flags & TexDependentMask;

#ifdef SCHIZO_DEBUG
        GL3_ASSERT((texture->surfflags & TexDependentMask) == (surface.flags & TexDependentMask));
#endif
    }

    for (int i = 0; i < outModel->numtextures; i++)
    {
        gl3_texture_t &texture = outModel->textures[i];
        if (texture.numdrawsurfaces)
        {
            texture.drawsurfaces = memoryLevelAlloc<gl3_surface_t *>(texture.numdrawsurfaces);
            texture.numdrawsurfaces = 0;
        }
    }

    return true;
}

gl3_brushvert_t *internalBuildVertexBuffer(model_t *model, gl3_worldmodel_t *outModel, int &vertexCount, TempMemoryScope &temp)
{
    const goldsrc::model_t &engineModel = *reinterpret_cast<const goldsrc::model_t *>(model);

    // count vertices in this model
    int num_verts = 0;
    int num_indices = 0;

    // associate surfaces with textures
    std::vector<std::vector<int>> textureSurfaceIndices;
    textureSurfaceIndices.resize(outModel->numtextures);

    for (int j = 0; j < engineModel.numsurfaces; j++)
    {
        const goldsrc::msurface_t *surface = GetSurface(&engineModel, j);
        num_verts += surface->numedges;
        num_indices += (surface->numedges - 2) * 3;

        gl3_surface_t *dest = &outModel->surfaces[j];
        gl3_texture_t *texture = dest->texture;
        if (texture)
        {
            int textureIndex = texture - outModel->textures;
            GL3_ASSERT(textureIndex >= 0 && textureIndex < outModel->numtextures);
            textureSurfaceIndices[textureIndex].push_back(j);
        }
    }

    // this will be the maximum index count we could possibly draw
    outModel->max_index_count = num_indices;

    // temporary memory for vbo contents
    gl3_brushvert_t *vertex_buffer = temp.Alloc<gl3_brushvert_t>(num_verts);

    // same loop again for populating the vertex buffer
    int vert_offset = 0;

    // only increment the base vertex when we actually have to
    int basevertex = 0;

    for (int texid = 0; texid < outModel->numtextures; texid++)
    {
        std::vector<int> &surfids = textureSurfaceIndices[texid];

        // how many vertices this texture will add
        int numtexverts = 0;
        for (int j : surfids)
        {
            numtexverts += GetSurface(&engineModel, j)->numedges;
        }

        if (numtexverts > UINT16_MAX + 1)
        {
            platformError("Too many vertices per texture");
        }

        if (vert_offset + numtexverts - basevertex > UINT16_MAX + 1)
        {
            // this texture won't fit at the current one
            basevertex = vert_offset;
        }

        outModel->textures[texid].basevertex = basevertex;

        for (int j : surfids)
        {
            const goldsrc::msurface_t *surface = GetSurface(&engineModel, j);
            const goldsrc::mtexinfo_t *texinfo = surface->texinfo;

            int texture_width = texinfo->texture->width;
            int texture_height = texinfo->texture->height;

            gl3_surface_t *surf = &outModel->surfaces[j];
            gl3_fatsurface_t *full = &outModel->fatsurfaces[j];
            full->firstvert = vert_offset;

            int firstvert_nobase = vert_offset - basevertex;
            GL3_ASSERT(firstvert_nobase >= 0);

            surf->firstvert = firstvert_nobase;
            surf->numverts = full->numverts;

            for (int k = 0; k < surface->numedges; k++)
            {
                int vertex_num;

                int surfedge = engineModel.surfedges[surface->firstedge + k];

                if (surfedge <= 0)
                    vertex_num = engineModel.edges[-surfedge].v[1];
                else
                    vertex_num = engineModel.edges[surfedge].v[0];

                const goldsrc::mvertex_t *vertex = &engineModel.vertexes[vertex_num];
                float s = Dot(vertex->position, texinfo->vec_s) + texinfo->dist_s;
                float t = Dot(vertex->position, texinfo->vec_t) + texinfo->dist_t;

                // set the lightmap width later
                vertex_buffer[vert_offset + k].position = { vertex->position, 0 };

                vertex_buffer[vert_offset + k].texCoord.x = s / texture_width;
                vertex_buffer[vert_offset + k].texCoord.y = t / texture_height;

                // lightmap texcoords are computed in lightmapCreateAtlas when we know the atlas size
                vertex_buffer[vert_offset + k].lightmapTexCoord[0] = STORE_U16(s - surface->texturemins[0]);
                vertex_buffer[vert_offset + k].lightmapTexCoord[1] = STORE_U16(t - surface->texturemins[1]);

                // also gets set when building the lightmap
                vertex_buffer[vert_offset + k].lightstyleGroup = 0;
            }

            vert_offset += surface->numedges;
        }
    }

    // sigh, i guess we do this here: determine maximum amount of indices an inline model might have
    for (int i = 0; i < engineModel.numsubmodels; i++)
    {
        goldsrc::dmodel_t &submodel = engineModel.submodels[i];
        gl3_surface_t *begin = &outModel->surfaces[submodel.firstface];
        gl3_surface_t *end = begin + submodel.numfaces;

        int indexCount = 0;

        for (gl3_surface_t *surface = begin; surface != end; surface++)
        {
            indexCount += (surface->numverts - 2) * 3;
        }

        outModel->max_submodel_index_count = Q_max(outModel->max_submodel_index_count, indexCount);
    }

    GL3_ASSERT(vert_offset == num_verts);
    vertexCount = num_verts;
    return vertex_buffer;
}

template struct DecalClip<goldsrc::glvert_t>;

static const goldsrc::glvert_t *ClipDecal(const goldsrc::decal_t *decal, const goldsrc::msurface_t *surface, const goldsrc::texture_t *decalTexture, int &clippedCount)
{
    // FIXME: could move to stack later...
    constexpr int MaxClipVertices = 32; // overkill, but matches goldsrc
    static goldsrc::glvert_t temp1[MaxClipVertices];
    static goldsrc::glvert_t temp2[MaxClipVertices];

    float xScale = (surface->texinfo->texture->width * decal->scale) / decalTexture->width;
    float yScale = (surface->texinfo->texture->height * decal->scale) / decalTexture->height;

    for (int i = 0; i < surface->polys->numverts; i++)
    {
        const goldsrc::glvert_t &vertex = surface->polys->verts[i];

        temp1[i].position = vertex.position;
        temp1[i].texcoord.x = (vertex.texcoord.x - decal->dx) * xScale;
        temp1[i].texcoord.y = (vertex.texcoord.y - decal->dy) * yScale;

        if (decal->flags & 8)
        {
            temp1[i].texcoord.x = 1.0f - temp1[i].texcoord.x;
        }

        if (decal->flags & 16)
        {
            temp1[i].texcoord.y = 1.0f - temp1[i].texcoord.y;
        }
    }

    clippedCount = surface->polys->numverts;
    DecalClip<goldsrc::glvert_t>::Clip(temp1, clippedCount, temp2, clippedCount, ClipEdgeLeft);
    DecalClip<goldsrc::glvert_t>::Clip(temp2, clippedCount, temp1, clippedCount, ClipEdgeRight);
    DecalClip<goldsrc::glvert_t>::Clip(temp1, clippedCount, temp2, clippedCount, ClipEdgeTop);
    DecalClip<goldsrc::glvert_t>::Clip(temp2, clippedCount, temp1, clippedCount, ClipEdgeBottom);

    return temp1;
}

static void GetDecalVertices(const goldsrc::msurface_t *surface, goldsrc::decal_t *decal, GLuint *texture, gl3_brushvert_t *vertices, int *vertexCount)
{
    goldsrc::texture_t *decalTexture = static_cast<goldsrc::texture_t *>(platformGetDecalTexture(decal->texture));
    *texture = decalTexture->gl_texturenum;

    // FIXME: no error handling at all? well the engine also rawdogs this so it should be fine
    const goldsrc::glvert_t *clippedVertices = ClipDecal(decal, surface, decalTexture, *vertexCount);

    // NOTE: only set position and texcoords here!!!
    // caller will set lightmap width, lightstyles and update lightmap texcoords using gl3_fatsurface_t
    const goldsrc::mtexinfo_t *texinfo = surface->texinfo;

    for (int i = 0; i < *vertexCount; i++)
    {
        vertices[i].position.x = clippedVertices[i].position.x;
        vertices[i].position.y = clippedVertices[i].position.y;
        vertices[i].position.z = clippedVertices[i].position.z;

        vertices[i].texCoord.x = clippedVertices[i].texcoord.x;
        vertices[i].texCoord.y = clippedVertices[i].texcoord.y;

        float s = Dot((Vector3 &)vertices[i].position, texinfo->vec_s) + texinfo->dist_s;
        float t = Dot((Vector3 &)vertices[i].position, texinfo->vec_t) + texinfo->dist_t;

        vertices[i].lightmapTexCoord[0] = STORE_U16(s - surface->texturemins[0]);
        vertices[i].lightmapTexCoord[1] = STORE_U16(t - surface->texturemins[1]);
    }
}

void internalSurfaceDecals(gl3_worldmodel_t *model, int surfaceIndex)
{
    const goldsrc::model_t *engine_model = reinterpret_cast<goldsrc::model_t *>(model->engine_model);
    GL3_ASSERT(surfaceIndex >= 0 && surfaceIndex < engine_model->numsurfaces);

    const goldsrc::msurface_t *surface = GetSurface(engine_model, surfaceIndex);
    gl3_fatsurface_t *fatsurface = &model->fatsurfaces[surfaceIndex];

    for (goldsrc::decal_t *decal = surface->pdecals; decal; decal = decal->pnext)
    {
        GLuint texture;
        int vertexCount;
        gl3_brushvert_t vertices[32];

        GetDecalVertices(surface, decal, &texture, vertices, &vertexCount);

        // NOTE: GetDecalVertices only sets position and texcoords, we need to fill the rest
        for (int i = 0; i < vertexCount; i++)
        {
            vertices[i].position.w = (float)fatsurface->lightmap_width / model->lightmap_width;

            vertices[i].lightmapTexCoord[0] = PACK_U16((float)(vertices[i].lightmapTexCoord[0] + (fatsurface->lightmap_x * 16) + 8) / (model->lightmap_width * 16));
            vertices[i].lightmapTexCoord[1] = PACK_U16((float)(vertices[i].lightmapTexCoord[1] + (fatsurface->lightmap_y * 16) + 8) / (model->lightmap_height * 16));

            vertices[i].lightstyleGroup = (float)model->surfaces[surfaceIndex].style_group;
        }

        if (vertexCount != 0)
        {
            decalAdd(texture, vertices, vertexCount);
        }
    }
}

void internalClearBoundTexture()
{
    // frame fields can all be zeroes
    goldsrc::mspriteframe_t frame{};

    goldsrc::msprite_t sprite{};
    sprite.numframes = 1;
    sprite.frames[0].type = goldsrc::SPR_SINGLE;
    sprite.frames[0].frameptr = &frame;

    model_t model{};
    model.cache.data = &sprite;

    // call into engine triapi instead of our shitty gl3 crap
    g_triapiGL1.SpriteTexture(&model, 0);
}

static goldsrc::mspriteframe_t *GetSpriteFrame(goldsrc::msprite_t *sprite, int frame)
{
    if (!sprite->numframes)
    {
        return nullptr;
    }

    if (frame < 0 || frame >= sprite->numframes)
    {
        frame = 0;
    }

    if (sprite->frames[frame].type != goldsrc::SPR_SINGLE)
    {
        return nullptr;
    }

    return sprite->frames[frame].frameptr;
}

bool internalGetSpriteInfo(model_t *model, int frameIndex, SpriteInfo *result)
{
    GL3_ASSERT(model && model->type == mod_sprite);
    goldsrc::msprite_t *sprite = (goldsrc::msprite_t *)model->cache.data;
    if (!sprite)
    {
        GL3_ASSERT(false);
        return false;
    }

    goldsrc::mspriteframe_t *frame = GetSpriteFrame(sprite, frameIndex);
    if (!frame)
    {
        GL3_ASSERT(false);
        return false;
    }

    result->type = sprite->type;
    result->up = frame->up;
    result->down = frame->down;
    result->left = frame->left;
    result->right = frame->right;
    result->texture = frame->gl_texturenum;

    return true;
}

static const goldsrc::msurface_t *TraceLineToSurface(goldsrc::model_t *model, goldsrc::mnode_t *node, const Vector3 &start, const Vector3 &end)
{
    while (true)
    {
        if (node->contents < 0)
        {
            return nullptr;
        }

        float dist1 = Dot(start, node->plane->normal) - node->plane->dist;
        float dist2 = Dot(end, node->plane->normal) - node->plane->dist;

        int side = (dist1 < 0);

        if ((dist2 < 0) == side)
        {
            node = node->children[side];
            continue;
        }

        float frac = dist1 / (dist1 - dist2);
        Vector3 point = VectorLerp(start, end, frac);

        const goldsrc::msurface_t *surface = TraceLineToSurface(model, node->children[side], start, point);
        if (surface)
        {
            return surface;
        }

        for (int i = 0; i < node->numsurfaces; i++)
        {
            surface = GetSurface(model, node->firstsurface + i);

            int s = (int)(Dot(point, surface->texinfo->vec_s) + surface->texinfo->dist_s);
            int t = (int)(Dot(point, surface->texinfo->vec_t) + surface->texinfo->dist_t);
            if (s < surface->texturemins[0] || t < surface->texturemins[1])
            {
                continue;
            }

            s -= surface->texturemins[0];
            t -= surface->texturemins[1];

            if (s > surface->extents[0] || t > surface->extents[1])
            {
                continue;
            }

            return surface;
        }

        return TraceLineToSurface(model, node->children[!side], point, end);
    }
}

bool internalTraceLineToSky(model_t *_model, const Vector3 &start, const Vector3 &end)
{
    goldsrc::model_t *model = (goldsrc::model_t *)_model;
    const goldsrc::msurface_t *surface = TraceLineToSurface(model, model->nodes, start, end);
    if (!surface)
        return false;

    if (!(surface->flags & SURF_SKY))
        return false;

    return true;
}

static bool SampleLightmap(LightmapSamples &result, goldsrc::model_t *model, goldsrc::mnode_t *node, const Vector3 &start, const Vector3 &end)
{
    while (true)
    {
        if (node->contents < 0)
        {
            return false;
        }

        float dist1 = Dot(start, node->plane->normal) - node->plane->dist;
        float dist2 = Dot(end, node->plane->normal) - node->plane->dist;

        bool side = (dist1 < 0);
        if (side == (dist2 < 0))
        {
            node = node->children[side];
            continue;
        }

        float frac = dist1 / (dist1 - dist2);
        Vector3 point = VectorLerp(start, end, frac);

        if (SampleLightmap(result, model, node->children[side], start, point))
        {
            return true;
        }

        for (int i = 0; i < node->numsurfaces; i++)
        {
            const goldsrc::msurface_t *face = GetSurface(model, node->firstsurface + i);
            if (face->flags & SURF_SKY)
            {
                continue;
            }

            float ds = (float)(DotDouble(point, face->texinfo->vec_s) + face->texinfo->dist_s);
            float dt = (float)(DotDouble(point, face->texinfo->vec_t) + face->texinfo->dist_t);

            int s = (int)ds;
            int t = (int)dt;
            if (s < face->texturemins[0] || t < face->texturemins[1])
            {
                continue;
            }

            s -= face->texturemins[0];
            t -= face->texturemins[1];

            if (s > face->extents[0] || t > face->extents[1])
            {
                continue;
            }

            if (!face->samples)
            {
                return false;
            }

            int lightmap_width = (face->extents[0] / 16) + 1;
            int lightmap_height = (face->extents[1] / 16) + 1;

            float fs = ds - face->texturemins[0];
            float ft = dt - face->texturemins[1];

            int x = (int)(fs / 16.0f);
            int y = (int)(ft / 16.0f);
            float ratio_x = (fs / 16.0f) - x;
            float ratio_y = (ft / 16.0f) - y;

            // not clamping these should be fine as the lightmaps are padded?
            // also maybe had some problems with the clamp as it's commented out? can't remember
            int step_x = 1;
            int step_y = lightmap_width;
            // int step_x = (x < lightmap_width - 1) ? 1 : 0;
            // int step_y = (y < lightmap_height - 1) ? lightmap_width : 0;

            int base_idx = y * lightmap_width + x;

            for (int j = 0; j < MAXLIGHTMAPS; j++)
            {
                uint8_t style = face->styles[j];
                result.samples[j].style = style;

                if (style >= MAX_LIGHTSTYLES)
                {
                    break;
                }

                color24 *layer = face->samples + (lightmap_width * lightmap_height * j);

                color24 tl = layer[base_idx];
                color24 tr = layer[base_idx + step_x];
                color24 bl = layer[base_idx + step_y];
                color24 br = layer[base_idx + step_y + step_x];

                float topR = Lerp(tl.r, tr.r, ratio_x);
                float topG = Lerp(tl.g, tr.g, ratio_x);
                float topB = Lerp(tl.b, tr.b, ratio_x);

                float botR = Lerp(bl.r, br.r, ratio_x);
                float botG = Lerp(bl.g, br.g, ratio_x);
                float botB = Lerp(bl.b, br.b, ratio_x);

                result.samples[j].r = (uint8_t)Lerp(topR, botR, ratio_y);
                result.samples[j].g = (uint8_t)Lerp(topG, botG, ratio_y);
                result.samples[j].b = (uint8_t)Lerp(topB, botB, ratio_y);
            }

            return true;
        }

        return SampleLightmap(result, model, node->children[!side], point, end);
    }
}

LightmapSamples internalSampleLightmap(model_t *_model, const Vector3 &start, const Vector3 &end)
{
    goldsrc::model_t *model = (goldsrc::model_t *)_model;

    LightmapSamples samples{};
    SampleLightmap(samples, model, model->nodes, start, end);
    return samples;
}

void internalUpdateViewmodelAnimation(cl_entity_t *viewmodel)
{
    // a 100% reliable way to get pointers to cl.weaponstarttime and cl.weaponsequence
    // this part of the client_state_t struct hasn't changed since sdk 2.0:
    struct Partial
    {
        cl_entity_t viewent;
        int cdtrack;
        int looptrack;
        CRC32_t serverCRC;
        unsigned char clientdllmd5[16];
        float weaponstarttime;
        int weaponsequence;
    };

    Partial *partial = (Partial *)g_engfuncs.GetViewModel();
    GL3_ASSERT(&partial->viewent == viewmodel);

    if (!partial->weaponstarttime)
    {
        partial->weaponstarttime = g_engfuncs.GetClientTime();
    }

    viewmodel->curstate.animtime = partial->weaponstarttime;
    viewmodel->curstate.sequence = partial->weaponsequence;
}

Color32 internalWaterColor(model_t *_model, int textureIndex)
{
    goldsrc::model_t *model = (goldsrc::model_t *)_model;

    if (textureIndex >= 0 && textureIndex < model->numtextures)
    {
        goldsrc::texture_t *texture = model->textures[textureIndex];
        GL3_ASSERT(texture);

        byte *palette = texture->pPal;
        byte r = palette[9];
        byte g = palette[10];
        byte b = palette[11];
        byte a = palette[12];

        return { r, g, b, a };
    }

    GL3_ASSERT(0);
    return {};
}

}
