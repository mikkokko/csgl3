#ifndef STUDIOCACHE_H
#define STUDIOCACHE_H

namespace Render
{

struct StudioSubMesh
{
    int skinref;

    unsigned indexOffsetInBytes;
    unsigned indexCount;
    unsigned baseVertex;
};

struct StudioSubModel
{
    int subMeshCount;
    StudioSubMesh *subMeshes;
};

struct StudioBodypart
{
    StudioSubModel *models;
};

struct StudioVertex
{
    Vector3 position;
    int16_t texCoord[2]; // in pixels

    // not normalized in shader
    int8_t normalAndBone[4];

    // not normalized, only used for glowshell
    int8_t smoothNormal[4];
};

struct StudioCache
{
    char fileName[64];
    int fileLength;

    StudioBodypart *bodyparts;

    GLuint vertexBuffer;
    GLuint indexBuffer;

    int skinnedBoneCount;
    uint8_t skinnedBones[MAXSTUDIOBONES];
};

StudioCache *studioCacheGet(model_t *model, studiohdr_t *header);
StudioCache *studioCacheGet(cl_entity_t *entity);

void studioCacheTouchAll();

}

#endif
