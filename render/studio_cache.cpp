#include "stdafx.h"
#include "studio_cache.h"
#include "studio_buffer.h"
#include <meshoptimizer.h>
#include "memory.h"

namespace Render
{

// max models cached, models are never freed so this should be large
constexpr int StudioCacheMaxBits = 12; // 4096 entries

static int s_cacheCount;
static StudioCache s_caches[1 << StudioCacheMaxBits];

// studiohdr_t::name
struct NameField
{
    char name[60];
    uint16_t magic; // NameFieldMagic
    uint16_t index; // indexes into s_caches
};

constexpr uint16_t NameFieldMagic = (0 << 0) | (3 << 8);

struct BuildBuffer
{
    StudioCache *cache;
    int8_t boneRemap[MAXSTUDIOBONES];

    StudioVertex *vertices;
    int vertexCount;

    GLushort *indices;
    int indexCount;

    StudioSubMesh *meshes;
    int meshCount;
};

// tricmd vertex
struct Vertex
{
    short position;
    short normal;
    short s, t;
};

struct MeshData
{
    // pulled from the submodel
    Vector3 *positions;
    Vector3 *normals;
    byte *vertinfo;

    // computed by us per submodel
    Vector3 *smoothNormals;
};

static void PackNormal(int8_t (&dest)[4], const Vector3 &source, int8_t bone)
{
    GL3_ASSERT(source.x >= -1 && source.x <= 1);
    GL3_ASSERT(source.y >= -1 && source.y <= 1);
    GL3_ASSERT(source.z >= -1 && source.z <= 1);

    dest[0] = static_cast<int8_t>(meshopt_quantizeSnorm(source.x, 8));
    dest[1] = static_cast<int8_t>(meshopt_quantizeSnorm(source.y, 8));
    dest[2] = static_cast<int8_t>(meshopt_quantizeSnorm(source.z, 8));
    dest[3] = bone;
}

static StudioVertex MakeVertex(BuildBuffer &build, const MeshData &data, const Vertex &src)
{
    byte bone = data.vertinfo[src.position];
    int8_t &boneIndex = build.boneRemap[bone];

    // update bone remap table on demand (bruh)
    if (boneIndex == -1)
    {
        StudioCache &cache = *build.cache;
        boneIndex = static_cast<int8_t>(cache.skinnedBoneCount);
        cache.skinnedBones[cache.skinnedBoneCount++] = bone;
    }

    StudioVertex vert{};
    vert.position = data.positions[src.position];
    vert.texCoord[0] = src.s;
    vert.texCoord[1] = src.t;
    PackNormal(vert.normalAndBone, data.normals[src.normal], boneIndex);
    PackNormal(vert.smoothNormal, data.smoothNormals[src.position], 0);

    return vert;
}

// read tricmds into vertices
static void MakeVertices(BuildBuffer &build, const MeshData &data, const short *tricmds)
{
    StudioVertex *dest = &build.vertices[build.vertexCount];

    while (1)
    {
        int count = *tricmds++;
        if (!count)
        {
            break;
        }

        bool trifan = false;

        if (count < 0)
        {
            trifan = true;
            count = -count;
        }

        const Vertex *vertices = reinterpret_cast<const Vertex *>(tricmds);
        tricmds += (4 * count);

        StudioVertex a = MakeVertex(build, data, vertices[0]);
        StudioVertex b = MakeVertex(build, data, vertices[1]);

        if (trifan)
        {
            for (int i = 2; i < count; i++)
            {
                StudioVertex c = MakeVertex(build, data, vertices[i]);

                *dest++ = a;
                *dest++ = b;
                *dest++ = c;

                b = c;
            }
        }
        else
        {
            for (int i = 2; i < count; i++)
            {
                StudioVertex c = MakeVertex(build, data, vertices[i]);

                if (!(i % 2))
                {
                    *dest++ = a;
                    *dest++ = b;
                    *dest++ = c;
                }
                else
                {
                    *dest++ = b;
                    *dest++ = a;
                    *dest++ = c;
                }

                a = b;
                b = c;
            }
        }
    }
}

// does the whole meshoptimizer juggle, returns unique vertex count and fills the index buffer
static int OptimizeMesh(StudioVertex *vertices, int vertexCount, unsigned *indices)
{
    size_t uniqueVertexCount = meshopt_generateVertexRemap(
        indices,
        nullptr,
        vertexCount,
        vertices,
        vertexCount,
        sizeof(*vertices));

    meshopt_remapVertexBuffer(
        vertices,
        vertices,
        vertexCount,
        sizeof(*vertices),
        indices);

    meshopt_optimizeVertexCache(
        indices,
        indices,
        vertexCount,
        uniqueVertexCount);

    uniqueVertexCount = meshopt_optimizeVertexFetch(
        vertices,
        indices,
        vertexCount,
        vertices,
        uniqueVertexCount,
        sizeof(*vertices));

    return static_cast<int>(uniqueVertexCount);
}

static void BuildMesh(BuildBuffer &build, const MeshData &data, const mstudiomesh_t &mesh, const short *tricmds)
{
    GL3_ASSERT(mesh.numtris > 0);

    StudioSubMesh &dest = build.meshes[build.meshCount++];
    dest.skinref = mesh.skinref;
    dest.indexOffsetInBytes = build.indexCount * sizeof(GLushort);
    dest.indexCount = mesh.numtris * 3;
    dest.baseVertex = build.vertexCount;

    MakeVertices(build, data, tricmds);

    TempMemoryScope temp;
    unsigned *indices = temp.Alloc<unsigned>(dest.indexCount);
    int uniqueVertexCount = OptimizeMesh(&build.vertices[build.vertexCount], dest.indexCount, indices);

    // should never happen, but check for completeness sake
    int maxVertexCount = UINT16_MAX + 1u;
    if (uniqueVertexCount > maxVertexCount)
    {
        // FIXME: completely useless error message
        platformError("Too many vertices in a mesh (%d, max %d)", uniqueVertexCount, maxVertexCount);
    }

    // update vertex count to deduped value
    build.vertexCount += uniqueVertexCount;

    // FIXME: OptimizeMesh here directly??
    for (unsigned i = 0; i < dest.indexCount; i++)
    {
        build.indices[build.indexCount++] = static_cast<GLushort>(indices[i]);
    }
}

static void AccumulateSmoothNormals(const short *tricmds, const Vector3 *normals, Vector3 *smoothNormals)
{
    while (1)
    {
        int count = *tricmds++;
        if (!count)
        {
            break;
        }

        if (count < 0)
        {
            count = -count;
        }

        for (int i = 0; i < count; i++)
        {
            smoothNormals[tricmds[0]] += normals[tricmds[1]];
            tricmds += 4;
        }
    }
}

static void CountMeshesAndTriangles(studiohdr_t *header, mstudiobodyparts_t *bodyparts, int &totalMeshes, int &totalTriangles)
{
    totalMeshes = 0;
    totalTriangles = 0;

    for (int i = 0; i < header->numbodyparts; i++)
    {
        mstudiobodyparts_t *bodypart = &bodyparts[i];
        mstudiomodel_t *models = (mstudiomodel_t *)((byte *)header + bodypart->modelindex);

        for (int j = 0; j < bodypart->nummodels; j++)
        {
            mstudiomodel_t *submodel = &models[j];
            mstudiomesh_t *meshes = (mstudiomesh_t *)((byte *)header + submodel->meshindex);

            totalMeshes += submodel->nummesh;

            for (int k = 0; k < submodel->nummesh; k++)
            {
                // FIXME: does studiomdl actually write numtris? bruh
                totalTriangles += meshes[k].numtris;
            }
        }
    }
}

// returns memory allocated with the provided scope
static Vector3 *ComputeSmoothNormals(TempMemoryScope &temp, studiohdr_t *header, mstudiomodel_t *submodel)
{
    mstudiomesh_t *meshes = (mstudiomesh_t *)((byte *)header + submodel->meshindex);
    Vector3 *normals = (Vector3 *)((byte *)header + submodel->normindex);

    Vector3 *smoothNormals = temp.Alloc<Vector3>(submodel->numverts);

    for (int k = 0; k < submodel->nummesh; k++)
    {
        mstudiomesh_t *mesh = &meshes[k];
        short *tricmds = (short *)((byte *)header + mesh->triindex);
        AccumulateSmoothNormals(tricmds, normals, smoothNormals);
    }

    for (int k = 0; k < submodel->numverts; k++)
    {
        VectorNormalize(smoothNormals[k]);
    }

    return smoothNormals;
}

static void UploadStudioModel(StudioCache *cache, BuildBuffer &build)
{
    StudioVertexAllocation vertices = studioVertexUpload(build.vertices, build.vertexCount);

    // fixup indices...
    int maxVertexCount = UINT16_MAX + 1;
    int baseVertex = vertices.baseVertex;

    for (int i = 0; i < build.meshCount; i++)
    {
        StudioSubMesh &mesh = build.meshes[i];

        // avoid incrementing the base vertex by any means necessary
        int firstVertex = vertices.firstVertex + mesh.baseVertex;
        int endVertex = i + 1 < build.meshCount ? build.meshes[i + 1].baseVertex : build.vertexCount;
        endVertex += vertices.firstVertex;
        if (endVertex - baseVertex > maxVertexCount)
        {
            baseVertex = firstVertex;
        }

        int delta = firstVertex - baseVertex;
        if (delta)
        {
            GLushort *indices = &build.indices[mesh.indexOffsetInBytes / sizeof(GLushort)];
            for (unsigned j = 0; j < mesh.indexCount; j++)
            {
                indices[j] += static_cast<GLushort>(delta);
            }
        }

        mesh.baseVertex = baseVertex;
    }

    StudioIndexAllocation indices = studioIndexUpload(build.indices, build.indexCount);

    for (int i = 0; i < build.meshCount; i++)
    {
        build.meshes[i].indexOffsetInBytes += indices.byteOffset;
    }

    cache->vertexBuffer = vertices.buffer;
    cache->indexBuffer = indices.buffer;
}

static void BuildStudioVertexBuffer(StudioCache *cache, model_t *model, studiohdr_t *header)
{
    mstudiobodyparts_t *bodyparts = (mstudiobodyparts_t *)((byte *)header + header->bodypartindex);

    // count total meshes and triangles in the model for allocations
    int totalMeshes, totalTriangles;
    CountMeshesAndTriangles(header, bodyparts, totalMeshes, totalTriangles);

    TempMemoryScope temp;

    BuildBuffer build{};
    build.cache = cache;
    memset(build.boneRemap, -1, sizeof(build.boneRemap));
    build.vertices = temp.Alloc<StudioVertex>(3 * totalTriangles);
    build.indices = temp.Alloc<GLushort>(3 * totalTriangles);
    build.meshes = memoryStaticAlloc<StudioSubMesh>(totalMeshes);

    cache->bodyparts = memoryStaticAlloc<StudioBodypart>(header->numbodyparts);

    for (int i = 0; i < header->numbodyparts; i++)
    {
        mstudiobodyparts_t *bodypart = &bodyparts[i];
        mstudiomodel_t *models = (mstudiomodel_t *)((byte *)header + bodypart->modelindex);

        StudioBodypart *mem_bodypart = &cache->bodyparts[i];
        mem_bodypart->models = memoryStaticAlloc<StudioSubModel>(bodypart->nummodels);

        for (int j = 0; j < bodypart->nummodels; j++)
        {
            mstudiomodel_t *submodel = &models[j];
            mstudiomesh_t *meshes = (mstudiomesh_t *)((byte *)header + submodel->meshindex);

            StudioSubModel &dest = mem_bodypart->models[j];
            dest.subMeshCount = submodel->nummesh;
            dest.subMeshes = build.meshes + build.meshCount;

            // temporay working memory for computing smooth normals for glowshell
            TempMemoryScope submodelTemp;

            // most of the mesh data is per submodel, so set it up here
            MeshData data{};
            data.positions = (Vector3 *)((byte *)header + submodel->vertindex);
            data.normals = (Vector3 *)((byte *)header + submodel->normindex);
            data.vertinfo = (byte *)((byte *)header + submodel->vertinfoindex);
            data.smoothNormals = ComputeSmoothNormals(submodelTemp, header, submodel);

            for (int k = 0; k < submodel->nummesh; k++)
            {
                mstudiomesh_t *mesh = &meshes[k];
                short *tricmds = (short *)((byte *)header + mesh->triindex);
                BuildMesh(build, data, *mesh, tricmds);
            }
        }
    }

    GL3_ASSERT(cache->skinnedBoneCount > 0);
    UploadStudioModel(cache, build);
}

static void BuildStudioCache(StudioCache *cache, model_t *model, studiohdr_t *header)
{
    Q_strcpy(cache->fileName, model->name);
    cache->fileLength = header->length;

    // build vertex and index buffer
    BuildStudioVertexBuffer(cache, model, header);
}

static NameField *GetNameField(studiohdr_t *header)
{
    return reinterpret_cast<NameField *>(header->name);
}

static int GetCacheIndex(studiohdr_t *header)
{
    NameField *field = GetNameField(header);
    if (field->magic != NameFieldMagic)
    {
        return -1;
    }

    return field->index;
}

static void SetCacheIndex(studiohdr_t *header, int index)
{
    NameField *field = GetNameField(header);
    field->magic = NameFieldMagic;
    field->index = static_cast<uint16_t>(index);
}

StudioCache *studioCacheGet(model_t *model, studiohdr_t *header)
{
    // see if the cache index is in the header
    int cacheIndex = GetCacheIndex(header);
    if (cacheIndex != -1)
    {
        return &s_caches[cacheIndex];
    }

    // it was not, fuck
    GL3_ASSERT(model->name[0]);

    uint32_t hash = HashString(model->name);
    uint32_t mask = (1 << StudioCacheMaxBits) - 1;
    uint32_t step = (hash >> (32 - StudioCacheMaxBits)) | 1;

    for (int i = (hash + step) & mask;; i = (i + step) & mask)
    {
        StudioCache *cache = &s_caches[i];
        if (!cache->fileName[0])
        {
            if (s_cacheCount + 1 >= (1 << StudioCacheMaxBits))
            {
                platformError("Studio model cache full");
            }

            s_cacheCount++;

            BuildStudioCache(cache, model, header);
            SetCacheIndex(header, i);
            return cache;
        }

        if (!strcmp(model->name, cache->fileName))
        {
            // see if the model has changed (flush command)
            if (header->length != cache->fileLength)
            {
                // just reload the cache, this will leak memory and gpu buffers...
                memset(cache, 0, sizeof(*cache));
                BuildStudioCache(cache, model, header);
            }

            // update the header
            SetCacheIndex(header, i);
            return cache;
        }
    }
}

StudioCache *studioCacheGet(cl_entity_t *entity)
{
    model_t *model = entity->model;
    if (!model)
        return nullptr;

    if (model->type != mod_studio)
        return nullptr;

    studiohdr_t *studiohdr = static_cast<studiohdr_t *>(g_engineStudio.Mod_Extradata(model));
    if (!studiohdr)
        return nullptr;

    return studioCacheGet(model, studiohdr);
}

void studioCacheTouchAll()
{
    for (int i = 2;; i++)
    {
        model_t *model = g_engineStudio.GetModelByIndex(i);
        if (!model)
        {
            break;
        }

        if (model->type != mod_studio)
        {
            continue;
        }

        studiohdr_t *studiohdr = static_cast<studiohdr_t *>(g_engineStudio.Mod_Extradata(model));
        if (studiohdr)
        {
            studioCacheGet(model, studiohdr);
        }
    }
}

}
