#ifndef STUDIO_BUFFER_H
#define STUDIO_BUFFER_H

namespace Render
{

struct StudioVertex;

struct StudioVertexAllocation
{
    GLuint buffer;
    int firstVertex;
    int baseVertex;
};

struct StudioIndexAllocation
{
    GLuint buffer;
    int byteOffset;
};

// could be generalized later for other never freed static mesh data...
StudioVertexAllocation studioVertexUpload(const StudioVertex *vertices, int vertexCount);
StudioIndexAllocation studioIndexUpload(const GLushort *indices, int indexCount);

}

#endif // STUDIO_BUFFER_H
