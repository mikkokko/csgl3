#ifndef STUDIOCACHE_H
#define STUDIOCACHE_H

namespace Render
{

struct StudioSubMesh
{
    int bonePalette;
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

struct StudioBonePalette
{
    int boneCount;
    uint8_t bones[MAXSTUDIOBONES];
};

struct StudioCache
{
    char fileName[64];
    int fileLength;

    StudioBodypart *bodyparts;

    GLuint vertexBuffer;
    GLuint indexBuffer;

    // needed for when UBOs are not available and we encounter
    // a model that uses more than MAX_BONES_SM3 bones for skinning...
    int paletteCount;
    StudioBonePalette *palettes;
};

StudioCache *studioCacheGet(model_t *model, studiohdr_t *header);
StudioCache *studioCacheGet(cl_entity_t *entity);

void studioCacheTouchAll();

}

#endif
