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
void studioCacheTouchAll();

}

#endif
